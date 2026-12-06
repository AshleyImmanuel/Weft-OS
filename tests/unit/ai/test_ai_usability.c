#include "ai_test_harness.h"

static void test_usability_smoke_test(void) {
    printf("[test_ai_usability] Running test_usability_smoke_test...\n");

    /* init all subsystems */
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

    ai_usability_report_t report;
    int rc = ai_usability_run_smoke_test(&policy, &providers, &model_sel,
                                          &secrets, &gui, &audit, &perms,
                                          &tools, &report);
    assert(rc == 0);
    assert(report.completed);
    assert(report.failed == 0);
    assert(report.passed == 9);

    printf("[test_ai_usability] PASS\n");
}

static void test_usability_with_missing_subsystem(void) {
    printf("[test_ai_usability] Running test_usability_with_missing_subsystem...\n");

    ai_policy_ctx_t policy;
    kmemset(&policy, 0, sizeof(policy)); /* NOT initialized */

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

    ai_usability_report_t report;
    int rc = ai_usability_run_smoke_test(&policy, &providers, &model_sel,
                                          &secrets, &gui, &audit, &perms,
                                          &tools, &report);
    assert(rc != 0); /* should fail due to uninitialized policy */
    assert(report.failed >= 1);

    printf("[test_ai_usability] PASS\n");
}

static void test_usability_record_check(void) {
    printf("[test_ai_usability] Running test_usability_record_check...\n");
    ai_usability_report_t report;
    ai_usability_init_report(&report);

    assert(ai_usability_record_check(&report, "Check 1", AI_USABILITY_PASS, 0) == 0);
    assert(ai_usability_record_check(&report, "Check 2", AI_USABILITY_FAIL, -1) == 0);
    assert(ai_usability_record_check(&report, "Check 3", AI_USABILITY_SKIP, 0) == 0);

    assert(report.total_checks == 3);
    assert(report.passed == 1);
    assert(report.failed == 1);
    assert(report.skipped == 1);

    assert(ai_usability_finalize(&report) != 0); /* has failures */
    assert(report.completed);

    printf("[test_ai_usability] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_usability_smoke_test();
    test_usability_with_missing_subsystem();
    test_usability_record_check();
    printf("[test_ai_usability] All tests passed.\n");
    return 0;
}
