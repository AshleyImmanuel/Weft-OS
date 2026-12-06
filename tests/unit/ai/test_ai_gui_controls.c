#include "ai_test_harness.h"

static void test_gui_init_and_panels(void) {
    printf("[test_ai_gui] Running test_gui_init_and_panels...\n");
    ai_gui_state_t state;
    assert(ai_gui_init(&state) == 0);
    assert(state.initialized);
    assert(!state.ai_enabled);
    assert(state.current_panel == AI_GUI_PANEL_OVERVIEW);

    assert(ai_gui_select_panel(&state, AI_GUI_PANEL_PROVIDERS) == 0);
    assert(state.current_panel == AI_GUI_PANEL_PROVIDERS);
    assert(ai_gui_select_panel(&state, AI_GUI_PANEL_COUNT) == -EINVAL);

    assert(strcmp(ai_gui_panel_name(AI_GUI_PANEL_OVERVIEW), "OVERVIEW") == 0);
    assert(strcmp(ai_gui_panel_name(AI_GUI_PANEL_PRIVACY), "PRIVACY") == 0);

    printf("[test_ai_gui] PASS\n");
}

static void test_gui_enable_disable(void) {
    printf("[test_ai_gui] Running test_gui_enable_disable...\n");
    ai_gui_state_t state;
    ai_gui_init(&state);
    ai_policy_ctx_t policy;
    ai_policy_init(&policy, false, false);

    assert(ai_gui_set_ai_enabled(&state, &policy, true) == 0);
    assert(state.ai_enabled);
    assert(policy.ai_enabled);

    assert(ai_gui_set_local_only(&state, &policy, true) == 0);
    assert(state.local_only);
    assert(policy.local_only_enforced);

    assert(ai_gui_set_ai_enabled(&state, &policy, false) == 0);
    assert(!state.ai_enabled);

    printf("[test_ai_gui] PASS\n");
}

static int mock_q(void *c, const ai_provider_request_t *r, ai_provider_response_t *o)
{ (void)c; (void)r; (void)o; return 0; }
static int mock_h(void *c) { (void)c; return 0; }
static int mock_i(void *c) { (void)c; return 0; }
static int mock_s(void *c) { (void)c; return 0; }

static void test_gui_provider_views(void) {
    printf("[test_ai_gui] Running test_gui_provider_views...\n");
    ai_gui_state_t state;
    ai_gui_init(&state);

    /* build a mock provider registry */
    ai_provider_registry_t preg;
    ai_provider_registry_init(&preg);

    ai_provider_ops_t ops = { mock_i, mock_q, mock_h, mock_s };
    int d = 0;
    ai_provider_register(&preg, "p1", "Provider One", AI_PROVIDER_KIND_CLOUD, &ops, &d);
    ai_provider_set_state(&preg, "p1", AI_PROVIDER_STATE_READY);

    assert(ai_gui_refresh_providers(&state, &preg) == 0);
    assert(state.provider_view_count == 1);

    ai_gui_provider_view_t view;
    assert(ai_gui_get_provider_view(&state, 0, &view) == 0);
    assert(strcmp(view.provider_id, "p1") == 0);
    assert(view.state == AI_PROVIDER_STATE_READY);

    assert(ai_gui_get_provider_view(&state, 99, &view) == -ENOENT);

    /* status + removability */
    assert(ai_gui_set_status(&state, "All good") == 0);
    assert(strcmp(state.status_msg, "All good") == 0);
    assert(ai_gui_is_ai_removable(&state));

    printf("[test_ai_gui] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_gui_init_and_panels();
    test_gui_enable_disable();
    test_gui_provider_views();
    printf("[test_ai_gui] All tests passed.\n");
    return 0;
}
