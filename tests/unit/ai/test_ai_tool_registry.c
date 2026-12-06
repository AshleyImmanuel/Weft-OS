#include "ai_test_harness.h"

static void make_proposal(ai_tool_proposal_t *p,
                          ai_trust_zone_t zone,
                          const char *tool_id,
                          const char *target_id) {
    memset(p, 0, sizeof(*p));
    p->zab_magic = AI_TOOL_ZAB_MAGIC;
    p->schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    p->schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    p->source_zone = zone;
    kstrlcpy(p->tool_id, tool_id, sizeof(p->tool_id));
    kstrlcpy(p->target_id, target_id, sizeof(p->target_id));
}

static void test_zab_registration_and_schema_checks(void) {
    printf("[test_ai_tool_registry] Running test_zab_registration_and_schema_checks...\n");

    ai_tool_registry_t *reg = (ai_tool_registry_t *)calloc(1, sizeof(ai_tool_registry_t));
    assert(reg != NULL);
    assert(ai_tool_registry_init(reg) == 0);
    assert(ai_tool_registry_register_builtins(reg) == 0);
    assert(reg->tool_count == 5);

    ai_tool_desc_t found;
    assert(ai_tool_registry_find(reg, "zab.cap.install", &found) == 0);
    assert(found.risk_tier == AI_RISK_SYSTEM_CHANGE);
    assert(found.requires_confirmation == true);
    assert(found.requires_dry_run_preview == true);

    /* Invalid magic / schema version rejected with -EBADMSG */
    ai_tool_desc_t bad;
    memset(&bad, 0, sizeof(bad));
    bad.zab_magic = 0xDEADBEEFU;
    bad.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    bad.allowlisted = true;
    kstrlcpy(bad.tool_id, "zab.bad.magic", sizeof(bad.tool_id));
    bad.risk_tier = AI_RISK_READ_ONLY;
    bad.broker_action = AI_ACT_COUNT;
    assert(ai_tool_registry_register(reg, &bad) == -EBADMSG);

    bad.zab_magic = AI_TOOL_ZAB_MAGIC;
    bad.schema_major = 99;
    assert(ai_tool_registry_register(reg, &bad) == -EBADMSG);

    /* AI_RISK_DISALLOWED tool registration rejected */
    bad.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    bad.risk_tier = AI_RISK_DISALLOWED;
    kstrlcpy(bad.tool_id, "zab.shell.exec", sizeof(bad.tool_id));
    assert(ai_tool_registry_register(reg, &bad) == -EPERM);

    /* Extensible I11 tool with broker_action = AI_ACT_COUNT and typed params */
    ai_tool_desc_t search;
    memset(&search, 0, sizeof(search));
    search.zab_magic = AI_TOOL_ZAB_MAGIC;
    search.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    search.schema_minor = AI_TOOL_SCHEMA_VERSION_MINOR;
    search.allowlisted = true;
    kstrlcpy(search.tool_id, "zab.files.search", sizeof(search.tool_id));
    kstrlcpy(search.summary, "Bounded file search for future I11", sizeof(search.summary));
    search.risk_tier = AI_RISK_READ_ONLY;
    search.broker_action = AI_ACT_COUNT;
    search.param_count = 3;
    kstrlcpy(search.params[0].name, "root", AI_TOOL_PARAM_NAME_MAX);
    search.params[0].type = AI_PARAM_TYPE_PATH;
    search.params[0].required = true;
    search.params[0].max_len = 64;
    kstrlcpy(search.params[1].name, "max_results", AI_TOOL_PARAM_NAME_MAX);
    search.params[1].type = AI_PARAM_TYPE_UINT64;
    search.params[1].required = true;
    search.params[1].min_u64 = 1;
    search.params[1].max_u64 = 50;
    kstrlcpy(search.params[2].name, "case_sensitive", AI_TOOL_PARAM_NAME_MAX);
    search.params[2].type = AI_PARAM_TYPE_BOOL;
    search.params[2].required = false;
    search.params[2].max_len = 8;

    assert(ai_tool_registry_register(reg, &search) == 0);
    assert(ai_tool_registry_register(reg, &search) == -EEXIST);

    free(reg);
}

