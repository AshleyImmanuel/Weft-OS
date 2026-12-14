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
}

#define DISK_BLOCK_SIZE     1024
#define DISK_BLOCK_COUNT    256
#define DISK_TOTAL_BYTES    (DISK_BLOCK_SIZE * DISK_BLOCK_COUNT)

static uint8_t g_vfs_disk[DISK_TOTAL_BYTES];
static vblk_device_t g_vblk;

static void setup_test_ext2_disk(void) {
    memset(g_vfs_disk, 0, sizeof(g_vfs_disk));

    /* 1. Superblock at offset 1024 */
    ext2_superblock_t* sb = (ext2_superblock_t*)(g_vfs_disk + EXT2_SUPERBLOCK_OFFSET);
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
    strcpy(sb->s_volume_name, "zefite_vfs");

    /* 2. Group Descriptor at Block 2 */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(g_vfs_disk + (2 * DISK_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5; /* Spans blocks 5..12 */
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 20;
    gd->bg_free_inodes_count = 62;
    gd->bg_used_dirs_count = 1;

    /* 3. Mark preallocated blocks in block bitmap at Block 3 */
    uint8_t* blk_bitmap = g_vfs_disk + (3 * DISK_BLOCK_SIZE);
    for (int i = 0; i < 20; i++) {
        blk_bitmap[i / 8] |= (1U << (i % 8));
    }

    /* 4. Mark preallocated inodes in inode bitmap at Block 4 */
    uint8_t* ino_bitmap = g_vfs_disk + (4 * DISK_BLOCK_SIZE);
    ino_bitmap[0] = 0x03; /* Inode 1 and Inode 2 allocated */

    /* 5. Inode Table at Block 5 */
    ext2_inode_t* inode_table = (ext2_inode_t*)(g_vfs_disk + (5 * DISK_BLOCK_SIZE));
    ext2_inode_t* root_ino = &inode_table[1]; /* Inode 2 */
    root_ino->i_mode = EXT2_S_IFDIR | 0755;
    root_ino->i_size = DISK_BLOCK_SIZE;
    root_ino->i_links_count = 2;
    root_ino->i_blocks = 2;
    root_ino->i_block[0] = 19; /* Block 19 holds root directory */

    /* 6. Root Directory in Block 19 */
    uint8_t* root_dir = g_vfs_disk + (19 * DISK_BLOCK_SIZE);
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
    int err = vblk_device_create(&g_vblk, "vblk0", g_vfs_disk, sizeof(g_vfs_disk), 512, DEV_FLAG_NONE);
    assert(err == EOK);
}

static void test_vfs_lifecycle_and_drivers(void) {
    int err = vfs_init();
    assert(err == EOK);

    /* Test duplicate driver registration */
    vfs_fs_driver_t duplicate_driver = {
        .name = "ext2",
        .mount = NULL,
        .unmount = NULL
    };
    err = vfs_register_fs(&duplicate_driver);
    assert(err == -EEXIST);

    /* Test invalid driver registration */
    err = vfs_register_fs(NULL);
    assert(err == -EINVAL);

    vfs_fs_driver_t empty_name_driver = {
        .name = "",
        .mount = NULL,
        .unmount = NULL
    };
    err = vfs_register_fs(&empty_name_driver);
    assert(err == -EINVAL);

    printf("[PASS] test_vfs_lifecycle_and_drivers\n");
}

static void test_vfs_mount_and_unmount(void) {
    printf("mount: setup_test_ext2_disk\n"); fflush(stdout);
    setup_test_ext2_disk();
    printf("mount: vfs_init\n"); fflush(stdout);
    vfs_init();

    /* Mount nonexistent device */
    printf("mount: nonexistent_dev\n"); fflush(stdout);
    int err = vfs_mount("nonexistent_dev", "/", "ext2", 0);
    assert(err == -ENODEV);

    /* Mount nonexistent filesystem type */
    printf("mount: nonexistent_fs\n"); fflush(stdout);
    err = vfs_mount("vblk0", "/", "nonexistent_fs", 0);
    assert(err == -ENODEV);

    /* Invalid mount points */
    printf("mount: invalid mount points\n"); fflush(stdout);
    err = vfs_mount("vblk0", "relative/path", "ext2", 0);
    assert(err == -EINVAL);
    err = vfs_mount(NULL, "/", "ext2", 0);
    assert(err == -EINVAL);

    /* Mount root filesystem */
    printf("mount: mounting root filesystem\n"); fflush(stdout);
    err = vfs_mount("vblk0", "/", "ext2", 0);
    printf("mount: root mounted with err=%d\n", err); fflush(stdout);
    assert(err == EOK);

    /* Attempt duplicate mount on same mount point */
    printf("mount: checking duplicate mount\n"); fflush(stdout);
    err = vfs_mount("vblk0", "/", "ext2", 0);
    printf("mount: duplicate mount returned err=%d\n", err); fflush(stdout);
    assert(err == -EBUSY);

    /* Unmount root filesystem */
    printf("mount: unmounting root\n"); fflush(stdout);
    err = vfs_unmount("/");
    printf("mount: unmounted root with err=%d\n", err); fflush(stdout);
    assert(err == EOK);

    /* Attempt unmount on already unmounted path */
    printf("mount: checking duplicate unmount\n"); fflush(stdout);
    err = vfs_unmount("/");
    printf("mount: duplicate unmount returned err=%d\n", err); fflush(stdout);
    assert(err == -ENOENT);

    /* Re-mount for subsequent tests */
    printf("mount: remounting root\n"); fflush(stdout);
    err = vfs_mount("vblk0", "/", "ext2", 0);
    printf("mount: remounted root with err=%d\n", err); fflush(stdout);
    assert(err == EOK);

    printf("[PASS] test_vfs_mount_and_unmount\n");
}

static void test_vfs_open_creat_and_close(void) {
    vfs_file_t* file = NULL;

    /* Open nonexistent file without VFS_O_CREAT must fail with -ENOENT */
    int err = vfs_open("/missing.txt", VFS_O_RDONLY, 0, &file);
    assert(err == -ENOENT);
    assert(file == NULL);

    /* Open with VFS_O_CREAT | VFS_O_RDWR */
    err = vfs_open("/notes.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == EOK);
    assert(file != NULL);
    assert(file->is_open == true);
    assert(file->refcount == 1);
    assert(file->offset == 0);

    /* Open existing file with VFS_O_CREAT | VFS_O_EXCL must fail with -EEXIST */
    vfs_file_t* excl_file = NULL;
    err = vfs_open("/notes.txt", VFS_O_CREAT | VFS_O_EXCL, 0644, &excl_file);
    assert(err == -EEXIST);
    assert(excl_file == NULL);

    /* Close file */
    err = vfs_close(file);
    assert(err == EOK);

    /* Closing already closed file must return -EBADF */
    err = vfs_close(file);
    assert(err == -EBADF);

    /* Closing NULL must return -EINVAL */
    err = vfs_close(NULL);
    assert(err == -EINVAL);

    printf("[PASS] test_vfs_open_creat_and_close\n");
}

static void test_vfs_write_seek_and_read(void) {
    vfs_file_t* file = NULL;
    int err = vfs_open("/notes.txt", VFS_O_RDWR, 0, &file);
    assert(err == EOK);
    assert(file != NULL);

    const char* message = "Zefite Virtual Filesystem Production Test Message 12345.";
    size_t msg_len = strlen(message);
    size_t bytes_written = 0;

    err = vfs_write(file, message, msg_len, &bytes_written);
    assert(err == EOK);
    assert(bytes_written == msg_len);
    assert(file->offset == msg_len);

    /* Attempt to read at EOF */
    char read_buf[128];
    memset(read_buf, 0, sizeof(read_buf));
    size_t bytes_read = 0;
    err = vfs_read(file, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 0);

    /* Seek back to beginning */
    uint64_t new_offset = 999;
    err = vfs_seek(file, 0, VFS_SEEK_SET, &new_offset);
    assert(err == EOK);
    assert(new_offset == 0);
    assert(file->offset == 0);

    /* Read back message */
    err = vfs_read(file, read_buf, sizeof(read_buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == msg_len);
    assert(strcmp(read_buf, message) == 0);

    /* Test SEEK_CUR */
    err = vfs_seek(file, -5, VFS_SEEK_CUR, &new_offset);
    assert(err == EOK);
    assert(new_offset == msg_len - 5);

    /* Test SEEK_END */
    err = vfs_seek(file, 0, VFS_SEEK_END, &new_offset);
    assert(err == EOK);
    assert(new_offset == msg_len);

    /* Test negative seek before start */
    err = vfs_seek(file, -100, VFS_SEEK_SET, &new_offset);
    assert(err == -EINVAL);

    vfs_close(file);
    printf("[PASS] test_vfs_write_seek_and_read\n");
}

static void test_vfs_append_mode(void) {
    vfs_file_t* file = NULL;
    int err = vfs_open("/notes.txt", VFS_O_RDWR | VFS_O_APPEND, 0, &file);
    assert(err == EOK);

    const char* append_text = " [APPENDED]";
    size_t app_len = strlen(append_text);
    size_t written = 0;

    err = vfs_write(file, append_text, app_len, &written);
    assert(err == EOK);
    assert(written == app_len);

    /* Seek to start and read full content */
    vfs_seek(file, 0, VFS_SEEK_SET, NULL);
    char buf[256];
    memset(buf, 0, sizeof(buf));
    size_t total_read = 0;
    err = vfs_read(file, buf, sizeof(buf), &total_read);
    assert(err == EOK);

    const char* expected = "Zefite Virtual Filesystem Production Test Message 12345. [APPENDED]";
    assert(strcmp(buf, expected) == 0);

    vfs_close(file);
    printf("[PASS] test_vfs_append_mode\n");
}

static void test_vfs_mkdir_and_nested_paths(void) {
    /* Create /etc directory */
    int err = vfs_mkdir("/etc", 0755);
    assert(err == EOK);

    /* Create /etc/hosts */
    vfs_file_t* file = NULL;
    err = vfs_open("/etc/hosts", VFS_O_CREAT | VFS_O_RDWR, 0644, &file);
    assert(err == EOK);
    assert(file != NULL);

    const char* hosts_content = "127.0.0.1 localhost\n";
    size_t written = 0;
    err = vfs_write(file, hosts_content, strlen(hosts_content), &written);
    assert(err == EOK);
    assert(written == strlen(hosts_content));

    vfs_close(file);

    /* Reopen and verify reading through directory traversal */
    vfs_file_t* read_file = NULL;
    err = vfs_open("/etc/hosts", VFS_O_RDONLY, 0, &read_file);
    assert(err == EOK);

    char buf[64];
    memset(buf, 0, sizeof(buf));
    size_t read_bytes = 0;
    err = vfs_read(read_file, buf, sizeof(buf), &read_bytes);
    assert(err == EOK);
    assert(strcmp(buf, hosts_content) == 0);

    vfs_close(read_file);
    printf("[PASS] test_vfs_mkdir_and_nested_paths\n");
}

static void test_vfs_stat_query(void) {
    vfs_stat_t st;
    memset(&st, 0, sizeof(st));

    int err = vfs_stat("/etc/hosts", &st);
    assert(err == EOK);
    assert(st.size == 20);
    assert(st.inode_num >= 11);
    assert(st.links_count == 1);

    memset(&st, 0, sizeof(st));
    err = vfs_stat("/etc", &st);
    assert(err == EOK);
    assert(st.mode & EXT2_S_IFDIR);

    /* Stat nonexistent file */
    err = vfs_stat("/nonexistent_path", &st);
    assert(err == -ENOENT);

    printf("[PASS] test_vfs_stat_query\n");
}

static void test_vfs_busy_unmount_protection(void) {
    /* Open /etc/hosts without closing */
    vfs_file_t* file = NULL;
    int err = vfs_open("/etc/hosts", VFS_O_RDONLY, 0, &file);
    assert(err == EOK);
    assert(file != NULL);

    /* Unmount must fail with -EBUSY */
    err = vfs_unmount("/");
    assert(err == -EBUSY);

    /* Close file and unmount successfully */
    err = vfs_close(file);
    assert(err == EOK);

    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_busy_unmount_protection\n");
}

static void test_vfs_syscall_integration(void) {
    setup_mock_subsystems();
    setup_test_ext2_disk();
    int err = vfs_mount("vblk0", "/", "ext2", 0);
    assert(err == EOK);

    process_t *proc = process_create("vfs_test_proc", process_get_kernel_process(), aspace_create());
    assert(proc != NULL);
    process_set_current(proc);

    /* 1. Open file with SYS_open */
    const char *path = "/test_sys.txt";
    int64_t h = syscall_dispatch(SYS_open, (uint64_t)path, VFS_O_CREAT | VFS_O_RDWR, 0644, 0, 0, 0);
    assert(h >= 0);

    /* 2. Write data using SYS_write */
    const char *payload = "Syscall capability VFS wiring payload test";
    size_t payload_len = strlen(payload);
    int64_t written = syscall_dispatch(SYS_write, (uint64_t)h, (uint64_t)payload, payload_len, 0, 0, 0);
    assert(written == (int64_t)payload_len);

    /* 3. Close file via SYS_close */
    int64_t close_rc = syscall_dispatch(SYS_close, (uint64_t)h, 0, 0, 0, 0, 0);
    assert(close_rc == 0);

    /* 4. Ensure handle cannot be written after close */
    written = syscall_dispatch(SYS_write, (uint64_t)h, (uint64_t)payload, payload_len, 0, 0, 0);
    assert(written == -EBADF);

    /* 5. Re-open file with SYS_open as VFS_O_RDONLY */
    h = syscall_dispatch(SYS_open, (uint64_t)path, VFS_O_RDONLY, 0, 0, 0, 0);
    assert(h >= 0);

    /* 6. Verify right escalation prevention: attempting write on RDONLY handle fails with -EPERM */
    written = syscall_dispatch(SYS_write, (uint64_t)h, (uint64_t)payload, payload_len, 0, 0, 0);
    assert(written == -EPERM);

    /* 7. Read back contents using SYS_read */
    char read_buf[64];
    memset(read_buf, 0, sizeof(read_buf));
    int64_t read_bytes = syscall_dispatch(SYS_read, (uint64_t)h, (uint64_t)read_buf, payload_len, 0, 0, 0);
    assert(read_bytes == (int64_t)payload_len);
    assert(memcmp(read_buf, payload, payload_len) == 0);

    /* 8. Close read handle */
    close_rc = syscall_dispatch(SYS_close, (uint64_t)h, 0, 0, 0, 0, 0);
    assert(close_rc == 0);

    /* Clean up mount */
    err = vfs_unmount("/");
    assert(err == EOK);

    printf("[PASS] test_vfs_syscall_integration\n");
}

struct fs06_inflight_ctx {
    vfs_file_t *target_file;
    int close_calls;
    int read_calls;
    uint32_t observed_ref_during_read;
};

static int fs06_hook_read(vfs_node_t *node, uint64_t offset, void *buf, size_t count, size_t *bytes_read) {
    (void)offset;
    struct fs06_inflight_ctx *ctx = (struct fs06_inflight_ctx *)node->internal_data;
    ctx->read_calls++;
    ctx->observed_ref_during_read = vfs_file_get_ref_count(ctx->target_file);
    /* Simulate concurrent last-holder close arriving mid-read */
    assert(vfs_close(ctx->target_file) == EOK);
    /* Underlying node must stay open until vfs_read completes */
    assert(ctx->close_calls == 0);
    size_t n = (count < 4) ? count : 4;
    memcpy(buf, "FS06", n);
    *bytes_read = n;
    return EOK;
}

static int fs06_hook_close(vfs_node_t *node) {
    struct fs06_inflight_ctx *ctx = (struct fs06_inflight_ctx *)node->internal_data;
    ctx->close_calls++;
    return EOK;
}

static const vfs_node_ops_t fs06_hook_ops = {
    .read = fs06_hook_read,
    .close = fs06_hook_close
};

static void test_vfs_shared_description_and_inflight_close(void) {
    int err = vfs_mount("vblk0", "/", "ext2", 0);
    assert(err == EOK);

    /* Shared open file description cloned via vfs_file_ref across interleaved ops */
    vfs_file_t *f1 = NULL;
    assert(vfs_open("/shared_io.bin", VFS_O_CREAT | VFS_O_RDWR, 0644, &f1) == EOK);
    assert(vfs_file_ref(f1) == EOK);
    assert(vfs_file_get_ref_count(f1) == 2);

    size_t n = 0;
    assert(vfs_write(f1, "AAAA", 4, &n) == EOK && n == 4);
    assert(vfs_write(f1, "BBBB", 4, &n) == EOK && n == 4);
    uint64_t pos = 0;
    assert(vfs_seek(f1, -4, VFS_SEEK_CUR, &pos) == EOK && pos == 4);
    char chunk[16];
    memset(chunk, 0, sizeof(chunk));
    assert(vfs_read(f1, chunk, 4, &n) == EOK && n == 4);
    assert(memcmp(chunk, "BBBB", 4) == 0);

    /* Drop cloned handle; file stays open via original ref */
    assert(vfs_close(f1) == EOK);
    assert(vfs_file_get_ref_count(f1) == 1);

    /* Overflowing SEEK_CUR / SEEK_END must fail cleanly with -EINVAL */
    assert(vfs_seek(f1, INT64_MAX, VFS_SEEK_SET, &pos) == EOK);
    assert(vfs_seek(f1, 10, VFS_SEEK_CUR, &pos) == -EINVAL);
    assert(vfs_seek(f1, -100, VFS_SEEK_END, &pos) == -EINVAL);

    assert(vfs_close(f1) == EOK);
    assert(vfs_file_get_ref_count(f1) == 0);
    assert(vfs_seek(f1, 0, VFS_SEEK_SET, &pos) == -EBADF);

    /* In-flight vfs_read retains file across concurrent vfs_close until I/O finishes */
    vfs_node_t *hook_node = vfs_node_alloc();
    assert(hook_node != NULL);
    struct fs06_inflight_ctx ctx = { .target_file = NULL, .close_calls = 0, .read_calls = 0, .observed_ref_during_read = 0 };
    hook_node->type = VFS_NODE_FILE;
    hook_node->size = 4;
    hook_node->ops = &fs06_hook_ops;
    hook_node->internal_data = &ctx;

    vfs_file_t *hook_file = NULL;
    assert(vfs_file_alloc(hook_node, VFS_O_RDONLY, &hook_file) == EOK);
    ctx.target_file = hook_file;

    memset(chunk, 0, sizeof(chunk));
    assert(vfs_read(hook_file, chunk, 4, &n) == EOK);
    assert(n == 4 && memcmp(chunk, "FS06", 4) == 0);
    assert(ctx.read_calls == 1);
    assert(ctx.observed_ref_during_read == 2);
    assert(ctx.close_calls == 1);
    assert(vfs_file_get_ref_count(hook_file) == 0);
    assert(vfs_read(hook_file, chunk, 4, &n) == -EBADF);

    assert(vfs_unmount("/") == EOK);
    printf("[PASS] test_vfs_shared_description_and_inflight_close\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Virtual Filesystem (VFS) & Dispatch (Phase S07)\n");
    fflush(stdout);
    test_vfs_lifecycle_and_drivers();
    fflush(stdout);
    test_vfs_mount_and_unmount();
    fflush(stdout);
    test_vfs_open_creat_and_close();
    fflush(stdout);
    test_vfs_write_seek_and_read();
    fflush(stdout);
    test_vfs_append_mode();
    fflush(stdout);
    test_vfs_mkdir_and_nested_paths();
    fflush(stdout);
    test_vfs_stat_query();
    fflush(stdout);
    test_vfs_busy_unmount_protection();
    fflush(stdout);
    test_vfs_syscall_integration();
    fflush(stdout);
    test_vfs_shared_description_and_inflight_close();
    fflush(stdout);
    printf("All VFS unit tests passed successfully!\n");
    return 0;
}
