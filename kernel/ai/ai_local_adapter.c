/* SPDX-License-Identifier: Proprietary
 * I07 - Local model adapter: connects local inference runtime.
 * No implicit cloud fallback in local-only mode.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_local_adapter.h"
#include "zefite/kstring.h"

int ai_local_adapter_init(ai_local_adapter_ctx_t *ctx,
                           ai_local_runtime_kind_t runtime_kind,
                           const char *runtime_path)
{
    if (!ctx) return -EINVAL;
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);

    ctx->runtime_kind = runtime_kind;
    if (runtime_path)
        kstrlcpy(ctx->runtime_path, runtime_path, AI_LOCAL_RUNTIME_PATH_MAX);

    ctx->runtime_available = (runtime_kind != AI_LOCAL_RUNTIME_NONE);
    ctx->cloud_fallback_blocked = true; /* enforced: no implicit cloud */
    ctx->initialized = true;
    return 0;
}

int ai_local_adapter_add_model(ai_local_adapter_ctx_t *ctx,
                                const char *model_id,
                                const char *model_path,
                                uint32_t context_window,
                                uint64_t model_size_bytes)
{
    if (!ctx || !ctx->initialized || !model_id)
        return -EINVAL;

    spinlock_acquire(&ctx->lock);
    if (ctx->model_count >= AI_LOCAL_MAX_MODELS) {
        spinlock_release(&ctx->lock);
        return -ENOSPC;
    }

    for (uint32_t i = 0; i < AI_LOCAL_MAX_MODELS; i++) {
        if (ctx->models[i].active &&
            kstrcmp(ctx->models[i].model_id, model_id) == 0) {
            spinlock_release(&ctx->lock);
            return -EEXIST;
        }
    }

    ai_local_model_entry_t *m = &ctx->models[ctx->model_count];
    kmemset(m, 0, sizeof(*m));
    m->active = true;
    kstrlcpy(m->model_id, model_id, AI_PROVIDER_MODEL_MAX);
    if (model_path)
        kstrlcpy(m->model_path, model_path, AI_LOCAL_MODEL_PATH_MAX);
    m->context_window = context_window;
    m->model_size_bytes = model_size_bytes;
    ctx->model_count++;
    spinlock_release(&ctx->lock);
    return 0;
}

int ai_local_adapter_set_loaded(ai_local_adapter_ctx_t *ctx,
                                 const char *model_id,
                                 bool loaded)
{
    if (!ctx || !ctx->initialized || !model_id)
        return -EINVAL;

    spinlock_acquire(&ctx->lock);
    for (uint32_t i = 0; i < AI_LOCAL_MAX_MODELS; i++) {
        if (ctx->models[i].active &&
            kstrcmp(ctx->models[i].model_id, model_id) == 0) {
            ctx->models[i].loaded = loaded;
            spinlock_release(&ctx->lock);
            return 0;
        }
    }
    spinlock_release(&ctx->lock);
    return -ENOENT;
}

int ai_local_adapter_find_model(const ai_local_adapter_ctx_t *ctx,
                                 const char *model_id,
                                 ai_local_model_entry_t *out_model)
{
    if (!ctx || !ctx->initialized || !model_id || !out_model)
        return -EINVAL;

    for (uint32_t i = 0; i < AI_LOCAL_MAX_MODELS; i++) {
        if (ctx->models[i].active &&
            kstrcmp(ctx->models[i].model_id, model_id) == 0) {
            *out_model = ctx->models[i];
            return 0;
        }
    }
    return -ENOENT;
}

int ai_local_adapter_query(void *adapter_ctx,
                            const ai_provider_request_t *req,
                            ai_provider_response_t *out_resp)
{
    ai_local_adapter_ctx_t *ctx = (ai_local_adapter_ctx_t *)adapter_ctx;
    if (!ctx || !ctx->initialized || !req || !out_resp)
        return -EINVAL;

    kmemset(out_resp, 0, sizeof(*out_resp));

    if (!ctx->runtime_available) {
        out_resp->status_code = -EOPNOTSUPP;
        kstrlcpy(out_resp->error_msg, "no local runtime", AI_PROVIDER_ERROR_MAX);
        return -EOPNOTSUPP;
    }

    /* find the requested model */
    ai_local_model_entry_t model;
    int rc = ai_local_adapter_find_model(ctx, req->model_id, &model);
    if (rc != 0) {
        out_resp->status_code = -ENOENT;
        kstrlcpy(out_resp->error_msg, "model not found", AI_PROVIDER_ERROR_MAX);
        return -ENOENT;
    }

    if (!model.loaded) {
        out_resp->status_code = -EAGAIN;
        kstrlcpy(out_resp->error_msg, "model not loaded", AI_PROVIDER_ERROR_MAX);
        return -EAGAIN;
    }

    /* simulated local inference */
    spinlock_acquire(&ctx->lock);
    ctx->total_requests++;
    spinlock_release(&ctx->lock);

    out_resp->status_code = 0;
    out_resp->completed = true;
    out_resp->tokens_used = 1;
    kstrlcpy(out_resp->text, "[local-adapter-stub-response]", AI_PROVIDER_RESPONSE_MAX);
    return 0;
}

int ai_local_adapter_health_check(void *adapter_ctx)
{
    ai_local_adapter_ctx_t *ctx = (ai_local_adapter_ctx_t *)adapter_ctx;
    if (!ctx || !ctx->initialized) return -EINVAL;
    return ctx->runtime_available ? 0 : -EOPNOTSUPP;
}

int ai_local_adapter_shutdown(void *adapter_ctx)
{
    ai_local_adapter_ctx_t *ctx = (ai_local_adapter_ctx_t *)adapter_ctx;
    if (!ctx || !ctx->initialized) return -EINVAL;
    spinlock_acquire(&ctx->lock);
    ctx->runtime_available = false;
    spinlock_release(&ctx->lock);
    return 0;
}

static int local_init_stub(void *adapter_ctx)
{
    ai_local_adapter_ctx_t *ctx = (ai_local_adapter_ctx_t *)adapter_ctx;
    if (!ctx || !ctx->initialized) return -EINVAL;
    return 0;
}

int ai_local_adapter_get_ops(ai_provider_ops_t *out_ops)
{
    if (!out_ops) return -EINVAL;
    out_ops->init = local_init_stub;
    out_ops->query = ai_local_adapter_query;
    out_ops->health_check = ai_local_adapter_health_check;
    out_ops->shutdown = ai_local_adapter_shutdown;
    return 0;
}
