#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/sched.h"
#include "zefite/thread.h"
#include "zefite/timer.h"
#include "zefite/irq.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

void serial_puts(const char *str) {
    (void)str;
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static uint8_t host_heap_pool[128 * 1024] __attribute__((aligned(16)));

static void dummy_worker(void *arg) {
    (void)arg;
}

static void setup_test_env(void) {
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    thread_init_subsystem();
    sched_init();
}

static void test_preemption_time_slice_countdown(void) {
    setup_test_env();

    thread_t *t_a = thread_create("thread_a", dummy_worker, NULL, 4096);
    thread_t *t_b = thread_create("thread_b", dummy_worker, NULL, 4096);
    assert(t_a != NULL && t_b != NULL);

    sched_add_thread(t_a);
    sched_add_thread(t_b);

    /* Dispatch t_a */
    sched_yield();
    assert(thread_get_current() == t_a);
    assert(t_a->state == THREAD_STATE_RUNNING);
    assert(t_a->time_slice_remaining == SCHED_DEFAULT_QUANTUM);

    /* Simulate 4 ticks: t_a should still be running */
    for (int i = 1; i <= 4; i++) {
        sched_on_timer_tick();
        assert(thread_get_current() == t_a);
        assert(t_a->time_slice_remaining == SCHED_DEFAULT_QUANTUM - (uint32_t)i);
        assert(t_a->runtime_ticks == (uint64_t)i);
    }

    /* 5th tick: quantum expires, preemption switch occurs to t_b */
    sched_on_timer_tick();
    assert(thread_get_current() == t_b);
    assert(t_b->state == THREAD_STATE_RUNNING);
    assert(t_a->state == THREAD_STATE_READY);
    assert(t_b->time_slice_remaining == SCHED_DEFAULT_QUANTUM);

    /* Clean up */
    sched_remove_thread(t_a);
    sched_remove_thread(t_b);
    thread_destroy(t_a);
    thread_destroy(t_b);

    printf("[PASS] test_preemption_time_slice_countdown\n");
}

static void test_preemption_disable_flag(void) {
    setup_test_env();

    thread_t *t_a = thread_create("no_preempt_a", dummy_worker, NULL, 4096);
    thread_t *t_b = thread_create("no_preempt_b", dummy_worker, NULL, 4096);
    assert(t_a != NULL && t_b != NULL);

    sched_add_thread(t_a);
    sched_add_thread(t_b);

    sched_yield();
    assert(thread_get_current() == t_a);

    sched_set_preemption_enabled(false);
    assert(!sched_is_preemption_enabled());

    /* Advance 10 ticks: t_a must NOT be preempted */
    for (int i = 0; i < 10; i++) {
        sched_on_timer_tick();
        assert(thread_get_current() == t_a);
    }

    sched_set_preemption_enabled(true);
    assert(sched_is_preemption_enabled());

    /* Clean up */
    sched_remove_thread(t_a);
    sched_remove_thread(t_b);
    thread_destroy(t_a);
    thread_destroy(t_b);

    printf("[PASS] test_preemption_disable_flag\n");
}

static void test_preemption_single_thread_lonely(void) {
    setup_test_env();

    thread_t *solo = thread_create("solo_runner", dummy_worker, NULL, 4096);
    assert(solo != NULL);

    sched_add_thread(solo);

    /* Terminate main thread so it is not re-queued */
    thread_t *main_th = thread_get_current();
    main_th->state = THREAD_STATE_TERMINATED;

    sched_yield();
    assert(thread_get_current() == solo);
    assert(sched_get_ready_count() == 0);

    /* With no other threads in ready queue, ticks should not switch away */
    for (int i = 0; i < 20; i++) {
        sched_on_timer_tick();
        assert(thread_get_current() == solo);
    }

    thread_destroy(solo);

    printf("[PASS] test_preemption_single_thread_lonely\n");
}

static int irq_mock_eoi_count = 0;
static int irq_mock_handler_count = 0;
static thread_t *irq_mock_eoi_observed_thread = NULL;
static char irq_preempt_trace[32];
static size_t irq_preempt_trace_len = 0;

static void irq_mock_send_eoi(uint8_t irq) {
    (void)irq;
    irq_mock_eoi_count++;
    irq_mock_eoi_observed_thread = thread_get_current();
    if (irq_preempt_trace_len < sizeof(irq_preempt_trace)) {
        irq_preempt_trace[irq_preempt_trace_len++] = 'E';
    }
}

static const interrupt_controller_t irq_mock_ctrl = {
    .name = "Preempt Test Mock Ctrl",
    .init = NULL,
    .enable_irq = NULL,
    .disable_irq = NULL,
    .send_eoi = irq_mock_send_eoi,
    .is_spurious = NULL,
};

static void irq_mock_timer_handler(const struct interrupt_frame *frame) {
    (void)frame;
    irq_mock_handler_count++;
    if (irq_preempt_trace_len < sizeof(irq_preempt_trace)) {
        irq_preempt_trace[irq_preempt_trace_len++] = 'H';
    }
    timer_on_tick();
}

static void test_preemption_deferred_until_after_eoi(void) {
    setup_test_env();
    timer_init(100);
    /* sched_init() registered tick + resched hooks; wire mock controller for IRQ 0 */
    irq_set_controller(&irq_mock_ctrl);
    irq_init();
    assert(irq_register_handler(0, irq_mock_timer_handler) == 0);

    thread_t *main_th = thread_get_current();
    thread_t *t_a = thread_create("irq_peer_a", dummy_worker, NULL, 4096);
    thread_t *t_b = thread_create("irq_peer_b", dummy_worker, NULL, 4096);
    assert(main_th != NULL && t_a != NULL && t_b != NULL);

    sched_add_thread(t_a);
    sched_add_thread(t_b);
    sched_yield();
    assert(thread_get_current() == t_a);

    irq_mock_eoi_count = 0;
    irq_mock_handler_count = 0;
    irq_mock_eoi_observed_thread = NULL;
    irq_preempt_trace_len = 0;

    struct interrupt_frame frame0 = {0};
    frame0.int_no = IRQ_BASE_VECTOR + 0;

    /* Ticks 1..4: handler -> EOI, no switch yet */
    for (int i = 0; i < SCHED_DEFAULT_QUANTUM - 1; i++) {
        irq_dispatch(&frame0);
        assert(thread_get_current() == t_a);
        assert(irq_mock_eoi_observed_thread == t_a);
    }

    /* Tick 5: quantum expires -> 1. handler (t_a), 2. EOI (still t_a), 3. switch to t_b */
    irq_preempt_trace_len = 0;
    irq_dispatch(&frame0);
    assert(irq_mock_handler_count == SCHED_DEFAULT_QUANTUM);
    assert(irq_mock_eoi_count == SCHED_DEFAULT_QUANTUM);
    assert(irq_mock_eoi_observed_thread == t_a);
    assert(thread_get_current() == t_b);
    assert(irq_preempt_trace_len == 2);
    assert(irq_preempt_trace[0] == 'H');
    assert(irq_preempt_trace[1] == 'E');

    /* Repeated ticks continue rotating t_b -> main_th -> t_a, always switching after EOI */
    for (int i = 0; i < SCHED_DEFAULT_QUANTUM - 1; i++) {
        irq_dispatch(&frame0);
        assert(thread_get_current() == t_b);
        assert(irq_mock_eoi_observed_thread == t_b);
    }
    irq_dispatch(&frame0);
    assert(irq_mock_eoi_count == SCHED_DEFAULT_QUANTUM * 2);
    assert(irq_mock_eoi_observed_thread == t_b);
    assert(thread_get_current() == main_th);

    for (int i = 0; i < SCHED_DEFAULT_QUANTUM - 1; i++) {
        irq_dispatch(&frame0);
        assert(thread_get_current() == main_th);
        assert(irq_mock_eoi_observed_thread == main_th);
    }
    irq_dispatch(&frame0);
    assert(irq_mock_eoi_count == SCHED_DEFAULT_QUANTUM * 3);
    assert(irq_mock_eoi_observed_thread == main_th);
    assert(thread_get_current() == t_a);

    irq_unregister_handler(0);
    irq_set_controller(NULL);
    sched_remove_thread(t_a);
    sched_remove_thread(t_b);
    thread_destroy(t_a);
    thread_destroy(t_b);

    printf("[PASS] test_preemption_deferred_until_after_eoi\n");
}

int main(void) {
    printf("=== Zefite OS Preemptive Scheduler Unit Tests ===\n");
    test_preemption_time_slice_countdown();
    test_preemption_disable_flag();
    test_preemption_single_thread_lonely();
    test_preemption_deferred_until_after_eoi();
    printf("All Preemptive Scheduler tests PASSED successfully.\n");
    return 0;
}
