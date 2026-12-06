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

static void test_ai_milestone_gate(void) {
    printf("[integration_ai_milestone] Running AI milestone freeze gate...\n");
    timer_init(100);
    identity_init();

    /* init all subsystems for usability */
    ai_policy_ctx_t policy;
    ai_policy_init(&policy, true, false);
    ai_provider_registry_t providers;
    ai_provider_registry_init(&providers);
    ai_model_select_ctx_t model_sel;
    ai_model_select_init(&model_sel);
    ai_secret_store_t secrets;
    ai_secret_store_init(&secrets);
    ai_gui_state_t gui;
    ai_gui_init(&gui);
    ai_audit_ctx_t audit;
    ai_audit_init(&audit);
    ai_perm_engine_t perms;
    ai_perm_engine_init(&perms);
    ai_tool_registry_t tools;
    ai_tool_registry_init(&tools);

    /* run usability */
    ai_usability_report_t usability;
    ai_usability_run_smoke_test(&policy, &providers, &model_sel,
                                 &secrets, &gui, &audit, &perms,
                                 &tools, &usability);
    assert(usability.failed == 0);

    /* milestone report */
    ai_milestone_report_t report;
    ai_milestone_init_report(&report);

    /* record size metrics (within budget) */
    ai_milestone_record_metric(&report, "AI source bytes", 300000,
                                2ULL * 1024 * 1024 * 1024);
    ai_milestone_record_metric(&report, "AI test count", 12, 1000);

    ai_milestone_attach_usability(&report, &usability);
    ai_milestone_evaluate(&report);

    assert(report.verdict == AI_MILESTONE_PASS);
    assert(report.freeze_eligible);
    assert(ai_milestone_is_frozen(&report));

    printf("[integration_ai_milestone] PASS\n");
}

int main(void) {
    test_ai_milestone_gate();
    printf("[integration_ai_milestone] All integration tests passed.\n");
    return 0;
}
