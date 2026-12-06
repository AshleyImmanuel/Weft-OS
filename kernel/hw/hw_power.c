#include "zefite/hw/hw_power.h"
#include "zefite/lib/kstring.h"

#if !defined(ZEFITE_HOST_TEST)
#include "zefite/arch/x86_64/cpu.h"
#endif

static uint32_t fnv1a_32(const uint8_t *data, size_t len) {
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint32_t)data[i];
        h *= 16777619U;
    }
    return h;
}

uint32_t hw_power_marker_checksum(const hw_power_marker_t *marker) {
    if (!marker) {
        return 0;
    }
    return fnv1a_32((const uint8_t *)marker, offsetof(hw_power_marker_t, checksum));
}

bool hw_power_marker_is_valid(const hw_power_marker_t *marker) {
    if (!marker) {
        return false;
    }
    if (marker->magic != HW_POWER_MARKER_MAGIC ||
        marker->version != HW_POWER_MARKER_VERSION) {
        return false;
    }
    return marker->checksum == hw_power_marker_checksum(marker);
}

static int persist_marker(hw_power_ctx_t *ctx) {
    ctx->marker.magic = HW_POWER_MARKER_MAGIC;
    ctx->marker.version = HW_POWER_MARKER_VERSION;
    ctx->marker.sequence++;
    ctx->marker.checksum = hw_power_marker_checksum(&ctx->marker);
    if (ctx->store_ops && ctx->store_ops->write_marker) {
        return ctx->store_ops->write_marker(&ctx->marker, ctx->store_ops->ctx);
    }
    return EOK;
}

static int default_acpi_shutdown(void *ctx) {
    (void)ctx;
#if !defined(ZEFITE_HOST_TEST)
    /* QEMU PIIX4 / Bochs / VirtualBox ACPI S5 ports */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    cli();
    hlt();
#endif
    return EOK;
}

static int default_platform_reboot(void *ctx) {
    (void)ctx;
#if !defined(ZEFITE_HOST_TEST)
    /* 8042 keyboard controller CPU reset pulse, then PCI CF9 fallback */
    outb(0x64, 0xFE);
    outb(0xCF9, 0x06);
    cli();
    hlt();
#endif
    return EOK;
}

static int default_platform_halt(void *ctx) {
    (void)ctx;
#if !defined(ZEFITE_HOST_TEST)
    cli();
    hlt();
#endif
    return EOK;
}

static const hw_power_backend_ops_t g_default_power_backend = {
    .acpi_shutdown = default_acpi_shutdown,
    .platform_reboot = default_platform_reboot,
    .platform_halt = default_platform_halt,
    .ctx = NULL
};

const hw_power_backend_ops_t *hw_power_default_backend(void) {
    return &g_default_power_backend;
}

int hw_power_init(hw_power_ctx_t *ctx,
                  const hw_power_marker_store_ops_t *store_ops,
                  const hw_power_backend_ops_t *backend_ops,
                  hw_diag_log_t *diag) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->store_ops = store_ops;
    ctx->backend_ops = backend_ops ? backend_ops : &g_default_power_backend;
    ctx->diag = diag;
    ctx->marker.magic = HW_POWER_MARKER_MAGIC;
    ctx->marker.version = HW_POWER_MARKER_VERSION;
    ctx->marker.state = HW_POWER_STATE_CLEAN;
    ctx->marker.checksum = hw_power_marker_checksum(&ctx->marker);
    ctx->initialized = true;
    return EOK;
}

int hw_power_boot_check(hw_power_ctx_t *ctx, uint64_t now_ms, bool *out_unclean_recovery) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    bool unclean = false;
    hw_power_marker_t loaded;
    kmemset(&loaded, 0, sizeof(loaded));

    if (ctx->store_ops && ctx->store_ops->read_marker) {
        int rrc = ctx->store_ops->read_marker(&loaded, ctx->store_ops->ctx);
        if (rrc == EOK) {
            if (!hw_power_marker_is_valid(&loaded)) {
                unclean = true;
            } else {
                ctx->marker = loaded;
                if (loaded.state != HW_POWER_STATE_CLEAN &&
                    loaded.state != HW_POWER_STATE_FLUSHED) {
                    unclean = true;
                }
            }
        } else if (rrc != -ENOENT) {
            unclean = true;
        }
    }

    ctx->marker.boot_count++;
    if (unclean) {
        ctx->marker.unclean_recovery_count++;
    }
    ctx->last_boot_was_unclean = unclean;
    ctx->marker.state = HW_POWER_STATE_RUNNING_DIRTY;
    ctx->marker.last_timestamp_ms = now_ms;
    int wrc = persist_marker(ctx);

    if (out_unclean_recovery) {
        *out_unclean_recovery = unclean;
    }

    if (ctx->diag) {
        char msg[HW_DIAG_MSG_MAX];
        ksnprintf(msg, sizeof(msg),
                  "Boot power check unclean=%u boot_count=%llu recoveries=%llu",
                  unclean ? 1U : 0U,
                  (unsigned long long)ctx->marker.boot_count,
                  (unsigned long long)ctx->marker.unclean_recovery_count);
        hw_diag_log_record(ctx->diag,
                           unclean ? HW_DIAG_LEVEL_WARN : HW_DIAG_LEVEL_INFO,
                           "power", "acpi_pm", wrc, msg, now_ms);
    }

    return wrc;
}

