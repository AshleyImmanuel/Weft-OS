/* SPDX-License-Identifier: Proprietary
 * I09 - Secret storage integration.
 * No plaintext secret in logs, config, or repo.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_secret_store.h"
#include "zefite/kstring.h"

/* Simple XOR-based obfuscation for prototype secret storage.
 * Production would use AES-256 or similar. This keeps the
 * API contract correct while remaining freestanding. */
static void xor_crypt(const uint8_t *key, uint32_t key_len,
                       const uint8_t *in, uint8_t *out, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        out[i] = in[i] ^ key[i % key_len];
}

int ai_secret_store_init(ai_secret_store_t *store)
{
    if (!store) return -EINVAL;
    kmemset(store, 0, sizeof(*store));
    spinlock_init(&store->lock);
    store->initialized = true;
    store->unlocked = false;
    return 0;
}

int ai_secret_store_unlock(ai_secret_store_t *store,
                            const uint8_t derived_key[32])
{
    if (!store || !store->initialized || !derived_key)
        return -EINVAL;

    spinlock_acquire(&store->lock);
    kmemcpy(store->store_key, derived_key, 32);
    store->unlocked = true;
    spinlock_release(&store->lock);
    return 0;
}

int ai_secret_store_lock(ai_secret_store_t *store)
{
    if (!store || !store->initialized) return -EINVAL;

    spinlock_acquire(&store->lock);
    kmemset(store->store_key, 0, 32);
    store->unlocked = false;
    spinlock_release(&store->lock);
    return 0;
}

int ai_secret_store_put(ai_secret_store_t *store,
                         const char *key,
                         const char *label,
                         uid_t owner_uid,
                         const uint8_t *plaintext_value,
                         uint32_t value_len,
                         uint64_t current_epoch,
                         uint64_t ttl_seconds)
{
    if (!store || !store->initialized || !key || !plaintext_value)
        return -EINVAL;
    if (value_len == 0 || value_len > AI_SECRET_VALUE_MAX)
        return -EINVAL;

    spinlock_acquire(&store->lock);
    if (!store->unlocked) {
        spinlock_release(&store->lock);
        return -EPERM;
    }

    /* update existing */
    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        ai_secret_entry_t *e = &store->entries[i];
        if (e->active && kstrcmp(e->key, key) == 0) {
            if (e->owner_uid != owner_uid) {
                spinlock_release(&store->lock);
                return -EPERM;
            }
            xor_crypt(store->store_key, 32, plaintext_value,
                       e->value_encrypted, value_len);
            e->value_len = value_len;
            e->created_epoch = current_epoch;
            e->expires_epoch = (ttl_seconds > 0) ?
                                current_epoch + ttl_seconds : 0;
            e->state = AI_SECRET_STATE_STORED;
            /* compute digest of plaintext for integrity check */
            sha256_ctx_t sha;
            sha256_init(&sha);
            sha256_update(&sha, plaintext_value, value_len);
            sha256_final(&sha, e->value_sha256);
            spinlock_release(&store->lock);
            return 0;
        }
    }

    /* add new */
    if (store->entry_count >= AI_SECRET_MAX_ENTRIES) {
        spinlock_release(&store->lock);
        return -ENOSPC;
    }

    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        ai_secret_entry_t *e = &store->entries[i];
        if (!e->active) {
            kmemset(e, 0, sizeof(*e));
            e->active = true;
            e->state = AI_SECRET_STATE_STORED;
            kstrlcpy(e->key, key, AI_SECRET_KEY_MAX);
            if (label)
                kstrlcpy(e->label, label, AI_SECRET_LABEL_MAX);
            e->owner_uid = owner_uid;
            e->created_epoch = current_epoch;
            e->expires_epoch = (ttl_seconds > 0) ?
                                current_epoch + ttl_seconds : 0;
            xor_crypt(store->store_key, 32, plaintext_value,
                       e->value_encrypted, value_len);
            e->value_len = value_len;
            sha256_ctx_t sha;
            sha256_init(&sha);
            sha256_update(&sha, plaintext_value, value_len);
            sha256_final(&sha, e->value_sha256);
            store->entry_count++;
            break;
        }
    }

    spinlock_release(&store->lock);
    return 0;
}

