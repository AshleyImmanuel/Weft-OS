/* SPDX-License-Identifier: Proprietary
 * I11 - AI usability scenario: end-to-end AI platform smoke test.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_usability.h"
#include "zefite/kstring.h"

int ai_usability_init_report(ai_usability_report_t *report)
{
    if (!report) return -EINVAL;
    kmemset(report, 0, sizeof(*report));
    return 0;
}

int ai_usability_record_check(ai_usability_report_t *report,
                               const char *description,
                               ai_usability_check_result_t result,
                               int status_code)
{
    if (!report || !description)
        return -EINVAL;
    if (report->total_checks >= AI_USABILITY_MAX_CHECKS)
        return -ENOSPC;

    ai_usability_check_t *c = &report->checks[report->total_checks];
    kstrlcpy(c->description, description, AI_USABILITY_DESC_MAX);
    c->result = result;
    c->status_code = status_code;
    report->total_checks++;

    switch (result) {
    case AI_USABILITY_PASS: report->passed++;  break;
    case AI_USABILITY_FAIL: report->failed++;  break;
    case AI_USABILITY_SKIP: report->skipped++; break;
    default: break;
    }
    return 0;
}

int ai_usability_run_smoke_test(ai_policy_ctx_t *policy,
                                 ai_provider_registry_t *providers,
                                 ai_model_select_ctx_t *model_sel,
                                 ai_secret_store_t *secrets,
                                 ai_gui_state_t *gui,
                                 ai_audit_ctx_t *audit,
                                 ai_perm_engine_t *perms,
                                 ai_tool_registry_t *tools,
                                 ai_usability_report_t *out_report)
{
    if (!out_report) return -EINVAL;
    ai_usability_init_report(out_report);

    /* Check 1: Policy init */
    ai_usability_record_check(out_report, "Policy subsystem initialized",
        (policy && policy->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (policy && policy->initialized) ? 0 : -EINVAL);

    /* Check 2: Provider registry */
    ai_usability_record_check(out_report, "Provider registry initialized",
        (providers && providers->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (providers && providers->initialized) ? 0 : -EINVAL);

    /* Check 3: Model selection */
    ai_usability_record_check(out_report, "Model selection initialized",
        (model_sel && model_sel->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (model_sel && model_sel->initialized) ? 0 : -EINVAL);

    /* Check 4: Secret store */
    ai_usability_record_check(out_report, "Secret store initialized",
        (secrets && secrets->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (secrets && secrets->initialized) ? 0 : -EINVAL);

    /* Check 5: GUI controls */
    ai_usability_record_check(out_report, "GUI controls initialized",
        (gui && gui->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (gui && gui->initialized) ? 0 : -EINVAL);

    /* Check 6: Audit subsystem */
    ai_usability_record_check(out_report, "Audit subsystem initialized",
        (audit && audit->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (audit && audit->initialized) ? 0 : -EINVAL);

    /* Check 7: Permission engine */
    ai_usability_record_check(out_report, "Permission engine initialized",
        (perms && perms->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (perms && perms->initialized) ? 0 : -EINVAL);

    /* Check 8: Tool registry */
    ai_usability_record_check(out_report, "Tool registry initialized",
        (tools && tools->initialized) ? AI_USABILITY_PASS : AI_USABILITY_FAIL,
        (tools && tools->initialized) ? 0 : -EINVAL);

    /* Check 9: AI removability */
    ai_usability_record_check(out_report, "AI platform independently removable",
        ai_gui_is_ai_removable(gui) ? AI_USABILITY_PASS : AI_USABILITY_FAIL, 0);

    return ai_usability_finalize(out_report);
}

int ai_usability_finalize(ai_usability_report_t *report)
{
    if (!report) return -EINVAL;
    report->completed = true;
    return (report->failed == 0) ? 0 : -EIO;
}
