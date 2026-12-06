#include "ai_test_harness.h"

static void test_milestone_metrics_and_verdict(void) {
    printf("[test_ai_milestone] Running test_milestone_metrics_and_verdict...\n");
    ai_milestone_report_t report;
    assert(ai_milestone_init_report(&report) == 0);
    assert(report.verdict == AI_MILESTONE_NOT_EVALUATED);
    assert(!report.completed);

    /* all within budget */
    assert(ai_milestone_record_metric(&report, "AI source size",
           500000, 2ULL * 1024 * 1024 * 1024) == 0);
    assert(ai_milestone_record_metric(&report, "AI test count",
           20, 1000) == 0);
    assert(report.metric_count == 2);
    assert(report.metrics[0].within_budget);

    /* attach usability (all pass) */
    ai_usability_report_t usability;
    ai_usability_init_report(&usability);
    ai_usability_record_check(&usability, "c1", AI_USABILITY_PASS, 0);
    ai_usability_record_check(&usability, "c2", AI_USABILITY_PASS, 0);
    ai_usability_finalize(&usability);
    assert(ai_milestone_attach_usability(&report, &usability) == 0);
    assert(report.usability_passed == 2);
    assert(report.usability_failed == 0);

    assert(ai_milestone_evaluate(&report) == 0);
    assert(report.verdict == AI_MILESTONE_PASS);
    assert(report.freeze_eligible);
    assert(ai_milestone_is_frozen(&report));

    assert(strcmp(ai_milestone_verdict_name(AI_MILESTONE_PASS), "PASS") == 0);

    printf("[test_ai_milestone] PASS\n");
}

static void test_milestone_fail_on_budget(void) {
    printf("[test_ai_milestone] Running test_milestone_fail_on_budget...\n");
    ai_milestone_report_t report;
    ai_milestone_init_report(&report);

    /* over budget */
    ai_milestone_record_metric(&report, "AI pack size",
                                3ULL * 1024 * 1024 * 1024,
                                2ULL * 1024 * 1024 * 1024);
    assert(!report.metrics[0].within_budget);

    ai_usability_report_t usability;
    ai_usability_init_report(&usability);
    ai_usability_record_check(&usability, "c1", AI_USABILITY_PASS, 0);
    ai_usability_finalize(&usability);
    ai_milestone_attach_usability(&report, &usability);

    ai_milestone_evaluate(&report);
    assert(report.verdict == AI_MILESTONE_CONDITIONAL);
    assert(!report.freeze_eligible);
    assert(!ai_milestone_is_frozen(&report));

    printf("[test_ai_milestone] PASS\n");
}

static void test_milestone_fail_on_usability(void) {
    printf("[test_ai_milestone] Running test_milestone_fail_on_usability...\n");
    ai_milestone_report_t report;
    ai_milestone_init_report(&report);

    ai_milestone_record_metric(&report, "size", 100, 1000);

    ai_usability_report_t usability;
    ai_usability_init_report(&usability);
    ai_usability_record_check(&usability, "fail1", AI_USABILITY_FAIL, -1);
    ai_usability_finalize(&usability);
    ai_milestone_attach_usability(&report, &usability);

    ai_milestone_evaluate(&report);
    assert(report.verdict == AI_MILESTONE_CONDITIONAL);
    assert(!report.freeze_eligible);

    printf("[test_ai_milestone] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_milestone_metrics_and_verdict();
    test_milestone_fail_on_budget();
    test_milestone_fail_on_usability();
    printf("[test_ai_milestone] All tests passed.\n");
    return 0;
}
