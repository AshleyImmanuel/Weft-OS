#include "zefite/ai/ai_perm_engine.h"
#include "zefite/lib/ed25519.h"
#include "zefite/kstring.h"

static void perm_fill_decision(ai_perm_decision_t *out,
                               bool allowed,
                               int status_code,
                               uint64_t grant_id,
                               uint32_t remaining,
                               const char *reason) {
    if (!out) {
        return;
    }
    kmemset(out, 0, sizeof(*out));
    out->allowed = allowed;
    out->status_code = status_code;
    out->grant_id = grant_id;
    out->remaining_invocations = remaining;
    if (reason) {
        kstrlcpy(out->reason, reason, sizeof(out->reason));
    }
}

static void compute_token_binding_digest(const ai_perm_grant_t *grant,
                                         const ai_scoped_token_t *tok,
                                         uint8_t out_digest[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, &grant->grant_id, sizeof(grant->grant_id));
    sha256_update(&ctx, &grant->caller_uid, sizeof(grant->caller_uid));
    sha256_update(&ctx, &tok->token_id, sizeof(tok->token_id));
    sha256_update(&ctx, &tok->issued_epoch, sizeof(tok->issued_epoch));
    sha256_update(&ctx, &tok->expires_epoch, sizeof(tok->expires_epoch));
    sha256_update(&ctx, tok->auth_hmac, SHA256_DIGEST_SIZE);
    sha256_final(&ctx, out_digest);
}

static bool tool_pattern_matches(const char *pattern,
                                 const char *tool_id,
                                 ai_risk_tier_t max_tier) {
    if (!pattern || !tool_id || pattern[0] == '\0' || tool_id[0] == '\0') {
        return false;
    }
    if (kstrcmp(pattern, "*") == 0) {
        return max_tier <= AI_RISK_LOW_IMPACT;
    }
    return kstrcmp(pattern, tool_id) == 0;
}

int ai_perm_engine_init(ai_perm_engine_t *eng) {
    if (!eng) {
        return -EINVAL;
    }
    kmemset(eng, 0, sizeof(*eng));
    spinlock_init(&eng->lock);
    eng->initialized = true;
    eng->next_grant_id = 1ULL;
    return 0;
}

uint32_t ai_perm_required_identity_rights(ai_risk_tier_t tier) {
    switch (tier) {
        case AI_RISK_READ_ONLY:
            return IDENTITY_RIGHT_READ;
        case AI_RISK_LOW_IMPACT:
            return IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE;
        case AI_RISK_SYSTEM_CHANGE:
        case AI_RISK_HIGH_IMPACT:
            return IDENTITY_RIGHT_ADMIN | IDENTITY_RIGHT_WRITE;
        default:
            return 0xFFFFFFFFU;
    }
}

bool ai_perm_scope_matches(const char *grant_scope,
                           const char *requested_target,
                           ai_risk_tier_t tier) {
    if (!grant_scope || !requested_target ||
        grant_scope[0] == '\0' || requested_target[0] == '\0') {
        return false;
    }
    if ((uint32_t)tier >= AI_RISK_DISALLOWED) {
        return false;
    }
    if (ai_policy_has_shell_metachars(grant_scope) ||
        ai_policy_has_shell_metachars(requested_target) ||
        ai_policy_has_path_traversal(grant_scope) ||
        ai_policy_has_path_traversal(requested_target)) {
        return false;
    }

    if (tier >= AI_RISK_LOW_IMPACT) {
        if (ai_policy_is_wildcard_scope(grant_scope) ||
            ai_policy_is_wildcard_scope(requested_target)) {
            return false;
        }
    }

    if (tier == AI_RISK_READ_ONLY && kstrcmp(grant_scope, "*") == 0) {
        return ai_policy_validate_identifier(requested_target,
                                             AI_BROKER_SCOPE_MAX,
                                             true) == 0;
    }

    if (ai_policy_is_wildcard_scope(grant_scope) ||
        ai_policy_is_wildcard_scope(requested_target)) {
        return false;
    }

    if (kstrcmp(grant_scope, requested_target) == 0) {
        return true;
    }

    /* Segment-bounded path prefix match only for absolute paths */
    if (grant_scope[0] == '/' && requested_target[0] == '/') {
        size_t glen = kstrlen(grant_scope);
        size_t tlen = kstrlen(requested_target);
        if (tlen > glen && kstrncmp(grant_scope, requested_target, glen) == 0) {
            if (grant_scope[glen - 1U] == '/' || requested_target[glen] == '/') {
                return true;
            }
        }
    }

    return false;
}

