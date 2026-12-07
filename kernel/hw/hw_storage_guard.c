#include "zefite/hw/hw_storage_guard.h"
#include "zefite/lib/mbr.h"
#include "zefite/lib/kstring.h"

int hw_storage_guard_init(hw_storage_guard_t *guard, hw_diag_log_t *diag) {
    if (!guard) {
        return -EINVAL;
    }
    kmemset(guard, 0, sizeof(*guard));
    spinlock_init(&guard->lock);
    guard->diag = diag;
    guard->initialized = true;
    return EOK;
}

static void record_storage_id_unlocked(hw_storage_guard_t *guard, const hw_storage_id_t *id) {
    for (size_t i = 0; i < guard->device_count; i++) {
        if (kstrcmp(guard->devices[i].name, id->name) == 0) {
            guard->devices[i] = *id;
            return;
        }
    }
    if (guard->device_count < HW_STORAGE_MAX_DEVS) {
        guard->devices[guard->device_count++] = *id;
    }
}

static bool is_internal_disk_name(const char *name) {
    if (!name) {
        return false;
    }
    return (kstrncmp(name, "hda", 3) == 0 ||
            kstrncmp(name, "hdb", 3) == 0 ||
            kstrncmp(name, "sda", 3) == 0 ||
            kstrncmp(name, "sdb", 3) == 0 ||
            kstrncmp(name, "vda", 3) == 0 ||
            kstrncmp(name, "vdb", 3) == 0 ||
            kstrncmp(name, "nvme", 4) == 0);
}

int hw_storage_identify_ro(hw_storage_guard_t *guard,
                           device_t *dev,
                           hw_storage_role_t role_hint,
                           uint64_t timestamp_ms,
                           hw_storage_id_t *out_id) {
    if (!guard || !guard->initialized || !dev || !out_id) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }

    kmemset(out_id, 0, sizeof(*out_id));
    out_id->dev_id = dev->dev_id;
    kstrlcpy(out_id->name, dev->name, sizeof(out_id->name));
    out_id->sector_size = dev->block_info.sector_size ? dev->block_info.sector_size : 512U;
    out_id->total_sectors = dev->block_info.total_sectors;
    out_id->total_bytes = out_id->total_sectors * (uint64_t)out_id->sector_size;
    out_id->dev_flags = dev->flags;
    out_id->is_readonly = ((dev->flags & DEV_FLAG_READONLY) != 0);
    out_id->is_removable = ((dev->flags & DEV_FLAG_REMOVABLE) != 0);
    out_id->is_virtual = ((dev->flags & DEV_FLAG_VIRTUAL) != 0);

    if (role_hint != HW_STORAGE_ROLE_UNKNOWN) {
        out_id->role = role_hint;
    } else if (out_id->is_removable) {
        out_id->role = HW_STORAGE_ROLE_LIVE_USB;
    } else if (is_internal_disk_name(dev->name)) {
        out_id->role = HW_STORAGE_ROLE_INTERNAL;
    } else if (out_id->is_virtual) {
        out_id->role = HW_STORAGE_ROLE_DISPOSABLE_TEST;
    } else {
        out_id->role = HW_STORAGE_ROLE_INTERNAL;
    }

    /* Purely read-only sector 0 probe (0 writes, 0 flushes) */
    uint8_t sector0[512];
    kmemset(sector0, 0, sizeof(sector0));
    size_t bytes_read = 0;
    int read_rc = device_read(dev, 0, sector0, sizeof(sector0), &bytes_read);
    if (read_rc != EOK) {
        out_id->probe_err = read_rc;
        out_id->scheme = HW_STORAGE_SCHEME_UNKNOWN;
    } else if (bytes_read == sizeof(sector0)) {
        const mbr_sector_t *mbr = (const mbr_sector_t *)sector0;
        if (mbr->signature == MBR_BOOT_SIGNATURE) {
            out_id->has_mbr_signature = true;
            uint8_t active_parts = 0;
            bool gpt_prot = false;
            for (int p = 0; p < MBR_MAX_PARTITIONS; p++) {
                if (mbr->partitions[p].type != MBR_PARTITION_TYPE_EMPTY) {
                    active_parts++;
                    if (mbr->partitions[p].type == 0xEE) {
                        gpt_prot = true;
                    }
                }
            }
            out_id->partition_count = active_parts;
            out_id->has_gpt_protective = gpt_prot;
            out_id->scheme = gpt_prot ? HW_STORAGE_SCHEME_GPT : HW_STORAGE_SCHEME_MBR;
        } else {
            out_id->scheme = HW_STORAGE_SCHEME_RAW;
        }
        out_id->probe_err = EOK;
    } else {
        out_id->scheme = HW_STORAGE_SCHEME_UNKNOWN;
        out_id->probe_err = -EIO;
    }

    spinlock_acquire(&guard->lock);
    guard->ro_probes++;
    record_storage_id_unlocked(guard, out_id);
    spinlock_release(&guard->lock);

    if (guard->diag) {
        char msg[HW_DIAG_MSG_MAX];
        ksnprintf(msg, sizeof(msg),
                  "RO ID role=%s scheme=%s sectors=%llu ro=%u",
                  hw_storage_role_name(out_id->role),
                  hw_storage_scheme_name(out_id->scheme),
                  (unsigned long long)out_id->total_sectors,
                  out_id->is_readonly ? 1U : 0U);
        hw_diag_log_record(guard->diag,
                           (out_id->probe_err == EOK) ? HW_DIAG_LEVEL_INFO : HW_DIAG_LEVEL_WARN,
                           "storage", out_id->name, out_id->probe_err, msg, timestamp_ms);
    }

    return out_id->probe_err;
}

