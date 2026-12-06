#include "e2e_harness.h"

/* --------------------------------------------------------------------------
 * U14-GP-01: Default GP Mode + Settings Sync + Clean Install Verification
 * -------------------------------------------------------------------------- */
static void test_u14_gp_01_clean_mode_and_settings(void) {
    uint8_t seed[ED25519_SEED_SIZE];
    uint8_t pk[ED25519_PUBLIC_KEY_SIZE];
    e2e_gen_test_keypair(0xA1U, seed, pk);

    pkg_trust_store_t trust;
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_init(&trust));
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_add_key(&trust, "org.zefite.official", "e2e-k1",
                                                 PKG_KEY_ROLE_ROOT, pk,
                                                 1700000000ULL, 1800000000ULL));

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(store != NULL);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    static const uint8_t base_bin[] = "ZEFITE_GP_BASE_KERNEL_SHELL";
    pkg_archive_bundle_t base_b;
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&base_b,
                                                 "org.zefite.gp.base",
                                                 "Zefite GP Base",
                                                 "org.zefite.official",
                                                 CAP_PACK_BASE,
                                                 1,
                                                 256ULL * 1024ULL,
                                                 "/sbin/zgp",
                                                 base_bin,
                                                 sizeof(base_bin) - 1U,
                                                 NULL,
                                                 NULL,
                                                 0,
                                                 seed,
                                                 pk,
                                                 "e2e-k1",
                                                 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &base_b.manifest));

    pkg_txn_options_t iopts = {
        .current_epoch = 1750000100ULL,
        .auto_recover_on_failure = true
    };
    pkg_txn_result_t res;
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.gp.base",
                                               NULL, &base_b, 1, &iopts, &res));

    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));
    E2E_ASSERT_EQ_INT(0, settings_set_a11y(&settings, true, true, true));
    E2E_ASSERT(settings.a11y.high_contrast == true);
    E2E_ASSERT(settings.a11y.large_text == true);
    E2E_ASSERT(settings.a11y.reduced_motion == true);

    gp_mode_profile_t prof;
    E2E_ASSERT_EQ_INT(0, gp_mode_init_default(&prof));
    E2E_ASSERT_EQ_INT(0, gp_mode_sync_from_store(&prof, store, &settings));
    E2E_ASSERT_EQ_INT(0, gp_mode_verify_clean_install(&prof, store));

    E2E_ASSERT_EQ_INT(GP_PROFILE_GENERAL_PURPOSE, prof.active_profile);
    E2E_ASSERT(prof.gp_mode_enabled == true);
    E2E_ASSERT(prof.silent_optional_install_blocked == true);
    E2E_ASSERT(prof.ai_pack_installed == false);
    E2E_ASSERT(settings.caps.general_purpose_enabled == true);
    E2E_ASSERT(settings.caps.ai_platform_enabled == false);
    E2E_ASSERT_NO_EMOJI(prof.status_banner);

    free(store);
}

/* --------------------------------------------------------------------------
 * U14-GP-02: GP Mode Negative & Silent Optional Install Checks
 * -------------------------------------------------------------------------- */
static void test_u14_gp_02_negative_mode_gates(void) {
    uint8_t seed[ED25519_SEED_SIZE];
    uint8_t pk[ED25519_PUBLIC_KEY_SIZE];
    e2e_gen_test_keypair(0xA2U, seed, pk);

    pkg_trust_store_t trust;
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_init(&trust));
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_add_key(&trust, "org.zefite.official", "e2e-k2",
                                                 PKG_KEY_ROLE_ROOT, pk,
                                                 1700000000ULL, 1800000000ULL));

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(store != NULL);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));

    gp_mode_profile_t prof;
    E2E_ASSERT_EQ_INT(0, gp_mode_init_default(&prof));

    /* Switching to uninstalled optional modes must fail with -ENOENT */
    E2E_ASSERT_EQ_INT(-ENOENT, gp_mode_request_switch(&prof, store, &settings, GP_PROFILE_AI_ASSISTED));

    /* Disabling silent optional install protection must fail clean-install verification */
    prof.silent_optional_install_blocked = false;
    E2E_ASSERT_EQ_INT(-EPERM, gp_mode_verify_clean_install(&prof, store));
    prof.silent_optional_install_blocked = true;

    /* Clean-install verification rejects pre-installed AI platform pack */
    static const uint8_t ai_bin[] = "AI_PACK_V1";
    pkg_archive_bundle_t ai_b;
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&ai_b,
                                                 "org.zefite.ai.platform",
                                                 "Zefite AI Platform",
                                                 "org.zefite.official",
                                                 CAP_PACK_AI_PLATFORM,
                                                 1,
                                                 64ULL * 1024ULL,
                                                 "/opt/zefite/ai_broker",
                                                 ai_bin,
                                                 sizeof(ai_bin) - 1U,
                                                 NULL,
                                                 NULL,
                                                 0,
                                                 seed,
                                                 pk,
                                                 "e2e-k2",
                                                 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &ai_b.manifest));

    pkg_txn_options_t iopts = {
        .current_epoch = 1750000100ULL,
        .auto_recover_on_failure = true
    };
    pkg_txn_result_t res;
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.ai.platform",
                                               NULL, &ai_b, 1, &iopts, &res));
    E2E_ASSERT_EQ_INT(-EEXIST, gp_mode_verify_clean_install(&prof, store));

    free(store);
}

