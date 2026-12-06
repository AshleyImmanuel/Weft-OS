#include "ai_test_harness.h"

static ai_tool_desc_t make_tool_desc(const char *id, ai_risk_tier_t tier, bool allowlisted) {
    ai_tool_desc_t t;
    memset(&t, 0, sizeof(t));
    t.active = true;
    t.allowlisted = allowlisted;
    t.zab_magic = AI_TOOL_ZAB_MAGIC;
    t.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    kstrlcpy(t.tool_id, id, sizeof(t.tool_id));
    t.risk_tier = tier;
    t.broker_action = AI_ACT_QUERY_STATUS;
    return t;
}

static void test_uid_rights_and_wildcard_enforcement(void) {
    printf("[test_ai_perm_engine] Running test_uid_rights_and_wildcard_enforcement...\n");

    ai_perm_engine_t *eng = (ai_perm_engine_t *)calloc(1, sizeof(ai_perm_engine_t));
    assert(eng != NULL);
    assert(ai_perm_engine_init(eng) == 0);

    ai_perm_grant_t g;

    /* Unknown UID rejected */
    assert(ai_perm_grant_issue(eng, 9999, AI_RISK_READ_ONLY,
                               "zab.status.query", "*", 1000, 60, 2, &g) == -ENOENT);

    /* Standard UID_USER granted READ_ONLY and LOW_IMPACT, denied SYSTEM_CHANGE / HIGH_IMPACT */
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_READ_ONLY,
                               "zab.status.query", "*", 1000, 60, 2, &g) == 0);
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_LOW_IMPACT,
                               "zab.cap.preview", "org.zefite.notes", 1000, 60, 2, &g) == 0);
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "org.zefite.notes", 1000, 60, 1, &g) == -EPERM);
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_HIGH_IMPACT,
                               "zab.cap.remove", "org.zefite.notes", 1000, 60, 1, &g) == -EPERM);

    /* Wildcards *, ?, .. forbidden on >= AI_RISK_LOW_IMPACT */
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_LOW_IMPACT,
                               "zab.cap.preview", "*", 1000, 60, 2, &g) == -EPERM);
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "*", 1000, 60, 2, &g) == -EPERM);
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "/home/alice/file?.txt", 1000, 60, 2, &g) == -EPERM);
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_HIGH_IMPACT,
                               "zab.cap.remove", "/home/alice/../etc", 1000, 60, 1, &g) == -EPERM);

    /* AI_RISK_DISALLOWED rejected even for UID_ROOT */
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_DISALLOWED,
                               "zab.shell", "system", 1000, 60, 1, &g) == -EOPNOTSUPP);

    /* Segment-bounded path prefix matching prevents prefix confusion */
    assert(ai_perm_scope_matches("/home/alice/doc", "/home/alice/doc", AI_RISK_LOW_IMPACT) == true);
    assert(ai_perm_scope_matches("/home/alice/doc", "/home/alice/doc/readme.txt", AI_RISK_LOW_IMPACT) == true);
    assert(ai_perm_scope_matches("/home/alice/doc", "/home/alice/documents", AI_RISK_LOW_IMPACT) == false);
    assert(ai_perm_scope_matches("/home/alice/doc", "/home/alice/../etc/passwd", AI_RISK_LOW_IMPACT) == false);

    free(eng);
}

static void test_ttl_budget_cross_uid_and_token_binding(void) {
    printf("[test_ai_perm_engine] Running test_ttl_budget_cross_uid_and_token_binding...\n");

    uint8_t key[32];
    for (size_t i = 0; i < 32; i++) key[i] = (uint8_t)(0x77 + i);

    ai_perm_engine_t *eng = (ai_perm_engine_t *)calloc(1, sizeof(ai_perm_engine_t));
    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    assert(eng && broker);
    assert(ai_perm_engine_init(eng) == 0);
    assert(ai_broker_init(broker, key, true) == 0);

    ai_perm_grant_t g;

    /* TTL bounds [1, 300] and max_invocations > 0 */
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "org.zefite.notes", 1000, 0, 1, &g) == -EINVAL);
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "org.zefite.notes", 1000, 301, 1, &g) == -EINVAL);
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "org.zefite.notes", 1000, 60, 0, &g) == -EINVAL);

    /* Issue valid SYSTEM_CHANGE grant for UID_ROOT with TTL=300 and budget=2 */
    assert(ai_perm_grant_issue(eng, UID_ROOT, AI_RISK_SYSTEM_CHANGE,
                               "zab.cap.install", "org.zefite.notes", 1000, 300, 2, &g) == 0);

    /* Bind to ai_broker_t token */
    ai_scoped_token_t btok;
    assert(ai_perm_grant_bind_broker_token(eng, g.grant_id, broker, 1000,
                                           AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY), &btok) == 0);

    ai_tool_desc_t install_tool = make_tool_desc("zab.cap.install", AI_RISK_SYSTEM_CHANGE, true);
    ai_tool_desc_t remove_tool = make_tool_desc("zab.cap.remove", AI_RISK_HIGH_IMPACT, true);
    ai_perm_decision_t dec;

    /* Cross-UID replay rejected */
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_USER, &install_tool,
                                     "org.zefite.notes", 1010, &btok, &dec) == -EPERM);

    /* Higher risk tier tool rejected */
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &remove_tool,
                                     "org.zefite.notes", 1010, &btok, &dec) == -EPERM);

    /* Missing or forged broker token rejected via crypto_ct_equal */
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1010, NULL, &dec) == -EACCES);
    ai_scoped_token_t forged = btok;
    forged.auth_hmac[0] ^= 0x11U;
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1010, &forged, &dec) == -EPERM);

    /* Expired epoch rejected */
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1301, &btok, &dec) == -ETIMEDOUT);

    /* Preview check does not consume budget */
    assert(ai_perm_check_preview(eng, g.grant_id, UID_ROOT, &install_tool,
                                 "org.zefite.notes", 1050, &btok, &dec) == 0);
    assert(dec.remaining_invocations == 2);

    /* Consume budget 2 -> 1 -> 0 -> exhausted */
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1050, &btok, &dec) == 0);
    assert(dec.remaining_invocations == 1);
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1060, &btok, &dec) == 0);
    assert(dec.remaining_invocations == 0);
    assert(ai_perm_check_and_consume(eng, g.grant_id, UID_ROOT, &install_tool,
                                     "org.zefite.notes", 1070, &btok, &dec) == -EACCES);

    /* Revoke grant and UID revokes both engine grants and bound broker tokens */
    ai_perm_grant_t g2;
    ai_scoped_token_t btok2;
    assert(ai_perm_grant_issue(eng, UID_USER, AI_RISK_READ_ONLY,
                               "zab.status.query", "*", 2000, 120, 5, &g2) == 0);
    assert(ai_perm_grant_bind_broker_token(eng, g2.grant_id, broker, 2000,
                                           AI_ACT_BIT(AI_ACT_QUERY_STATUS), &btok2) == 0);
    assert(ai_perm_revoke_uid(eng, UID_USER, broker) == 0);
    ai_tool_desc_t qtool = make_tool_desc("zab.status.query", AI_RISK_READ_ONLY, true);
    assert(ai_perm_check_and_consume(eng, g2.grant_id, UID_USER, &qtool,
                                     "*", 2010, &btok2, &dec) == -EACCES);

    free(broker);
    free(eng);
}

int main(void) {
    ai_test_init_env();
    test_uid_rights_and_wildcard_enforcement();
    test_ttl_budget_cross_uid_and_token_binding();
    printf("[test_ai_perm_engine] ALL TESTS PASSED (2/2 suites)\n");
    return 0;
}
