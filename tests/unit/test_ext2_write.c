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

static uint8_t g_write_disk[DISK_TOTAL_BYTES];
static vblk_device_t g_vblk;
static ext2_fs_t g_fs;

static void setup_writable_ext2_image(void) {
    memset(g_write_disk, 0, sizeof(g_write_disk));

    /* 1. Superblock at offset 1024 */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_write_disk + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 64;
    sb->s_blocks_count = DISK_BLOCK_COUNT;
    sb->s_r_blocks_count = 5;
    sb->s_free_blocks_count = DISK_BLOCK_COUNT - 20;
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
    strcpy(sb->s_volume_name, "zefite_rw");

    /* 2. Group Descriptor at Block 2 */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(g_write_disk + (2 * DISK_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5; /* Spans blocks 5..12 */
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 20;
    gd->bg_free_inodes_count = 62;
    gd->bg_used_dirs_count = 1;

    /* 3. Mark preallocated blocks in block bitmap at Block 3 */
    uint8_t* blk_bitmap = g_write_disk + (3 * DISK_BLOCK_SIZE);
    /* Blocks 0..19 are reserved/used */
    for (int i = 0; i < 20; i++) {
        blk_bitmap[i / 8] |= (1U << (i % 8));
    }

    /* 4. Mark preallocated inodes in inode bitmap at Block 4 */
    uint8_t* ino_bitmap = g_write_disk + (4 * DISK_BLOCK_SIZE);
    ino_bitmap[0] = 0x03; /* Inode 1 and Inode 2 allocated */

    /* 5. Inode Table at Block 5 */
    ext2_inode_t* inode_table = (ext2_inode_t*)(g_write_disk + (5 * DISK_BLOCK_SIZE));
    ext2_inode_t* root_ino = &inode_table[1]; /* Inode 2 */
    root_ino->i_mode = EXT2_S_IFDIR | 0755;
    root_ino->i_size = DISK_BLOCK_SIZE;
    root_ino->i_links_count = 2;
    root_ino->i_blocks = 2;
    root_ino->i_block[0] = 19; /* Block 19 holds root directory */

    /* 6. Root Directory in Block 19 */
    uint8_t* root_dir = g_write_disk + (19 * DISK_BLOCK_SIZE);
    ext2_dir_entry_t* e1 = (ext2_dir_entry_t*)root_dir;
    e1->inode = 2;
    e1->rec_len = 12;
    e1->name_len = 1;
    e1->file_type = EXT2_FT_DIR;
    memcpy(e1->name, ".", 1);

    ext2_dir_entry_t* e2 = (ext2_dir_entry_t*)(root_dir + 12);
    e2->inode = 2;
    e2->rec_len = (uint16_t)(DISK_BLOCK_SIZE - 12);
    e2->name_len = 2;
    e2->file_type = EXT2_FT_DIR;
    memcpy(e2->name, "..", 2);

    device_subsystem_init();
    bcache_init();
    int err = vblk_device_create(&g_vblk, "rw_test_dev", g_write_disk, sizeof(g_write_disk), 512, DEV_FLAG_NONE);
    assert(err == EOK);
}

static void test_ext2_file_creation(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    uint32_t new_ino = 0;
    int err = ext2_create(&g_fs, "/document.txt", 0644, &new_ino);
    assert(err == EOK);
    assert(new_ino >= 11);

    /* Verify directory lookup finds the file */
    ext2_inode_t root_inode;
    assert(ext2_read_inode(&g_fs, 2, &root_inode) == EOK);
    uint32_t found_ino = 0;
    assert(ext2_lookup(&g_fs, &root_inode, "document.txt", &found_ino) == EOK);
    assert(found_ino == new_ino);

    /* Duplicate creation must fail with -EEXIST */
    assert(ext2_create(&g_fs, "/document.txt", 0644, &new_ino) == -EEXIST);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_file_creation\n");
}

static void test_ext2_file_write_and_read_back(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    uint32_t ino = 0;
    assert(ext2_create(&g_fs, "/data.bin", 0644, &ino) == EOK);

    /* Prepare a 2500-byte test pattern spanning 3 blocks */
    uint8_t write_pattern[2500];
    for (size_t i = 0; i < sizeof(write_pattern); i++) {
        write_pattern[i] = (uint8_t)(i ^ 0x5C);
    }

    size_t written = 0;
    int err = ext2_write_file(&g_fs, ino, 0, write_pattern, sizeof(write_pattern), &written);
    assert(err == EOK);
    assert(written == sizeof(write_pattern));

    /* Verify inode metadata */
    ext2_inode_t file_inode;
    assert(ext2_read_inode(&g_fs, ino, &file_inode) == EOK);
    assert(file_inode.i_size == sizeof(write_pattern));
    assert(file_inode.i_blocks >= 6); /* At least 3 blocks * 2 sectors */

    /* Read back and compare bit for bit */
    uint8_t read_pattern[2500];
    memset(read_pattern, 0, sizeof(read_pattern));
    size_t bytes_read = 0;
    err = ext2_read_file(&g_fs, &file_inode, 0, read_pattern, sizeof(read_pattern), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == sizeof(write_pattern));
    assert(memcmp(read_pattern, write_pattern, sizeof(write_pattern)) == 0);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_file_write_and_read_back\n");
}

static void test_ext2_mkdir_and_subfiles(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    int err = ext2_mkdir(&g_fs, "/services", 0755);
    assert(err == EOK);

    /* Verify directory structure */
    ext2_inode_t dir_inode;
    uint32_t dir_ino = 0;
    assert(ext2_resolve_path(&g_fs, "/services", &dir_inode, &dir_ino) == EOK);
    assert((dir_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);
    assert(dir_inode.i_links_count >= 2);

    /* Create subfile inside /services */
    uint32_t conf_ino = 0;
    err = ext2_create(&g_fs, "/services/supervisor.cfg", 0644, &conf_ino);
    assert(err == EOK);

    const char* config_data = "service.autostart = true\nservice.max_restarts = 5\n";
    size_t written = 0;
    err = ext2_write_file(&g_fs, conf_ino, 0, config_data, strlen(config_data), &written);
    assert(err == EOK);
    assert(written == strlen(config_data));

    /* Resolve full path and read back */
    ext2_inode_t resolved_file;
    uint32_t res_ino = 0;
    assert(ext2_resolve_path(&g_fs, "/services/supervisor.cfg", &resolved_file, &res_ino) == EOK);
    assert(res_ino == conf_ino);

    char read_buf[64];
    memset(read_buf, 0, sizeof(read_buf));
    size_t read_bytes = 0;
    assert(ext2_read_file(&g_fs, &resolved_file, 0, read_buf, sizeof(read_buf), &read_bytes) == EOK);
    assert(read_bytes == strlen(config_data));
    assert(strcmp(read_buf, config_data) == 0);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_mkdir_and_subfiles\n");
}

static void test_ext2_indirect_block_writing(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    uint32_t ino = 0;
    assert(ext2_create(&g_fs, "/large.bin", 0644, &ino) == EOK);

    /* Write 15 blocks (15 * 1024 = 15360 bytes), which exercises blocks 0..11 and indirect block 12 */
    static uint8_t large_buf[15 * 1024];
    for (size_t i = 0; i < sizeof(large_buf); i++) {
        large_buf[i] = (uint8_t)(i & 0xFF);
    }

    size_t written = 0;
    int err = ext2_write_file(&g_fs, ino, 0, large_buf, sizeof(large_buf), &written);
    assert(err == EOK);
    assert(written == sizeof(large_buf));

    /* Verify inode has block 12 allocated */
    ext2_inode_t large_inode;
    assert(ext2_read_inode(&g_fs, ino, &large_inode) == EOK);
    assert(large_inode.i_block[12] != 0);

    /* Read back entire large file */
    static uint8_t read_large[15 * 1024];
    memset(read_large, 0, sizeof(read_large));
    size_t read_bytes = 0;
    err = ext2_read_file(&g_fs, &large_inode, 0, read_large, sizeof(read_large), &read_bytes);
    assert(err == EOK);
    assert(read_bytes == sizeof(large_buf));
    assert(memcmp(read_large, large_buf, sizeof(large_buf)) == 0);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_indirect_block_writing\n");
}

static void test_ext2_full_disk_enospc(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    /* Exhaust free blocks count */
    g_fs.group_desc[0].bg_free_blocks_count = 0;

    uint32_t blk = 0;
    assert(ext2_alloc_block(&g_fs, &blk) == -ENOSPC);

    /* Exhaust inodes count */
    g_fs.group_desc[0].bg_free_inodes_count = 0;
    uint32_t ino = 0;
    assert(ext2_alloc_inode(&g_fs, false, &ino) == -ENOSPC);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_full_disk_enospc\n");
}

static void test_ext2_sync_and_remount_persistence(void) {
    setup_writable_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    /* Create file and commit */
    uint32_t ino = 0;
    assert(ext2_create(&g_fs, "/persistent.txt", 0644, &ino) == EOK);
    const char* text = "Persistent Zefite Data";
    size_t written = 0;
    assert(ext2_write_file(&g_fs, ino, 0, text, strlen(text), &written) == EOK);

    /* Sync and unmount */
    assert(ext2_sync(&g_fs) == EOK);
    assert(ext2_unmount(&g_fs) == EOK);

    /* Remount from identical disk image */
    ext2_fs_t new_fs;
    assert(ext2_mount(&g_vblk.base, &new_fs) == EOK);

    ext2_inode_t remount_inode;
    uint32_t remount_ino = 0;
    assert(ext2_resolve_path(&new_fs, "/persistent.txt", &remount_inode, &remount_ino) == EOK);
    assert(remount_ino == ino);

    char read_buf[32];
    memset(read_buf, 0, sizeof(read_buf));
    size_t read_bytes = 0;
    assert(ext2_read_file(&new_fs, &remount_inode, 0, read_buf, sizeof(read_buf), &read_bytes) == EOK);
    assert(strcmp(read_buf, text) == 0);

    ext2_unmount(&new_fs);
    printf("[PASS] test_ext2_sync_and_remount_persistence\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: ext2 Filesystem Write Path (Phase S06) ===\n");
    test_ext2_file_creation();
    test_ext2_file_write_and_read_back();
    test_ext2_mkdir_and_subfiles();
    test_ext2_indirect_block_writing();
    test_ext2_full_disk_enospc();
    test_ext2_sync_and_remount_persistence();
    printf("All ext2 Filesystem Write Path tests passed successfully.\n");
    return 0;
}
