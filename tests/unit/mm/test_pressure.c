#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/mm/pressure.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/fault.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_pressure_init_and_empty(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    assert(pressure_tracker_get_count(&tracker) == 0);
    assert(tracker.watermark_moderate_pct == 25);
    assert(tracker.watermark_high_pct == 10);
    assert(tracker.watermark_critical_pct == 5);
    assert(tracker.burst_threshold_fps == 500);
    assert(tracker.thrashing_threshold_hz == 500);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.level == PRESSURE_LEVEL_NORMAL);
    assert(assess.phase == WORKLOAD_PHASE_IDLE);
    assert(assess.sample_count == 0);
    assert(assess.alloc_velocity_fps == 0);
    assert(assess.fault_rate_hz == 0);
    assert(assess.projected_exhaustion_ms == UINT64_MAX);
    assert(assess.confidence_pct == 0);

    printf("[PASS] test_pressure_init_and_empty\n");
}

static void test_pressure_single_sample(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* 8000 free frames out of 10000 (80% free) */
    assert(pressure_tracker_record(&tracker, 1000, 8000, 10000, 10, 1) == 0);
    assert(pressure_tracker_get_count(&tracker) == 1);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.sample_count == 1);
    assert(assess.level == PRESSURE_LEVEL_NORMAL);
    assert(assess.phase == WORKLOAD_PHASE_IDLE);
    assert(assess.free_frames_latest == 8000);
    assert(assess.total_frames_latest == 10000);
    assert(assess.free_frames_pct == 80);
    assert(assess.alloc_velocity_fps == 0);
    assert(assess.fault_rate_hz == 0);
    assert(assess.projected_exhaustion_ms == UINT64_MAX);
    assert(assess.confidence_pct == 10);

    /* Single sample with critical memory (3% free) */
    pressure_tracker_reset(&tracker);
    assert(pressure_tracker_record(&tracker, 2000, 300, 10000, 50, 4) == 0);
    assess = pressure_tracker_assess(&tracker);
    assert(assess.level == PRESSURE_LEVEL_CRITICAL);
    assert(assess.phase == WORKLOAD_PHASE_STEADY);

    printf("[PASS] test_pressure_single_sample\n");
}

static void test_pressure_steady_state(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Record 10 samples spaced by 100 ms (1.0 second total)
     * Free frames drop from 8000 to 7900 (consumption = 100 frames/sec)
     * Page faults increase from 100 to 150 (rate = 50 faults/sec)
     */
    for (size_t i = 0; i < 10; i++) {
        uint64_t ts = 1000 + (i * 100);
        size_t free = 8000 - (i * 10);
        uint64_t faults = 100 + (i * 5);
        assert(pressure_tracker_record(&tracker, ts, free, 10000, faults, 2) == 0);
    }

    assert(pressure_tracker_get_count(&tracker) == 10);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.sample_count == 10);
    assert(assess.alloc_velocity_fps == 100);
    assert(assess.fault_rate_hz == 50);
    assert(assess.confidence_pct == 100);
    assert(assess.level == PRESSURE_LEVEL_NORMAL);
    assert(assess.phase == WORKLOAD_PHASE_STEADY);

    /* Projected exhaustion: 7910 free frames / 100 fps = 79.1 seconds = 79100 ms */
    assert(assess.projected_exhaustion_ms > 70000 && assess.projected_exhaustion_ms < 85000);

    printf("[PASS] test_pressure_steady_state\n");
}

