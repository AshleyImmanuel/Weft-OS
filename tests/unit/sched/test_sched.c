#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/sched.h"
#include "zefite/thread.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

void serial_puts(const char *str) {
    (void)str;
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static uint8_t host_heap_pool[128 * 1024] __attribute__((aligned(16)));

static void dummy_task(void *arg) {
    (void)arg;
}

static void test_sched_init_and_idle(void) {
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    thread_init_subsystem();

    int rc = sched_init();
    assert(rc == 0);

    thread_t *idle = sched_get_idle_thread();
    assert(idle != NULL);
    assert(kstrcmp(idle->name, "idle") == 0);
    assert(idle->priority == 0);
    assert(idle->state == THREAD_STATE_READY);
    assert(sched_get_ready_count() == 0);

    printf("[PASS] test_sched_init_and_idle\n");
}

static void test_sched_runqueue_fifo(void) {
    thread_t *t1 = thread_create("task_alpha", dummy_task, NULL, 4096);
    thread_t *t2 = thread_create("task_beta", dummy_task, NULL, 4096);
    thread_t *t3 = thread_create("task_gamma", dummy_task, NULL, 4096);

    assert(t1 != NULL && t2 != NULL && t3 != NULL);

    sched_add_thread(t1);
    sched_add_thread(t2);
    sched_add_thread(t3);

    assert(sched_get_ready_count() == 3);

    thread_t *main_th = thread_get_current();

    /* First yield switches from main_th to t1 (main_th queued at tail) */
    sched_yield();
    assert(thread_get_current() == t1);
    assert(t1->state == THREAD_STATE_RUNNING);

    /* Second yield: t1 goes to back of queue, t2 is dispatched */
    sched_yield();
    assert(thread_get_current() == t2);
    assert(t2->state == THREAD_STATE_RUNNING);
    assert(t1->state == THREAD_STATE_READY);

    /* Third yield: t2 goes to back, t3 is dispatched */
    sched_yield();
    assert(thread_get_current() == t3);
    assert(t3->state == THREAD_STATE_RUNNING);

    /* Fourth yield: t3 goes to back, main_th is dispatched */
    sched_yield();
    assert(thread_get_current() == main_th);
    assert(main_th->state == THREAD_STATE_RUNNING);

    /* Fifth yield: main_th goes to back, t1 is dispatched again */
    sched_yield();
    assert(thread_get_current() == t1);
    assert(t1->state == THREAD_STATE_RUNNING);

    /* Clean up threads */
    sched_remove_thread(t1);
    sched_remove_thread(t2);
    sched_remove_thread(t3);
    sched_remove_thread(main_th);
    thread_set_current(main_th);

    thread_destroy(t1);
    thread_destroy(t2);
    thread_destroy(t3);

    printf("[PASS] test_sched_runqueue_fifo\n");
}

static void test_sched_remove_thread(void) {
    thread_t *t_target = thread_create("to_remove", dummy_task, NULL, 4096);
    assert(t_target != NULL);

    size_t count_before = sched_get_ready_count();
    sched_add_thread(t_target);
    assert(sched_get_ready_count() == count_before + 1);

    sched_remove_thread(t_target);
    assert(sched_get_ready_count() == count_before);

    thread_destroy(t_target);
    printf("[PASS] test_sched_remove_thread\n");
}

static uint64_t mock_rsp0_last = 0;
static int mock_rsp0_calls = 0;

static void mock_rsp0_setter(uint64_t rsp0) {
    mock_rsp0_last = rsp0;
    mock_rsp0_calls++;
}

static void test_sched_rsp0_hook_updates_on_switch(void) {
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    thread_init_subsystem();
    assert(sched_init() == 0);

    thread_t *t1 = thread_create("rsp0_t1", dummy_task, NULL, 4096);
    thread_t *t2 = thread_create("rsp0_t2", dummy_task, NULL, 4096);
    assert(t1 != NULL && t2 != NULL);
    assert(t1->kernel_stack_top != 0 && (t1->kernel_stack_top & 0xFULL) == 0);
    assert(t2->kernel_stack_top != 0 && (t2->kernel_stack_top & 0xFULL) == 0);
    assert(t1->kernel_stack_top != t2->kernel_stack_top);

    const uint64_t fallback = 0xFFFF800000123000ULL;
    mock_rsp0_last = 0;
    mock_rsp0_calls = 0;
    sched_set_rsp0_hook(mock_rsp0_setter, fallback);

    sched_add_thread(t1);
    sched_add_thread(t2);

    /* Switching into t1 installs t1->kernel_stack_top */
    sched_yield();
    assert(thread_get_current() == t1);
    assert(mock_rsp0_last == t1->kernel_stack_top);

    /* Switching into t2 installs t2->kernel_stack_top */
    sched_yield();
    assert(thread_get_current() == t2);
    assert(mock_rsp0_last == t2->kernel_stack_top);

    /* Switching back to kernel_main_thread (kernel_stack_top == 0) restores fallback */
    sched_yield();
    assert(mock_rsp0_last == fallback);
    assert(mock_rsp0_calls >= 3);

    sched_set_rsp0_hook(NULL, 0);
    sched_remove_thread(t1);
    sched_remove_thread(t2);
    thread_destroy(t1);
    thread_destroy(t2);
    printf("[PASS] test_sched_rsp0_hook_updates_on_switch\n");
}

static void test_sched_empty_queue_yields_to_idle(void) {
    /* Set current thread to terminated or non-requeue state */
    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        curr->state = THREAD_STATE_TERMINATED;
    }

    sched_yield();

    /* When ready queue is empty, scheduler must dispatch idle thread */
    thread_t *active = thread_get_current();
    assert(active == sched_get_idle_thread());
    assert(active->state == THREAD_STATE_RUNNING);

    printf("[PASS] test_sched_empty_queue_yields_to_idle\n");
}

