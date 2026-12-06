#include "ai_test_harness.h"

static int mock_query(void *ctx, const ai_provider_request_t *req,
                       ai_provider_response_t *resp) {
    (void)ctx; (void)req;
    resp->status_code = 0;
    resp->completed = true;
    resp->tokens_used = 42;
    kstrlcpy(resp->text, "mock-response", AI_PROVIDER_RESPONSE_MAX);
    return 0;
}
static int mock_health(void *ctx) { (void)ctx; return 0; }
static int mock_init(void *ctx) { (void)ctx; return 0; }
static int mock_shutdown(void *ctx) { (void)ctx; return 0; }

static void test_provider_registry_lifecycle(void) {
    printf("[test_ai_provider] Running test_provider_registry_lifecycle...\n");
    ai_provider_registry_t reg;
    assert(ai_provider_registry_init(&reg) == 0);
    assert(reg.initialized);
    assert(reg.adapter_count == 0);

    ai_provider_ops_t ops = { mock_init, mock_query, mock_health, mock_shutdown };
    int dummy_ctx = 1;

    assert(ai_provider_register(&reg, "cloud-1", "Cloud One",
           AI_PROVIDER_KIND_CLOUD, &ops, &dummy_ctx) == 0);
    assert(reg.adapter_count == 1);

    /* duplicate rejected */
    assert(ai_provider_register(&reg, "cloud-1", "Dup",
           AI_PROVIDER_KIND_CLOUD, &ops, &dummy_ctx) == -EEXIST);

    /* find */
    ai_provider_adapter_t found;
    assert(ai_provider_find(&reg, "cloud-1", &found) == 0);
    assert(found.kind == AI_PROVIDER_KIND_CLOUD);
    assert(kstrcmp(found.display_name, "Cloud One") == 0);

    /* not found */
    assert(ai_provider_find(&reg, "nope", &found) == -ENOENT);

    /* unregister */
    assert(ai_provider_unregister(&reg, "cloud-1") == 0);
    assert(reg.adapter_count == 0);
    assert(ai_provider_unregister(&reg, "cloud-1") == -ENOENT);

    printf("[test_ai_provider] PASS\n");
}

static void test_provider_query_and_states(void) {
    printf("[test_ai_provider] Running test_provider_query_and_states...\n");
    ai_provider_registry_t reg;
    ai_provider_registry_init(&reg);
    ai_provider_ops_t ops = { mock_init, mock_query, mock_health, mock_shutdown };
    int ctx = 0;

    ai_provider_register(&reg, "p1", "Provider 1",
                          AI_PROVIDER_KIND_LOCAL, &ops, &ctx);

    /* not ready yet */
    ai_provider_request_t req;
    kmemset(&req, 0, sizeof(req));
    kstrlcpy(req.prompt, "hello", AI_PROVIDER_PROMPT_MAX);
    ai_provider_response_t resp;
    assert(ai_provider_query(&reg, "p1", &req, &resp) == -EAGAIN);

    /* set ready */
    assert(ai_provider_set_state(&reg, "p1", AI_PROVIDER_STATE_READY) == 0);
    assert(ai_provider_query(&reg, "p1", &req, &resp) == 0);
    assert(resp.completed);
    assert(resp.tokens_used == 42);

    /* disable */
    assert(ai_provider_set_state(&reg, "p1", AI_PROVIDER_STATE_DISABLED) == 0);
    assert(ai_provider_query(&reg, "p1", &req, &resp) == -EPERM);

    /* health check */
    ai_provider_set_state(&reg, "p1", AI_PROVIDER_STATE_READY);
    assert(ai_provider_health_check(&reg, "p1") == 0);

    printf("[test_ai_provider] PASS\n");
}

static void test_provider_list_by_kind(void) {
    printf("[test_ai_provider] Running test_provider_list_by_kind...\n");
    ai_provider_registry_t reg;
    ai_provider_registry_init(&reg);
    ai_provider_ops_t ops = { mock_init, mock_query, mock_health, mock_shutdown };
    int ctx = 0;

    ai_provider_register(&reg, "c1", "Cloud", AI_PROVIDER_KIND_CLOUD, &ops, &ctx);
    ai_provider_register(&reg, "l1", "Local", AI_PROVIDER_KIND_LOCAL, &ops, &ctx);
    ai_provider_register(&reg, "l2", "Local2", AI_PROVIDER_KIND_LOCAL, &ops, &ctx);

    ai_provider_adapter_t list[8];
    size_t count = 0;
    assert(ai_provider_list_by_kind(&reg, AI_PROVIDER_KIND_LOCAL, list, 8, &count) == 0);
    assert(count == 2);

    assert(ai_provider_list_by_kind(&reg, AI_PROVIDER_KIND_CLOUD, list, 8, &count) == 0);
    assert(count == 1);

    /* name helpers */
    assert(strcmp(ai_provider_kind_name(AI_PROVIDER_KIND_CLOUD), "CLOUD") == 0);
    assert(strcmp(ai_provider_state_name(AI_PROVIDER_STATE_READY), "READY") == 0);

    printf("[test_ai_provider] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_provider_registry_lifecycle();
    test_provider_query_and_states();
    test_provider_list_by_kind();
    printf("[test_ai_provider] All tests passed.\n");
    return 0;
}
