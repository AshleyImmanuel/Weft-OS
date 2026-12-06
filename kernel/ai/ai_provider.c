/* SPDX-License-Identifier: Proprietary
 * I05 - Provider adapter interface: provider-neutral request/response contract.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_provider.h"
#include "zefite/kstring.h"

/* ------------------------------------------------------------------ */
/* String helpers                                                      */
/* ------------------------------------------------------------------ */

const char *ai_provider_kind_name(ai_provider_kind_t kind)
{
    switch (kind) {
    case AI_PROVIDER_KIND_NONE:  return "NONE";
    case AI_PROVIDER_KIND_CLOUD: return "CLOUD";
    case AI_PROVIDER_KIND_LOCAL: return "LOCAL";
    default:                     return "UNKNOWN";
    }
}

const char *ai_provider_state_name(ai_provider_state_t state)
{
    switch (state) {
    case AI_PROVIDER_STATE_UNREGISTERED: return "UNREGISTERED";
    case AI_PROVIDER_STATE_REGISTERED:   return "REGISTERED";
    case AI_PROVIDER_STATE_READY:        return "READY";
    case AI_PROVIDER_STATE_ERROR:        return "ERROR";
    case AI_PROVIDER_STATE_DISABLED:     return "DISABLED";
    default:                              return "UNKNOWN";
    }
}

/* ------------------------------------------------------------------ */
/* Registry lifecycle                                                  */
/* ------------------------------------------------------------------ */

int ai_provider_registry_init(ai_provider_registry_t *reg)
{
    if (!reg) return -EINVAL;
    kmemset(reg, 0, sizeof(*reg));
    spinlock_init(&reg->lock);
    reg->initialized = true;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Registration / unregistration                                       */
/* ------------------------------------------------------------------ */

int ai_provider_register(ai_provider_registry_t *reg,
                          const char *provider_id,
                          const char *display_name,
                          ai_provider_kind_t kind,
                          const ai_provider_ops_t *ops,
                          void *adapter_ctx)
{
    if (!reg || !reg->initialized || !provider_id || !ops)
        return -EINVAL;
    if (kind == AI_PROVIDER_KIND_NONE || kind >= AI_PROVIDER_KIND_COUNT)
        return -EINVAL;

    spinlock_acquire(&reg->lock);

    /* duplicate check */
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        if (reg->adapters[i].active &&
            kstrcmp(reg->adapters[i].provider_id, provider_id) == 0) {
            spinlock_release(&reg->lock);
            return -EEXIST;
        }
    }

    /* find slot */
    int slot = -1;
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        if (!reg->adapters[i].active) { slot = (int)i; break; }
    }
    if (slot < 0) {
        spinlock_release(&reg->lock);
        return -ENOSPC;
    }

    ai_provider_adapter_t *a = &reg->adapters[slot];
    kmemset(a, 0, sizeof(*a));
    a->active = true;
    a->kind = kind;
    a->state = AI_PROVIDER_STATE_REGISTERED;
    kstrlcpy(a->provider_id, provider_id, AI_PROVIDER_ID_MAX);
    if (display_name)
        kstrlcpy(a->display_name, display_name, AI_PROVIDER_NAME_MAX);
    a->ops = *ops;
    a->adapter_ctx = adapter_ctx;
    reg->adapter_count++;

    spinlock_release(&reg->lock);
    return 0;
}

int ai_provider_unregister(ai_provider_registry_t *reg,
                            const char *provider_id)
{
    if (!reg || !reg->initialized || !provider_id)
        return -EINVAL;

    spinlock_acquire(&reg->lock);
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
            if (a->ops.shutdown)
                a->ops.shutdown(a->adapter_ctx);
            a->active = false;
            reg->adapter_count--;
            spinlock_release(&reg->lock);
            return 0;
        }
    }
    spinlock_release(&reg->lock);
    return -ENOENT;
}

/* ------------------------------------------------------------------ */
/* Lookup                                                              */
/* ------------------------------------------------------------------ */

int ai_provider_find(const ai_provider_registry_t *reg,
                      const char *provider_id,
                      ai_provider_adapter_t *out_adapter)
{
    if (!reg || !reg->initialized || !provider_id || !out_adapter)
        return -EINVAL;

    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        const ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
            *out_adapter = *a;
            return 0;
        }
    }
    return -ENOENT;
}

