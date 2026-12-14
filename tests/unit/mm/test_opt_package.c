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

static void test_opt_package_affine_loop_solver(void) {
    /*
     * Loop array traversal with capacity 3:
     * Base: 0x100000, Stride: 4096 (1 page), Total iters: 10
     * Iterations touch 0x100000, 0x101000, 0x102000, 0x103000...
     * Also a rogue/transient page 0x999000 is inserted.
     * When eviction occurs, the Diophantine solver identifies 0x999000 has no integer
     * solution in the affine trajectory (distance = infinity) and evicts it immediately!
     */
    opt_state_t state;
    opt_package_init(&state, 3);
    opt_package_register_affine_domain(&state, 0x100000, 4096, 20, 5);

    uint64_t evicted = 0;
    opt_package_reference(&state, 0x100000, false, &evicted); /* iter 0 */
    opt_package_reference(&state, 0x101000, false, &evicted); /* iter 1 */
    opt_package_reference(&state, 0x999000, false, &evicted); /* rogue page */

    /* 4th reference is 0x102000: capacity 3 exceeded */
    opt_package_reference(&state, 0x102000, false, &evicted);
    assert(evicted == 0x999000); /* 0x999000 was identified as infinite distance and evicted */
    assert(state.affine_optimal_evictions > 0);
    assert(state.infinite_distance_evictions > 0);

    printf("[PASS] test_opt_package_affine_loop_solver (O(1) Diophantine victim evicted: 0x%llx)\n",
           (unsigned long long)evicted);
}

static void test_opt_package_rip_learner(void) {
    /*
     * Hawkeye-inspired RIP PC signature learning:
     * Two code paths:
     * RIP_SCANNER = 0x401000: single-pass streaming loop (zero reuse).
     * RIP_HOT     = 0x402000: core data structure (frequently reused).
     */
    opt_state_t state;
    opt_package_init(&state, 3);
    opt_package_enable_rip_learner(&state);

    uint64_t evicted = 0;
    const uint64_t RIP_SCANNER = 0x401000;
    const uint64_t RIP_HOT = 0x402000;

    /* Fill pool: two hot pages, one scan page */
    opt_package_reference_rip(&state, 0x1000, RIP_HOT, false, &evicted);
    opt_package_reference_rip(&state, 0x2000, RIP_HOT, false, &evicted);
    opt_package_reference_rip(&state, 0x3000, RIP_SCANNER, false, &evicted);

    /* Reuse hot pages to increase their RIP counter */
    opt_package_reference_rip(&state, 0x1000, RIP_HOT, false, &evicted); /* hit */
    opt_package_reference_rip(&state, 0x2000, RIP_HOT, false, &evicted); /* hit */

    /* Now allocate another scan page: pool full, eviction triggered */
    opt_package_reference_rip(&state, 0x4000, RIP_SCANNER, false, &evicted);

    /*
     * The scan page 0x3000 had 0 hits, while 0x1000 and 0x2000 had hits.
     * RIP_SCANNER was penalized and classified as dead (infinite distance).
     * 0x3000 must be evicted, preserving hot working set 0x1000 and 0x2000!
     */
    assert(evicted == 0x3000);
    assert(state.rip_guided_evictions > 0);

    /* Verify hot pages are still resident */
    opt_package_reference_rip(&state, 0x1000, RIP_HOT, false, &evicted);
    opt_package_reference_rip(&state, 0x2000, RIP_HOT, false, &evicted);

    page_replacement_stats_t stats;
    opt_package_get_stats(&state, &stats);
    assert(stats.hits >= 4);

    printf("[PASS] test_opt_package_rip_learner (Streaming RIP victim evicted: 0x%llx, hot hits: %llu)\n",
           (unsigned long long)evicted, (unsigned long long)stats.hits);
}

