#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/errno.h"

#define DISK_BLOCK_SIZE     1024
#define DISK_BLOCK_COUNT    128
#define DISK_TOTAL_BYTES    (DISK_BLOCK_SIZE * DISK_BLOCK_COUNT)

static uint8_t g_disk_image[DISK_TOTAL_BYTES];
static vblk_device_t g_vblk;
static ext2_fs_t g_fs;

static void setup_ext2_image(void) {
    memset(g_disk_image, 0, sizeof(g_disk_image));

    /* 1. Superblock at offset 1024 */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 32;
    sb->s_blocks_count = DISK_BLOCK_COUNT;
    sb->s_r_blocks_count = 5;
    sb->s_free_blocks_count = DISK_BLOCK_COUNT - 15;
    sb->s_free_inodes_count = 28;
    sb->s_first_data_block = 1;
    sb->s_log_block_size = 0;   /* 1024 bytes per block */
    sb->s_blocks_per_group = DISK_BLOCK_COUNT;
    sb->s_inodes_per_group = 32;
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_state = 1;
    sb->s_errors = 1;
    sb->s_rev_level = 1;
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    strcpy(sb->s_volume_name, "zefite_ext2");

    /* 2. Group Descriptor Table at Block 2 */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(g_disk_image + (2 * DISK_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5;
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 15;
    gd->bg_free_inodes_count = 28;
    gd->bg_used_dirs_count = 2; /* Root + /etc */

    /* 3. Inode Table at Block 5..8 (each block holds 8 inodes) */
    ext2_inode_t* inode_table = (ext2_inode_t*)(g_disk_image + (5 * DISK_BLOCK_SIZE));

    /* Root Inode 2 (index 1) */
    ext2_inode_t* root_ino = &inode_table[1];
    root_ino->i_mode = EXT2_S_IFDIR | 0755;
    root_ino->i_size = DISK_BLOCK_SIZE;
    root_ino->i_links_count = 3;
    root_ino->i_blocks = 2;
    root_ino->i_block[0] = 9; /* Block 9 holds root directory entries */

    /* Subdirectory Inode 11 (index 10): /etc */
    ext2_inode_t* etc_ino = &inode_table[10];
    etc_ino->i_mode = EXT2_S_IFDIR | 0755;
    etc_ino->i_size = DISK_BLOCK_SIZE;
    etc_ino->i_links_count = 2;
    etc_ino->i_blocks = 2;
    etc_ino->i_block[0] = 11; /* Block 11 holds /etc directory entries */

    /* Regular File Inode 12 (index 11): /hello.txt */
    const char* hello_text = "Welcome to Zefite OS Ext2 Production Read Path!";
    size_t hello_len = strlen(hello_text);
    ext2_inode_t* file_ino = &inode_table[11];
    file_ino->i_mode = EXT2_S_IFREG | 0644;
    file_ino->i_size = (uint32_t)hello_len;
    file_ino->i_links_count = 1;
    file_ino->i_blocks = 2;
    file_ino->i_block[0] = 10; /* Block 10 holds file data */
    memcpy(g_disk_image + (10 * DISK_BLOCK_SIZE), hello_text, hello_len);

    /* Regular File Inode 13 (index 12): /etc/hostname */
    const char* host_text = "zefite-box";
    size_t host_len = strlen(host_text);
    ext2_inode_t* host_ino = &inode_table[12];
    host_ino->i_mode = EXT2_S_IFREG | 0644;
    host_ino->i_size = (uint32_t)host_len;
    host_ino->i_links_count = 1;
    host_ino->i_blocks = 2;
    host_ino->i_block[0] = 12; /* Block 12 holds file data */
    memcpy(g_disk_image + (12 * DISK_BLOCK_SIZE), host_text, host_len);

    /* Sparse File Inode 14 (index 13): /sparse.dat */
    ext2_inode_t* sparse_ino = &inode_table[13];
    sparse_ino->i_mode = EXT2_S_IFREG | 0644;
    sparse_ino->i_size = 2048; /* 2 blocks long */
    sparse_ino->i_links_count = 1;
    sparse_ino->i_blocks = 0;  /* 0 allocated blocks */
    sparse_ino->i_block[0] = 0;/* Sparse hole */
    sparse_ino->i_block[1] = 0;/* Sparse hole */

    /* 4. Root Directory Entries in Block 9 */
    uint8_t* root_dir = g_disk_image + (9 * DISK_BLOCK_SIZE);
    size_t off = 0;

    /* Entry: "." (Inode 2) */
    ext2_dir_entry_t* e1 = (ext2_dir_entry_t*)(root_dir + off);
    e1->inode = 2;
    e1->rec_len = 12;
    e1->name_len = 1;
    e1->file_type = EXT2_FT_DIR;
    memcpy(e1->name, ".", 1);
    off += e1->rec_len;

    /* Entry: ".." (Inode 2) */
    ext2_dir_entry_t* e2 = (ext2_dir_entry_t*)(root_dir + off);
    e2->inode = 2;
    e2->rec_len = 12;
    e2->name_len = 2;
    e2->file_type = EXT2_FT_DIR;
    memcpy(e2->name, "..", 2);
    off += e2->rec_len;

    /* Entry: "etc" (Inode 11) */
    ext2_dir_entry_t* e3 = (ext2_dir_entry_t*)(root_dir + off);
    e3->inode = 11;
    e3->rec_len = 16;
    e3->name_len = 3;
    e3->file_type = EXT2_FT_DIR;
    memcpy(e3->name, "etc", 3);
    off += e3->rec_len;

    /* Entry: "hello.txt" (Inode 12) */
    ext2_dir_entry_t* e4 = (ext2_dir_entry_t*)(root_dir + off);
    e4->inode = 12;
    e4->rec_len = 20;
    e4->name_len = 9;
    e4->file_type = EXT2_FT_REG_FILE;
    memcpy(e4->name, "hello.txt", 9);
    off += e4->rec_len;

    /* Entry: "sparse.dat" (Inode 14) */
    ext2_dir_entry_t* e5 = (ext2_dir_entry_t*)(root_dir + off);
    e5->inode = 14;
    e5->rec_len = (uint16_t)(DISK_BLOCK_SIZE - off);
    e5->name_len = 10;
    e5->file_type = EXT2_FT_REG_FILE;
    memcpy(e5->name, "sparse.dat", 10);

    /* 5. /etc Directory Entries in Block 11 */
    uint8_t* etc_dir = g_disk_image + (11 * DISK_BLOCK_SIZE);
    off = 0;

    /* Entry: "." */
    ext2_dir_entry_t* etc_e1 = (ext2_dir_entry_t*)(etc_dir + off);
    etc_e1->inode = 11;
    etc_e1->rec_len = 12;
    etc_e1->name_len = 1;
    etc_e1->file_type = EXT2_FT_DIR;
    memcpy(etc_e1->name, ".", 1);
    off += etc_e1->rec_len;

    /* Entry: ".." */
    ext2_dir_entry_t* etc_e2 = (ext2_dir_entry_t*)(etc_dir + off);
    etc_e2->inode = 2;
    etc_e2->rec_len = 12;
    etc_e2->name_len = 2;
    etc_e2->file_type = EXT2_FT_DIR;
    memcpy(etc_e2->name, "..", 2);
    off += etc_e2->rec_len;

    /* Entry: "hostname" (Inode 13) */
    ext2_dir_entry_t* etc_e3 = (ext2_dir_entry_t*)(etc_dir + off);
    etc_e3->inode = 13;
    etc_e3->rec_len = (uint16_t)(DISK_BLOCK_SIZE - off);
    etc_e3->name_len = 8;
    etc_e3->file_type = EXT2_FT_REG_FILE;
    memcpy(etc_e3->name, "hostname", 8);

    /* Setup device and cache */
    device_subsystem_init();
    bcache_init();
    int err = vblk_device_create(&g_vblk, "ext2_test_dev", g_disk_image, sizeof(g_disk_image), 512, DEV_FLAG_NONE);
    assert(err == EOK);
}

static void test_ext2_mount_and_unmount(void) {
    setup_ext2_image();

    int err = ext2_mount(&g_vblk.base, &g_fs);
    assert(err == EOK);
    assert(g_fs.is_mounted);
    assert(g_fs.block_size == 1024);
    assert(g_fs.sectors_per_block == 2);
    assert(g_fs.block_groups_count == 1);
    assert(strcmp(g_fs.sb.s_volume_name, "zefite_ext2") == 0);

    /* Unmount */
    assert(ext2_unmount(&g_fs) == EOK);
    assert(!g_fs.is_mounted);

    printf("[PASS] test_ext2_mount_and_unmount\n");
}

static void test_ext2_mount_corrupted_cases(void) {
    setup_ext2_image();

    /* 1. Invalid Superblock Magic */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_magic = 0xFFFF;
    ext2_fs_t bad_fs;
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* 2. Invalid Block Size Exponent */
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_log_block_size = 10; /* 1MB blocks not supported */
    assert(ext2_mount(&g_vblk.base, &bad_fs) == -EINVAL);

    /* 3. Non-block device mount */
    device_t char_dev;
    memset(&char_dev, 0, sizeof(char_dev));
    strcpy(char_dev.name, "tty0");
    char_dev.dev_class = DEV_CLASS_CHAR;
    assert(ext2_mount(&char_dev, &bad_fs) == -ENOTBLK);

    printf("[PASS] test_ext2_mount_corrupted_cases\n");
}

static void expect_rejected_geometry(int expected) {
    static uint8_t before[DISK_TOTAL_BYTES];
    memcpy(before, g_disk_image, sizeof(before));
    vblk_device_set_fault(&g_vblk, VBLK_FAULT_WRITE_ERROR);
    assert(ext2_mount(&g_vblk.base, &g_fs) == expected);
    assert(!g_fs.is_mounted && !g_vblk.ops_failed_count && !g_vblk.flush_count);
    assert(!memcmp(before, g_disk_image, sizeof(before)));
}

static void test_mount_geometry(void) {
    ext2_superblock_t* sb = (void*)(g_disk_image + EXT2_SUPERBLOCK_OFFSET);
    ext2_group_desc_t* gd = (void*)(g_disk_image + 2 * DISK_BLOCK_SIZE);
    setup_ext2_image();
    sb->s_log_block_size = 3;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_inode_size = 64;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_inode_size = 192;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_blocks_count++;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_first_data_block = 0;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_inodes_count = sb->s_inodes_per_group + 1;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    g_vblk.base.block_info.sector_size = 768;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_blocks_per_group = DISK_BLOCK_SIZE * 8 + 1;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_inodes_per_group = DISK_BLOCK_SIZE * 8 + 1;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    gd->bg_block_bitmap = gd->bg_inode_bitmap;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    gd->bg_inode_table = sb->s_blocks_count - 1;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    gd->bg_inode_bitmap = 2;
    expect_rejected_geometry(-EINVAL);
    setup_ext2_image();
    sb->s_feature_incompat = UINT32_MAX;
    expect_rejected_geometry(-EOPNOTSUPP);
    setup_ext2_image();
    sb->s_feature_ro_compat = UINT32_MAX;
    expect_rejected_geometry(-EOPNOTSUPP);
    setup_ext2_image();
    sb->s_feature_compat = UINT32_MAX;
    expect_rejected_geometry(-EOPNOTSUPP);
    setup_ext2_image();
    sb->s_feature_incompat = EXT2_FEATURE_INCOMPAT_FILETYPE;
    sb->s_inode_size = 256;
    assert(ext2_mount_mode(&g_vblk.base, &g_fs, true) == EOK);
    assert(g_fs.inodes_per_block == 4 && ext2_unmount(&g_fs) == EOK);

    setup_ext2_image();
    sb->s_log_block_size = 1;
    sb->s_first_data_block = 0;
    sb->s_blocks_count = DISK_TOTAL_BYTES / 2048;
    gd = (void*)(g_disk_image + 2048);
    gd->bg_block_bitmap = 2;
    gd->bg_inode_bitmap = 3;
    gd->bg_inode_table = 4;
    assert(ext2_mount_mode(&g_vblk.base, &g_fs, true) == EOK);
    assert(g_fs.block_size == 2048 && g_fs.sectors_per_block == 4);
    assert(ext2_unmount(&g_fs) == EOK);
}

static void test_descriptor_table_round_trip(void) {
    enum { groups = 33, group_blocks = 16, final_blocks = 8,
           blocks = 1 + (groups - 1) * group_blocks + final_blocks };
    static uint8_t image[blocks * DISK_BLOCK_SIZE];
    memset(image, 0, sizeof(image));
    ext2_superblock_t* sb = (void*)(image + EXT2_SUPERBLOCK_OFFSET);
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_first_data_block = 1;
    sb->s_blocks_count = blocks;
    sb->s_blocks_per_group = group_blocks;
    sb->s_inodes_per_group = 8;
    sb->s_inodes_count = groups * 8 - 1;
    sb->s_free_blocks_count = 1;
    ext2_group_desc_t* gd = (void*)(image + 2 * DISK_BLOCK_SIZE);
    for (unsigned i = 0; i < groups; i++) {
        unsigned first = 1 + i * group_blocks;
        gd[i].bg_block_bitmap = i ? first : 4;
        gd[i].bg_inode_bitmap = gd[i].bg_block_bitmap + 1;
        gd[i].bg_inode_table = gd[i].bg_block_bitmap + 2;
        memset(image + gd[i].bg_block_bitmap * DISK_BLOCK_SIZE, 0xff, DISK_BLOCK_SIZE);
    }
    ext2_group_desc_t* last = &gd[groups - 1];
    /* Stale free counts and clear padding bits must not extend the volume. */
    last->bg_free_blocks_count = 2;
    last->bg_free_inodes_count = 1;
    image[last->bg_inode_bitmap * DISK_BLOCK_SIZE] = 0x7f;
    uint8_t* bitmap = image + last->bg_block_bitmap * DISK_BLOCK_SIZE;
    bitmap[0] &= 0x7f;
    bitmap[1] = 0;
    uint8_t* padding = (uint8_t*)(last + 1);
    *padding = 0x5a;
    device_subsystem_init();
    bcache_init();
    assert(vblk_device_create(&g_vblk, "ext2_groups", image, sizeof(image), 512, DEV_FLAG_NONE) == EOK);
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK && g_fs.block_groups_count == groups);
    uint32_t block = 0;
    assert(ext2_alloc_block(&g_fs, &block) == EOK && block == blocks - 1);
    assert(ext2_alloc_block(&g_fs, &block) == -ENOSPC);
    uint32_t inode;
    assert(ext2_alloc_inode(&g_fs, false, &inode) == -ENOSPC);
    assert(ext2_free_block(&g_fs, blocks) == -EINVAL);
    assert(ext2_unmount(&g_fs) == EOK && last->bg_free_blocks_count == 1 && *padding == 0x5a);
    bcache_init();
    assert(ext2_mount_mode(&g_vblk.base, &g_fs, true) == EOK);
    assert(g_fs.group_desc[groups - 1].bg_free_blocks_count == 1 && bitmap[0] == 0xff);
    assert(ext2_unmount(&g_fs) == EOK);
}

static void test_ext2_read_inode_and_bounds(void) {
    setup_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    /* Root Inode 2 */
    ext2_inode_t root_inode;
    assert(ext2_read_inode(&g_fs, 2, &root_inode) == EOK);
    assert((root_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);
    assert(root_inode.i_size == 1024);
    assert(root_inode.i_block[0] == 9);

    /* Inode 0 invalid */
    assert(ext2_read_inode(&g_fs, 0, &root_inode) == -EINVAL);

    /* Inode > s_inodes_count invalid */
    assert(ext2_read_inode(&g_fs, 9999, &root_inode) == -EINVAL);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_read_inode_and_bounds\n");
}

static void test_ext2_lookup_and_dir_traversal(void) {
    setup_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t root_inode;
    assert(ext2_read_inode(&g_fs, 2, &root_inode) == EOK);

    uint32_t ino = 0;
    assert(ext2_lookup(&g_fs, &root_inode, ".", &ino) == EOK && ino == 2);
    assert(ext2_lookup(&g_fs, &root_inode, "..", &ino) == EOK && ino == 2);
    assert(ext2_lookup(&g_fs, &root_inode, "etc", &ino) == EOK && ino == 11);
    assert(ext2_lookup(&g_fs, &root_inode, "hello.txt", &ino) == EOK && ino == 12);
    assert(ext2_lookup(&g_fs, &root_inode, "sparse.dat", &ino) == EOK && ino == 14);

    /* Non-existent file */
    assert(ext2_lookup(&g_fs, &root_inode, "nonexistent.bin", &ino) == -ENOENT);

    /* Lookup on regular file fails with -ENOTDIR */
    ext2_inode_t file_inode;
    assert(ext2_read_inode(&g_fs, 12, &file_inode) == EOK);
    assert(ext2_lookup(&g_fs, &file_inode, "anything", &ino) == -ENOTDIR);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_lookup_and_dir_traversal\n");
}

static void test_ext2_read_file_content(void) {
    setup_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t file_inode;
    assert(ext2_read_inode(&g_fs, 12, &file_inode) == EOK);

    const char* expected = "Welcome to Zefite OS Ext2 Production Read Path!";
    size_t expected_len = strlen(expected);

    /* Full read */
    char buf[128];
    memset(buf, 0, sizeof(buf));
    size_t bytes_read = 0;
    int err = ext2_read_file(&g_fs, &file_inode, 0, buf, sizeof(buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == expected_len);
    assert(strcmp(buf, expected) == 0);

    /* Partial slice read */
    memset(buf, 0, sizeof(buf));
    err = ext2_read_file(&g_fs, &file_inode, 11, buf, 9, &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 9);
    assert(memcmp(buf, "Zefite OS", 9) == 0);

    /* Read past EOF */
    err = ext2_read_file(&g_fs, &file_inode, 1000, buf, 10, &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 0);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_read_file_content\n");
}

static void test_ext2_sparse_file_reading(void) {
    setup_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t sparse_inode;
    assert(ext2_read_inode(&g_fs, 14, &sparse_inode) == EOK);
    assert(sparse_inode.i_size == 2048);

    uint8_t buf[2048];
    memset(buf, 0xFF, sizeof(buf)); /* Fill with non-zero */
    size_t bytes_read = 0;
    int err = ext2_read_file(&g_fs, &sparse_inode, 0, buf, sizeof(buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 2048);

    /* Verify all bytes are filled with zeroes */
    for (size_t i = 0; i < 2048; i++) {
        assert(buf[i] == 0x00);
    }

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_sparse_file_reading\n");
}

static void test_ext2_resolve_path_hierarchy(void) {
    setup_ext2_image();
    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t ino;
    uint32_t ino_num = 0;

    /* Root "/" */
    assert(ext2_resolve_path(&g_fs, "/", &ino, &ino_num) == EOK && ino_num == 2);
    assert(ext2_resolve_path(&g_fs, "///", &ino, &ino_num) == EOK && ino_num == 2);

    /* "/hello.txt" */
    assert(ext2_resolve_path(&g_fs, "/hello.txt", &ino, &ino_num) == EOK && ino_num == 12);

    /* "/etc" */
    assert(ext2_resolve_path(&g_fs, "/etc", &ino, &ino_num) == EOK && ino_num == 11);

    /* Multi-level "/etc/hostname" */
    assert(ext2_resolve_path(&g_fs, "/etc/hostname", &ino, &ino_num) == EOK && ino_num == 13);
    char host_buf[32];
    memset(host_buf, 0, sizeof(host_buf));
    size_t bytes_read = 0;
    assert(ext2_read_file(&g_fs, &ino, 0, host_buf, sizeof(host_buf), &bytes_read) == EOK);
    assert(strcmp(host_buf, "zefite-box") == 0);

    /* Non-existent path */
    assert(ext2_resolve_path(&g_fs, "/etc/shadow", &ino, &ino_num) == -ENOENT);

    /* Path traversing regular file as directory */
    assert(ext2_resolve_path(&g_fs, "/hello.txt/invalid", &ino, &ino_num) == -ENOTDIR);

    /* Relative path rejection */
    assert(ext2_resolve_path(&g_fs, "etc/hostname", &ino, &ino_num) == -EINVAL);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_resolve_path_hierarchy\n");
}

static void test_ext2_corrupted_directory_record(void) {
    setup_ext2_image();

    /* Intentionally corrupt directory entry in Block 9: set rec_len = 0 (infinite loop attack) */
    uint8_t* root_dir = g_disk_image + (9 * DISK_BLOCK_SIZE);
    ext2_dir_entry_t* e = (ext2_dir_entry_t*)root_dir;
    e->rec_len = 0; /* Malformed */

    assert(ext2_mount(&g_vblk.base, &g_fs) == EOK);

    ext2_inode_t root_inode;
    assert(ext2_read_inode(&g_fs, 2, &root_inode) == EOK);

    uint32_t out_ino = 0;
    int err = ext2_lookup(&g_fs, &root_inode, "hello.txt", &out_ino);
    /* Must detect malformed record and return -EIO */
    assert(err == -EIO);

    ext2_unmount(&g_fs);
    printf("[PASS] test_ext2_corrupted_directory_record\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: ext2 Filesystem Read Path (Phase S05) ===\n");
    test_ext2_mount_and_unmount();
    test_ext2_mount_corrupted_cases();
    test_mount_geometry();
    test_descriptor_table_round_trip();
    test_ext2_read_inode_and_bounds();
    test_ext2_lookup_and_dir_traversal();
    test_ext2_read_file_content();
    test_ext2_sparse_file_reading();
    test_ext2_resolve_path_hierarchy();
    test_ext2_corrupted_directory_record();
    printf("All ext2 Filesystem Read Path tests passed successfully.\n");
    return 0;
}
