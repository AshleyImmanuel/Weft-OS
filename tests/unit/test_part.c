#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/drivers/part.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/ata.h"
#include "zefite/image_builder.h"
#include "zefite/bcache.h"
#include "zefite/devmgr.h"
#include "zefite/fs/ext2.h"
#include "zefite/errno.h"

#define TEST_DISK_SECTORS   8192
#define TEST_SECTOR_SIZE    512
#define TEST_DISK_BYTES     (TEST_DISK_SECTORS * TEST_SECTOR_SIZE)

static uint8_t g_disk_buffer[TEST_DISK_BYTES];
static uint8_t g_ata_storage[TEST_DISK_BYTES];

static void setup_clean_env(void) {
    memset(g_disk_buffer, 0, sizeof(g_disk_buffer));
    memset(g_ata_storage, 0, sizeof(g_ata_storage));
    part_subsystem_reset();
    device_subsystem_init();
    bcache_init();
}

/* 1. Test Partition Device Creation, Geometry, and Bounds Enforcement */
static void test_part_device_geometry_and_bounds(void) {
    setup_clean_env();

    vblk_device_t vblk;
    int err = vblk_device_create(&vblk, "vda", g_disk_buffer, sizeof(g_disk_buffer), TEST_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);

    part_device_t part1;
    /* Valid partition: LBA 2048 to 6143 (4096 sectors) */
    err = part_device_create(&part1, "vda1", &vblk.base, 2048, 4096, MBR_PARTITION_TYPE_EXT2, 1);
    assert(err == EOK);
    assert(part1.is_valid);
    assert(strcmp(part1.base.name, "vda1") == 0);
    assert(part1.base.block_info.total_sectors == 4096);
    assert(part1.base.block_info.sector_size == TEST_SECTOR_SIZE);

    /* Invalid partition: exceeds parent disk bounds */
    part_device_t invalid_part;
    err = part_device_create(&invalid_part, "vda_bad", &vblk.base, 6000, 4000, MBR_PARTITION_TYPE_EXT2, 2);
    assert(err == -EINVAL);

    /* Write 512 bytes to partition 1 at offset 0 */
    uint8_t write_buf[512];
    memset(write_buf, 0xAB, sizeof(write_buf));
    size_t written = 0;
    err = device_write(&part1.base, 0, write_buf, sizeof(write_buf), &written);
    assert(err == EOK);
    assert(written == 512);

    /* Verify data was written to parent disk at translated byte offset 2048 * 512 = 1,048,576 */
    uint64_t expected_parent_offset = 2048ULL * TEST_SECTOR_SIZE;
    assert(memcmp(g_disk_buffer + expected_parent_offset, write_buf, 512) == 0);

    /* Read back through partition device */
    uint8_t read_buf[512] = {0};
    size_t bytes_read = 0;
    err = device_read(&part1.base, 0, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 512);
    assert(memcmp(read_buf, write_buf, 512) == 0);

    /* Verify write past partition boundary fails with -ENOSPC */
    uint64_t part_total_bytes = 4096ULL * TEST_SECTOR_SIZE;
    err = device_write(&part1.base, part_total_bytes, write_buf, 512, &written);
    assert(err == -ENOSPC);

    /* Verify read at partition boundary returns 0 bytes */
    err = device_read(&part1.base, part_total_bytes, read_buf, 512, &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 0);

    printf("[PASS] test_part_device_geometry_and_bounds\n");
}

/* 2. Test MBR Partition Table Probing on Disk */
static void test_mbr_probe_partitions_on_disk(void) {
    setup_clean_env();

    /* Write synthetic MBR to sector 0 of disk buffer */
    mbr_sector_t mbr;
    mbr_init(&mbr);
    mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2, 2048, 4096);
    mbr_set_partition(&mbr, 1, MBR_PARTITION_STATUS_INACTIVE, MBR_PARTITION_TYPE_EXT2, 6144, 2048);
    memcpy(g_disk_buffer, &mbr, sizeof(mbr));

    vblk_device_t vblk;
    int err = vblk_device_create(&vblk, "vdb", g_disk_buffer, sizeof(g_disk_buffer), TEST_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);

    size_t partitions_found = 0;
    err = mbr_probe_partitions(&vblk.base, &partitions_found);
    assert(err == EOK);
    assert(partitions_found == 2);

    /* Verify registered child partition devices in devmgr */
    device_t* p1 = device_acquire_by_name("vdb1");
    assert(p1 != NULL);
    assert(p1->block_info.total_sectors == 4096);
    assert(p1->parent_id == vblk.base.dev_id);
    device_release(p1);

    device_t* p2 = device_acquire_by_name("vdb2");
    assert(p2 != NULL);
    assert(p2->block_info.total_sectors == 2048);
    assert(p2->parent_id == vblk.base.dev_id);
    device_release(p2);

    printf("[PASS] test_mbr_probe_partitions_on_disk\n");
}