/* --------------------------------------------------------------------------
 * U14-AIB-01: Typed AI Broker Happy Path & Audit Ring Monotonicity
 * -------------------------------------------------------------------------- */
static void test_u14_aib_01_broker_happy_path(void) {
    uint8_t key[32];
    memset(key, 0x42, sizeof(key));

    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(broker != NULL && store != NULL);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));
    E2E_ASSERT_EQ_INT(0, settings_set_ai_platform(&settings, true));
    E2E_ASSERT_EQ_INT(0, ai_broker_init(broker, key, true));

    ai_scoped_token_t tok;
    uint32_t mask = AI_ACT_BIT(AI_ACT_QUERY_STATUS) | AI_ACT_BIT(AI_ACT_READ_SETTING);
    E2E_ASSERT_EQ_INT(0, ai_broker_issue_token(broker, 1000ULL, 300ULL, mask, "*", 2U, &tok));
    E2E_ASSERT_EQ_U64(1300ULL, tok.expires_epoch);
    E2E_ASSERT_EQ_INT(2, tok.remaining_uses);

    ai_action_request_t req1 = {
        .action = AI_ACT_QUERY_STATUS,
        .token_id = tok.token_id,
        .current_epoch = 1010ULL
    };
    ai_action_response_t resp1;
    E2E_ASSERT_EQ_INT(0, ai_broker_execute(broker, &tok, &req1, store, &settings, &resp1));
    E2E_ASSERT(resp1.allowed == true);
    E2E_ASSERT_EQ_INT(0, resp1.status_code);
    E2E_ASSERT_NO_EMOJI(resp1.summary);

    /* Exact TTL upper boundary: current_epoch == expires_epoch (1300) must succeed */
    ai_action_request_t req2 = {
        .action = AI_ACT_READ_SETTING,
        .token_id = tok.token_id,
        .current_epoch = 1300ULL
    };
    ai_action_response_t resp2;
    E2E_ASSERT_EQ_INT(0, ai_broker_execute(broker, &tok, &req2, store, &settings, &resp2));
    E2E_ASSERT(resp2.allowed == true);
    E2E_ASSERT_NO_EMOJI(resp2.summary);

    E2E_ASSERT_EQ_INT(2, broker->audit_count);
    E2E_ASSERT_EQ_INT(2, broker->granted_count);
    E2E_ASSERT_EQ_INT(0, broker->denied_count);
    E2E_ASSERT_EQ_U64(1ULL, broker->audit[0].seq);
    E2E_ASSERT_EQ_U64(2ULL, broker->audit[1].seq);
    E2E_ASSERT(broker->audit[0].granted == true);
    E2E_ASSERT(broker->audit[1].granted == true);
    E2E_ASSERT_EQ_INT(0, broker->tokens[0].remaining_uses);

    free(store);
    free(broker);
}

/* --------------------------------------------------------------------------
 * U14-AIB-02: AI Broker Metacharacter Filter & Unknown Opcode Rejection
 * -------------------------------------------------------------------------- */
