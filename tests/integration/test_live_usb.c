#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/live/live_boot.h"
#include "zefite/live/usb_guard.h"
#include "zefite/live/live_policy.h"
#include "zefite/live/root_snapshot.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/part.h"
#include "zefite/drivers/device.h"
#include "zefite/fs/bcache.h"
#include "zefite/fs/vfs.h"
#include "zefite/image_builder.h"

static void setup_internal_disk_fixture(uint8_t *buf, size_t bytes) {
    assert(image_builder_format_ext2(buf, bytes, 1024U, "host_internal", true, 1700000000U) == EOK);
    vblk_device_t tmp;
    assert(vblk_device_create(&tmp, "int_seed", buf, bytes, 512, DEV_FLAG_NONE) == EOK);
    assert(vfs_mount("int_seed", "/", "ext2", 0) == EOK);
    vfs_file_t *f = NULL;
    assert(vfs_open("/user_important.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &f) == EOK);
    const char *msg = "CRITICAL_USER_DATA_DO_NOT_MUTATE";
    size_t nw = 0;
    assert(vfs_write(f, msg, strlen(msg), &nw) == EOK);
    assert(vfs_close(f) == EOK);
    assert(vfs_unmount("/") == EOK);
    bcache_flush_device(&tmp.base);
    bcache_invalidate_device(&tmp.base, true);
    vblk_device_destroy(&tmp);
}

static void test_firmware_root_snapshot(uint8_t *root, size_t root_bytes,
                                        uint8_t *internal, size_t internal_bytes) {
    vblk_device_t hda;
    assert(vblk_device_create(&hda, "hda", internal, internal_bytes, 512, DEV_FLAG_NONE) == EOK);
    char version[64] = {0};
    uint8_t corrupt[2048] = {0};
    live_root_snapshot = (struct live_root_snapshot){corrupt, sizeof(corrupt)};
    assert(live_root_mount(version, sizeof(version)) != EOK);
    assert(device_lookup_by_name("live-root") == NULL);
    assert(hda.base.flags & DEV_FLAG_READONLY);
    size_t written = 0;
    assert(device_write(&hda.base, 0, corrupt, 512, &written) == -EROFS);
    vfs_stat_t st;
    assert(vfs_stat("/user_important.txt", &st) != EOK);

    /* Valid ext2 without the version file must release its mount and cached blocks. */
    live_root_snapshot = (struct live_root_snapshot){internal, internal_bytes};
    assert(live_root_mount(version, sizeof(version)) == -ENOENT);
    assert(device_lookup_by_name("live-root") == NULL);
    assert(vfs_unmount("/") == -ENOENT);

    live_root_snapshot = (struct live_root_snapshot){root, root_bytes};
    assert(live_root_mount(version, 2) == -ENOSPC);
    assert(device_lookup_by_name("live-root") == NULL);
    assert(vfs_unmount("/") == -ENOENT);
    uint8_t before[SHA256_DIGEST_SIZE], after[SHA256_DIGEST_SIZE];
    sha256_hash(root, root_bytes, before);
    assert(live_root_mount(version, sizeof(version)) == EOK);
    assert(strcmp(version, "0.1.0-live") == 0);
    device_t *live = device_acquire_by_name("live-root");
    assert(live && (live->flags & DEV_FLAG_READONLY));
    assert(live_root_mount(version, sizeof(version)) == -EBUSY);
    void *backing = NULL;
    assert(device_ioctl(live, VBLK_IOCTL_GET_BUFFER_PTR, &backing) == -EROFS && !backing);
    assert(device_write(live, 0, corrupt, 512, &written) == -EROFS);
    assert(vfs_remount("/", 0) == -EROFS);
    vfs_file_t *f;
    assert(vfs_open("/etc/version", VFS_O_WRONLY, 0, &f) == -EROFS);
    assert(vfs_mkdir("/trial", 0755) == -EROFS);
    assert(vfs_unmount("/") == EOK);
    assert(bcache_invalidate_device(live, true) == EOK);
    assert(device_unregister(live) == EOK);
    device_release(live);
    sha256_hash(root, root_bytes, after);
    assert(memcmp(before, after, sizeof(before)) == 0);
    assert(vblk_device_destroy(&hda) == EOK);
    live_root_snapshot = (struct live_root_snapshot){0};
}

int main(void) {
    printf("[test_live_usb] Running full H01-H04, H11-H12 Live USB integration suite...\n");

    device_subsystem_init();
    bcache_init();
    vfs_init();

    /* Step 1 (H01/H02): Deterministic 64 MiB UEFI GPT+FAT32+Ext2 builds match bit-for-bit */
    live_usb_config_t cfg;
    live_usb_config_init_default(&cfg);
    static const uint8_t kernel_payload[2048] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 'Z', 'L', 'I', 'V', 'E' };
    cfg.kernel_payload = kernel_payload;
    cfg.kernel_payload_size = sizeof(kernel_payload);
    cfg.source_revision = "zefite-h12-rc1";

    size_t usb_bytes = (size_t)cfg.total_sectors * cfg.sector_size;
    uint8_t *usb_img1 = (uint8_t *)malloc(usb_bytes);
    uint8_t *usb_img2 = (uint8_t *)malloc(usb_bytes);
    assert(usb_img1 && usb_img2);

    live_usb_manifest_t man1, man2;
    char sha1[SHA256_HEX_STRING_SIZE], sha2[SHA256_HEX_STRING_SIZE];
    assert(live_usb_image_create(&cfg, usb_img1, usb_bytes, &man1, sha1) == EOK);
    assert(live_usb_image_create(&cfg, usb_img2, usb_bytes, &man2, sha2) == EOK);
    assert(strcmp(sha1, sha2) == 0);
    assert(memcmp(usb_img1, usb_img2, usb_bytes) == 0);
    free(usb_img2);

    /* Step 2 (H03): Wrong-target guard approves disposable image file & refuses physical disks */
    usb_target_descriptor_t tgt;
    usb_guard_policy_t gpol;
    usb_guard_decision_t gdec;
    usb_guard_policy_init_default(&gpol);
    snprintf(gpol.confirm_token, sizeof(gpol.confirm_token), "%s", USB_GUARD_CONFIRM_TOKEN);

    assert(usb_guard_classify_device_path("disposable_live_usb.img", usb_bytes, &tgt) == EOK);
    snprintf(gpol.expected_target_id, sizeof(gpol.expected_target_id), "disposable_live_usb.img");
    assert(usb_guard_evaluate_target(&tgt, &gpol, usb_bytes, &gdec) == EOK);
    assert(gdec.allowed == true);

    assert(usb_guard_classify_device_path("\\\\.\\PhysicalDrive0", usb_bytes, &tgt) == EOK);
    snprintf(gpol.expected_target_id, sizeof(gpol.expected_target_id), "\\\\.\\PhysicalDrive0");
    assert(usb_guard_evaluate_target(&tgt, &gpol, usb_bytes, &gdec) == -EPERM);
    assert(gdec.allowed == false);

    /* Step 3 (H04): Prepare disposable internal disk and snapshot pre-boot SHA-256 */
    size_t int_bytes = 2U * 1024U * 1024U;
    uint8_t *int_buf = (uint8_t *)malloc(int_bytes);
    assert(int_buf != NULL);
    setup_internal_disk_fixture(int_buf, int_bytes);

    vblk_device_t int_vblk, usb_vblk;
    assert(vblk_device_create(&int_vblk, "hda_host", int_buf, int_bytes, 512, DEV_FLAG_NONE) == EOK);
    assert(vblk_device_create(&usb_vblk, "usb_live", usb_img1, usb_bytes, 512, DEV_FLAG_REMOVABLE) == EOK);

    uint8_t int_sha_before[SHA256_DIGEST_SIZE], int_sha_after[SHA256_DIGEST_SIZE];
    assert(live_policy_snapshot_digest(&int_vblk.base, int_sha_before) == EOK);

    /* Step 4 (H04): Live boot verification + RO internal disk mount enforcement */
    live_policy_state_t policy;
    live_policy_init(&policy);
    device_t *internals[1] = { &int_vblk.base };

    live_boot_ctx_t ctx;
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internals, 1) == EOK);
    assert(ctx.state == LIVE_STATE_READY);
    assert(ctx.esp.fat_type == ESP_FAT_32);

    /* Mount Live Root partition RO via VFS and verify files */
    part_device_t live_root_part;
    assert(part_device_create(&live_root_part, "usb_live2", &usb_vblk.base,
                              ctx.gpt.root_start_lba, ctx.gpt.root_sector_count,
                              MBR_PARTITION_TYPE_EXT2, 2) == EOK);
    live_root_part.base.flags |= DEV_FLAG_READONLY;
    assert(vfs_mount("usb_live2", "/", "ext2", VFS_MNT_RDONLY) == EOK);
    assert(vfs_mkdir("/mnt_internal", 0755) == -EROFS);

    vfs_file_t *kf = NULL;
    assert(vfs_open("/boot/kernel.bin", VFS_O_RDONLY, 0, &kf) == EOK);
    uint8_t kread[16];
    size_t nread = 0;
    assert(vfs_read(kf, kread, sizeof(kread), &nread) == EOK);
    assert(nread == sizeof(kread));
    assert(memcmp(kread, kernel_payload, sizeof(kread)) == 0);
    assert(vfs_close(kf) == EOK);
    assert(vfs_unmount("/") == EOK);
    bcache_invalidate_device(&live_root_part.base, true);
    device_unregister(&live_root_part.base);

    /* Mount internal disk under live policy: forced VFS_MNT_RDONLY, writes & remount RW blocked */
    uint32_t int_mnt_flags = 0;
    assert(live_policy_validate_mount_flags(&policy, "hda_host", &int_mnt_flags) == EOK);
    assert((int_mnt_flags & VFS_MNT_RDONLY) != 0);
    assert(vfs_mount("hda_host", "/", "ext2", int_mnt_flags) == EOK);

    vfs_file_t *uf = NULL;
    assert(vfs_open("/user_important.txt", VFS_O_RDONLY, 0, &uf) == EOK);
    char ubuf[64] = {0};
    assert(vfs_read(uf, ubuf, sizeof(ubuf) - 1, &nread) == EOK);
    assert(strcmp(ubuf, "CRITICAL_USER_DATA_DO_NOT_MUTATE") == 0);
    assert(vfs_close(uf) == EOK);

    assert(vfs_open("/intrusion.txt", VFS_O_CREAT | VFS_O_RDWR, 0644, &uf) == -EROFS);
    assert(live_policy_check_remount(&policy, "hda_host", 0) == -EROFS);
    assert(vfs_remount("/", 0) == -EROFS);
    assert(vfs_unmount("/") == EOK);

    /* Step 5 (H11): Corrupt Primary GPT -> detect -> recover from Backup GPT -> READY */
    usb_img1[512] ^= 0xAAU;
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internals, 1) == -EBADMSG);
    assert(ctx.state == LIVE_STATE_RECOVERY_NEEDED);
    assert(live_boot_recover_gpt_from_backup(&ctx, &usb_vblk.base, true) == EOK);
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internals, 1) == EOK);
    assert(ctx.state == LIVE_STATE_READY);

    /* Step 6 (H12): Confirm 0-byte mutation on internal disk across entire live+recovery run */
    assert(live_policy_snapshot_digest(&int_vblk.base, int_sha_after) == EOK);
    assert(memcmp(int_sha_before, int_sha_after, SHA256_DIGEST_SIZE) == 0);

    vblk_device_destroy(&usb_vblk);
    vblk_device_destroy(&int_vblk);
    test_firmware_root_snapshot(usb_img1 + man1.root_start_lba * 512U, man1.root_sectors * 512U,
                                int_buf, int_bytes);
    free(usb_img1);
    free(int_buf);

    printf("[test_live_usb] ALL H01-H04, H11-H12 INTEGRATION TESTS PASSED\n");
    return 0;
}