int hw_power_register_flush_hook(hw_power_ctx_t *ctx,
                                 const char *name,
                                 hw_power_flush_fn fn,
                                 void *hook_ctx,
                                 bool critical) {
    if (!ctx || !ctx->initialized || !name || name[0] == '\0' || !fn) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (ctx->hook_count >= HW_POWER_MAX_FLUSH_HOOKS) {
        spinlock_release(&ctx->lock);
        return -ENOSPC;
    }
    hw_power_flush_hook_t *h = &ctx->hooks[ctx->hook_count++];
    kstrlcpy(h->name, name, sizeof(h->name));
    h->fn = fn;
    h->ctx = hook_ctx;
    h->critical = critical;
    h->active = true;
    spinlock_release(&ctx->lock);
    return EOK;
}

int hw_power_flush_state(hw_power_ctx_t *ctx, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    ctx->marker.state = HW_POWER_STATE_FLUSHING;
    ctx->marker.last_timestamp_ms = now_ms;
    ctx->flush_runs++;

    int first_critical_err = EOK;
    int first_noncrit_err = EOK;

    for (size_t i = 0; i < ctx->hook_count; i++) {
        hw_power_flush_hook_t *h = &ctx->hooks[i];
        if (!h->active || !h->fn) {
            continue;
        }
        int rc = h->fn(h->ctx);
        if (rc != EOK) {
            ctx->flush_failures++;
            if (h->critical && first_critical_err == EOK) {
                first_critical_err = rc;
            } else if (!h->critical && first_noncrit_err == EOK) {
                first_noncrit_err = rc;
            }
            if (ctx->diag) {
                char msg[HW_DIAG_MSG_MAX];
                ksnprintf(msg, sizeof(msg), "Flush hook %s failed (critical=%u)",
                          h->name, h->critical ? 1U : 0U);
                hw_diag_log_record(ctx->diag,
                                   h->critical ? HW_DIAG_LEVEL_ERROR : HW_DIAG_LEVEL_WARN,
                                   "power", h->name, rc, msg, now_ms);
            }
        }
    }

    if (first_critical_err != EOK) {
        ctx->marker.state = HW_POWER_STATE_FAILED;
        ctx->marker.last_err = first_critical_err;
        (void)persist_marker(ctx);
        return first_critical_err;
    }

    ctx->marker.state = HW_POWER_STATE_FLUSHED;
    ctx->marker.last_err = first_noncrit_err;
    int p_rc = persist_marker(ctx);
    return (p_rc != EOK) ? p_rc : EOK;
}

int hw_power_request(hw_power_ctx_t *ctx,
                     hw_power_action_t action,
                     bool force,
                     uint64_t now_ms) {
    if (!ctx || !ctx->initialized || action == HW_POWER_ACTION_NONE) {
        return -EINVAL;
    }

    if (action == HW_POWER_ACTION_SHUTDOWN) {
        ctx->shutdown_attempts++;
    } else if (action == HW_POWER_ACTION_REBOOT) {
        ctx->reboot_attempts++;
    }

    int flush_rc = hw_power_flush_state(ctx, now_ms);
    if (flush_rc != EOK && !force) {
        /* Abort unsafe poweroff to protect user data */
        if (ctx->diag) {
            hw_diag_log_record(ctx->diag, HW_DIAG_LEVEL_CRITICAL, "power", "acpi_pm",
                               flush_rc, "Power action aborted: critical flush failed", now_ms);
        }
        return flush_rc;
    }

    ctx->marker.last_action = action;
    ctx->marker.last_timestamp_ms = now_ms;
    if (flush_rc == EOK) {
        ctx->marker.state = HW_POWER_STATE_CLEAN;
        ctx->marker.clean_shutdown_count++;
    } else {
        /* Forced shutdown after flush failure leaves marker dirty for next boot recovery */
        ctx->marker.state = HW_POWER_STATE_RUNNING_DIRTY;
    }
    (void)persist_marker(ctx);

    if (ctx->diag) {
        char msg[HW_DIAG_MSG_MAX];
        ksnprintf(msg, sizeof(msg), "Executing power action=%s state=%s",
                  hw_power_action_name(action),
                  hw_power_state_name(ctx->marker.state));
        hw_diag_log_record(ctx->diag, HW_DIAG_LEVEL_INFO, "power", "acpi_pm",
                           EOK, msg, now_ms);
    }

    if (!ctx->backend_ops) {
        return -ENOSYS;
    }

    switch (action) {
        case HW_POWER_ACTION_SHUTDOWN:
            return ctx->backend_ops->acpi_shutdown ?
                   ctx->backend_ops->acpi_shutdown(ctx->backend_ops->ctx) : -ENOSYS;
        case HW_POWER_ACTION_REBOOT:
            return ctx->backend_ops->platform_reboot ?
                   ctx->backend_ops->platform_reboot(ctx->backend_ops->ctx) : -ENOSYS;
        case HW_POWER_ACTION_HALT:
            return ctx->backend_ops->platform_halt ?
                   ctx->backend_ops->platform_halt(ctx->backend_ops->ctx) : -ENOSYS;
        default:
            return -EINVAL;
    }
}

const char *hw_power_action_name(hw_power_action_t action) {
    switch (action) {
        case HW_POWER_ACTION_SHUTDOWN: return "SHUTDOWN";
        case HW_POWER_ACTION_REBOOT:   return "REBOOT";
        case HW_POWER_ACTION_HALT:     return "HALT";
        case HW_POWER_ACTION_NONE:
        default:                       return "NONE";
    }
}

const char *hw_power_state_name(hw_power_state_t state) {
    switch (state) {
        case HW_POWER_STATE_CLEAN:         return "CLEAN";
        case HW_POWER_STATE_RUNNING_DIRTY: return "RUNNING_DIRTY";
        case HW_POWER_STATE_FLUSHING:      return "FLUSHING";
        case HW_POWER_STATE_FLUSHED:       return "FLUSHED";
        case HW_POWER_STATE_FAILED:        return "FAILED";
        default:                           return "UNKNOWN";
    }
}