static void test_u14_aib_02_metachar_and_unknown_op(void) {
    uint8_t key[32];
    memset(key, 0x55, sizeof(key));

    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(broker != NULL && store != NULL);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));
    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));
    E2E_ASSERT_EQ_INT(0, ai_broker_init(broker, key, true));

    ai_scoped_token_t tok;
    E2E_ASSERT_EQ_INT(0, ai_broker_issue_token(broker, 2000ULL, 120ULL,
                                               AI_ACT_BIT(AI_ACT_QUERY_STATUS) | AI_ACT_BIT(AI_ACT_READ_SETTING),
                                               "*", 5U, &tok));

    static const char *const bad_inputs[] = {
        "pkg;rm -rf /",
        "$(cat /etc/shadow)",
        "a|b",
        "a`id`b",
        "a b",
        "a\nb"
    };

    for (size_t i = 0; i < sizeof(bad_inputs) / sizeof(bad_inputs[0]); i++) {
        ai_action_request_t req;
        memset(&req, 0, sizeof(req));
        req.action = AI_ACT_QUERY_STATUS;
        req.token_id = tok.token_id;
        req.current_epoch = 2005ULL;
        if (i == 0) {
            kstrlcpy(req.target_id, bad_inputs[i], sizeof(req.target_id));
        } else {
            kstrlcpy(req.param, bad_inputs[i], sizeof(req.param));
        }

        ai_action_response_t resp;
        E2E_ASSERT_EQ_INT(-EPERM, ai_broker_execute(broker, &tok, &req, store, &settings, &resp));
        E2E_ASSERT(resp.allowed == false);
    }

    ai_action_request_t bad_op = {
        .action = (ai_action_kind_t)99,
        .token_id = tok.token_id,
        .current_epoch = 2005ULL
    };
    ai_action_response_t resp_op;
    E2E_ASSERT_EQ_INT(-EOPNOTSUPP, ai_broker_execute(broker, &tok, &bad_op, store, &settings, &resp_op));
    E2E_ASSERT(resp_op.allowed == false);

    E2E_ASSERT_EQ_INT(7, broker->denied_count);
    E2E_ASSERT_EQ_INT(7, broker->audit_count);
    E2E_ASSERT_EQ_INT(5, broker->tokens[0].remaining_uses);
    for (uint32_t i = 0; i < broker->audit_count; i++) {
        E2E_ASSERT(broker->audit[i].granted == false);
    }

    free(store);
    free(broker);
}

/* --------------------------------------------------------------------------
 * U14-AIB-03: AI Broker TTL, Forged HMAC, Wildcard Mutation & Confirmation Gate
 * -------------------------------------------------------------------------- */
static void test_u14_aib_03_ttl_hmac_wildcard_confirm(void) {
    uint8_t key[32];
    memset(key, 0x67, sizeof(key));

    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(broker != NULL && store != NULL);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));
    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));
    E2E_ASSERT_EQ_INT(0, ai_broker_init(broker, key, true));

    ai_scoped_token_t tok;
    /* TTL boundary: 0 and 301 rejected with -EINVAL */
    E2E_ASSERT_EQ_INT(-EINVAL, ai_broker_issue_token(broker, 3000ULL, 0ULL,
                                                     AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1U, &tok));
    E2E_ASSERT_EQ_INT(-EINVAL, ai_broker_issue_token(broker, 3000ULL, 301ULL,
                                                     AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1U, &tok));

    /* Wildcard mutating token rejected with -EPERM */
    E2E_ASSERT_EQ_INT(-EPERM, ai_broker_issue_token(broker, 3000ULL, 60ULL,
                                                    AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY), "*", 1U, &tok));

    /* Valid scoped mutating token */
    E2E_ASSERT_EQ_INT(0, ai_broker_issue_token(broker, 3000ULL, 60ULL,
                                               AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY),
                                               "org.zefite.cap", 2U, &tok));

    ai_action_request_t req;
    memset(&req, 0, sizeof(req));
    req.action = AI_ACT_INSTALL_CAPABILITY;
    req.token_id = tok.token_id;
    req.current_epoch = 3010ULL;
    kstrlcpy(req.target_id, "org.zefite.cap", sizeof(req.target_id));

    ai_action_response_t resp;
    /* Missing confirmation / preview ack -> -EACCES */
    req.user_confirmed = false;
    req.has_preview_ack = true;
    E2E_ASSERT_EQ_INT(-EACCES, ai_broker_execute(broker, &tok, &req, store, &settings, &resp));

    req.user_confirmed = true;
    req.has_preview_ack = false;
    E2E_ASSERT_EQ_INT(-EACCES, ai_broker_execute(broker, &tok, &req, store, &settings, &resp));

    /* Forged HMAC -> -EPERM */
    ai_scoped_token_t forged = tok;
    forged.auth_hmac[0] ^= 0x01U;
    req.user_confirmed = true;
    req.has_preview_ack = true;
    E2E_ASSERT_EQ_INT(-EPERM, ai_broker_execute(broker, &forged, &req, store, &settings, &resp));

    /* Expired token at expires_epoch + 1 (3061) -> -ETIMEDOUT */
    req.current_epoch = 3061ULL;
    E2E_ASSERT_EQ_INT(-ETIMEDOUT, ai_broker_execute(broker, &tok, &req, store, &settings, &resp));

    /* Valid confirmed execution within TTL -> EOK */
    req.current_epoch = 3060ULL;
    E2E_ASSERT_EQ_INT(0, ai_broker_execute(broker, &tok, &req, store, &settings, &resp));
    E2E_ASSERT(resp.allowed == true);

    free(store);
    free(broker);
}

/* --------------------------------------------------------------------------
 * U14-AIB-04: AI Broker Budget Exhaustion, Revocation & Disabled State
 * -------------------------------------------------------------------------- */
