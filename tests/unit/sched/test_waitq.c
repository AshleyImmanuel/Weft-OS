#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/sched.h"
#include "zefite/sched/waitq.h"
#include "zefite/thread.h"
#include "zefite/errno.h"
#include "zefite/timer.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

void serial_puts(const char *str) {
    (void)str;
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static uint8_t host_heap_pool[256 * 1024] __attribute__((aligned(16)));

static void dummy_task(void *arg) {
    (void)arg;
}

static void setup(void) {
    static bool initialized = false;
    if (!initialized) {
        kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
        thread_init_subsystem();
        assert(sched_init() == 0);
        timer_init(1000);
        initialized = true;
    }
    sched_set_preemption_enabled(true);
    sched_reap_terminated();
}

static void test_wait_queue_init(void) {
    setup();

    wait_queue_t wq;
    wait_queue_init(&wq);
    assert(wq.head == NULL);
    assert(wq.tail == NULL);
    assert(wait_queue_dequeue_one(&wq) == NULL);
    assert(wait_queue_wake_one(&wq) == 0);
    assert(wait_queue_wake_all(&wq) == 0);

    printf("[PASS] test_wait_queue_init\n");
}

static void test_prepare_blocks_and_wake_reads_queue(void) {
    setup();
    sched_host_set_blocking_enabled(true);

    wait_queue_t wq;
    wait_queue_init(&wq);

    thread_t *waiter = thread_create("waiter", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(waiter != NULL);

    thread_t *saved = thread_get_current();
    thread_set_current(waiter);

    assert(wait_queue_prepare_to_wait(&wq) == 0);
    assert(waiter->state == THREAD_STATE_BLOCKED);
    assert(waiter->wait_queue == &wq);
    assert(wq.head == waiter && wq.tail == waiter);
    assert(waiter->wait_next == NULL);

    /* Double prepare must be rejected, not corrupt the queue. */
    assert(wait_queue_prepare_to_wait(&wq) == -EINVAL);

    thread_t *other = thread_create("other", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(other != NULL);
    thread_set_current(other);
    assert(wait_queue_wake_one(&wq) == 1);
    assert(waiter->state == THREAD_STATE_READY);
    assert(waiter->wait_queue == NULL);
    assert(waiter->in_ready_queue == true);
    assert(wq.head == NULL && wq.tail == NULL);
    assert(sched_get_ready_count() == 1);

    thread_set_current(saved);
    sched_host_set_blocking_enabled(false);

    /* Drain the ready queue and reclaim test threads. */
    sched_reclaim_thread(waiter);
    sched_reclaim_thread(other);
    sched_reap_terminated();

    printf("[PASS] test_prepare_blocks_and_wake_reads_queue\n");
}

static void test_cancel_prepare_restores_running(void) {
    setup();
    sched_host_set_blocking_enabled(true);

    wait_queue_t wq;
    wait_queue_init(&wq);

    thread_t *waiter = thread_create("cancel_waiter", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(waiter != NULL);

    thread_t *saved = thread_get_current();
    thread_set_current(waiter);

    assert(wait_queue_prepare_to_wait(&wq) == 0);
    assert(waiter->state == THREAD_STATE_BLOCKED);

    wait_queue_cancel_prepare(&wq);
    assert(waiter->state == THREAD_STATE_RUNNING);
    assert(waiter->wait_queue == NULL);
    assert(wq.head == NULL && wq.tail == NULL);
    assert(sched_get_ready_count() == 0);

    thread_set_current(saved);
    sched_host_set_blocking_enabled(false);
    sched_reclaim_thread(waiter);
    sched_reap_terminated();

    printf("[PASS] test_cancel_prepare_restores_running\n");
}

static void test_wake_skips_terminated_waiters(void) {
    setup();
    sched_host_set_blocking_enabled(true);

    wait_queue_t wq;
    wait_queue_init(&wq);

    thread_t *dead = thread_create("dead_waiter", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    thread_t *live = thread_create("live_waiter", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(dead != NULL && live != NULL);

    thread_t *saved = thread_get_current();

    thread_set_current(dead);
    assert(wait_queue_prepare_to_wait(&wq) == 0);
    thread_set_current(live);
    assert(wait_queue_prepare_to_wait(&wq) == 0);

    /* The dead waiter is terminated while still linked: a wake must unlink
       it without making it schedulable, then reach the live waiter. */
    dead->state = THREAD_STATE_TERMINATED;
    thread_set_current(saved);

    assert(wait_queue_wake_one(&wq) == 0);
    assert(dead->state == THREAD_STATE_TERMINATED);
    assert(dead->wait_queue == NULL);
    assert(dead->in_ready_queue == false);

    assert(wait_queue_wake_one(&wq) == 1);
    assert(live->state == THREAD_STATE_READY);
    assert(live->wait_queue == NULL);

    sched_host_set_blocking_enabled(false);
    sched_reclaim_thread(dead);
    sched_reclaim_thread(live);
    sched_reap_terminated();

    printf("[PASS] test_wake_skips_terminated_waiters\n");
}

static void test_timeout_wakes_blocked_thread(void) {
    setup();
    sched_host_set_blocking_enabled(true);
    /* Keep the tick handler from preempting while we drive ticks. */
    sched_set_preemption_enabled(false);

    wait_queue_t wq;
    wait_queue_init(&wq);

    thread_t *waiter = thread_create("timeout_waiter", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(waiter != NULL);

    thread_t *saved = thread_get_current();
    thread_set_current(waiter);

    assert(wait_queue_prepare_to_wait(&wq) == 0);
    assert(waiter->state == THREAD_STATE_BLOCKED);
    thread_set_current(saved);

    assert(wait_queue_arm_timeout(waiter, 5) == 0);

    /* Four ticks must not fire the five-millisecond deadline. */
    for (int i = 0; i < 4; i++) {
        timer_on_tick();
    }
    assert(waiter->state == THREAD_STATE_BLOCKED);
    assert(waiter->wait_queue == &wq);

    timer_on_tick();
    assert(waiter->state == THREAD_STATE_READY);
    assert(waiter->wait_queue == NULL);
    assert(wq.head == NULL && wq.tail == NULL);
    assert(sched_get_ready_count() == 1);

    wait_queue_disarm_timeout(waiter);
    sched_host_set_blocking_enabled(false);
    sched_reclaim_thread(waiter);
    sched_reap_terminated();

    printf("[PASS] test_timeout_wakes_blocked_thread\n");
}

static void test_timed_sleep_block_expires(void) {
    setup();
    sched_host_set_blocking_enabled(true);
    sched_set_preemption_enabled(false);

    thread_t *saved = thread_get_current();

    /* Host pseudo-yield: sched_block_timed parks the current thread
       BLOCKED and returns without a real switch, disarming the deadline
       on its way out (on hardware the switch away is real and the tick
       interrupt performs the wake). Assert the parked state, then drive
       the deadline wake explicitly. */
    assert(sched_block_timed(3) == 0);
    assert(saved->state == THREAD_STATE_BLOCKED);
    assert(saved->wait_queue == NULL);

    sched_wake_thread(saved);
    assert(saved->state == THREAD_STATE_READY);

    thread_set_current(saved);
    saved->state = THREAD_STATE_RUNNING;
    sched_remove_thread(saved);

    sched_host_set_blocking_enabled(false);

    printf("[PASS] test_timed_sleep_block_expires\n");
}

static void test_sched_block_disallowed_on_host_by_default(void) {
    setup();

    wait_queue_t wq;
    wait_queue_init(&wq);

    /* Production host callers must observe the historical non-blocking
       contract: prepare refuses with -EWOULDBLOCK and never links. */
    assert(wait_queue_prepare_to_wait(&wq) == -EWOULDBLOCK);
    assert(wq.head == NULL && wq.tail == NULL);
    assert(thread_get_current()->state == THREAD_STATE_RUNNING);
    assert(sched_block_timed(5) == -EWOULDBLOCK);

    printf("[PASS] test_sched_block_disallowed_on_host_by_default\n");
}

static void test_woken_thread_redispatches_as_running(void) {
    setup();
    sched_host_set_blocking_enabled(true);

    wait_queue_t wq;
    wait_queue_init(&wq);

    thread_t *waiter = thread_create("woken_runner", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(waiter != NULL);

    thread_t *saved = thread_get_current();
    thread_set_current(waiter);
    assert(wait_queue_prepare_to_wait(&wq) == 0);
    thread_set_current(saved);

    /* Wake before the yield: the thread is READY and queued while still
       the running context; its yield must re-enter RUNNING (next==curr
       dispatch) instead of stranding it outside the run queue. */
    assert(wait_queue_wake_one(&wq) == 1);
    thread_set_current(waiter);
    sched_yield();
    assert(waiter->state == THREAD_STATE_RUNNING);
    assert(waiter->in_ready_queue == false);

    thread_set_current(saved);
    sched_host_set_blocking_enabled(false);
    sched_reclaim_thread(waiter);
    sched_reap_terminated();

    printf("[PASS] test_woken_thread_redispatches_as_running\n");
}

int main(void) {
    test_wait_queue_init();
    test_sched_block_disallowed_on_host_by_default();
    test_prepare_blocks_and_wake_reads_queue();
    test_cancel_prepare_restores_running();
    test_wake_skips_terminated_waiters();
    test_timeout_wakes_blocked_thread();
    test_timed_sleep_block_expires();
    test_woken_thread_redispatches_as_running();
    printf("unit_tests_waitq: all tests passed\n");
    return 0;
}
