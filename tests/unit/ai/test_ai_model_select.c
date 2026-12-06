#include "ai_test_harness.h"

static void test_model_select_defaults_and_prefs(void) {
    printf("[test_ai_model_select] Running test_model_select_defaults_and_prefs...\n");
    ai_model_select_ctx_t ctx;
    assert(ai_model_select_init(&ctx) == 0);
    assert(ctx.initialized);

    /* no default yet */
    char prov[AI_PROVIDER_ID_MAX], model[AI_PROVIDER_MODEL_MAX];
    assert(ai_model_select_resolve(&ctx, 1000, AI_TASK_KIND_GENERAL,
           prov, sizeof(prov), model, sizeof(model)) == -ENOENT);

    /* set default */
    assert(ai_model_select_set_default(&ctx, "cloud-1", "gpt-4") == 0);
    assert(ai_model_select_resolve(&ctx, 1000, AI_TASK_KIND_GENERAL,
           prov, sizeof(prov), model, sizeof(model)) == 0);
    assert(strcmp(prov, "cloud-1") == 0);
    assert(strcmp(model, "gpt-4") == 0);

    /* user pref overrides default */
    assert(ai_model_select_set_pref(&ctx, 1000, AI_TASK_KIND_CODE_ASSIST,
           "local-1", "tiny-7b", 2048, 5) == 0);
    assert(ai_model_select_resolve(&ctx, 1000, AI_TASK_KIND_CODE_ASSIST,
           prov, sizeof(prov), model, sizeof(model)) == 0);
    assert(strcmp(prov, "local-1") == 0);
    assert(strcmp(model, "tiny-7b") == 0);

    /* different user falls to default */
    assert(ai_model_select_resolve(&ctx, 2000, AI_TASK_KIND_CODE_ASSIST,
           prov, sizeof(prov), model, sizeof(model)) == 0);
    assert(strcmp(prov, "cloud-1") == 0);

    printf("[test_ai_model_select] PASS\n");
}

static void test_model_select_remove_and_list(void) {
    printf("[test_ai_model_select] Running test_model_select_remove_and_list...\n");
    ai_model_select_ctx_t ctx;
    ai_model_select_init(&ctx);

    ai_model_select_set_pref(&ctx, 100, AI_TASK_KIND_GENERAL, "p1", "m1", 1024, 10);
    ai_model_select_set_pref(&ctx, 100, AI_TASK_KIND_ANALYSIS, "p2", "m2", 512, 7);

    ai_model_pref_t list[16];
    size_t count = 0;
    assert(ai_model_select_list_prefs(&ctx, 100, list, 16, &count) == 0);
    assert(count == 2);

    assert(ai_model_select_remove_pref(&ctx, 100, AI_TASK_KIND_GENERAL) == 0);
    assert(ai_model_select_list_prefs(&ctx, 100, list, 16, &count) == 0);
    assert(count == 1);

    /* update existing pref */
    assert(ai_model_select_set_pref(&ctx, 100, AI_TASK_KIND_ANALYSIS, "p3", "m3", 256, 3) == 0);
    ai_model_pref_t pref;
    assert(ai_model_select_get_pref(&ctx, 100, AI_TASK_KIND_ANALYSIS, &pref) == 0);
    assert(strcmp(pref.provider_id, "p3") == 0);

    /* name helper */
    assert(strcmp(ai_task_kind_name(AI_TASK_KIND_CODE_ASSIST), "CODE_ASSIST") == 0);

    printf("[test_ai_model_select] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_model_select_defaults_and_prefs();
    test_model_select_remove_and_list();
    printf("[test_ai_model_select] All tests passed.\n");
    return 0;
}
