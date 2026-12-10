#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include "zefite/mbr.h"
#include "zefite/sha256.h"
#include "zefite/image_builder.h"
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/errno.h"

#define TEST_SECTORS        8192  /* 4 MiB test image */
#define TEST_SECTOR_SIZE    512
#define TEST_TOTAL_BYTES    (TEST_SECTORS * TEST_SECTOR_SIZE)
#define TEST_START_LBA      2048
#define TEST_PART_SECTORS   (TEST_SECTORS - TEST_START_LBA)

static uint8_t g_disk_buffer1[TEST_TOTAL_BYTES];
static uint8_t g_disk_buffer2[TEST_TOTAL_BYTES];

/* 1. Test MBR Partition Table Creation and Validation */
static void test_mbr_partition_table(void) {
    mbr_sector_t mbr;
    int err = mbr_init(&mbr);
    assert(err == EOK);
    assert(mbr.signature == MBR_BOOT_SIGNATURE);

    /* Setting partition with invalid index fails */
    assert(mbr_set_partition(&mbr, -1, 0x80, 0x83, 2048, 4096) == -EINVAL);
    assert(mbr_set_partition(&mbr, 4, 0x80, 0x83, 2048, 4096) == -EINVAL);

    /* Setting partition overlapping sector 0 fails */
    assert(mbr_set_partition(&mbr, 0, 0x80, 0x83, 0, 4096) == -EINVAL);

    /* Valid partition setting */
    err = mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, MBR_PARTITION_TYPE_EXT2, 2048, 6144);
    assert(err == EOK);

    mbr_partition_entry_t entry;
    assert(mbr_get_partition(&mbr, 0, &entry) == EOK);
    assert(entry.status == MBR_PARTITION_STATUS_BOOTABLE);
    assert(entry.type == MBR_PARTITION_TYPE_EXT2);
    assert(entry.start_lba == 2048);
    assert(entry.sector_count == 6144);

    /* Validation succeeds */
    assert(mbr_validate(&mbr) == EOK);

    /* Corrupted signature fails validation */
    mbr.signature = 0x1234;
    assert(mbr_validate(&mbr) == -EINVAL);

    printf("[PASS] test_mbr_partition_table\n");
}