int ai_perm_grant_issue(ai_perm_engine_t *eng,
                        uid_t caller_uid,
                        ai_risk_tier_t max_risk_tier,
                        const char *tool_id_pattern,
                        const char *target_scope,
                        uint64_t current_epoch,
                        uint64_t ttl_seconds,
                        uint32_t max_invocations,
                        ai_perm_grant_t *out_grant) {
    if (!eng || !eng->initialized || !tool_id_pattern || !target_scope || !out_grant) {
        return -EINVAL;
    }
    if ((uint32_t)max_risk_tier >= AI_RISK_DISALLOWED) {
        return -EOPNOTSUPP;
    }
    if (ttl_seconds == 0 || ttl_seconds > AI_PERM_MAX_TTL_SECS || max_invocations == 0) {
        return -EINVAL;
    }
    if (current_epoch > UINT64_MAX - ttl_seconds) {
        return -EOVERFLOW;
    }

    user_account_t acct;
    if (identity_lookup_uid(caller_uid, &acct) != 0) {
        return -ENOENT;
    }
    uint32_t req_rights = ai_perm_required_identity_rights(max_risk_tier);
    if (!identity_has_rights(caller_uid, req_rights)) {
        return -EPERM;
    }

    int tool_rc = ai_policy_validate_identifier(tool_id_pattern,
                                                AI_TOOL_ID_MAX,
                                                max_risk_tier <= AI_RISK_LOW_IMPACT);
    if (tool_rc != 0) {
        return tool_rc;
    }

    int scope_rc = ai_policy_validate_identifier(target_scope,
                                                 AI_BROKER_SCOPE_MAX,
                                                 max_risk_tier == AI_RISK_READ_ONLY);
    if (scope_rc != 0) {
        return scope_rc;
    }

    uint64_t flags = spinlock_irqsave(&eng->lock);

    ai_perm_grant_t *slot = NULL;
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        if (!eng->grants[i].active) {
            slot = &eng->grants[i];
            break;
        }
    }
    if (!slot) {
        spinlock_irqrestore(&eng->lock, flags);
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->revoked = false;
    slot->grant_id = eng->next_grant_id++;
    slot->caller_uid = caller_uid;
    slot->max_risk_tier = max_risk_tier;
    kstrlcpy(slot->tool_id_pattern, tool_id_pattern, sizeof(slot->tool_id_pattern));
    kstrlcpy(slot->target_scope, target_scope, sizeof(slot->target_scope));
    slot->issued_epoch = current_epoch;
    slot->expires_epoch = current_epoch + ttl_seconds;
    slot->max_invocations = max_invocations;
    slot->remaining_invocations = max_invocations;

    *out_grant = *slot;
    spinlock_irqrestore(&eng->lock, flags);
    return 0;
}

int ai_perm_grant_bind_broker_token(ai_perm_engine_t *eng,
                                    uint64_t grant_id,
                                    ai_broker_t *broker,
                                    uint64_t current_epoch,
                                    uint32_t allowed_actions_mask,
                                    ai_scoped_token_t *out_token) {
    if (!eng || !eng->initialized || grant_id == 0 || !broker || !out_token) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&eng->lock);
    ai_perm_grant_t *grant = NULL;
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        if (eng->grants[i].active && eng->grants[i].grant_id == grant_id) {
            grant = &eng->grants[i];
            break;
        }
    }
    if (!grant) {
        spinlock_irqrestore(&eng->lock, flags);
        return -ENOENT;
    }
    if (grant->revoked || grant->remaining_invocations == 0) {
        spinlock_irqrestore(&eng->lock, flags);
        return -EACCES;
    }
    if (current_epoch < grant->issued_epoch || current_epoch >= grant->expires_epoch) {
        spinlock_irqrestore(&eng->lock, flags);
        return -ETIMEDOUT;
    }

    uint64_t remaining_ttl = grant->expires_epoch - current_epoch;
    if (remaining_ttl > AI_PERM_MAX_TTL_SECS) {
        remaining_ttl = AI_PERM_MAX_TTL_SECS;
    }

    ai_scoped_token_t issued;
    int irc = ai_broker_issue_token(broker,
                                    current_epoch,
                                    remaining_ttl,
                                    allowed_actions_mask,
                                    grant->target_scope,
                                    grant->remaining_invocations,
                                    &issued);
    if (irc != 0) {
        spinlock_irqrestore(&eng->lock, flags);
        return irc;
    }

    grant->bound_to_broker_token = true;
    grant->broker_token_id = issued.token_id;
    compute_token_binding_digest(grant, &issued, grant->token_binding_sha256);
    *out_token = issued;

    spinlock_irqrestore(&eng->lock, flags);
    return 0;
}

