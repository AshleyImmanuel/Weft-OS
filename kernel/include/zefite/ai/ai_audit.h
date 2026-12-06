#ifndef ZEFITE_AI_AI_AUDIT_H
#define ZEFITE_AI_AI_AUDIT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/identity.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/ai_broker.h"
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_tool_registry.h"

#define AI_AUDIT_RING_CAPACITY  64U
#define AI_AUDIT_MAX_PREVIEWS   16U
#define AI_AUDIT_MAX_CONSENTS   16U
#define AI_AUDIT_CANON_MAX      192U
#define AI_AUDIT_SUMMARY_MAX    160U

typedef enum ai_audit_outcome {
    AI_AUDIT_PREVIEW = 0,
    AI_AUDIT_CONSENT_GRANTED,
    AI_AUDIT_CONSENT_REVOKED,
    AI_AUDIT_EXECUTED,
    AI_AUDIT_DENIED
} ai_audit_outcome_t;

typedef struct ai_dry_run_preview {
    bool active;
    uint64_t preview_id;
    uid_t caller_uid;
    ai_risk_tier_t risk_tier;
    uint64_t created_epoch;
    uint64_t expires_epoch;
    bool requires_explicit_consent;
    bool reversible;
    char tool_id[AI_TOOL_ID_MAX];
    char target_id[AI_BROKER_SCOPE_MAX];
    char params_canonical[AI_AUDIT_CANON_MAX];
    char effect_summary[AI_AUDIT_SUMMARY_MAX];
    uint8_t preview_sha256[SHA256_DIGEST_SIZE];
} ai_dry_run_preview_t;

typedef struct ai_consent_record {
    bool active;
    bool revoked;
    bool consumed;
    uint64_t consent_id;
    uint64_t preview_id;
    uid_t caller_uid;
    ai_risk_tier_t risk_tier;
    uint64_t granted_epoch;
    uint64_t expires_epoch;
    char tool_id[AI_TOOL_ID_MAX];
    char target_id[AI_BROKER_SCOPE_MAX];
    uint8_t approved_preview_sha256[SHA256_DIGEST_SIZE];
} ai_consent_record_t;

typedef struct ai_audit_record {
    uint64_t seq;
    uint64_t epoch;
    uid_t caller_uid;
    uint64_t grant_id;
    uint64_t consent_id;
    ai_risk_tier_t risk_tier;
    ai_audit_outcome_t outcome;
    int status_code;
    char tool_id[AI_TOOL_ID_MAX];
    char target_id[AI_BROKER_SCOPE_MAX];
    char summary[AI_AUDIT_SUMMARY_MAX];
    uint8_t digest[SHA256_DIGEST_SIZE];
} ai_audit_record_t;

typedef struct ai_audit_query {
    bool filter_uid;
    uid_t caller_uid;
    bool filter_outcome;
    ai_audit_outcome_t outcome;
    uint64_t min_seq;
    char tool_id[AI_TOOL_ID_MAX];
} ai_audit_query_t;

typedef struct ai_audit_stats {
    uint32_t ring_count;
    uint64_t next_seq;
    uint32_t preview_count;
    uint32_t consent_count;
    uint32_t executed_count;
    uint32_t denied_count;
    uint32_t revoked_count;
} ai_audit_stats_t;

typedef struct ai_audit_ctx {
    spinlock_t lock;
    bool initialized;
    uint64_t next_seq;
    uint64_t next_preview_id;
    uint64_t next_consent_id;
    ai_audit_record_t ring[AI_AUDIT_RING_CAPACITY];
    uint32_t ring_count;
    ai_dry_run_preview_t previews[AI_AUDIT_MAX_PREVIEWS];
    ai_consent_record_t consents[AI_AUDIT_MAX_CONSENTS];
    ai_audit_stats_t stats;
} ai_audit_ctx_t;

int ai_audit_init(ai_audit_ctx_t *ctx);

int ai_audit_redact_secrets(const char *src, char *dst, size_t dst_cap);

int ai_audit_canonicalize_args(const ai_tool_param_arg_t *args,
                               uint8_t arg_count,
                               char *out_buf,
                               size_t out_cap);

int ai_audit_create_preview(ai_audit_ctx_t *ctx,
                            uid_t caller_uid,
                            const ai_tool_desc_t *tool,
                            const ai_tool_proposal_t *proposal,
                            uint64_t current_epoch,
                            uint64_t ttl_seconds,
                            bool reversible,
                            const char *effect_summary,
                            ai_dry_run_preview_t *out_preview);

int ai_audit_record_consent(ai_audit_ctx_t *ctx,
                            uint64_t preview_id,
                            uid_t caller_uid,
                            uint64_t current_epoch,
                            ai_consent_record_t *out_consent);

int ai_audit_revoke_consent(ai_audit_ctx_t *ctx,
                            uint64_t consent_id,
                            uid_t actor_uid,
                            uint64_t current_epoch);

int ai_audit_verify_consent_and_consume(ai_audit_ctx_t *ctx,
                                        uint64_t preview_id,
                                        uint64_t consent_id,
                                        uid_t caller_uid,
                                        uint64_t grant_id,
                                        const ai_tool_desc_t *tool,
                                        const ai_tool_proposal_t *exec_proposal,
                                        uint64_t current_epoch,
                                        const char *exec_summary);

int ai_audit_log_event(ai_audit_ctx_t *ctx,
                       uint64_t epoch,
                       uid_t caller_uid,
                       uint64_t grant_id,
                       uint64_t consent_id,
                       ai_risk_tier_t risk_tier,
                       ai_audit_outcome_t outcome,
                       int status_code,
                       const char *tool_id,
                       const char *target_id,
                       const char *summary,
                       const uint8_t *optional_digest);

int ai_audit_query_records(const ai_audit_ctx_t *ctx,
                           const ai_audit_query_t *filter,
                           ai_audit_record_t *out_records,
                           size_t max_records,
                           size_t *out_count);

int ai_audit_query_consents(const ai_audit_ctx_t *ctx,
                            uid_t caller_uid,
                            bool active_only,
                            ai_consent_record_t *out_consents,
                            size_t max_consents,
                            size_t *out_count);

int ai_audit_get_stats(const ai_audit_ctx_t *ctx, ai_audit_stats_t *out_stats);

#endif /* ZEFITE_AI_AI_AUDIT_H */
