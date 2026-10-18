#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/mm/pattern.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_pattern_tracker_initialization(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    assert(tracker.window_count == 0);
    assert(tracker.window_head == 0);
    assert(tracker.detected_stride == 0);
    assert(tracker.detected_period == 0);
    assert(tracker.current_pattern == MEM_PATTERN_UNKNOWN);
    assert(tracker.recommended_action == ACTION_DEFAULT);
    assert(tracker.prefetch_candidate_page == PATTERN_INVALID_PAGE);
    assert(tracker.total_references == 0);

    printf("[PASS] test_pattern_tracker_initialization\n");
}

static void test_pattern_sequential_streaming_scan(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* 1. Forward Sequential Scan: Stride = +1 page */
    uint64_t base_page = 0x1000;
    uint64_t timestamp = 100;

    for (uint64_t i = 0; i < 6; i++) {
        uint64_t vaddr = (base_page + i) << 12;
        assert(pattern_tracker_record(&tracker, vaddr, false, timestamp + i * 10) == EOK);
    }

    assert(tracker.current_pattern == MEM_PATTERN_SEQUENTIAL);
    assert(tracker.detected_stride == 1);
    assert(tracker.stride_confidence >= PATTERN_MIN_CONFIDENCE);
    assert(tracker.recommended_action == ACTION_BYPASS_LRU);
    assert(tracker.prefetch_candidate_page == base_page + 6);

    uint64_t prefetch = 0;
    assert(pattern_tracker_get_action(&tracker, &prefetch) == ACTION_BYPASS_LRU);
    assert(prefetch == base_page + 6);
    assert(strcmp(pattern_type_to_string(tracker.current_pattern), "SEQUENTIAL") == 0);
    assert(strcmp(pattern_action_to_string(tracker.recommended_action), "BYPASS_LRU") == 0);

    /* 2. Backward Sequential Scan: Stride = -1 page */
    pattern_tracker_reset(&tracker);
    uint64_t back_base = 0x2005;

    for (uint64_t i = 0; i < 5; i++) {
        uint64_t vaddr = (back_base - i) << 12;
        assert(pattern_tracker_record(&tracker, vaddr, false, timestamp + i * 10) == EOK);
    }

    assert(tracker.current_pattern == MEM_PATTERN_SEQUENTIAL);
    assert(tracker.detected_stride == -1);
    assert(tracker.recommended_action == ACTION_BYPASS_LRU);
    assert(tracker.prefetch_candidate_page == back_base - 5);

    printf("[PASS] test_pattern_sequential_streaming_scan\n");
}

static void test_pattern_strided_access(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* Matrix column traversal: Stride = +4 pages */
    uint64_t base_page = 0x5000;
    uint64_t stride = 4;
    uint64_t timestamp = 1000;

    for (uint64_t i = 0; i < 6; i++) {
        uint64_t vaddr = (base_page + i * stride) << 12;
        assert(pattern_tracker_record(&tracker, vaddr, true, timestamp + i * 20) == EOK);
    }

    assert(tracker.current_pattern == MEM_PATTERN_STRIDED);
    assert(tracker.detected_stride == 4);
    assert(tracker.recommended_action == ACTION_PREFETCH_STRIDE);
    assert(tracker.prefetch_candidate_page == base_page + 6 * stride);
    assert(strcmp(pattern_type_to_string(tracker.current_pattern), "STRIDED") == 0);
    assert(strcmp(pattern_action_to_string(tracker.recommended_action), "PREFETCH_STRIDE") == 0);

    printf("[PASS] test_pattern_strided_access\n");
}

static void test_pattern_cyclical_loop_thrash_defense(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* Cyclic access loop: Pages A, B, C, D (Period K = 4)
       When working set K > physical frames C, standard LRU produces 0% hit rate.
       PRMS detects period K and shifts to MRU_DEFENSE. */
    uint64_t loop_pages[4] = { 0x100, 0x200, 0x300, 0x400 };
    uint64_t timestamp = 50;

    for (size_t rep = 0; rep < 3; rep++) {
        for (size_t i = 0; i < 4; i++) {
            uint64_t vaddr = loop_pages[i] << 12;
            assert(pattern_tracker_record(&tracker, vaddr, false, timestamp++) == EOK);
        }
    }

    assert(tracker.current_pattern == MEM_PATTERN_CYCLIC);
    assert(tracker.detected_period == 4);
    assert(tracker.recommended_action == ACTION_MRU_DEFENSE);
    assert(tracker.prefetch_candidate_page == loop_pages[0]); /* Next predicted page in cycle is loop_pages[0] */
    assert(strcmp(pattern_type_to_string(tracker.current_pattern), "CYCLIC") == 0);
    assert(strcmp(pattern_action_to_string(tracker.recommended_action), "MRU_DEFENSE") == 0);

    printf("[PASS] test_pattern_cyclical_loop_thrash_defense\n");
}

