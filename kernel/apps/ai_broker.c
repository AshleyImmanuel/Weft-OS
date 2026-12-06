#include "zefite/apps/ai_broker.h"
#include "zefite/lib/sha256.h"
#include "zefite/kstring.h"

static bool is_mutating_action_mask(uint32_t mask) {
    uint32_t mut_bits = AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY) |
                        AI_ACT_BIT(AI_ACT_REMOVE_CAPABILITY);
    return (mask & mut_bits) != 0;
}

static bool has_shell_metachars(const char *s) {
    if (!s) {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20U || c == 0x7FU || c == ';' || c == '|' || c == '&' ||
            c == '`' || c == '$' || c == '<' || c == '>' || c == '\\' || c == ' ') {
            return true;
        }
    }
    return false;
}

static void compute_token_hmac(const uint8_t key[32],
                               const ai_scoped_token_t *tok,
                               uint8_t out_mac[SHA256_DIGEST_SIZE]) {
    uint8_t msg[128];
    kmemset(msg, 0, sizeof(msg));
    size_t pos = 0;

    kmemcpy(msg + pos, &tok->token_id, sizeof(tok->token_id)); pos += 8;
    kmemcpy(msg + pos, &tok->issued_epoch, sizeof(tok->issued_epoch)); pos += 8;
    kmemcpy(msg + pos, &tok->expires_epoch, sizeof(tok->expires_epoch)); pos += 8;
    kmemcpy(msg + pos, &tok->allowed_actions_mask, sizeof(tok->allowed_actions_mask)); pos += 4;
    size_t slen = kstrlen(tok->target_scope);
    if (slen > AI_BROKER_SCOPE_MAX) slen = AI_BROKER_SCOPE_MAX;
    kmemcpy(msg + pos, tok->target_scope, slen); pos += slen;

    /* RFC 2104 HMAC-SHA256 over canonical token payload */
    uint8_t k_ipad[64];
    uint8_t k_opad[64];
    uint8_t inner_hash[SHA256_DIGEST_SIZE];
    for (size_t i = 0; i < 64; i++) {
        uint8_t kb = (i < 32) ? key[i] : 0U;
        k_ipad[i] = (uint8_t)(kb ^ 0x36U);
        k_opad[i] = (uint8_t)(kb ^ 0x5CU);
    }

    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, k_ipad, sizeof(k_ipad));
    sha256_update(&ctx, msg, pos);
    sha256_final(&ctx, inner_hash);

    sha256_init(&ctx);
    sha256_update(&ctx, k_opad, sizeof(k_opad));
    sha256_update(&ctx, inner_hash, sizeof(inner_hash));
    sha256_final(&ctx, out_mac);
}

static uint64_t append_audit_locked(ai_broker_t *broker,
                                    uint64_t epoch,
                                    uint32_t action,
                                    uint64_t token_id,
                                    int status_code,
                                    bool granted,
                                    const char *target_id,
                                    const char *note) {
    uint32_t slot = broker->audit_count < AI_BROKER_MAX_AUDIT
                    ? broker->audit_count++
                    : (uint32_t)(broker->next_audit_seq % AI_BROKER_MAX_AUDIT);

    ai_audit_entry_t *e = &broker->audit[slot];
    kmemset(e, 0, sizeof(*e));
    e->seq = broker->next_audit_seq++;
    e->epoch = epoch;
    e->action = action;
    e->token_id = token_id;
    e->status_code = status_code;
    e->granted = granted;
    if (target_id) {
        kstrlcpy(e->target_id, target_id, sizeof(e->target_id));
    }
    if (note) {
        kstrlcpy(e->note, note, sizeof(e->note));
    }
    return e->seq;
}

static int finish_denied(ai_broker_t *broker,
                         const ai_action_request_t *req,
                         int err,
                         const char *reason,
                         ai_action_response_t *out_resp) {
    broker->denied_count++;
    uint64_t seq = append_audit_locked(broker,
                                       req ? req->current_epoch : 0,
                                       req ? (uint32_t)req->action : 0xFFFFFFFFU,
                                       req ? req->token_id : 0,
                                       err,
                                       false,
                                       req ? req->target_id : "",
                                       reason);
    if (out_resp) {
        kmemset(out_resp, 0, sizeof(*out_resp));
        out_resp->status_code = err;
        out_resp->allowed = false;
        out_resp->audit_seq = seq;
        kstrlcpy(out_resp->summary, reason, sizeof(out_resp->summary));
    }
    return err;
}