static void test_u14_aib_04_budget_revoke_disable(void) {
    uint8_t key[32];
    memset(key, 0x89, sizeof(key));

    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(broker != NULL && store != NULL);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));
    settings_app_t settings;
    E2E_ASSERT_EQ_INT(0, settings_init(&settings));
    E2E_ASSERT_EQ_INT(0, ai_broker_init(broker, key, true));

    ai_scoped_token_t tok1, tok2;
    E2E_ASSERT_EQ_INT(0, ai_broker_issue_token(broker, 4000ULL, 120ULL,
                                               AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 2U, &tok1));

    ai_action_request_t req = {
        .action = AI_ACT_QUERY_STATUS,
        .token_id = tok1.token_id,
        .current_epoch = 4005ULL
    };
    ai_action_response_t resp;
    E2E_ASSERT_EQ_INT(0, ai_broker_execute(broker, &tok1, &req, store, &settings, &resp));
    E2E_ASSERT_EQ_INT(0, ai_broker_revoke_token(broker, tok1.token_id));
    E2E_ASSERT_EQ_INT(-EACCES, ai_broker_execute(broker, &tok1, &req, store, &settings, &resp));

    /* Single-use token exhaustion */
    E2E_ASSERT_EQ_INT(0, ai_broker_issue_token(broker, 4010ULL, 120ULL,
                                               AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1U, &tok2));
    req.token_id = tok2.token_id;
    req.current_epoch = 4015ULL;
    E2E_ASSERT_EQ_INT(0, ai_broker_execute(broker, &tok2, &req, store, &settings, &resp));
    E2E_ASSERT_EQ_INT(-EACCES, ai_broker_execute(broker, &tok2, &req, store, &settings, &resp));

    /* Disabled broker denies issuance and execution */
    E2E_ASSERT_EQ_INT(0, ai_broker_set_enabled(broker, false));
    ai_scoped_token_t tok3;
    E2E_ASSERT_EQ_INT(-EACCES, ai_broker_issue_token(broker, 4020ULL, 60ULL,
                                                     AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1U, &tok3));
    E2E_ASSERT_EQ_INT(4, broker->audit_count);

    free(store);
    free(broker);
}

/* --------------------------------------------------------------------------
 * U14-PKG-01: Ed25519 Signature Tamper, Payload Tamper & Crash-Recovery Rollback
 * -------------------------------------------------------------------------- */
static void test_u14_pkg_01_sig_and_txn_recovery(void) {
    uint8_t seed[ED25519_SEED_SIZE];
    uint8_t pk[ED25519_PUBLIC_KEY_SIZE];
    e2e_gen_test_keypair(0xB3U, seed, pk);

    pkg_trust_store_t trust;
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_init(&trust));
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_add_key(&trust, "org.zefite.official", "pkg-k1",
                                                 PKG_KEY_ROLE_ROOT, pk,
                                                 1700000000ULL, 1800000000ULL));

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(store != NULL);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    static const uint8_t v1_bin[] = "SVC_V1";
    static const uint8_t v2_bin[] = "SVC_V2_UPGRADED";
    uint8_t v2_mutable[sizeof(v2_bin) - 1U];
    memcpy(v2_mutable, v2_bin, sizeof(v2_mutable));

    pkg_archive_bundle_t b_v1, b_v2;
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_v1, "org.zefite.svc", "Sample Service",
                                                 "org.zefite.official", CAP_PACK_OPTIONAL, 1, 4096,
                                                 "/usr/bin/svc", v1_bin, sizeof(v1_bin) - 1U,
                                                 NULL, NULL, 0, seed, pk, "pkg-k1", 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_v2, "org.zefite.svc", "Sample Service",
                                                 "org.zefite.official", CAP_PACK_OPTIONAL, 2, 8192,
                                                 "/usr/bin/svc", v2_bin, sizeof(v2_bin) - 1U,
                                                 NULL, NULL, 0, seed, pk, "pkg-k1", 1750000000ULL));

    /* 1. Tampered Ed25519 signature rejected (-EACCES) */
    pkg_archive_bundle_t bad_sig = b_v2;
    bad_sig.manifest.signature.signature[0] ^= 0x01U;
    E2E_ASSERT_EQ_INT(-EACCES, pkg_sig_verify_manifest(&trust, &bad_sig.manifest, 1750000100ULL, NULL));

    /* 2. Tampered file payload rejected (-EILSEQ) */
    v2_mutable[0] ^= 0xFFU;
    E2E_ASSERT_EQ_INT(-EILSEQ, pkg_sig_verify_file_payload(&b_v2.manifest.files[0],
                                                           v2_mutable, sizeof(v2_mutable)));

    /* 3. Install v1 cleanly */
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_v1.manifest));
    pkg_txn_options_t iopts = {
        .current_epoch = 1750000100ULL,
        .fault_point = PKG_FAULT_NONE,
        .auto_recover_on_failure = true
    };
    pkg_txn_result_t res;
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.svc",
                                               NULL, &b_v1, 1, &iopts, &res));

    /* 4. Simulate mid-commit power loss on v2 upgrade without auto-recover, then boot-recover */
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_v2.manifest));
    cap_version_constraint_t v2_req;
    memset(&v2_req, 0, sizeof(v2_req));
    v2_req.has_min = true;
    app_contract_version_init(&v2_req.min_version, 2, 0, 0);
    pkg_txn_options_t fault_opts = {
        .current_epoch = 1750000200ULL,
        .fault_point = PKG_FAULT_MID_COMMIT,
        .auto_recover_on_failure = false
    };
    E2E_ASSERT_EQ_INT(-EIO, pkg_txn_apply_install(store, &trust, "org.zefite.svc",
                                                  &v2_req, &b_v2, 1, &fault_opts, &res));
    E2E_ASSERT_EQ_INT(PKG_TXN_COMMITTING, store->journal.state);

    pkg_txn_result_t rec_res;
    E2E_ASSERT_EQ_INT(0, pkg_txn_recover_on_boot(store, &rec_res));
    E2E_ASSERT(rec_res.rolled_back == true);
    E2E_ASSERT_EQ_INT(0, pkg_txn_verify_consistency(store));

    const pkg_txn_file_slot_t *live = pkg_txn_find_live_file(store, "/usr/bin/svc");
    E2E_ASSERT(live != NULL);
    E2E_ASSERT_EQ_U64(sizeof(v1_bin) - 1U, live->size);
    E2E_ASSERT(memcmp(live->data, v1_bin, sizeof(v1_bin) - 1U) == 0);

    free(store);
}

