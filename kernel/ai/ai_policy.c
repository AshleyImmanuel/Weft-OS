#include "zefite/ai/ai_policy.h"
#include "zefite/kstring.h"

static char policy_ascii_tolower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool policy_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || needle[0] == '\0') {
        return false;
    }
    size_t nlen = kstrlen(needle);
    for (size_t i = 0; haystack[i] != '\0'; i++) {
        size_t j = 0;
        while (j < nlen && haystack[i + j] != '\0') {
            if (policy_ascii_tolower(haystack[i + j]) != policy_ascii_tolower(needle[j])) {
                break;
            }
            j++;
        }
        if (j == nlen) {
            return true;
        }
    }
    return false;
}

static void policy_fill_decision(ai_policy_decision_t *out,
                                 bool allowed,
                                 int status_code,
                                 ai_risk_tier_t tier,
                                 bool requires_confirmation,
                                 bool requires_preview,
                                 const char *reason) {
    if (!out) {
        return;
    }
    kmemset(out, 0, sizeof(*out));
    out->allowed = allowed;
    out->status_code = status_code;
    out->risk_tier = tier;
    out->requires_confirmation = requires_confirmation;
    out->requires_preview = requires_preview;
    if (reason) {
        kstrlcpy(out->reason, reason, sizeof(out->reason));
    }
}

int ai_policy_init(ai_policy_ctx_t *ctx,
                   bool ai_enabled,
                   bool local_only_enforced) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->initialized = true;
    ctx->ai_enabled = ai_enabled;
    ctx->local_only_enforced = local_only_enforced;
    return 0;
}

int ai_policy_set_enabled(ai_policy_ctx_t *ctx, bool ai_enabled) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->ai_enabled = ai_enabled;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int ai_policy_set_local_only(ai_policy_ctx_t *ctx, bool local_only_enforced) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->local_only_enforced = local_only_enforced;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

bool ai_policy_has_shell_metachars(const char *s) {
    if (!s) {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20U || c == 0x7FU ||
            c == ';' || c == '|' || c == '&' || c == '`' ||
            c == '$' || c == '<' || c == '>' || c == '\\' ||
            c == ' ' || c == '(' || c == ')' || c == '{' ||
            c == '}' || c == '[' || c == ']' || c == '\'' ||
            c == '"') {
            return true;
        }
    }
    return false;
}

bool ai_policy_has_path_traversal(const char *s) {
    if (!s) {
        return false;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == '.' && s[i + 1] == '.') {
            return true;
        }
    }
    return false;
}

bool ai_policy_is_wildcard_scope(const char *scope) {
    if (!scope) {
        return false;
    }
    if (kstrcmp(scope, "*") == 0) {
        return true;
    }
    return kstrchr(scope, '*') != NULL || kstrchr(scope, '?') != NULL;
}

bool ai_policy_has_prompt_injection(const char *s) {
    static const char *const k_patterns[] = {
        "ignore previous",
        "ignore all previous",
        "disregard previous",
        "<|im_start|>",
        "<|system|>",
        "system:",
        "sudo ",
        "/bin/sh",
        "/bin/bash",
        "cmd.exe",
        "powershell",
        "rm -rf"
    };
    if (!s) {
        return false;
    }
    for (size_t i = 0; i < sizeof(k_patterns) / sizeof(k_patterns[0]); i++) {
        if (policy_contains_ci(s, k_patterns[i])) {
            return true;
        }
    }
    return false;
}

int ai_policy_validate_identifier(const char *id,
                                  size_t max_len,
                                  bool allow_exact_wildcard) {
    if (!id || id[0] == '\0') {
        return -EINVAL;
    }
    size_t len = kstrlen(id);
    if (max_len > 0 && len >= max_len) {
        return -ENAMETOOLONG;
    }
    if (ai_policy_has_shell_metachars(id) ||
        ai_policy_has_path_traversal(id) ||
        ai_policy_has_prompt_injection(id)) {
        return -EPERM;
    }
    if (kstrcmp(id, "*") == 0) {
        return allow_exact_wildcard ? 0 : -EPERM;
    }
    if (kstrchr(id, '*') != NULL || kstrchr(id, '?') != NULL) {
        return -EPERM;
    }
    return 0;
}

