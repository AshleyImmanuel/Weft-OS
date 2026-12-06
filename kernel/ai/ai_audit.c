#include "zefite/ai/ai_audit.h"
#include "zefite/lib/ed25519.h"
#include "zefite/kstring.h"

static char audit_ascii_tolower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool audit_is_alnum(unsigned char c) {
    return (c >= '0' && c <= '9') ||
           (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

static bool audit_is_secret_delim(unsigned char c) {
    return c == '\0' || c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == ',' || c == ';' || c == '&' || c == ')' || c == ']' ||
           c == '"' || c == '\'';
}

static bool audit_match_prefix_ci(const char *s, const char *prefix, size_t *out_len) {
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (s[i] == '\0' ||
            audit_ascii_tolower(s[i]) != audit_ascii_tolower(prefix[i])) {
            return false;
        }
        i++;
    }
    if (out_len) {
        *out_len = i;
    }
    return true;
}

static void audit_append_str(char *dst, size_t dst_cap, size_t *w, const char *s, size_t len) {
    for (size_t i = 0; i < len && (*w + 1U) < dst_cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x20U && c != 0x7FU) {
            dst[(*w)++] = (char)c;
        }
    }
}

static size_t audit_skip_secret_value(const char *src, size_t pos) {
    if (src[pos] == '"' || src[pos] == '\'') {
        char q = src[pos];
        pos++;
        while (src[pos] != '\0' && src[pos] != q) {
            pos++;
        }
        if (src[pos] == q) {
            pos++;
        }
        return pos;
    }
    while (src[pos] != '\0' && !audit_is_secret_delim((unsigned char)src[pos])) {
        pos++;
    }
    return pos;
}

static void compute_preview_digest(uid_t caller_uid,
                                   ai_risk_tier_t tier,
                                   const char *tool_id,
                                   const char *target_id,
                                   const char *params_canonical,
                                   uint8_t out_digest[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, &caller_uid, sizeof(caller_uid));
    sha256_update(&ctx, &tier, sizeof(tier));
    if (tool_id) {
        sha256_update(&ctx, tool_id, kstrlen(tool_id) + 1U);
    }
    if (target_id) {
        sha256_update(&ctx, target_id, kstrlen(target_id) + 1U);
    }
    if (params_canonical) {
        sha256_update(&ctx, params_canonical, kstrlen(params_canonical) + 1U);
    }
    sha256_final(&ctx, out_digest);
}

static void append_ring_locked(ai_audit_ctx_t *ctx,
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
                               const uint8_t *optional_digest) {
    uint64_t seq = ctx->next_seq++;
    uint32_t slot = (uint32_t)((seq - 1ULL) % AI_AUDIT_RING_CAPACITY);
    if (ctx->ring_count < AI_AUDIT_RING_CAPACITY) {
        ctx->ring_count++;
    }

    ai_audit_record_t *rec = &ctx->ring[slot];
    kmemset(rec, 0, sizeof(*rec));
    rec->seq = seq;
    rec->epoch = epoch;
    rec->caller_uid = caller_uid;
    rec->grant_id = grant_id;
    rec->consent_id = consent_id;
    rec->risk_tier = risk_tier;
    rec->outcome = outcome;
    rec->status_code = status_code;
    if (tool_id) {
        (void)ai_audit_redact_secrets(tool_id, rec->tool_id, sizeof(rec->tool_id));
    }
    if (target_id) {
        (void)ai_audit_redact_secrets(target_id, rec->target_id, sizeof(rec->target_id));
    }
    if (summary) {
        (void)ai_audit_redact_secrets(summary, rec->summary, sizeof(rec->summary));
    }
    if (optional_digest) {
        kmemcpy(rec->digest, optional_digest, SHA256_DIGEST_SIZE);
    }

    ctx->stats.ring_count = ctx->ring_count;
    ctx->stats.next_seq = ctx->next_seq;
}

int ai_audit_init(ai_audit_ctx_t *ctx) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->initialized = true;
    ctx->next_seq = 1ULL;
    ctx->next_preview_id = 1ULL;
    ctx->next_consent_id = 1ULL;
    ctx->stats.next_seq = 1ULL;
    return 0;
}