/* ------------------------------------------------------------------ */
/* State management                                                    */
/* ------------------------------------------------------------------ */

int ai_provider_set_state(ai_provider_registry_t *reg,
                           const char *provider_id,
                           ai_provider_state_t new_state)
{
    if (!reg || !reg->initialized || !provider_id)
        return -EINVAL;

    spinlock_acquire(&reg->lock);
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
            a->state = new_state;
            spinlock_release(&reg->lock);
            return 0;
        }
    }
    spinlock_release(&reg->lock);
    return -ENOENT;
}

/* ------------------------------------------------------------------ */
/* Query dispatch                                                      */
/* ------------------------------------------------------------------ */

int ai_provider_query(ai_provider_registry_t *reg,
                       const char *provider_id,
                       const ai_provider_request_t *req,
                       ai_provider_response_t *out_resp)
{
    if (!reg || !reg->initialized || !provider_id || !req || !out_resp)
        return -EINVAL;

    kmemset(out_resp, 0, sizeof(*out_resp));

    spinlock_acquire(&reg->lock);

    ai_provider_adapter_t *found = NULL;
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
            found = a;
            break;
        }
    }

    if (!found) {
        spinlock_release(&reg->lock);
        return -ENOENT;
    }

    if (found->state == AI_PROVIDER_STATE_DISABLED) {
        spinlock_release(&reg->lock);
        out_resp->status_code = -EPERM;
        kstrlcpy(out_resp->error_msg, "provider disabled", AI_PROVIDER_ERROR_MAX);
        return -EPERM;
    }

    if (found->state != AI_PROVIDER_STATE_READY) {
        spinlock_release(&reg->lock);
        out_resp->status_code = -EAGAIN;
        kstrlcpy(out_resp->error_msg, "provider not ready", AI_PROVIDER_ERROR_MAX);
        return -EAGAIN;
    }

    if (!found->ops.query) {
        spinlock_release(&reg->lock);
        return -EOPNOTSUPP;
    }

    /* snapshot callback + ctx under lock, then release before call */
    ai_provider_ops_t ops = found->ops;
    void *ctx = found->adapter_ctx;
    found->request_count++;
    reg->total_requests++;
    spinlock_release(&reg->lock);

    int rc = ops.query(ctx, req, out_resp);
    if (rc != 0) {
        spinlock_acquire(&reg->lock);
        /* re-locate adapter (it may have been removed) */
        for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
            ai_provider_adapter_t *a = &reg->adapters[i];
            if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
                a->error_count++;
                if (out_resp->rate_limited)
                    a->rate_limit_count++;
                break;
            }
        }
        reg->total_errors++;
        spinlock_release(&reg->lock);
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* Health check                                                        */
/* ------------------------------------------------------------------ */

int ai_provider_health_check(ai_provider_registry_t *reg,
                              const char *provider_id)
{
    if (!reg || !reg->initialized || !provider_id)
        return -EINVAL;

    spinlock_acquire(&reg->lock);
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS; i++) {
        ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && kstrcmp(a->provider_id, provider_id) == 0) {
            if (!a->ops.health_check) {
                spinlock_release(&reg->lock);
                return -EOPNOTSUPP;
            }
            ai_provider_ops_t ops = a->ops;
            void *ctx = a->adapter_ctx;
            spinlock_release(&reg->lock);
            return ops.health_check(ctx);
        }
    }
    spinlock_release(&reg->lock);
    return -ENOENT;
}

/* ------------------------------------------------------------------ */
/* List by kind                                                        */
/* ------------------------------------------------------------------ */

int ai_provider_list_by_kind(const ai_provider_registry_t *reg,
                              ai_provider_kind_t kind,
                              ai_provider_adapter_t *out_adapters,
                              size_t max_adapters,
                              size_t *out_count)
{
    if (!reg || !reg->initialized || !out_adapters || !out_count)
        return -EINVAL;

    *out_count = 0;
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS && *out_count < max_adapters; i++) {
        const ai_provider_adapter_t *a = &reg->adapters[i];
        if (a->active && a->kind == kind) {
            out_adapters[*out_count] = *a;
            (*out_count)++;
        }
    }
    return 0;
}