int ai_broker_init(ai_broker_t *broker,
                   const uint8_t session_key[32],
                   bool ai_platform_enabled) {
    if (!broker || !session_key) {
        return -EINVAL;
    }
    kmemset(broker, 0, sizeof(*broker));
    spinlock_init(&broker->lock);
    kmemcpy(broker->session_hmac_key, session_key, 32);
    broker->initialized = true;
    broker->enabled = ai_platform_enabled;
    broker->next_token_id = 1;
    broker->next_audit_seq = 1;
    return 0;
}

int ai_broker_set_enabled(ai_broker_t *broker, bool enabled) {
    if (!broker || !broker->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&broker->lock);
    broker->enabled = enabled;
    spinlock_irqrestore(&broker->lock, flags);
    return 0;
}

int ai_broker_issue_token(ai_broker_t *broker,
                          uint64_t current_epoch,
                          uint64_t ttl_seconds,
                          uint32_t allowed_actions_mask,
                          const char *target_scope,
                          uint32_t max_uses,
                          ai_scoped_token_t *out_token) {
    if (!broker || !broker->initialized || !target_scope || !out_token) {
        return -EINVAL;
    }
    if (ttl_seconds == 0 || ttl_seconds > AI_BROKER_MAX_TOKEN_TTL_SECS || max_uses == 0) {
        return -EINVAL;
    }
    uint32_t all_valid_mask = (1U << AI_ACT_COUNT) - 1U;
    if (allowed_actions_mask == 0 || (allowed_actions_mask & ~all_valid_mask) != 0) {
        return -EINVAL;
    }
    if (has_shell_metachars(target_scope) || target_scope[0] == '\0') {
        return -EINVAL;
    }
    /* Mutating tokens must never carry wildcard scope */
    if (is_mutating_action_mask(allowed_actions_mask) && kstrcmp(target_scope, "*") == 0) {
        return -EPERM;
    }

    uint64_t flags = spinlock_irqsave(&broker->lock);
    if (!broker->enabled) {
        spinlock_irqrestore(&broker->lock, flags);
        return -EACCES;
    }

    ai_scoped_token_t *slot = NULL;
    for (size_t i = 0; i < AI_BROKER_MAX_TOKENS; i++) {
        if (!broker->tokens[i].active) {
            slot = &broker->tokens[i];
            break;
        }
    }
    if (!slot) {
        spinlock_irqrestore(&broker->lock, flags);
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->token_id = broker->next_token_id++;
    slot->issued_epoch = current_epoch;
    slot->expires_epoch = current_epoch + ttl_seconds;
    slot->allowed_actions_mask = allowed_actions_mask;
    slot->remaining_uses = max_uses;
    kstrlcpy(slot->target_scope, target_scope, sizeof(slot->target_scope));
    compute_token_hmac(broker->session_hmac_key, slot, slot->auth_hmac);

    *out_token = *slot;
    spinlock_irqrestore(&broker->lock, flags);
    return 0;
}

int ai_broker_revoke_token(ai_broker_t *broker, uint64_t token_id) {
    if (!broker || !broker->initialized || token_id == 0) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&broker->lock);
    for (size_t i = 0; i < AI_BROKER_MAX_TOKENS; i++) {
        if (broker->tokens[i].active && broker->tokens[i].token_id == token_id) {
            broker->tokens[i].revoked = true;
            broker->tokens[i].remaining_uses = 0;
            spinlock_irqrestore(&broker->lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&broker->lock, flags);
    return -ENOENT;
}

int ai_broker_execute(ai_broker_t *broker,
                      const ai_scoped_token_t *presented_token,
                      const ai_action_request_t *req,
                      const pkg_txn_store_t *store,
                      const settings_app_t *settings,
                      ai_action_response_t *out_resp) {
    if (!broker || !broker->initialized || !req || !out_resp) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&broker->lock);

    if (!broker->enabled) {
        int rc = finish_denied(broker, req, -EACCES, "ai broker disabled", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if ((uint32_t)req->action >= AI_ACT_COUNT) {
        int rc = finish_denied(broker, req, -EOPNOTSUPP, "unrecognized or shell opcode denied", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if (has_shell_metachars(req->target_id) || has_shell_metachars(req->param)) {
        int rc = finish_denied(broker, req, -EPERM, "shell metacharacters denied", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if (!presented_token || presented_token->token_id != req->token_id) {
        int rc = finish_denied(broker, req, -EACCES, "missing or mismatched token", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    ai_scoped_token_t *stored = NULL;
    for (size_t i = 0; i < AI_BROKER_MAX_TOKENS; i++) {
        if (broker->tokens[i].active && broker->tokens[i].token_id == presented_token->token_id) {
            stored = &broker->tokens[i];
            break;
        }
    }
    if (!stored || stored->revoked) {
        int rc = finish_denied(broker, req, -EACCES, "unknown or revoked token", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    uint8_t expected_mac[SHA256_DIGEST_SIZE];
    compute_token_hmac(broker->session_hmac_key, stored, expected_mac);
    if (kmemcmp(expected_mac, presented_token->auth_hmac, SHA256_DIGEST_SIZE) != 0) {
        int rc = finish_denied(broker, req, -EPERM, "forged token HMAC", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if (req->current_epoch < stored->issued_epoch || req->current_epoch > stored->expires_epoch) {
        int rc = finish_denied(broker, req, -ETIMEDOUT, "scoped token expired", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if (stored->remaining_uses == 0) {
        int rc = finish_denied(broker, req, -EACCES, "token uses exhausted", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if ((stored->allowed_actions_mask & AI_ACT_BIT(req->action)) == 0) {
        int rc = finish_denied(broker, req, -EPERM, "action outside token scope", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    if (kstrcmp(stored->target_scope, "*") != 0 &&
        kstrcmp(stored->target_scope, req->target_id) != 0) {
        int rc = finish_denied(broker, req, -EPERM, "target outside token scope", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    bool is_mut = is_mutating_action_mask(AI_ACT_BIT(req->action));
    if (is_mut && (!req->user_confirmed || !req->has_preview_ack)) {
        int rc = finish_denied(broker, req, -EACCES, "confirmation and dry-run preview required", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    /* Execute validated policy action */
    char summary[AI_BROKER_NOTE_MAX];
    kmemset(summary, 0, sizeof(summary));
    int exec_rc = 0;

    switch (req->action) {
        case AI_ACT_QUERY_STATUS: {
            size_t icnt = store ? store->universe.installed_count : 0;
            ksnprintf(summary, sizeof(summary), "installed_entries=%u gp=%u ai=%u",
                      (uint32_t)icnt,
                      settings ? (uint32_t)settings->caps.general_purpose_enabled : 0U,
                      settings ? (uint32_t)settings->caps.ai_platform_enabled : 0U);
            break;
        }
        case AI_ACT_READ_SETTING: {
            if (!settings) {
                exec_rc = -EINVAL;
            } else {
                ksnprintf(summary, sizeof(summary), "preset=%u theme=%u ai=%u",
                          (uint32_t)settings->active_preset,
                          (uint32_t)settings->active_theme,
                          (uint32_t)settings->caps.ai_platform_enabled);
            }
            break;
        }
        case AI_ACT_PREVIEW_CAPABILITY: {
            if (!store || req->target_id[0] == '\0') {
                exec_rc = -EINVAL;
            } else {
                pkg_transaction_preview_t preview;
                exec_rc = pkg_preview_install(&store->universe, req->target_id, NULL, 0, &preview);
                if (exec_rc == 0) {
                    ksnprintf(summary, sizeof(summary), "preview dl=%lluB steps=%u",
                              (unsigned long long)preview.total_download_bytes,
                              preview.install_count);
                } else {
                    kstrlcpy(summary, preview.detail[0] ? preview.detail : "preview blocked", sizeof(summary));
                }
            }
            break;
        }
        case AI_ACT_INSTALL_CAPABILITY:
        case AI_ACT_REMOVE_CAPABILITY: {
            if (req->target_id[0] == '\0') {
                exec_rc = -EINVAL;
            } else {
                ksnprintf(summary, sizeof(summary), "authorized %s for %s",
                          req->action == AI_ACT_INSTALL_CAPABILITY ? "install" : "remove",
                          req->target_id);
            }
            break;
        }
        default:
            exec_rc = -EOPNOTSUPP;
            break;
    }

    if (exec_rc != 0) {
        int rc = finish_denied(broker, req, exec_rc, summary[0] ? summary : "action failed", out_resp);
        spinlock_irqrestore(&broker->lock, flags);
        return rc;
    }

    stored->remaining_uses--;
    broker->granted_count++;
    uint64_t seq = append_audit_locked(broker, req->current_epoch, (uint32_t)req->action,
                                       req->token_id, 0, true, req->target_id, summary);
    kmemset(out_resp, 0, sizeof(*out_resp));
    out_resp->status_code = 0;
    out_resp->allowed = true;
    out_resp->audit_seq = seq;
    kstrlcpy(out_resp->summary, summary, sizeof(out_resp->summary));

    spinlock_irqrestore(&broker->lock, flags);
    return 0;
}
