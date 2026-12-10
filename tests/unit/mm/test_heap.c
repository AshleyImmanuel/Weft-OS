#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include "zefite/mm/heap.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static uint8_t test_heap_arena[64 * 1024]; /* 64 KiB */

static void test_heap_basic_alloc_free(void) {
    assert(kmalloc_init(test_heap_arena, sizeof(test_heap_arena)) == 0);
    size_t original_free = kmalloc_get_free_bytes();
    assert(kmalloc_init(NULL, sizeof(test_heap_arena)) != 0);
    assert(kmalloc_init(test_heap_arena, 1) != 0);
    assert(kmalloc_init((void *)(UINTPTR_MAX - 15), 64) != 0);
    assert(kmalloc_get_free_bytes() == original_free);

    void *p1 = kmalloc(32);
    void *p2 = kmalloc(64);
    void *p3 = kmalloc(128);

    assert(p1 != NULL);
    assert(p2 != NULL);
    assert(p3 != NULL);

    /* Verify 16-byte alignment */
    assert(((uintptr_t)p1 % HEAP_ALIGNMENT) == 0);
    assert(((uintptr_t)p2 % HEAP_ALIGNMENT) == 0);
    assert(((uintptr_t)p3 % HEAP_ALIGNMENT) == 0);

    /* Verify non-overlapping */
    assert((uint8_t *)p1 + 32 <= (uint8_t *)p2);
    assert((uint8_t *)p2 + 64 <= (uint8_t *)p3);

    /* Write data patterns */
    memset(p1, 0xAA, 32);
    memset(p2, 0xBB, 64);
    memset(p3, 0xCC, 128);

    for (int i = 0; i < 32; i++) assert(((uint8_t *)p1)[i] == 0xAA);
    for (int i = 0; i < 64; i++) assert(((uint8_t *)p2)[i] == 0xBB);
    for (int i = 0; i < 128; i++) assert(((uint8_t *)p3)[i] == 0xCC);

    kfree(p2);
    kfree(p1);
    kfree(p3);

    /* After freeing all blocks, entire heap should be coalesced into 1 block */
    assert(kmalloc_get_block_count() == 1);

    printf("[PASS] test_heap_basic_alloc_free\n");
}

static void test_heap_coalescing(void) {
    kmalloc_init(test_heap_arena, sizeof(test_heap_arena));

    void *a = kmalloc(64);
    void *b = kmalloc(64);
    void *c = kmalloc(64);

    assert(a && b && c);
    assert(kmalloc_get_block_count() >= 3);

    /* Free outer blocks A and C */
    kfree(a);
    kfree(c);

    /* Free middle block B -> triggers bi-directional coalescing */
    kfree(b);

    /* All 3 blocks should be coalesced into 1 free block */
    assert(kmalloc_get_block_count() == 1);

    /* We should now be able to allocate a single large block of at least 192 bytes */
    void *large = kmalloc(192);
    assert(large != NULL);
    assert(((uintptr_t)large % HEAP_ALIGNMENT) == 0);
    kfree(large);

    printf("[PASS] test_heap_coalescing\n");
}

static void test_heap_calloc_and_realloc(void) {
    kmalloc_init(test_heap_arena, sizeof(test_heap_arena));

    /* kcalloc should zero memory */
    uint32_t *arr = (uint32_t *)kcalloc(10, sizeof(uint32_t));
    assert(arr != NULL);
    for (int i = 0; i < 10; i++) {
        assert(arr[i] == 0);
        arr[i] = (uint32_t)(i + 100);
    }

    /* krealloc should preserve existing data */
    uint32_t *expanded = (uint32_t *)krealloc(arr, 20 * sizeof(uint32_t));
    assert(expanded != NULL);
    for (int i = 0; i < 10; i++) {
        assert(expanded[i] == (uint32_t)(i + 100));
    }

    /* krealloc with 0 size frees pointer */
    void *freed = krealloc(expanded, 0);
    assert(freed == NULL);

    /* kcalloc with integer overflow should return NULL */
    void *overflow = kcalloc(SIZE_MAX, 2);
    assert(overflow == NULL);

    printf("[PASS] test_heap_calloc_and_realloc\n");
}

static void test_heap_exhaustion(void) {
    uint8_t small_heap[2048];
    kmalloc_init(small_heap, sizeof(small_heap));

    void *blocks[20];
    int count = 0;

    for (int i = 0; i < 20; i++) {
        blocks[i] = kmalloc(256);
        if (blocks[i]) {
            count++;
        } else {
            break;
        }
    }

    /* Heap must have exhausted */
    assert(kmalloc(256) == NULL);

    /* Free first block and re-allocate */
    kfree(blocks[0]);
    void *re_alloc = kmalloc(256);
    assert(re_alloc != NULL);
    kfree(re_alloc);

    for (int i = 1; i < count; i++) {
        kfree(blocks[i]);
    }

    printf("[PASS] test_heap_exhaustion\n");
}

static void test_heap_invalid_free(void) {
    kmalloc_init(test_heap_arena, sizeof(test_heap_arena));

    void *ptr = kmalloc(64);
    assert(ptr != NULL);

    /* Free NULL pointer is safe no-op */
    kfree(NULL);

    /* Free valid pointer */
    kfree(ptr);

    /* Double free is safe no-op */
    kfree(ptr);

    /* Invalid pointer is safe no-op */
    kfree((void *)0x12345678);

    printf("[PASS] test_heap_invalid_free\n");
}

static void test_heap_stress(void) {
    kmalloc_init(test_heap_arena, sizeof(test_heap_arena));

    void *ptrs[100];
    for (int i = 0; i < 100; i++) {
        size_t sz = 16 + (i * 7) % 128;
        ptrs[i] = kmalloc(sz);
        assert(ptrs[i] != NULL);
        memset(ptrs[i], (uint8_t)i, sz);
    }

    /* Free odd-indexed allocations */
    for (int i = 1; i < 100; i += 2) {
        kfree(ptrs[i]);
        ptrs[i] = NULL;
    }

    /* Re-allocate in freed holes */
    for (int i = 1; i < 100; i += 2) {
        ptrs[i] = kmalloc(32);
        assert(ptrs[i] != NULL);
    }

    /* Free everything */
    for (int i = 0; i < 100; i++) {
        kfree(ptrs[i]);
    }

    assert(kmalloc_get_block_count() == 1);
    printf("[PASS] test_heap_stress\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Kernel Heap Allocator\n");
    test_heap_basic_alloc_free();
    test_heap_coalescing();
    test_heap_calloc_and_realloc();
    test_heap_exhaustion();
    test_heap_invalid_free();
    test_heap_stress();
    printf("All kernel heap unit tests passed successfully!\n");
    return 0;
}