static void test_opt_package_hybrid_engine(void) {
    opt_state_t state;
    opt_package_init(&state, 4);
    opt_package_enable_hybrid(&state, 0x200000, 4096, 20, 5);

    uint64_t evicted = 0;
    const uint64_t RIP_APP = 0x501000;

    /* Populate affine loop pages */
    opt_package_reference_rip(&state, 0x200000, RIP_APP, false, &evicted);
    opt_package_reference_rip(&state, 0x201000, RIP_APP, false, &evicted);
    opt_package_reference_rip(&state, 0x202000, RIP_APP, false, &evicted);
    opt_package_reference_rip(&state, 0x888000, 0xDEADBEEF, false, &evicted); /* outsider page */

    /* 5th access: triggers hybrid selection */
    opt_package_reference_rip(&state, 0x203000, RIP_APP, false, &evicted);
    assert(evicted == 0x888000); /* Outsider page evicted with infinite distance */

    printf("[PASS] test_opt_package_hybrid_engine (Hybrid optimal eviction: 0x%llx)\n",
           (unsigned long long)evicted);
}

static void test_vmm_demand_page_opt_rip_integration(void) {
    init_mock_pmm();
    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    opt_state_t opt_state;
    opt_package_init(&opt_state, 3);
    opt_package_enable_rip_learner(&opt_state);

    uint64_t evicted_page = 0;
    const uint64_t RIP_CODE = 0x400100;

    int rc = vmm_demand_page_opt_rip(pml4, 0x100000, RIP_CODE, VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);
    rc = vmm_demand_page_opt_rip(pml4, 0x200000, RIP_CODE, VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);
    rc = vmm_demand_page_opt_rip(pml4, 0x300000, RIP_CODE, VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);

    /* 4th demand page */
    rc = vmm_demand_page_opt_rip(pml4, 0x400000, RIP_CODE, VMM_FLAG_WRITABLE, &opt_state, &evicted_page);
    assert(rc == VMM_OK);
    assert(evicted_page != OPT_INVALID_ADDR);
    assert(vmm_virt_to_phys(pml4, evicted_page) == 0);
    assert(vmm_virt_to_phys(pml4, 0x400000) != 0);

    printf("[PASS] test_vmm_demand_page_opt_rip_integration (Demand paged with RIP: evicted 0x%llx)\n",
           (unsigned long long)evicted_page);
}

struct opt_backing_slot {
    uint64_t virt_addr;
    bool valid;
    uint8_t data[PAGE_SIZE];
};

struct opt_backing_store {
    struct opt_backing_slot slots[16];
    bool fail_writes;
    size_t write_calls;
};

static int opt_test_backing_write(void *ctx, uint64_t virt_addr, const void *page_data) {
    struct opt_backing_store *store = (struct opt_backing_store *)ctx;
    store->write_calls++;
    if (store->fail_writes) {
        return -1;
    }
    for (size_t i = 0; i < 16; i++) {
        if (store->slots[i].valid && store->slots[i].virt_addr == virt_addr) {
            memcpy(store->slots[i].data, page_data, PAGE_SIZE);
            return 0;
        }
    }
    for (size_t i = 0; i < 16; i++) {
        if (!store->slots[i].valid) {
            store->slots[i].valid = true;
            store->slots[i].virt_addr = virt_addr;
            memcpy(store->slots[i].data, page_data, PAGE_SIZE);
            return 0;
        }
    }
    return -1;
}

static int opt_test_backing_read(void *ctx, uint64_t virt_addr, void *page_data) {
    struct opt_backing_store *store = (struct opt_backing_store *)ctx;
    for (size_t i = 0; i < 16; i++) {
        if (store->slots[i].valid && store->slots[i].virt_addr == virt_addr) {
            memcpy(page_data, store->slots[i].data, PAGE_SIZE);
            return 0;
        }
    }
    return PAGE_BACKING_NOT_FOUND;
}

