#include "zefite/ai/ai_tool_registry.h"
#include "zefite/lib/ed25519.h"
#include "zefite/kstring.h"

static int parse_strict_u64(const char *s, uint64_t *out_val) {
    if (!s || s[0] == '\0' || !out_val) {
        return -EINVAL;
    }
    uint64_t acc = 0;
    for (size_t i = 0; s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < '0' || c > '9') {
            return -EINVAL;
        }
        uint64_t digit = (uint64_t)(c - '0');
        if (acc > (UINT64_MAX - digit) / 10ULL) {
            return -ERANGE;
        }
        acc = acc * 10ULL + digit;
    }
    *out_val = acc;
    return 0;
}

static int validate_param_value(const ai_tool_param_desc_t *pdesc,
                                const char *val) {
    if (!pdesc || !val) {
        return -EINVAL;
    }
    size_t max_len = pdesc->max_len;
    if (max_len == 0 || max_len > AI_TOOL_PARAM_VAL_MAX) {
        max_len = AI_TOOL_PARAM_VAL_MAX;
    }
    size_t len = kstrlen(val);
    if (len == 0) {
        return -EINVAL;
    }
    if (len >= max_len) {
        return -ENAMETOOLONG;
    }
    if (ai_policy_has_shell_metachars(val) ||
        ai_policy_has_path_traversal(val) ||
        ai_policy_has_prompt_injection(val)) {
        return -EPERM;
    }

    switch (pdesc->type) {
        case AI_PARAM_TYPE_IDENT:
        case AI_PARAM_TYPE_ENUM:
            return ai_policy_validate_identifier(val, max_len, false);

        case AI_PARAM_TYPE_PATH:
            if (val[0] != '/') {
                return -EINVAL;
            }
            return ai_policy_validate_identifier(val, max_len, false);

        case AI_PARAM_TYPE_UINT64: {
            uint64_t num = 0;
            int rc = parse_strict_u64(val, &num);
            if (rc != 0) {
                return rc;
            }
            if (num < pdesc->min_u64 || num > pdesc->max_u64) {
                return -ERANGE;
            }
            return 0;
        }

        case AI_PARAM_TYPE_BOOL:
            if (kstrcmp(val, "true") == 0 || kstrcmp(val, "false") == 0 ||
                kstrcmp(val, "1") == 0 || kstrcmp(val, "0") == 0) {
                return 0;
            }
            return -EINVAL;

        default:
            return -EINVAL;
    }
}