int ai_audit_redact_secrets(const char *src, char *dst, size_t dst_cap) {
    static const char *const k_kv_prefixes[] = {
        "api_key=",
        "apikey=",
        "token=",
        "secret=",
        "password=",
        "passwd="
    };
    static const char *const k_hdr_prefixes[] = {
        "authorization:",
        "x-api-key:"
    };
    static const char *const k_tok_prefixes[] = {
        "sk-",
        "pk-",
        "zfsec_"
    };
    static const char k_redacted[] = "[REDACTED]";
    const size_t redacted_len = sizeof(k_redacted) - 1U;

    if (!src || !dst || dst_cap == 0) {
        return -EINVAL;
    }

    size_t i = 0;
    size_t w = 0;

    while (src[i] != '\0' && (w + 1U) < dst_cap) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20U || c == 0x7FU) {
            i++;
            continue;
        }

        bool matched = false;
        size_t plen = 0;

        /* 1. Header-style secret fields (may include optional spaces and Bearer) */
        for (size_t p = 0; p < sizeof(k_hdr_prefixes) / sizeof(k_hdr_prefixes[0]); p++) {
            if (audit_match_prefix_ci(src + i, k_hdr_prefixes[p], &plen)) {
                audit_append_str(dst, dst_cap, &w, src + i, plen);
                i += plen;
                while (src[i] == ' ' || src[i] == '\t') {
                    if ((w + 1U) < dst_cap) {
                        dst[w++] = src[i];
                    }
                    i++;
                }
                size_t blen = 0;
                if (audit_match_prefix_ci(src + i, "bearer ", &blen)) {
                    audit_append_str(dst, dst_cap, &w, src + i, blen);
                    i += blen;
                    while (src[i] == ' ' || src[i] == '\t') {
                        i++;
                    }
                }
                i = audit_skip_secret_value(src, i);
                audit_append_str(dst, dst_cap, &w, k_redacted, redacted_len);
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }

        /* 2. Standalone "bearer <token>" */
        if (audit_match_prefix_ci(src + i, "bearer ", &plen) &&
            (i == 0 || !audit_is_alnum((unsigned char)src[i - 1U]))) {
            audit_append_str(dst, dst_cap, &w, src + i, plen);
            i += plen;
            while (src[i] == ' ' || src[i] == '\t') {
                i++;
            }
            i = audit_skip_secret_value(src, i);
            audit_append_str(dst, dst_cap, &w, k_redacted, redacted_len);
            continue;
        }

        /* 3. Key=value secret patterns */
        for (size_t p = 0; p < sizeof(k_kv_prefixes) / sizeof(k_kv_prefixes[0]); p++) {
            if (audit_match_prefix_ci(src + i, k_kv_prefixes[p], &plen) &&
                (i == 0 || !audit_is_alnum((unsigned char)src[i - 1U]))) {
                audit_append_str(dst, dst_cap, &w, src + i, plen);
                i += plen;
                i = audit_skip_secret_value(src, i);
                audit_append_str(dst, dst_cap, &w, k_redacted, redacted_len);
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }

        /* 4. Token-prefix patterns (sk-, pk-, zfsec_) */
        for (size_t p = 0; p < sizeof(k_tok_prefixes) / sizeof(k_tok_prefixes[0]); p++) {
            if (audit_match_prefix_ci(src + i, k_tok_prefixes[p], &plen) &&
                (i == 0 || !audit_is_alnum((unsigned char)src[i - 1U]))) {
                i = audit_skip_secret_value(src, i);
                audit_append_str(dst, dst_cap, &w, k_redacted, redacted_len);
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }

        dst[w++] = (char)c;
        i++;
    }

    dst[w] = '\0';
    return 0;
}

int ai_audit_canonicalize_args(const ai_tool_param_arg_t *args,
                               uint8_t arg_count,
                               char *out_buf,
                               size_t out_cap) {
    if (!out_buf || out_cap == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';
    if (!args || arg_count == 0) {
        return 0;
    }
    if (arg_count > AI_TOOL_MAX_PARAMS) {
        return -EINVAL;
    }

    char raw[AI_AUDIT_CANON_MAX];
    kmemset(raw, 0, sizeof(raw));
    size_t pos = 0;

    for (uint8_t i = 0; i < arg_count; i++) {
        int written = ksnprintf(raw + pos,
                                sizeof(raw) - pos,
                                "%s%s=%s",
                                (i > 0) ? ";" : "",
                                args[i].name,
                                args[i].value);
        if (written < 0) {
            return -EINVAL;
        }
        size_t adv = (size_t)written;
        if (pos + adv >= sizeof(raw)) {
            pos = sizeof(raw) - 1U;
            break;
        }
        pos += adv;
    }

    return ai_audit_redact_secrets(raw, out_buf, out_cap);
}

int ai_audit_create_preview(ai_audit_ctx_t *ctx,
                            uid_t caller_uid,
                            const ai_tool_desc_t *tool,
                            const ai_tool_proposal_t *proposal,
                            uint64_t current_epoch,
                            uint64_t ttl_seconds,
                            bool reversible,
                            const char *effect_summary,
                            ai_dry_run_preview_t *out_preview) {
    if (!ctx || !ctx->initialized || !tool || !proposal || !effect_summary || !out_preview) {
        return -EINVAL;
    }
    if ((uint32_t)tool->risk_tier >= AI_RISK_DISALLOWED) {
        return -EOPNOTSUPP;
    }
    if (ttl_seconds == 0 || ttl_seconds > AI_BROKER_MAX_TOKEN_TTL_SECS) {
        return -EINVAL;
    }
    if (current_epoch > UINT64_MAX - ttl_seconds) {
        return -EOVERFLOW;
    }
    if (kstrcmp(tool->tool_id, proposal->tool_id) != 0) {
        return -EINVAL;
    }

    char canon_args[AI_AUDIT_CANON_MAX];
    int crc = ai_audit_canonicalize_args(proposal->args, proposal->arg_count,
                                         canon_args, sizeof(canon_args));
    if (crc != 0) {
        return crc;
    }

    uint64_t flags = spinlock_irqsave(&ctx->lock);

    ai_dry_run_preview_t *slot = NULL;
    uint64_t oldest_expired_id = UINT64_MAX;
    ai_dry_run_preview_t *evict_slot = NULL;

    for (size_t i = 0; i < AI_AUDIT_MAX_PREVIEWS; i++) {
        if (!ctx->previews[i].active) {
            slot = &ctx->previews[i];
            break;
        }
        if (current_epoch > ctx->previews[i].expires_epoch &&
            ctx->previews[i].preview_id < oldest_expired_id) {
            oldest_expired_id = ctx->previews[i].preview_id;
            evict_slot = &ctx->previews[i];
        }
    }
    if (!slot) {
        slot = evict_slot;
    }
    if (!slot) {
        spinlock_irqrestore(&ctx->lock, flags);
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->preview_id = ctx->next_preview_id++;
    slot->caller_uid = caller_uid;
    slot->risk_tier = tool->risk_tier;
    slot->created_epoch = current_epoch;
    slot->expires_epoch = current_epoch + ttl_seconds;
    slot->requires_explicit_consent =
        (tool->risk_tier >= AI_RISK_SYSTEM_CHANGE || tool->requires_confirmation);
    slot->reversible = reversible;
    (void)ai_audit_redact_secrets(tool->tool_id, slot->tool_id, sizeof(slot->tool_id));
    (void)ai_audit_redact_secrets(proposal->target_id, slot->target_id, sizeof(slot->target_id));
    kstrlcpy(slot->params_canonical, canon_args, sizeof(slot->params_canonical));
    (void)ai_audit_redact_secrets(effect_summary, slot->effect_summary, sizeof(slot->effect_summary));

    compute_preview_digest(caller_uid,
                           tool->risk_tier,
                           tool->tool_id,
                           proposal->target_id,
                           slot->params_canonical,
                           slot->preview_sha256);

    ctx->stats.preview_count++;
    append_ring_locked(ctx,
                       current_epoch,
                       caller_uid,
                       0,
                       0,
                       tool->risk_tier,
                       AI_AUDIT_PREVIEW,
                       0,
                       slot->tool_id,
                       slot->target_id,
                       slot->effect_summary,
                       slot->preview_sha256);

    *out_preview = *slot;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int ai_audit_record_consent(ai_audit_ctx_t *ctx,
                            uint64_t preview_id,
                            uid_t caller_uid,
                            uint64_t current_epoch,
                            ai_consent_record_t *out_consent) {
    if (!ctx || !ctx->initialized || preview_id == 0 || !out_consent) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&ctx->lock);

    ai_dry_run_preview_t *preview = NULL;
    for (size_t i = 0; i < AI_AUDIT_MAX_PREVIEWS; i++) {
        if (ctx->previews[i].active && ctx->previews[i].preview_id == preview_id) {
            preview = &ctx->previews[i];
            break;
        }
    }
    if (!preview) {
        spinlock_irqrestore(&ctx->lock, flags);
        return -ENOENT;
    }
    if (preview->caller_uid != caller_uid) {
        append_ring_locked(ctx, current_epoch, caller_uid, 0, 0, preview->risk_tier,
                           AI_AUDIT_DENIED, -EPERM, preview->tool_id,
                           preview->target_id, "consent uid mismatch", NULL);
        ctx->stats.denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -EPERM;
    }
    if (current_epoch < preview->created_epoch || current_epoch > preview->expires_epoch) {
        append_ring_locked(ctx, current_epoch, caller_uid, 0, 0, preview->risk_tier,
                           AI_AUDIT_DENIED, -ETIMEDOUT, preview->tool_id,
                           preview->target_id, "preview expired before consent", NULL);
        ctx->stats.denied_count++;
        spinlock_irqrestore(&ctx->lock, flags);
        return -ETIMEDOUT;
    }

    ai_consent_record_t *slot = NULL;
    uint64_t oldest_reclaim_id = UINT64_MAX;
    ai_consent_record_t *evict_slot = NULL;
    for (size_t i = 0; i < AI_AUDIT_MAX_CONSENTS; i++) {
        if (!ctx->consents[i].active) {
            slot = &ctx->consents[i];
            break;
        }
        bool reclaimable = ctx->consents[i].consumed ||
                           ctx->consents[i].revoked ||
                           current_epoch > ctx->consents[i].expires_epoch;
        if (reclaimable && ctx->consents[i].consent_id < oldest_reclaim_id) {
            oldest_reclaim_id = ctx->consents[i].consent_id;
            evict_slot = &ctx->consents[i];
        }
    }
    if (!slot) {
        slot = evict_slot;
    }
    if (!slot) {
        spinlock_irqrestore(&ctx->lock, flags);
        return -ENOSPC;
    }

    kmemset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->revoked = false;
    slot->consumed = false;
    slot->consent_id = ctx->next_consent_id++;
    slot->preview_id = preview->preview_id;
    slot->caller_uid = caller_uid;
    slot->risk_tier = preview->risk_tier;
    slot->granted_epoch = current_epoch;
    slot->expires_epoch = preview->expires_epoch;
    kstrlcpy(slot->tool_id, preview->tool_id, sizeof(slot->tool_id));
    kstrlcpy(slot->target_id, preview->target_id, sizeof(slot->target_id));
    kmemcpy(slot->approved_preview_sha256, preview->preview_sha256, SHA256_DIGEST_SIZE);

    ctx->stats.consent_count++;
    append_ring_locked(ctx,
                       current_epoch,
                       caller_uid,
                       0,
                       slot->consent_id,
                       slot->risk_tier,
                       AI_AUDIT_CONSENT_GRANTED,
                       0,
                       slot->tool_id,
                       slot->target_id,
                       "explicit user consent recorded",
                       slot->approved_preview_sha256);

    *out_consent = *slot;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int ai_audit_revoke_consent(ai_audit_ctx_t *ctx,
                            uint64_t consent_id,
                            uid_t actor_uid,
                            uint64_t current_epoch) {
    if (!ctx || !ctx->initialized || consent_id == 0) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&ctx->lock);
    for (size_t i = 0; i < AI_AUDIT_MAX_CONSENTS; i++) {
        ai_consent_record_t *c = &ctx->consents[i];
        if (c->active && c->consent_id == consent_id) {
            if (actor_uid != c->caller_uid && actor_uid != UID_ROOT) {
                ctx->stats.denied_count++;
                append_ring_locked(ctx, current_epoch, actor_uid, 0, consent_id,
                                   c->risk_tier, AI_AUDIT_DENIED, -EPERM,
                                   c->tool_id, c->target_id,
                                   "unauthorized consent revocation attempt", NULL);
                spinlock_irqrestore(&ctx->lock, flags);
                return -EPERM;
            }
            if (!c->revoked) {
                c->revoked = true;
                ctx->stats.revoked_count++;
            }
            append_ring_locked(ctx, current_epoch, actor_uid, 0, consent_id,
                               c->risk_tier, AI_AUDIT_CONSENT_REVOKED, 0,
                               c->tool_id, c->target_id,
                               "user consent revoked", c->approved_preview_sha256);
            spinlock_irqrestore(&ctx->lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&ctx->lock, flags);
    return -ENOENT;
}

int ai_audit_verify_consent_and_consume(ai_audit_ctx_t *ctx,
                                        uint64_t preview_id,
                                        uint64_t consent_id,
                                        uid_t caller_uid,
                                        uint64_t grant_id,
                                        const ai_tool_desc_t *tool,
                                        const ai_tool_proposal_t *exec_proposal,
                                        uint64_t current_epoch,
                                        const char *exec_summary) {
    if (!ctx || !ctx->initialized || !tool || !exec_proposal) {
        return -EINVAL;
    }

    char canon_args[AI_AUDIT_CANON_MAX];
    int crc = ai_audit_canonicalize_args(exec_proposal->args, exec_proposal->arg_count,
                                         canon_args, sizeof(canon_args));
    if (crc != 0) {
        return crc;
    }

    uint8_t exec_digest[SHA256_DIGEST_SIZE];
    compute_preview_digest(caller_uid,
                           tool->risk_tier,
                           exec_proposal->tool_id,
                           exec_proposal->target_id,
                           canon_args,
                           exec_digest);

    uint64_t flags = spinlock_irqsave(&ctx->lock);

    if ((uint32_t)tool->risk_tier >= AI_RISK_DISALLOWED) {
        ctx->stats.denied_count++;
        append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                           tool->risk_tier, AI_AUDIT_DENIED, -EOPNOTSUPP,
                           exec_proposal->tool_id, exec_proposal->target_id,
                           "disallowed tier blocked by audit gate", exec_digest);
        spinlock_irqrestore(&ctx->lock, flags);
        return -EOPNOTSUPP;
    }

    bool requires_consent =
        (tool->risk_tier >= AI_RISK_SYSTEM_CHANGE || tool->requires_confirmation);

    if (requires_consent) {
        if (consent_id == 0) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, 0,
                               tool->risk_tier, AI_AUDIT_DENIED, -EACCES,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "explicit consent required", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EACCES;
        }

        ai_consent_record_t *consent = NULL;
        for (size_t i = 0; i < AI_AUDIT_MAX_CONSENTS; i++) {
            if (ctx->consents[i].active && ctx->consents[i].consent_id == consent_id) {
                consent = &ctx->consents[i];
                break;
            }
        }
        if (!consent) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EACCES,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent record missing", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EACCES;
        }
        if (consent->caller_uid != caller_uid) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EPERM,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent caller uid mismatch", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EPERM;
        }
        if (consent->revoked) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EACCES,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent revoked", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EACCES;
        }
        if (consent->consumed) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EACCES,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent already consumed", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EACCES;
        }
        if (preview_id != 0 && consent->preview_id != preview_id) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EPERM,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent preview_id mismatch", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EPERM;
        }
        if (current_epoch < consent->granted_epoch || current_epoch > consent->expires_epoch) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -ETIMEDOUT,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "consent expired", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -ETIMEDOUT;
        }
        if (!crypto_ct_equal(consent->approved_preview_sha256, exec_digest, SHA256_DIGEST_SIZE)) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EPERM,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "preview digest binding mismatch", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EPERM;
        }

        consent->consumed = true;
    } else if (preview_id != 0) {
        ai_dry_run_preview_t *preview = NULL;
        for (size_t i = 0; i < AI_AUDIT_MAX_PREVIEWS; i++) {
            if (ctx->previews[i].active && ctx->previews[i].preview_id == preview_id) {
                preview = &ctx->previews[i];
                break;
            }
        }
        if (!preview) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -ENOENT,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "preview record missing", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -ENOENT;
        }
        if (current_epoch < preview->created_epoch || current_epoch > preview->expires_epoch) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -ETIMEDOUT,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "preview expired", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -ETIMEDOUT;
        }
        if (!crypto_ct_equal(preview->preview_sha256, exec_digest, SHA256_DIGEST_SIZE)) {
            ctx->stats.denied_count++;
            append_ring_locked(ctx, current_epoch, caller_uid, grant_id, consent_id,
                               tool->risk_tier, AI_AUDIT_DENIED, -EPERM,
                               exec_proposal->tool_id, exec_proposal->target_id,
                               "preview digest binding mismatch", exec_digest);
            spinlock_irqrestore(&ctx->lock, flags);
            return -EPERM;
        }
    }

    ctx->stats.executed_count++;
    append_ring_locked(ctx,
                       current_epoch,
                       caller_uid,
                       grant_id,
                       consent_id,
                       tool->risk_tier,
                       AI_AUDIT_EXECUTED,
                       0,
                       exec_proposal->tool_id,
                       exec_proposal->target_id,
                       exec_summary ? exec_summary : "action executed",
                       exec_digest);

    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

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
                       const uint8_t *optional_digest) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (outcome == AI_AUDIT_DENIED) {
        ctx->stats.denied_count++;
    } else if (outcome == AI_AUDIT_EXECUTED) {
        ctx->stats.executed_count++;
    } else if (outcome == AI_AUDIT_CONSENT_REVOKED) {
        ctx->stats.revoked_count++;
    }
    append_ring_locked(ctx, epoch, caller_uid, grant_id, consent_id,
                       risk_tier, outcome, status_code, tool_id,
                       target_id, summary, optional_digest);
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int ai_audit_query_records(const ai_audit_ctx_t *ctx,
                           const ai_audit_query_t *filter,
                           ai_audit_record_t *out_records,
                           size_t max_records,
                           size_t *out_count) {
    if (!ctx || !ctx->initialized || !out_count) {
        return -EINVAL;
    }
    if (max_records > 0 && !out_records) {
        return -EINVAL;
    }

    *out_count = 0;
    if (ctx->ring_count == 0) {
        return 0;
    }

    uint64_t total_written = ctx->next_seq - 1ULL;
    uint64_t oldest_seq = (total_written > AI_AUDIT_RING_CAPACITY)
                          ? (total_written - AI_AUDIT_RING_CAPACITY + 1ULL)
                          : 1ULL;

    size_t matched = 0;
    for (uint64_t seq = oldest_seq; seq <= total_written; seq++) {
        uint32_t slot = (uint32_t)((seq - 1ULL) % AI_AUDIT_RING_CAPACITY);
        const ai_audit_record_t *rec = &ctx->ring[slot];
        if (rec->seq != seq) {
            continue;
        }
        if (filter) {
            if (filter->filter_uid && rec->caller_uid != filter->caller_uid) {
                continue;
            }
            if (filter->filter_outcome && rec->outcome != filter->outcome) {
                continue;
            }
            if (filter->min_seq > 0 && rec->seq < filter->min_seq) {
                continue;
            }
            if (filter->tool_id[0] != '\0' && kstrcmp(rec->tool_id, filter->tool_id) != 0) {
                continue;
            }
        }
        if (matched < max_records) {
            out_records[matched] = *rec;
        }
        matched++;
    }

    *out_count = (matched < max_records) ? matched : max_records;
    return 0;
}

int ai_audit_query_consents(const ai_audit_ctx_t *ctx,
                            uid_t caller_uid,
                            bool active_only,
                            ai_consent_record_t *out_consents,
                            size_t max_consents,
                            size_t *out_count) {
    if (!ctx || !ctx->initialized || !out_count) {
        return -EINVAL;
    }
    if (max_consents > 0 && !out_consents) {
        return -EINVAL;
    }

    size_t count = 0;
    for (size_t i = 0; i < AI_AUDIT_MAX_CONSENTS; i++) {
        const ai_consent_record_t *c = &ctx->consents[i];
        if (!c->active) {
            continue;
        }
        if (caller_uid != UID_ROOT && c->caller_uid != caller_uid) {
            continue;
        }
        if (active_only && (c->revoked || c->consumed)) {
            continue;
        }
        if (count < max_consents) {
            out_consents[count] = *c;
            count++;
        }
    }

    *out_count = count;
    return 0;
}

int ai_audit_get_stats(const ai_audit_ctx_t *ctx, ai_audit_stats_t *out_stats) {
    if (!ctx || !ctx->initialized || !out_stats) {
        return -EINVAL;
    }
    *out_stats = ctx->stats;
    return 0;
}