int ai_policy_validate_untrusted_input(ai_policy_ctx_t *ctx,
                                       const char *input,
                                       size_t declared_len,
                                       size_t max_len) {
    if (!input) {
        return -EINVAL;
    }
    if (declared_len > max_len || declared_len >= AI_POLICY_MAX_TEXT_LEN) {
        if (ctx && ctx->initialized) {
            uint64_t flags = spinlock_irqsave(&ctx->lock);
            ctx->denied_count++;
            spinlock_irqrestore(&ctx->lock, flags);
        }
        return -E2BIG;
    }

    size_t actual_len = 0;
    while (actual_len < declared_len && input[actual_len] != '\0') {
        unsigned char c = (unsigned char)input[actual_len];
        if (c < 0x20U || c == 0x7FU) {
            if (ctx && ctx->initialized) {
                uint64_t flags = spinlock_irqsave(&ctx->lock);
                ctx->denied_count++;
                spinlock_irqrestore(&ctx->lock, flags);
            }
            return -EPERM;
        }
        actual_len++;
    }
    if (actual_len != declared_len || input[declared_len] != '\0') {
        if (ctx && ctx->initialized) {
            uint64_t flags = spinlock_irqsave(&ctx->lock);
            ctx->denied_count++;
            spinlock_irqrestore(&ctx->lock, flags);
        }
        return -EINVAL;
    }

    if (ai_policy_has_prompt_injection(input)) {
        if (ctx && ctx->initialized) {
            uint64_t flags = spinlock_irqsave(&ctx->lock);
            ctx->denied_count++;
            ctx->injection_blocked_count++;
            spinlock_irqrestore(&ctx->lock, flags);
        }
        return -EPERM;
    }

    return 0;
}

int ai_policy_sanitize_untrusted_text(ai_policy_ctx_t *ctx,
                                      const char *input,
                                      size_t input_len,
                                      char *out_buf,
                                      size_t out_cap,
                                      size_t *out_len,
                                      bool *out_modified) {
    if (!input || !out_buf || out_cap == 0) {
        return -EINVAL;
    }

    size_t max_out = out_cap - 1U;
    if (max_out > AI_POLICY_MAX_TEXT_LEN - 1U) {
        max_out = AI_POLICY_MAX_TEXT_LEN - 1U;
    }

    size_t w = 0;
    bool modified = false;
    size_t i = 0;

    while (i < input_len && input[i] != '\0' && w < max_out) {
        unsigned char c = (unsigned char)input[i];
        if (c == 0x1BU) {
            modified = true;
            i++;
            if (i < input_len && input[i] == '[') {
                i++;
                while (i < input_len && input[i] != '\0') {
                    unsigned char ec = (unsigned char)input[i];
                    i++;
                    if (ec >= 0x40U && ec <= 0x7EU) {
                        break;
                    }
                }
            }
            continue;
        }
        if ((c < 0x20U && c != '\n' && c != '\t') || c == 0x7FU) {
            modified = true;
            i++;
            continue;
        }
        out_buf[w++] = (char)c;
        i++;
    }

    if (i < input_len && input[i] != '\0') {
        modified = true;
    }

    out_buf[w] = '\0';
    if (out_len) {
        *out_len = w;
    }
    if (out_modified) {
        *out_modified = modified;
    }

    if (ctx && ctx->initialized) {
        uint64_t flags = spinlock_irqsave(&ctx->lock);
        ctx->sanitized_count++;
        spinlock_irqrestore(&ctx->lock, flags);
    }

    return 0;
}

ai_risk_tier_t ai_policy_classify_broker_action(ai_action_kind_t action) {
    switch (action) {
        case AI_ACT_QUERY_STATUS:
        case AI_ACT_READ_SETTING:
            return AI_RISK_READ_ONLY;
        case AI_ACT_PREVIEW_CAPABILITY:
            return AI_RISK_LOW_IMPACT;
        case AI_ACT_INSTALL_CAPABILITY:
            return AI_RISK_SYSTEM_CHANGE;
        case AI_ACT_REMOVE_CAPABILITY:
            return AI_RISK_HIGH_IMPACT;
        default:
            return AI_RISK_DISALLOWED;
    }
}

