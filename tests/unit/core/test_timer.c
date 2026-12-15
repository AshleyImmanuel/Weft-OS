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

/* PIT stub for host testing without hardware ports: mirrors the real
   pit_init contract of returning the effective on-wire rate. */
uint32_t pit_init(uint32_t frequency_hz) {
    return pit_effective_frequency_hz(pit_compute_divisor(frequency_hz));
}

static void test_timer_divisor_math(void) {
    assert(pit_compute_divisor(100) == 11931);
    assert(pit_compute_divisor(1000) == 1193);
    assert(pit_compute_divisor(0) == 0xFFFF);
    assert(pit_compute_divisor(10) == 0xFFFF); /* < 18 Hz clamped */
    assert(pit_compute_divisor(2000000) == 1);  /* > base freq clamped to 1 */

    printf("[PASS] test_timer_divisor_math\n");
}

static void test_timer_effective_rate(void) {
    /* The programmed divisor, not the request, defines the on-wire rate. */
    assert(pit_effective_frequency_hz(0) == 0);
    assert(pit_effective_frequency_hz(1) == 1193182);
    assert(pit_effective_frequency_hz(1193) == 1000);    /* requested 1000 Hz */
    assert(pit_effective_frequency_hz(11931) == 100);    /* requested 100 Hz */
    assert(pit_effective_frequency_hz(1165) == 1024);    /* requested 1024 Hz */
    assert(pit_effective_frequency_hz(0xFFFF) == 18);    /* saturating divisor */

    /* Divisor and effective rate always describe the same hardware clock. */
    for (uint32_t req = 19; req <= 1000; req += 13) {
        uint16_t div = pit_compute_divisor(req);
        uint32_t eff = pit_effective_frequency_hz(div);
        assert(eff >= 1);
        uint64_t low = (uint64_t)PIT_BASE_FREQ / (div + 1U) + 1U;
        uint64_t high = (uint64_t)PIT_BASE_FREQ / div + 1U;
        assert((uint64_t)eff >= low && (uint64_t)eff <= high);
    }

    printf("[PASS] test_timer_effective_rate\n");
}