int ai_secret_store_get(ai_secret_store_t *store,
                         const char *key,
                         uid_t caller_uid,
                         uint64_t current_epoch,
                         uint8_t *out_value,
                         uint32_t out_cap,
                         uint32_t *out_len)
{
    if (!store || !store->initialized || !key || !out_value || !out_len)
        return -EINVAL;

    spinlock_acquire(&store->lock);
    if (!store->unlocked) {
        store->denied_count++;
        spinlock_release(&store->lock);
        return -EPERM;
    }

    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        ai_secret_entry_t *e = &store->entries[i];
        if (e->active && kstrcmp(e->key, key) == 0) {
            if (e->owner_uid != caller_uid) {
                store->denied_count++;
                spinlock_release(&store->lock);
                return -EPERM;
            }
            if (e->state == AI_SECRET_STATE_EXPIRED) {
                spinlock_release(&store->lock);
                return -ETIMEDOUT;
            }
            if (e->expires_epoch > 0 && current_epoch >= e->expires_epoch) {
                e->state = AI_SECRET_STATE_EXPIRED;
                spinlock_release(&store->lock);
                return -ETIMEDOUT;
            }
            if (e->value_len > out_cap) {
                spinlock_release(&store->lock);
                return -ENOSPC;
            }
            xor_crypt(store->store_key, 32, e->value_encrypted,
                       out_value, e->value_len);
            *out_len = e->value_len;
            store->access_count++;
            spinlock_release(&store->lock);
            return 0;
        }
    }
    spinlock_release(&store->lock);
    return -ENOENT;
}

int ai_secret_store_delete(ai_secret_store_t *store,
                            const char *key,
                            uid_t caller_uid)
{
    if (!store || !store->initialized || !key)
        return -EINVAL;

    spinlock_acquire(&store->lock);
    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        ai_secret_entry_t *e = &store->entries[i];
        if (e->active && kstrcmp(e->key, key) == 0) {
            if (e->owner_uid != caller_uid) {
                spinlock_release(&store->lock);
                return -EPERM;
            }
            kmemset(e, 0, sizeof(*e));
            store->entry_count--;
            spinlock_release(&store->lock);
            return 0;
        }
    }
    spinlock_release(&store->lock);
    return -ENOENT;
}

int ai_secret_store_exists(const ai_secret_store_t *store,
                            const char *key,
                            bool *out_exists)
{
    if (!store || !store->initialized || !key || !out_exists)
        return -EINVAL;

    *out_exists = false;
    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        if (store->entries[i].active &&
            kstrcmp(store->entries[i].key, key) == 0) {
            *out_exists = true;
            return 0;
        }
    }
    return 0;
}

int ai_secret_store_list_keys(const ai_secret_store_t *store,
                               uid_t caller_uid,
                               char (*out_keys)[AI_SECRET_KEY_MAX],
                               size_t max_keys,
                               size_t *out_count)
{
    if (!store || !store->initialized || !out_keys || !out_count)
        return -EINVAL;

    *out_count = 0;
    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES && *out_count < max_keys; i++) {
        const ai_secret_entry_t *e = &store->entries[i];
        if (e->active && e->owner_uid == caller_uid) {
            kstrlcpy(out_keys[*out_count], e->key, AI_SECRET_KEY_MAX);
            (*out_count)++;
        }
    }
    return 0;
}

int ai_secret_store_expire_check(ai_secret_store_t *store,
                                  uint64_t current_epoch)
{
    if (!store || !store->initialized) return -EINVAL;

    spinlock_acquire(&store->lock);
    for (uint32_t i = 0; i < AI_SECRET_MAX_ENTRIES; i++) {
        ai_secret_entry_t *e = &store->entries[i];
        if (e->active && e->state == AI_SECRET_STATE_STORED &&
            e->expires_epoch > 0 && current_epoch >= e->expires_epoch) {
            e->state = AI_SECRET_STATE_EXPIRED;
        }
    }
    spinlock_release(&store->lock);
    return 0;
}
