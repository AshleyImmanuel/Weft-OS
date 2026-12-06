#ifndef ZEFITE_AI_AI_TOOL_REGISTRY_H
#define ZEFITE_AI_AI_TOOL_REGISTRY_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/ai_broker.h"
#include "zefite/ai/ai_policy.h"

#define AI_TOOL_ZAB_MAGIC             0x5A414231U
#define AI_TOOL_SCHEMA_VERSION_MAJOR  1U
#define AI_TOOL_SCHEMA_VERSION_MINOR  0U
#define AI_TOOL_MAX_TOOLS             24U
#define AI_TOOL_MAX_PARAMS            6U
#define AI_TOOL_ID_MAX                64U
#define AI_TOOL_PARAM_NAME_MAX        32U
#define AI_TOOL_PARAM_VAL_MAX         64U
#define AI_TOOL_DESC_MAX              96U

typedef enum ai_tool_param_type {
    AI_PARAM_TYPE_NONE = 0,
    AI_PARAM_TYPE_IDENT,
    AI_PARAM_TYPE_PATH,
    AI_PARAM_TYPE_UINT64,
    AI_PARAM_TYPE_BOOL,
    AI_PARAM_TYPE_ENUM
} ai_tool_param_type_t;

typedef struct ai_tool_param_desc {
    char name[AI_TOOL_PARAM_NAME_MAX];
    ai_tool_param_type_t type;
    bool required;
    uint16_t max_len;
    uint64_t min_u64;
    uint64_t max_u64;
} ai_tool_param_desc_t;

typedef struct ai_tool_param_arg {
    char name[AI_TOOL_PARAM_NAME_MAX];
    char value[AI_TOOL_PARAM_VAL_MAX];
} ai_tool_param_arg_t;

typedef struct ai_tool_desc {
    bool active;
    bool allowlisted;
    uint32_t zab_magic;
    uint16_t schema_major;
    uint16_t schema_minor;
    char tool_id[AI_TOOL_ID_MAX];
    char summary[AI_TOOL_DESC_MAX];
    ai_risk_tier_t risk_tier;
    ai_action_kind_t broker_action;
    bool requires_confirmation;
    bool requires_dry_run_preview;
    uint8_t param_count;
    ai_tool_param_desc_t params[AI_TOOL_MAX_PARAMS];
} ai_tool_desc_t;

/* Untrusted inference output: carries NO auth tokens or confirmation flags */
typedef struct ai_tool_proposal {
    uint32_t zab_magic;
    uint16_t schema_major;
    uint16_t schema_minor;
    ai_trust_zone_t source_zone;
    char tool_id[AI_TOOL_ID_MAX];
    char target_id[AI_TOOL_ID_MAX];
    uint8_t arg_count;
    ai_tool_param_arg_t args[AI_TOOL_MAX_PARAMS];
} ai_tool_proposal_t;

/* Kernel-owned authorization context: physically separate from ai_tool_proposal_t */
typedef struct ai_tool_auth_ctx {
    uint64_t token_id;
    uint64_t current_epoch;
    bool policy_authorized;
    bool user_confirmed;
    bool has_preview_ack;
    uint64_t expected_download_bytes;
} ai_tool_auth_ctx_t;

/* Registry-sealed validated call binding */
typedef struct ai_zab_validated_call {
    bool validated;
    uint32_t zab_magic;
    uint16_t schema_major;
    uint16_t schema_minor;
    ai_tool_desc_t tool;
    ai_tool_proposal_t proposal;
    uint8_t binding_hmac[SHA256_DIGEST_SIZE];
} ai_zab_validated_call_t;

typedef struct ai_tool_registry {
    spinlock_t lock;
    bool initialized;
    uint8_t validation_key[32];
    ai_tool_desc_t tools[AI_TOOL_MAX_TOOLS];
    uint32_t tool_count;
    uint64_t validation_pass_count;
    uint64_t validation_fail_count;
} ai_tool_registry_t;

int ai_tool_registry_init(ai_tool_registry_t *reg);

int ai_tool_registry_register(ai_tool_registry_t *reg,
                              const ai_tool_desc_t *desc);

int ai_tool_registry_register_builtins(ai_tool_registry_t *reg);

int ai_tool_registry_set_allowlisted(ai_tool_registry_t *reg,
                                     const char *tool_id,
                                     bool allowlisted);

int ai_tool_registry_find(const ai_tool_registry_t *reg,
                          const char *tool_id,
                          ai_tool_desc_t *out_desc);

int ai_tool_registry_validate_proposal(ai_tool_registry_t *reg,
                                       ai_policy_ctx_t *policy,
                                       const ai_tool_proposal_t *proposal,
                                       ai_zab_validated_call_t *out_call,
                                       ai_tool_desc_t *out_tool);

int ai_tool_registry_verify_validated_call(const ai_tool_registry_t *reg,
                                           const ai_zab_validated_call_t *call);

int ai_tool_registry_call_to_broker_request(ai_tool_registry_t *reg,
                                            ai_policy_ctx_t *policy,
                                            const ai_zab_validated_call_t *call,
                                            const ai_tool_auth_ctx_t *auth,
                                            ai_action_request_t *out_req);

int ai_tool_registry_to_broker_request(ai_tool_registry_t *reg,
                                       ai_policy_ctx_t *policy,
                                       const ai_tool_proposal_t *proposal,
                                       const ai_tool_auth_ctx_t *auth,
                                       ai_action_request_t *out_req);

int ai_tool_registry_execute_via_broker(ai_tool_registry_t *reg,
                                        ai_policy_ctx_t *policy,
                                        ai_broker_t *broker,
                                        const ai_scoped_token_t *presented_token,
                                        const ai_tool_proposal_t *proposal,
                                        const ai_tool_auth_ctx_t *auth,
                                        const pkg_txn_store_t *store,
                                        const settings_app_t *settings,
                                        ai_action_response_t *out_resp);

#endif /* ZEFITE_AI_AI_TOOL_REGISTRY_H */