static void compute_call_binding_hmac(const uint8_t key[32],
                                    const ai_zab_validated_call_t *call,
                                    uint8_t out_mac[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_init(&ctx);
    sha256_update(&ctx, &call->zab_magic, sizeof(call->zab_magic));
    sha256_update(&ctx, &call->schema_major, sizeof(call->schema_major));
    sha256_update(&ctx, &call->schema_minor, sizeof(call->schema_minor));
    sha256_update(&ctx, &call->tool, sizeof(call->tool));
    sha256_update(&ctx, &call->proposal, sizeof(call->proposal));
    sha256_final(&ctx, digest);
    hmac_sha256(key, 32, digest, sizeof(digest), out_mac);
}

int ai_tool_registry_init(ai_tool_registry_t *reg) {
    if (!reg) {
        return -EINVAL;
    }
    kmemset(reg, 0, sizeof(*reg));
    spinlock_init(&reg->lock);

    /* Derive per-instance validation binding key deterministically without stdlib */
    uint64_t seed_words[2];
    seed_words[0] = (uint64_t)(uintptr_t)reg;
    seed_words[1] = (uint64_t)AI_TOOL_ZAB_MAGIC ^ 0x9E3779B97F4A7C15ULL;
    sha256_hash(seed_words, sizeof(seed_words), reg->validation_key);

    reg->initialized = true;
    return 0;
}

int ai_tool_registry_register(ai_tool_registry_t *reg,
                              const ai_tool_desc_t *desc) {
    if (!reg || !reg->initialized || !desc) {
        return -EINVAL;
    }
    if (desc->zab_magic != AI_TOOL_ZAB_MAGIC ||
        desc->schema_major != AI_TOOL_SCHEMA_VERSION_MAJOR) {
        return -EBADMSG;
    }
    if ((uint32_t)desc->risk_tier >= AI_RISK_DISALLOWED) {
        return -EPERM;
    }
    if ((uint32_t)desc->broker_action > (uint32_t)AI_ACT_COUNT) {
        return -EINVAL;
    }
    int id_rc = ai_policy_validate_identifier(desc->tool_id, AI_TOOL_ID_MAX, false);
    if (id_rc != 0) {
        return id_rc;
    }
    if (desc->param_count > AI_TOOL_MAX_PARAMS) {
        return -EINVAL;
    }

    for (uint8_t i = 0; i < desc->param_count; i++) {
        const ai_tool_param_desc_t *p = &desc->params[i];
        int prc = ai_policy_validate_identifier(p->name, AI_TOOL_PARAM_NAME_MAX, false);
        if (prc != 0) {
            return prc;
        }
        if (p->type <= AI_PARAM_TYPE_NONE || p->type > AI_PARAM_TYPE_ENUM) {
            return -EINVAL;
        }
        if (p->type == AI_PARAM_TYPE_UINT64 && p->min_u64 > p->max_u64) {
            return -EINVAL;
        }
        for (uint8_t j = 0; j < i; j++) {
            if (kstrcmp(desc->params[j].name, p->name) == 0) {
                return -EINVAL;
            }
        }
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);

    int free_slot = -1;
    for (size_t i = 0; i < AI_TOOL_MAX_TOOLS; i++) {
        if (reg->tools[i].active) {
            if (kstrcmp(reg->tools[i].tool_id, desc->tool_id) == 0) {
                spinlock_irqrestore(&reg->lock, flags);
                return -EEXIST;
            }
        } else if (free_slot < 0) {
            free_slot = (int)i;
        }
    }

    if (free_slot < 0) {
        spinlock_irqrestore(&reg->lock, flags);
        return -ENOSPC;
    }

    ai_tool_desc_t *dst = &reg->tools[free_slot];
    *dst = *desc;
    dst->active = true;
    if (dst->risk_tier >= AI_RISK_SYSTEM_CHANGE) {
        dst->requires_confirmation = true;
        dst->requires_dry_run_preview = true;
    }
    reg->tool_count++;

    spinlock_irqrestore(&reg->lock, flags);
    return 0;
}

int ai_tool_registry_register_builtins(ai_tool_registry_t *reg) {
    if (!reg || !reg->initialized) {
        return -EINVAL;
    }

    ai_tool_desc_t builtins[5];
    kmemset(builtins, 0, sizeof(builtins));

    builtins[0].zab_magic = AI_TOOL_ZAB_MAGIC;
    builtins[0].schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    builtins[0].schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    builtins[0].allowlisted = true;
    kstrlcpy(builtins[0].tool_id, "zab.status.query", AI_TOOL_ID_MAX);
    kstrlcpy(builtins[0].summary, "Query Zefite capability and mode status", AI_TOOL_DESC_MAX);
    builtins[0].risk_tier = AI_RISK_READ_ONLY;
    builtins[0].broker_action = AI_ACT_QUERY_STATUS;
    builtins[0].param_count = 0;

    builtins[1].zab_magic = AI_TOOL_ZAB_MAGIC;
    builtins[1].schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    builtins[1].schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    builtins[1].allowlisted = true;
    kstrlcpy(builtins[1].tool_id, "zab.settings.read", AI_TOOL_ID_MAX);
    kstrlcpy(builtins[1].summary, "Read Zefite non-secret settings state", AI_TOOL_DESC_MAX);
    builtins[1].risk_tier = AI_RISK_READ_ONLY;
    builtins[1].broker_action = AI_ACT_READ_SETTING;
    builtins[1].param_count = 1;
    kstrlcpy(builtins[1].params[0].name, "key", AI_TOOL_PARAM_NAME_MAX);
    builtins[1].params[0].type = AI_PARAM_TYPE_IDENT;
    builtins[1].params[0].required = false;
    builtins[1].params[0].max_len = AI_TOOL_PARAM_VAL_MAX;

    builtins[2].zab_magic = AI_TOOL_ZAB_MAGIC;
    builtins[2].schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    builtins[2].schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    builtins[2].allowlisted = true;
    kstrlcpy(builtins[2].tool_id, "zab.cap.preview", AI_TOOL_ID_MAX);
    kstrlcpy(builtins[2].summary, "Dry-run capability install transaction preview", AI_TOOL_DESC_MAX);
    builtins[2].risk_tier = AI_RISK_LOW_IMPACT;
    builtins[2].broker_action = AI_ACT_PREVIEW_CAPABILITY;
    builtins[2].requires_dry_run_preview = true;
    builtins[2].param_count = 0;

    builtins[3].zab_magic = AI_TOOL_ZAB_MAGIC;
    builtins[3].schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    builtins[3].schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    builtins[3].allowlisted = true;
    kstrlcpy(builtins[3].tool_id, "zab.cap.install", AI_TOOL_ID_MAX);
    kstrlcpy(builtins[3].summary, "Install allowlisted capability pack with confirmation", AI_TOOL_DESC_MAX);
    builtins[3].risk_tier = AI_RISK_SYSTEM_CHANGE;
    builtins[3].broker_action = AI_ACT_INSTALL_CAPABILITY;
    builtins[3].requires_confirmation = true;
    builtins[3].requires_dry_run_preview = true;
    builtins[3].param_count = 1;
    kstrlcpy(builtins[3].params[0].name, "channel", AI_TOOL_PARAM_NAME_MAX);
    builtins[3].params[0].type = AI_PARAM_TYPE_ENUM;
    builtins[3].params[0].required = false;
    builtins[3].params[0].max_len = 32;

    builtins[4].zab_magic = AI_TOOL_ZAB_MAGIC;
    builtins[4].schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    builtins[4].schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    builtins[4].allowlisted = true;
    kstrlcpy(builtins[4].tool_id, "zab.cap.remove", AI_TOOL_ID_MAX);
    kstrlcpy(builtins[4].summary, "Remove installed capability pack with confirmation", AI_TOOL_DESC_MAX);
    builtins[4].risk_tier = AI_RISK_HIGH_IMPACT;
    builtins[4].broker_action = AI_ACT_REMOVE_CAPABILITY;
    builtins[4].requires_confirmation = true;
    builtins[4].requires_dry_run_preview = true;
    builtins[4].param_count = 1;
    kstrlcpy(builtins[4].params[0].name, "keep_data", AI_TOOL_PARAM_NAME_MAX);
    builtins[4].params[0].type = AI_PARAM_TYPE_BOOL;
    builtins[4].params[0].required = false;
    builtins[4].params[0].max_len = 8;

    for (size_t i = 0; i < 5; i++) {
        int rc = ai_tool_registry_register(reg, &builtins[i]);
        if (rc != 0 && rc != -EEXIST) {
            return rc;
        }
    }
    return 0;
}

int ai_tool_registry_set_allowlisted(ai_tool_registry_t *reg,
                                     const char *tool_id,
                                     bool allowlisted) {
    if (!reg || !reg->initialized || !tool_id || tool_id[0] == '\0') {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&reg->lock);
    for (size_t i = 0; i < AI_TOOL_MAX_TOOLS; i++) {
        if (reg->tools[i].active && kstrcmp(reg->tools[i].tool_id, tool_id) == 0) {
            reg->tools[i].allowlisted = allowlisted;
            spinlock_irqrestore(&reg->lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&reg->lock, flags);
    return -ENOENT;
}

int ai_tool_registry_find(const ai_tool_registry_t *reg,
                          const char *tool_id,
                          ai_tool_desc_t *out_desc) {
    if (!reg || !reg->initialized || !tool_id || tool_id[0] == '\0') {
        return -EINVAL;
    }
    for (size_t i = 0; i < AI_TOOL_MAX_TOOLS; i++) {
        if (reg->tools[i].active && kstrcmp(reg->tools[i].tool_id, tool_id) == 0) {
            if (out_desc) {
                *out_desc = reg->tools[i];
            }
            return 0;
        }
    }
    return -ENOENT;
}

static int fail_validation(ai_tool_registry_t *reg, int err) {
    uint64_t flags = spinlock_irqsave(&reg->lock);
    reg->validation_fail_count++;
    spinlock_irqrestore(&reg->lock, flags);
    return err;
}

int ai_tool_registry_validate_proposal(ai_tool_registry_t *reg,
                                       ai_policy_ctx_t *policy,
                                       const ai_tool_proposal_t *proposal,
                                       ai_zab_validated_call_t *out_call,
                                       ai_tool_desc_t *out_tool) {
    if (!reg || !reg->initialized || !proposal) {
        return -EINVAL;
    }
    if (out_call) {
        kmemset(out_call, 0, sizeof(*out_call));
    }

    if (proposal->zab_magic != AI_TOOL_ZAB_MAGIC ||
        proposal->schema_major != AI_TOOL_SCHEMA_VERSION_MAJOR) {
        return fail_validation(reg, -EBADMSG);
    }
    if ((uint32_t)proposal->source_zone >= AI_TRUST_ZONE_COUNT) {
        return fail_validation(reg, -EINVAL);
    }
    if (policy && policy->initialized) {
        if (!policy->ai_enabled) {
            return fail_validation(reg, -EACCES);
        }
        if (policy->local_only_enforced &&
            proposal->source_zone == AI_TRUST_CLOUD_ADAPTER) {
            return fail_validation(reg, -EACCES);
        }
    }

    int tid_rc = ai_policy_validate_identifier(proposal->tool_id, AI_TOOL_ID_MAX, false);
    if (tid_rc != 0) {
        return fail_validation(reg, tid_rc);
    }

    uint64_t flags = spinlock_irqsave(&reg->lock);
    ai_tool_desc_t tool;
    bool found = false;
    for (size_t i = 0; i < AI_TOOL_MAX_TOOLS; i++) {
        if (reg->tools[i].active &&
            kstrcmp(reg->tools[i].tool_id, proposal->tool_id) == 0) {
            tool = reg->tools[i];
            found = true;
            break;
        }
    }
    spinlock_irqrestore(&reg->lock, flags);

    if (!found) {
        return fail_validation(reg, -ENOENT);
    }
    if (!tool.allowlisted) {
        return fail_validation(reg, -EACCES);
    }
    if (tool.risk_tier >= AI_RISK_DISALLOWED) {
        return fail_validation(reg, -EOPNOTSUPP);
    }

    int target_rc = ai_policy_validate_identifier(proposal->target_id,
                                                  AI_TOOL_ID_MAX,
                                                  tool.risk_tier == AI_RISK_READ_ONLY);
    if (target_rc != 0) {
        return fail_validation(reg, target_rc);
    }

    if (proposal->arg_count > AI_TOOL_MAX_PARAMS) {
        return fail_validation(reg, -EINVAL);
    }

    bool seen_param[AI_TOOL_MAX_PARAMS];
    kmemset(seen_param, 0, sizeof(seen_param));

    for (uint8_t a = 0; a < proposal->arg_count; a++) {
        const ai_tool_param_arg_t *arg = &proposal->args[a];
        int name_rc = ai_policy_validate_identifier(arg->name, AI_TOOL_PARAM_NAME_MAX, false);
        if (name_rc != 0) {
            return fail_validation(reg, name_rc);
        }

        int match_idx = -1;
        for (uint8_t p = 0; p < tool.param_count; p++) {
            if (kstrcmp(tool.params[p].name, arg->name) == 0) {
                match_idx = (int)p;
                break;
            }
        }
        if (match_idx < 0) {
            return fail_validation(reg, -EINVAL);
        }
        if (seen_param[match_idx]) {
            return fail_validation(reg, -EINVAL);
        }
        seen_param[match_idx] = true;

        int val_rc = validate_param_value(&tool.params[match_idx], arg->value);
        if (val_rc != 0) {
            return fail_validation(reg, val_rc);
        }
    }

    for (uint8_t p = 0; p < tool.param_count; p++) {
        if (tool.params[p].required && !seen_param[p]) {
            return fail_validation(reg, -EINVAL);
        }
    }

    flags = spinlock_irqsave(&reg->lock);
    reg->validation_pass_count++;
    if (out_call) {
        kmemset(out_call, 0, sizeof(*out_call));
        out_call->validated = true;
        out_call->zab_magic = AI_TOOL_ZAB_MAGIC;
        out_call->schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
        out_call->schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
        out_call->tool = tool;
        out_call->proposal = *proposal;
        compute_call_binding_hmac(reg->validation_key, out_call, out_call->binding_hmac);
    }
    spinlock_irqrestore(&reg->lock, flags);

    if (out_tool) {
        *out_tool = tool;
    }
    return 0;
}

int ai_tool_registry_verify_validated_call(const ai_tool_registry_t *reg,
                                           const ai_zab_validated_call_t *call) {
    if (!reg || !reg->initialized || !call) {
        return -EINVAL;
    }
    if (!call->validated) {
        return -EACCES;
    }
    if (call->zab_magic != AI_TOOL_ZAB_MAGIC ||
        call->schema_major != AI_TOOL_SCHEMA_VERSION_MAJOR) {
        return -EBADMSG;
    }
    uint8_t expected[SHA256_DIGEST_SIZE];
    compute_call_binding_hmac(reg->validation_key, call, expected);
    if (!crypto_ct_equal(expected, call->binding_hmac, SHA256_DIGEST_SIZE)) {
        return -EPERM;
    }
    return 0;
}

int ai_tool_registry_call_to_broker_request(ai_tool_registry_t *reg,
                                            ai_policy_ctx_t *policy,
                                            const ai_zab_validated_call_t *call,
                                            const ai_tool_auth_ctx_t *auth,
                                            ai_action_request_t *out_req) {
    if (!reg || !reg->initialized || !call || !auth || !out_req) {
        return -EINVAL;
    }

    int vrc = ai_tool_registry_verify_validated_call(reg, call);
    if (vrc != 0) {
        return vrc;
    }

    if (!auth->policy_authorized) {
        return -EACCES;
    }

    if (policy && policy->initialized) {
        ai_policy_decision_t dec;
        int prc = ai_policy_check_boundary(policy,
                                           call->proposal.source_zone,
                                           call->tool.risk_tier,
                                           auth->policy_authorized,
                                           auth->user_confirmed,
                                           auth->has_preview_ack,
                                           call->proposal.target_id,
                                           &dec);
        if (prc != 0) {
            return prc;
        }
    } else if (call->tool.risk_tier >= AI_RISK_SYSTEM_CHANGE &&
               (!auth->user_confirmed || !auth->has_preview_ack)) {
        return -EACCES;
    }

    if ((uint32_t)call->tool.broker_action >= (uint32_t)AI_ACT_COUNT) {
        return -EOPNOTSUPP;
    }

    kmemset(out_req, 0, sizeof(*out_req));
    out_req->action = call->tool.broker_action;
    out_req->token_id = auth->token_id;
    out_req->current_epoch = auth->current_epoch;
    kstrlcpy(out_req->target_id, call->proposal.target_id, sizeof(out_req->target_id));
    if (call->proposal.arg_count > 0) {
        kstrlcpy(out_req->param, call->proposal.args[0].value, sizeof(out_req->param));
    }
    out_req->user_confirmed = auth->user_confirmed;
    out_req->has_preview_ack = auth->has_preview_ack;
    out_req->expected_download_bytes = auth->expected_download_bytes;
    return 0;
}

int ai_tool_registry_to_broker_request(ai_tool_registry_t *reg,
                                       ai_policy_ctx_t *policy,
                                       const ai_tool_proposal_t *proposal,
                                       const ai_tool_auth_ctx_t *auth,
                                       ai_action_request_t *out_req) {
    if (!reg || !reg->initialized || !proposal || !auth || !out_req) {
        return -EINVAL;
    }
    ai_zab_validated_call_t call;
    int vrc = ai_tool_registry_validate_proposal(reg, policy, proposal, &call, NULL);
    if (vrc != 0) {
        return vrc;
    }
    return ai_tool_registry_call_to_broker_request(reg, policy, &call, auth, out_req);
}

int ai_tool_registry_execute_via_broker(ai_tool_registry_t *reg,
                                        ai_policy_ctx_t *policy,
                                        ai_broker_t *broker,
                                        const ai_scoped_token_t *presented_token,
                                        const ai_tool_proposal_t *proposal,
                                        const ai_tool_auth_ctx_t *auth,
                                        const pkg_txn_store_t *store,
                                        const settings_app_t *settings,
                                        ai_action_response_t *out_resp) {
    if (!broker || !out_resp) {
        return -EINVAL;
    }
    ai_action_request_t req;
    int rc = ai_tool_registry_to_broker_request(reg, policy, proposal, auth, &req);
    if (rc != 0) {
        kmemset(out_resp, 0, sizeof(*out_resp));
        out_resp->status_code = rc;
        out_resp->allowed = false;
        kstrlcpy(out_resp->summary, "zab validation or policy rejected", sizeof(out_resp->summary));
        return rc;
    }
    return ai_broker_execute(broker, presented_token, &req, store, settings, out_resp);
}
