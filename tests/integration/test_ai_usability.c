#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "zefite/kernel.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static void test_ai_platform_integration(void) {
    printf("[integration_ai_usability] Running full AI platform integration...\n");
    timer_init(100);
    identity_init();

    /* init all subsystems */
    ai_policy_ctx_t policy;
    assert(ai_policy_init(&policy, true, false) == 0);

    ai_provider_registry_t providers;
    assert(ai_provider_registry_init(&providers) == 0);

    /* register cloud adapter */
    ai_cloud_adapter_ctx_t cloud_ctx;
    assert(ai_cloud_adapter_init(&cloud_ctx, "https://api.test/v1",
           AI_CLOUD_AUTH_KEY_REF, "keyref-test") == 0);
    ai_cloud_adapter_add_model(&cloud_ctx, "gpt-test", 4096, 1024);

    ai_provider_ops_t cloud_ops;
    ai_cloud_adapter_get_ops(&cloud_ops);
    assert(ai_provider_register(&providers, "cloud-test", "Test Cloud",
           AI_PROVIDER_KIND_CLOUD, &cloud_ops, &cloud_ctx) == 0);
    ai_provider_set_state(&providers, "cloud-test", AI_PROVIDER_STATE_READY);

    /* register local adapter */
    ai_local_adapter_ctx_t local_ctx;
    ai_local_adapter_init(&local_ctx, AI_LOCAL_RUNTIME_BUILTIN, "/rt");
    ai_local_adapter_add_model(&local_ctx, "tiny-7b", "/m/tiny.bin", 2048, 7000000000ULL);
    ai_local_adapter_set_loaded(&local_ctx, "tiny-7b", true);

    ai_provider_ops_t local_ops;
    ai_local_adapter_get_ops(&local_ops);
    ai_provider_register(&providers, "local-test", "Test Local",
                          AI_PROVIDER_KIND_LOCAL, &local_ops, &local_ctx);
    ai_provider_set_state(&providers, "local-test", AI_PROVIDER_STATE_READY);

    /* model selection */
    ai_model_select_ctx_t model_sel;
    ai_model_select_init(&model_sel);
    ai_model_select_set_default(&model_sel, "cloud-test", "gpt-test");

    /* secret store */
    ai_secret_store_t secrets;
    ai_secret_store_init(&secrets);

    /* GUI */
    ai_gui_state_t gui;
    ai_gui_init(&gui);
    ai_gui_set_ai_enabled(&gui, &policy, true);
    ai_gui_refresh_providers(&gui, &providers);
    assert(gui.provider_view_count == 2);

    /* audit + perms + tools */
    ai_audit_ctx_t audit;
    ai_audit_init(&audit);
    ai_perm_engine_t perms;
    ai_perm_engine_init(&perms);
    ai_tool_registry_t tools;
    ai_tool_registry_init(&tools);

    /* run smoke test */
    ai_usability_report_t report;
    int rc = ai_usability_run_smoke_test(&policy, &providers, &model_sel,
                                          &secrets, &gui, &audit, &perms,
                                          &tools, &report);
    assert(rc == 0);
    assert(report.passed == 9);
    assert(report.failed == 0);

    /* query through provider registry */
    ai_provider_request_t req;
    kmemset(&req, 0, sizeof(req));
    kstrlcpy(req.model_id, "gpt-test", AI_PROVIDER_MODEL_MAX);
    kstrlcpy(req.prompt, "integration test", AI_PROVIDER_PROMPT_MAX);
    ai_provider_response_t resp;
    assert(ai_provider_query(&providers, "cloud-test", &req, &resp) == 0);
    assert(resp.completed);

    printf("[integration_ai_usability] PASS\n");
}

int main(void) {
    test_ai_platform_integration();
    printf("[integration_ai_usability] All integration tests passed.\n");
    return 0;
}
