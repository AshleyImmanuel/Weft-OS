#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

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

static uint8_t mock_memory_pool[256 * 4096] __attribute__((aligned(4096)));
static uint8_t mock_bitmap[32];

static void init_mock_pmm(void) {
    pmm_init(mock_bitmap, 256);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    for (int i = 1; i < 256; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + (uint64_t)i * PAGE_SIZE);
    }
}

static void test_adaptive_policy_initialization_and_cold_misses(void) {
    adaptive_state_t state;
    assert(adaptive_policy_init(NULL, 4) == -1);
    assert(adaptive_policy_init(&state, 0) == -1);
    assert(adaptive_policy_init(&state, REPLACEMENT_MAX_CAPACITY + 1) == -1);
    assert(adaptive_policy_init(&state, 4) == 0);

    page_replacement_stats_t stats;
    adaptive_policy_get_stats(&state, &stats);
    assert(stats.total_references == 0);
    assert(stats.hits == 0);
    assert(stats.faults == 0);
    assert(stats.evictions == 0);

    /* Cold references: 4 unique pages */
    uint64_t evicted = 0;
    assert(adaptive_policy_reference(&state, 0x10000, false, &evicted) == 1);
    assert(evicted == REPLACEMENT_INVALID_ADDR);

    assert(adaptive_policy_reference(&state, 0x20000, false, &evicted) == 1);
    assert(adaptive_policy_reference(&state, 0x30000, false, &evicted) == 1);
    assert(adaptive_policy_reference(&state, 0x40000, false, &evicted) == 1);

    adaptive_policy_get_stats(&state, &stats);
    assert(stats.total_references == 4);
    assert(stats.hits == 0);
    assert(stats.faults == 4);
    assert(stats.evictions == 0);

    /* Access existing page -> hit */
    assert(adaptive_policy_reference(&state, 0x20000, true, &evicted) == 0);
    adaptive_policy_get_stats(&state, &stats);
    assert(stats.hits == 1);
    assert(stats.faults == 4);

    printf("[PASS] test_adaptive_policy_initialization_and_cold_misses\n");
}

static void test_adaptive_cyclic_loop_mru_defense(void) {
    /*
     * Theoretical Model:
     * In a cyclic loop of length N = 5 over a cache of capacity C = 4:
     * Standard LRU evicts the oldest page, which is precisely the next required page,
     * causing a 0% hit rate on every subsequent loop iteration.
     * Adaptive PRMS detects MEM_PATTERN_CYCLIC and activates ACTION_MRU_DEFENSE,
     * evicting the MRU page and preserving the resident (C - 1) pages.
     */
    lru_state_t lru;
    lru_policy_init(&lru, 4);

    adaptive_state_t adaptive;
    adaptive_policy_init(&adaptive, 4);

    uint64_t pages[5] = {0x10000, 0x20000, 0x30000, 0x40000, 0x50000};
    uint64_t evicted = 0;

    /* Execute 12 cycles of 5 pages = 60 references */
    for (int cycle = 0; cycle < 12; cycle++) {
        for (int p = 0; p < 5; p++) {
            lru_policy_reference(&lru, pages[p], false, &evicted);
            adaptive_policy_reference(&adaptive, pages[p], false, &evicted);
        }
    }

    page_replacement_stats_t lru_stats;
    lru_policy_get_stats(&lru, &lru_stats);

    page_replacement_stats_t adaptive_stats;
    adaptive_policy_get_stats(&adaptive, &adaptive_stats);

    /* Under cyclic thrash (N=5 > C=4), standard LRU has 0 hits */
    assert(lru_stats.hits == 0);

    /* Adaptive policy detects cycle and defends working set, achieving non-zero hits */
    assert(adaptive_stats.hits > 0);
    assert(adaptive.mru_defended_evictions > 0);

    printf("[PASS] test_adaptive_cyclic_loop_mru_defense (LRU hits: %llu, Adaptive hits: %llu, MRU evictions: %llu)\n",
           (unsigned long long)lru_stats.hits,
           (unsigned long long)adaptive_stats.hits,
           (unsigned long long)adaptive.mru_defended_evictions);
}

