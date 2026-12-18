#ifndef ZEFITE_LIVE_POLICY_H
#define ZEFITE_LIVE_POLICY_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/lib/sha256.h"

#define LIVE_POLICY_MAX_PROTECTED_DEVS 16U

typedef enum live_media_role {
    LIVE_MEDIA_UNKNOWN        = 0,
    LIVE_MEDIA_BOOT_USB       = 1,
    LIVE_MEDIA_INTERNAL_FIXED = 2,
    LIVE_MEDIA_RAM_SCRATCH    = 3
} live_media_role_t;

typedef struct live_protected_record {
    char              name[DEVICE_NAME_MAX_LEN];
    device_t         *dev;
    live_media_role_t role;
    uint32_t          original_flags;
    uint64_t          blocked_writes;
    bool              in_use;
} live_protected_record_t;

typedef struct live_policy_state {
    bool                    active;
    bool                    enforce_ro_internal;
    uint64_t                total_blocked_writes;
    uint64_t                total_blocked_remounts;
    size_t                  record_count;
    live_protected_record_t records[LIVE_POLICY_MAX_PROTECTED_DEVS];
} live_policy_state_t;

/* Initialize or reset a live policy state instance */
void live_policy_init(live_policy_state_t *state);

/* Enable or disable non-destructive live boot mode */
int live_policy_activate(live_policy_state_t *state, bool enforce_ro_internal);

/* Register a block device under live policy; internal disks are forced DEV_FLAG_READONLY */
int live_policy_register_device(live_policy_state_t *state, device_t *dev, live_media_role_t role);

/* Guarded write check: rejects writes to protected internal disks with -EROFS and audits attempt */
int live_policy_check_device_write(live_policy_state_t *state, const device_t *dev);

/* Enforce VFS_MNT_RDONLY when mounting internal disks in live mode */
int live_policy_validate_mount_flags(live_policy_state_t *state, const char *dev_name,
                                     uint32_t *in_out_flags);

/* Reject read-write remount attempts on internal disks while live mode is active */
int live_policy_check_remount(live_policy_state_t *state, const char *dev_name, uint32_t new_flags);

/* Compute full SHA-256 digest over a block device via read-only reads (proves 0-byte mutation) */
int live_policy_snapshot_digest(device_t *dev, uint8_t out_sha256[SHA256_DIGEST_SIZE]);

/* Global kernel live policy accessor */
live_policy_state_t *live_policy_global(void);

/* Classify block device provenance role and synchronize registered devices */
live_media_role_t live_policy_classify_device(const device_t *dev);

#ifdef ZEFITE_DISK_SELFTEST
/* Boot disk write self-test only: register exact device names that the
 * self-test may write to even when provenance would classify them as an
 * internal fixed disk. Production builds never compile these. */
void live_policy_scratch_exempt_reset(void);
int live_policy_scratch_exempt_add(const char *name);
#endif
void live_policy_on_device_registered(device_t *dev);
void live_policy_on_device_unregistered(device_t *dev);
int live_policy_device_write_guard(const device_t *dev);

#endif /* ZEFITE_LIVE_POLICY_H */