/* --------------------------------------------------------------------------
 * U14-SBX-01: Capability Sandbox Traversal, Escape, Attenuation & Sealing
 * -------------------------------------------------------------------------- */
static void test_u14_sbx_01_sandbox_isolation(void) {
    cap_manifest_t m;
    E2E_ASSERT_EQ_INT(0, cap_manifest_init_defaults(&m, "org.zefite.app.sbx",
                                                    "Sandbox Test", "org.zefite.official"));
    m.permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_DEVICE;
    m.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    kstrlcpy(m.permissions.fs_read_paths, "/etc/app", sizeof(m.permissions.fs_read_paths));
    kstrlcpy(m.permissions.fs_write_paths, "/var/app", sizeof(m.permissions.fs_write_paths));

    app_sandbox_ctx_t *sb = (app_sandbox_ctx_t *)calloc(1, sizeof(app_sandbox_ctx_t));
    E2E_ASSERT(sb != NULL);
    E2E_ASSERT_EQ_INT(0, app_sandbox_create(sb, 1U, &m));

    handle_t h_cfg = (handle_t)-1;
    E2E_ASSERT_EQ_INT(0, app_sandbox_broker_fs(sb, "/etc/app/cfg", CAP_RIGHT_READ, &h_cfg));
    E2E_ASSERT(h_cfg >= 0);

    uint32_t escapes_before = sb->escape_attempt_count;
    E2E_ASSERT_EQ_INT(-EPERM, app_sandbox_broker_fs(sb, "/etc/app/../secret", CAP_RIGHT_READ, NULL));
    E2E_ASSERT(sb->escape_attempt_count > escapes_before);

    E2E_ASSERT_EQ_INT(-EACCES, app_sandbox_broker_fs(sb, "/etc/shadow", CAP_RIGHT_READ, NULL));

    escapes_before = sb->escape_attempt_count;
    E2E_ASSERT_EQ_INT(-EPERM, app_sandbox_broker_raw_kernel_addr(sb, 0xFFFF880000000000ULL));
    E2E_ASSERT(sb->escape_attempt_count > escapes_before);

    E2E_ASSERT_EQ_INT(-EACCES, app_sandbox_broker_network(sb, "10.0.0.1:80", CAP_RIGHT_READ, NULL));

    handle_t h_out = (handle_t)-1;
    E2E_ASSERT_EQ_INT(0, app_sandbox_grant_explicit(sb, APP_SANDBOX_FS, "/srv/explicit_data",
                                                    CAP_RIGHT_READ | CAP_RIGHT_WRITE, &h_out));
    E2E_ASSERT_EQ_INT(0, app_sandbox_broker_fs(sb, "/srv/explicit_data", CAP_RIGHT_WRITE, NULL));
    E2E_ASSERT_EQ_INT(0, app_sandbox_attenuate(sb, h_out, CAP_RIGHT_WRITE));
    E2E_ASSERT_EQ_INT(-EACCES, app_sandbox_broker_fs(sb, "/srv/explicit_data", CAP_RIGHT_WRITE, NULL));
    E2E_ASSERT_EQ_INT(0, app_sandbox_broker_fs(sb, "/srv/explicit_data", CAP_RIGHT_READ, NULL));

    E2E_ASSERT_EQ_INT(0, app_sandbox_revoke(sb, h_out));
    E2E_ASSERT_EQ_INT(-EACCES, app_sandbox_broker_fs(sb, "/srv/explicit_data", CAP_RIGHT_READ, NULL));

    E2E_ASSERT_EQ_INT(0, app_sandbox_seal(sb));
    E2E_ASSERT_EQ_INT(-EPERM, app_sandbox_grant_explicit(sb, APP_SANDBOX_FS, "/etc/app/extra",
                                                         CAP_RIGHT_READ, NULL));

    E2E_ASSERT_EQ_INT(0, app_sandbox_destroy(sb));
    free(sb);
}