static void test_adaptive_sequential_scan_bypass(void) {
    /*
     * Theoretical Model:
     * Working set hot pages: H1..H4.
     * Streaming bulk scan: S1..S16.
     * Standard LRU allows the scan to evict all hot pages (cache pollution).
     * Adaptive PRMS detects MEM_PATTERN_SEQUENTIAL and issues ACTION_BYPASS_LRU,
     * evicting scan pages immediately so hot pages remain resident.
     */
    adaptive_state_t adaptive;
    adaptive_policy_init(&adaptive, 8);

    uint64_t hot_pages[4] = {0x10000, 0x20000, 0x30000, 0x40000};
    uint64_t evicted = 0;

    /* Warm the cache with hot pages */
    for (int i = 0; i < 4; i++) {
        adaptive_policy_reference(&adaptive, hot_pages[i], false, &evicted);
    }

    /* Reference hot pages repeatedly to establish high reuse */
    for (int rep = 0; rep < 3; rep++) {
        for (int i = 0; i < 4; i++) {
            adaptive_policy_reference(&adaptive, hot_pages[i], false, &evicted);
        }
    }

    /* Bulk sequential streaming scan: 16 contiguous pages */
    for (uint64_t s = 1; s <= 16; s++) {
        uint64_t scan_addr = 0x100000 + (s * 4096);
        adaptive_policy_reference(&adaptive, scan_addr, false, &evicted);
    }

    /* Verify scan bypass was triggered */
    assert(adaptive.scan_bypassed_evictions > 0);

    /* Re-reference the original hot pages: at least some hot pages must still hit! */
    page_replacement_stats_t before_test;
    adaptive_policy_get_stats(&adaptive, &before_test);

    for (int i = 0; i < 4; i++) {
        adaptive_policy_reference(&adaptive, hot_pages[i], false, &evicted);
    }

    page_replacement_stats_t after_test;
    adaptive_policy_get_stats(&adaptive, &after_test);

    uint64_t hot_hits = after_test.hits - before_test.hits;
    assert(hot_hits > 0);

    printf("[PASS] test_adaptive_sequential_scan_bypass (Scan bypassed: %llu, Hot hits preserved: %llu)\n",
           (unsigned long long)adaptive.scan_bypassed_evictions,
           (unsigned long long)hot_hits);
}

static void test_demand_paging_adaptive_full_flow(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    adaptive_state_t rep_state;
    adaptive_policy_init(&rep_state, 3);

    uint64_t evicted_page = 0;

    /* Demand page 3 pages (capacity = 3) */
    int rc = vmm_demand_page_adaptive(pml4, 0x100000, VMM_FLAG_WRITABLE, &rep_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(evicted_page == REPLACEMENT_INVALID_ADDR);
    assert(vmm_virt_to_phys(pml4, 0x100000) != 0);
    assert(vmm_is_page_accessed(pml4, 0x100000) == true);

    rc = vmm_demand_page_adaptive(pml4, 0x200000, VMM_FLAG_WRITABLE, &rep_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x200000) != 0);

    rc = vmm_demand_page_adaptive(pml4, 0x300000, VMM_FLAG_WRITABLE, &rep_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x300000) != 0);

    /* Demand page 4th page -> capacity exceeded, triggers eviction */
    rc = vmm_demand_page_adaptive(pml4, 0x400000, VMM_FLAG_WRITABLE, &rep_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(evicted_page != REPLACEMENT_INVALID_ADDR);

    /* Evicted virtual page must be unmapped from page table */
    assert(vmm_virt_to_phys(pml4, evicted_page) == 0);

    /* Newly demanded page must be present and mapped */
    assert(vmm_virt_to_phys(pml4, 0x400000) != 0);

    printf("[PASS] test_demand_paging_adaptive_full_flow (Evicted page: 0x%llx)\n",
           (unsigned long long)evicted_page);
}

static void test_page_fault_dispatcher_prms_telemetry(void) {
    pattern_subsystem_init();
    page_fault_reset_stats();
    page_fault_enable_prms(true);
    assert(page_fault_is_prms_enabled() == true);

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;

    /* Dispatch sequential page faults */
    for (int i = 0; i < 10; i++) {
        uint64_t addr = 0x500000 + ((uint64_t)i * 4096);
        page_fault_dispatch(addr, 0, &frame);
    }

    struct page_fault_stats stats;
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 10);
    assert(stats.prms_evaluations == 10);

    /* Disable PRMS and verify stats */
    page_fault_enable_prms(false);
    assert(page_fault_is_prms_enabled() == false);

    page_fault_reset_stats();
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 0);
    assert(stats.prms_evaluations == 0);

    printf("[PASS] test_page_fault_dispatcher_prms_telemetry\n");
}

static void test_boundary_and_null_checks(void) {
    adaptive_state_t state;
    adaptive_policy_init(&state, 4);

    assert(adaptive_policy_reference(NULL, 0x1000, false, NULL) == -1);

    uint64_t evicted = 0;
    assert(vmm_demand_page_adaptive(NULL, 0x1000, 0, &state, &evicted) == VMM_ERR_NULL);

    init_mock_pmm();
    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;

    assert(vmm_demand_page_adaptive(pml4, 0x1000, 0, NULL, &evicted) == VMM_ERR_NULL);
    assert(vmm_demand_page_adaptive(pml4, 0x0008000000000000ULL, 0, &state, &evicted) == VMM_ERR_NON_CANONICAL);

    printf("[PASS] test_boundary_and_null_checks\n");
}

int main(void) {
    printf("Starting Zefite OS Unit Tests: Adaptive Demand Paging & PRMS Eviction...\n");

    test_adaptive_policy_initialization_and_cold_misses();
    test_adaptive_cyclic_loop_mru_defense();
    test_adaptive_sequential_scan_bypass();
    test_demand_paging_adaptive_full_flow();
    test_page_fault_dispatcher_prms_telemetry();
    test_boundary_and_null_checks();

    printf("All Unit Tests Passed Successfully!\n");
    return 0;
}
