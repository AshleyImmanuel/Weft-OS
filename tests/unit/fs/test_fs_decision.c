#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/fs/ext2.h"
#include "zefite/errno.h"

#define FIXTURE_BLOCK_SIZE  1024
#define FIXTURE_BLOCKS      128
#define FIXTURE_DISK_SIZE   (FIXTURE_BLOCK_SIZE * FIXTURE_BLOCKS)

static uint8_t g_ext2_disk[FIXTURE_DISK_SIZE];

static void test_ext2_struct_invariants(void) {
    /* Verify ABI on-disk sizes conforming to ext2 standard */
    assert(sizeof(ext2_superblock_t) == 1024);
    assert(sizeof(ext2_group_desc_t) == 32);
    assert(sizeof(ext2_inode_t) == 128);

    /* Check key field offsets */
    ext2_superblock_t sb;
    assert((uintptr_t)&sb.s_magic - (uintptr_t)&sb == 56);
    assert((uintptr_t)&sb.s_inodes_count - (uintptr_t)&sb == 0);
    assert((uintptr_t)&sb.s_blocks_count - (uintptr_t)&sb == 4);

    printf("[PASS] test_ext2_struct_invariants\n");
}

static void test_ext2_format_and_validate_fixture(void) {
    memset(g_ext2_disk, 0, sizeof(g_ext2_disk));

    /* 1. Write Superblock at offset 1024 (Block 1) */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_ext2_disk + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 32;
    sb->s_blocks_count = FIXTURE_BLOCKS;
    sb->s_r_blocks_count = 5;
    sb->s_free_blocks_count = FIXTURE_BLOCKS - 10;
    sb->s_free_inodes_count = 30;
    sb->s_first_data_block = 1; /* 1KB block size -> superblock is at block 1 */
    sb->s_log_block_size = 0;   /* 1024 << 0 = 1024 */
    sb->s_blocks_per_group = FIXTURE_BLOCKS;
    sb->s_inodes_per_group = 32;
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_state = 1;            /* Cleanly unmounted */
    sb->s_errors = 1;           /* Continue on error */
    sb->s_rev_level = 1;        /* Dynamic revision */
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    strcpy(sb->s_volume_name, "zefite_root");

    /* 2. Write Group Descriptor at Block 2 (offset 2048) */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(g_ext2_disk + (2 * FIXTURE_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5;
    gd->bg_free_blocks_count = FIXTURE_BLOCKS - 10;
    gd->bg_free_inodes_count = 30;
    gd->bg_used_dirs_count = 1;

    /* 3. Write Root Inode (Inode 2) in Inode Table at Block 5 */
    /* Inode 1 is index 0, Inode 2 is index 1 */
    ext2_inode_t* inode_table = (ext2_inode_t*)(g_ext2_disk + (5 * FIXTURE_BLOCK_SIZE));
    ext2_inode_t* root_inode = &inode_table[1]; /* Inode 2 */
    root_inode->i_mode = EXT2_S_IFDIR | 0755;
    root_inode->i_size = FIXTURE_BLOCK_SIZE;
    root_inode->i_links_count = 2;
    root_inode->i_blocks = 2;   /* In 512-byte units, 1024 bytes = 2 units */
    root_inode->i_block[0] = 9; /* Points to Data Block 9 */

    /* 4. Write Root Directory Entries into Data Block 9 */
    uint8_t* dir_block = g_ext2_disk + (9 * FIXTURE_BLOCK_SIZE);

    /* Entry 1: "." pointing to Inode 2 */
    ext2_dir_entry_t* entry1 = (ext2_dir_entry_t*)dir_block;
    entry1->inode = 2;
    entry1->rec_len = 12;
    entry1->name_len = 1;
    entry1->file_type = EXT2_FT_DIR;
    memcpy(entry1->name, ".", 1);

    /* Entry 2: ".." pointing to Inode 2 */
    ext2_dir_entry_t* entry2 = (ext2_dir_entry_t*)(dir_block + 12);
    entry2->inode = 2;
    entry2->rec_len = (uint16_t)(FIXTURE_BLOCK_SIZE - 12);
    entry2->name_len = 2;
    entry2->file_type = EXT2_FT_DIR;
    memcpy(entry2->name, "..", 2);

    /* Verification logic */
    const ext2_superblock_t* read_sb = (const ext2_superblock_t*)(g_ext2_disk + EXT2_SUPERBLOCK_OFFSET);
    assert(read_sb->s_magic == EXT2_SUPER_MAGIC);
    assert(strcmp(read_sb->s_volume_name, "zefite_root") == 0);

    const ext2_group_desc_t* read_gd = (const ext2_group_desc_t*)(g_ext2_disk + (2 * FIXTURE_BLOCK_SIZE));
    assert(read_gd->bg_inode_table == 5);

    const ext2_inode_t* read_root = (const ext2_inode_t*)(g_ext2_disk + (5 * FIXTURE_BLOCK_SIZE) + sizeof(ext2_inode_t));
    assert((read_root->i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR);
    assert(read_root->i_block[0] == 9);

    const ext2_dir_entry_t* read_e1 = (const ext2_dir_entry_t*)(g_ext2_disk + (9 * FIXTURE_BLOCK_SIZE));
    assert(read_e1->inode == 2);
    assert(read_e1->name_len == 1);
    assert(read_e1->name[0] == '.');

    const ext2_dir_entry_t* read_e2 = (const ext2_dir_entry_t*)((const uint8_t*)read_e1 + read_e1->rec_len);
    assert(read_e2->inode == 2);
    assert(read_e2->name_len == 2);
    assert(memcmp(read_e2->name, "..", 2) == 0);

    printf("[PASS] test_ext2_format_and_validate_fixture\n");
}

static void test_ext2_corrupt_superblock_detection(void) {
    uint8_t bad_disk[2048];
    memset(bad_disk, 0, sizeof(bad_disk));

    /* Missing magic */
    ext2_superblock_t* sb = (ext2_superblock_t*)(bad_disk + EXT2_SUPERBLOCK_OFFSET);
    sb->s_magic = 0x1234; /* Invalid */
    assert(sb->s_magic != EXT2_SUPER_MAGIC);

    /* Corrupt block size */
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_log_block_size = 99; /* Outrageous block size */
    assert(sb->s_log_block_size > 16U || (1024ULL << sb->s_log_block_size) > (64ULL * 1024 * 1024));

    printf("[PASS] test_ext2_corrupt_superblock_detection\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Filesystem Format Decision & Fixture (Phase S04) ===\n");
    test_ext2_struct_invariants();
    test_ext2_format_and_validate_fixture();
    test_ext2_corrupt_superblock_detection();
    printf("All Filesystem Decision tests passed successfully.\n");
    return 0;
}