/* 3. Test ATA Mock Buffer Persistence and MBR Partition Detection */
static void test_ata_mock_buffer_persistence(void) {
    setup_clean_env();

    /* Setup mock storage on Primary Master (drive 0) */
    ata_subsystem_init();
    ata_set_mock_buffer(0, g_ata_storage, sizeof(g_ata_storage));

    device_t* hda = device_acquire_by_name("hda");
    assert(hda != NULL);
    assert(hda->block_info.total_sectors == TEST_DISK_SECTORS);

    /* Write MBR partition table to hda */
    mbr_sector_t mbr;
    mbr_init(&mbr);
    mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2, 2048, 6144);
    size_t written = 0;
    int err = device_write(hda, 0, &mbr, sizeof(mbr), &written);
    assert(err == EOK);
    assert(written == sizeof(mbr));

    /* Probe partitions on hda */
    size_t parts_found = 0;
    err = mbr_probe_partitions(hda, &parts_found);
    assert(err == EOK);
    assert(parts_found == 1);

    device_t* hda1 = device_acquire_by_name("hda1");
    assert(hda1 != NULL);
    assert(hda1->block_info.total_sectors == 6144);
    assert(hda1->parent_id == hda->dev_id);

    /* Verify write and read transactions on hda1 */
    uint8_t test_data[1024];
    for (int i = 0; i < 1024; i++) {
        test_data[i] = (uint8_t)(i & 0xFF);
    }
    err = device_write(hda1, 0, test_data, sizeof(test_data), &written);
    assert(err == EOK);
    assert(written == 1024);

    uint8_t read_back[1024] = {0};
    size_t bytes_read = 0;
    err = device_read(hda1, 0, read_back, sizeof(read_back), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 1024);
    assert(memcmp(read_back, test_data, 1024) == 0);

    device_release(hda1);
    device_release(hda);

    printf("[PASS] test_ata_mock_buffer_persistence\n");
}

/* 4. Test Reading Ext2 Filesystem via Partition Block Device */
static void test_part_device_ext2_mount(void) {
    setup_clean_env();

    /* Format a 3 MiB partition slice inside disk buffer */
    uint64_t part_start_lba = 2048;
    uint64_t part_sectors = 6144;
    size_t part_bytes = (size_t)part_sectors * TEST_SECTOR_SIZE;
    uint8_t* part_slice = g_disk_buffer + (part_start_lba * TEST_SECTOR_SIZE);

    /* Write MBR at sector 0 */
    mbr_sector_t mbr;
    mbr_init(&mbr);
    mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2, (uint32_t)part_start_lba, (uint32_t)part_sectors);
    memcpy(g_disk_buffer, &mbr, sizeof(mbr));

    /* Format ext2 filesystem inside partition slice */
    int err = image_builder_format_ext2(part_slice, part_bytes, 1024, "ZEFITE_PART", true, 1700000000);
    assert(err == EOK);

    /* Mount partition slice directly using virtual block device first to seed files */
    vblk_device_t raw_part_vblk;
    err = vblk_device_create(&raw_part_vblk, "raw_part", part_slice, part_bytes, TEST_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);

    ext2_fs_t seed_fs;
    err = ext2_mount(&raw_part_vblk.base, &seed_fs);
    assert(err == EOK);

    ext2_mkdir(&seed_fs, "/etc", 0755);
    uint32_t f_ino = 0;
    err = ext2_create(&seed_fs, "/etc/hostname", EXT2_S_IFREG | 0644, &f_ino);
    assert(err == EOK);
    const char* hname = "zefite-part-test\n";
    size_t written = 0;
    err = ext2_write_file(&seed_fs, f_ino, 0, hname, strlen(hname), &written);
    assert(err == EOK);

    ext2_sync(&seed_fs);
    ext2_unmount(&seed_fs);
    bcache_flush_device(&raw_part_vblk.base);
    vblk_device_destroy(&raw_part_vblk);

    /* Now wrap the full disk image in a block device */
    vblk_device_t full_disk;
    err = vblk_device_create(&full_disk, "disk0", g_disk_buffer, sizeof(g_disk_buffer), TEST_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);

    /* Probe partitions on disk0 */
    size_t parts_found = 0;
    err = mbr_probe_partitions(&full_disk.base, &parts_found);
    assert(err == EOK);
    assert(parts_found == 1);

    device_t* part_dev = device_acquire_by_name("disk01");
    assert(part_dev != NULL);

    /* Mount ext2 filesystem through the partition device disk01 */
    ext2_fs_t part_fs;
    err = ext2_mount(part_dev, &part_fs);
    assert(err == EOK);
    assert(part_fs.is_mounted);

    /* Resolve and read /etc/hostname through partition device */
    ext2_inode_t r_ino;
    uint32_t r_ino_num = 0;
    err = ext2_resolve_path(&part_fs, "/etc/hostname", &r_ino, &r_ino_num);
    assert(err == EOK);

    char read_buf[64] = {0};
    size_t bytes_read = 0;
    err = ext2_read_file(&part_fs, &r_ino, 0, read_buf, sizeof(read_buf) - 1, &bytes_read);
    assert(err == EOK);
    assert(strcmp(read_buf, hname) == 0);

    ext2_unmount(&part_fs);
    bcache_flush_device(part_dev);
    device_release(part_dev);

    printf("[PASS] test_part_device_ext2_mount\n");
}

int main(void) {
    printf("Starting Zefite OS Partition Block Device Test Suite...\n");

    test_part_device_geometry_and_bounds();
    test_mbr_probe_partitions_on_disk();
    test_ata_mock_buffer_persistence();
    test_part_device_ext2_mount();

    printf("All 4 Partition Block Device tests passed successfully.\n");
    return 0;
}
