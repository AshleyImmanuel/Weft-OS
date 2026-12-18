#include "zefite/live/live_policy.h"
#include "zefite/fs/vfs.h"
#include "zefite/lib/kstring.h"

static live_policy_state_t g_live_policy;
static bool g_live_policy_inited = false;

live_policy_state_t *live_policy_global(void) {
    if (!g_live_policy_inited) {
        live_policy_init(&g_live_policy);
        g_live_policy_inited = true;
    }
    return &g_live_policy;
}

void live_policy_init(live_policy_state_t *state) {
    if (!state) return;
    kmemset(state, 0, sizeof(*state));
    if (state == &g_live_policy) {
        device_set_policy_hooks(NULL, NULL, NULL);
    }
}

static live_protected_record_t *find_record_by_name(live_policy_state_t *state, const char *name);
static live_protected_record_t *find_record_by_dev(live_policy_state_t *state, const device_t *dev);

#ifdef ZEFITE_DISK_SELFTEST
/* Exactly the names armed by the boot disk write self-test may opt out of the
 * read-only-internal provenance rule so the self-test can exercise real
 * controller DMA write and flush paths on a disposable scratch disk. The
 * DEV_FLAG_READONLY refusal still applies: exempting a read-only medium or a
 * QEMU readonly=on drive never makes it writable. */
#define LIVE_SCRATCH_EXEMPT_MAX 4
static char g_scratch_exempt[LIVE_SCRATCH_EXEMPT_MAX][DEVICE_NAME_MAX_LEN];
static size_t g_scratch_exempt_count = 0;

void live_policy_scratch_exempt_reset(void) {
    kmemset(g_scratch_exempt, 0, sizeof(g_scratch_exempt));
    g_scratch_exempt_count = 0;
}

int live_policy_scratch_exempt_add(const char *name) {
    if (!name || name[0] == '\0' || kstrlen(name) >= DEVICE_NAME_MAX_LEN) {
        return -EINVAL;
    }
    for (size_t i = 0; i < g_scratch_exempt_count; i++) {
        if (kstrcmp(g_scratch_exempt[i], name) == 0) {
            return EOK;
        }
    }
    if (g_scratch_exempt_count >= LIVE_SCRATCH_EXEMPT_MAX) {
        return -ENOSPC;
    }
    kstrlcpy(g_scratch_exempt[g_scratch_exempt_count], name, DEVICE_NAME_MAX_LEN);
    g_scratch_exempt_count++;
    return EOK;
}

static bool scratch_exempt_unlocked(const device_t *dev) {
    if (dev->flags & DEV_FLAG_READONLY) {
        return false;
    }
    for (size_t i = 0; i < g_scratch_exempt_count; i++) {
        if (kstrcmp(g_scratch_exempt[i], dev->name) == 0) {
            return true;
        }
    }
    return false;
}
#endif

live_media_role_t live_policy_classify_device(const device_t *dev) {
    if (!dev || dev->dev_class != DEV_CLASS_BLOCK) {
        return LIVE_MEDIA_UNKNOWN;
    }
#ifdef ZEFITE_DISK_SELFTEST
    if (scratch_exempt_unlocked(dev)) {
        return LIVE_MEDIA_RAM_SCRATCH;
    }
#endif
    if (kstrcmp(dev->name, "usb0") == 0 || kstrcmp(dev->name, "live0") == 0 ||
        (dev->flags & DEV_FLAG_REMOVABLE) != 0U) {
        return LIVE_MEDIA_BOOT_USB;
    }
    if ((dev->flags & DEV_FLAG_VIRTUAL) != 0U) {
        return LIVE_MEDIA_RAM_SCRATCH;
    }
    /* Any non-virtual, non-removable block device (ATA/AHCI/NVMe/VirtIO-Blk/partition)
       is classified as an internal fixed disk by provenance. */
    return LIVE_MEDIA_INTERNAL_FIXED;
}

static live_media_role_t classify_with_parent(live_policy_state_t *state, const device_t *dev) {
    live_media_role_t role = live_policy_classify_device(dev);
    if (dev != NULL && dev->parent_id != DEVICE_ID_INVALID) {
        device_t *parent = device_lookup_by_id(dev->parent_id);
        if (parent != NULL) {
            live_protected_record_t *prec = find_record_by_dev(state, parent);
            if (prec != NULL && prec->role == LIVE_MEDIA_INTERNAL_FIXED) {
                role = LIVE_MEDIA_INTERNAL_FIXED;
            }
        }
    }
    return role;
}

