#ifndef ZEFITE_AI_AI_PERM_ENGINE_H
#define ZEFITE_AI_AI_PERM_ENGINE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/identity.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/ai_broker.h"
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_tool_registry.h"

#define AI_PERM_MAX_GRANTS    32U
#define AI_PERM_MAX_TTL_SECS  AI_BROKER_MAX_TOKEN_TTL_SECS

typedef struct ai_perm_grant {
    bool active;
    bool revoked;
    uint64_t grant_id;
    uid_t caller_uid;
    ai_risk_tier_t max_risk_tier;
    char tool_id_pattern[AI_TOOL_ID_MAX];
    char target_scope[AI_BROKER_SCOPE_MAX];
    uint64_t issued_epoch;
    uint64_t expires_epoch;
    uint32_t max_invocations;
    uint32_t remaining_invocations;
    bool bound_to_broker_token;
    uint64_t broker_token_id;
    uint8_t token_binding_sha256[SHA256_DIGEST_SIZE];
} ai_perm_grant_t;

typedef struct ai_perm_decision {
    bool allowed;
    int status_code;
    uint64_t grant_id;
    uint32_t remaining_invocations;
    char reason[AI_POLICY_REASON_MAX];
} ai_perm_decision_t;

typedef struct ai_perm_engine {
    spinlock_t lock;
    bool initialized;
    uint64_t next_grant_id;
    ai_perm_grant_t grants[AI_PERM_MAX_GRANTS];
    uint32_t granted_count;
    uint32_t denied_count;
    uint32_t revoked_count;
} ai_perm_engine_t;

int ai_perm_engine_init(ai_perm_engine_t *eng);

uint32_t ai_perm_required_identity_rights(ai_risk_tier_t tier);

bool ai_perm_scope_matches(const char *grant_scope,
                           const char *requested_target,
                           ai_risk_tier_t tier);

int ai_perm_grant_issue(ai_perm_engine_t *eng,
                        uid_t caller_uid,
                        ai_risk_tier_t max_risk_tier,
                        const char *tool_id_pattern,
                        const char *target_scope,
                        uint64_t current_epoch,
                        uint64_t ttl_seconds,
                        uint32_t max_invocations,
                        ai_perm_grant_t *out_grant);

int ai_perm_grant_bind_broker_token(ai_perm_engine_t *eng,
                                    uint64_t grant_id,
                                    ai_broker_t *broker,
                                    uint64_t current_epoch,
                                    uint32_t allowed_actions_mask,
                                    ai_scoped_token_t *out_token);

int ai_perm_revoke_grant(ai_perm_engine_t *eng,
                         uint64_t grant_id,
                         ai_broker_t *optional_broker);

int ai_perm_revoke_uid(ai_perm_engine_t *eng,
                       uid_t caller_uid,
                       ai_broker_t *optional_broker);

int ai_perm_check_preview(const ai_perm_engine_t *eng,
                          uint64_t grant_id,
                          uid_t caller_uid,
                          const ai_tool_desc_t *tool,
                          const char *target_id,
                          uint64_t current_epoch,
                          const ai_scoped_token_t *optional_token,
                          ai_perm_decision_t *out_decision);

int ai_perm_check_and_consume(ai_perm_engine_t *eng,
                              uint64_t grant_id,
                              uid_t caller_uid,
                              const ai_tool_desc_t *tool,
                              const char *target_id,
                              uint64_t current_epoch,
                              const ai_scoped_token_t *optional_token,
                              ai_perm_decision_t *out_decision);

#endif /* ZEFITE_AI_AI_PERM_ENGINE_H */