static void test_pattern_localized_working_set(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* High temporal locality: Repeatedly accessing 3 pages (X, Y, Z) without rigid period */
    uint64_t trace[10] = { 0x50, 0x50, 0x60, 0x60, 0x50, 0x70, 0x50, 0x50, 0x60, 0x70 };
    uint64_t timestamp = 100;

    for (size_t i = 0; i < 10; i++) {
        uint64_t vaddr = trace[i] << 12;
        assert(pattern_tracker_record(&tracker, vaddr, false, timestamp + i * 5) == EOK);
    }

    assert(tracker.current_pattern == MEM_PATTERN_LOCALIZED);
    assert(tracker.recommended_action == ACTION_RETAIN_LIR);
    assert(strcmp(pattern_type_to_string(tracker.current_pattern), "LOCALIZED") == 0);
    assert(strcmp(pattern_action_to_string(tracker.recommended_action), "RETAIN_LIR") == 0);

    printf("[PASS] test_pattern_localized_working_set\n");
}

static void test_pattern_random_noise(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* High entropy, non-correlated pseudo-random addresses */
    uint64_t random_pages[12] = {
        0x105, 0x820, 0x231, 0x904, 0x312, 0x750, 0x418, 0x663, 0x501, 0x127, 0x889, 0x342
    };
    uint64_t timestamp = 200;

    for (size_t i = 0; i < 12; i++) {
        uint64_t vaddr = random_pages[i] << 12;
        assert(pattern_tracker_record(&tracker, vaddr, false, timestamp + i * 3) == EOK);
    }

    assert(tracker.current_pattern == MEM_PATTERN_RANDOM);
    assert(tracker.recommended_action == ACTION_DEFAULT);
    assert(strcmp(pattern_type_to_string(tracker.current_pattern), "RANDOM") == 0);

    printf("[PASS] test_pattern_random_noise\n");
}

static void test_pattern_statistical_welford_and_phase_transition(void) {
    pattern_tracker_t tracker;
    pattern_tracker_init(&tracker);

    /* 1. Steady State: 10 faults evenly spaced by 1000 ticks */
    uint64_t t = 1000;
    for (size_t i = 0; i < 10; i++) {
        uint64_t vaddr = (0x8000 + (i * 2)) << 12;
        assert(pattern_tracker_record(&tracker, vaddr, false, t) == EOK);
        t += 1000;
    }

    uint64_t total_refs = 0;
    uint64_t transitions = 0;
    int64_t mean_interval = 0;
    int64_t variance = 0;

    pattern_tracker_get_stats(&tracker, &total_refs, &transitions, &mean_interval, &variance);
    assert(total_refs == 10);
    assert(transitions == 0);
    /* Mean should be ~1000 */
    assert(mean_interval >= 950 && mean_interval <= 1050);

    /* 2. Phase Transition: Sudden fault burst (10 ticks apart, 100x faster than mean) */
    uint64_t burst_t = tracker.last_fault_timestamp + 10;
    assert(pattern_tracker_record(&tracker, 0x9000 << 12, false, burst_t) == EOK);

    pattern_tracker_get_stats(&tracker, &total_refs, &transitions, &mean_interval, &variance);
    assert(total_refs == 11);
    assert(transitions == 1);
    assert(tracker.recommended_action == ACTION_EXPAND_WORKING_SET);
    assert(strcmp(pattern_action_to_string(tracker.recommended_action), "EXPAND_WORKING_SET") == 0);

    printf("[PASS] test_pattern_statistical_welford_and_phase_transition\n");
}

static void test_pattern_system_singleton(void) {
    pattern_tracker_t* sys_tracker = pattern_get_system_tracker();
    assert(sys_tracker != NULL);

    pattern_tracker_reset(sys_tracker);
    assert(pattern_tracker_get_pattern(sys_tracker) == MEM_PATTERN_UNKNOWN);

    /* Feed references to singleton */
    for (uint64_t i = 0; i < 5; i++) {
        pattern_tracker_record(sys_tracker, (0x7000 + i) << 12, false, 500 + i * 10);
    }
    assert(pattern_tracker_get_pattern(sys_tracker) == MEM_PATTERN_SEQUENTIAL);

    printf("[PASS] test_pattern_system_singleton\n");
}

int main(void) {
    printf("=== Zefite OS Phase EXP07: Pattern-Recognizing Memory Subsystem Unit Tests ===\n");
    test_pattern_tracker_initialization();
    test_pattern_sequential_streaming_scan();
    test_pattern_strided_access();
    test_pattern_cyclical_loop_thrash_defense();
    test_pattern_localized_working_set();
    test_pattern_random_noise();
    test_pattern_statistical_welford_and_phase_transition();
    test_pattern_system_singleton();
    printf("All Phase EXP07 Pattern-Recognizing Memory Subsystem tests passed successfully.\n");
    return 0;
}