/* --------------------------------------------------------------------------
 * U14-ACC-01: Separate Size Accounting & Budget Ceilings
 * -------------------------------------------------------------------------- */
static void test_u14_acc_01_size_budgets(void) {
    uint8_t seed[ED25519_SEED_SIZE];
    uint8_t pk[ED25519_PUBLIC_KEY_SIZE];
    e2e_gen_test_keypair(0xC4U, seed, pk);

    pkg_trust_store_t trust;
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_init(&trust));
    E2E_ASSERT_EQ_INT(0, pkg_trust_store_add_key(&trust, "org.zefite.official", "acc-k1",
                                                 PKG_KEY_ROLE_ROOT, pk,
                                                 1700000000ULL, 1800000000ULL));

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    E2E_ASSERT(store != NULL);
    E2E_ASSERT_EQ_INT(0, pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os));

    static const uint8_t payload[] = "ACC_STUB";
    pkg_archive_bundle_t b_base, b_ai, b_drv, b_huge;
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_base, "org.zefite.gp.core", "GP Core",
                                                 "org.zefite.official", CAP_PACK_BASE, 1,
                                                 512ULL * 1024ULL * 1024ULL,
                                                 "/sbin/core", payload, sizeof(payload) - 1U,
                                                 NULL, NULL, 0, seed, pk, "acc-k1", 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_ai, "org.zefite.ai.platform", "AI Pack",
                                                 "org.zefite.official", CAP_PACK_AI_PLATFORM, 1,
                                                 1073741824ULL, /* 1 GiB <= 2 GiB */
                                                 "/opt/ai/bin", payload, sizeof(payload) - 1U,
                                                 NULL, NULL, 0, seed, pk, "acc-k1", 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_drv, "org.zefite.driver.ext", "Driver Extension Pack",
                                                 "org.zefite.official", CAP_PACK_DRIVER_EXT, 1,
                                                 3221225472ULL, /* 3 GiB optional driver pack */
                                                 "/opt/drv/bin", payload, sizeof(payload) - 1U,
                                                 NULL, NULL, 0, seed, pk, "acc-k1", 1750000000ULL));
    E2E_ASSERT_EQ_INT(0, e2e_build_signed_bundle(&b_huge, "org.zefite.gp.huge", "Oversized Base",
                                                 "org.zefite.official", CAP_PACK_BASE, 1,
                                                 31000000000ULL, /* > 30 GB ceiling */
                                                 "/sbin/huge", payload, sizeof(payload) - 1U,
                                                 NULL, NULL, 0, seed, pk, "acc-k1", 1750000000ULL));

    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_base.manifest));
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_ai.manifest));
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_drv.manifest));
    E2E_ASSERT_EQ_INT(0, pkg_resolver_add_candidate(&store->universe, &b_huge.manifest));

    pkg_txn_options_t iopts = { .current_epoch = 1750000100ULL, .auto_recover_on_failure = true };
    pkg_txn_result_t res;
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.gp.core",
                                               NULL, &b_base, 1, &iopts, &res));

    image_manifest_info_t img_info;
    memset(&img_info, 0, sizeof(img_info));
    img_info.image_size_bytes = 33554432ULL; /* 32 MiB */
    img_info.kernel_size_bytes = 12272304U;

    pkg_footprint_report_t fp1;
    E2E_ASSERT_EQ_INT(0, pkg_accounting_measure(store, NULL, &img_info, &fp1));
    E2E_ASSERT(fp1.within_gp_30gb_ceiling == true);
    E2E_ASSERT_EQ_INT(0, pkg_accounting_verify_clean_gp_budget(&fp1, 0));
    uint64_t clean_gp_before = fp1.gp_clean_installed_total_bytes;

    /* Adding optional AI and Driver Extension packs must NOT inflate gp_clean_installed_total_bytes */
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.ai.platform",
                                               NULL, &b_ai, 1, &iopts, &res));
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.driver.ext",
                                               NULL, &b_drv, 1, &iopts, &res));

    pkg_footprint_report_t fp2;
    E2E_ASSERT_EQ_INT(0, pkg_accounting_measure(store, NULL, &img_info, &fp2));
    E2E_ASSERT_EQ_U64(1073741824ULL, fp2.ai_platform_pack_bytes);
    E2E_ASSERT(fp2.ai_platform_pack_bytes <= PKG_ACCOUNTING_AI_PACK_TARGET_BYTES);
    E2E_ASSERT_EQ_U64(3221225472ULL, fp2.driver_ext_pack_bytes);
    E2E_ASSERT_EQ_U64(clean_gp_before, fp2.gp_clean_installed_total_bytes);

    /* Over-budget base package triggers ceiling violation */
    E2E_ASSERT_EQ_INT(0, pkg_txn_apply_install(store, &trust, "org.zefite.gp.huge",
                                               NULL, &b_huge, 1, &iopts, &res));
    pkg_footprint_report_t fp3;
    E2E_ASSERT_EQ_INT(0, pkg_accounting_measure(store, NULL, &img_info, &fp3));
    E2E_ASSERT(fp3.within_gp_30gb_ceiling == false);
    E2E_ASSERT_EQ_INT(-ENOSPC, pkg_accounting_verify_clean_gp_budget(&fp3, 0));

    free(store);
}