static void test_sched_null_defense(void) {
    sched_add_thread(NULL);
    sched_remove_thread(NULL);
    printf("[PASS] test_sched_null_defense\n");
}

static void test_sched_membership_and_deferred_reclaim(void) {
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    thread_init_subsystem();
    assert(sched_init() == 0);

    size_t heap_baseline = kmalloc_get_used_bytes();

    thread_t *t1 = thread_create("dup_t1", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    thread_t *t2 = thread_create("dup_t2", dummy_task, NULL, THREAD_MIN_STACK_SIZE);
    assert(t1 != NULL && t2 != NULL);

    /* Duplicate enqueue is rejected (SC02). */
    sched_add_thread(t1);
    sched_add_thread(t1);
    assert(sched_get_ready_count() == 1);

    /* Terminated or already-running threads cannot be added. */
    t2->state = THREAD_STATE_TERMINATED;
    sched_add_thread(t2);
    assert(sched_get_ready_count() == 1);

    /* If a queued thread becomes terminated before dispatch, yield skips it. */
    t1->state = THREAD_STATE_TERMINATED;
    thread_t *main_th = thread_get_current();
    main_th->state = THREAD_STATE_TERMINATED;
    sched_yield();
    assert(thread_get_current() == sched_get_idle_thread());
    assert(sched_get_ready_count() == 0);

    /* Deferred reclaim when destroying current thread must wait until switch away. */
    t2->state = THREAD_STATE_RUNNING;
    thread_set_current(t2);
    sched_reclaim_thread(t2);
    assert(t2->in_reap_queue == true);

    /* Destroy non-current t1 immediately, then yield off t2 so t2 is reaped. */
    sched_reclaim_thread(t1);
    sched_yield();
    assert(thread_get_current() == sched_get_idle_thread());
    assert(sched_reap_terminated() == 0);
    assert(kmalloc_get_used_bytes() == heap_baseline);

    printf("[PASS] test_sched_membership_and_deferred_reclaim\n");
}

int main(void) {
    printf("=== Zefite OS Cooperative Scheduler Unit Tests ===\n");
    test_sched_init_and_idle();
    test_sched_runqueue_fifo();
    test_sched_remove_thread();
    test_sched_rsp0_hook_updates_on_switch();
    test_sched_empty_queue_yields_to_idle();
    test_sched_null_defense();
    test_sched_membership_and_deferred_reclaim();
    printf("All Cooperative Scheduler tests PASSED successfully.\n");
    return 0;
}
