#ifndef ZEFITE_HW_STORAGE_GUARD_H
#define ZEFITE_HW_STORAGE_GUARD_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/drivers/device.h"
#include "zefite/hw/hw_diag_log.h"

#define HW_STORAGE_MAX_DEVS         16U
#define HW_STORAGE_PLAN_ID_MAX      32U

typedef enum hw_storage_role {
    HW_STORAGE_ROLE_UNKNOWN         = 0,
    HW_STORAGE_ROLE_INTERNAL        = 1,
    HW_STORAGE_ROLE_LIVE_USB        = 2,
    HW_STORAGE_ROLE_DISPOSABLE_TEST = 3
} hw_storage_role_t;

typedef enum hw_storage_scheme {
    HW_STORAGE_SCHEME_UNKNOWN = 0,
    HW_STORAGE_SCHEME_RAW     = 1,
    HW_STORAGE_SCHEME_MBR     = 2,
    HW_STORAGE_SCHEME_GPT     = 3
} hw_storage_scheme_t;

typedef struct hw_storage_id {
    device_id_t dev_id;
    char name[DEVICE_NAME_MAX_LEN];
    uint32_t sector_size;
    uint64_t total_sectors;
    uint64_t total_bytes;
    uint32_t dev_flags;
    bool is_readonly;
    bool is_removable;
    bool is_virtual;
    hw_storage_role_t role;
    hw_storage_scheme_t scheme;
    bool has_mbr_signature;
    bool has_gpt_protective;
    uint8_t partition_count;
    int probe_err;
} hw_storage_id_t;

typedef struct hw_storage_test_plan {
    char plan_id[HW_STORAGE_PLAN_ID_MAX];
    char target_dev_name[DEVICE_NAME_MAX_LEN];
    uint64_t expected_total_sectors;
    uint64_t allowed_lba_start;
    uint64_t allowed_lba_end; /* Exclusive upper bound */
    bool owner_approved;
    bool disposable_media_confirmed;
    bool expired;
} hw_storage_test_plan_t;

typedef struct hw_storage_guard {
    bool initialized;
    hw_storage_id_t devices[HW_STORAGE_MAX_DEVS];
    size_t device_count;
    bool has_active_plan;
    hw_storage_test_plan_t active_plan;
    uint64_t ro_probes;
    uint64_t blocked_write_attempts;
    uint64_t authorized_write_ops;
    hw_diag_log_t *diag;
    spinlock_t lock;
} hw_storage_guard_t;

int hw_storage_guard_init(hw_storage_guard_t *guard, hw_diag_log_t *diag);

/* Read-only identification of a single block device (0 writes, 0 flushes) */
int hw_storage_identify_ro(hw_storage_guard_t *guard,
                           device_t *dev,
                           hw_storage_role_t role_hint,
                           uint64_t timestamp_ms,
                           hw_storage_id_t *out_id);

/* Read-only discovery across all registered DEV_CLASS_BLOCK devices */
int hw_storage_discover_ro_all(hw_storage_guard_t *guard, uint64_t timestamp_ms);

const hw_storage_id_t *hw_storage_find_id(const hw_storage_guard_t *guard, const char *name);

/* Explicit test-plan authorization for disposable media tests only */
int hw_storage_set_test_plan(hw_storage_guard_t *guard,
                             const hw_storage_test_plan_t *plan,
                             uint64_t timestamp_ms);
void hw_storage_clear_test_plan(hw_storage_guard_t *guard);

/* Guard check before any block write */
int hw_storage_authorize_write(hw_storage_guard_t *guard,
                               device_t *dev,
                               uint64_t start_lba,
                               uint32_t num_blocks,
                               uint64_t timestamp_ms);

/* Guarded block write wrapper: refuses destructive writes unless explicitly planned */
int hw_storage_guarded_write_blocks(hw_storage_guard_t *guard,
                                    device_t *dev,
                                    uint64_t start_lba,
                                    uint32_t num_blocks,
                                    const void *buf,
                                    uint64_t timestamp_ms);

const char *hw_storage_role_name(hw_storage_role_t role);
const char *hw_storage_scheme_name(hw_storage_scheme_t scheme);

#endif /* ZEFITE_HW_STORAGE_GUARD_H */