static bool live_policy_attach_iter(device_t *dev, void *ctx) {
    live_policy_state_t *state = (live_policy_state_t *)ctx;
    if (!state || !dev || dev->dev_class != DEV_CLASS_BLOCK) {
        return true;
    }

    live_protected_record_t *existing = find_record_by_name(state, dev->name);
    if (existing) {
        existing->dev = dev;
        if (state->active && state->enforce_ro_internal &&
            existing->role == LIVE_MEDIA_INTERNAL_FIXED) {
            dev->flags |= DEV_FLAG_READONLY;
        }
        return true;
    }

    live_media_role_t role = classify_with_parent(state, dev);
    if (role != LIVE_MEDIA_UNKNOWN) {
        (void)live_policy_register_device(state, dev, role);
    }
    return true;
}

int live_policy_activate(live_policy_state_t *state, bool enforce_ro_internal) {
    if (!state) return -EINVAL;
    state->active = true;
    state->enforce_ro_internal = enforce_ro_internal;

    if (enforce_ro_internal) {
        for (size_t i = 0; i < LIVE_POLICY_MAX_PROTECTED_DEVS; i++) {
            if (state->records[i].in_use &&
                state->records[i].role == LIVE_MEDIA_INTERNAL_FIXED &&
                state->records[i].dev != NULL) {
                state->records[i].dev->flags |= DEV_FLAG_READONLY;
            }
        }
        (void)device_iterate(live_policy_attach_iter, state);
        if (state == &g_live_policy) {
            g_live_policy_inited = true;
            device_set_policy_hooks(live_policy_on_device_registered,
                                    live_policy_on_device_unregistered,
                                    live_policy_device_write_guard);
        }
    } else if (state == &g_live_policy) {
        device_set_policy_hooks(NULL, NULL, NULL);
    }
    return EOK;
}

static live_protected_record_t *find_record_by_name(live_policy_state_t *state, const char *name) {
    if (!state || !name) return NULL;
    for (size_t i = 0; i < LIVE_POLICY_MAX_PROTECTED_DEVS; i++) {
        if (state->records[i].in_use && kstrcmp(state->records[i].name, name) == 0) {
            return &state->records[i];
        }
    }
    return NULL;
}

static live_protected_record_t *find_record_by_dev(live_policy_state_t *state, const device_t *dev) {
    if (!state || !dev) return NULL;
    for (size_t i = 0; i < LIVE_POLICY_MAX_PROTECTED_DEVS; i++) {
        if (state->records[i].in_use &&
            (state->records[i].dev == dev || kstrcmp(state->records[i].name, dev->name) == 0)) {
            return &state->records[i];
        }
    }
    return NULL;
}

int live_policy_register_device(live_policy_state_t *state, device_t *dev, live_media_role_t role) {
    if (!state || !dev || dev->name[0] == '\0') {
        return -EINVAL;
    }

#ifdef ZEFITE_DISK_SELFTEST
    /* Real controller drivers register with an explicit provenance role and
     * never pass through live_policy_classify_device, so the boot disk
     * self-test scratch exemption must apply here, at the funnel every
     * registration path shares. */
    if (role == LIVE_MEDIA_INTERNAL_FIXED && scratch_exempt_unlocked(dev)) {
        role = LIVE_MEDIA_RAM_SCRATCH;
    }
#endif

    live_protected_record_t *existing = find_record_by_name(state, dev->name);
    if (existing) {
        existing->dev = dev;
        existing->role = role;
        if (state->active && state->enforce_ro_internal && role == LIVE_MEDIA_INTERNAL_FIXED) {
            dev->flags |= DEV_FLAG_READONLY;
        }
        return EOK;
    }

    for (size_t i = 0; i < LIVE_POLICY_MAX_PROTECTED_DEVS; i++) {
        if (!state->records[i].in_use) {
            live_protected_record_t *rec = &state->records[i];
            kmemset(rec, 0, sizeof(*rec));
            kstrlcpy(rec->name, dev->name, sizeof(rec->name));
            rec->dev = dev;
            rec->role = role;
            rec->original_flags = dev->flags;
            rec->in_use = true;
            state->record_count++;

            if (state->active && state->enforce_ro_internal && role == LIVE_MEDIA_INTERNAL_FIXED) {
                dev->flags |= DEV_FLAG_READONLY;
            }
            return EOK;
        }
    }
    return -ENOSPC;
}

int live_policy_check_device_write(live_policy_state_t *state, const device_t *dev) {
    if (!state || !dev) {
        return -EINVAL;
    }
    if (!state->active || !state->enforce_ro_internal) {
        return EOK;
    }

    live_protected_record_t *rec = find_record_by_dev(state, dev);
    if (rec && rec->role == LIVE_MEDIA_INTERNAL_FIXED) {
        rec->blocked_writes++;
        state->total_blocked_writes++;
        return -EROFS;
    }
    if (dev->flags & DEV_FLAG_READONLY) {
        state->total_blocked_writes++;
        return -EROFS;
    }
    return EOK;
}

