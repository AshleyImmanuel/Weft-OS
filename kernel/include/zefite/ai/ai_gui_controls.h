#ifndef ZEFITE_AI_AI_GUI_CONTROLS_H
#define ZEFITE_AI_AI_GUI_CONTROLS_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/ai/ai_provider.h"
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_model_select.h"

/* I10 - AI GUI controls: enable/disable AI and manage providers.
 * AI remains independently removable. */

#define AI_GUI_MAX_PROVIDER_VIEWS    8U
#define AI_GUI_STATUS_MSG_MAX       96U

typedef enum ai_gui_panel {
    AI_GUI_PANEL_OVERVIEW = 0,
    AI_GUI_PANEL_PROVIDERS,
    AI_GUI_PANEL_MODELS,
    AI_GUI_PANEL_PRIVACY,
    AI_GUI_PANEL_COUNT
} ai_gui_panel_t;

typedef struct ai_gui_provider_view {
    bool active;
    char provider_id[AI_PROVIDER_ID_MAX];
    char display_name[AI_PROVIDER_NAME_MAX];
    ai_provider_kind_t kind;
    ai_provider_state_t state;
    uint64_t request_count;
    uint64_t error_count;
} ai_gui_provider_view_t;

typedef struct ai_gui_state {
    spinlock_t lock;
    bool initialized;
    bool ai_enabled;
    bool local_only;
    ai_gui_panel_t current_panel;
    int32_t selected_index;
    ai_gui_provider_view_t provider_views[AI_GUI_MAX_PROVIDER_VIEWS];
    uint32_t provider_view_count;
    char status_msg[AI_GUI_STATUS_MSG_MAX];
} ai_gui_state_t;

int ai_gui_init(ai_gui_state_t *state);

int ai_gui_set_ai_enabled(ai_gui_state_t *state,
                           ai_policy_ctx_t *policy,
                           bool enabled);

int ai_gui_set_local_only(ai_gui_state_t *state,
                           ai_policy_ctx_t *policy,
                           bool local_only);

int ai_gui_select_panel(ai_gui_state_t *state,
                         ai_gui_panel_t panel);

int ai_gui_refresh_providers(ai_gui_state_t *state,
                              const ai_provider_registry_t *provider_reg);

int ai_gui_get_provider_view(const ai_gui_state_t *state,
                              uint32_t index,
                              ai_gui_provider_view_t *out_view);

int ai_gui_set_status(ai_gui_state_t *state,
                       const char *msg);

bool ai_gui_is_ai_removable(const ai_gui_state_t *state);

const char *ai_gui_panel_name(ai_gui_panel_t panel);

#endif /* ZEFITE_AI_AI_GUI_CONTROLS_H */
