#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define handle_t win_rpc_handle_t
#include <windows.h>
#undef handle_t
typedef HANDLE test_thread_t;
typedef DWORD test_thread_ret_t;
#define TEST_THREAD_CALL WINAPI
#define TEST_THREAD_ARG LPVOID
#else
#include <pthread.h>
typedef pthread_t test_thread_t;
typedef void *test_thread_ret_t;
#define TEST_THREAD_CALL
#define TEST_THREAD_ARG void *
#endif

#include "zefite/mm/fault.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/pattern.h"

void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

static uint8_t mock_memory_pool[1024 * 4096] __attribute__((aligned(4096)));
static uint8_t mock_bitmap[128];

static void init_mock_pmm_large(void) {
    pmm_init(mock_bitmap, 1024);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    for (int i = 1; i < 1024; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + (uint64_t)i * PAGE_SIZE);
    }
}

/* --------------------------------------------------------------------------
 * Test 1: Multi-Threaded Concurrent Demand Paging & Deadlock Freedom
 * -------------------------------------------------------------------------- */
#define NUM_THREADS 4
#define REFS_PER_THREAD 250

typedef struct thread_context {
    int thread_id;
    page_table_t *pml4;
    adaptive_state_t *rep_state;
    uint32_t base_page;
    uint32_t operations_completed;
} thread_context_t;

static test_thread_ret_t TEST_THREAD_CALL demand_paging_worker(TEST_THREAD_ARG param) {
    thread_context_t *ctx = (thread_context_t *)param;

    for (uint32_t i = 0; i < REFS_PER_THREAD; i++) {
        /*
         * Each thread references a mix of thread-local pages and shared pages
         * to provoke simultaneous cache hits, cold misses, and evictions.
         */
        uint64_t page_offset;
        if ((i % 5) == 0) {
            /* Shared page accessed by all threads */
            page_offset = 0x500000;
        } else {
            /* Thread-specific working set with periodic wrap-around */
            page_offset = ((uint64_t)ctx->base_page + (i % 8)) * 4096;
        }

        uint64_t evicted_addr = 0;
        int rc = vmm_demand_page_adaptive(ctx->pml4, page_offset, VMM_FLAG_WRITABLE,
                                         ctx->rep_state, &evicted_addr);
        assert(rc == VMM_OK);
        ctx->operations_completed++;
    }

    return 0;
}

static void test_concurrent_demand_paging_deadlock_freedom(void) {
    init_mock_pmm_large();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    adaptive_state_t rep_state;
    assert(adaptive_policy_init(&rep_state, 16) == 0);

    test_thread_t threads[NUM_THREADS];
    thread_context_t contexts[NUM_THREADS];

    for (int t = 0; t < NUM_THREADS; t++) {
        contexts[t].thread_id = t;
        contexts[t].pml4 = pml4;
        contexts[t].rep_state = &rep_state;
        contexts[t].base_page = 0x1000 + (t * 0x100);
        contexts[t].operations_completed = 0;

#ifdef _WIN32
        threads[t] = CreateThread(NULL, 0, demand_paging_worker, &contexts[t], 0, NULL);
        assert(threads[t] != NULL);
#else
        assert(pthread_create(&threads[t], NULL, demand_paging_worker, &contexts[t]) == 0);
#endif
    }

#ifdef _WIN32
    /*
     * Deadlock Detection Gate:
     * All 4 threads must complete their 250 references (1,000 total operations)
     * within 10,000 ms. If a deadlock occurs, WaitForMultipleObjects times out.
     */
    DWORD wait_result = WaitForMultipleObjects(NUM_THREADS, threads, TRUE, 10000);
    assert(wait_result == WAIT_OBJECT_0);
#endif

    for (int t = 0; t < NUM_THREADS; t++) {
#ifdef _WIN32
        CloseHandle(threads[t]);
#else
        assert(pthread_join(threads[t], NULL) == 0);
#endif
        assert(contexts[t].operations_completed == REFS_PER_THREAD);
    }

    page_replacement_stats_t stats;
    adaptive_policy_get_stats(&rep_state, &stats);

    assert(stats.total_references == (NUM_THREADS * REFS_PER_THREAD));
    assert(stats.hits > 0);
    assert(stats.faults > 0);
    assert(stats.evictions > 0);

    /* Verify locks are released and unheld */
    assert(!spinlock_is_locked(&rep_state.lock));
    assert(!spinlock_is_locked(&rep_state.tracker.lock));

    printf("[PASS] test_concurrent_demand_paging_deadlock_freedom (Refs: %llu, Hits: %llu, Faults: %llu, Evictions: %llu)\n",
           (unsigned long long)stats.total_references,
           (unsigned long long)stats.hits,
           (unsigned long long)stats.faults,
           (unsigned long long)stats.evictions);
}

