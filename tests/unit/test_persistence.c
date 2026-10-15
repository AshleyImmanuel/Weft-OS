#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/drivers/vblk.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/vfs.h"
#include "zefite/errno.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define DISK_BLOCK_SIZE     1024
#define DISK_BLOCK_COUNT    256
#define DISK_TOTAL_BYTES    (DISK_BLOCK_SIZE * DISK_BLOCK_COUNT)

static uint8_t g_persistent_disk[DISK_TOTAL_BYTES];

static void setup_clean_ext2_disk(uint8_t* disk_buf, size_t disk_bytes) {
    assert(disk_bytes >= DISK_TOTAL_BYTES);
    memset(disk_buf, 0, disk_bytes);

    /* 1. Superblock at Block 1 (offset 1024) */
    ext2_superblock_t* sb = (ext2_superblock_t*)(disk_buf + EXT2_SUPERBLOCK_OFFSET);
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
    sb->s_state = EXT2_VALID_FS;
    sb->s_errors = 1;
    sb->s_rev_level = 1;
    sb->s_first_ino = 11;
    sb->s_inode_size = 128;
    sb->s_mnt_count = 0;
    strcpy(sb->s_volume_name, "zefite_pers");

    /* 2. Group Descriptor at Block 2 (offset 2048) */
    ext2_group_desc_t* gd = (ext2_group_desc_t*)(disk_buf + (2 * DISK_BLOCK_SIZE));
    gd->bg_block_bitmap = 3;
    gd->bg_inode_bitmap = 4;
    gd->bg_inode_table = 5; /* Inodes 1..64 occupy blocks 5..12 */
    gd->bg_free_blocks_count = DISK_BLOCK_COUNT - 20;
    gd->bg_free_inodes_count = 62;
    gd->bg_used_dirs_count = 1;

    /* 3. Mark preallocated blocks in block bitmap at Block 3 */
    uint8_t* blk_bitmap = disk_buf + (3 * DISK_BLOCK_SIZE);
    /* Blocks 0..19 are reserved/used */
    for (int i = 0; i < 20; i++) {
        blk_bitmap[i / 8] |= (1U << (i % 8));
    }

    /* 4. Mark preallocated inodes in inode bitmap at Block 4 */
    uint8_t* ino_bitmap = disk_buf + (4 * DISK_BLOCK_SIZE);
    ino_bitmap[0] = 0x03; /* Inode 1 (bad block) and Inode 2 (root dir) allocated */

    /* 5. Inode Table at Block 5: Root Inode (Inode 2, index 1) */
    ext2_inode_t* inode_table = (ext2_inode_t*)(disk_buf + (5 * DISK_BLOCK_SIZE));
    ext2_inode_t* root_ino = &inode_table[1];
    root_ino->i_mode = EXT2_S_IFDIR | 0755;
    root_ino->i_size = DISK_BLOCK_SIZE;
    root_ino->i_links_count = 2;
    root_ino->i_blocks = 2; /* 2 x 512-byte sectors = 1024 bytes */
    root_ino->i_block[0] = 9;

    /* 6. Root Directory Entries in Block 9 */
    uint8_t* root_dir = disk_buf + (9 * DISK_BLOCK_SIZE);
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
}

static void simulate_cold_power_cycle(void) {
    /* Wipe all volatile kernel state across all storage and filesystem subsystems */
    device_subsystem_init();
    bcache_init();
    vfs_init();
}

static size_t count_bitmap_set_bits(const uint8_t* bitmap, size_t total_bits) {
    size_t count = 0;
    for (size_t i = 0; i < total_bits; i++) {
        if (bitmap[i / 8] & (1U << (i % 8))) {
            count++;
        }
    }
    return count;
}

