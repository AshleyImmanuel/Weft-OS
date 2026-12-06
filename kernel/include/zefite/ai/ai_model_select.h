#ifndef ZEFITE_AI_AI_MODEL_SELECT_H
#define ZEFITE_AI_AI_MODEL_SELECT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_provider.h"

/* I08 - Model/task selection: user selects model/provider per task.
 * Persist preferences without secrets. */

#define AI_SELECT_MAX_PREFS         16U
#define AI_SELECT_TASK_ID_MAX       64U

typedef enum ai_task_kind {
    AI_TASK_KIND_GENERAL = 0,
    AI_TASK_KIND_CODE_ASSIST,
    AI_TASK_KIND_TEXT_SUMMARY,
    AI_TASK_KIND_TRANSLATION,
    AI_TASK_KIND_ANALYSIS,
    AI_TASK_KIND_COUNT
} ai_task_kind_t;

typedef struct ai_model_pref {
    bool active;
    uid_t user_uid;
    ai_task_kind_t task_kind;
    char provider_id[AI_PROVIDER_ID_MAX];
    char model_id[AI_PROVIDER_MODEL_MAX];
    uint32_t max_tokens;
    uint32_t temperature_tenths;
} ai_model_pref_t;

typedef struct ai_model_select_ctx {
    spinlock_t lock;
    bool initialized;
    ai_model_pref_t prefs[AI_SELECT_MAX_PREFS];
    uint32_t pref_count;
    char default_provider[AI_PROVIDER_ID_MAX];
    char default_model[AI_PROVIDER_MODEL_MAX];
} ai_model_select_ctx_t;

int ai_model_select_init(ai_model_select_ctx_t *ctx);

int ai_model_select_set_default(ai_model_select_ctx_t *ctx,
                                 const char *provider_id,
                                 const char *model_id);

int ai_model_select_set_pref(ai_model_select_ctx_t *ctx,
                              uid_t user_uid,
                              ai_task_kind_t task_kind,
                              const char *provider_id,
                              const char *model_id,
                              uint32_t max_tokens,
                              uint32_t temperature_tenths);

int ai_model_select_get_pref(const ai_model_select_ctx_t *ctx,
                              uid_t user_uid,
                              ai_task_kind_t task_kind,
                              ai_model_pref_t *out_pref);

int ai_model_select_remove_pref(ai_model_select_ctx_t *ctx,
                                 uid_t user_uid,
                                 ai_task_kind_t task_kind);

int ai_model_select_resolve(const ai_model_select_ctx_t *ctx,
                             uid_t user_uid,
                             ai_task_kind_t task_kind,
                             char *out_provider_id,
                             size_t provider_cap,
                             char *out_model_id,
                             size_t model_cap);

int ai_model_select_list_prefs(const ai_model_select_ctx_t *ctx,
                                uid_t user_uid,
                                ai_model_pref_t *out_prefs,
                                size_t max_prefs,
                                size_t *out_count);

const char *ai_task_kind_name(ai_task_kind_t kind);

#endif /* ZEFITE_AI_AI_MODEL_SELECT_H */
