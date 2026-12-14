#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/vfs.h"
#include "zefite/errno.h"
#include "zefite/syscall.h"
#include "zefite/capability.h"
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/service.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/arch/x86_64/boundary.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[4 * 1024 * 1024] __attribute__((aligned(16)));

static void setup_mock_subsystems(void) {
    static bool initialized = false;
    if (initialized) return;
    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    service_supervisor_init();
    initialized = true;
}

#define DISK_BLOCK_SIZE     1024
#define DISK_BLOCK_COUNT    256
#define DISK_TOTAL_BYTES    (DISK_BLOCK_SIZE * DISK_BLOCK_COUNT)

static uint8_t g_disk0[DISK_TOTAL_BYTES];
static uint8_t g_disk1[DISK_TOTAL_BYTES];
static vblk_device_t g_vblk0;
static vblk_device_t g_vblk1;

static void format_ext2_memory(uint8_t* disk, const char* vol_name) {
    memset(disk, 0, DISK_TOTAL_BYTES);

    /* Superblock at offset 1024 */
    ext2_superblock_t* sb = (ext2_superblock_t*)(disk + EXT2_SUPERBLOCK_OFFSET);
    sb->s_inodes_count = 64;
    sb->s_blocks_count = DISK_BLOCK_COUNT;
    sb->s_r_blocks_count = 5;
    sb->s_free_blocks_count = DISK_BLOCK_COUNT - 20;
    sb->s_free_inodes_count = 62;
    sb->s_first_data_block = 1;
    sb->s_log_block_size = 0;
    sb->s_blocks_per_group = DISK_BLOCK_COUNT;
    sb->s_inodes_per_group = 64;
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_state = 1;
    sb->s_errors = 1;
    sb->s_rev_level = 1;
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    strcpy(sb->s_volume_name, vol_name);

    /* Group Descriptor at Block 2 (offset 2048) */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(disk + 2 * DISK_BLOCK_SIZE);
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5;
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 20;
    gd->bg_free_inodes_count = 62;
    gd->bg_used_dirs_count = 1;

    /* Block allocation bitmap at Block 3 (offset 3072) */
    uint8_t* block_bitmap = disk + 3 * DISK_BLOCK_SIZE;
    for (int i = 0; i < 20; i++) {
        block_bitmap[i / 8] |= (1 << (i % 8));
    }

    /* Inode allocation bitmap at Block 4 (offset 4096) */
    uint8_t* inode_bitmap = disk + 4 * DISK_BLOCK_SIZE;
    inode_bitmap[0] = 0x03; /* Inode 1 and 2 in use */

    /* Root Inode (Inode 2) in Inode Table at Block 5 (offset 5120) */
    ext2_inode_t* inodes = (ext2_inode_t*)(disk + 5 * DISK_BLOCK_SIZE);
    ext2_inode_t* root = &inodes[EXT2_ROOT_INO - 1];
    root->i_mode = EXT2_S_IFDIR | 0755;
    root->i_uid = 0;
    root->i_size = DISK_BLOCK_SIZE;
    root->i_links_count = 2;
    root->i_blocks = 2;
    root->i_block[0] = 10;

    /* Directory Data Block for Root Inode at Block 10 (offset 10240) */
    uint8_t* dir_blk = disk + 10 * DISK_BLOCK_SIZE;
    ext2_dir_entry_t* dot = (ext2_dir_entry_t*)dir_blk;
    dot->inode = EXT2_ROOT_INO;
    dot->rec_len = 12;
    dot->name_len = 1;
    dot->file_type = EXT2_FT_DIR;
    dot->name[0] = '.';
    dot->name[1] = '\0';

    ext2_dir_entry_t* dotdot = (ext2_dir_entry_t*)(dir_blk + 12);
    dotdot->inode = EXT2_ROOT_INO;
    dotdot->rec_len = (uint16_t)(DISK_BLOCK_SIZE - 12);
    dotdot->name_len = 2;
    dotdot->file_type = EXT2_FT_DIR;
    dotdot->name[0] = '.';
    dotdot->name[1] = '.';
    dotdot->name[2] = '\0';
}

