#include "ai_test_harness.h"

static ai_tool_desc_t make_audit_tool(const char *id, ai_risk_tier_t tier, bool req_confirm) {
    ai_tool_desc_t t;
    memset(&t, 0, sizeof(t));
    t.active = true;
    t.allowlisted = true;
    t.zab_magic = AI_TOOL_ZAB_MAGIC;
    t.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    kstrlcpy(t.tool_id, id, sizeof(t.tool_id));
    t.risk_tier = tier;
    t.requires_confirmation = req_confirm;
    return t;
}

static ai_tool_proposal_t make_audit_prop(const char *tool_id, const char *target_id,
                                          const char *arg_k, const char *arg_v) {
    ai_tool_proposal_t p;
    memset(&p, 0, sizeof(p));
    p.zab_magic = AI_TOOL_ZAB_MAGIC;
    p.schema_major = AI_TOOL_SCHEMA_VERSION_MAJOR;
    p.source_zone = AI_TRUST_USER_CONFIRMED;
    kstrlcpy(p.tool_id, tool_id, sizeof(p.tool_id));
    kstrlcpy(p.target_id, target_id, sizeof(p.target_id));
    if (arg_k && arg_v) {
        p.arg_count = 1;
        kstrlcpy(p.args[0].name, arg_k, sizeof(p.args[0].name));
        kstrlcpy(p.args[0].value, arg_v, sizeof(p.args[0].value));
    }
    return p;
}

static void test_preview_consent_toctou_and_revocation(void) {
    printf("[test_ai_audit] Running test_preview_consent_toctou_and_revocation...\n");

    ai_audit_ctx_t *ctx = (ai_audit_ctx_t *)calloc(1, sizeof(ai_audit_ctx_t));
    assert(ctx != NULL);
    assert(ai_audit_init(ctx) == 0);

    ai_tool_desc_t install_tool = make_audit_tool("zab.cap.install", AI_RISK_SYSTEM_CHANGE, true);
    ai_tool_desc_t remove_tool = make_audit_tool("zab.cap.remove", AI_RISK_HIGH_IMPACT, true);
    ai_tool_proposal_t prop = make_audit_prop("zab.cap.install", "org.zefite.notes",
                                              "channel", "stable");

    /* Executing SYSTEM_CHANGE or HIGH_IMPACT without consent fails and logs denial */
    assert(ai_audit_verify_consent_and_consume(ctx, 0, 0, UID_ROOT, 1, &install_tool,
                                               &prop, 1000, "no consent") == -EACCES);
    ai_tool_proposal_t rprop = make_audit_prop("zab.cap.remove", "org.zefite.notes", NULL, NULL);
    assert(ai_audit_verify_consent_and_consume(ctx, 0, 0, UID_ROOT, 1, &remove_tool,
                                               &rprop, 1001, "no consent") == -EACCES);

    /* Create dry-run preview */
    ai_dry_run_preview_t pv;
    assert(ai_audit_create_preview(ctx, UID_ROOT, &install_tool, &prop,
                                   1000, 60, true, "Install notes pack", &pv) == 0);
    assert(pv.requires_explicit_consent == true);
    assert(pv.reversible == true);

    /* Deterministic digest check across identical preview */
    ai_dry_run_preview_t pv2;
    assert(ai_audit_create_preview(ctx, UID_ROOT, &install_tool, &prop,
                                   1000, 60, true, "Install notes pack", &pv2) == 0);
    assert(memcmp(pv.preview_sha256, pv2.preview_sha256, SHA256_DIGEST_SIZE) == 0);

    /* Record consent */
    ai_consent_record_t consent;
    assert(ai_audit_record_consent(ctx, pv.preview_id, UID_USER, 1005, &consent) == -EPERM);
    assert(ai_audit_record_consent(ctx, pv.preview_id, UID_ROOT, 1005, &consent) == 0);

    /* TOCTOU tampering of target_id or parameter fails digest binding */
    ai_tool_proposal_t tampered = prop;
    kstrlcpy(tampered.target_id, "org.zefite.terminal", sizeof(tampered.target_id));
    assert(ai_audit_verify_consent_and_consume(ctx, pv.preview_id, consent.consent_id,
                                               UID_ROOT, 1, &install_tool, &tampered,
                                               1010, "tampered") == -EPERM);

    tampered = prop;
    kstrlcpy(tampered.args[0].value, "nightly", sizeof(tampered.args[0].value));
    assert(ai_audit_verify_consent_and_consume(ctx, pv.preview_id, consent.consent_id,
                                               UID_ROOT, 1, &install_tool, &tampered,
                                               1010, "tampered param") == -EPERM);

    /* Cross-UID consent consumption rejected */
    assert(ai_audit_verify_consent_and_consume(ctx, pv.preview_id, consent.consent_id,
                                               UID_USER, 1, &install_tool, &prop,
                                               1010, "cross uid") == -EPERM);

    /* Valid consent + matching preview digest succeeds once, replay blocked */
    assert(ai_audit_verify_consent_and_consume(ctx, pv.preview_id, consent.consent_id,
                                               UID_ROOT, 1, &install_tool, &prop,
                                               1010, "installed notes") == 0);
    assert(ai_audit_verify_consent_and_consume(ctx, pv.preview_id, consent.consent_id,
                                               UID_ROOT, 1, &install_tool, &prop,
                                               1011, "replay") == -EACCES);

    /* Consent revocation blocks execution and denies non-owner non-root revocation */
    ai_consent_record_t c2;
    assert(ai_audit_record_consent(ctx, pv2.preview_id, UID_ROOT, 1015, &c2) == 0);
    assert(ai_audit_revoke_consent(ctx, c2.consent_id, UID_USER, 1016) == -EPERM);
    assert(ai_audit_revoke_consent(ctx, c2.consent_id, UID_ROOT, 1017) == 0);
    assert(ai_audit_verify_consent_and_consume(ctx, pv2.preview_id, c2.consent_id,
                                               UID_ROOT, 1, &install_tool, &prop,
                                               1018, "after revoke") == -EACCES);

    /* Expired preview cannot record consent */
    assert(ai_audit_record_consent(ctx, pv2.preview_id, UID_ROOT, 1200, &c2) == -ETIMEDOUT);

    free(ctx);
}

