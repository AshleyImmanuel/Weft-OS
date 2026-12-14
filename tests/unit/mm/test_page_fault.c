#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/mm/fault.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/pmm.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static uint8_t mock_memory_pool[256 * 4096] __attribute__((aligned(4096)));
static uint8_t mock_bitmap[32];
static page_table_t *global_test_pml4 = NULL;

static void init_mock_pmm(void) {
    pmm_init(mock_bitmap, 256);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    for (int i = 1; i < 256; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + (uint64_t)i * PAGE_SIZE);
    }
}

static int mock_handler_stub_1(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    (void)fault_addr;
    (void)err_code;
    (void)frame;
    return PAGE_FAULT_HANDLED;
}

static int mock_handler_stub_2(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    (void)fault_addr;
    (void)err_code;
    (void)frame;
    return PAGE_FAULT_UNHANDLED;
}

static void test_fault_registration_and_query(void) {
    page_fault_unregister_handler();
    assert(page_fault_get_handler() == NULL);

    /* Null handler rejection */
    assert(page_fault_register_handler(NULL) == -1);
    assert(page_fault_get_handler() == NULL);

    /* Valid registration */
    assert(page_fault_register_handler(mock_handler_stub_1) == 0);
    assert(page_fault_get_handler() == mock_handler_stub_1);

    /* Override with second handler */
    assert(page_fault_register_handler(mock_handler_stub_2) == 0);
    assert(page_fault_get_handler() == mock_handler_stub_2);

    /* Clean unregister */
    page_fault_unregister_handler();
    assert(page_fault_get_handler() == NULL);

    printf("[PASS] test_fault_registration_and_query\n");
}

static void test_fault_dispatch_unhandled_and_stats(void) {
    page_fault_reset_stats();
    page_fault_unregister_handler();

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;
    frame.err_code = PF_ERR_WRITE | PF_ERR_USER;

    int rc = page_fault_dispatch(0x00007FFFF000ULL, frame.err_code, &frame);
    assert(rc == PAGE_FAULT_UNHANDLED);

    struct page_fault_stats stats;
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 1);
    assert(stats.unhandled_faults == 1);
    assert(stats.handled_faults == 0);
    assert(stats.write_faults == 1);
    assert(stats.read_faults == 0);
    assert(stats.user_faults == 1);
    assert(stats.kernel_faults == 0);

    /* Second fault: kernel read */
    frame.err_code = 0;
    rc = page_fault_dispatch(0xFFFF800000001000ULL, frame.err_code, &frame);
    assert(rc == PAGE_FAULT_UNHANDLED);

    page_fault_get_stats(&stats);
    assert(stats.total_faults == 2);
    assert(stats.unhandled_faults == 2);
    assert(stats.handled_faults == 0);
    assert(stats.write_faults == 1);
    assert(stats.read_faults == 1);
    assert(stats.user_faults == 1);
    assert(stats.kernel_faults == 1);

    /* Verify stats reset */
    page_fault_reset_stats();
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 0);
    assert(stats.unhandled_faults == 0);

    printf("[PASS] test_fault_dispatch_unhandled_and_stats\n");
}

static int mock_selective_handler(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    (void)err_code;
    (void)frame;
    if (fault_addr == 0x400000) {
        return PAGE_FAULT_HANDLED;
    }
    return PAGE_FAULT_UNHANDLED;
}

static void test_fault_dispatch_handled(void) {
    page_fault_reset_stats();
    page_fault_register_handler(mock_selective_handler);

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;

    /* Handled address */
    int rc = page_fault_dispatch(0x400000, 0, &frame);
    assert(rc == PAGE_FAULT_HANDLED);

    /* Unhandled address */
    rc = page_fault_dispatch(0x500000, 0, &frame);
    assert(rc == PAGE_FAULT_UNHANDLED);

    struct page_fault_stats stats;
    page_fault_get_stats(&stats);
    assert(stats.total_faults == 2);
    assert(stats.handled_faults == 1);
    assert(stats.unhandled_faults == 1);

    page_fault_unregister_handler();
    printf("[PASS] test_fault_dispatch_handled\n");
}

