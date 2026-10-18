#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/errno.h"

#define DISK_BLOCK_SIZE     1024
#define DISK_BLOCK_COUNT    256
#define DISK_TOTAL_BYTES    (DISK_BLOCK_SIZE * DISK_BLOCK_COUNT)
#define DISK_SECTOR_SIZE    512
#define DISK_TOTAL_SECTORS  (DISK_TOTAL_BYTES / DISK_SECTOR_SIZE)

static uint8_t g_disk_image[DISK_TOTAL_BYTES];
static vblk_device_t g_vblk;
static ext2_fs_t g_fs;

static void setup_test_ext2_image(void) {
    memset(g_disk_image, 0, sizeof(g_disk_image));

    /* 1. Superblock at offset 1024 (Block 1) */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 64;
    sb->s_blocks_count = DISK_BLOCK_COUNT;
    sb->s_r_blocks_count = 5;
    sb->s_free_blocks_count = DISK_BLOCK_COUNT - 25;
    sb->s_free_inodes_count = 62;
    sb->s_first_data_block = 1;
    sb->s_log_block_size = 0;   /* 1024 bytes per block */
    sb->s_blocks_per_group = DISK_BLOCK_COUNT;
    sb->s_inodes_per_group = 64;
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_state = 1;
    sb->s_errors = 1;
    sb->s_rev_level = 1;
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    strcpy(sb->s_volume_name, "fault_test_ext2");

    /* 2. Group Descriptor Table at Block 2 */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(g_disk_image + (2 * DISK_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5; /* Spans blocks 5..12 */
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 25;
    gd->bg_free_inodes_count = 62;
    gd->bg_used_dirs_count = 1;

    /* 3. Preallocated blocks in block bitmap at Block 3 (blocks 0..24 used) */
    uint8_t* blk_bitmap = g_disk_image + (3 * DISK_BLOCK_SIZE);
    for (int i = 0; i < 25; i++) {
        blk_bitmap[i / 8] |= (1U << (i % 8));
    }

    /* 4. Preallocated inodes in inode bitmap at Block 4 (inodes 1 and 2 used) */
    uint8_t* ino_bitmap = g_disk_image + (4 * DISK_BLOCK_SIZE);
    ino_bitmap[0] = 0x03;

    /* 5. Inode Table at Block 5 */
    ext2_inode_t* inode_table = (ext2_inode_t*)(g_disk_image + (5 * DISK_BLOCK_SIZE));

    /* Root Directory Inode 2 */
    ext2_inode_t* root_ino = &inode_table[1];
    root_ino->i_mode = EXT2_S_IFDIR | 0755;
    root_ino->i_size = DISK_BLOCK_SIZE;
    root_ino->i_links_count = 2;
    root_ino->i_blocks = 2;
    root_ino->i_block[0] = 20; /* Block 20 holds root directory entries */

    /* Regular File Inode 11 */
    const char* sample_data = "Zefite OS Fault Injection Resilience Sample Payload";
    size_t sample_len = strlen(sample_data);
    ext2_inode_t* file_ino = &inode_table[10];
    file_ino->i_mode = EXT2_S_IFREG | 0644;
    file_ino->i_size = (uint32_t)sample_len;
    file_ino->i_links_count = 1;
    file_ino->i_blocks = 2;
    file_ino->i_block[0] = 21; /* Block 21 holds file data */
    memcpy(g_disk_image + (21 * DISK_BLOCK_SIZE), sample_data, sample_len);

    /* 6. Root Directory in Block 20 */
    uint8_t* root_dir = g_disk_image + (20 * DISK_BLOCK_SIZE);
    size_t off = 0;

    /* Entry: "." */
    ext2_dir_entry_t* e1 = (ext2_dir_entry_t*)(root_dir + off);
    e1->inode = 2;
    e1->rec_len = 12;
    e1->name_len = 1;
    e1->file_type = EXT2_FT_DIR;
    memcpy(e1->name, ".", 1);
    off += e1->rec_len;

    /* Entry: ".." */
    ext2_dir_entry_t* e2 = (ext2_dir_entry_t*)(root_dir + off);
    e2->inode = 2;
    e2->rec_len = 12;
    e2->name_len = 2;
    e2->file_type = EXT2_FT_DIR;
    memcpy(e2->name, "..", 2);
    off += e2->rec_len;

    /* Entry: "sample.txt" (Inode 11) */
    ext2_dir_entry_t* e3 = (ext2_dir_entry_t*)(root_dir + off);
    e3->inode = 11;
    e3->rec_len = (uint16_t)(DISK_BLOCK_SIZE - off);
    e3->name_len = 10;
    e3->file_type = EXT2_FT_REG_FILE;
    memcpy(e3->name, "sample.txt", 10);

    /* Initialize subsystems and block device */
    device_subsystem_init();
    bcache_init();
    int err = vblk_device_create(&g_vblk, "vblk_fault_dev", g_disk_image, sizeof(g_disk_image), DISK_SECTOR_SIZE, DEV_FLAG_NONE);
    assert(err == EOK);
}

/* 1. Test Bad Sector Fault Injection */
static void test_bad_sector_fault_injection(void) {
    setup_test_ext2_image();

    /* Mark sectors 50..54 (5 sectors) as bad */
    vblk_device_set_bad_sectors(&g_vblk, 50, 5);
    assert(g_vblk.fault_mode == VBLK_FAULT_BAD_SECTOR);
    assert(g_vblk.bad_lba_start == 50);
    assert(g_vblk.bad_lba_count == 5);

    device_t* dev = &g_vblk.base;
    uint8_t buf[DISK_SECTOR_SIZE];
    memset(buf, 0xEE, sizeof(buf));

    /* Sector 49 (adjacent good sector) must succeed */
    size_t bytes_io = 0;
    int err = device_read(dev, 49 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == EOK);
    assert(bytes_io == DISK_SECTOR_SIZE);

    /* Sector 50 (start of bad range) must fail with -EIO */
    err = device_read(dev, 50 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == -EIO);

    /* Sector 52 (middle of bad range) must fail with -EIO */
    err = device_read(dev, 52 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == -EIO);

    /* Sector 54 (end of bad range) must fail with -EIO */
    err = device_read(dev, 54 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == -EIO);

    /* Sector 55 (adjacent good sector) must succeed */
    err = device_read(dev, 55 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == EOK);
    assert(bytes_io == DISK_SECTOR_SIZE);

    /* Write to bad sector 51 must fail with -EIO */
    err = device_write(dev, 51 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == -EIO);

    /* Write to good sector 48 must succeed */
    err = device_write(dev, 48 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == EOK);

    /* Multi-sector span: 49..52 overlapping bad sector range must fail with -EIO */
    uint8_t multi_buf[DISK_SECTOR_SIZE * 4];
    err = device_read(dev, 49 * DISK_SECTOR_SIZE, multi_buf, sizeof(multi_buf), &bytes_io);
    assert(err == -EIO);

    /* Verify failed operation telemetry count */
    assert(g_vblk.ops_failed_count == 5);

    /* Clear fault and verify sectors 50..54 now succeed */
    vblk_device_set_fault(&g_vblk, VBLK_FAULT_NONE);
    err = device_read(dev, 50 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == EOK);
    err = device_write(dev, 50 * DISK_SECTOR_SIZE, buf, DISK_SECTOR_SIZE, &bytes_io);
    assert(err == EOK);

    printf("[PASS] test_bad_sector_fault_injection\n");
}

/* 2. Test Transient Faults and Auto-Recovery */
static void test_transient_fault_injection(void) {
    setup_test_ext2_image();

    /* Configure 3 transient failures */
    vblk_device_set_transient_fault(&g_vblk, VBLK_FAULT_TRANSIENT, 3);
    assert(g_vblk.fail_countdown == 3);

    device_t* dev = &g_vblk.base;
    uint8_t buf[DISK_SECTOR_SIZE];
    size_t bytes_io = 0;

    /* Op 1: Fails */
    int err = device_read(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EIO);
    assert(g_vblk.fail_countdown == 2);

    /* Op 2: Fails */
    err = device_read(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EIO);
    assert(g_vblk.fail_countdown == 1);

    /* Op 3: Fails */
    err = device_write(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EIO);
    assert(g_vblk.fail_countdown == 0);

    /* Op 4: Auto-healed, succeeds */
    err = device_read(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == EOK);
    assert(g_vblk.fail_countdown == 0);

    /* Op 5: Still healthy */
    err = device_write(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == EOK);

    printf("[PASS] test_transient_fault_injection\n");
}

/* 3. Test Read-Only Protection */
static void test_read_only_protection(void) {
    setup_test_ext2_image();

    /* Mark device as read-only */
    g_vblk.base.flags |= DEV_FLAG_READONLY;

    device_t* dev = &g_vblk.base;
    uint8_t buf[DISK_SECTOR_SIZE];
    memset(buf, 0xCC, sizeof(buf));
    size_t bytes_io = 0;

    /* Direct device write must return -EROFS */
    int err = device_write(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EROFS);

    /* Mount filesystem on read-only device */
    err = ext2_mount(dev, &g_fs);
    assert(err == EOK);
    assert(g_fs.is_mounted);

    /* Attempt to write to a file via ext2 layer must return -EROFS */
    err = ext2_write_file(&g_fs, 11, 0, "Disallowed Modification", 23, &bytes_io);
    assert(err == -EROFS);

    /* Attempt to create a file must return -EROFS */
    uint32_t new_ino = 0;
    err = ext2_create(&g_fs, "/forbidden.txt", EXT2_S_IFREG | 0644, &new_ino);
    assert(err == -EROFS);

    /* Unmount cleanly */
    assert(ext2_unmount(&g_fs) == EOK);

    printf("[PASS] test_read_only_protection\n");
}

/* 4. Test ENOSPC and Boundary Protection */
static void test_enospc_and_boundary_protection(void) {
    setup_test_ext2_image();

    device_t* dev = &g_vblk.base;
    uint8_t buf[DISK_SECTOR_SIZE];
    size_t bytes_io = 0;

    /* Write beyond media capacity must return -ENOSPC */
    uint64_t past_capacity = (uint64_t)DISK_TOTAL_SECTORS * DISK_SECTOR_SIZE;
    int err = device_write(dev, past_capacity, buf, sizeof(buf), &bytes_io);
    assert(err == -ENOSPC);

    /* Read beyond media capacity returns 0 bytes (EOF) */
    err = device_read(dev, past_capacity, buf, sizeof(buf), &bytes_io);
    assert(err == EOK);
    assert(bytes_io == 0);

    /* Mount filesystem */
    err = ext2_mount(dev, &g_fs);
    assert(err == EOK);

    /* Exhaust block bitmap to test filesystem-level ENOSPC */
    uint8_t* blk_bitmap = g_disk_image + (3 * DISK_BLOCK_SIZE);
    memset(blk_bitmap, 0xFF, DISK_BLOCK_COUNT / 8);
    g_fs.sb.s_free_blocks_count = 0;
    g_fs.group_desc[0].bg_free_blocks_count = 0;

    uint32_t allocated_blk = 0;
    err = ext2_alloc_block(&g_fs, &allocated_blk);
    assert(err == -ENOSPC);

    /* Exhaust inode bitmap to test filesystem-level ENOSPC on inodes */
    uint8_t* ino_bitmap = g_disk_image + (4 * DISK_BLOCK_SIZE);
    memset(ino_bitmap, 0xFF, 64 / 8);
    g_fs.sb.s_free_inodes_count = 0;
    g_fs.group_desc[0].bg_free_inodes_count = 0;

    uint32_t allocated_ino = 0;
    err = ext2_alloc_inode(&g_fs, false, &allocated_ino);
    assert(err == -ENOSPC);

    assert(ext2_unmount(&g_fs) == EOK);

    printf("[PASS] test_enospc_and_boundary_protection\n");
}

/* 5. Test Superblock Corruption Resistance */
static void test_superblock_corruption_resistance(void) {
    /* Case A: Invalid Magic Number */
    setup_test_ext2_image();
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_magic = 0xBADC;
    ext2_fs_t bad_fs;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* Case B: Invalid Log Block Size (> 6) */
    setup_test_ext2_image();
    sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_log_block_size = 7;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* Case C: Zero Blocks Count */
    setup_test_ext2_image();
    sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_blocks_count = 0;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* Case D: Zero Inodes Count */
    setup_test_ext2_image();
    sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 0;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* Case E: First Data Block Exceeds Blocks Count */
    setup_test_ext2_image();
    sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_first_data_block = sb->s_blocks_count + 10;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* Case F: Read Error during Superblock Read */
    setup_test_ext2_image();
    vblk_device_set_fault(&g_vblk, VBLK_FAULT_READ_ERROR);
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EIO);

    printf("[PASS] test_superblock_corruption_resistance\n");
}

/* 6. Test Directory Corruption Resistance */
static void test_directory_corruption_resistance(void) {
    /* Case A: Directory entry rec_len == 0 (must return -EIO and not infinite-loop) */
    setup_test_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    uint8_t* root_dir = g_disk_image + (20 * DISK_BLOCK_SIZE);
    ext2_dir_entry_t* e = (ext2_dir_entry_t*)root_dir;
    e->rec_len = 0; /* Malformed length */

    ext2_inode_t out_inode;
    uint32_t out_ino = 0;
    int err = ext2_resolve_path(&g_fs, "/sample.txt", &out_inode, &out_ino);
    assert(err == -EIO);

    assert(ext2_unmount(&g_fs) == EOK);

    /* Case B: Directory entry unaligned rec_len (rec_len % 4 != 0) */
    setup_test_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);
    e = (ext2_dir_entry_t*)root_dir;
    e->rec_len = 9; /* Unaligned */

    err = ext2_resolve_path(&g_fs, "/sample.txt", &out_inode, &out_ino);
    assert(err == -EIO);
    assert(ext2_unmount(&g_fs) == EOK);

    /* Case C: Directory entry rec_len exceeds block size */
    setup_test_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);
    e = (ext2_dir_entry_t*)root_dir;
    e->rec_len = (uint16_t)(DISK_BLOCK_SIZE + 64);

    err = ext2_resolve_path(&g_fs, "/sample.txt", &out_inode, &out_ino);
    assert(err == -EIO);
    assert(ext2_unmount(&g_fs) == EOK);

    /* Case D: Directory entry name_len exceeds rec_len - 8 (overflow attempt) */
    setup_test_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);
    e = (ext2_dir_entry_t*)root_dir;
    e->rec_len = 12;
    e->name_len = 10; /* Exceeds 12 - 8 = 4 */

    err = ext2_resolve_path(&g_fs, "/sample.txt", &out_inode, &out_ino);
    assert(err == -EIO);
    assert(ext2_unmount(&g_fs) == EOK);

    printf("[PASS] test_directory_corruption_resistance\n");
}