void live_policy_on_device_registered(device_t *dev) {
    live_policy_state_t *state = live_policy_global();
    if (!state->active || !state->enforce_ro_internal || !dev || dev->dev_class != DEV_CLASS_BLOCK) {
        return;
    }

    live_protected_record_t *existing = find_record_by_name(state, dev->name);
    if (existing) {
        existing->dev = dev;
        if (existing->role == LIVE_MEDIA_INTERNAL_FIXED) {
            dev->flags |= DEV_FLAG_READONLY;
        }
        return;
    }

    live_media_role_t role = classify_with_parent(state, dev);
    if (role != LIVE_MEDIA_UNKNOWN) {
        (void)live_policy_register_device(state, dev, role);
    }
}

void live_policy_on_device_unregistered(device_t *dev) {
    if (!g_live_policy_inited || !dev) {
        return;
    }
    live_protected_record_t *rec = find_record_by_dev(&g_live_policy, dev);
    if (rec && rec->dev == dev) {
        rec->dev = NULL;
    }
}

int live_policy_device_write_guard(const device_t *dev) {
    if (!g_live_policy_inited) {
        return EOK;
    }
    return live_policy_check_device_write(&g_live_policy, dev);
}

int live_policy_validate_mount_flags(live_policy_state_t *state, const char *dev_name,
                                     uint32_t *in_out_flags) {
    if (!state || !dev_name || !in_out_flags) {
        return -EINVAL;
    }
    if (!state->active || !state->enforce_ro_internal) {
        return EOK;
    }

    live_protected_record_t *rec = find_record_by_name(state, dev_name);
    if (rec && rec->role == LIVE_MEDIA_INTERNAL_FIXED) {
        *in_out_flags |= VFS_MNT_RDONLY;
        return EOK;
    }

    device_t *dev = device_lookup_by_name(dev_name);
    if (dev != NULL &&
        (classify_with_parent(state, dev) == LIVE_MEDIA_INTERNAL_FIXED ||
         (dev->flags & DEV_FLAG_READONLY) != 0U)) {
        *in_out_flags |= VFS_MNT_RDONLY;
    }
    return EOK;
}

int live_policy_check_remount(live_policy_state_t *state, const char *dev_name, uint32_t new_flags) {
    if (!state || !dev_name) {
        return -EINVAL;
    }
    if (!state->active || !state->enforce_ro_internal) {
        return EOK;
    }

    live_protected_record_t *rec = find_record_by_name(state, dev_name);
    if (rec && rec->role == LIVE_MEDIA_INTERNAL_FIXED && !(new_flags & VFS_MNT_RDONLY)) {
        state->total_blocked_remounts++;
        return -EROFS;
    }

    if (!(new_flags & VFS_MNT_RDONLY)) {
        device_t *dev = device_lookup_by_name(dev_name);
        if (dev != NULL &&
            (classify_with_parent(state, dev) == LIVE_MEDIA_INTERNAL_FIXED ||
             (dev->flags & DEV_FLAG_READONLY) != 0U)) {
            state->total_blocked_remounts++;
            return -EROFS;
        }
    }
    return EOK;
}

int live_policy_snapshot_digest(device_t *dev, uint8_t out_sha256[SHA256_DIGEST_SIZE]) {
    if (!dev || !out_sha256 || dev->dev_class != DEV_CLASS_BLOCK) {
        return -EINVAL;
    }
    uint32_t sec_sz = dev->block_info.sector_size ? dev->block_info.sector_size : 512U;
    if (sec_sz > 4096U || dev->block_info.total_sectors == 0) {
        return -EINVAL;
    }

    uint8_t sec_buf[4096];
    sha256_ctx_t ctx;
    sha256_init(&ctx);

    uint64_t total_bytes = dev->block_info.total_sectors * (uint64_t)sec_sz;
    uint64_t off = 0;
    while (off < total_bytes) {
        size_t chunk = (total_bytes - off > sizeof(sec_buf))
                       ? sizeof(sec_buf)
                       : (size_t)(total_bytes - off);
        size_t nread = 0;
        int err = device_read(dev, off, sec_buf, chunk, &nread);
        if (err != EOK || nread != chunk) {
            return (err != EOK) ? err : -EIO;
        }
        sha256_update(&ctx, sec_buf, chunk);
        off += chunk;
    }

    sha256_final(&ctx, out_sha256);
    return EOK;
}
