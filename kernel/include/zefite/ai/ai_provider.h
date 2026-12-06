#ifndef ZEFITE_AI_AI_PROVIDER_H
#define ZEFITE_AI_AI_PROVIDER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_policy.h"

/* I05 - Provider adapter interface: provider-neutral request/response contract.
 * Adapters are isolated behind this interface and independently removable. */

#define AI_PROVIDER_MAX_ADAPTERS      8U
#define AI_PROVIDER_ID_MAX           64U
#define AI_PROVIDER_NAME_MAX         64U
#define AI_PROVIDER_PROMPT_MAX      512U
#define AI_PROVIDER_RESPONSE_MAX   1024U
#define AI_PROVIDER_MODEL_MAX        64U
#define AI_PROVIDER_ERROR_MAX        96U

typedef enum ai_provider_kind {
    AI_PROVIDER_KIND_NONE = 0,
    AI_PROVIDER_KIND_CLOUD,
    AI_PROVIDER_KIND_LOCAL,
    AI_PROVIDER_KIND_COUNT
} ai_provider_kind_t;

typedef enum ai_provider_state {
    AI_PROVIDER_STATE_UNREGISTERED = 0,
    AI_PROVIDER_STATE_REGISTERED,
    AI_PROVIDER_STATE_READY,
    AI_PROVIDER_STATE_ERROR,
    AI_PROVIDER_STATE_DISABLED
} ai_provider_state_t;

typedef struct ai_provider_request {
    char model_id[AI_PROVIDER_MODEL_MAX];
    char prompt[AI_PROVIDER_PROMPT_MAX];
    uint32_t max_tokens;
    uint32_t temperature_tenths;  /* 0-20 representing 0.0-2.0 */
} ai_provider_request_t;

typedef struct ai_provider_response {
    int status_code;
    bool completed;
    bool rate_limited;
    uint32_t tokens_used;
    char text[AI_PROVIDER_RESPONSE_MAX];
    char error_msg[AI_PROVIDER_ERROR_MAX];
} ai_provider_response_t;

/* Provider adapter vtable: each adapter implements these function pointers */
typedef struct ai_provider_ops {
    int (*init)(void *adapter_ctx);
    int (*query)(void *adapter_ctx,
                 const ai_provider_request_t *req,
                 ai_provider_response_t *out_resp);
    int (*health_check)(void *adapter_ctx);
    int (*shutdown)(void *adapter_ctx);
} ai_provider_ops_t;

typedef struct ai_provider_adapter {
    bool active;
    ai_provider_kind_t kind;
    ai_provider_state_t state;
    char provider_id[AI_PROVIDER_ID_MAX];
    char display_name[AI_PROVIDER_NAME_MAX];
    ai_provider_ops_t ops;
    void *adapter_ctx;
    uint64_t request_count;
    uint64_t error_count;
    uint64_t rate_limit_count;
} ai_provider_adapter_t;

typedef struct ai_provider_registry {
    spinlock_t lock;
    bool initialized;
    ai_provider_adapter_t adapters[AI_PROVIDER_MAX_ADAPTERS];
    uint32_t adapter_count;
    uint64_t total_requests;
    uint64_t total_errors;
} ai_provider_registry_t;

int ai_provider_registry_init(ai_provider_registry_t *reg);

int ai_provider_register(ai_provider_registry_t *reg,
                          const char *provider_id,
                          const char *display_name,
                          ai_provider_kind_t kind,
                          const ai_provider_ops_t *ops,
                          void *adapter_ctx);

int ai_provider_unregister(ai_provider_registry_t *reg,
                            const char *provider_id);

int ai_provider_find(const ai_provider_registry_t *reg,
                      const char *provider_id,
                      ai_provider_adapter_t *out_adapter);

int ai_provider_set_state(ai_provider_registry_t *reg,
                           const char *provider_id,
                           ai_provider_state_t new_state);

int ai_provider_query(ai_provider_registry_t *reg,
                       const char *provider_id,
                       const ai_provider_request_t *req,
                       ai_provider_response_t *out_resp);

int ai_provider_health_check(ai_provider_registry_t *reg,
                              const char *provider_id);

int ai_provider_list_by_kind(const ai_provider_registry_t *reg,
                              ai_provider_kind_t kind,
                              ai_provider_adapter_t *out_adapters,
                              size_t max_adapters,
                              size_t *out_count);

const char *ai_provider_kind_name(ai_provider_kind_t kind);
const char *ai_provider_state_name(ai_provider_state_t state);

#endif /* ZEFITE_AI_AI_PROVIDER_H */