static void test_pte_accessed_and_dirty_telemetry(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    uint64_t phys_page = pmm_alloc_frame();
    assert(phys_page != PMM_FRAME_INVALID);

    /* Map virtual address 0x100000 */
    int rc = vmm_map_page(pml4, 0x100000, phys_page, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);

    /* Verify initially neither accessed nor dirty */
    assert(vmm_is_page_accessed(pml4, 0x100000) == false);
    assert(vmm_is_page_dirty(pml4, 0x100000) == false);

    /* Inspect flags */
    uint64_t flags = 0;
    rc = vmm_get_page_flags(pml4, 0x100000, &flags);
    assert(rc == VMM_OK);
    assert((flags & VMM_FLAG_PRESENT) != 0);
    assert((flags & VMM_FLAG_WRITABLE) != 0);
    assert((flags & VMM_FLAG_ACCESSED) == 0);
    assert((flags & VMM_FLAG_DIRTY) == 0);

    /* Simulate CPU read access: set accessed bit */
    rc = vmm_set_page_flags_bits(pml4, 0x100000, VMM_FLAG_ACCESSED, 0);
    assert(rc == VMM_OK);
    assert(vmm_is_page_accessed(pml4, 0x100000) == true);
    assert(vmm_is_page_dirty(pml4, 0x100000) == false);

    /* Clear accessed bit */
    rc = vmm_clear_page_accessed(pml4, 0x100000);
    assert(rc == VMM_OK);
    assert(vmm_is_page_accessed(pml4, 0x100000) == false);

    /* Simulate CPU write access: set dirty and accessed bit */
    rc = vmm_set_page_flags_bits(pml4, 0x100000, VMM_FLAG_ACCESSED | VMM_FLAG_DIRTY, 0);
    assert(rc == VMM_OK);
    assert(vmm_is_page_accessed(pml4, 0x100000) == true);
    assert(vmm_is_page_dirty(pml4, 0x100000) == true);

    /* Clear dirty bit only */
    rc = vmm_clear_page_dirty(pml4, 0x100000);
    assert(rc == VMM_OK);
    assert(vmm_is_page_accessed(pml4, 0x100000) == true);
    assert(vmm_is_page_dirty(pml4, 0x100000) == false);

    /* Clear accessed bit */
    rc = vmm_clear_page_accessed(pml4, 0x100000);
    assert(rc == VMM_OK);
    assert(vmm_is_page_accessed(pml4, 0x100000) == false);
    assert(vmm_is_page_dirty(pml4, 0x100000) == false);

    printf("[PASS] test_pte_accessed_and_dirty_telemetry\n");
}

static int mock_demand_paging_handler(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame) {
    (void)frame;
    if (fault_addr == 0x800000 && !(err_code & PF_ERR_PRESENT)) {
        uint64_t frame_phys = pmm_alloc_frame();
        if (frame_phys == PMM_FRAME_INVALID) {
            return PAGE_FAULT_UNHANDLED;
        }

        int rc = vmm_map_page(global_test_pml4, 0x800000, frame_phys,
                              VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_ACCESSED);
        if (rc == VMM_OK) {
            return PAGE_FAULT_HANDLED;
        }
    }
    return PAGE_FAULT_UNHANDLED;
}

static void test_demand_paging_simulation(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    global_test_pml4 = (page_table_t *)pml4_phys;
    memset(global_test_pml4, 0, sizeof(page_table_t));

    /* Virtual address 0x800000 is initially unmapped */
    assert(vmm_virt_to_phys(global_test_pml4, 0x800000) == 0);

    /* Register demand paging handler */
    page_fault_register_handler(mock_demand_paging_handler);

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;
    frame.err_code = 0; /* Page Not Present, Read */

    int rc = page_fault_dispatch(0x800000, frame.err_code, &frame);
    assert(rc == PAGE_FAULT_HANDLED);

    /* Verify address is now mapped and translated */
    uint64_t resolved_phys = vmm_virt_to_phys(global_test_pml4, 0x800000);
    assert(resolved_phys != 0);

    /* Verify page has Accessed flag set by the allocator/fault handler */
    assert(vmm_is_page_accessed(global_test_pml4, 0x800000) == true);
    assert(vmm_is_page_dirty(global_test_pml4, 0x800000) == false);

    page_fault_unregister_handler();
    printf("[PASS] test_demand_paging_simulation\n");
}