static void test_opt_zeroing_stale_hit_and_oom_rollback(void) {
    memset(mock_memory_pool, 0x5A, sizeof(mock_memory_pool));
    init_mock_pmm();
    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    opt_state_t opt_state;
    assert(opt_package_init(&opt_state, 3) == 0);
    assert(opt_package_enable_rip_learner(&opt_state) == 0);

    uint64_t evicted = 0;
    const uint64_t RIP = 0x400200;

    /* Fresh page must be zeroed even from non-zero PMM pool */
    assert(vmm_demand_page_opt_rip(pml4, 0x100000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_OK);
    uint64_t p1 = vmm_virt_to_phys(pml4, 0x100000);
    assert(p1 != 0);
    uint8_t zeros[PAGE_SIZE];
    memset(zeros, 0, sizeof(zeros));
    assert(memcmp(vmm_phys_to_virt(p1), zeros, PAGE_SIZE) == 0);
    const char *resident_msg = "OPT-RESIDENT-MSG";
    memcpy(vmm_phys_to_virt(p1), resident_msg, strlen(resident_msg) + 1);

    /* Stale entry in opt_state without PML4 mapping must allocate+map and record fault, not hit */
    uint64_t stale_va = 0x200000;
    assert(opt_package_reference_rip(&opt_state, stale_va, RIP, false, &evicted) == 1);
    assert(vmm_virt_to_phys(pml4, stale_va) == 0);

    page_replacement_stats_t before;
    opt_package_get_stats(&opt_state, &before);
    assert(vmm_demand_page_opt_rip(pml4, stale_va, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_OK);
    uint64_t p_stale = vmm_virt_to_phys(pml4, stale_va);
    assert(p_stale != 0);
    assert(memcmp(vmm_phys_to_virt(p_stale), zeros, PAGE_SIZE) == 0);

    page_replacement_stats_t after_stale;
    opt_package_get_stats(&opt_state, &after_stale);
    assert(after_stale.hits == before.hits);
    assert(after_stale.faults == before.faults + 1);

    /* Exhaust PMM completely: fault must fail without mutating stats or resident data */
    uint64_t drained[256];
    size_t drain_cnt = 0;
    while (drain_cnt < 256) {
        uint64_t f = pmm_alloc_frame();
        if (f == PMM_FRAME_INVALID) break;
        drained[drain_cnt++] = f;
    }

    assert(vmm_demand_page_opt_rip(pml4, 0x90000000ULL, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_ERR_OOM);
    assert(vmm_virt_to_phys(pml4, 0x90000000ULL) == 0);
    assert(vmm_virt_to_phys(pml4, 0x100000) == p1);
    assert(strcmp((const char *)vmm_phys_to_virt(p1), resident_msg) == 0);

    page_replacement_stats_t after_oom;
    opt_package_get_stats(&opt_state, &after_oom);
    assert(after_oom.total_references == after_stale.total_references);
    assert(after_oom.faults == after_stale.faults);
    assert(after_oom.evictions == after_stale.evictions);

    /* Case 2: 1 frame available so data alloc succeeds but vmm_map_page PT alloc OOMs */
    pmm_free_frame(drained[--drain_cnt]);
    uint64_t free_before_pt_oom = pmm_get_free_frames();
    assert(vmm_demand_page_opt_rip(pml4, 0x90000000ULL, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_ERR_OOM);
    assert(pmm_get_free_frames() == free_before_pt_oom);
    assert(vmm_virt_to_phys(pml4, 0x90000000ULL) == 0);
    assert(vmm_virt_to_phys(pml4, 0x100000) == p1);
    assert(strcmp((const char *)vmm_phys_to_virt(p1), resident_msg) == 0);

    opt_package_get_stats(&opt_state, &after_oom);
    assert(after_oom.total_references == after_stale.total_references);
    assert(after_oom.faults == after_stale.faults);
    assert(after_oom.evictions == after_stale.evictions);

    while (drain_cnt > 0) {
        pmm_free_frame(drained[--drain_cnt]);
    }

    printf("[PASS] test_opt_zeroing_stale_hit_and_oom_rollback\n");
}

static void test_opt_backing_and_pinning(void) {
    init_mock_pmm();
    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    opt_state_t opt_state;
    assert(opt_package_init(&opt_state, 1) == 0);
    assert(opt_package_enable_rip_learner(&opt_state) == 0);

    uint64_t evicted = 0;
    const uint64_t RIP = 0x400300;
    assert(vmm_demand_page_opt_rip(pml4, 0x100000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_OK);
    uint64_t p1 = vmm_virt_to_phys(pml4, 0x100000);
    const char *secret = "OPT-DIRTY-PAYLOAD";
    memcpy(vmm_phys_to_virt(p1), secret, strlen(secret) + 1);

    /* Unbacked dirty victim refuses eviction */
    assert(vmm_demand_page_opt_rip(pml4, 0x200000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_ERR_NO_BACKING);
    assert(vmm_virt_to_phys(pml4, 0x100000) == p1);
    assert(strcmp((const char *)vmm_phys_to_virt(p1), secret) == 0);

    struct opt_backing_store store;
    memset(&store, 0, sizeof(store));
    page_backing_ops_t ops = {
        .write_page = opt_test_backing_write,
        .read_page = opt_test_backing_read,
        .ctx = &store
    };
    assert(opt_package_set_backing(&opt_state, &ops) == 0);

    /* Pinned entry refuses eviction */
    assert(opt_package_set_pinned(&opt_state, 0x100000, true) == 0);
    assert(opt_package_is_pinned(&opt_state, 0x100000) == true);
    assert(vmm_demand_page_opt_rip(pml4, 0x200000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_ERR_BUSY);
    assert(store.write_calls == 0);

    /* Unpinned with failing backing write rolls back new page and keeps victim */
    assert(opt_package_set_pinned(&opt_state, 0x100000, false) == 0);
    store.fail_writes = true;
    uint64_t free_before_io = pmm_get_free_frames();
    assert(vmm_demand_page_opt_rip(pml4, 0x200000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_ERR_IO);
    assert(pmm_get_free_frames() == free_before_io);
    assert(vmm_virt_to_phys(pml4, 0x100000) == p1);
    assert(vmm_virt_to_phys(pml4, 0x200000) == 0);

    /* Unpinned with healthy backing preserves and restores known page content */
    store.fail_writes = false;
    assert(vmm_demand_page_opt_rip(pml4, 0x200000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_OK);
    assert(evicted == 0x100000);
    assert(vmm_virt_to_phys(pml4, 0x100000) == 0);
    assert(store.write_calls >= 1);

    assert(vmm_demand_page_opt_rip(pml4, 0x100000, RIP, VMM_FLAG_WRITABLE, &opt_state, &evicted) == VMM_OK);
    uint64_t p1_reloaded = vmm_virt_to_phys(pml4, 0x100000);
    assert(p1_reloaded != 0);
    assert(strcmp((const char *)vmm_phys_to_virt(p1_reloaded), secret) == 0);

    printf("[PASS] test_opt_backing_and_pinning\n");
}

int main(void) {
    printf("=== Zefite OS Unit Tests: Online Belady OPT Package ===\n");

    test_opt_package_initialization_and_null_checks();
    test_opt_package_trace_guided_matches_offline_opt();
    test_opt_package_infinite_distance_victim_selection();
    test_opt_package_predictive_rolling_horizon();
    test_vmm_demand_page_opt_integration();
    test_opt_package_affine_loop_solver();
    test_opt_package_rip_learner();
    test_opt_package_hybrid_engine();
    test_vmm_demand_page_opt_rip_integration();
    test_opt_zeroing_stale_hit_and_oom_rollback();
    test_opt_backing_and_pinning();

    printf("All Online Belady OPT Package tests PASSED successfully!\n");
    return 0;
}
