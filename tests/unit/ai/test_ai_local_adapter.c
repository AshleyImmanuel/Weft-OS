#include "ai_test_harness.h"

static void test_local_adapter_init_and_models(void) {
    printf("[test_ai_local] Running test_local_adapter_init_and_models...\n");
    ai_local_adapter_ctx_t ctx;
    assert(ai_local_adapter_init(&ctx, AI_LOCAL_RUNTIME_BUILTIN,
           "/opt/zefite/runtime") == 0);
    assert(ctx.initialized);
    assert(ctx.runtime_available);
    assert(ctx.cloud_fallback_blocked);

    assert(ai_local_adapter_add_model(&ctx, "tiny-7b", "/models/tiny.bin",
           2048, 7000000000ULL) == 0);
    assert(ctx.model_count == 1);
    assert(ai_local_adapter_add_model(&ctx, "tiny-7b", "/dup", 1024, 100) == -EEXIST);

    ai_local_model_entry_t model;
    assert(ai_local_adapter_find_model(&ctx, "tiny-7b", &model) == 0);
    assert(model.context_window == 2048);
    assert(!model.loaded);

    assert(ai_local_adapter_set_loaded(&ctx, "tiny-7b", true) == 0);
    ai_local_adapter_find_model(&ctx, "tiny-7b", &model);
    assert(model.loaded);

    printf("[test_ai_local] PASS\n");
}

static void test_local_query_requires_loaded(void) {
    printf("[test_ai_local] Running test_local_query_requires_loaded...\n");
    ai_local_adapter_ctx_t ctx;
    ai_local_adapter_init(&ctx, AI_LOCAL_RUNTIME_BUILTIN, "/rt");
    ai_local_adapter_add_model(&ctx, "m1", "/m1.bin", 1024, 100);

    ai_provider_request_t req;
    kmemset(&req, 0, sizeof(req));
    kstrlcpy(req.model_id, "m1", AI_PROVIDER_MODEL_MAX);
    ai_provider_response_t resp;

    /* not loaded -> EAGAIN */
    assert(ai_local_adapter_query(&ctx, &req, &resp) == -EAGAIN);

    /* load and retry */
    ai_local_adapter_set_loaded(&ctx, "m1", true);
    assert(ai_local_adapter_query(&ctx, &req, &resp) == 0);
    assert(resp.completed);

    printf("[test_ai_local] PASS\n");
}

static void test_local_no_runtime(void) {
    printf("[test_ai_local] Running test_local_no_runtime...\n");
    ai_local_adapter_ctx_t ctx;
    ai_local_adapter_init(&ctx, AI_LOCAL_RUNTIME_NONE, NULL);
    assert(!ctx.runtime_available);

    ai_provider_request_t req;
    kmemset(&req, 0, sizeof(req));
    ai_provider_response_t resp;
    assert(ai_local_adapter_query(&ctx, &req, &resp) == -EOPNOTSUPP);

    assert(ai_local_adapter_health_check(&ctx) == -EOPNOTSUPP);

    /* ops vtable */
    ai_provider_ops_t ops;
    assert(ai_local_adapter_get_ops(&ops) == 0);
    assert(ops.query != NULL);

    printf("[test_ai_local] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_local_adapter_init_and_models();
    test_local_query_requires_loaded();
    test_local_no_runtime();
    printf("[test_ai_local] All tests passed.\n");
    return 0;
}