static void setup_test_disks(void) {
    format_ext2_memory(g_disk0, "zefite_root");
    format_ext2_memory(g_disk1, "zefite_mnt");

    device_subsystem_init();
    bcache_init();

    int err = vblk_device_create(&g_vblk0, "vblk0", g_disk0, sizeof(g_disk0), 512, DEV_FLAG_NONE);
    assert(err == EOK);
    err = vblk_device_create(&g_vblk1, "vblk1", g_disk1, sizeof(g_disk1), 512, DEV_FLAG_NONE);
    assert(err == EOK);

    vfs_init();
}

static void test_vfs_readonly_mount_rejection(void) {
    setup_test_disks();

    /* 1. Mount root read-write to create initial test fixture */
    int err = vfs_mount("vblk0", "/", "ext2", 0);
    assert(err == EOK);

    vfs_file_t* init_file = NULL;
    err = vfs_open("/existing.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &init_file);
    assert(err == EOK);
    const char* init_data = "Initial data on read-only fixture disk.";
    size_t written = 0;
    err = vfs_write(init_file, init_data, strlen(init_data), &written);
    assert(err == EOK);
    err = vfs_close(init_file);
    assert(err == EOK);

    err = vfs_unmount("/");
    assert(err == EOK);

    /* 2. Mount root with VFS_MNT_RDONLY */
    err = vfs_mount("vblk0", "/", "ext2", VFS_MNT_RDONLY);
    assert(err == EOK);

    /* Read existing file succeeds */
    vfs_file_t* file = NULL;
    err = vfs_open("/existing.txt", VFS_O_RDONLY, 0, &file);
    assert(err == EOK);
    assert(file != NULL);
    err = vfs_close(file);
    assert(err == EOK);

    /* Open existing file for write must fail with -EROFS */
    err = vfs_open("/existing.txt", VFS_O_WRONLY, 0, &file);
    assert(err == -EROFS);

    /* Open existing file for RDWR must fail with -EROFS */
    err = vfs_open("/existing.txt", VFS_O_RDWR, 0, &file);
    assert(err == -EROFS);

    /* Attempt to create new file on read-only mount must fail with -EROFS */
    err = vfs_open("/readonly_create.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == -EROFS);
    assert(file == NULL);

    /* Attempt to open nonexistent file without creat must fail with -ENOENT */
    err = vfs_open("/missing.txt", VFS_O_RDONLY, 0, &file);
    assert(err == -ENOENT);

    /* Attempt to mkdir on read-only mount must fail with -EROFS */
    err = vfs_mkdir("/newdir", 0755);
    assert(err == -EROFS);

    /* Unmount cleanly */
    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_readonly_mount_rejection\n");
}

static void test_readonly_mount_leaves_writable_disk_untouched(void) {
    static uint8_t before[DISK_TOTAL_BYTES];
    setup_test_disks();
    memcpy(before, g_disk0, sizeof(before));
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_WRITE_ERROR);
    assert(vfs_mount("vblk0", "/", "ext2", VFS_MNT_RDONLY) == EOK);
    vfs_node_t* root = NULL;
    assert(vfs_resolve_node("/", &root) == EOK);
    ext2_fs_t* fs = root->mount->fs_data;
    uint32_t block;
    assert(ext2_alloc_block(fs, &block) == -EROFS);
    assert(ext2_free_block(fs, fs->sb.s_first_data_block) == -EROFS);
    assert(ext2_free_inode(fs, EXT2_ROOT_INO) == -EROFS);
    vfs_node_release(root);
    assert(vfs_sync("/") == EOK);
    assert(vfs_unmount("/") == EOK);
    assert(g_vblk0.ops_failed_count == 0 && g_vblk0.flush_count == 0);
    assert(memcmp(before, g_disk0, sizeof(before)) == 0);
}

static int short_clean_marker(device_t* dev, uint64_t offset, const void* buf,
                              size_t count, size_t* written) {
    if (offset == EXT2_SUPERBLOCK_OFFSET && count == sizeof(ext2_superblock_t) &&
        ((const ext2_superblock_t*)buf)->s_state == EXT2_VALID_FS) {
        return vblk_get_ops()->write(dev, offset, buf, count - 1, written);
    }
    return vblk_get_ops()->write(dev, offset, buf, count, written);
}

static int fail_flush_on_clean_marker(device_t* dev, uint64_t offset, const void* buf,
                                      size_t count, size_t* written) {
    if (offset == EXT2_SUPERBLOCK_OFFSET && count == sizeof(ext2_superblock_t) &&
        ((const ext2_superblock_t*)buf)->s_state == EXT2_VALID_FS)
        vblk_device_set_fault((vblk_device_t*)dev, VBLK_FAULT_FLUSH_ERROR);
    return vblk_get_ops()->write(dev, offset, buf, count, written);
}

static void test_ext2_lifecycle_io_errors(void) {
    setup_test_disks();
    const ext2_superblock_t* disk_sb = (const void*)(g_disk0 + EXT2_SUPERBLOCK_OFFSET);
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_WRITE_ERROR);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == -EIO);
    assert(vfs_mount("vblk0", "/", "ext2", VFS_MNT_RDONLY) == EOK);
    assert(vfs_remount("/", 0) == -EIO);
    assert(vfs_mkdir("/blocked", 0755) == -EROFS);
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_NONE);
    assert(vfs_remount("/", 0) == EOK);
    assert(vfs_mkdir("/retained", 0755) == EOK);
    assert(disk_sb->s_state == EXT2_ERROR_FS);

    const ext2_group_desc_t* group = (const void*)(g_disk0 + 2 * DISK_BLOCK_SIZE);
    const size_t bitmap_offset = group->bg_inode_bitmap * DISK_BLOCK_SIZE;
    const uint8_t initial_bits = g_disk0[bitmap_offset + 1];
    vblk_device_set_bad_sectors(&g_vblk0, bitmap_offset / 512, 1);
    assert(vfs_sync("/") == -EIO);
    assert(g_disk0[bitmap_offset + 1] == initial_bits);
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_NONE);
    assert(vfs_sync("/") == EOK);
    assert(g_disk0[bitmap_offset + 1] != initial_bits);

    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_FLUSH_ERROR);
    assert(vfs_sync(NULL) == -EIO);
    assert(vfs_remount("/", VFS_MNT_RDONLY) == -EIO);
    assert(vfs_unmount("/") == -EIO);
    assert(disk_sb->s_state == EXT2_ERROR_FS);
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_NONE);
    device_ops_t short_ops = *vblk_get_ops();
    short_ops.write = short_clean_marker;
    g_vblk0.base.ops = &short_ops;
    assert(vfs_unmount("/") == -EIO);
    assert(disk_sb->s_state == EXT2_ERROR_FS);
    short_ops.write = fail_flush_on_clean_marker;
    assert(vfs_remount("/", VFS_MNT_RDONLY) == -EIO);
    assert(vfs_mkdir("/unsafe", 0755) == -EROFS);
    assert(vfs_sync("/") == -EIO);
    g_vblk0.base.ops = vblk_get_ops();
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_NONE);
    assert(vfs_sync("/") == EOK);
    assert(vfs_mkdir("/still-writable", 0755) == EOK);
    assert(vfs_remount("/", VFS_MNT_RDONLY) == EOK);
    assert(disk_sb->s_state == EXT2_VALID_FS);
    vblk_device_set_fault(&g_vblk0, VBLK_FAULT_WRITE_ERROR);
    uint32_t failed = g_vblk0.ops_failed_count, flushed = g_vblk0.flush_count;
    vfs_stat_t stat;
    assert(vfs_stat("/retained", &stat) == EOK);
    assert(vfs_sync("/") == EOK && vfs_unmount("/") == EOK);
    assert(g_vblk0.ops_failed_count == failed && g_vblk0.flush_count == flushed);
}