static void test_pressure_predictive_burst_exhaustion(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Research Question B Demonstration:
     * System starts at 50% free frames (5000/10000).
     * An aggressive burst consumes 4000 frames over 500ms.
     * At t=1500, 1000 free frames remain (10% free, which is high watermark).
     * However, allocation velocity is 8000 fps, meaning exhaustion occurs in 125 ms.
     * The dynamic tracker must elevate pressure to CRITICAL proactively.
     */
    assert(pressure_tracker_record(&tracker, 1000, 5000, 10000, 20, 2) == 0);
    assert(pressure_tracker_record(&tracker, 1100, 4200, 10000, 25, 3) == 0);
    assert(pressure_tracker_record(&tracker, 1200, 3400, 10000, 30, 4) == 0);
    assert(pressure_tracker_record(&tracker, 1300, 2600, 10000, 35, 4) == 0);
    assert(pressure_tracker_record(&tracker, 1400, 1800, 10000, 40, 4) == 0);
    assert(pressure_tracker_record(&tracker, 1500, 1000, 10000, 45, 4) == 0);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.alloc_velocity_fps == 8000);
    assert(assess.projected_exhaustion_ms == 125); /* 1000 frames * 1000 / 8000 fps = 125 ms */
    assert(assess.level == PRESSURE_LEVEL_CRITICAL);
    assert(assess.phase == WORKLOAD_PHASE_BURST);

    printf("[PASS] test_pressure_predictive_burst_exhaustion\n");
}

static void test_pressure_thrashing_detection(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Free frames stay roughly constant (2000 frames)
     * But page faults surge by 1200 faults over 1000 ms = 1200 Hz
     */
    assert(pressure_tracker_record(&tracker, 1000, 2000, 10000, 100, 5) == 0);
    assert(pressure_tracker_record(&tracker, 1500, 2000, 10000, 700, 5) == 0);
    assert(pressure_tracker_record(&tracker, 2000, 2000, 10000, 1300, 5) == 0);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.alloc_velocity_fps == 0);
    assert(assess.fault_rate_hz == 1200);
    assert(assess.phase == WORKLOAD_PHASE_THRASHING);

    printf("[PASS] test_pressure_thrashing_detection\n");
}

static void test_pressure_recovery_and_freeing(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Memory is being freed: 2000 frames free -> 6000 frames free over 1000ms */
    assert(pressure_tracker_record(&tracker, 1000, 2000, 10000, 50, 2) == 0);
    assert(pressure_tracker_record(&tracker, 2000, 6000, 10000, 60, 2) == 0);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.alloc_velocity_fps == -4000); /* Freeing 4000 frames/sec */
    assert(assess.projected_exhaustion_ms == UINT64_MAX);
    assert(assess.level == PRESSURE_LEVEL_NORMAL);

    printf("[PASS] test_pressure_recovery_and_freeing\n");
}

static void test_pressure_circular_buffer_wrapping(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Insert 80 samples into the 64-capacity circular ring buffer */
    for (size_t i = 0; i < 80; i++) {
        uint64_t ts = 1000 + (i * 50);
        size_t free = 9000 - i;
        uint64_t faults = i * 2;
        assert(pressure_tracker_record(&tracker, ts, free, 10000, faults, 1) == 0);
    }

    assert(pressure_tracker_get_count(&tracker) == PRESSURE_HISTORY_CAPACITY);
    assert(tracker.total_recorded == 80);

    /* Verify chronological ordering from oldest to newest */
    uint64_t prev_ts = 0;
    for (size_t i = 0; i < PRESSURE_HISTORY_CAPACITY; i++) {
        pressure_sample_t sample;
        assert(pressure_tracker_get_sample(&tracker, i, &sample) == 0);
        assert(sample.timestamp_ms > prev_ts);
        prev_ts = sample.timestamp_ms;
    }

    /* Oldest sample should be sample #16 (timestamp = 1000 + 16*50 = 1800) */
    pressure_sample_t oldest;
    assert(pressure_tracker_get_sample(&tracker, 0, &oldest) == 0);
    assert(oldest.timestamp_ms == 1800);

    /* Newest sample should be sample #79 (timestamp = 1000 + 79*50 = 4950) */
    pressure_sample_t newest;
    assert(pressure_tracker_get_sample(&tracker, 63, &newest) == 0);
    assert(newest.timestamp_ms == 4950);

    /* Invalid index out of bounds */
    pressure_sample_t invalid;
    assert(pressure_tracker_get_sample(&tracker, 64, &invalid) == -1);

    printf("[PASS] test_pressure_circular_buffer_wrapping\n");
}