static void test_boundary_error_handling(void) {
    uint64_t flags = 0;

    /* Null PML4 */
    assert(vmm_get_page_flags(NULL, 0x1000, &flags) == VMM_ERR_NULL);
    assert(vmm_clear_page_accessed(NULL, 0x1000) == VMM_ERR_NULL);
    assert(vmm_clear_page_dirty(NULL, 0x1000) == VMM_ERR_NULL);
    assert(vmm_set_page_flags_bits(NULL, 0x1000, 0, 0) == VMM_ERR_NULL);
    assert(vmm_is_page_accessed(NULL, 0x1000) == false);
    assert(vmm_is_page_dirty(NULL, 0x1000) == false);

    /* Null out_flags */
    init_mock_pmm();
    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    assert(vmm_get_page_flags(pml4, 0x1000, NULL) == VMM_ERR_NULL);

    /* Non-canonical address */
    assert(vmm_get_page_flags(pml4, 0x0008000000000000ULL, &flags) == VMM_ERR_NON_CANONICAL);
    assert(vmm_clear_page_accessed(pml4, 0x0008000000000000ULL) == VMM_ERR_NON_CANONICAL);
    assert(vmm_clear_page_dirty(pml4, 0x0008000000000000ULL) == VMM_ERR_NON_CANONICAL);
    assert(vmm_set_page_flags_bits(pml4, 0x0008000000000000ULL, 0, 0) == VMM_ERR_NON_CANONICAL);
    assert(vmm_is_page_accessed(pml4, 0x0008000000000000ULL) == false);
    assert(vmm_is_page_dirty(pml4, 0x0008000000000000ULL) == false);

    /* Unmapped page */
    assert(vmm_get_page_flags(pml4, 0x123000, &flags) == VMM_ERR_NOT_MAPPED);
    assert(vmm_clear_page_accessed(pml4, 0x123000) == VMM_ERR_NOT_MAPPED);
    assert(vmm_clear_page_dirty(pml4, 0x123000) == VMM_ERR_NOT_MAPPED);
    assert(vmm_set_page_flags_bits(pml4, 0x123000, 0, 0) == VMM_ERR_NOT_MAPPED);
    assert(vmm_is_page_accessed(pml4, 0x123000) == false);
    assert(vmm_is_page_dirty(pml4, 0x123000) == false);

    printf("[PASS] test_boundary_error_handling\n");
}

static uint8_t mock_heap_arena[64 * 1024];
static uint64_t mock_clock_ms = 0;

static uint64_t test_fault_clock(void) {
    return mock_clock_ms;
}

