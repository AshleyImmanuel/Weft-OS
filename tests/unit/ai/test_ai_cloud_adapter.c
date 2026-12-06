#include "ai_test_harness.h"

static void test_cloud_adapter_init_and_models(void) {
    printf("[test_ai_cloud] Running test_cloud_adapter_init_and_models...\n");
    ai_cloud_adapter_ctx_t ctx;
    assert(ai_cloud_adapter_init(&ctx, "https://api.test.ai/v1",
           AI_CLOUD_AUTH_KEY_REF, "keyref-001") == 0);
    assert(ctx.initialized);
    assert(ctx.auth_method == AI_CLOUD_AUTH_KEY_REF);
    assert(kstrcmp(ctx.key_ref, "keyref-001") == 0);

    assert(ai_cloud_adapter_add_model(&ctx, "gpt-test", 4096, 1024) == 0);
    assert(ctx.model_count == 1);
    assert(ai_cloud_adapter_add_model(&ctx, "gpt-test", 4096, 1024) == -EEXIST);
    assert(ai_cloud_adapter_add_model(&ctx, "gpt-mini", 2048, 512) == 0);

    ai_cloud_model_entry_t model;
    assert(ai_cloud_adapter_find_model(&ctx, "gpt-test", &model) == 0);
    assert(model.max_context_tokens == 4096);
    assert(ai_cloud_adapter_find_model(&ctx, "nope", &model) == -ENOENT);

    printf("[test_ai_cloud] PASS\n");
}

static void test_cloud_rate_limit(void) {
    printf("[test_ai_cloud] Running test_cloud_rate_limit...\n");
    ai_cloud_adapter_ctx_t ctx;
    ai_cloud_adapter_init(&ctx, "https://api.test.ai/v1",
                           AI_CLOUD_AUTH_KEY_REF, "k1");

    /* exhaust rate limit */
    for (uint32_t i = 0; i < AI_CLOUD_RATE_LIMIT_MAX; i++)
        assert(ai_cloud_adapter_check_rate_limit(&ctx, 100) == 0);
    assert(ai_cloud_adapter_check_rate_limit(&ctx, 100) == -EBUSY);

    /* new window resets */
    assert(ai_cloud_adapter_check_rate_limit(&ctx, 100 + AI_CLOUD_RATE_LIMIT_WINDOW) == 0);

    printf("[test_ai_cloud] PASS\n");
}

static void test_cloud_query_and_ops(void) {
    printf("[test_ai_cloud] Running test_cloud_query_and_ops...\n");
    ai_cloud_adapter_ctx_t ctx;
    ai_cloud_adapter_init(&ctx, "https://api.test.ai/v1",
                           AI_CLOUD_AUTH_KEY_REF, "k1");
    ai_cloud_adapter_add_model(&ctx, "model-a", 4096, 1024);

    ai_provider_request_t req;
    kmemset(&req, 0, sizeof(req));
    kstrlcpy(req.model_id, "model-a", AI_PROVIDER_MODEL_MAX);
    kstrlcpy(req.prompt, "test prompt", AI_PROVIDER_PROMPT_MAX);

    ai_provider_response_t resp;
    assert(ai_cloud_adapter_query(&ctx, &req, &resp) == 0);
    assert(resp.completed);

    /* no auth = denied */
    ai_cloud_adapter_ctx_t ctx2;
    ai_cloud_adapter_init(&ctx2, "https://api.test.ai/v1",
                           AI_CLOUD_AUTH_NONE, NULL);
    assert(ai_cloud_adapter_query(&ctx2, &req, &resp) == -EPERM);

    /* missing model */
    kstrlcpy(req.model_id, "nope", AI_PROVIDER_MODEL_MAX);
    assert(ai_cloud_adapter_query(&ctx, &req, &resp) == -ENOENT);

    /* health/shutdown */
    assert(ai_cloud_adapter_health_check(&ctx) == 0);
    assert(ai_cloud_adapter_shutdown(&ctx) == 0);

    /* ops vtable */
    ai_provider_ops_t ops;
    assert(ai_cloud_adapter_get_ops(&ops) == 0);
    assert(ops.query != NULL);
    assert(ops.health_check != NULL);

    printf("[test_ai_cloud] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_cloud_adapter_init_and_models();
    test_cloud_rate_limit();
    test_cloud_query_and_ops();
    printf("[test_ai_cloud] All tests passed.\n");
    return 0;
}
