#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include "zefite/mm/pmm.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_pmm_single_alloc_and_free(void) {
    uint8_t test_bitmap[8]; /* 64 frames = 256 KiB */
    pmm_init(test_bitmap, 64);

    assert(pmm_get_total_frames() == 64);
    assert(pmm_get_free_frames() == 0);
    assert(pmm_get_used_frames() == 64);

    /* Free frames 10, 11, 12 */
    pmm_free_frame(10 * PAGE_SIZE);
    pmm_free_frame(11 * PAGE_SIZE);
    pmm_free_frame(12 * PAGE_SIZE);

    assert(pmm_get_free_frames() == 3);
    assert(!pmm_is_frame_used(10 * PAGE_SIZE));
    assert(!pmm_is_frame_used(11 * PAGE_SIZE));
    assert(!pmm_is_frame_used(12 * PAGE_SIZE));

    /* Allocate one frame */
    uint64_t frame = pmm_alloc_frame();
    assert(frame == 10 * PAGE_SIZE);
    assert(pmm_is_frame_used(10 * PAGE_SIZE));
    assert(pmm_get_free_frames() == 2);
    assert(pmm_get_used_frames() == 62);

    /* Free the allocated frame */
    pmm_free_frame(frame);
    assert(!pmm_is_frame_used(frame));
    assert(pmm_get_free_frames() == 3);

    printf("[PASS] test_pmm_single_alloc_and_free\n");
}

static void test_pmm_multi_contiguous_alloc(void) {
    uint8_t test_bitmap[16]; /* 128 frames */
    pmm_init(test_bitmap, 128);

    /* Free frames 20 to 24 (5 contiguous frames) */
    for (int i = 20; i < 25; i++) {
        pmm_free_frame(i * PAGE_SIZE);
    }
    assert(pmm_get_free_frames() == 5);

    /* Request 4 contiguous frames */
    uint64_t block = pmm_alloc_frames(4);
    assert(block == 20 * PAGE_SIZE);

    /* Verify frames 20, 21, 22, 23 are now used, 24 is still free */
    assert(pmm_is_frame_used(20 * PAGE_SIZE));
    assert(pmm_is_frame_used(21 * PAGE_SIZE));
    assert(pmm_is_frame_used(22 * PAGE_SIZE));
    assert(pmm_is_frame_used(23 * PAGE_SIZE));
    assert(!pmm_is_frame_used(24 * PAGE_SIZE));
    assert(pmm_get_free_frames() == 1);

    /* Free all 4 frames */
    pmm_free_frames(block, 4);
    assert(pmm_get_free_frames() == 5);

    printf("[PASS] test_pmm_multi_contiguous_alloc\n");
}

static void test_pmm_exhaustion(void) {
    uint8_t test_bitmap[4]; /* 32 frames */
    pmm_init(test_bitmap, 32);

    /* Free only 2 frames: 14 and 15 */
    pmm_free_frame(14 * PAGE_SIZE);
    pmm_free_frame(15 * PAGE_SIZE);
    assert(pmm_get_free_frames() == 2);

    uint64_t f1 = pmm_alloc_frame();
    assert(f1 == 14 * PAGE_SIZE);
    uint64_t f2 = pmm_alloc_frame();
    assert(f2 == 15 * PAGE_SIZE);

    assert(pmm_get_free_frames() == 0);

    /* Allocator should now be completely exhausted */
    uint64_t f3 = pmm_alloc_frame();
    assert(f3 == PMM_FRAME_INVALID);

    /* Contiguous allocation should also fail */
    assert(pmm_alloc_frames(2) == PMM_FRAME_INVALID);

    /* Free 1 frame and re-allocate */
    pmm_free_frame(f2);
    assert(pmm_get_free_frames() == 1);
    uint64_t f4 = pmm_alloc_frame();
    assert(f4 == 15 * PAGE_SIZE);

    printf("[PASS] test_pmm_exhaustion\n");
}

static void test_pmm_invalid_free(void) {
    uint8_t test_bitmap[8]; /* 64 frames */
    pmm_init(test_bitmap, 64);

    /* Free frame 5 */
    pmm_free_frame(5 * PAGE_SIZE);
    assert(pmm_get_free_frames() == 1);

    /* Invalid free 1: unaligned address */
    pmm_free_frame(5 * PAGE_SIZE + 123);
    assert(pmm_get_free_frames() == 1);

    /* Invalid free 2: address 0 */
    pmm_free_frame(0);
    assert(pmm_get_free_frames() == 1);

    /* Invalid free 3: out of bounds address */
    pmm_free_frame(1000 * PAGE_SIZE);
    assert(pmm_get_free_frames() == 1);

    /* Invalid free 4: double free on already free frame */
    pmm_free_frame(5 * PAGE_SIZE);
    assert(pmm_get_free_frames() == 1);

    printf("[PASS] test_pmm_invalid_free\n");
}

