/* SPDX-License-Identifier: Proprietary
 * I08 - Model/task selection: user selects model/provider per task.
 * Persist preferences without secrets.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_model_select.h"
#include "zefite/kstring.h"

const char *ai_task_kind_name(ai_task_kind_t kind)
{
    switch (kind) {
    case AI_TASK_KIND_GENERAL:     return "GENERAL";
    case AI_TASK_KIND_CODE_ASSIST: return "CODE_ASSIST";
    case AI_TASK_KIND_TEXT_SUMMARY:return "TEXT_SUMMARY";
    case AI_TASK_KIND_TRANSLATION: return "TRANSLATION";
    case AI_TASK_KIND_ANALYSIS:    return "ANALYSIS";
    default:                       return "UNKNOWN";
    }
}

int ai_model_select_init(ai_model_select_ctx_t *ctx)
{
    if (!ctx) return -EINVAL;
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->initialized = true;
    return 0;
}

int ai_model_select_set_default(ai_model_select_ctx_t *ctx,
                                 const char *provider_id,
                                 const char *model_id)
{
    if (!ctx || !ctx->initialized || !provider_id || !model_id)
        return -EINVAL;

    spinlock_acquire(&ctx->lock);
    kstrlcpy(ctx->default_provider, provider_id, AI_PROVIDER_ID_MAX);
    kstrlcpy(ctx->default_model, model_id, AI_PROVIDER_MODEL_MAX);
    spinlock_release(&ctx->lock);
    return 0;
}

int ai_model_select_set_pref(ai_model_select_ctx_t *ctx,
                              uid_t user_uid,
                              ai_task_kind_t task_kind,
                              const char *provider_id,
                              const char *model_id,
                              uint32_t max_tokens,
                              uint32_t temperature_tenths)
{
    if (!ctx || !ctx->initialized || !provider_id || !model_id)
        return -EINVAL;
    if (task_kind >= AI_TASK_KIND_COUNT)
        return -EINVAL;

    spinlock_acquire(&ctx->lock);

    /* update existing pref if present */
    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS; i++) {
        ai_model_pref_t *p = &ctx->prefs[i];
        if (p->active && p->user_uid == user_uid && p->task_kind == task_kind) {
            kstrlcpy(p->provider_id, provider_id, AI_PROVIDER_ID_MAX);
            kstrlcpy(p->model_id, model_id, AI_PROVIDER_MODEL_MAX);
            p->max_tokens = max_tokens;
            p->temperature_tenths = temperature_tenths;
            spinlock_release(&ctx->lock);
            return 0;
        }
    }

    /* add new */
    if (ctx->pref_count >= AI_SELECT_MAX_PREFS) {
        spinlock_release(&ctx->lock);
        return -ENOSPC;
    }

    /* find empty slot */
    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS; i++) {
        if (!ctx->prefs[i].active) {
            ai_model_pref_t *p = &ctx->prefs[i];
            kmemset(p, 0, sizeof(*p));
            p->active = true;
            p->user_uid = user_uid;
            p->task_kind = task_kind;
            kstrlcpy(p->provider_id, provider_id, AI_PROVIDER_ID_MAX);
            kstrlcpy(p->model_id, model_id, AI_PROVIDER_MODEL_MAX);
            p->max_tokens = max_tokens;
            p->temperature_tenths = temperature_tenths;
            ctx->pref_count++;
            break;
        }
    }

    spinlock_release(&ctx->lock);
    return 0;
}

int ai_model_select_get_pref(const ai_model_select_ctx_t *ctx,
                              uid_t user_uid,
                              ai_task_kind_t task_kind,
                              ai_model_pref_t *out_pref)
{
    if (!ctx || !ctx->initialized || !out_pref)
        return -EINVAL;

    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS; i++) {
        const ai_model_pref_t *p = &ctx->prefs[i];
        if (p->active && p->user_uid == user_uid && p->task_kind == task_kind) {
            *out_pref = *p;
            return 0;
        }
    }
    return -ENOENT;
}

int ai_model_select_remove_pref(ai_model_select_ctx_t *ctx,
                                 uid_t user_uid,
                                 ai_task_kind_t task_kind)
{
    if (!ctx || !ctx->initialized)
        return -EINVAL;

    spinlock_acquire(&ctx->lock);
    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS; i++) {
        ai_model_pref_t *p = &ctx->prefs[i];
        if (p->active && p->user_uid == user_uid && p->task_kind == task_kind) {
            p->active = false;
            ctx->pref_count--;
            spinlock_release(&ctx->lock);
            return 0;
        }
    }
    spinlock_release(&ctx->lock);
    return -ENOENT;
}

int ai_model_select_resolve(const ai_model_select_ctx_t *ctx,
                             uid_t user_uid,
                             ai_task_kind_t task_kind,
                             char *out_provider_id,
                             size_t provider_cap,
                             char *out_model_id,
                             size_t model_cap)
{
    if (!ctx || !ctx->initialized || !out_provider_id || !out_model_id)
        return -EINVAL;

    /* try user-specific pref first */
    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS; i++) {
        const ai_model_pref_t *p = &ctx->prefs[i];
        if (p->active && p->user_uid == user_uid && p->task_kind == task_kind) {
            kstrlcpy(out_provider_id, p->provider_id, provider_cap);
            kstrlcpy(out_model_id, p->model_id, model_cap);
            return 0;
        }
    }

    /* fall back to defaults */
    if (ctx->default_provider[0] != '\0') {
        kstrlcpy(out_provider_id, ctx->default_provider, provider_cap);
        kstrlcpy(out_model_id, ctx->default_model, model_cap);
        return 0;
    }

    return -ENOENT;
}

int ai_model_select_list_prefs(const ai_model_select_ctx_t *ctx,
                                uid_t user_uid,
                                ai_model_pref_t *out_prefs,
                                size_t max_prefs,
                                size_t *out_count)
{
    if (!ctx || !ctx->initialized || !out_prefs || !out_count)
        return -EINVAL;

    *out_count = 0;
    for (uint32_t i = 0; i < AI_SELECT_MAX_PREFS && *out_count < max_prefs; i++) {
        const ai_model_pref_t *p = &ctx->prefs[i];
        if (p->active && p->user_uid == user_uid) {
            out_prefs[*out_count] = *p;
            (*out_count)++;
        }
    }
    return 0;
}