static void test_proposal_validation_and_type_separation(void) {
    printf("[test_ai_tool_registry] Running test_proposal_validation_and_type_separation...\n");

    ai_tool_registry_t *reg = (ai_tool_registry_t *)calloc(1, sizeof(ai_tool_registry_t));
    ai_policy_ctx_t policy;
    assert(reg != NULL);
    assert(ai_policy_init(&policy, true, true) == 0);
    assert(ai_tool_registry_init(reg) == 0);
    assert(ai_tool_registry_register_builtins(reg) == 0);

    /* Register typed custom tool */
    ai_tool_desc_t search;
    memset(&search, 0, sizeof(search));
    search.zab_magic = AI_TOOL_ZAB_MAGIC;
    search.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    search.allowlisted = true;
    kstrlcpy(search.tool_id, "zab.files.search", sizeof(search.tool_id));
    search.risk_tier = AI_RISK_READ_ONLY;
    search.broker_action = AI_ACT_COUNT;
    search.param_count = 3;
    kstrlcpy(search.params[0].name, "root", AI_TOOL_PARAM_NAME_MAX);
    search.params[0].type = AI_PARAM_TYPE_PATH;
    search.params[0].required = true;
    kstrlcpy(search.params[1].name, "limit", AI_TOOL_PARAM_NAME_MAX);
    search.params[1].type = AI_PARAM_TYPE_UINT64;
    search.params[1].required = true;
    search.params[1].min_u64 = 1;
    search.params[1].max_u64 = 20;
    kstrlcpy(search.params[2].name, "recursive", AI_TOOL_PARAM_NAME_MAX);
    search.params[2].type = AI_PARAM_TYPE_BOOL;
    search.params[2].required = false;
    assert(ai_tool_registry_register(reg, &search) == 0);

    ai_tool_proposal_t prop;
    ai_zab_validated_call_t call;
    ai_tool_desc_t out_tool;

    /* Bad magic / schema in proposal */
    make_proposal(&prop, AI_TRUST_LOCAL_ADAPTER, "zab.status.query", "*");
    prop.zab_magic = 0x12345678U;
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, &out_tool) == -EBADMSG);
    prop.zab_magic = AI_TOOL_ZAB_MAGIC;
    prop.schema_major = 2;
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, &out_tool) == -EBADMSG);

    /* Unregistered & non-allowlisted tools rejected */
    make_proposal(&prop, AI_TRUST_LOCAL_ADAPTER, "zab.unknown.tool", "*");
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, &out_tool) == -ENOENT);

    assert(ai_tool_registry_set_allowlisted(reg, "zab.settings.read", false) == 0);
    make_proposal(&prop, AI_TRUST_LOCAL_ADAPTER, "zab.settings.read", "*");
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, &out_tool) == -EACCES);

    /* Typed parameter validation: missing required, out-of-range uint64, bad bool, bad path, extra param */
    make_proposal(&prop, AI_TRUST_LOCAL_ADAPTER, "zab.files.search", "/home/user");
    prop.arg_count = 1;
    kstrlcpy(prop.args[0].name, "root", AI_TOOL_PARAM_NAME_MAX);
    kstrlcpy(prop.args[0].value, "/home/user/docs", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, NULL) == -EINVAL);

    /* Path without leading / or with .. rejected */
    prop.arg_count = 2;
    kstrlcpy(prop.args[1].name, "limit", AI_TOOL_PARAM_NAME_MAX);
    kstrlcpy(prop.args[1].value, "10", AI_TOOL_PARAM_VAL_MAX);
    kstrlcpy(prop.args[0].value, "relative/path", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, NULL) == -EINVAL);
    kstrlcpy(prop.args[0].value, "/home/user/../etc", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, NULL) == -EPERM);

    /* Out-of-range uint64 */
    kstrlcpy(prop.args[0].value, "/home/user/docs", AI_TOOL_PARAM_VAL_MAX);
    kstrlcpy(prop.args[1].value, "999", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, NULL) == -ERANGE);

    /* Invalid bool */
    kstrlcpy(prop.args[1].value, "10", AI_TOOL_PARAM_VAL_MAX);
    prop.arg_count = 3;
    kstrlcpy(prop.args[2].name, "recursive", AI_TOOL_PARAM_NAME_MAX);
    kstrlcpy(prop.args[2].value, "maybe", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, NULL) == -EINVAL);

    /* Valid typed call passes and seals binding_hmac */
    kstrlcpy(prop.args[2].value, "true", AI_TOOL_PARAM_VAL_MAX);
    assert(ai_tool_registry_validate_proposal(reg, &policy, &prop, &call, &out_tool) == 0);
    assert(call.validated == true);
    assert(ai_tool_registry_verify_validated_call(reg, &call) == 0);

    /* Forged or tampered validated call fails HMAC check */
    ai_zab_validated_call_t forged = call;
    forged.proposal.target_id[1] = 'x';
    assert(ai_tool_registry_verify_validated_call(reg, &forged) == -EPERM);
    memset(&forged, 0, sizeof(forged));
    forged.validated = true;
    assert(ai_tool_registry_verify_validated_call(reg, &forged) == -EBADMSG);

    /* Bridge rejects policy_authorized=false and extended broker_action=AI_ACT_COUNT */
    ai_tool_auth_ctx_t auth;
    memset(&auth, 0, sizeof(auth));
    auth.current_epoch = 1000;
    auth.policy_authorized = false;
    ai_action_request_t req;
    assert(ai_tool_registry_call_to_broker_request(reg, &policy, &call, &auth, &req) == -EACCES);
    auth.policy_authorized = true;
    assert(ai_tool_registry_call_to_broker_request(reg, &policy, &call, &auth, &req) == -EOPNOTSUPP);

    free(reg);
}

