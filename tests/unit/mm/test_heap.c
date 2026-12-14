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

static void test_heap_disjoint_arenas_and_membership(void) {
    /* Three separate buffers in ascending address order inside one array,
       separated by unowned gaps so coalescing across gaps would corrupt. */
    static uint8_t arena_backing[3 * 4096] __attribute__((aligned(16)));
    uint8_t *low_buf = arena_backing;
    uint8_t *mid_buf = arena_backing + 4096;
    uint8_t *high_buf = arena_backing + 8192;

    /* Initialize with middle arena, then expand with both higher and lower arenas. */
    assert(kmalloc_init(mid_buf, 2048) == 0);
    assert(kmalloc_expand(high_buf, 2048) == 0);
    assert(kmalloc_expand(low_buf, 2048) == 0);

    /* Overlapping arena must be rejected without modifying the block list. */
    size_t blocks_before = kmalloc_get_block_count();
    assert(kmalloc_expand(mid_buf + 64, 1024) != 0);
    assert(kmalloc_get_block_count() == blocks_before);

    /* Fill middle and high arenas, forcing allocation into lower expanded arena. */
    void *p_mid = kmalloc(1800);
    void *p_high = kmalloc(1800);
    void *p_low = kmalloc(1800);
    assert(p_mid && p_high && p_low);

    /* Interior pointer and freed pointer checks (HP01). */
    kfree((uint8_t *)p_low + 8);
    assert(krealloc((uint8_t *)p_low + 8, 64) == NULL);

    kfree(p_low);
    assert(krealloc(p_low, 64) == NULL);
    kfree(p_mid);
    kfree(p_high);

    /* Disjoint arenas must never coalesce across the unowned gaps. */
    assert(kmalloc_get_block_count() == 3);
    printf("[PASS] test_heap_disjoint_arenas_and_membership\n");
}

static void test_heap_overflow_bounds(void) {
    assert(kmalloc_init(test_heap_arena, sizeof(test_heap_arena)) == 0);
    size_t free_before = kmalloc_get_free_bytes();

    assert(kmalloc(SIZE_MAX) == NULL);
    assert(kmalloc(SIZE_MAX - 8) == NULL);
    assert(kmalloc_get_free_bytes() == free_before);

    void *live = kmalloc(64);
    assert(live != NULL);
    memset(live, 0x5A, 64);
    assert(krealloc(live, SIZE_MAX) == NULL);
    assert(krealloc(live, SIZE_MAX - 8) == NULL);
    for (int i = 0; i < 64; i++) {
        assert(((uint8_t *)live)[i] == 0x5A);
    }
    kfree(live);

    printf("[PASS] test_heap_overflow_bounds\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Kernel Heap Allocator\n");
    test_heap_basic_alloc_free();
    test_heap_coalescing();
    test_heap_calloc_and_realloc();
    test_heap_exhaustion();
    test_heap_invalid_free();
    test_heap_stress();
    test_heap_disjoint_arenas_and_membership();
    test_heap_overflow_bounds();
    printf("All kernel heap unit tests passed successfully!\n");
    return 0;
}