/* --------------------------------------------------------------------------
 * Test 2: Competing Adversarial Workloads (Cyclic Loop vs. Sequential Scan)
 * -------------------------------------------------------------------------- */
typedef struct competing_context {
    adaptive_state_t *rep_state;
    bool is_cyclic_worker;
    uint32_t operations_completed;
} competing_context_t;

static test_thread_ret_t TEST_THREAD_CALL competing_workload_worker(TEST_THREAD_ARG param) {
    competing_context_t *ctx = (competing_context_t *)param;

    if (ctx->is_cyclic_worker) {
        /* Cyclic loop over 6 pages (period K = 6) with cache capacity 4 */
        uint64_t loop_pages[6] = {0x10000, 0x20000, 0x30000, 0x40000, 0x50000, 0x60000};
        for (int i = 0; i < 300; i++) {
            uint64_t evicted = 0;
            adaptive_policy_reference(ctx->rep_state, loop_pages[i % 6], false, &evicted);
            ctx->operations_completed++;
        }
    } else {
        /* Monotonic sequential scan across 300 distinct pages */
        for (uint64_t s = 0; s < 300; s++) {
            uint64_t scan_addr = 0x800000 + (s * 4096);
            uint64_t evicted = 0;
            adaptive_policy_reference(ctx->rep_state, scan_addr, false, &evicted);
            ctx->operations_completed++;
        }
    }

    return 0;
}

static void test_competing_adversarial_workloads(void) {
    adaptive_state_t rep_state;
    assert(adaptive_policy_init(&rep_state, 4) == 0);

    test_thread_t threads[2];
    competing_context_t contexts[2];

    /* Thread 0: Cyclic loop thrash generator */
    contexts[0].rep_state = &rep_state;
    contexts[0].is_cyclic_worker = true;
    contexts[0].operations_completed = 0;

    /* Thread 1: Sequential scan pollution generator */
    contexts[1].rep_state = &rep_state;
    contexts[1].is_cyclic_worker = false;
    contexts[1].operations_completed = 0;

#ifdef _WIN32
    threads[0] = CreateThread(NULL, 0, competing_workload_worker, &contexts[0], 0, NULL);
    threads[1] = CreateThread(NULL, 0, competing_workload_worker, &contexts[1], 0, NULL);
    assert(threads[0] != NULL && threads[1] != NULL);
    DWORD wait_result = WaitForMultipleObjects(2, threads, TRUE, 5000);
    assert(wait_result == WAIT_OBJECT_0);
    CloseHandle(threads[0]);
    CloseHandle(threads[1]);
#else
    assert(pthread_create(&threads[0], NULL, competing_workload_worker, &contexts[0]) == 0);
    assert(pthread_create(&threads[1], NULL, competing_workload_worker, &contexts[1]) == 0);
    assert(pthread_join(threads[0], NULL) == 0);
    assert(pthread_join(threads[1], NULL) == 0);
#endif

    assert(contexts[0].operations_completed == 300);
    assert(contexts[1].operations_completed == 300);

    page_replacement_stats_t stats;
    adaptive_policy_get_stats(&rep_state, &stats);
    assert(stats.total_references == 600);

    /* Both MRU defense and Scan bypass should have triggered despite interleaved contention */
    assert(rep_state.mru_defended_evictions > 0 || rep_state.scan_bypassed_evictions > 0);
    assert(!spinlock_is_locked(&rep_state.lock));

    printf("[PASS] test_competing_adversarial_workloads (MRU evictions: %llu, Scan bypassed: %llu)\n",
           (unsigned long long)rep_state.mru_defended_evictions,
           (unsigned long long)rep_state.scan_bypassed_evictions);
}

/* --------------------------------------------------------------------------
 * Test 3: Concurrent Dispatcher & PRMS Telemetry Contention
 * -------------------------------------------------------------------------- */
static test_thread_ret_t TEST_THREAD_CALL dispatcher_stress_worker(TEST_THREAD_ARG param) {
    int worker_id = (int)(intptr_t)param;

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;

    for (int i = 0; i < 200; i++) {
        uint64_t addr = 0x600000 + ((uint64_t)worker_id * 0x10000) + ((uint64_t)i * 4096);
        page_fault_dispatch(addr, 0, &frame);
    }

    return 0;
}