static void test_timer_programmed_rate_uptime(void) {
    /* 1024 Hz requested -> divisor 1165 -> on-wire 1024.192 Hz. After
       102419 ticks the exact conversion reads 100000 ms; the integer-Hz
       conversion would read 100018 ms (18 ms of drift per 100 s). */
    uint16_t div = pit_compute_divisor(1024);
    assert(div == 1165);
    assert(timer_ticks_to_uptime_ms_divisor(102419, div) == 100000);
    assert(timer_ticks_to_uptime_ms(102419, 1024) == 100018);
    assert(timer_ticks_to_uptime_ms_divisor(0, div) == 0);
    assert(timer_ticks_to_uptime_ms_divisor(100, 0) == 0);

    /* timer_get_uptime_ms uses the programmed rate through timer_init. */
    timer_init(1024);
    assert(timer_get_frequency() == 1024);
    for (int i = 0; i < 102419; i++) {
        timer_on_tick();
    }
    assert(timer_get_ticks() == 102419);
    assert(timer_get_uptime_ms() == 100000);

    /* Clamped request: 10 Hz cannot be programmed; the subsystem reports
       and converts at the effective saturating rate (~18.2 Hz). */
    timer_init(10);
    assert(timer_get_frequency() == 18);
    for (int i = 0; i < 182; i++) {
        timer_on_tick();
    }
    assert(timer_get_uptime_ms() == 9996);

    timer_init(100);
    printf("[PASS] test_timer_programmed_rate_uptime\n");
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

static timer_event_t *cb_self_ev = NULL;
static int cb_self_count = 0;

static void self_cancel_cb(void *context) {
    (void)context;
    cb_self_count++;
    assert(timer_cancel_event(cb_self_ev) == 0);
}

static timer_event_t *cb_victim_ev = NULL;
static int cb_canceller_count = 0;
static int cb_victim_count = 0;
static int cb_survivor_count = 0;

static void peer_canceller_cb(void *context) {
    (void)context;
    cb_canceller_count++;
    assert(timer_cancel_event(cb_victim_ev) == 0);
}

static void peer_victim_cb(void *context) {
    (void)context;
    cb_victim_count++;
}

static void peer_survivor_cb(void *context) {
    (void)context;
    cb_survivor_count++;
}

static timer_event_t *cb_rereg_ev = NULL;
static int cb_rereg_count = 0;
static uint64_t cb_rereg_delay_ms = 20;

static void self_reregister_cb(void *context) {
    (void)context;
    cb_rereg_count++;
    if (cb_rereg_count == 1) {
        assert(timer_register_event(cb_rereg_ev, cb_rereg_delay_ms, 0, self_reregister_cb, NULL) == 0);
    }
}

static void test_timer_duplicate_and_oneshot_unlink(void) {
    timer_init(100);
    one_shot_counter = 0;
    int ctx = 42;

    timer_event_t ev;
    assert(timer_register_event(&ev, 10, 0, one_shot_cb, &ctx) == 0);
    assert(timer_register_event(&ev, 20, 0, one_shot_cb, &ctx) == -1);
    assert(ev.is_active);

    timer_on_tick();
    assert(one_shot_counter == 1);
    assert(!ev.is_active);
    assert(ev.next == NULL);

    /* Expired one-shot was unlinked, so re-registering the same node succeeds */
    assert(timer_register_event(&ev, 20, 0, one_shot_cb, &ctx) == 0);
    assert(ev.is_active);
    timer_on_tick();
    assert(one_shot_counter == 1);
    timer_on_tick();
    assert(one_shot_counter == 2);
    assert(!ev.is_active);
    assert(ev.next == NULL);

    printf("[PASS] test_timer_duplicate_and_oneshot_unlink\n");
}

static void test_timer_callback_self_and_peer_cancel(void) {
    timer_init(100);

    timer_event_t survivor;
    timer_event_t self_periodic;
    timer_event_t victim;
    timer_event_t canceller;

    cb_self_count = 0;
    cb_canceller_count = 0;
    cb_victim_count = 0;
    cb_survivor_count = 0;
    cb_self_ev = &self_periodic;
    cb_victim_ev = &victim;

    /* Registration pushes to list head: dispatch order will evaluate canceller -> victim -> self_periodic -> survivor */
    assert(timer_register_event(&survivor, 10, 0, peer_survivor_cb, NULL) == 0);
    assert(timer_register_event(&self_periodic, 10, 10, self_cancel_cb, NULL) == 0);
    assert(timer_register_event(&victim, 10, 0, peer_victim_cb, NULL) == 0);
    assert(timer_register_event(&canceller, 10, 0, peer_canceller_cb, NULL) == 0);

    timer_on_tick();

    assert(cb_canceller_count == 1);
    assert(cb_victim_count == 0);
    assert(cb_self_count == 1);
    assert(cb_survivor_count == 1);
    assert(!victim.is_active && victim.next == NULL);
    assert(!self_periodic.is_active && self_periodic.next == NULL);
    assert(!survivor.is_active && survivor.next == NULL);
    assert(!canceller.is_active && canceller.next == NULL);

    /* Subsequent ticks must not re-fire the self-cancelled periodic event */
    timer_on_tick();
    assert(cb_self_count == 1);
    assert(cb_victim_count == 0);

    printf("[PASS] test_timer_callback_self_and_peer_cancel\n");
}

static void test_timer_callback_self_reregister(void) {
    timer_init(100);

    timer_event_t ev;
    timer_event_t survivor;
    cb_rereg_ev = &ev;
    cb_rereg_count = 0;
    cb_rereg_delay_ms = 20;
    cb_survivor_count = 0;

    assert(timer_register_event(&survivor, 10, 0, peer_survivor_cb, NULL) == 0);
    assert(timer_register_event(&ev, 10, 0, self_reregister_cb, NULL) == 0);

    timer_on_tick(); /* tick 1 (10 ms): ev fires, re-registers for +20 ms (tick 3); survivor also fires */
    assert(cb_rereg_count == 1);
    assert(cb_survivor_count == 1);
    assert(ev.is_active);

    timer_on_tick(); /* tick 2 (20 ms): not yet due */
    assert(cb_rereg_count == 1);

    timer_on_tick(); /* tick 3 (30 ms): re-registered ev fires */
    assert(cb_rereg_count == 2);
    assert(!ev.is_active);
    assert(ev.next == NULL);

    /* Self re-register with delay_ms == 0 must not double-fire in the same timer_on_tick call */
    cb_rereg_count = 0;
    cb_rereg_delay_ms = 0;
    assert(timer_register_event(&ev, 0, 0, self_reregister_cb, NULL) == 0);
    timer_on_tick();
    assert(cb_rereg_count == 1);
    timer_on_tick();
    assert(cb_rereg_count == 2);

    printf("[PASS] test_timer_callback_self_reregister\n");
}

static void test_timer_overflow_guards(void) {
    uint64_t ticks = 0;
    assert(timer_ms_to_ticks(0, 100, &ticks) == 0 && ticks == 0);
    assert(timer_ms_to_ticks(50, 100, &ticks) == 0 && ticks == 5);
    assert(timer_ms_to_ticks(1, 0, &ticks) == -1);
    assert(timer_ms_to_ticks(1, 100, NULL) == -1);
    assert(timer_ms_to_ticks(UINT64_MAX, 2000, &ticks) == -1);

    /* Uptime conversion beyond UINT64_MAX / 1000 ticks must not wrap */
    uint64_t large_ticks = (UINT64_MAX / 1000ULL) + 5000ULL;
    assert(timer_ticks_to_uptime_ms(large_ticks, 1000) == large_ticks);
    assert(timer_ticks_to_uptime_ms(UINT64_MAX, 100) == UINT64_MAX);
    assert(timer_ticks_to_uptime_ms(100, 0) == 0);

    /* Sleep deadline saturates at UINT64_MAX instead of wrapping */
    assert(timer_compute_sleep_deadline(UINT64_MAX - 10ULL, 100ULL) == UINT64_MAX);
    assert(timer_compute_sleep_deadline(500ULL, 250ULL) == 750ULL);
    timer_sleep_ms(0);

    /* Event registration rejects conversion and tick-addition overflow */
    timer_init(2000);
    timer_event_t ev;
    assert(timer_register_event(&ev, UINT64_MAX, 0, one_shot_cb, NULL) == -1);
    assert(timer_register_event(&ev, 10, UINT64_MAX, periodic_cb, NULL) == -1);

    timer_init(1000);
    int ctx = 42;
    assert(timer_register_event(&ev, UINT64_MAX, 0, one_shot_cb, &ctx) == 0);
    assert(timer_cancel_event(&ev) == 0);

    timer_on_tick(); /* monotonic_ticks = 1; monotonic_ticks + UINT64_MAX must fail */
    assert(timer_register_event(&ev, UINT64_MAX, 0, one_shot_cb, &ctx) == -1);

    printf("[PASS] test_timer_overflow_guards\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Timer Subsystem and 8254 PIT\n");
    test_timer_divisor_math();
    test_timer_effective_rate();
    test_timer_monotonicity();
    test_timer_programmed_rate_uptime();
    test_timer_one_shot_event();
    test_timer_periodic_events();
    test_timer_cancel();
    test_timer_duplicate_and_oneshot_unlink();
    test_timer_callback_self_and_peer_cancel();
    test_timer_callback_self_reregister();
    test_timer_overflow_guards();
    printf("All timer unit tests passed successfully!\n");
    return 0;
}