typedef struct discover_ctx {
    hw_storage_guard_t *guard;
    uint64_t timestamp_ms;
    int first_err;
} discover_ctx_t;

static bool discover_iter_cb(device_t *dev, void *ctx_ptr) {
    discover_ctx_t *ctx = (discover_ctx_t *)ctx_ptr;
    if (dev && dev->dev_class == DEV_CLASS_BLOCK && dev->parent_id == DEVICE_ID_INVALID) {
        hw_storage_id_t id;
        int rc = hw_storage_identify_ro(ctx->guard, dev, HW_STORAGE_ROLE_UNKNOWN,
                                        ctx->timestamp_ms, &id);
        if (rc != EOK && ctx->first_err == EOK) {
            ctx->first_err = rc;
        }
    }
    return true;
}

int hw_storage_discover_ro_all(hw_storage_guard_t *guard, uint64_t timestamp_ms) {
    if (!guard || !guard->initialized) {
        return -EINVAL;
    }
    discover_ctx_t ctx = { guard, timestamp_ms, EOK };
    int rc = device_iterate(discover_iter_cb, &ctx);
    return (rc != EOK) ? rc : ctx.first_err;
}

const hw_storage_id_t *hw_storage_find_id(const hw_storage_guard_t *guard, const char *name) {
    if (!guard || !guard->initialized || !name) {
        return NULL;
    }
    for (size_t i = 0; i < guard->device_count; i++) {
        if (kstrcmp(guard->devices[i].name, name) == 0) {
            return &guard->devices[i];
        }
    }
    return NULL;
}

int hw_storage_set_test_plan(hw_storage_guard_t *guard,
                             const hw_storage_test_plan_t *plan,
                             uint64_t timestamp_ms) {
    if (!guard || !guard->initialized || !plan) {
        return -EINVAL;
    }
    if (plan->plan_id[0] == '\0' || plan->target_dev_name[0] == '\0' ||
        plan->expected_total_sectors == 0 ||
        plan->allowed_lba_end <= plan->allowed_lba_start ||
        !plan->owner_approved || !plan->disposable_media_confirmed ||
        plan->expired) {
        return -EPERM;
    }

    spinlock_acquire(&guard->lock);
    guard->active_plan = *plan;
    guard->active_plan.plan_id[HW_STORAGE_PLAN_ID_MAX - 1] = '\0';
    guard->active_plan.target_dev_name[DEVICE_NAME_MAX_LEN - 1] = '\0';
    guard->has_active_plan = true;
    spinlock_release(&guard->lock);

    if (guard->diag) {
        char msg[HW_DIAG_MSG_MAX];
        ksnprintf(msg, sizeof(msg), "Attached disposable test plan=%s lba=[%llu,%llu)",
                  guard->active_plan.plan_id,
                  (unsigned long long)guard->active_plan.allowed_lba_start,
                  (unsigned long long)guard->active_plan.allowed_lba_end);
        hw_diag_log_record(guard->diag, HW_DIAG_LEVEL_INFO, "storage",
                           guard->active_plan.target_dev_name, EOK, msg, timestamp_ms);
    }
    return EOK;
}

void hw_storage_clear_test_plan(hw_storage_guard_t *guard) {
    if (!guard || !guard->initialized) {
        return;
    }
    spinlock_acquire(&guard->lock);
    kmemset(&guard->active_plan, 0, sizeof(guard->active_plan));
    guard->has_active_plan = false;
    spinlock_release(&guard->lock);
}