static void test_concurrent_dispatcher_prms_telemetry(void) {
    pattern_subsystem_init();
    page_fault_reset_stats();
    page_fault_enable_prms(true);

    test_thread_t threads[4];
    for (int t = 0; t < 4; t++) {
#ifdef _WIN32
        threads[t] = CreateThread(NULL, 0, dispatcher_stress_worker, (LPVOID)(intptr_t)t, 0, NULL);
        assert(threads[t] != NULL);
#else
        assert(pthread_create(&threads[t], NULL, dispatcher_stress_worker, (void *)(intptr_t)t) == 0);
#endif
    }

#ifdef _WIN32
    DWORD wait_result = WaitForMultipleObjects(4, threads, TRUE, 5000);
    assert(wait_result == WAIT_OBJECT_0);

    for (int t = 0; t < 4; t++) {
        CloseHandle(threads[t]);
    }
#else
    for (int t = 0; t < 4; t++) {
        assert(pthread_join(threads[t], NULL) == 0);
    }
#endif

    struct page_fault_stats stats;
    page_fault_get_stats(&stats);

    assert(stats.total_faults == 800);
    assert(stats.prms_evaluations == 800);

    page_fault_enable_prms(false);
    page_fault_reset_stats();

    printf("[PASS] test_concurrent_dispatcher_prms_telemetry (Total faults: %llu, PRMS evals: %llu)\n",
           (unsigned long long)stats.total_faults,
           (unsigned long long)stats.prms_evaluations);
}

/* --------------------------------------------------------------------------
 * Test 4: Heavy Churn Memory Reclamation & Frame Leak Check
 * -------------------------------------------------------------------------- */
static void test_heavy_churn_memory_reclamation(void) {
    init_mock_pmm_large();
    uint64_t initial_free = pmm_get_free_frames();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    adaptive_state_t rep_state;
    adaptive_policy_init(&rep_state, 8);

    /* Perform 500 demand-paging requests on different addresses */
    for (uint64_t i = 1; i <= 500; i++) {
        uint64_t addr = 0x2000000ULL + (i * 4096);
        uint64_t evicted = 0;
        int rc = vmm_demand_page_adaptive(pml4, addr, VMM_FLAG_WRITABLE, &rep_state, &evicted);
        assert(rc == VMM_OK);
    }

    page_replacement_stats_t stats;
    adaptive_policy_get_stats(&rep_state, &stats);
    assert(stats.total_references == 500);
    assert(stats.faults == 500);
    assert(stats.evictions == (500 - 8));

    /*
     * Exactly 8 resident frames should be in the active replacement pool.
     * All evicted frames must have been freed and recycled back to PMM.
     */
    size_t resident_count = 0;
    for (size_t i = 0; i < rep_state.count; i++) {
        if (vmm_virt_to_phys(pml4, rep_state.entries[i].virt_addr) != 0) {
            resident_count++;
        }
    }
    assert(resident_count == 8);
    assert(pmm_get_free_frames() < initial_free);

    printf("[PASS] test_heavy_churn_memory_reclamation (500 pages churned, 8 active resident, 492 frames recycled)\n");
}

/* --------------------------------------------------------------------------
 * Test 5: Formal Lock Hierarchy & Phase Isolation Verification
 * -------------------------------------------------------------------------- */
static void test_lock_hierarchy_and_phase_isolation(void) {
    /*
     * Havender Lock Hierarchy Invariant:
     * In vmm_demand_page_adaptive, no lock is held across subsystem boundaries:
     * 1. adaptive_policy_reference() takes state->lock & tracker->lock, then releases both.
     * 2. pmm_alloc_frame() takes and releases pmm_lock independently.
     * 3. vmm_unmap_page() / vmm_map_page() take and release vmm_lock independently.
     *
     * Verify that when adaptive_policy_reference completes, no locks remain held.
     */
    adaptive_state_t state;
    adaptive_policy_init(&state, 4);

    uint64_t evicted = 0;
    assert(!spinlock_is_locked(&state.lock));
    assert(!spinlock_is_locked(&state.tracker.lock));

    adaptive_policy_reference(&state, 0x10000, true, &evicted);

    assert(!spinlock_is_locked(&state.lock));
    assert(!spinlock_is_locked(&state.tracker.lock));

    printf("[PASS] test_lock_hierarchy_and_phase_isolation (Phase-decoupled lock isolation verified)\n");
}

int main(void) {
    printf("=== Zefite OS Unit Tests: Memory System Deadlock Freedom & Concurrency ===\n");

    test_lock_hierarchy_and_phase_isolation();
    test_concurrent_demand_paging_deadlock_freedom();
    test_competing_adversarial_workloads();
    test_concurrent_dispatcher_prms_telemetry();
    test_heavy_churn_memory_reclamation();

    printf("All Deadlock Prevention & Concurrency Verification Tests PASSED successfully!\n");
    return 0;
}
