#ifndef ZEFITE_AI_AI_LOCAL_ADAPTER_H
#define ZEFITE_AI_AI_LOCAL_ADAPTER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_provider.h"

/* I07 - Local model adapter: connects local inference runtime.
 * No implicit cloud fallback in local-only mode. */

#define AI_LOCAL_MAX_MODELS         8U
#define AI_LOCAL_RUNTIME_PATH_MAX  128U
#define AI_LOCAL_MODEL_PATH_MAX    128U

typedef enum ai_local_runtime_kind {
    AI_LOCAL_RUNTIME_NONE = 0,
    AI_LOCAL_RUNTIME_BUILTIN,
    AI_LOCAL_RUNTIME_EXTERNAL,
    AI_LOCAL_RUNTIME_COUNT
} ai_local_runtime_kind_t;

typedef struct ai_local_model_entry {
    bool active;
    bool loaded;
    char model_id[AI_PROVIDER_MODEL_MAX];
    char model_path[AI_LOCAL_MODEL_PATH_MAX];
    uint32_t context_window;
    uint64_t model_size_bytes;
} ai_local_model_entry_t;

typedef struct ai_local_adapter_ctx {
    spinlock_t lock;
    bool initialized;
    bool runtime_available;
    ai_local_runtime_kind_t runtime_kind;
    char runtime_path[AI_LOCAL_RUNTIME_PATH_MAX];
    ai_local_model_entry_t models[AI_LOCAL_MAX_MODELS];
    uint32_t model_count;
    bool cloud_fallback_blocked;
    uint64_t total_requests;
    uint64_t total_errors;
} ai_local_adapter_ctx_t;

int ai_local_adapter_init(ai_local_adapter_ctx_t *ctx,
                           ai_local_runtime_kind_t runtime_kind,
                           const char *runtime_path);

int ai_local_adapter_add_model(ai_local_adapter_ctx_t *ctx,
                                const char *model_id,
                                const char *model_path,
                                uint32_t context_window,
                                uint64_t model_size_bytes);

int ai_local_adapter_set_loaded(ai_local_adapter_ctx_t *ctx,
                                 const char *model_id,
                                 bool loaded);

int ai_local_adapter_query(void *adapter_ctx,
                            const ai_provider_request_t *req,
                            ai_provider_response_t *out_resp);

int ai_local_adapter_health_check(void *adapter_ctx);

int ai_local_adapter_shutdown(void *adapter_ctx);

int ai_local_adapter_get_ops(ai_provider_ops_t *out_ops);

int ai_local_adapter_find_model(const ai_local_adapter_ctx_t *ctx,
                                 const char *model_id,
                                 ai_local_model_entry_t *out_model);

#endif /* ZEFITE_AI_AI_LOCAL_ADAPTER_H */