int ai_perm_revoke_grant(ai_perm_engine_t *eng,
                         uint64_t grant_id,
                         ai_broker_t *optional_broker) {
    if (!eng || !eng->initialized || grant_id == 0) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&eng->lock);
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        ai_perm_grant_t *g = &eng->grants[i];
        if (g->active && g->grant_id == grant_id) {
            bool was_revoked = g->revoked;
            g->revoked = true;
            g->remaining_invocations = 0;
            if (!was_revoked) {
                eng->revoked_count++;
            }
            bool bound = g->bound_to_broker_token;
            uint64_t tok_id = g->broker_token_id;
            spinlock_irqrestore(&eng->lock, flags);

            if (bound && optional_broker && tok_id != 0) {
                (void)ai_broker_revoke_token(optional_broker, tok_id);
            }
            return 0;
        }
    }
    spinlock_irqrestore(&eng->lock, flags);
    return -ENOENT;
}

int ai_perm_revoke_uid(ai_perm_engine_t *eng,
                       uid_t caller_uid,
                       ai_broker_t *optional_broker) {
    if (!eng || !eng->initialized) {
        return -EINVAL;
    }

    uint64_t tok_ids[AI_PERM_MAX_GRANTS];
    size_t tok_count = 0;
    size_t revoked_here = 0;

    uint64_t flags = spinlock_irqsave(&eng->lock);
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        ai_perm_grant_t *g = &eng->grants[i];
        if (g->active && g->caller_uid == caller_uid) {
            if (!g->revoked) {
                g->revoked = true;
                eng->revoked_count++;
                revoked_here++;
            }
            g->remaining_invocations = 0;
            if (g->bound_to_broker_token && g->broker_token_id != 0) {
                tok_ids[tok_count++] = g->broker_token_id;
            }
        }
    }
    spinlock_irqrestore(&eng->lock, flags);

    if (optional_broker) {
        for (size_t i = 0; i < tok_count; i++) {
            (void)ai_broker_revoke_token(optional_broker, tok_ids[i]);
        }
    }
    return (revoked_here > 0 || tok_count > 0) ? 0 : -ENOENT;
}

static int evaluate_grant_locked(const ai_perm_grant_t *g,
                                 uid_t caller_uid,
                                 const ai_tool_desc_t *tool,
                                 const char *target_id,
                                 uint64_t current_epoch,
                                 const ai_scoped_token_t *optional_token,
                                 const char **out_reason) {
    if (!g || !g->active) {
        *out_reason = "grant not found";
        return -ENOENT;
    }
    if (g->revoked) {
        *out_reason = "grant revoked";
        return -EACCES;
    }
    if (g->caller_uid != caller_uid) {
        *out_reason = "caller uid mismatch";
        return -EPERM;
    }
    user_account_t acct;
    if (identity_lookup_uid(caller_uid, &acct) != 0) {
        *out_reason = "caller uid unknown";
        return -ENOENT;
    }
    if (!tool || !tool->active || !tool->allowlisted) {
        *out_reason = "tool not allowlisted";
        return -EACCES;
    }
    if ((uint32_t)tool->risk_tier >= AI_RISK_DISALLOWED) {
        *out_reason = "disallowed risk tier";
        return -EOPNOTSUPP;
    }
    if (!identity_has_rights(caller_uid, ai_perm_required_identity_rights(tool->risk_tier))) {
        *out_reason = "insufficient caller identity rights";
        return -EPERM;
    }
    if (tool->risk_tier > g->max_risk_tier) {
        *out_reason = "tool exceeds grant risk tier";
        return -EPERM;
    }
    if (!tool_pattern_matches(g->tool_id_pattern, tool->tool_id, g->max_risk_tier)) {
        *out_reason = "tool outside grant pattern";
        return -EPERM;
    }
    if (!ai_perm_scope_matches(g->target_scope, target_id, tool->risk_tier)) {
        *out_reason = "target outside grant scope";
        return -EPERM;
    }
    if (current_epoch < g->issued_epoch || current_epoch > g->expires_epoch) {
        *out_reason = "grant expired";
        return -ETIMEDOUT;
    }
    if (g->remaining_invocations == 0) {
        *out_reason = "invocation budget exhausted";
        return -EACCES;
    }
    if (g->bound_to_broker_token) {
        if (!optional_token || optional_token->revoked ||
            optional_token->token_id != g->broker_token_id) {
            *out_reason = "missing or mismatched broker token";
            return -EACCES;
        }
        uint8_t expected[SHA256_DIGEST_SIZE];
        compute_token_binding_digest(g, optional_token, expected);
        if (!crypto_ct_equal(expected, g->token_binding_sha256, SHA256_DIGEST_SIZE)) {
            *out_reason = "forged broker token binding";
            return -EPERM;
        }
    }

    *out_reason = "permission granted";
    return 0;
}

