#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}
void serial_put_dec(uint64_t val) {
    (void)val;
}
void serial_write(const char *buf, size_t len) {
    (void)buf;
    (void)len;
}
void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[256 * 1024] __attribute__((aligned(16)));

static void setup_test_environment(void) {
    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init();
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
}

static void test_process_init(void) {
    setup_test_environment();

    process_t *kproc = process_get_kernel_process();
    assert(kproc != NULL);
    assert(kproc->pid == PROCESS_KERNEL_PID);
    assert(strcmp(kproc->name, "kernel") == 0);
    assert(kproc->state == PROCESS_STATE_RUNNING);
    assert(kproc->aspace != NULL);
    assert(kproc->aspace == aspace_get_kernel());
    assert(process_get_current() == kproc);
    assert(process_lookup(0) == kproc);
    assert(process_get_count() == 1);

    printf("[PASS] test_process_init\n");
}

static void test_process_create_and_lookup(void) {
    setup_test_environment();

    process_t *kproc = process_get_kernel_process();
    process_t *p1 = process_create("worker_alpha", kproc, NULL);
    assert(p1 != NULL);
    assert(p1->pid == 1);
    assert(strcmp(p1->name, "worker_alpha") == 0);
    assert(p1->state == PROCESS_STATE_READY);
    assert(p1->parent == kproc);
    assert(p1->aspace != NULL);
    assert(p1->aspace != aspace_get_kernel());
    assert(process_lookup(1) == p1);
    assert(process_get_count() == 2);

    process_t *p2 = process_create("worker_beta", kproc, NULL);
    assert(p2 != NULL);
    assert(p2->pid == 2);
    assert(p2->aspace != p1->aspace);
    assert(process_lookup(2) == p2);
    assert(process_get_count() == 3);

    /* Lookup non-existent */
    assert(process_lookup(999) == NULL);
    assert(process_lookup(PROCESS_MAX_COUNT + 10) == NULL);

    /* Clean up */
    process_destroy(p1);
    process_destroy(p2);
    assert(process_get_count() == 1);

    printf("[PASS] test_process_create_and_lookup\n");
}

static void dummy_thread_fn(void *arg) {
    (void)arg;
}

static void test_process_thread_ownership(void) {
    setup_test_environment();

    process_t *proc = process_create("multi_thread_proc", NULL, NULL);
    assert(proc != NULL);
    assert(proc->thread_count == 0);

    thread_t *t1 = thread_create("worker_t1", dummy_thread_fn, NULL, THREAD_DEFAULT_STACK_SIZE);
    thread_t *t2 = thread_create("worker_t2", dummy_thread_fn, NULL, THREAD_DEFAULT_STACK_SIZE);
    assert(t1 != NULL && t2 != NULL);

    int rc1 = process_add_thread(proc, t1);
    assert(rc1 == 0);
    assert(t1->process == proc);
    assert(proc->thread_count == 1);

    int rc2 = process_add_thread(proc, t2);
    assert(rc2 == 0);
    assert(t2->process == proc);
    assert(proc->thread_count == 2);

    /* Verify list traversal */
    assert(proc->threads == t2);
    assert(t2->proc_next == t1);
    assert(t1->proc_next == NULL);

    /* Remove thread 2 */
    int rm_rc = process_remove_thread(proc, t2);
    assert(rm_rc == 0);
    assert(proc->thread_count == 1);
    assert(proc->threads == t1);
    assert(t2->process == NULL);

    /* Remove thread 1 */
    rm_rc = process_remove_thread(proc, t1);
    assert(rm_rc == 0);
    assert(proc->thread_count == 0);
    assert(proc->threads == NULL);

    process_destroy(proc);
    thread_destroy(t1);
    thread_destroy(t2);

    printf("[PASS] test_process_thread_ownership\n");
}

static void test_process_exit_and_wait(void) {
    setup_test_environment();

    process_t *parent = process_create("parent_proc", NULL, NULL);
    assert(parent != NULL);

    process_t *child = process_create("child_proc", parent, NULL);
    assert(child != NULL);
    pid_t child_pid = child->pid;
    assert(child->parent == parent);

    /* Child still active: wait should return 0 (still running) */
    int status = 0;
    pid_t wait_rc = process_wait(parent, child_pid, &status);
    assert(wait_rc == 0);

    /* Child exits with status 42 */
    process_exit(child, 42);
    assert(child->state == PROCESS_STATE_ZOMBIE);
    assert(child->exit_code == 42);

    /* Now wait should reap the child */
    wait_rc = process_wait(parent, child_pid, &status);
    assert(wait_rc == child_pid);
    assert(status == 42);

    /* Reaped child PCB is now destroyed and freed */
    assert(process_lookup(child_pid) == NULL);

    /* Waiting again on reaped child returns -ECHILD */
    wait_rc = process_wait(parent, child_pid, &status);
    assert((int)wait_rc == -ECHILD);

    process_destroy(parent);

    printf("[PASS] test_process_exit_and_wait\n");
}

static void test_process_wait_any(void) {
    setup_test_environment();

    process_t *parent = process_create("wait_any_parent", NULL, NULL);
    assert(parent != NULL);

    process_t *c1 = process_create("child_1", parent, NULL);
    process_t *c2 = process_create("child_2", parent, NULL);
    assert(c1 != NULL && c2 != NULL);

    pid_t pid1 = c1->pid;
    pid_t pid2 = c2->pid;

    /* No children exited yet */
    int status = -1;
    pid_t rc = process_wait(parent, (pid_t)-1, &status);
    assert(rc == 0);

    /* Exit c2 first */
    process_exit(c2, 88);

    /* Wait any should reap c2 */
    rc = process_wait(parent, (pid_t)-1, &status);
    assert(rc == pid2);
    assert(status == 88);

    /* Exit c1 next */
    process_exit(c1, 99);

    /* Wait any should reap c1 */
    rc = process_wait(parent, (pid_t)-1, &status);
    assert(rc == pid1);
    assert(status == 99);

    /* No more children remain */
    rc = process_wait(parent, (pid_t)-1, &status);
    assert((int)rc == -ECHILD);

    process_destroy(parent);

    printf("[PASS] test_process_wait_any\n");
}

static void test_process_orphan_reparenting(void) {
    setup_test_environment();

    process_t *kproc = process_get_kernel_process();
    process_t *parent = process_create("orphan_parent", kproc, NULL);
    assert(parent != NULL);

    process_t *child = process_create("orphan_child", parent, NULL);
    assert(child != NULL);
    pid_t child_pid = child->pid;
    assert(child->parent == parent);

    /* Parent exits prematurely without waiting for child */
    process_exit(parent, 1);

    /* Child must have been reparented to kernel process (PID 0) */
    assert(child->parent == kproc);

    /* Child terminates */
    process_exit(child, 123);

    /* Kernel process reaps child */
    int status = 0;
    pid_t reaped = process_wait(kproc, child_pid, &status);
    assert(reaped == child_pid);
    assert(status == 123);

    /* Kernel process reaps parent */
    reaped = process_wait(kproc, parent->pid, &status);
    assert(reaped == parent->pid);
    assert(status == 1);

    printf("[PASS] test_process_orphan_reparenting\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Process Lifecycle Model (process_t)\n");
    test_process_init();
    test_process_create_and_lookup();
    test_process_thread_ownership();
    test_process_exit_and_wait();
    test_process_wait_any();
    test_process_orphan_reparenting();
    printf("All process lifecycle unit tests passed successfully!\n");
    return 0;
}
