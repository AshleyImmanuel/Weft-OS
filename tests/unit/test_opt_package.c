#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/mm/opt_package.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/pmm.h"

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

static void test_opt_package_initialization_and_null_checks(void) {
    opt_state_t state;
    assert(opt_package_init(NULL, 4) == -1);
    assert(opt_package_init(&state, 0) == -1);
    assert(opt_package_init(&state, OPT_MAX_CAPACITY + 1) == -1);
    assert(opt_package_init(&state, 4) == 0);

    assert(opt_package_register_trace(NULL, NULL, 0) == -1);
    assert(opt_package_register_trace(&state, NULL, 10) == -1);
    assert(opt_package_enable_predictive_horizon(NULL, 16) == -1);

    page_replacement_stats_t stats;
    opt_package_get_stats(&state, &stats);
    assert(stats.total_references == 0);
    assert(stats.hits == 0);
    assert(stats.faults == 0);
    assert(stats.evictions == 0);

    printf("[PASS] test_opt_package_initialization_and_null_checks\n");
}

static void test_opt_package_trace_guided_matches_offline_opt(void) {
    /*
     * Classical Belady Reference Trace:
     * Trace: [1, 2, 3, 4, 1, 2, 5, 1, 2, 3, 4, 5]
     * Cache Capacity: 3
     * Theoretical OPT: 7 Faults, 5 Hits.
     */
    const uint64_t trace[12] = {
        0x1000, 0x2000, 0x3000, 0x4000,
        0x1000, 0x2000, 0x5000, 0x1000,
        0x2000, 0x3000, 0x4000, 0x5000
    };

    /* 1. Offline Belady Evaluator Benchmark */
    page_replacement_stats_t offline_stats;
    int rc = opt_evaluate_trace(trace, 12, 3, &offline_stats);
    assert(rc == 0);
    assert(offline_stats.total_references == 12);
    assert(offline_stats.faults == 7);
    assert(offline_stats.hits == 5);
    assert(offline_stats.evictions == 4);

    /* 2. Online OPT OS Package Execution */
    opt_state_t online_opt;
    assert(opt_package_init(&online_opt, 3) == 0);
    assert(opt_package_register_trace(&online_opt, trace, 12) == 0);

    for (size_t i = 0; i < 12; i++) {
        uint64_t evicted = 0;
        opt_package_reference(&online_opt, trace[i], false, &evicted);
    }

    page_replacement_stats_t online_stats;
    opt_package_get_stats(&online_opt, &online_stats);

    /* Mathematical equivalence assertion */
    assert(online_stats.total_references == offline_stats.total_references);
    assert(online_stats.hits == offline_stats.hits);
    assert(online_stats.faults == offline_stats.faults);
    assert(online_stats.evictions == offline_stats.evictions);
    assert(online_opt.optimal_evictions == 4);

    printf("[PASS] test_opt_package_trace_guided_matches_offline_opt (Offline Hits: %llu == Online Hits: %llu)\n",
           (unsigned long long)offline_stats.hits,
           (unsigned long long)online_stats.hits);
}

static void test_opt_package_infinite_distance_victim_selection(void) {
    /*
     * Trace with transient pages that are never accessed again:
     * Pages 0x1000 and 0x2000 are referenced repeatedly.
     * Pages 0x9000, 0x9100, 0x9200 are one-shot transient pages.
     */
    const uint64_t trace[8] = {
        0x1000, 0x2000, 0x9000, /* Cache filled: [1000, 2000, 9000] */
        0xA000,                 /* Evicts 0x9000 (never used again!) */
        0x1000,                 /* Hit */
        0x2000,                 /* Hit */
        0xB000,                 /* Evicts 0xA000 (never used again!) */
        0x1000                  /* Hit */
    };

    opt_state_t state;
    opt_package_init(&state, 3);
    opt_package_register_trace(&state, trace, 8);

    for (size_t i = 0; i < 8; i++) {
        uint64_t evicted = 0;
        opt_package_reference(&state, trace[i], false, &evicted);
    }

    page_replacement_stats_t stats;
    opt_package_get_stats(&state, &stats);

    page_replacement_stats_t offline_stats;
    opt_evaluate_trace(trace, 8, 3, &offline_stats);
    assert(stats.hits == offline_stats.hits);
    assert(state.infinite_distance_evictions > 0);

    printf("[PASS] test_opt_package_infinite_distance_victim_selection (Never-again victims evicted: %llu)\n",
           (unsigned long long)state.infinite_distance_evictions);
}

