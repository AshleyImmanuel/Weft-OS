#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/timer.h"
#include "zefite/arch/x86_64/pit.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

/* PIT stub for host testing without hardware ports */
void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static void test_timer_divisor_math(void) {
    assert(pit_compute_divisor(100) == 11931);
    assert(pit_compute_divisor(1000) == 1193);
    assert(pit_compute_divisor(0) == 0xFFFF);
    assert(pit_compute_divisor(10) == 0xFFFF); /* < 18 Hz clamped */
    assert(pit_compute_divisor(2000000) == 1);  /* > base freq clamped to 1 */

    printf("[PASS] test_timer_divisor_math\n");
}

static void test_timer_monotonicity(void) {
    timer_init(100); /* 100 Hz = 10 ms per tick */

    assert(timer_get_ticks() == 0);
    assert(timer_get_uptime_ms() == 0);
    assert(timer_get_frequency() == 100);

    uint64_t prev_ticks = 0;
    uint64_t prev_ms = 0;

    for (int i = 1; i <= 50; i++) {
        timer_on_tick();
        uint64_t curr_ticks = timer_get_ticks();
        uint64_t curr_ms = timer_get_uptime_ms();

        assert(curr_ticks > prev_ticks);
        assert(curr_ms >= prev_ms);

        prev_ticks = curr_ticks;
        prev_ms = curr_ms;
    }

    assert(timer_get_ticks() == 50);
    assert(timer_get_uptime_ms() == 500); /* 50 ticks * 10 ms = 500 ms */

    printf("[PASS] test_timer_monotonicity\n");
}

static int one_shot_counter = 0;
static void one_shot_cb(void *context) {
    int *val = (int *)context;
    assert(*val == 42);
    one_shot_counter++;
}

static void test_timer_one_shot_event(void) {
    timer_init(100);
    one_shot_counter = 0;
    int ctx = 42;

    timer_event_t event;
    /* Delay 50 ms (5 ticks at 100 Hz), one-shot (interval 0) */
    int rc = timer_register_event(&event, 50, 0, one_shot_cb, &ctx);
    assert(rc == 0);
    assert(event.is_active);

    /* Advance 4 ticks (40 ms) */
    for (int i = 0; i < 4; i++) {
        timer_on_tick();
    }
    assert(one_shot_counter == 0);
    assert(event.is_active);

    /* Advance 5th tick (50 ms) -> fires */
    timer_on_tick();
    assert(one_shot_counter == 1);
    assert(!event.is_active);

    /* Advance more ticks -> does not fire again */
    for (int i = 0; i < 10; i++) {
        timer_on_tick();
    }
    assert(one_shot_counter == 1);

    printf("[PASS] test_timer_one_shot_event\n");
}

static int periodic_counter = 0;
static void periodic_cb(void *context) {
    (void)context;
    periodic_counter++;
}

static void test_timer_periodic_events(void) {
    timer_init(100);
    periodic_counter = 0;

    timer_event_t event;
    /* Delay 20 ms (2 ticks), periodic interval 20 ms */
    int rc = timer_register_event(&event, 20, 20, periodic_cb, NULL);
    assert(rc == 0);

    /* Advance 10 ticks (100 ms) -> should fire 5 times (ticks 2, 4, 6, 8, 10) */
    for (int i = 0; i < 10; i++) {
        timer_on_tick();
    }
    assert(periodic_counter == 5);
    assert(event.is_active);

    /* Cancel event */
    rc = timer_cancel_event(&event);
    assert(rc == 0);
    assert(!event.is_active);

    /* Advance 10 more ticks -> counter remains unchanged */
    for (int i = 0; i < 10; i++) {
        timer_on_tick();
    }
    assert(periodic_counter == 5);

    printf("[PASS] test_timer_periodic_events\n");
}

static void test_timer_cancel(void) {
    timer_init(100);
    one_shot_counter = 0;
    int ctx = 42;

    timer_event_t event;
    int rc = timer_register_event(&event, 100, 0, one_shot_cb, &ctx);
    assert(rc == 0);

    /* Cancel immediately before any tick */
    rc = timer_cancel_event(&event);
    assert(rc == 0);
    assert(!event.is_active);

    /* Advance 20 ticks (200 ms) */
    for (int i = 0; i < 20; i++) {
        timer_on_tick();
    }
    assert(one_shot_counter == 0);

    printf("[PASS] test_timer_cancel\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Timer Subsystem and 8254 PIT\n");
    test_timer_divisor_math();
    test_timer_monotonicity();
    test_timer_one_shot_event();
    test_timer_periodic_events();
    test_timer_cancel();
    printf("All timer unit tests passed successfully!\n");
    return 0;
}