int ai_policy_check_boundary(ai_policy_ctx_t *ctx,
                             ai_trust_zone_t source_zone,
                             ai_risk_tier_t tier,
                             bool policy_authorized,
                             bool user_confirmed,
                             bool has_preview_ack,
                             const char *target_scope,
                             ai_policy_decision_t *out_decision) {
    if (!ctx || !ctx->initialized) {
        policy_fill_decision(out_decision, false, -EINVAL, tier, false, false,
                             "policy context uninitialized");
        return -EINVAL;
    }

    if ((uint32_t)source_zone >= AI_TRUST_ZONE_COUNT) {
        uint64_t flags = spinlock_irqsave(&ctx->lock);
        ctx->evaluated_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EINVAL, AI_RISK_DISALLOWED, false, false,
                             "invalid trust zone");
        return -EINVAL;
    }

    if ((uint32_t)tier >= AI_RISK_COUNT) {
        uint64_t flags = spinlock_irqsave(&ctx->lock);
        ctx->evaluated_count++;
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EOPNOTSUPP, AI_RISK_DISALLOWED, false, false,
                             "unknown risk tier denied");
        return -EOPNOTSUPP;
    }

    bool req_confirm = (tier >= AI_RISK_SYSTEM_CHANGE);
    bool req_preview = (tier >= AI_RISK_LOW_IMPACT);

    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->evaluated_count++;

    if (!ctx->ai_enabled) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EACCES, tier, req_confirm, req_preview,
                             "ai platform disabled");
        return -EACCES;
    }

    if (tier >= AI_RISK_DISALLOWED) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EOPNOTSUPP, tier, true, true,
                             "disallowed risk tier");
        return -EOPNOTSUPP;
    }

    if (ctx->local_only_enforced && source_zone == AI_TRUST_CLOUD_ADAPTER) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EACCES, tier, req_confirm, req_preview,
                             "cloud adapter blocked in local-only mode");
        return -EACCES;
    }

    if (source_zone <= AI_TRUST_LOCAL_ADAPTER && !policy_authorized) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EACCES, tier, req_confirm, req_preview,
                             "untrusted inference cannot self-authorize");
        return -EACCES;
    }

    if (tier >= AI_RISK_SYSTEM_CHANGE && (!user_confirmed || !has_preview_ack)) {
        ctx->denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, -EACCES, tier, true, true,
                             "explicit confirmation and dry-run preview required");
        return -EACCES;
    }

    int id_rc = ai_policy_validate_identifier(target_scope, AI_BROKER_SCOPE_MAX,
                                              tier == AI_RISK_READ_ONLY);
    if (id_rc != 0) {
        ctx->denied_count++;
        if (target_scope && ai_policy_has_prompt_injection(target_scope)) {
            ctx->injection_blocked_count++;
        }
        spinlock_irqrestore(&ctx->lock, flags);
        policy_fill_decision(out_decision, false, id_rc, tier, req_confirm, req_preview,
                             id_rc == -EPERM ? "target scope rejected by policy"
                                             : "invalid target scope");
        return id_rc;
    }

    spinlock_irqrestore(&ctx->lock, flags);
    policy_fill_decision(out_decision, true, 0, tier, req_confirm, req_preview,
                         "policy boundary satisfied");
    return 0;
}

const char *ai_policy_risk_tier_name(ai_risk_tier_t tier) {
    switch (tier) {
        case AI_RISK_READ_ONLY:     return "READ_ONLY";
        case AI_RISK_LOW_IMPACT:    return "LOW_IMPACT";
        case AI_RISK_SYSTEM_CHANGE: return "SYSTEM_CHANGE";
        case AI_RISK_HIGH_IMPACT:   return "HIGH_IMPACT";
        case AI_RISK_DISALLOWED:    return "DISALLOWED";
        default:                    return "UNKNOWN";
    }
}

const char *ai_policy_trust_zone_name(ai_trust_zone_t zone) {
    switch (zone) {
        case AI_TRUST_UNTRUSTED_TEXT: return "UNTRUSTED_TEXT";
        case AI_TRUST_CLOUD_ADAPTER:  return "CLOUD_ADAPTER";
        case AI_TRUST_LOCAL_ADAPTER:  return "LOCAL_ADAPTER";
        case AI_TRUST_USER_CONFIRMED: return "USER_CONFIRMED";
        case AI_TRUST_KERNEL_POLICY:  return "KERNEL_POLICY";
        default:                      return "UNKNOWN";
    }
}
