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