static void test_vfs_dynamic_remount(void) {
    setup_test_disks();

    /* 1. Mount root read-only initially */
    int err = vfs_mount("vblk0", "/", "ext2", VFS_MNT_RDONLY);
    assert(err == EOK);

    vfs_file_t* file = NULL;
    err = vfs_open("/remount_test.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == -EROFS);

    /* 2. Remount root as Read-Write */
    err = vfs_remount("/", 0);
    assert(err == EOK);

    /* 3. Now creating and writing must succeed */
    err = vfs_open("/remount_test.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == EOK);
    assert(file != NULL);

    const char* data = "Persistent remount payload verification 98765.";
    size_t data_len = strlen(data);
    size_t written = 0;
    err = vfs_write(file, data, data_len, &written);
    assert(err == EOK);
    assert(written == data_len);

    err = vfs_close(file);
    assert(err == EOK);

    /* 4. Remount back to Read-Only */
    err = vfs_remount("/", VFS_MNT_RDONLY);
    assert(err == EOK);

    /* 5. Creating a new file must fail with -EROFS */
    vfs_file_t* file2 = NULL;
    err = vfs_open("/blocked.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file2);
    assert(err == -EROFS);

    /* 6. Opening existing file for reading must succeed */
    err = vfs_open("/remount_test.txt", VFS_O_RDONLY, 0, &file);
    assert(err == EOK);
    assert(file != NULL);

    char read_buf[128];
    memset(read_buf, 0, sizeof(read_buf));
    size_t bytes_read = 0;
    err = vfs_read(file, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == data_len);
    assert(strcmp(read_buf, data) == 0);

    /* Writing on read-only mount returns -EBADF (not opened for write) or -EROFS */
    err = vfs_write(file, data, data_len, &written);
    assert(err == -EBADF || err == -EROFS);

    err = vfs_close(file);
    assert(err == EOK);

    /* 7. Unmount */
    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_dynamic_remount\n");
}

static void test_vfs_readonly_hardware_device(void) {
    /* Format disk and create a hardware read-only device */
    format_ext2_memory(g_disk0, "zefite_hw_ro");
    device_subsystem_init();
    bcache_init();
    vfs_init();

    vblk_device_t vblk_ro;
    int err = vblk_device_create(&vblk_ro, "vblk_ro", g_disk0, sizeof(g_disk0), 512, DEV_FLAG_READONLY);
    assert(err == EOK);

    /* Mount without VFS_MNT_RDONLY flag: VFS automatically enforces VFS_MNT_RDONLY */
    err = vfs_mount("vblk_ro", "/", "ext2", 0);
    assert(err == EOK);

    /* Attempting to remount read-write must fail with -EROFS */
    err = vfs_remount("/", 0);
    assert(err == -EROFS);

    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_readonly_hardware_device\n");
}

static void test_vfs_submount_hierarchy(void) {
    setup_test_disks();

    /* 1. Mount root filesystem */
    int err = vfs_mount("vblk0", "/", "ext2", 0);
    assert(err == EOK);

    /* 2. Attempt to mount on nonexistent directory must fail with -ENOENT */
    err = vfs_mount("vblk1", "/mnt", "ext2", 0);
    assert(err == -ENOENT);

    /* 3. Create /mnt on root filesystem */
    err = vfs_mkdir("/mnt", 0755);
    assert(err == EOK);

    /* 4. Mount second disk at /mnt */
    err = vfs_mount("vblk1", "/mnt", "ext2", 0);
    assert(err == EOK);

    /* 5. Create a file in the submount */
    vfs_file_t* subfile = NULL;
    err = vfs_open("/mnt/subfile.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &subfile);
    assert(err == EOK);
    assert(subfile != NULL);

    const char* subdata = "Submount ext2 payload data";
    size_t sublen = strlen(subdata);
    size_t written = 0;
    err = vfs_write(subfile, subdata, sublen, &written);
    assert(err == EOK);
    assert(written == sublen);

    err = vfs_close(subfile);
    assert(err == EOK);

    /* 6. Verify nested unmount order enforcement:
       Unmounting root "/" while child "/mnt" is active must return -EBUSY */
    err = vfs_unmount("/");
    assert(err == -EBUSY);

    /* 7. Unmount /mnt first */
    err = vfs_unmount("/mnt");
    assert(err == EOK);

    /* 8. Now unmounting root "/" must succeed */
    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_submount_hierarchy\n");
}

static void test_vfs_busy_unmount_cached_vnodes(void) {
    setup_test_disks();

    int err = vfs_mount("vblk0", "/", "ext2", 0);
    assert(err == EOK);

    /* Create file and close file handle */
    vfs_file_t* file = NULL;
    err = vfs_open("/pinned.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == EOK);
    err = vfs_close(file);
    assert(err == EOK);

    /* Pin vnode directly into active memory */
    vfs_node_t* pinned_node = NULL;
    err = vfs_resolve_node("/pinned.txt", &pinned_node);
    assert(err == EOK);
    assert(pinned_node != NULL);
    assert(pinned_node->refcount > 0);

    /* Unmount must fail with -EBUSY because vnode is actively referenced */
    err = vfs_unmount("/");
    assert(err == -EBUSY);

    /* Release reference */
    vfs_node_release(pinned_node);

    /* Now unmount must succeed */
    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_busy_unmount_cached_vnodes\n");
}

static void assert_left_mount_busy(void) {
    vfs_node_t* node = NULL;
    assert(vfs_resolve_node("/left", &node) == -EBUSY);
    assert(vfs_resolve_node("/left/underlying", &node) == -EBUSY);
    assert(node == NULL);
    assert(vfs_mount("vblk2", "/left", "ext2", VFS_MNT_RDONLY) == -EBUSY);
    assert(vfs_unmount("/left") == -EBUSY);
    assert(vfs_remount("/left", VFS_MNT_RDONLY) == -EBUSY);
    assert(vfs_sync("/left") == -EBUSY);
    assert(vfs_unmount("/") == -EBUSY);
}

static int mount_sibling_during_read(device_t* dev, uint64_t offset, void* buf,
                                     size_t count, size_t* bytes_read) {
    assert(offset == EXT2_SUPERBLOCK_OFFSET && count == sizeof(ext2_superblock_t));
    dev->ops = vblk_get_ops();
    assert_left_mount_busy();
    assert(vfs_mount("vblk2", "/right", "ext2", VFS_MNT_RDONLY) == EOK);
    return dev->ops->read(dev, offset, buf, count, bytes_read);
}

static bool checked_detach_sync;

static int check_busy_during_detach(device_t* dev, uint64_t offset, const void* buf,
                                    size_t count, size_t* written) {
    if (!checked_detach_sync) {
        assert_left_mount_busy();
        checked_detach_sync = true;
    }
    if (offset == EXT2_SUPERBLOCK_OFFSET && count == sizeof(ext2_superblock_t) &&
        ((const ext2_superblock_t*)buf)->s_state == EXT2_VALID_FS) {
        dev->ops = vblk_get_ops();
        assert_left_mount_busy();
        vfs_node_t* sibling;
        assert(vfs_resolve_node("/right", &sibling) == EOK);
        vfs_node_release(sibling);
        return -EIO;
    }
    return vblk_get_ops()->write(dev, offset, buf, count, written);
}

static void test_interleaved_mount_lifetimes(void) {
    setup_test_disks();
    static uint8_t disk2[DISK_TOTAL_BYTES];
    vblk_device_t dev2;
    format_ext2_memory(disk2, "right");
    assert(vblk_device_create(&dev2, "vblk2", disk2, sizeof(disk2), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);
    assert(vfs_mkdir("/left", 0755) == EOK);
    assert(vfs_mkdir("/left/underlying", 0755) == EOK);
    assert(vfs_mkdir("/right", 0755) == EOK);

    device_ops_t ops = *vblk_get_ops();
    ops.read = mount_sibling_during_read;
    g_vblk1.base.ops = &ops;
    assert(vfs_mount("vblk1", "/left", "ext2", 0) == EOK);
    assert(g_vblk1.base.ops == vblk_get_ops());
    vfs_node_t *left, *right;
    assert(vfs_resolve_node("/left", &left) == EOK);
    assert(vfs_resolve_node("/right", &right) == EOK);
    assert(left->mount != right->mount && left->mount->fs_data != right->mount->fs_data);
    assert(((ext2_fs_t*)left->mount->fs_data)->dev == &g_vblk1.base);
    assert(((ext2_fs_t*)right->mount->fs_data)->dev == &dev2.base);
    assert(vfs_unmount("/left") == -EBUSY);
    vfs_node_release(left);
    vfs_node_release(right);

    assert(vfs_mkdir("/left/retained", 0755) == EOK);
    checked_detach_sync = false;
    ops.write = check_busy_during_detach;
    g_vblk1.base.ops = &ops;
    assert(vfs_unmount("/left") == -EIO);
    assert(checked_detach_sync);
    assert(g_vblk1.base.ops == vblk_get_ops());
    vfs_stat_t stat;
    assert(vfs_stat("/left/retained", &stat) == EOK);
    assert(vfs_stat("/left/underlying", &stat) == -ENOENT);
    assert(vfs_unmount("/left") == EOK);
    assert(vfs_stat("/left/underlying", &stat) == EOK);
    assert(vfs_unmount("/right") == EOK);
    assert(vfs_unmount("/") == EOK);
    vblk_device_destroy(&dev2);
}

static void test_vfs_syscall_mount_and_umount(void) {
    setup_mock_subsystems();
    setup_test_disks();

    process_t *proc = process_create("mount_sys_proc", process_get_kernel_process(), aspace_create());
    assert(proc != NULL);
    process_set_current(proc);

    /* 1. Mount via SYS_mount */
    const char* dev = "vblk0";
    const char* mp = "/";
    const char* fs = "ext2";
    int64_t rc = syscall_dispatch(SYS_mount, (uint64_t)dev, (uint64_t)mp, (uint64_t)fs, VFS_MNT_RDONLY, 0, 0);
    assert(rc == 0);

    /* 2. Opening file for write on read-only mount via SYS_open must return -EROFS */
    const char* test_file = "/sys_ro.txt";
    int64_t h = syscall_dispatch(SYS_open, (uint64_t)test_file, VFS_O_CREAT | VFS_O_RDWR, 0644, 0, 0, 0);
    assert(h == -EROFS);

    /* 3. Remount via SYS_mount with VFS_MNT_REMOUNT */
    rc = syscall_dispatch(SYS_mount, 0, (uint64_t)mp, 0, VFS_MNT_REMOUNT, 0, 0);
    assert(rc == 0);

    /* 4. Now SYS_open succeeds */
    h = syscall_dispatch(SYS_open, (uint64_t)test_file, VFS_O_CREAT | VFS_O_RDWR, 0644, 0, 0, 0);
    assert(h >= 0);

    const char* payload = "Syscall mount lifecycle verification";
    int64_t written = syscall_dispatch(SYS_write, (uint64_t)h, (uint64_t)payload, strlen(payload), 0, 0, 0);
    assert(written == (int64_t)strlen(payload));

    int64_t close_rc = syscall_dispatch(SYS_close, (uint64_t)h, 0, 0, 0, 0, 0);
    assert(close_rc == 0);

    /* 5. Unmount via SYS_umount */
    rc = syscall_dispatch(SYS_umount, (uint64_t)mp, 0, 0, 0, 0, 0);
    assert(rc == 0);

    printf("[PASS] test_vfs_syscall_mount_and_umount\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: VFS Mount Lifecycle & Read-Only Enforcement (Phase S08)\n");
    fflush(stdout);
    test_vfs_readonly_mount_rejection();
    test_readonly_mount_leaves_writable_disk_untouched();
    test_ext2_lifecycle_io_errors();
    fflush(stdout);
    test_vfs_dynamic_remount();
    fflush(stdout);
    test_vfs_readonly_hardware_device();
    fflush(stdout);
    test_vfs_submount_hierarchy();
    fflush(stdout);
    test_vfs_busy_unmount_cached_vnodes();
    test_interleaved_mount_lifetimes();
    fflush(stdout);
    test_vfs_syscall_mount_and_umount();
    fflush(stdout);
    printf("All VFS Mount Lifecycle unit tests passed successfully!\n");
    return 0;
}
