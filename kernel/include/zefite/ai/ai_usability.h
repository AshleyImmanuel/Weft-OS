#ifndef ZEFITE_AI_AI_USABILITY_H
#define ZEFITE_AI_AI_USABILITY_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_provider.h"
#include "zefite/ai/ai_model_select.h"
#include "zefite/ai/ai_secret_store.h"
#include "zefite/ai/ai_gui_controls.h"
#include "zefite/ai/ai_audit.h"
#include "zefite/ai/ai_perm_engine.h"
#include "zefite/ai/ai_tool_registry.h"

/* I11 - AI usability scenario: end-to-end AI platform smoke test structures. */

#define AI_USABILITY_MAX_CHECKS     16U
#define AI_USABILITY_DESC_MAX       96U

typedef enum ai_usability_check_result {
    AI_USABILITY_NOT_RUN = 0,
    AI_USABILITY_PASS,
    AI_USABILITY_FAIL,
    AI_USABILITY_SKIP
} ai_usability_check_result_t;

typedef struct ai_usability_check {
    char description[AI_USABILITY_DESC_MAX];
    ai_usability_check_result_t result;
    int status_code;
} ai_usability_check_t;

typedef struct ai_usability_report {
    bool completed;
    uint32_t total_checks;
    uint32_t passed;
    uint32_t failed;
    uint32_t skipped;
    ai_usability_check_t checks[AI_USABILITY_MAX_CHECKS];
} ai_usability_report_t;

int ai_usability_init_report(ai_usability_report_t *report);

int ai_usability_record_check(ai_usability_report_t *report,
                               const char *description,
                               ai_usability_check_result_t result,
                               int status_code);

int ai_usability_run_smoke_test(ai_policy_ctx_t *policy,
                                 ai_provider_registry_t *providers,
                                 ai_model_select_ctx_t *model_sel,
                                 ai_secret_store_t *secrets,
                                 ai_gui_state_t *gui,
                                 ai_audit_ctx_t *audit,
                                 ai_perm_engine_t *perms,
                                 ai_tool_registry_t *tools,
                                 ai_usability_report_t *out_report);

int ai_usability_finalize(ai_usability_report_t *report);

#endif /* ZEFITE_AI_AI_USABILITY_H */
