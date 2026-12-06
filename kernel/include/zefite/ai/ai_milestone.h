#ifndef ZEFITE_AI_AI_MILESTONE_H
#define ZEFITE_AI_AI_MILESTONE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_provider.h"
#include "zefite/ai/ai_usability.h"

/* I12 - AI platform milestone freeze: size budget and freeze gate. */

#define AI_MILESTONE_MAX_METRICS    16U
#define AI_MILESTONE_LABEL_MAX      64U

typedef enum ai_milestone_verdict {
    AI_MILESTONE_NOT_EVALUATED = 0,
    AI_MILESTONE_PASS,
    AI_MILESTONE_FAIL,
    AI_MILESTONE_CONDITIONAL
} ai_milestone_verdict_t;

typedef struct ai_milestone_metric {
    char label[AI_MILESTONE_LABEL_MAX];
    uint64_t measured_value;
    uint64_t budget_limit;
    bool within_budget;
} ai_milestone_metric_t;

typedef struct ai_milestone_report {
    bool completed;
    ai_milestone_verdict_t verdict;
    uint32_t metric_count;
    ai_milestone_metric_t metrics[AI_MILESTONE_MAX_METRICS];
    uint32_t usability_passed;
    uint32_t usability_failed;
    bool freeze_eligible;
} ai_milestone_report_t;

int ai_milestone_init_report(ai_milestone_report_t *report);

int ai_milestone_record_metric(ai_milestone_report_t *report,
                                const char *label,
                                uint64_t measured_value,
                                uint64_t budget_limit);

int ai_milestone_attach_usability(ai_milestone_report_t *report,
                                   const ai_usability_report_t *usability);

int ai_milestone_evaluate(ai_milestone_report_t *report);

bool ai_milestone_is_frozen(const ai_milestone_report_t *report);

const char *ai_milestone_verdict_name(ai_milestone_verdict_t verdict);

#endif /* ZEFITE_AI_AI_MILESTONE_H */