/* 7. Test Inode Pointer Out-of-Bounds Corruption Resistance */
static void test_inode_pointer_corruption_resistance(void) {
    /* Case A: Direct block pointer pointing beyond storage capacity */
    setup_test_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t* inode_table = (ext2_inode_t*)(g_disk_image + (5 * DISK_BLOCK_SIZE));
    ext2_inode_t* file_ino = &inode_table[10]; /* Inode 11 */
    file_ino->i_block[0] = DISK_BLOCK_COUNT + 100; /* Way beyond disk blocks */

    uint8_t read_buf[DISK_BLOCK_SIZE];
    size_t bytes_read = 0;
    int err = ext2_read_file(&g_fs, file_ino, 0, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == -EIO);

    /* Case B: Singly indirect block pointer pointing beyond disk */
    file_ino->i_block[0] = 21;
    file_ino->i_block[12] = DISK_BLOCK_COUNT + 50; /* Out-of-bounds indirect block */
    uint32_t phys_block = 0;
    err = ext2_bmap(&g_fs, file_ino, 12, &phys_block);
    assert(err == -EIO);

    /* Case C: Doubly indirect block pointer pointing beyond disk */
    file_ino->i_block[13] = DISK_BLOCK_COUNT + 80;
    uint32_t ptrs_per_blk = DISK_BLOCK_SIZE / sizeof(uint32_t);
    err = ext2_bmap(&g_fs, file_ino, 12 + ptrs_per_blk, &phys_block);
    assert(err == -EIO);

    assert(ext2_unmount(&g_fs) == EOK);

    printf("[PASS] test_inode_pointer_corruption_resistance\n");
}

