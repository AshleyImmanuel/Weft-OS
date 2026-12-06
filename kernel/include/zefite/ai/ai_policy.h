#ifndef ZEFITE_AI_AI_POLICY_H
#define ZEFITE_AI_AI_POLICY_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/apps/ai_broker.h"

#define AI_POLICY_MAX_TEXT_LEN   512U
#define AI_POLICY_REASON_MAX     96U

typedef enum ai_risk_tier {
    AI_RISK_READ_ONLY = 0,
    AI_RISK_LOW_IMPACT = 1,
    AI_RISK_SYSTEM_CHANGE = 2,
    AI_RISK_HIGH_IMPACT = 3,
    AI_RISK_DISALLOWED = 4,
    AI_RISK_COUNT
} ai_risk_tier_t;

typedef enum ai_trust_zone {
    AI_TRUST_UNTRUSTED_TEXT = 0,
    AI_TRUST_CLOUD_ADAPTER = 1,
    AI_TRUST_LOCAL_ADAPTER = 2,
    AI_TRUST_USER_CONFIRMED = 3,
    AI_TRUST_KERNEL_POLICY = 4,
    AI_TRUST_ZONE_COUNT
} ai_trust_zone_t;

typedef struct ai_policy_decision {
    bool allowed;
    int status_code;
    ai_risk_tier_t risk_tier;
    bool requires_confirmation;
    bool requires_preview;
    char reason[AI_POLICY_REASON_MAX];
} ai_policy_decision_t;

typedef struct ai_policy_ctx {
    spinlock_t lock;
    bool initialized;
    bool ai_enabled;
    bool local_only_enforced;
    uint64_t evaluated_count;
    uint64_t denied_count;
    uint64_t sanitized_count;
    uint64_t injection_blocked_count;
} ai_policy_ctx_t;

int ai_policy_init(ai_policy_ctx_t *ctx,
                   bool ai_enabled,
                   bool local_only_enforced);

int ai_policy_set_enabled(ai_policy_ctx_t *ctx, bool ai_enabled);

int ai_policy_set_local_only(ai_policy_ctx_t *ctx, bool local_only_enforced);

bool ai_policy_has_shell_metachars(const char *s);

bool ai_policy_has_path_traversal(const char *s);

bool ai_policy_is_wildcard_scope(const char *scope);

bool ai_policy_has_prompt_injection(const char *s);

int ai_policy_validate_identifier(const char *id,
                                  size_t max_len,
                                  bool allow_exact_wildcard);

int ai_policy_validate_untrusted_input(ai_policy_ctx_t *ctx,
                                       const char *input,
                                       size_t declared_len,
                                       size_t max_len);

int ai_policy_sanitize_untrusted_text(ai_policy_ctx_t *ctx,
                                      const char *input,
                                      size_t input_len,
                                      char *out_buf,
                                      size_t out_cap,
                                      size_t *out_len,
                                      bool *out_modified);

ai_risk_tier_t ai_policy_classify_broker_action(ai_action_kind_t action);

int ai_policy_check_boundary(ai_policy_ctx_t *ctx,
                             ai_trust_zone_t source_zone,
                             ai_risk_tier_t tier,
                             bool policy_authorized,
                             bool user_confirmed,
                             bool has_preview_ack,
                             const char *target_scope,
                             ai_policy_decision_t *out_decision);

const char *ai_policy_risk_tier_name(ai_risk_tier_t tier);

const char *ai_policy_trust_zone_name(ai_trust_zone_t zone);

#endif /* ZEFITE_AI_AI_POLICY_H */