static void test_pmm_stress(void) {
    uint8_t test_bitmap[128]; /* 1024 frames = 4 MiB */
    pmm_init(test_bitmap, 1024);

    /* Free frames 1 to 1023 (page 0 remains reserved) */
    for (int i = 1; i < 1024; i++) {
        pmm_free_frame(i * PAGE_SIZE);
    }
    assert(pmm_get_free_frames() == 1023);

    /* Allocate 500 frames */
    uint64_t allocated[500];
    for (int i = 0; i < 500; i++) {
        allocated[i] = pmm_alloc_frame();
        assert(allocated[i] != PMM_FRAME_INVALID);
        assert((allocated[i] & (PAGE_SIZE - 1)) == 0);
        assert(allocated[i] != 0);
    }
    assert(pmm_get_free_frames() == 1023 - 500);

    /* Free every even index allocated frame (250 frames) */
    for (int i = 0; i < 500; i += 2) {
        pmm_free_frame(allocated[i]);
    }
    assert(pmm_get_free_frames() == 1023 - 250);

    /* Re-allocate 250 frames */
    for (int i = 0; i < 250; i++) {
        uint64_t f = pmm_alloc_frame();
        assert(f != PMM_FRAME_INVALID);
    }
    assert(pmm_get_free_frames() == 1023 - 500);

    /* Free all 500 frames */
    for (int i = 0; i < 500; i++) {
        pmm_free_frame(allocated[i]);
    }

    printf("[PASS] test_pmm_stress\n");
}

