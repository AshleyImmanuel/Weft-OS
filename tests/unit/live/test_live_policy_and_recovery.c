#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/live/live_boot.h"
#include "zefite/live/live_policy.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/device.h"
#include "zefite/fs/bcache.h"
#include "zefite/fs/vfs.h"
#include "zefite/image_builder.h"

int main(void) {
    printf("[unit_tests_live_policy_and_recovery] Running H04/H11 policy & recovery tests...\n");

    device_subsystem_init();
    bcache_init();
    vfs_init();

    /* 1. Build a 16 MiB disposable Live USB image with embedded kernel */
    live_usb_config_t cfg;
    live_usb_config_init_default(&cfg);
    cfg.total_sectors = (16U * 1024U * 1024U) / 512U;
    cfg.esp_size_mb = 4U;
    static const uint8_t kernel_blob[1536] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 'Z', 'E', 'F' };
    cfg.kernel_payload = kernel_blob;
    cfg.kernel_payload_size = sizeof(kernel_blob);

    size_t usb_bytes = (size_t)cfg.total_sectors * 512U;
    uint8_t *usb_buf = (uint8_t *)malloc(usb_bytes);
    assert(usb_buf != NULL);

    live_usb_manifest_t man;
    char usb_sha[SHA256_HEX_STRING_SIZE];
    assert(live_usb_image_create(&cfg, usb_buf, usb_bytes, &man, usb_sha) == EOK);

    /* 2. Build a disposable simulated internal disk (2 MiB) */
    size_t int_bytes = 2U * 1024U * 1024U;
    uint8_t *int_buf = (uint8_t *)malloc(int_bytes);
    assert(int_buf != NULL);
    assert(image_builder_format_ext2(int_buf, int_bytes, 1024U, "internal_os", true, 1700000000U) == EOK);

    vblk_device_t usb_vblk;
    vblk_device_t int_vblk;
    assert(vblk_device_create(&usb_vblk, "usb0", usb_buf, usb_bytes, 512, DEV_FLAG_REMOVABLE) == EOK);
    assert(vblk_device_create(&int_vblk, "hda_int", int_buf, int_bytes, 512, DEV_FLAG_NONE) == EOK);

    uint8_t int_digest_before[SHA256_DIGEST_SIZE];
    uint8_t int_digest_after[SHA256_DIGEST_SIZE];
    assert(live_policy_snapshot_digest(&int_vblk.base, int_digest_before) == EOK);

    /* 3. Run live boot probe & verify with RO internal disk enforcement */
    live_policy_state_t policy;
    live_policy_init(&policy);
    device_t *internal_list[1] = { &int_vblk.base };

    live_boot_ctx_t ctx;
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internal_list, 1) == EOK);
    assert(ctx.state == LIVE_STATE_READY);
    assert(ctx.ro_internal_enforced == true);
    assert(ctx.live_root_verified == true);
    assert((int_vblk.base.flags & DEV_FLAG_READONLY) != 0);

    /* 4. Attempt writes and RW remount against internal disk -> must reject -EROFS */
    const uint8_t attack[512] = { 0xDE, 0xAD, 0xBE, 0xEF };
    size_t nw = 0;
    assert(live_policy_check_device_write(&policy, &int_vblk.base) == -EROFS);
    assert(device_write(&int_vblk.base, 0, attack, sizeof(attack), &nw) == -EROFS);

    uint32_t mnt_flags = 0;
    assert(live_policy_validate_mount_flags(&policy, "hda_int", &mnt_flags) == EOK);
    assert((mnt_flags & VFS_MNT_RDONLY) != 0);
    assert(live_policy_check_remount(&policy, "hda_int", 0) == -EROFS);
    assert(policy.total_blocked_writes >= 1);
    assert(policy.total_blocked_remounts == 1);

    /* Verify 0-byte mutation on internal disk */
    assert(live_policy_snapshot_digest(&int_vblk.base, int_digest_after) == EOK);
    assert(memcmp(int_digest_before, int_digest_after, SHA256_DIGEST_SIZE) == 0);

    /* 5. H11 Recovery: corrupt Primary GPT -> RECOVERY_NEEDED -> refuse w/o ack -> repair -> READY */
    uint8_t saved_lba1[512];
    memcpy(saved_lba1, usb_buf + 512, 512);
    memset(usb_buf + 512, 0, 512);

    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internal_list, 1) == -EBADMSG);
    assert(ctx.state == LIVE_STATE_RECOVERY_NEEDED);
    assert(ctx.recovery_reason == LIVE_REC_CORRUPT_PRIMARY_GPT);

    assert(live_boot_recover_gpt_from_backup(&ctx, &usb_vblk.base, false) == -EPERM);
    usb_vblk.base.flags |= DEV_FLAG_READONLY;
    assert(live_boot_recover_gpt_from_backup(&ctx, &usb_vblk.base, true) == -EROFS);
    usb_vblk.base.flags &= ~DEV_FLAG_READONLY;

    assert(live_boot_recover_gpt_from_backup(&ctx, &usb_vblk.base, true) == EOK);
    assert(ctx.gpt_repaired_from_backup == true);
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internal_list, 1) == EOK);
    assert(ctx.state == LIVE_STATE_READY);

    /* 6. H11 Failure path: corrupt Root FS -> RECOVERY_MODE with diagnostics */
    size_t root_off = (size_t)(man.root_start_lba * 512U) + 4096U;
    usb_buf[root_off] ^= 0xFFU;
    assert(live_boot_probe_and_verify(&ctx, &usb_vblk.base, &policy, internal_list, 1) == -EBADMSG);
    assert(ctx.state == LIVE_STATE_RECOVERY_MODE);
    assert(ctx.recovery_reason == LIVE_REC_ROOT_FS_INVALID);

    char diag[512];
    assert(live_boot_format_diagnostics(&ctx, diag, sizeof(diag)) == EOK);
    assert(strstr(diag, "STATE=RECOVERY_MODE") != NULL);
    assert(strstr(diag, "REASON=ROOT_FS_INVALID") != NULL);
    assert(strstr(diag, "RO_INTERNAL=true") != NULL);

    /* 7. H11 Failure path: missing media -> NO_LIVE_MEDIA */
    assert(live_boot_probe_and_verify(&ctx, NULL, &policy, internal_list, 1) == -ENODEV);
    assert(ctx.state == LIVE_STATE_RECOVERY_MODE);
    assert(ctx.recovery_reason == LIVE_REC_NO_LIVE_MEDIA);

    /* Internal disk must still be 100% untouched */
    assert(live_policy_snapshot_digest(&int_vblk.base, int_digest_after) == EOK);
    assert(memcmp(int_digest_before, int_digest_after, SHA256_DIGEST_SIZE) == 0);

    vblk_device_destroy(&usb_vblk);
    vblk_device_destroy(&int_vblk);
    free(usb_buf);
    free(int_buf);

    printf("[unit_tests_live_policy_and_recovery] ALL TESTS PASSED\n");
    return 0;
}
