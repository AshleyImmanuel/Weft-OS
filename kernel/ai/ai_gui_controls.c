/* SPDX-License-Identifier: Proprietary
 * I10 - AI GUI controls: enable/disable AI and manage providers.
 * AI remains independently removable.
 * Freestanding C17 -- zero stdlib. */

#include "zefite/ai/ai_gui_controls.h"
#include "zefite/kstring.h"

const char *ai_gui_panel_name(ai_gui_panel_t panel)
{
    switch (panel) {
    case AI_GUI_PANEL_OVERVIEW:  return "OVERVIEW";
    case AI_GUI_PANEL_PROVIDERS: return "PROVIDERS";
    case AI_GUI_PANEL_MODELS:    return "MODELS";
    case AI_GUI_PANEL_PRIVACY:   return "PRIVACY";
    default:                      return "UNKNOWN";
    }
}

int ai_gui_init(ai_gui_state_t *state)
{
    if (!state) return -EINVAL;
    kmemset(state, 0, sizeof(*state));
    spinlock_init(&state->lock);
    state->current_panel = AI_GUI_PANEL_OVERVIEW;
    state->selected_index = -1;
    state->ai_enabled = false;
    state->local_only = false;
    state->initialized = true;
    return 0;
}

int ai_gui_set_ai_enabled(ai_gui_state_t *state,
                           ai_policy_ctx_t *policy,
                           bool enabled)
{
    if (!state || !state->initialized || !policy)
        return -EINVAL;

    spinlock_acquire(&state->lock);
    state->ai_enabled = enabled;
    int rc = ai_policy_set_enabled(policy, enabled);
    if (rc == 0) {
        kstrlcpy(state->status_msg,
                  enabled ? "AI platform enabled" : "AI platform disabled",
                  AI_GUI_STATUS_MSG_MAX);
    }
    spinlock_release(&state->lock);
    return rc;
}

int ai_gui_set_local_only(ai_gui_state_t *state,
                           ai_policy_ctx_t *policy,
                           bool local_only)
{
    if (!state || !state->initialized || !policy)
        return -EINVAL;

    spinlock_acquire(&state->lock);
    state->local_only = local_only;
    int rc = ai_policy_set_local_only(policy, local_only);
    if (rc == 0) {
        kstrlcpy(state->status_msg,
                  local_only ? "Local-only mode enabled" : "Cloud access allowed",
                  AI_GUI_STATUS_MSG_MAX);
    }
    spinlock_release(&state->lock);
    return rc;
}

int ai_gui_select_panel(ai_gui_state_t *state, ai_gui_panel_t panel)
{
    if (!state || !state->initialized)
        return -EINVAL;
    if (panel >= AI_GUI_PANEL_COUNT)
        return -EINVAL;

    spinlock_acquire(&state->lock);
    state->current_panel = panel;
    state->selected_index = -1;
    spinlock_release(&state->lock);
    return 0;
}

int ai_gui_refresh_providers(ai_gui_state_t *state,
                              const ai_provider_registry_t *provider_reg)
{
    if (!state || !state->initialized || !provider_reg)
        return -EINVAL;

    spinlock_acquire(&state->lock);
    state->provider_view_count = 0;
    for (uint32_t i = 0; i < AI_PROVIDER_MAX_ADAPTERS &&
                          state->provider_view_count < AI_GUI_MAX_PROVIDER_VIEWS; i++) {
        const ai_provider_adapter_t *a = &provider_reg->adapters[i];
        if (a->active) {
            ai_gui_provider_view_t *v = &state->provider_views[state->provider_view_count];
            v->active = true;
            kstrlcpy(v->provider_id, a->provider_id, AI_PROVIDER_ID_MAX);
            kstrlcpy(v->display_name, a->display_name, AI_PROVIDER_NAME_MAX);
            v->kind = a->kind;
            v->state = a->state;
            v->request_count = a->request_count;
            v->error_count = a->error_count;
            state->provider_view_count++;
        }
    }
    spinlock_release(&state->lock);
    return 0;
}

int ai_gui_get_provider_view(const ai_gui_state_t *state,
                              uint32_t index,
                              ai_gui_provider_view_t *out_view)
{
    if (!state || !state->initialized || !out_view)
        return -EINVAL;
    if (index >= state->provider_view_count)
        return -ENOENT;

    *out_view = state->provider_views[index];
    return 0;
}

int ai_gui_set_status(ai_gui_state_t *state, const char *msg)
{
    if (!state || !state->initialized || !msg)
        return -EINVAL;

    spinlock_acquire(&state->lock);
    kstrlcpy(state->status_msg, msg, AI_GUI_STATUS_MSG_MAX);
    spinlock_release(&state->lock);
    return 0;
}

bool ai_gui_is_ai_removable(const ai_gui_state_t *state)
{
    if (!state || !state->initialized) return true;
    /* AI is always independently removable by design */
    return true;
}