int ai_perm_check_preview(const ai_perm_engine_t *eng,
                          uint64_t grant_id,
                          uid_t caller_uid,
                          const ai_tool_desc_t *tool,
                          const char *target_id,
                          uint64_t current_epoch,
                          const ai_scoped_token_t *optional_token,
                          ai_perm_decision_t *out_decision) {
    if (!eng || !eng->initialized || grant_id == 0 || !tool || !target_id) {
        perm_fill_decision(out_decision, false, -EINVAL, grant_id, 0, "invalid argument");
        return -EINVAL;
    }

    const ai_perm_grant_t *grant = NULL;
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        if (eng->grants[i].active && eng->grants[i].grant_id == grant_id) {
            grant = &eng->grants[i];
            break;
        }
    }
    if (!grant) {
        perm_fill_decision(out_decision, false, -ENOENT, grant_id, 0, "grant not found");
        return -ENOENT;
    }

    const char *reason = NULL;
    int rc = evaluate_grant_locked(grant, caller_uid, tool, target_id,
                                   current_epoch, optional_token, &reason);
    perm_fill_decision(out_decision, rc == 0, rc, grant_id,
                       grant->remaining_invocations, reason);
    return rc;
}

int ai_perm_check_and_consume(ai_perm_engine_t *eng,
                              uint64_t grant_id,
                              uid_t caller_uid,
                              const ai_tool_desc_t *tool,
                              const char *target_id,
                              uint64_t current_epoch,
                              const ai_scoped_token_t *optional_token,
                              ai_perm_decision_t *out_decision) {
    if (!eng || !eng->initialized || grant_id == 0 || !tool || !target_id) {
        perm_fill_decision(out_decision, false, -EINVAL, grant_id, 0, "invalid argument");
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&eng->lock);
    ai_perm_grant_t *grant = NULL;
    for (size_t i = 0; i < AI_PERM_MAX_GRANTS; i++) {
        if (eng->grants[i].active && eng->grants[i].grant_id == grant_id) {
            grant = &eng->grants[i];
            break;
        }
    }
    if (!grant) {
        eng->denied_count++;
        spinlock_irqrestore(&eng->lock, flags);
        perm_fill_decision(out_decision, false, -ENOENT, grant_id, 0, "grant not found");
        return -ENOENT;
    }

    const char *reason = NULL;
    int rc = evaluate_grant_locked(grant, caller_uid, tool, target_id,
                                   current_epoch, optional_token, &reason);
    if (rc != 0) {
        eng->denied_count++;
        uint32_t rem = grant->remaining_invocations;
        spinlock_irqrestore(&eng->lock, flags);
        perm_fill_decision(out_decision, false, rc, grant_id, rem, reason);
        return rc;
    }

    grant->remaining_invocations--;
    eng->granted_count++;
    uint32_t rem = grant->remaining_invocations;
    spinlock_irqrestore(&eng->lock, flags);

    perm_fill_decision(out_decision, true, 0, grant_id, rem, "permission granted");
    return 0;
}