static int reject_write(hw_storage_guard_t *guard,
                        const char *dev_name,
                        int err_code,
                        const char *reason,
                        uint64_t timestamp_ms) {
    spinlock_acquire(&guard->lock);
    guard->blocked_write_attempts++;
    spinlock_release(&guard->lock);

    if (guard->diag) {
        hw_diag_log_record(guard->diag, HW_DIAG_LEVEL_WARN, "storage_guard",
                           dev_name ? dev_name : "none", err_code, reason, timestamp_ms);
    }
    return err_code;
}

int hw_storage_authorize_write(hw_storage_guard_t *guard,
                               device_t *dev,
                               uint64_t start_lba,
                               uint32_t num_blocks,
                               uint64_t timestamp_ms) {
    if (!guard || !guard->initialized || !dev || num_blocks == 0) {
        return -EINVAL;
    }
    if (dev->dev_class != DEV_CLASS_BLOCK) {
        return -ENOTBLK;
    }
    if (dev->flags & DEV_FLAG_READONLY) {
        return reject_write(guard, dev->name, -EROFS,
                            "Blocked write: device marked DEV_FLAG_READONLY", timestamp_ms);
    }

    spinlock_acquire(&guard->lock);
    bool has_plan = guard->has_active_plan;
    hw_storage_test_plan_t plan = guard->active_plan;
    spinlock_release(&guard->lock);

    if (!has_plan || plan.expired || !plan.owner_approved || !plan.disposable_media_confirmed) {
        return reject_write(guard, dev->name, -EPERM,
                            "Blocked destructive write: no approved disposable test plan",
                            timestamp_ms);
    }

    if (kstrcmp(plan.target_dev_name, dev->name) != 0 ||
        plan.expected_total_sectors != dev->block_info.total_sectors) {
        return reject_write(guard, dev->name, -EACCES,
                            "Blocked write: wrong-target name or sector count mismatch",
                            timestamp_ms);
    }

    if ((!(dev->flags & DEV_FLAG_VIRTUAL) && !(dev->flags & DEV_FLAG_REMOVABLE)) ||
        is_internal_disk_name(dev->name)) {
        return reject_write(guard, dev->name, -EPERM,
                            "Blocked write: internal/non-disposable target protected",
                            timestamp_ms);
    }

    uint64_t end_lba = start_lba + (uint64_t)num_blocks;
    if (end_lba < start_lba ||
        start_lba < plan.allowed_lba_start ||
        end_lba > plan.allowed_lba_end) {
        return reject_write(guard, dev->name, -ERANGE,
                            "Blocked write: LBA range outside approved test plan",
                            timestamp_ms);
    }

    return EOK;
}

int hw_storage_guarded_write_blocks(hw_storage_guard_t *guard,
                                    device_t *dev,
                                    uint64_t start_lba,
                                    uint32_t num_blocks,
                                    const void *buf,
                                    uint64_t timestamp_ms) {
    if (!buf) {
        return -EINVAL;
    }
    int auth_rc = hw_storage_authorize_write(guard, dev, start_lba, num_blocks, timestamp_ms);
    if (auth_rc != EOK) {
        return auth_rc;
    }

    int io_rc = device_write_blocks(dev, start_lba, num_blocks, buf);
    if (io_rc == EOK) {
        spinlock_acquire(&guard->lock);
        guard->authorized_write_ops++;
        spinlock_release(&guard->lock);
    }
    return io_rc;
}

const char *hw_storage_role_name(hw_storage_role_t role) {
    switch (role) {
        case HW_STORAGE_ROLE_INTERNAL:        return "INTERNAL";
        case HW_STORAGE_ROLE_LIVE_USB:        return "LIVE_USB";
        case HW_STORAGE_ROLE_DISPOSABLE_TEST: return "DISPOSABLE_TEST";
        case HW_STORAGE_ROLE_UNKNOWN:
        default:                              return "UNKNOWN";
    }
}

const char *hw_storage_scheme_name(hw_storage_scheme_t scheme) {
    switch (scheme) {
        case HW_STORAGE_SCHEME_RAW:     return "RAW";
        case HW_STORAGE_SCHEME_MBR:     return "MBR";
        case HW_STORAGE_SCHEME_GPT:     return "GPT";
        case HW_STORAGE_SCHEME_UNKNOWN:
        default:                        return "UNKNOWN";
    }
}