static void test_end_to_end_broker_execution(void) {
    printf("[test_ai_tool_registry] Running test_end_to_end_broker_execution...\n");

    uint8_t key[32];
    for (size_t i = 0; i < 32; i++) key[i] = (uint8_t)(0x21 + i);

    ai_tool_registry_t *reg = (ai_tool_registry_t *)calloc(1, sizeof(ai_tool_registry_t));
    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    settings_app_t settings;
    ai_policy_ctx_t policy;
    assert(reg && broker && store);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(settings_init(&settings) == 0);
    settings_set_ai_platform(&settings, true);

    assert(ai_policy_init(&policy, true, true) == 0);
    assert(ai_tool_registry_init(reg) == 0);
    assert(ai_tool_registry_register_builtins(reg) == 0);
    assert(ai_broker_init(broker, key, true) == 0);

    /* Query status through ZAB -> ai_broker */
    ai_scoped_token_t rtok;
    assert(ai_broker_issue_token(broker, 1000, 60,
                                 AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 2, &rtok) == 0);

    ai_tool_proposal_t qprop;
    make_proposal(&qprop, AI_TRUST_LOCAL_ADAPTER, "zab.status.query", "*");
    ai_tool_auth_ctx_t auth;
    memset(&auth, 0, sizeof(auth));
    auth.token_id = rtok.token_id;
    auth.current_epoch = 1010;
    auth.policy_authorized = true;

    ai_action_response_t resp;
    assert(ai_tool_registry_execute_via_broker(reg, &policy, broker, &rtok,
                                               &qprop, &auth, store, &settings, &resp) == 0);
    assert(resp.allowed == true);

    /* Mutating ZAB tool requires explicit confirmation + preview ack */
    ai_scoped_token_t mtok;
    assert(ai_broker_issue_token(broker, 1000, 120,
                                 AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY),
                                 "org.zefite.notes", 1, &mtok) == 0);
    ai_tool_proposal_t iprop;
    make_proposal(&iprop, AI_TRUST_USER_CONFIRMED, "zab.cap.install", "org.zefite.notes");
    iprop.arg_count = 1;
    kstrlcpy(iprop.args[0].name, "channel", AI_TOOL_PARAM_NAME_MAX);
    kstrlcpy(iprop.args[0].value, "stable", AI_TOOL_PARAM_VAL_MAX);

    auth.token_id = mtok.token_id;
    auth.user_confirmed = false;
    auth.has_preview_ack = true;
    assert(ai_tool_registry_execute_via_broker(reg, &policy, broker, &mtok,
                                               &iprop, &auth, store, &settings, &resp) == -EACCES);

    auth.user_confirmed = true;
    assert(ai_tool_registry_execute_via_broker(reg, &policy, broker, &mtok,
                                               &iprop, &auth, store, &settings, &resp) == 0);
    assert(resp.allowed == true);

    free(store);
    free(broker);
    free(reg);
}

int main(void) {
    ai_test_init_env();
    test_zab_registration_and_schema_checks();
    test_proposal_validation_and_type_separation();
    test_end_to_end_broker_execution();
    printf("[test_ai_tool_registry] ALL TESTS PASSED (3/3 suites)\n");
    return 0;
}