static void test_pmm_release_validation_and_atomic_range(void) {
    uint8_t test_bitmap[8]; /* 64 frames */
    pmm_init(test_bitmap, 64);
    pmm_set_base_address(0x100000ULL);

    assert(pmm_free_frame(0x100000ULL) == PMM_FREE_ERR_RANGE); /* frame 0 */
    assert(pmm_free_frame(0x0FF000ULL) == PMM_FREE_ERR_RANGE); /* below base */
    assert(pmm_free_frame(0x101005ULL) == PMM_FREE_ERR_RANGE); /* unaligned */
    assert(pmm_free_frame(0x100000ULL + 64ULL * PAGE_SIZE) == PMM_FREE_ERR_RANGE);

    assert(pmm_free_frame(0x100000ULL + 4 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_free_frame(0x100000ULL + 4 * PAGE_SIZE) == PMM_FREE_ERR_STATE);
    assert(pmm_get_free_frames() == 1);

    /* Atomic range release: if any frame in range is already free or out of
       range, no frame in the request becomes free. */
    assert(pmm_free_frames(0x100000ULL + 3 * PAGE_SIZE, 3) == PMM_FREE_ERR_STATE);
    assert(pmm_is_frame_used(0x100000ULL + 3 * PAGE_SIZE));
    assert(pmm_is_frame_used(0x100000ULL + 5 * PAGE_SIZE));
    assert(pmm_get_free_frames() == 1);

    assert(pmm_free_frames(0x100000ULL + 62 * PAGE_SIZE, 4) == PMM_FREE_ERR_RANGE);
    assert(pmm_is_frame_used(0x100000ULL + 62 * PAGE_SIZE));
    assert(pmm_free_frames(0x100000ULL, 0) == PMM_FREE_OK);

    printf("[PASS] test_pmm_release_validation_and_atomic_range\n");
}

static void test_pmm_cursor_wrap_and_alloc_below(void) {
    uint8_t test_bitmap[8]; /* 64 frames */
    pmm_init(test_bitmap, 64);

    /* Free frames 1..15 and advance search cursor past frame 10. */
    for (int i = 1; i <= 15; i++) {
        assert(pmm_free_frame((uint64_t)i * PAGE_SIZE) == PMM_FREE_OK);
    }
    for (int i = 0; i < 10; i++) {
        assert(pmm_alloc_frame() == (uint64_t)(i + 1) * PAGE_SIZE);
    }
    /* Now cursor is at 11; free 8..10 so 8..13 is a 6-frame run straddling cursor 11. */
    assert(pmm_free_frames(8 * PAGE_SIZE, 3) == PMM_FREE_OK);
    uint64_t block = pmm_alloc_frames(6);
    assert(block == 8 * PAGE_SIZE);

    /* pmm_alloc_frame_below must enforce its ceiling. */
    assert(pmm_alloc_frame_below(14 * PAGE_SIZE) == PMM_FRAME_INVALID);
    assert(pmm_alloc_frame_below(15 * PAGE_SIZE) == 14 * PAGE_SIZE);

    printf("[PASS] test_pmm_cursor_wrap_and_alloc_below\n");
}

static void test_pmm_rebase_identity_guard(void) {
    uint8_t test_bitmap[8]; /* 64 frames */

    /* Rebasing is an initialization-time operation: accepted while no frame
       identity exists, rejected once the allocator has issued or accepted a
       base-relative address (PM04). */
    pmm_init(test_bitmap, 64);
    assert(pmm_set_base_address(0x100000ULL) == 0);
    assert(pmm_get_base_address() == 0x100000ULL);

    /* Rebase across a live allocation: refused, frame identity and
       accounting unchanged. */
    assert(pmm_free_frame(0x100000ULL + 3 * PAGE_SIZE) == PMM_FREE_OK);
    uint64_t frame = pmm_alloc_frame();
    assert(frame == 0x100000ULL + 3 * PAGE_SIZE);
    assert(pmm_set_base_address(0x200000ULL) == PMM_BASE_ERR_ACTIVE);
    assert(pmm_get_base_address() == 0x100000ULL);
    assert(pmm_is_frame_used(0x100000ULL + 3 * PAGE_SIZE));
    assert(pmm_get_free_frames() == 0);
    assert(pmm_get_used_frames() == 64);
    assert(pmm_alloc_frame() == PMM_FRAME_INVALID);

    /* Identity persists across release: the allocator has already handed out
       base-relative addresses, so a later rebase stays refused. */
    assert(pmm_free_frame(frame) == PMM_FREE_OK);
    assert(pmm_set_base_address(0x200000ULL) == PMM_BASE_ERR_ACTIVE);
    assert(pmm_get_base_address() == 0x100000ULL);
    assert(pmm_get_free_frames() == 1);

    /* Failed rebases also refuse unaligned bases, which would break the
       frame-address arithmetic. */
    pmm_init(test_bitmap, 64);
    assert(pmm_set_base_address(0x100800ULL) == PMM_BASE_ERR_UNALIGNED);
    assert(pmm_get_base_address() == 0ULL);
    assert(pmm_free_frame(5 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_alloc_frame() == 5 * PAGE_SIZE);

    /* A fresh pmm_init resets identity so the harness can re-base. */
    pmm_init(test_bitmap, 64);
    assert(pmm_set_base_address(0x300000ULL) == 0);
    assert(pmm_get_base_address() == 0x300000ULL);
    assert(pmm_free_frame(0x300000ULL + 7 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_alloc_frame() == 0x300000ULL + 7 * PAGE_SIZE);

    printf("[PASS] test_pmm_rebase_identity_guard\n");
}

/* AU01 / PM01 regression: direct assertion of PMM_FREE_ERR_RESERVED on single
   and range release attempts touching reserved frames. */
static void test_pmm_reserved_release_rejected(void) {
    uint8_t test_bitmap[8]; /* 64 frames */
    pmm_init(test_bitmap, 64);

    /* Release frames 4 and 6 and allocate them so they are genuinely owned. */
    assert(pmm_free_frame(4 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_free_frame(6 * PAGE_SIZE) == PMM_FREE_OK);
    uint64_t f4 = pmm_alloc_frame();
    uint64_t f6 = pmm_alloc_frame();
    assert(f4 == 4 * PAGE_SIZE && f6 == 6 * PAGE_SIZE);

    /* Reserve frame 5 directly and assert PMM_FREE_ERR_RESERVED. */
    assert(pmm_reserve_frame_range_for_test(5, 1) == 0);
    uint64_t free_before = pmm_get_free_frames();
    uint64_t used_before = pmm_get_used_frames();

    assert(pmm_free_frame(5 * PAGE_SIZE) == PMM_FREE_ERR_RESERVED);
    assert(pmm_get_free_frames() == free_before);
    assert(pmm_get_used_frames() == used_before);

    /* Range [4, 6] spans a reserved middle frame: entire release must fail
       atomically, leaving frames 4 and 6 allocated. */
    assert(pmm_free_frames(4 * PAGE_SIZE, 3) == PMM_FREE_ERR_RESERVED);
    assert(pmm_get_free_frames() == free_before);
    assert(pmm_get_used_frames() == used_before);
    assert(pmm_is_frame_used(4 * PAGE_SIZE));
    assert(pmm_is_frame_used(5 * PAGE_SIZE));
    assert(pmm_is_frame_used(6 * PAGE_SIZE));

    /* Adjacent unreserved frames remain releasable. */
    assert(pmm_free_frame(4 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_free_frame(6 * PAGE_SIZE) == PMM_FREE_OK);
    assert(pmm_get_free_frames() == free_before + 2ULL);

    printf("[PASS] test_pmm_reserved_release_rejected\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Physical Page Allocator (PMM)\n");
    test_pmm_single_alloc_and_free();
    test_pmm_multi_contiguous_alloc();
    test_pmm_exhaustion();
    test_pmm_invalid_free();
    test_pmm_stress();
    test_pmm_release_validation_and_atomic_range();
    test_pmm_cursor_wrap_and_alloc_below();
    test_pmm_rebase_identity_guard();
    test_pmm_reserved_release_rejected();
    printf("All physical page allocator unit tests passed successfully!\n");
    return 0;
}