static void test_secret_redaction_and_ring_queries(void) {
    printf("[test_ai_audit] Running test_secret_redaction_and_ring_queries...\n");

    char buf[256];
    const char *raw =
        "api_key=MY_SECRET_KEY, apikey=AK999, token=tok_999, secret=s3cr3t, "
        "password=hunter2, passwd=pw_xyz, Authorization: Bearer eyJabc.def.ghi, "
        "X-API-Key: header_key_123, sk-testsecret123456, pk-pub123, zfsec_vault999\r\nFAKE";

    assert(ai_audit_redact_secrets(raw, buf, sizeof(buf)) == 0);
    assert(strstr(buf, "MY_SECRET_KEY") == NULL);
    assert(strstr(buf, "AK999") == NULL);
    assert(strstr(buf, "tok_999") == NULL);
    assert(strstr(buf, "s3cr3t") == NULL);
    assert(strstr(buf, "hunter2") == NULL);
    assert(strstr(buf, "pw_xyz") == NULL);
    assert(strstr(buf, "eyJabc.def.ghi") == NULL);
    assert(strstr(buf, "header_key_123") == NULL);
    assert(strstr(buf, "testsecret123456") == NULL);
    assert(strstr(buf, "pub123") == NULL);
    assert(strstr(buf, "vault999") == NULL);
    assert(strstr(buf, "[REDACTED]") != NULL);
    assert(strchr(buf, '\r') == NULL && strchr(buf, '\n') == NULL);

    /* Ring wrap-around at > 64 entries preserves monotonic seq and redacts logged summaries */
    ai_audit_ctx_t *ctx = (ai_audit_ctx_t *)calloc(1, sizeof(ai_audit_ctx_t));
    assert(ctx != NULL);
    assert(ai_audit_init(ctx) == 0);

    for (uint64_t i = 0; i < 80; i++) {
        assert(ai_audit_log_event(ctx,
                                  1000 + i,
                                  (i % 2 == 0) ? UID_USER : UID_ROOT,
                                  i + 1,
                                  0,
                                  AI_RISK_READ_ONLY,
                                  AI_AUDIT_EXECUTED,
                                  0,
                                  "zab.status.query",
                                  "*",
                                  "call with token=leak_me_123 and bearer secret_tok",
                                  NULL) == 0);
    }

    ai_audit_stats_t stats;
    assert(ai_audit_get_stats(ctx, &stats) == 0);
    assert(stats.ring_count == AI_AUDIT_RING_CAPACITY);
    assert(stats.next_seq == 81);
    assert(stats.executed_count == 80);

    ai_audit_record_t recs[AI_AUDIT_RING_CAPACITY];
    size_t count = 0;
    ai_audit_query_t q;
    memset(&q, 0, sizeof(q));
    q.filter_uid = true;
    q.caller_uid = UID_USER;
    assert(ai_audit_query_records(ctx, &q, recs, AI_AUDIT_RING_CAPACITY, &count) == 0);
    assert(count == 32);
    for (size_t i = 0; i < count; i++) {
        assert(recs[i].caller_uid == UID_USER);
        assert(recs[i].seq >= 17);
        assert(strstr(recs[i].summary, "leak_me_123") == NULL);
        assert(strstr(recs[i].summary, "secret_tok") == NULL);
        assert(strstr(recs[i].summary, "[REDACTED]") != NULL);
        if (i > 0) {
            assert(recs[i].seq > recs[i - 1].seq);
        }
    }

    free(ctx);
}

int main(void) {
    ai_test_init_env();
    test_preview_consent_toctou_and_revocation();
    test_secret_redaction_and_ring_queries();
    printf("[test_ai_audit] ALL TESTS PASSED (2/2 suites)\n");
    return 0;
}
