/* SPDX-License-Identifier: Proprietary
 * I12 - AI platform milestone freeze: size budget and freeze gate.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_milestone.h"
#include "zefite/kstring.h"

const char *ai_milestone_verdict_name(ai_milestone_verdict_t verdict)
{
    switch (verdict) {
    case AI_MILESTONE_NOT_EVALUATED: return "NOT_EVALUATED";
    case AI_MILESTONE_PASS:          return "PASS";
    case AI_MILESTONE_FAIL:          return "FAIL";
    case AI_MILESTONE_CONDITIONAL:   return "CONDITIONAL";
    default:                          return "UNKNOWN";
    }
}

int ai_milestone_init_report(ai_milestone_report_t *report)
{
    if (!report) return -EINVAL;
    kmemset(report, 0, sizeof(*report));
    report->verdict = AI_MILESTONE_NOT_EVALUATED;
    return 0;
}

int ai_milestone_record_metric(ai_milestone_report_t *report,
                                const char *label,
                                uint64_t measured_value,
                                uint64_t budget_limit)
{
    if (!report || !label)
        return -EINVAL;
    if (report->metric_count >= AI_MILESTONE_MAX_METRICS)
        return -ENOSPC;

    ai_milestone_metric_t *m = &report->metrics[report->metric_count];
    kstrlcpy(m->label, label, AI_MILESTONE_LABEL_MAX);
    m->measured_value = measured_value;
    m->budget_limit = budget_limit;
    m->within_budget = (measured_value <= budget_limit);
    report->metric_count++;
    return 0;
}

int ai_milestone_attach_usability(ai_milestone_report_t *report,
                                   const ai_usability_report_t *usability)
{
    if (!report || !usability)
        return -EINVAL;
    report->usability_passed = usability->passed;
    report->usability_failed = usability->failed;
    return 0;
}

int ai_milestone_evaluate(ai_milestone_report_t *report)
{
    if (!report) return -EINVAL;

    bool all_metrics_pass = true;
    for (uint32_t i = 0; i < report->metric_count; i++) {
        if (!report->metrics[i].within_budget) {
            all_metrics_pass = false;
            break;
        }
    }

    bool usability_pass = (report->usability_failed == 0);

    if (all_metrics_pass && usability_pass) {
        report->verdict = AI_MILESTONE_PASS;
        report->freeze_eligible = true;
    } else if (all_metrics_pass || usability_pass) {
        report->verdict = AI_MILESTONE_CONDITIONAL;
        report->freeze_eligible = false;
    } else {
        report->verdict = AI_MILESTONE_FAIL;
        report->freeze_eligible = false;
    }

    report->completed = true;
    return 0;
}

bool ai_milestone_is_frozen(const ai_milestone_report_t *report)
{
    if (!report) return false;
    return report->completed && report->freeze_eligible;
}