static void test_pressure_watermark_and_threshold_configuration(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Valid update */
    pressure_tracker_set_watermarks(&tracker, 40, 20, 10);
    assert(tracker.watermark_moderate_pct == 40);
    assert(tracker.watermark_high_pct == 20);
    assert(tracker.watermark_critical_pct == 10);

    /* Invalid update (critical > high): should reject and keep old values */
    pressure_tracker_set_watermarks(&tracker, 30, 15, 25);
    assert(tracker.watermark_moderate_pct == 40);
    assert(tracker.watermark_high_pct == 20);
    assert(tracker.watermark_critical_pct == 10);

    /* Custom thresholds */
    pressure_tracker_set_thresholds(&tracker, 200, 300);
    assert(tracker.burst_threshold_fps == 200);
    assert(tracker.thrashing_threshold_hz == 300);

    printf("[PASS] test_pressure_watermark_and_threshold_configuration\n");
}

static void test_pressure_auto_sampling_integration(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Initialize PMM bitmap */
    uint8_t pmm_bitmap[128];
    memset(pmm_bitmap, 0, sizeof(pmm_bitmap));
    pmm_init(pmm_bitmap, 128 * 8);

    /* Free 500 frames starting from frame 10 */
    pmm_free_frames(10 * PAGE_SIZE, 500);

    /* Reset page fault stats */
    page_fault_reset_stats();

    /* Trigger auto sample */
    assert(pressure_tracker_record_auto(&tracker, 5000, 3) == 0);
    assert(pressure_tracker_get_count(&tracker) == 1);

    pressure_sample_t s;
    assert(pressure_tracker_get_sample(&tracker, 0, &s) == 0);
    assert(s.timestamp_ms == 5000);
    assert(s.total_frames == 128 * 8);
    assert(s.free_frames == 500);
    assert(s.page_faults == 0);
    assert(s.ready_threads == 3);

    printf("[PASS] test_pressure_auto_sampling_integration\n");
}

static void test_pressure_edge_cases(void) {
    pressure_tracker_t tracker;
    pressure_tracker_init(&tracker);

    /* Edge case: dt_ms == 0 (identical timestamps) */
    assert(pressure_tracker_record(&tracker, 1000, 5000, 10000, 10, 1) == 0);
    assert(pressure_tracker_record(&tracker, 1000, 4500, 10000, 20, 1) == 0);

    pressure_assessment_t assess = pressure_tracker_assess(&tracker);
    assert(assess.sample_count == 2);
    assert(assess.alloc_velocity_fps == 0);
    assert(assess.fault_rate_hz == 0);

    /* Edge case: 0 free frames remaining */
    pressure_tracker_reset(&tracker);
    assert(pressure_tracker_record(&tracker, 1000, 100, 10000, 10, 1) == 0);
    assert(pressure_tracker_record(&tracker, 2000, 0, 10000, 20, 1) == 0);

    assess = pressure_tracker_assess(&tracker);
    assert(assess.level == PRESSURE_LEVEL_CRITICAL);
    assert(assess.projected_exhaustion_ms == 0);

    printf("[PASS] test_pressure_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS EXP03: Resource-Pressure Unit Tests ===\n");

    test_pressure_init_and_empty();
    test_pressure_single_sample();
    test_pressure_steady_state();
    test_pressure_predictive_burst_exhaustion();
    test_pressure_thrashing_detection();
    test_pressure_recovery_and_freeing();
    test_pressure_circular_buffer_wrapping();
    test_pressure_watermark_and_threshold_configuration();
    test_pressure_auto_sampling_integration();
    test_pressure_edge_cases();

    printf("All EXP03 Resource-Pressure tests passed successfully.\n");
    return 0;
}
