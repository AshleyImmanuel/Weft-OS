#ifndef ZEFITE_APPS_AI_BROKER_H
#define ZEFITE_APPS_AI_BROKER_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/apps/cap_manifest.h"
#include "zefite/apps/pkg_preview.h"
#include "zefite/apps/cap_ui.h"

#define AI_BROKER_MAX_TOKENS          16U
#define AI_BROKER_MAX_AUDIT           64U
#define AI_BROKER_MAX_TOKEN_TTL_SECS  300ULL  /* INVARIANT: hard ceiling 5 min TTL */
#define AI_BROKER_SCOPE_MAX           64U
#define AI_BROKER_NOTE_MAX            96U

/* Strictly Typed Permitted Operations (Explicitly NO Arbitrary Shell) */
typedef enum ai_action_kind {
    AI_ACT_QUERY_STATUS = 0,
    AI_ACT_READ_SETTING,
    AI_ACT_PREVIEW_CAPABILITY,
    AI_ACT_INSTALL_CAPABILITY,
    AI_ACT_REMOVE_CAPABILITY,
    AI_ACT_COUNT
} ai_action_kind_t;

#define AI_ACT_BIT(kind) (1U << (uint32_t)(kind))

/* Short-Lived Scoped Token */
typedef struct ai_scoped_token {
    bool active;
    bool revoked;
    uint64_t token_id;
    uint64_t issued_epoch;
    uint64_t expires_epoch;
    uint32_t allowed_actions_mask;
    uint32_t remaining_uses;
    char target_scope[AI_BROKER_SCOPE_MAX];
    uint8_t auth_hmac[SHA256_DIGEST_SIZE];
} ai_scoped_token_t;

/* Broker Request Envelope */
typedef struct ai_action_request {
    ai_action_kind_t action;
    uint64_t token_id;
    uint64_t current_epoch;
    char target_id[AI_BROKER_SCOPE_MAX];
    char param[AI_BROKER_SCOPE_MAX];
    bool user_confirmed;
    bool has_preview_ack;
    uint64_t expected_download_bytes;
} ai_action_request_t;

/* Broker Audit Record */
typedef struct ai_audit_entry {
    uint64_t seq;
    uint64_t epoch;
    uint32_t action;
    uint64_t token_id;
    int status_code;
    bool granted;
    char target_id[AI_BROKER_SCOPE_MAX];
    char note[AI_BROKER_NOTE_MAX];
} ai_audit_entry_t;

/* Broker Decision Result */
typedef struct ai_action_response {
    int status_code;
    bool allowed;
    uint64_t audit_seq;
    char summary[AI_BROKER_NOTE_MAX];
} ai_action_response_t;

/* AI Broker Context */
typedef struct ai_broker {
    spinlock_t lock;
    bool initialized;
    bool enabled;
    uint8_t session_hmac_key[32];
    uint64_t next_token_id;
    uint64_t next_audit_seq;
    ai_scoped_token_t tokens[AI_BROKER_MAX_TOKENS];
    ai_audit_entry_t audit[AI_BROKER_MAX_AUDIT];
    uint32_t audit_count;
    uint32_t granted_count;
    uint32_t denied_count;
} ai_broker_t;

int ai_broker_init(ai_broker_t *broker,
                   const uint8_t session_key[32],
                   bool ai_platform_enabled);

int ai_broker_set_enabled(ai_broker_t *broker, bool enabled);

int ai_broker_issue_token(ai_broker_t *broker,
                          uint64_t current_epoch,
                          uint64_t ttl_seconds,
                          uint32_t allowed_actions_mask,
                          const char *target_scope,
                          uint32_t max_uses,
                          ai_scoped_token_t *out_token);

int ai_broker_revoke_token(ai_broker_t *broker, uint64_t token_id);

int ai_broker_execute(ai_broker_t *broker,
                      const ai_scoped_token_t *presented_token,
                      const ai_action_request_t *req,
                      const pkg_txn_store_t *store,
                      const settings_app_t *settings,
                      ai_action_response_t *out_resp);

#endif /* ZEFITE_APPS_AI_BROKER_H */
