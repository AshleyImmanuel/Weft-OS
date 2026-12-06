#ifndef ZEFITE_AI_AI_CLOUD_ADAPTER_H
#define ZEFITE_AI_AI_CLOUD_ADAPTER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_provider.h"

/* I06 - Cloud provider adapter: connects one cloud AI provider.
 * Keys never enter logs or source. Errors and rate limits handled. */

#define AI_CLOUD_MAX_MODELS          8U
#define AI_CLOUD_ENDPOINT_MAX      128U
#define AI_CLOUD_KEY_REF_MAX        64U
#define AI_CLOUD_RETRY_MAX           3U
#define AI_CLOUD_RATE_LIMIT_WINDOW  60U  /* seconds */
#define AI_CLOUD_RATE_LIMIT_MAX     30U  /* requests per window */

typedef enum ai_cloud_auth_method {
    AI_CLOUD_AUTH_NONE = 0,
    AI_CLOUD_AUTH_KEY_REF,
    AI_CLOUD_AUTH_TOKEN_REF
} ai_cloud_auth_method_t;

typedef struct ai_cloud_model_entry {
    bool active;
    char model_id[AI_PROVIDER_MODEL_MAX];
    uint32_t max_context_tokens;
    uint32_t max_output_tokens;
} ai_cloud_model_entry_t;

typedef struct ai_cloud_adapter_ctx {
    spinlock_t lock;
    bool initialized;
    bool connected;
    char endpoint[AI_CLOUD_ENDPOINT_MAX];
    ai_cloud_auth_method_t auth_method;
    char key_ref[AI_CLOUD_KEY_REF_MAX];  /* opaque reference, NOT the key */
    ai_cloud_model_entry_t models[AI_CLOUD_MAX_MODELS];
    uint32_t model_count;
    uint32_t retry_count;
    uint32_t rate_window_start;
    uint32_t rate_window_count;
    uint64_t total_requests;
    uint64_t total_errors;
    uint64_t total_rate_limited;
} ai_cloud_adapter_ctx_t;

int ai_cloud_adapter_init(ai_cloud_adapter_ctx_t *ctx,
                           const char *endpoint,
                           ai_cloud_auth_method_t auth_method,
                           const char *key_ref);

int ai_cloud_adapter_add_model(ai_cloud_adapter_ctx_t *ctx,
                                const char *model_id,
                                uint32_t max_context_tokens,
                                uint32_t max_output_tokens);

int ai_cloud_adapter_query(void *adapter_ctx,
                            const ai_provider_request_t *req,
                            ai_provider_response_t *out_resp);

int ai_cloud_adapter_health_check(void *adapter_ctx);

int ai_cloud_adapter_shutdown(void *adapter_ctx);

int ai_cloud_adapter_get_ops(ai_provider_ops_t *out_ops);

int ai_cloud_adapter_check_rate_limit(ai_cloud_adapter_ctx_t *ctx,
                                       uint32_t current_epoch);

int ai_cloud_adapter_find_model(const ai_cloud_adapter_ctx_t *ctx,
                                 const char *model_id,
                                 ai_cloud_model_entry_t *out_model);

#endif /* ZEFITE_AI_AI_CLOUD_ADAPTER_H */