/* --------------------------------------------------------------------------
 * U14-STO-01: Read-Only Storage Stack (vblk -> part -> ext2/VFS) & SHA-256 Invariance
 * -------------------------------------------------------------------------- */
static void test_u14_sto_01_readonly_storage_stack(void) {
    e2e_reset_part_env();

    uint8_t *disk = NULL;
    size_t disk_bytes = 0;
    image_manifest_info_t info;
    E2E_ASSERT_EQ_INT(0, e2e_create_disposable_disk(IMAGE_DEFAULT_SECTORS, true, &disk, &disk_bytes, &info));

    uint8_t pre_hash[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(disk, disk_bytes, pre_hash);

    vblk_device_t vdev;
    E2E_ASSERT_EQ_INT(0, vblk_device_create(&vdev, "vblk0", disk, disk_bytes,
                                            IMAGE_DEFAULT_SECTOR_SIZE, DEV_FLAG_READONLY));

    uint8_t sector[512];
    memset(sector, 0x5A, sizeof(sector));
    size_t written = 0;
    E2E_ASSERT_EQ_INT(-EROFS, device_write(&vdev.base, 0, sector, sizeof(sector), &written));

    size_t nparts = 0;
    E2E_ASSERT_EQ_INT(0, mbr_probe_partitions(&vdev.base, &nparts));
    E2E_ASSERT(nparts >= 1U);

    device_t *part_dev = device_lookup_by_name("vblk01");
    E2E_ASSERT(part_dev != NULL);
    E2E_ASSERT((part_dev->flags & DEV_FLAG_READONLY) != 0U);
    E2E_ASSERT_EQ_INT(-EROFS, device_write(part_dev, 0, sector, sizeof(sector), &written));

    /* VFS mount auto-forces VFS_MNT_RDONLY on read-only backing partition */
    E2E_ASSERT_EQ_INT(0, vfs_mount("vblk01", "/", "ext2", 0));

    vfs_file_t *f = NULL;
    E2E_ASSERT_EQ_INT(-EROFS, vfs_open("/ro_fail.txt", VFS_O_CREAT | VFS_O_WRONLY, 0644, &f));
    E2E_ASSERT(f == NULL);
    E2E_ASSERT_EQ_INT(-EROFS, vfs_mkdir("/ro_dir", 0755));
    E2E_ASSERT_EQ_INT(-EROFS, vfs_remount("/", 0));

    E2E_ASSERT_EQ_INT(0, vfs_unmount("/"));

    uint8_t post_hash[SHA256_DIGEST_SIZE];
    e2e_sha256_bytes(disk, disk_bytes, post_hash);
    E2E_ASSERT(memcmp(pre_hash, post_hash, SHA256_DIGEST_SIZE) == 0);

    free(disk);
    e2e_reset_part_env();
}

/* --------------------------------------------------------------------------
 * U14-NET-01: VirtIO-Net TX Queue Capture & Link-Down Enforcement
 * -------------------------------------------------------------------------- */
static void test_u14_net_01_virtio_tx_capture(void) {
    virtio_net_device_t *vnic = (virtio_net_device_t *)calloc(1, sizeof(virtio_net_device_t));
    E2E_ASSERT(vnic != NULL);

    net_mac_addr_t mac = { .addr = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
    E2E_ASSERT_EQ_INT(0, virtio_net_init(vnic, &mac));
    E2E_ASSERT_EQ_U64(0ULL, virtio_net_get_tx_pending(vnic));

    uint8_t frame[64];
    memset(frame, 0, sizeof(frame));
    for (size_t i = 0; i < 6; i++) frame[i] = 0xFFU;
    memcpy(frame + 6, mac.addr, 6);
    frame[12] = 0x08;
    frame[13] = 0x00;
    memcpy(frame + 14, "ZEFITE_E2E_FRAME_PAYLOAD", 24);

    E2E_ASSERT_EQ_INT(0, virtio_net_transmit(&vnic->base, frame, sizeof(frame)));
    E2E_ASSERT_EQ_U64(1ULL, virtio_net_get_tx_pending(vnic));

    uint8_t popped[128];
    size_t actual_len = 0;
    E2E_ASSERT_EQ_INT(0, virtio_net_pop_tx_packet(vnic, popped, sizeof(popped), &actual_len));
    E2E_ASSERT_EQ_U64(sizeof(frame), actual_len);
    E2E_ASSERT(memcmp(popped, frame, sizeof(frame)) == 0);
    E2E_ASSERT_EQ_U64(0ULL, virtio_net_get_tx_pending(vnic));

    /* Link down must reject transmit and queue 0 packets */
    E2E_ASSERT_EQ_INT(0, virtio_net_set_link_state(&vnic->base, false));
    E2E_ASSERT_EQ_INT(-ENETDOWN, virtio_net_transmit(&vnic->base, frame, sizeof(frame)));
    E2E_ASSERT_EQ_U64(0ULL, virtio_net_get_tx_pending(vnic));

    free(vnic);
}

/* --------------------------------------------------------------------------
 * U14-IMG-01: Deterministic Image Builder & Structural Tamper Detection
 * -------------------------------------------------------------------------- */
static void test_u14_img_01_image_builder_determinism(void) {
    uint8_t *disk_a = NULL;
    uint8_t *disk_b = NULL;
    size_t bytes_a = 0;
    size_t bytes_b = 0;
    image_manifest_info_t info_a, info_b, verify_info;

    E2E_ASSERT_EQ_INT(0, e2e_create_disposable_disk(IMAGE_DEFAULT_SECTORS, true,
                                                    &disk_a, &bytes_a, &info_a));
    E2E_ASSERT_EQ_INT(0, e2e_create_disposable_disk(IMAGE_DEFAULT_SECTORS, true,
                                                    &disk_b, &bytes_b, &info_b));

    E2E_ASSERT_EQ_U64(bytes_a, bytes_b);
    E2E_ASSERT(info_a.is_deterministic == true);
    E2E_ASSERT(info_b.is_deterministic == true);
    E2E_ASSERT_STR_EQ(info_a.image_sha256, info_b.image_sha256);
    E2E_ASSERT(memcmp(disk_a, disk_b, bytes_a) == 0);
    E2E_ASSERT_EQ_INT(0, image_builder_verify(disk_a, bytes_a, &verify_info));

    /* Tampering MBR boot signature byte must fail structural verification */
    disk_b[510] ^= 0xFFU;
    E2E_ASSERT(image_builder_verify(disk_b, bytes_b, &verify_info) != 0);

    free(disk_a);
    free(disk_b);
}

int main(void) {
    e2e_init_kernel_env();

    E2E_RUN_TEST("U14-GP-01", test_u14_gp_01_clean_mode_and_settings);
    E2E_RUN_TEST("U14-GP-02", test_u14_gp_02_negative_mode_gates);
    E2E_RUN_TEST("U14-AIB-01", test_u14_aib_01_broker_happy_path);
    E2E_RUN_TEST("U14-AIB-02", test_u14_aib_02_metachar_and_unknown_op);
    E2E_RUN_TEST("U14-AIB-03", test_u14_aib_03_ttl_hmac_wildcard_confirm);
    E2E_RUN_TEST("U14-AIB-04", test_u14_aib_04_budget_revoke_disable);
    E2E_RUN_TEST("U14-PKG-01", test_u14_pkg_01_sig_and_txn_recovery);
    E2E_RUN_TEST("U14-SBX-01", test_u14_sbx_01_sandbox_isolation);
    E2E_RUN_TEST("U14-ACC-01", test_u14_acc_01_size_budgets);
    E2E_RUN_TEST("U14-STO-01", test_u14_sto_01_readonly_storage_stack);
    E2E_RUN_TEST("U14-NET-01", test_u14_net_01_virtio_tx_capture);
    E2E_RUN_TEST("U14-IMG-01", test_u14_img_01_image_builder_determinism);

    return e2e_suite_summary("e2e_tests_u14_foundation");
}