static void test_per_aspace_fault_isolation_and_real_clock(void) {
    init_mock_pmm();
    assert(kmalloc_init(mock_heap_arena, sizeof(mock_heap_arena)) == 0);
    assert(vmm_init(NULL) == VMM_OK);
    assert(aspace_init_subsystem() == ASPACE_OK);

    aspace_t *as_a = aspace_create();
    aspace_t *as_b = aspace_create();
    assert(as_a != NULL && as_b != NULL);

    page_fault_reset_stats();
    page_fault_enable_prms(true);

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.int_no = 14;

    /* Without clock hook, elapsed interval remains 0 (no synthetic +=10 increments) */
    page_fault_set_clock_hook(NULL);
    for (uint64_t i = 0; i < 4; i++) {
        page_fault_dispatch_for(as_a, 0x100000ULL + i * PAGE_SIZE, PF_ERR_USER, &frame);
    }

    int64_t mean_unwired = -1;
    uint64_t refs_a = 0;
    pattern_tracker_get_stats(page_fault_get_aspace_tracker(as_a), &refs_a, NULL, &mean_unwired, NULL);
    assert(refs_a == 4);
    assert(mean_unwired == 0);

    /* With real monotonic clock hook, inter-fault mean reflects real elapsed ms */
    page_fault_reset_aspace_stats(as_a);
    page_fault_set_clock_hook(test_fault_clock);
    const uint64_t seq_times[5] = { 100, 130, 160, 190, 220 };
    for (uint64_t i = 0; i < 5; i++) {
        mock_clock_ms = seq_times[i];
        page_fault_dispatch_for(as_a, 0x200000ULL + i * PAGE_SIZE, PF_ERR_USER, &frame);
    }

    struct page_fault_stats stats_a;
    struct page_fault_stats stats_b;
    page_fault_get_aspace_stats(as_a, &stats_a);
    page_fault_get_aspace_stats(as_b, &stats_b);
    assert(stats_a.total_faults == 5);
    assert(stats_a.fault_event_samples == 5);
    assert(stats_a.prms_evaluations == 5);
    assert(stats_b.total_faults == 0);
    assert(stats_b.fault_event_samples == 0);

    int64_t mean_a = 0;
    pattern_tracker_get_stats(page_fault_get_aspace_tracker(as_a), &refs_a, NULL, &mean_a, NULL);
    assert(refs_a == 5);
    assert(mean_a == 30);
    assert(pattern_tracker_get_pattern(page_fault_get_aspace_tracker(as_a)) == MEM_PATTERN_SEQUENTIAL);
    assert(pattern_tracker_get_pattern(page_fault_get_aspace_tracker(as_b)) == MEM_PATTERN_UNKNOWN);

    /* Switching active address space routes page_fault_dispatch() to as_b without polluting as_a */
    assert(aspace_switch(as_b) == ASPACE_OK);
    const uint64_t cyc_pages[6] = { 0x400000, 0x500000, 0x600000, 0x400000, 0x500000, 0x600000 };
    for (size_t i = 0; i < 6; i++) {
        mock_clock_ms = 500 + (uint64_t)i * 50;
        page_fault_dispatch(cyc_pages[i], PF_ERR_USER | PF_ERR_WRITE, &frame);
    }

    page_fault_get_aspace_stats(as_a, &stats_a);
    page_fault_get_aspace_stats(as_b, &stats_b);
    assert(stats_a.total_faults == 5);
    assert(stats_b.total_faults == 6);
    assert(stats_b.write_faults == 6);
    assert(stats_b.fault_event_samples == 6);
    assert(pattern_tracker_get_pattern(page_fault_get_aspace_tracker(as_a)) == MEM_PATTERN_SEQUENTIAL);
    assert(pattern_tracker_get_pattern(page_fault_get_aspace_tracker(as_b)) == MEM_PATTERN_CYCLIC);

    int64_t mean_b = 0;
    pattern_tracker_get_stats(page_fault_get_aspace_tracker(as_b), NULL, NULL, &mean_b, NULL);
    assert(mean_b == 50);

    /* Resetting as_a does not disturb as_b */
    page_fault_reset_aspace_stats(as_a);
    page_fault_get_aspace_stats(as_a, &stats_a);
    page_fault_get_aspace_stats(as_b, &stats_b);
    assert(stats_a.total_faults == 0);
    assert(stats_b.total_faults == 6);

    page_fault_set_clock_hook(NULL);
    page_fault_enable_prms(false);
    assert(aspace_switch_kernel() == ASPACE_OK);
    aspace_unref(as_a);
    aspace_unref(as_b);
    page_fault_reset_stats();

    printf("[PASS] test_per_aspace_fault_isolation_and_real_clock\n");
}

int main(void) {
    printf("Starting Zefite OS Unit Tests: Page Fault Dispatcher & Telemetry...\n");

    test_fault_registration_and_query();
    test_fault_dispatch_unhandled_and_stats();
    test_fault_dispatch_handled();
    test_pte_accessed_and_dirty_telemetry();
    test_demand_paging_simulation();
    test_boundary_error_handling();
    test_per_aspace_fault_isolation_and_real_clock();

    printf("All Unit Tests Passed Successfully!\n");
    return 0;
}