/* 2. Test SHA-256 Engine with FIPS 180-4 Standard Vectors */
static void test_sha256_cryptographic_engine(void) {
    uint8_t hash[SHA256_DIGEST_SIZE];
    char hex[SHA256_HEX_STRING_SIZE];

    /* Test Vector 1: Empty string "" */
    sha256_hash("", 0, hash);
    sha256_to_hex(hash, hex);
    assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    /* Test Vector 2: "abc" */
    sha256_hash("abc", 3, hash);
    sha256_to_hex(hash, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    /* Incremental update equivalence */
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, "a", 1);
    sha256_update(&ctx, "b", 1);
    sha256_update(&ctx, "c", 1);
    sha256_final(&ctx, hash);
    sha256_to_hex(hash, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    printf("[PASS] test_sha256_cryptographic_engine\n");
}

/* 3. Test In-Memory Image Creation and Verification */
static void test_image_builder_in_memory_creation(void) {
    image_builder_config_t cfg;
    image_builder_config_init_default(&cfg);
    cfg.total_sectors = TEST_SECTORS;
    cfg.partition_start_lba = TEST_START_LBA;
    cfg.volume_label = "test_vol";

    image_manifest_info_t manifest;
    int err = image_builder_create(&cfg, g_disk_buffer1, sizeof(g_disk_buffer1), &manifest);
    assert(err == EOK);
    assert(manifest.total_sectors == TEST_SECTORS);
    assert(manifest.image_size_bytes == TEST_TOTAL_BYTES);
    assert(manifest.partition_start_lba == TEST_START_LBA);
    assert(manifest.partition_sectors == TEST_PART_SECTORS);
    assert(manifest.partition_type == MBR_PARTITION_TYPE_EXT2);
    assert(strcmp(manifest.volume_label, "test_vol") == 0);
    assert(strlen(manifest.image_sha256) == 64);

    /* Verify via verification API */
    image_manifest_info_t vmanifest;
    err = image_builder_verify(g_disk_buffer1, sizeof(g_disk_buffer1), &vmanifest);
    assert(err == EOK);
    assert(strcmp(vmanifest.image_sha256, manifest.image_sha256) == 0);

    printf("[PASS] test_image_builder_in_memory_creation\n");
}

/* 4. Test Filesystem Hierarchy and Configuration File Population */
static void test_ext2_hierarchy_population(void) {
    /* Mount partition slice directly using virtual block driver */
    uint8_t* part_slice = g_disk_buffer1 + ((uint64_t)TEST_START_LBA * TEST_SECTOR_SIZE);
    size_t part_bytes = (size_t)TEST_PART_SECTORS * TEST_SECTOR_SIZE;

    vblk_device_t vblk;
    device_subsystem_init();
    bcache_init();
    int err = vblk_device_create(&vblk, "test_part_dev", part_slice, part_bytes, TEST_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);

    ext2_fs_t fs;
    err = ext2_mount(&vblk.base, &fs);
    assert(err == EOK);
    assert(fs.is_mounted);

    /* Verify standard directory hierarchy */
    ext2_inode_t ino;
    uint32_t ino_num = 0;
    assert(ext2_resolve_path(&fs, "/boot", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    assert(ext2_resolve_path(&fs, "/etc", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    assert(ext2_resolve_path(&fs, "/bin", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    assert(ext2_resolve_path(&fs, "/dev", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    assert(ext2_resolve_path(&fs, "/var", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    assert(ext2_resolve_path(&fs, "/home", &ino, &ino_num) == EOK);
    assert((ino.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);

    /* Verify /etc/hostname contents */
    assert(ext2_resolve_path(&fs, "/etc/hostname", &ino, &ino_num) == EOK);
    char buf[128] = {0};
    size_t bytes_read = 0;
    assert(ext2_read_file(&fs, &ino, 0, buf, sizeof(buf) - 1, &bytes_read) == EOK);
    assert(strcmp(buf, "zefite-os\n") == 0);

    /* Verify /etc/version contents */
    memset(buf, 0, sizeof(buf));
    assert(ext2_resolve_path(&fs, "/etc/version", &ino, &ino_num) == EOK);
    assert(ext2_read_file(&fs, &ino, 0, buf, sizeof(buf) - 1, &bytes_read) == EOK);
    assert(strcmp(buf, "0.1.0\n") == 0);

    /* Verify /etc/os-release contents */
    memset(buf, 0, sizeof(buf));
    assert(ext2_resolve_path(&fs, "/etc/os-release", &ino, &ino_num) == EOK);
    assert(ext2_read_file(&fs, &ino, 0, buf, sizeof(buf) - 1, &bytes_read) == EOK);
    assert(strstr(buf, "NAME=Zefite OS") != NULL);

    /* Verify /boot/config.txt contents */
    memset(buf, 0, sizeof(buf));
    assert(ext2_resolve_path(&fs, "/boot/config.txt", &ino, &ino_num) == EOK);
    assert(ext2_read_file(&fs, &ino, 0, buf, sizeof(buf) - 1, &bytes_read) == EOK);
    assert(strstr(buf, "console=ttyS0") != NULL);

    assert(ext2_unmount(&fs) == EOK);
    vblk_device_destroy(&vblk);

    printf("[PASS] test_ext2_hierarchy_population\n");
}

/* 5. Test Embedding and Reading Kernel Binary Payload */
static void test_kernel_binary_embedding(void) {
    /* Create a 32 KiB synthetic kernel payload */
    size_t payload_sz = 32 * 1024;
    uint8_t* payload = (uint8_t*)malloc(payload_sz);
    assert(payload != NULL);
    for (size_t i = 0; i < payload_sz; i++) {
        payload[i] = (uint8_t)((i * 37) & 0xFF);
    }

    image_builder_config_t cfg;
    image_builder_config_init_default(&cfg);
    cfg.total_sectors = TEST_SECTORS;
    cfg.partition_start_lba = TEST_START_LBA;
    cfg.kernel_payload = payload;
    cfg.kernel_payload_size = payload_sz;

    image_manifest_info_t manifest;
    int err = image_builder_create(&cfg, g_disk_buffer1, sizeof(g_disk_buffer1), &manifest);
    assert(err == EOK);
    assert(manifest.kernel_size_bytes == payload_sz);
    assert(strlen(manifest.kernel_sha256) == 64);

    /* Verify kernel payload can be extracted bit-exact from mounted filesystem */
    uint8_t* part_slice = g_disk_buffer1 + ((uint64_t)TEST_START_LBA * TEST_SECTOR_SIZE);
    size_t part_bytes = (size_t)TEST_PART_SECTORS * TEST_SECTOR_SIZE;

    vblk_device_t vblk;
    device_subsystem_init();
    bcache_init();
    assert(vblk_device_create(&vblk, "kembed_dev", part_slice, part_bytes, TEST_SECTOR_SIZE, DEV_FLAG_NONE) == EOK);

    ext2_fs_t fs;
    assert(ext2_mount(&vblk.base, &fs) == EOK);

    ext2_inode_t kino;
    uint32_t kino_num = 0;
    assert(ext2_resolve_path(&fs, "/boot/kernel.bin", &kino, &kino_num) == EOK);
    assert(kino.i_size == payload_sz);

    uint8_t* read_payload = (uint8_t*)malloc(payload_sz);
    assert(read_payload != NULL);
    size_t bytes_read = 0;
    assert(ext2_read_file(&fs, &kino, 0, read_payload, payload_sz, &bytes_read) == EOK);
    assert(bytes_read == payload_sz);
    assert(memcmp(payload, read_payload, payload_sz) == 0);

    /* Verify extracted payload SHA-256 matches manifest */
    uint8_t extracted_hash[SHA256_DIGEST_SIZE];
    char extracted_hex[SHA256_HEX_STRING_SIZE];
    sha256_hash(read_payload, payload_sz, extracted_hash);
    sha256_to_hex(extracted_hash, extracted_hex);
    assert(strcmp(extracted_hex, manifest.kernel_sha256) == 0);

    free(payload);
    free(read_payload);
    assert(ext2_unmount(&fs) == EOK);
    vblk_device_destroy(&vblk);

    printf("[PASS] test_kernel_binary_embedding\n");
}

/* 6. Test Deterministic Build Reproducibility (Bit-for-Bit Identity) */
static void test_deterministic_reproducibility(void) {
    image_builder_config_t cfg;
    image_builder_config_init_default(&cfg);
    cfg.total_sectors = TEST_SECTORS;
    cfg.partition_start_lba = TEST_START_LBA;
    cfg.deterministic = true;
    cfg.fixed_timestamp = 1700000000;

    image_manifest_info_t m1;
    image_manifest_info_t m2;

    int err1 = image_builder_create(&cfg, g_disk_buffer1, sizeof(g_disk_buffer1), &m1);
    int err2 = image_builder_create(&cfg, g_disk_buffer2, sizeof(g_disk_buffer2), &m2);

    assert(err1 == EOK);
    assert(err2 == EOK);

    /* Cryptographic hash must be completely identical */
    assert(strcmp(m1.image_sha256, m2.image_sha256) == 0);

    /* Entire byte buffer must be bit-for-bit identical */
    assert(memcmp(g_disk_buffer1, g_disk_buffer2, sizeof(g_disk_buffer1)) == 0);

    printf("[PASS] test_deterministic_reproducibility\n");
}

/* 7. Test Rebuild Variance Isolation (Timestamp Difference Verification) */
static void test_rebuild_variance_isolation(void) {
    image_builder_config_t cfg1;
    image_builder_config_init_default(&cfg1);
    cfg1.total_sectors = TEST_SECTORS;
    cfg1.partition_start_lba = TEST_START_LBA;
    cfg1.deterministic = false;
    cfg1.fixed_timestamp = 1700000000;

    image_builder_config_t cfg2 = cfg1;
    cfg2.fixed_timestamp = 1700000050; /* Different timestamp */

    image_manifest_info_t m1;
    image_manifest_info_t m2;

    assert(image_builder_create(&cfg1, g_disk_buffer1, sizeof(g_disk_buffer1), &m1) == EOK);
    assert(image_builder_create(&cfg2, g_disk_buffer2, sizeof(g_disk_buffer2), &m2) == EOK);

    /* When timestamps differ, image hashes differ */
    assert(strcmp(m1.image_sha256, m2.image_sha256) != 0);

    /* MBR sector 0 must remain identical */
    assert(memcmp(g_disk_buffer1, g_disk_buffer2, 512) == 0);

    printf("[PASS] test_rebuild_variance_isolation\n");
}

/* 8. Test Validation Error Cases */
static void test_image_verify_api(void) {
    image_manifest_info_t vmanifest;

    /* Buffer too small fails */
    assert(image_builder_verify(g_disk_buffer1, 1024, &vmanifest) == -EINVAL);

    /* Corrupted MBR fails */
    uint16_t old_sig = *(uint16_t*)(g_disk_buffer1 + 510);
    *(uint16_t*)(g_disk_buffer1 + 510) = 0x0000;
    assert(image_builder_verify(g_disk_buffer1, sizeof(g_disk_buffer1), &vmanifest) == -EINVAL);
    *(uint16_t*)(g_disk_buffer1 + 510) = old_sig;

    /* Corrupted Ext2 superblock magic fails */
    uint64_t sb_magic_off = ((uint64_t)TEST_START_LBA * TEST_SECTOR_SIZE) + EXT2_SUPERBLOCK_OFFSET + 56;
    uint16_t old_magic = *(uint16_t*)(g_disk_buffer1 + sb_magic_off);
    *(uint16_t*)(g_disk_buffer1 + sb_magic_off) = 0x1111;
    assert(image_builder_verify(g_disk_buffer1, sizeof(g_disk_buffer1), &vmanifest) == -EINVAL);
    *(uint16_t*)(g_disk_buffer1 + sb_magic_off) = old_magic;

    /* Restored image passes */
    assert(image_builder_verify(g_disk_buffer1, sizeof(g_disk_buffer1), &vmanifest) == EOK);

    printf("[PASS] test_image_verify_api\n");
}

static void test_formatter_geometry(void) {
    /* A one-block final group cannot hold its bitmaps and inode table. */
    const size_t bytes = (1 + 8192 + 1) * 1024;
    uint8_t* partition = malloc(bytes);
    assert(partition);
    memset(partition, 0xa5, bytes);
    assert(image_builder_format_ext2(partition, bytes, 1024, NULL, true, 0) == -ENOSPC);
    for (size_t i = 0; i < bytes; i++) assert(partition[i] == 0xa5);
    free(partition);

    assert(image_builder_format_ext2(g_disk_buffer2, sizeof(g_disk_buffer2), 4096, NULL, true, 0) == EOK);
    vblk_device_t dev;
    ext2_fs_t fs;
    device_subsystem_init();
    bcache_init();
    assert(vblk_device_create(&dev, "ext2_4k", g_disk_buffer2, sizeof(g_disk_buffer2),
                              TEST_SECTOR_SIZE, DEV_FLAG_NONE) == EOK);
    assert(ext2_mount(&dev.base, &fs) == EOK && fs.block_size == 4096);
    uint32_t created, resolved;
    ext2_inode_t inode;
    assert(ext2_create(&fs, "/check", EXT2_S_IFREG | 0644, &created) == EOK);
    assert(ext2_unmount(&fs) == EOK);
    bcache_init();
    assert(ext2_mount_mode(&dev.base, &fs, true) == EOK);
    assert(ext2_resolve_path(&fs, "/check", &inode, &resolved) == EOK && resolved == created);
    assert(ext2_unmount(&fs) == EOK);
    vblk_device_destroy(&dev);
}

int main(void) {
    printf("=== Zefite OS Disk Image Builder (Phase S13) Unit Tests ===\n");
    test_mbr_partition_table();
    test_sha256_cryptographic_engine();
    test_image_builder_in_memory_creation();
    test_ext2_hierarchy_population();
    test_kernel_binary_embedding();
    test_deterministic_reproducibility();
    test_rebuild_variance_isolation();
    test_image_verify_api();
    test_formatter_geometry();
    printf("All Image Builder (Phase S13) tests passed successfully!\n");
    return 0;
}