static void test_multigeneration_reboot_persistence(void) {
    setup_clean_ext2_disk(g_persistent_disk, sizeof(g_persistent_disk));

    /* Generation 1: Cold Boot & Initial Hierarchy Creation */
    simulate_cold_power_cycle();

    vblk_device_t vdev1;
    assert(vblk_device_create(&vdev1, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    /* Create nested directories */
    assert(vfs_mkdir("/etc", 0755) == EOK);
    assert(vfs_mkdir("/var", 0755) == EOK);
    assert(vfs_mkdir("/var/log", 0755) == EOK);
    assert(vfs_mkdir("/data", 0755) == EOK);
    assert(vfs_mkdir("/data/nested", 0755) == EOK);

    /* Write configuration and release files */
    const char* os_release_text = "NAME=Zefite OS\nVERSION=1.0\nID=zefite\nPRETTY_NAME=\"Zefite Production OS\"\n";
    vfs_file_t* f1 = NULL;
    assert(vfs_open("/etc/os-release", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f1) == EOK);
    size_t written = 0;
    assert(vfs_write(f1, os_release_text, strlen(os_release_text), &written) == EOK);
    assert(written == strlen(os_release_text));
    assert(vfs_close(f1) == EOK);

    const char* sysctl_text = "fs.file-max=65536\nkernel.panic=1\n";
    vfs_file_t* f2 = NULL;
    assert(vfs_open("/etc/sysctl.conf", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f2) == EOK);
    assert(vfs_write(f2, sysctl_text, strlen(sysctl_text), &written) == EOK);
    assert(vfs_close(f2) == EOK);

    /* Write initial boot log */
    const char* gen1_log = "[GEN-1] Cold boot generation 1 initialization complete.\n";
    vfs_file_t* f3 = NULL;
    assert(vfs_open("/var/log/boot.log", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f3) == EOK);
    assert(vfs_write(f3, gen1_log, strlen(gen1_log), &written) == EOK);
    assert(vfs_close(f3) == EOK);

    /* Write document in nested folder */
    const char* doc_text = "Persistence verified across cold reboot cycles.\n";
    vfs_file_t* f4 = NULL;
    assert(vfs_open("/data/nested/doc.txt", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f4) == EOK);
    assert(vfs_write(f4, doc_text, strlen(doc_text), &written) == EOK);
    assert(vfs_close(f4) == EOK);

    /* Write multi-block binary payload (2048 bytes across 2 data blocks) */
    uint8_t payload_gen1[2048];
    for (size_t i = 0; i < sizeof(payload_gen1); i++) {
        payload_gen1[i] = (uint8_t)((i * 37) ^ 0x5C);
    }
    vfs_file_t* f5 = NULL;
    assert(vfs_open("/data/multi_block.bin", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f5) == EOK);
    assert(vfs_write(f5, payload_gen1, sizeof(payload_gen1), &written) == EOK);
    assert(written == sizeof(payload_gen1));
    assert(vfs_close(f5) == EOK);

    /* Sync and unmount cleanly */
    assert(vfs_sync("/") == EOK);
    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev1) == EOK);

    /* ------------------------------------------------------------- */
    /* Generation 2: Cold Reboot, Integrity Verification & Mutation  */
    /* ------------------------------------------------------------- */
    simulate_cold_power_cycle();

    vblk_device_t vdev2;
    assert(vblk_device_create(&vdev2, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    /* Superblock telemetry: mount count must have reached 2 */
    ext2_superblock_t* on_disk_sb = (ext2_superblock_t*)(g_persistent_disk + EXT2_SUPERBLOCK_OFFSET);
    assert(on_disk_sb->s_mnt_count == 2);
    assert(on_disk_sb->s_state == EXT2_ERROR_FS); /* Active/mounted state */

    /* Verify Gen-1 files bit-for-bit */
    char read_buf[256];
    size_t bytes_read = 0;

    vfs_file_t* rf1 = NULL;
    assert(vfs_open("/etc/os-release", VFS_O_RDONLY, 0, &rf1) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(rf1, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(os_release_text));
    assert(strcmp(read_buf, os_release_text) == 0);
    assert(vfs_close(rf1) == EOK);

    vfs_file_t* rf2 = NULL;
    assert(vfs_open("/etc/sysctl.conf", VFS_O_RDONLY, 0, &rf2) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(rf2, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(sysctl_text));
    assert(strcmp(read_buf, sysctl_text) == 0);
    assert(vfs_close(rf2) == EOK);

    vfs_file_t* rf3 = NULL;
    assert(vfs_open("/var/log/boot.log", VFS_O_RDONLY, 0, &rf3) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(rf3, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(gen1_log));
    assert(strcmp(read_buf, gen1_log) == 0);
    assert(vfs_close(rf3) == EOK);

    vfs_file_t* rf4 = NULL;
    assert(vfs_open("/data/nested/doc.txt", VFS_O_RDONLY, 0, &rf4) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(rf4, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(doc_text));
    assert(strcmp(read_buf, doc_text) == 0);
    assert(vfs_close(rf4) == EOK);

    /* Verify multi-block binary file */
    vfs_file_t* rf5 = NULL;
    assert(vfs_open("/data/multi_block.bin", VFS_O_RDONLY, 0, &rf5) == EOK);
    uint8_t read_payload[2048];
    assert(vfs_read(rf5, read_payload, sizeof(read_payload), &bytes_read) == EOK);
    assert(bytes_read == sizeof(payload_gen1));
    assert(memcmp(read_payload, payload_gen1, sizeof(payload_gen1)) == 0);
    assert(vfs_close(rf5) == EOK);

    /* Stat verification */
    vfs_stat_t st;
    assert(vfs_stat("/data/multi_block.bin", &st) == EOK);
    assert(st.size == 2048);
    assert(st.mode == (EXT2_S_IFREG | 0644));

    /* Apply Generation 2 Mutations */
    /* 1. Append to boot log */
    const char* gen2_log = "[GEN-2] Cold boot generation 2 verified and operational.\n";
    vfs_file_t* af = NULL;
    assert(vfs_open("/var/log/boot.log", VFS_O_WRONLY | VFS_O_APPEND, 0644, &af) == EOK);
    assert(vfs_write(af, gen2_log, strlen(gen2_log), &written) == EOK);
    assert(written == strlen(gen2_log));
    assert(vfs_close(af) == EOK);

    /* 2. Create new file in /data/nested */
    const char* gen2_audit = "Audit: Gen-2 operational.\n";
    vfs_file_t* gf = NULL;
    assert(vfs_open("/data/nested/gen2_audit.log", VFS_O_CREAT | VFS_O_WRONLY, 0644, &gf) == EOK);
    assert(vfs_write(gf, gen2_audit, strlen(gen2_audit), &written) == EOK);
    assert(vfs_close(gf) == EOK);

    /* 3. Create /etc/hosts */
    const char* hosts_text = "127.0.0.1 localhost\n::1 localhost\n";
    vfs_file_t* hf = NULL;
    assert(vfs_open("/etc/hosts", VFS_O_CREAT | VFS_O_WRONLY, 0644, &hf) == EOK);
    assert(vfs_write(hf, hosts_text, strlen(hosts_text), &written) == EOK);
    assert(vfs_close(hf) == EOK);

    /* Sync and unmount */
    assert(vfs_sync("/") == EOK);
    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev2) == EOK);

    /* ------------------------------------------------------------- */
    /* Generation 3: Second Reboot & Bitmap Consistency Audit        */
    /* ------------------------------------------------------------- */
    simulate_cold_power_cycle();

    vblk_device_t vdev3;
    assert(vblk_device_create(&vdev3, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    assert(on_disk_sb->s_mnt_count == 3);

    /* Verify concatenated boot log */
    vfs_file_t* vf_log = NULL;
    assert(vfs_open("/var/log/boot.log", VFS_O_RDONLY, 0, &vf_log) == EOK);
    char full_log[512];
    memset(full_log, 0, sizeof(full_log));
    assert(vfs_read(vf_log, full_log, sizeof(full_log) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(gen1_log) + strlen(gen2_log));
    assert(strstr(full_log, "[GEN-1]") != NULL);
    assert(strstr(full_log, "[GEN-2]") != NULL);
    assert(vfs_close(vf_log) == EOK);

    /* Verify Gen-2 newly created files */
    vfs_file_t* vf_audit = NULL;
    assert(vfs_open("/data/nested/gen2_audit.log", VFS_O_RDONLY, 0, &vf_audit) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(vf_audit, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(strcmp(read_buf, gen2_audit) == 0);
    assert(vfs_close(vf_audit) == EOK);

    vfs_file_t* vf_hosts = NULL;
    assert(vfs_open("/etc/hosts", VFS_O_RDONLY, 0, &vf_hosts) == EOK);
    memset(read_buf, 0, sizeof(read_buf));
    assert(vfs_read(vf_hosts, read_buf, sizeof(read_buf) - 1, &bytes_read) == EOK);
    assert(strcmp(read_buf, hosts_text) == 0);
    assert(vfs_close(vf_hosts) == EOK);

    /* Verify Gen-1 files are still undisturbed */
    vfs_file_t* vf_bin = NULL;
    assert(vfs_open("/data/multi_block.bin", VFS_O_RDONLY, 0, &vf_bin) == EOK);
    assert(vfs_read(vf_bin, read_payload, sizeof(read_payload), &bytes_read) == EOK);
    assert(bytes_read == sizeof(payload_gen1));
    assert(memcmp(read_payload, payload_gen1, sizeof(payload_gen1)) == 0);
    assert(vfs_close(vf_bin) == EOK);

    /* Clean unmount */
    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev3) == EOK);

    /* Verify on-disk superblock state is restored to cleanly unmounted */
    assert(on_disk_sb->s_state == EXT2_VALID_FS);

    /* Exhaustive allocation bitmap audit */
    uint8_t* blk_bitmap = g_persistent_disk + (3 * DISK_BLOCK_SIZE);
    size_t used_blocks = count_bitmap_set_bits(blk_bitmap, DISK_BLOCK_COUNT);
    size_t expected_used_blocks = on_disk_sb->s_blocks_count - on_disk_sb->s_free_blocks_count;
    assert(used_blocks == expected_used_blocks);

    uint8_t* ino_bitmap = g_persistent_disk + (4 * DISK_BLOCK_SIZE);
    size_t used_inodes = count_bitmap_set_bits(ino_bitmap, 64);
    size_t expected_used_inodes = on_disk_sb->s_inodes_count - on_disk_sb->s_free_inodes_count;
    assert(used_inodes == expected_used_inodes);

    printf("[PASS] test_multigeneration_reboot_persistence\n");
}

static void test_file_backed_disk_image_persistence(void) {
    const char* img_path = "zefite_persisted_disk.img";

    /* Step 1: Initialize image buffer and write to host file */
    static uint8_t host_disk_img[DISK_TOTAL_BYTES];
    setup_clean_ext2_disk(host_disk_img, sizeof(host_disk_img));

    simulate_cold_power_cycle();

    vblk_device_t vdev;
    assert(vblk_device_create(&vdev, "vblk_file", host_disk_img, sizeof(host_disk_img), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk_file", "/", "ext2", 0) == EOK);

    const char* test_msg = "Zefite OS file-backed disk image persistence verified.";
    vfs_file_t* f = NULL;
    assert(vfs_open("/persistent_file.txt", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f) == EOK);
    size_t written = 0;
    assert(vfs_write(f, test_msg, strlen(test_msg), &written) == EOK);
    assert(written == strlen(test_msg));
    assert(vfs_close(f) == EOK);

    assert(vfs_sync("/") == EOK);
    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev) == EOK);

    /* Save to physical host file */
    FILE* fp = fopen(img_path, "wb");
    assert(fp != NULL);
    assert(fwrite(host_disk_img, 1, sizeof(host_disk_img), fp) == sizeof(host_disk_img));
    fclose(fp);

    /* Step 2: Wipe all memory, zero buffer */
    simulate_cold_power_cycle();
    memset(host_disk_img, 0, sizeof(host_disk_img));

    /* Step 3: Read back from physical host file into fresh memory */
    fp = fopen(img_path, "rb");
    assert(fp != NULL);
    assert(fread(host_disk_img, 1, sizeof(host_disk_img), fp) == sizeof(host_disk_img));
    fclose(fp);

    /* Mount and verify file content from reloaded image */
    assert(vblk_device_create(&vdev, "vblk_file", host_disk_img, sizeof(host_disk_img), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk_file", "/", "ext2", 0) == EOK);

    vfs_file_t* rf = NULL;
    assert(vfs_open("/persistent_file.txt", VFS_O_RDONLY, 0, &rf) == EOK);
    char buf[128];
    memset(buf, 0, sizeof(buf));
    size_t bytes_read = 0;
    assert(vfs_read(rf, buf, sizeof(buf) - 1, &bytes_read) == EOK);
    assert(bytes_read == strlen(test_msg));
    assert(strcmp(buf, test_msg) == 0);
    assert(vfs_close(rf) == EOK);

    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev) == EOK);

    /* Clean up temporary host image file */
    remove(img_path);

    printf("[PASS] test_file_backed_disk_image_persistence\n");
}

static void test_crash_recovery_unclean_shutdown(void) {
    setup_clean_ext2_disk(g_persistent_disk, sizeof(g_persistent_disk));

    simulate_cold_power_cycle();

    vblk_device_t vdev;
    assert(vblk_device_create(&vdev, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    /* Verify superblock is marked active/unclean (EXT2_ERROR_FS) on disk */
    ext2_superblock_t* on_disk_sb = (ext2_superblock_t*)(g_persistent_disk + EXT2_SUPERBLOCK_OFFSET);
    assert(on_disk_sb->s_state == EXT2_ERROR_FS);

    /* Simulate abrupt kernel crash / power failure: do NOT unmount */
    simulate_cold_power_cycle();

    /* Reboot after crash */
    vblk_device_t vdev_crash;
    assert(vblk_device_create(&vdev_crash, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);

    /* Superblock on disk retains unclean shutdown flag */
    assert(on_disk_sb->s_state == EXT2_ERROR_FS);

    /* Mount volume again */
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    /* Now cleanly unmount */
    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev_crash) == EOK);

    /* Clean unmount restores EXT2_VALID_FS */
    assert(on_disk_sb->s_state == EXT2_VALID_FS);

    printf("[PASS] test_crash_recovery_unclean_shutdown\n");
}

static void test_sync_flush_barrier_persistence(void) {
    setup_clean_ext2_disk(g_persistent_disk, sizeof(g_persistent_disk));

    simulate_cold_power_cycle();

    vblk_device_t vdev;
    assert(vblk_device_create(&vdev, "vblk0", g_persistent_disk, sizeof(g_persistent_disk), 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("vblk0", "/", "ext2", 0) == EOK);

    /* Write data */
    const char* barrier_data = "Barrier data must be written to disk before sync returns.";
    vfs_file_t* f = NULL;
    assert(vfs_open("/barrier.txt", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f) == EOK);
    size_t written = 0;
    assert(vfs_write(f, barrier_data, strlen(barrier_data), &written) == EOK);
    assert(vfs_close(f) == EOK);

    /* Explicit flush barrier */
    assert(vfs_sync("/") == EOK);

    /* Verify data is physically present in the underlying storage buffer */
    bool found = false;
    for (size_t offset = 0; offset < sizeof(g_persistent_disk) - strlen(barrier_data); offset++) {
        if (memcmp(g_persistent_disk + offset, barrier_data, strlen(barrier_data)) == 0) {
            found = true;
            break;
        }
    }
    assert(found && "Barrier data must exist on raw disk sectors after vfs_sync");

    assert(vfs_unmount("/") == EOK);
    assert(vblk_device_destroy(&vdev) == EOK);

    printf("[PASS] test_sync_flush_barrier_persistence\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Filesystem Persistence & Reboot (Phase S09) ===\n");
    test_multigeneration_reboot_persistence();
    test_file_backed_disk_image_persistence();
    test_crash_recovery_unclean_shutdown();
    test_sync_flush_barrier_persistence();
    printf("All Filesystem Persistence & Reboot tests passed successfully.\n");
    return 0;
}
