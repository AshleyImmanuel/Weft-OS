#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/ai_broker.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static void test_ai_broker_schema_tokens_and_boundaries(void) {
    printf("[test_ai_broker] Running test_ai_broker_schema_tokens_and_boundaries...\n");

    uint8_t key[32];
    for (size_t i = 0; i < 32; i++) key[i] = (uint8_t)(0x42 + i);

    ai_broker_t *broker = (ai_broker_t *)calloc(1, sizeof(ai_broker_t));
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    settings_app_t settings;
    assert(broker && store);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);
    assert(settings_init(&settings) == 0);

    /* 1. Disabled AI platform denies token issuance and actions */
    assert(ai_broker_init(broker, key, false) == 0);
    ai_scoped_token_t tok;
    assert(ai_broker_issue_token(broker, 1000, 60,
                                 AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 2, &tok) == -EACCES);

    /* Enable AI platform */
    assert(ai_broker_set_enabled(broker, true) == 0);
    settings_set_ai_platform(&settings, true);

    /* Wildcard mutating scope & excessive TTL rejected */
    assert(ai_broker_issue_token(broker, 1000, 60,
                                 AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY), "*", 1, &tok) == -EPERM);
    assert(ai_broker_issue_token(broker, 1000, 999,
                                 AI_ACT_BIT(AI_ACT_QUERY_STATUS), "*", 1, &tok) == -EINVAL);

    /* 2. Issue short-lived read token (TTL=60s, max_uses=2) */
    assert(ai_broker_issue_token(broker, 1000, 60,
                                 AI_ACT_BIT(AI_ACT_QUERY_STATUS) | AI_ACT_BIT(AI_ACT_READ_SETTING),
                                 "*", 2, &tok) == 0);

    ai_action_request_t req;
    ai_action_response_t resp;
    memset(&req, 0, sizeof(req));
    req.action = AI_ACT_QUERY_STATUS;
    req.token_id = tok.token_id;
    req.current_epoch = 1010;
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == 0);
    assert(resp.allowed == true);

    /* Arbitrary / out-of-range shell opcode rejected & audited */
    req.action = (ai_action_kind_t)99;
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == -EOPNOTSUPP);
    assert(!resp.allowed);

    /* Shell injection metacharacters rejected & audited */
    req.action = AI_ACT_READ_SETTING;
    strncpy(req.target_id, "theme; /bin/sh", sizeof(req.target_id) - 1);
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == -EPERM);

    /* Action outside token bitmask denied */
    req.action = AI_ACT_INSTALL_CAPABILITY;
    strncpy(req.target_id, "org.zefite.notes", sizeof(req.target_id) - 1);
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == -EPERM);

    /* Expired token rejected */
    req.action = AI_ACT_READ_SETTING;
    req.target_id[0] = '\0';
    req.current_epoch = 1200;
    assert(ai_broker_execute(broker, &tok, &req, store, &settings, &resp) == -ETIMEDOUT);

    /* Forged HMAC rejected */
    req.current_epoch = 1020;
    ai_scoped_token_t forged = tok;
    forged.auth_hmac[0] ^= 0x5AU;
    assert(ai_broker_execute(broker, &forged, &req, store, &settings, &resp) == -EPERM);

    /* 3. Scoped install token requires exact target, confirmation, and preview ack */
    ai_scoped_token_t mut_tok;
    assert(ai_broker_issue_token(broker, 2000, 120,
                                 AI_ACT_BIT(AI_ACT_INSTALL_CAPABILITY),
                                 "org.zefite.notes", 2, &mut_tok) == 0);

    memset(&req, 0, sizeof(req));
    req.action = AI_ACT_INSTALL_CAPABILITY;
    req.token_id = mut_tok.token_id;
    req.current_epoch = 2010;
    strncpy(req.target_id, "org.zefite.notes", sizeof(req.target_id) - 1);
    assert(ai_broker_execute(broker, &mut_tok, &req, store, &settings, &resp) == -EACCES);

    /* Wrong target scope denied */
    req.user_confirmed = true;
    req.has_preview_ack = true;
    strncpy(req.target_id, "org.zefite.terminal", sizeof(req.target_id) - 1);
    assert(ai_broker_execute(broker, &mut_tok, &req, store, &settings, &resp) == -EPERM);

    /* Confirmed & previewed matching target succeeds, then revocation blocks reuse */
    strncpy(req.target_id, "org.zefite.notes", sizeof(req.target_id) - 1);
    assert(ai_broker_execute(broker, &mut_tok, &req, store, &settings, &resp) == 0);
    assert(resp.allowed == true);

    assert(ai_broker_revoke_token(broker, mut_tok.token_id) == 0);
    assert(ai_broker_execute(broker, &mut_tok, &req, store, &settings, &resp) == -EACCES);
    assert(broker->audit_count >= 7);

    free(store);
    free(broker);
    printf("[test_ai_broker] PASS: test_ai_broker_schema_tokens_and_boundaries\n");
}

int main(void) {
    test_ai_broker_schema_tokens_and_boundaries();
    printf("[test_ai_broker] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
