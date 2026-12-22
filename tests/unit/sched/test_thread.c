#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "zefite/thread.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

/* Serial stub for host tests */
void serial_puts(const char *str) {
    (void)str;
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static uint8_t host_heap_pool[128 * 1024] __attribute__((aligned(16)));

static int dummy_run_count = 0;
static void dummy_worker(void *arg) {
    int *val = (int *)arg;
    if (val) {
        *val += 10;
    }
    dummy_run_count++;
}

static void test_thread_subsystem_init(void) {
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));

    int rc = thread_init_subsystem();
    assert(rc == 0);

    thread_t *curr = thread_get_current();
    assert(curr != NULL);
    assert(curr->tid == 1);
    assert(curr->state == THREAD_STATE_RUNNING);
    assert(kstrcmp(curr->name, "kernel_main") == 0);
    assert(curr->priority == 10);

    printf("[PASS] test_thread_subsystem_init\n");
}

static void test_thread_create_and_layout(void) {
    int ctx = 100;
    thread_t *th = thread_create("worker_task", dummy_worker, &ctx, 8192);
    assert(th != NULL);
    assert(th->tid > 1);
    assert(th->state == THREAD_STATE_READY);
    assert(kstrcmp(th->name, "worker_task") == 0);
    assert(th->entry == dummy_worker);
    assert(th->arg == &ctx);
    assert(th->stack_base != NULL);
    assert(th->stack_size == 8192);

    /* Verify RSP is within the stack buffer range */
    uintptr_t stack_start = (uintptr_t)th->stack_base;
    uintptr_t stack_end = stack_start + th->stack_size;
    uintptr_t rsp_val = (uintptr_t)th->rsp;

    assert(rsp_val >= stack_start && rsp_val < stack_end);

    /* Verify trampoline address is placed at top of stack context (rip) */
    /* Context layout: rsi, rdi, r15, r14, r13, r12, rbx, rbp, rip */
    assert(th->rsp[8] == (uint64_t)thread_trampoline);

    thread_destroy(th);
    printf("[PASS] test_thread_create_and_layout\n");
}

static void test_thread_null_entry_defense(void) {
    thread_t *th = thread_create("null_worker", NULL, NULL, 4096);
    assert(th == NULL);

    /* Destroying NULL or kernel main thread must fail-closed safely */
    thread_destroy(NULL);
    thread_destroy(thread_get_current());

    printf("[PASS] test_thread_null_entry_defense\n");
}

static void test_thread_execution_simulation(void) {
    int task_val = 5;
    dummy_run_count = 0;

    thread_t *th = thread_create("exec_task", dummy_worker, &task_val, 4096);
    assert(th != NULL);

    thread_t *saved = thread_get_current();
    thread_set_current(th);
    assert(thread_get_current() == th);

    /* Simulate thread dispatch */
    th->entry(th->arg);
    assert(task_val == 15);
    assert(dummy_run_count == 1);

    thread_set_current(saved);
    thread_destroy(th);

    printf("[PASS] test_thread_execution_simulation\n");
}

static void test_thread_multiple_instances(void) {
    thread_t *threads[8];

    for (int i = 0; i < 8; i++) {
        char name[16] = "thread_";
        name[7] = (char)('0' + i);
        name[8] = '\0';

        threads[i] = thread_create(name, dummy_worker, NULL, 4096);
        assert(threads[i] != NULL);
        if (i > 0) {
            assert(threads[i]->tid > threads[i - 1]->tid);
            /* Ensure stacks do not overlap */
            uintptr_t prev_base = (uintptr_t)threads[i - 1]->stack_base;
            uintptr_t curr_base = (uintptr_t)threads[i]->stack_base;
            assert(curr_base >= prev_base + 4096 || prev_base >= curr_base + 4096);
        }
    }

    for (int i = 0; i < 8; i++) {
        thread_destroy(threads[i]);
    }

    printf("[PASS] test_thread_multiple_instances\n");
}

static void test_thread_min_stack_and_abi_frame(void) {
    /* Small nonzero stack sizes below THREAD_MIN_STACK_SIZE must be rejected. */
    assert(thread_create("tiny_1", dummy_worker, NULL, 1) == NULL);
    assert(thread_create("tiny_512", dummy_worker, NULL, 512) == NULL);
    assert(thread_create("tiny_edge", dummy_worker, NULL, THREAD_MIN_STACK_SIZE - 1U) == NULL);

    thread_t *th = thread_create("abi_ok", dummy_worker, NULL, THREAD_MIN_STACK_SIZE);
    assert(th != NULL);
    assert((th->kernel_stack_top & 0xFULL) == 0ULL);

    /* Upon ret into thread_trampoline, RSP points to rsp[9] (caller_ret) and
       must satisfy (RSP % 16) == 8 with 32 bytes of shadow space above it. */
    uintptr_t entry_rsp = (uintptr_t)&th->rsp[9];
    uintptr_t shadow_end = (uintptr_t)&th->rsp[13] + sizeof(uint64_t);
    uintptr_t buf_start = (uintptr_t)th->stack_base;
    uintptr_t buf_end = buf_start + th->stack_size;

    assert(th->rsp[8] == (uint64_t)thread_trampoline);
    assert((entry_rsp & 0xFULL) == 8ULL);
    assert(shadow_end <= buf_end && (uintptr_t)th->rsp >= buf_start);

    thread_destroy(th);
    printf("[PASS] test_thread_min_stack_and_abi_frame\n");
}

/* AU01 / SC04 regression: 32-bit TID wrap exhaustion fails closed without
   assigning THREAD_INVALID_TID or leaking stack/TCB allocations. */
static void test_thread_tid_exhaustion(void) {
    thread_set_next_tid_for_test(0xFFFFFFFFU);

    size_t free_before = kmalloc_get_free_bytes();
    thread_t *last = thread_create("tid_max", dummy_worker, NULL, THREAD_MIN_STACK_SIZE);
    assert(last != NULL);
    assert(last->tid == 0xFFFFFFFFU);

    size_t free_before_refused = kmalloc_get_free_bytes();
    assert(thread_create("tid_wrap", dummy_worker, NULL, THREAD_MIN_STACK_SIZE) == NULL);
    assert(kmalloc_get_free_bytes() == free_before_refused);

    thread_destroy(last);
    assert(kmalloc_get_free_bytes() == free_before);

    /* Restore normal TID sequence for any subsequent test. */
    thread_set_next_tid_for_test(100U);
    printf("[PASS] test_thread_tid_exhaustion\n");
}

int main(void) {
    printf("=== Zefite OS Thread Subsystem Unit Tests ===\n");
    test_thread_subsystem_init();
    test_thread_create_and_layout();
    test_thread_null_entry_defense();
    test_thread_execution_simulation();
    test_thread_multiple_instances();
    test_thread_min_stack_and_abi_frame();
    test_thread_tid_exhaustion();
    printf("All Thread Subsystem tests PASSED successfully.\n");
    return 0;
}