static void test_opt_package_predictive_rolling_horizon(void) {
    /*
     * Online execution without pre-registered static trace:
     * Uses PRMS rolling speculative horizon lookahead.
     */
    opt_state_t state;
    opt_package_init(&state, 4);
    opt_package_enable_predictive_horizon(&state, 16);

    uint64_t evicted = 0;

    /* Feed strided access sequence */
    for (int i = 0; i < 20; i++) {
        uint64_t addr = 0x100000 + ((uint64_t)i * 0x2000);
        opt_package_reference(&state, addr, false, &evicted);
    }

    page_replacement_stats_t stats;
    opt_package_get_stats(&state, &stats);

    assert(stats.total_references == 20);
    assert(stats.evictions == 16);
    assert(state.optimal_evictions > 0);

    printf("[PASS] test_opt_package_predictive_rolling_horizon (Predictive optimal evictions: %llu)\n",
           (unsigned long long)state.optimal_evictions);
}

static void test_vmm_demand_page_opt_integration(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /*
     * Trace of 5 references:
     * Page 0x100000, 0x200000, 0x300000, 0x400000, 0x100000
     * Capacity = 3
     * At step 3 (0x400000), pages 0x100000, 0x200000, 0x300000 are resident.
     * In the future: 0x100000 is used next! 0x200000 and 0x300000 are never used!
     * Belady OPT must evict 0x200000 or 0x300000, NEVER 0x100000!
     */
    const uint64_t trace[5] = {
        0x100000, 0x200000, 0x300000, 0x400000, 0x100000
    };

    opt_state_t opt_state;
    opt_package_init(&opt_state, 3);
    opt_package_register_trace(&opt_state, trace, 5);

    uint64_t evicted_page = 0;

    /* First 3 demand page requests: cold allocations */
    for (int i = 0; i < 3; i++) {
        int rc = vmm_demand_page_opt(pml4, trace[i], VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
        assert(rc == VMM_OK);
        assert(evicted_page == OPT_INVALID_ADDR);
        assert(vmm_virt_to_phys(pml4, trace[i]) != 0);
    }

    /* 4th demand page request: capacity exceeded, evicts victim */
    int rc = vmm_demand_page_opt(pml4, trace[3], VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(evicted_page != OPT_INVALID_ADDR);

    /* Belady Invariant: 0x100000 must NOT be evicted because it is used immediately next */
    assert(evicted_page != 0x100000);
    assert(evicted_page == 0x200000 || evicted_page == 0x300000);

    /* Verify victim is unmapped and new page is mapped */
    assert(vmm_virt_to_phys(pml4, evicted_page) == 0);
    assert(vmm_virt_to_phys(pml4, trace[3]) != 0);

    /* 5th request: 0x100000 is referenced and must be a Cache Hit! */
    rc = vmm_demand_page_opt(pml4, trace[4], VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x100000) != 0);

    page_replacement_stats_t stats;
    opt_package_get_stats(&opt_state, &stats);
    assert(stats.hits == 1);

    printf("[PASS] test_vmm_demand_page_opt_integration (Optimal victim evicted: 0x%llx, hit preserved: 0x100000)\n",
           (unsigned long long)evicted_page);
}

int main(void) {
    printf("=== Zefite OS Unit Tests: Online Belady OPT Package ===\n");

    test_opt_package_initialization_and_null_checks();
    test_opt_package_trace_guided_matches_offline_opt();
    test_opt_package_infinite_distance_victim_selection();
    test_opt_package_predictive_rolling_horizon();
    test_vmm_demand_page_opt_integration();

    printf("All Online Belady OPT Package tests PASSED successfully!\n");
    return 0;
}
