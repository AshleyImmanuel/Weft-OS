#include "ai_test_harness.h"

static void test_secret_store_lifecycle(void) {
    printf("[test_ai_secret] Running test_secret_store_lifecycle...\n");
    ai_secret_store_t store;
    assert(ai_secret_store_init(&store) == 0);
    assert(store.initialized);
    assert(!store.unlocked);

    /* put fails while locked */
    uint8_t val[] = "my-api-key-12345";
    assert(ai_secret_store_put(&store, "cloud-key", "Cloud API Key", 1000,
           val, sizeof(val), 100, 3600) == -EPERM);

    /* unlock */
    uint8_t dk[32];
    kmemset(dk, 0xAB, 32);
    assert(ai_secret_store_unlock(&store, dk) == 0);
    assert(store.unlocked);

    /* put */
    assert(ai_secret_store_put(&store, "cloud-key", "Cloud API Key", 1000,
           val, sizeof(val), 100, 3600) == 0);
    assert(store.entry_count == 1);

    /* exists */
    bool exists = false;
    assert(ai_secret_store_exists(&store, "cloud-key", &exists) == 0);
    assert(exists);
    assert(ai_secret_store_exists(&store, "nope", &exists) == 0);
    assert(!exists);

    /* get with correct owner */
    uint8_t out[256];
    uint32_t out_len = 0;
    assert(ai_secret_store_get(&store, "cloud-key", 1000, 200,
           out, sizeof(out), &out_len) == 0);
    assert(out_len == sizeof(val));
    assert(memcmp(out, val, sizeof(val)) == 0);

    /* get with wrong owner -> EPERM */
    assert(ai_secret_store_get(&store, "cloud-key", 2000, 200,
           out, sizeof(out), &out_len) == -EPERM);

    printf("[test_ai_secret] PASS\n");
}

static void test_secret_store_expiry(void) {
    printf("[test_ai_secret] Running test_secret_store_expiry...\n");
    ai_secret_store_t store;
    ai_secret_store_init(&store);
    uint8_t dk[32];
    kmemset(dk, 0xCD, 32);
    ai_secret_store_unlock(&store, dk);

    uint8_t val[] = "temp-key";
    ai_secret_store_put(&store, "temp", "Temp", 100, val, sizeof(val), 1000, 100);

    /* not expired yet */
    uint8_t out[256];
    uint32_t out_len;
    assert(ai_secret_store_get(&store, "temp", 100, 1050,
           out, sizeof(out), &out_len) == 0);

    /* expired */
    assert(ai_secret_store_get(&store, "temp", 100, 1200,
           out, sizeof(out), &out_len) == -ETIMEDOUT);

    /* expire_check batch */
    ai_secret_store_put(&store, "k2", "K2", 100,
                         (uint8_t *)"v2", 3, 1000, 50);
    ai_secret_store_expire_check(&store, 1200);

    printf("[test_ai_secret] PASS\n");
}

static void test_secret_store_delete_and_list(void) {
    printf("[test_ai_secret] Running test_secret_store_delete_and_list...\n");
    ai_secret_store_t store;
    ai_secret_store_init(&store);
    uint8_t dk[32];
    kmemset(dk, 0xEF, 32);
    ai_secret_store_unlock(&store, dk);

    ai_secret_store_put(&store, "a", "A", 100, (uint8_t *)"va", 3, 100, 0);
    ai_secret_store_put(&store, "b", "B", 100, (uint8_t *)"vb", 3, 100, 0);
    ai_secret_store_put(&store, "c", "C", 200, (uint8_t *)"vc", 3, 100, 0);

    char keys[16][AI_SECRET_KEY_MAX];
    size_t count = 0;
    assert(ai_secret_store_list_keys(&store, 100, keys, 16, &count) == 0);
    assert(count == 2);

    /* wrong owner delete */
    assert(ai_secret_store_delete(&store, "a", 200) == -EPERM);
    /* correct delete */
    assert(ai_secret_store_delete(&store, "a", 100) == 0);
    assert(store.entry_count == 2);

    /* lock prevents get */
    ai_secret_store_lock(&store);
    uint8_t out[256];
    uint32_t out_len;
    assert(ai_secret_store_get(&store, "b", 100, 200,
           out, sizeof(out), &out_len) == -EPERM);

    printf("[test_ai_secret] PASS\n");
}

int main(void) {
    ai_test_init_env();
    test_secret_store_lifecycle();
    test_secret_store_expiry();
    test_secret_store_delete_and_list();
    printf("[test_ai_secret] All tests passed.\n");
    return 0;
}