/* 8. Test Flush Failure and Cache Coherence */
static void test_flush_failure_and_bcache_handling(void) {
    setup_test_ext2_image();

    /* Put a dirty block into bcache */
    bcache_entry_t* entry = NULL;
    int err = bcache_get(&g_vblk.base, 10, &entry);
    assert(err == EOK);
    memset(entry->data, 0x5A, DISK_SECTOR_SIZE);
    bcache_put(entry, true); /* Marked dirty */

    /* Set flush fault */
    vblk_device_set_fault(&g_vblk, VBLK_FAULT_FLUSH_ERROR);

    /* bcache_flush_device must propagate -EIO when hardware flush fails */
    err = bcache_flush_device(&g_vblk.base);
    assert(err == -EIO);
    assert(g_vblk.ops_failed_count >= 1);

    /* Clear fault and verify flush now succeeds */
    vblk_device_set_fault(&g_vblk, VBLK_FAULT_NONE);
    err = bcache_flush_device(&g_vblk.base);
    assert(err == EOK);

    printf("[PASS] test_flush_failure_and_bcache_handling\n");
}

/* 9. Test IOCTL Commands and Telemetry */
static void test_ioctl_telemetry_and_mode_switching(void) {
    setup_test_ext2_image();

    device_t* dev = &g_vblk.base;

    /* Query buffer pointer via IOCTL */
    void* backing_ptr = NULL;
    int err = device_ioctl(dev, VBLK_IOCTL_GET_BUFFER_PTR, &backing_ptr);
    assert(err == EOK);
    assert(backing_ptr == g_disk_image);

    /* Set fault mode to VBLK_FAULT_READ_ERROR via IOCTL */
    vblk_fault_mode_t fmode = VBLK_FAULT_READ_ERROR;
    err = device_ioctl(dev, VBLK_IOCTL_SET_FAULT_MODE, &fmode);
    assert(err == EOK);
    assert(g_vblk.fault_mode == VBLK_FAULT_READ_ERROR);

    uint8_t buf[DISK_SECTOR_SIZE];
    size_t bytes_io = 0;
    err = device_read(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EIO);

    /* Writes still work under VBLK_FAULT_READ_ERROR */
    err = device_write(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == EOK);

    /* Switch fault mode to VBLK_FAULT_WRITE_ERROR via IOCTL */
    fmode = VBLK_FAULT_WRITE_ERROR;
    err = device_ioctl(dev, VBLK_IOCTL_SET_FAULT_MODE, &fmode);
    assert(err == EOK);
    assert(g_vblk.fault_mode == VBLK_FAULT_WRITE_ERROR);

    /* Write now fails */
    err = device_write(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == -EIO);

    /* Read now succeeds */
    err = device_read(dev, 0, buf, sizeof(buf), &bytes_io);
    assert(err == EOK);

    /* Query failed ops count via IOCTL */
    uint32_t failed_ops = 0;
    err = device_ioctl(dev, VBLK_IOCTL_GET_FAILED_OPS, &failed_ops);
    assert(err == EOK);
    assert(failed_ops == 2);

    /* Query flush count via IOCTL */
    uint32_t flush_count = 0;
    err = device_ioctl(dev, VBLK_IOCTL_GET_FLUSH_COUNT, &flush_count);
    assert(err == EOK);

    printf("[PASS] test_ioctl_telemetry_and_mode_switching\n");
}

int main(void) {
    printf("=== Zefite OS Storage Failure Injection & Corruption Resistance Unit Tests ===\n");
    test_bad_sector_fault_injection();
    test_transient_fault_injection();
    test_read_only_protection();
    test_enospc_and_boundary_protection();
    test_superblock_corruption_resistance();
    test_directory_corruption_resistance();
    test_inode_pointer_corruption_resistance();
    test_flush_failure_and_bcache_handling();
    test_ioctl_telemetry_and_mode_switching();
    printf("All storage failure injection tests passed successfully!\n");
    return 0;
}
