#ifndef ZEFITE_HW_POWER_H
#define ZEFITE_HW_POWER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/hw/hw_diag_log.h"

#define HW_POWER_MARKER_MAGIC       0x5A465057U /* "ZFPW" */
#define HW_POWER_MARKER_VERSION     1U
#define HW_POWER_MAX_FLUSH_HOOKS    16U
#define HW_POWER_HOOK_NAME_MAX      24U

typedef enum hw_power_action {
    HW_POWER_ACTION_NONE     = 0,
    HW_POWER_ACTION_SHUTDOWN = 1,
    HW_POWER_ACTION_REBOOT   = 2,
    HW_POWER_ACTION_HALT     = 3
} hw_power_action_t;

typedef enum hw_power_state {
    HW_POWER_STATE_CLEAN         = 0,
    HW_POWER_STATE_RUNNING_DIRTY = 1,
    HW_POWER_STATE_FLUSHING      = 2,
    HW_POWER_STATE_FLUSHED       = 3,
    HW_POWER_STATE_FAILED        = 4
} hw_power_state_t;

typedef struct hw_power_marker {
    uint32_t magic;
    uint32_t version;
    uint64_t sequence;
    uint64_t boot_count;
    uint64_t clean_shutdown_count;
    uint64_t unclean_recovery_count;
    hw_power_state_t state;
    hw_power_action_t last_action;
    int last_err;
    uint64_t last_timestamp_ms;
    uint32_t checksum;
} hw_power_marker_t;

typedef int (*hw_power_flush_fn)(void *ctx);

typedef struct hw_power_flush_hook {
    char name[HW_POWER_HOOK_NAME_MAX];
    hw_power_flush_fn fn;
    void *ctx;
    bool critical;
    bool active;
} hw_power_flush_hook_t;

typedef struct hw_power_marker_store_ops {
    int (*read_marker)(hw_power_marker_t *out_marker, void *ctx);
    int (*write_marker)(const hw_power_marker_t *marker, void *ctx);
    void *ctx;
} hw_power_marker_store_ops_t;

typedef struct hw_power_backend_ops {
    int (*acpi_shutdown)(void *ctx);
    int (*platform_reboot)(void *ctx);
    int (*platform_halt)(void *ctx);
    void *ctx;
} hw_power_backend_ops_t;

typedef struct hw_power_ctx {
    bool initialized;
    hw_power_marker_t marker;
    hw_power_flush_hook_t hooks[HW_POWER_MAX_FLUSH_HOOKS];
    size_t hook_count;
    const hw_power_marker_store_ops_t *store_ops;
    const hw_power_backend_ops_t *backend_ops;
    hw_diag_log_t *diag;
    bool last_boot_was_unclean;
    uint32_t flush_runs;
    uint32_t flush_failures;
    uint32_t shutdown_attempts;
    uint32_t reboot_attempts;
    spinlock_t lock;
} hw_power_ctx_t;

uint32_t hw_power_marker_checksum(const hw_power_marker_t *marker);
bool hw_power_marker_is_valid(const hw_power_marker_t *marker);

int hw_power_init(hw_power_ctx_t *ctx,
                  const hw_power_marker_store_ops_t *store_ops,
                  const hw_power_backend_ops_t *backend_ops,
                  hw_diag_log_t *diag);

/*
 * Check persistent power marker at boot:
 * detects unclean previous shutdown (corrupt marker or RUNNING_DIRTY),
 * increments unclean_recovery_count, and transitions current session to RUNNING_DIRTY.
 */
int hw_power_boot_check(hw_power_ctx_t *ctx, uint64_t now_ms, bool *out_unclean_recovery);

int hw_power_register_flush_hook(hw_power_ctx_t *ctx,
                                 const char *name,
                                 hw_power_flush_fn fn,
                                 void *hook_ctx,
                                 bool critical);

int hw_power_flush_state(hw_power_ctx_t *ctx, uint64_t now_ms);

/*
 * Execute crash-safe shutdown or reboot:
 * flushes all registered hooks + storage cache, writes CLEAN marker, then invokes backend.
 * If a critical flush hook fails and force==false, aborts without poweroff to protect data.
 */
int hw_power_request(hw_power_ctx_t *ctx,
                     hw_power_action_t action,
                     bool force,
                     uint64_t now_ms);

const char *hw_power_action_name(hw_power_action_t action);
const char *hw_power_state_name(hw_power_state_t state);

/* Bare-metal default ACPI/8042 backend (safe no-op on ZEFITE_HOST_TEST) */
const hw_power_backend_ops_t *hw_power_default_backend(void);

#endif /* ZEFITE_HW_POWER_H */
