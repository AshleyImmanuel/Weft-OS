#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include "zefite/mm/vmm.h"
#include "zefite/mm/pmm.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

static uint8_t mock_memory_pool[128 * 4096] __attribute__((aligned(4096)));
static uint8_t mock_bitmap[16];

static void init_mock_pmm(void) {
    pmm_init(mock_bitmap, 128);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    /* Free all frames except frame 0 */
    for (int i = 1; i < 128; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + (uint64_t)i * PAGE_SIZE);
    }
}

static void test_bootstrap_allocation_failure(void) {
    for (size_t available = 0; available < 4; available++) {
        pmm_init(mock_bitmap, 128);
        pmm_set_base_address((uint64_t)mock_memory_pool);
        for (size_t i = 1; i <= available; i++) {
            pmm_free_frame((uint64_t)mock_memory_pool + i * PAGE_SIZE);
        }
        assert(vmm_init(NULL) == VMM_ERR_OOM);
        assert(vmm_get_kernel_pml4() == NULL);
        assert(vmm_get_kernel_pml4_phys() == 0);
        assert(vmm_get_active_pml4() == 0);
        assert(pmm_get_free_frames() == available);
    }
    pmm_free_frame((uint64_t)mock_memory_pool + 4 * PAGE_SIZE);
    pmm_free_frame((uint64_t)mock_memory_pool + 5 * PAGE_SIZE);
    assert(vmm_init(NULL) == VMM_OK);
    /* Host construction consumes exactly PML4 + PDPT + PD + PT. */
    assert(pmm_get_free_frames() == 1);
    assert(vmm_virt_to_phys(vmm_get_kernel_pml4(), PAGE_SIZE) == PAGE_SIZE);
    assert(vmm_virt_to_phys(vmm_get_kernel_pml4(), 2 * PAGE_SIZE) == 2 * PAGE_SIZE);
    /* Guard page 0 must remain unmapped. */
    assert(vmm_virt_to_phys(vmm_get_kernel_pml4(), 0) == 0);
}

static void test_vmm_canonical(void) {
    /* Valid lower half */
    assert(vmm_is_canonical(0x0));
    assert(vmm_is_canonical(0x1000));
    assert(vmm_is_canonical(0x00007FFFFFFFFFFFULL));

    /* Valid higher half (kernel space) */
    assert(vmm_is_canonical(0xFFFF800000000000ULL));
    assert(vmm_is_canonical(0xFFFFFFFFFFFFFFFFULL));

    /* Non-canonical addresses */
    assert(!vmm_is_canonical(0x0000800000000000ULL));
    assert(!vmm_is_canonical(0x0001000000000000ULL));
    assert(!vmm_is_canonical(0x8000000000000000ULL));

    printf("[PASS] test_vmm_canonical\n");
}

static void test_range_failure_preserves_neighbor(void) {
    pmm_init(mock_bitmap, 128);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    for (size_t i = 1; i <= 4; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + i * PAGE_SIZE);
    }
    page_table_t *root = (page_table_t *)pmm_alloc_frame();
    memset(root, 0, sizeof(*root));
    assert(vmm_map_page(root, PAGE_SIZE, PAGE_SIZE, VMM_FLAG_WRITABLE) == VMM_OK);
    /* The first new leaf fits the existing PT; the next needs another PT. */
    const uint64_t last_in_pt = (VMM_ENTRIES_PER_TABLE - 1) * PAGE_SIZE;
    assert(vmm_map_range(root, last_in_pt, 2 * PAGE_SIZE, 2 * PAGE_SIZE,
                         VMM_FLAG_WRITABLE) == VMM_ERR_OOM);
    assert(vmm_virt_to_phys(root, last_in_pt) == 0);
    assert(vmm_virt_to_phys(root, PAGE_SIZE) == PAGE_SIZE);
    assert(pmm_get_free_frames() == 0);
}

static void test_vmm_map_and_lookup(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /* Map 0x100000 (virt) to 0x200000 (phys) */
    int rc = vmm_map_page(pml4, 0x100000, 0x200000, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);

    /* Lookup physical address */
    uint64_t translated = vmm_virt_to_phys(pml4, 0x100000);
    assert(translated == 0x200000);

    /* Lookup address with page offset */
    translated = vmm_virt_to_phys(pml4, 0x1005A8);
    assert(translated == 0x2005A8);

    /* Lookup unmapped address */
    assert(vmm_virt_to_phys(pml4, 0x300000) == 0);

    printf("[PASS] test_vmm_map_and_lookup\n");
}

static void test_vmm_unmap(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    int rc = vmm_map_page(pml4, 0x100000, 0x200000, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x100000) == 0x200000);

    /* Unmap page */
    rc = vmm_unmap_page(pml4, 0x100000);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x100000) == 0);

    /* Unmap already unmapped page */
    rc = vmm_unmap_page(pml4, 0x100000);
    assert(rc == VMM_ERR_NOT_MAPPED);

    printf("[PASS] test_vmm_unmap\n");
}

static void test_vmm_range_mapping(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    uint64_t virt_base = 0xFFFF800000000000ULL;
    uint64_t phys_base = 0x400000ULL;
    size_t size = 64 * 1024; /* 16 pages */

    int rc = vmm_map_range(pml4, virt_base, phys_base, size, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);

    /* Verify each mapped page */
    for (size_t i = 0; i < 16; i++) {
        uint64_t v = virt_base + i * PAGE_SIZE;
        uint64_t p = phys_base + i * PAGE_SIZE;
        assert(vmm_virt_to_phys(pml4, v) == p);
    }

    /* Unmap entire range */
    rc = vmm_unmap_range(pml4, virt_base, size);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, virt_base) == 0);

    printf("[PASS] test_vmm_range_mapping\n");
}

static void test_vmm_permission_update(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /* Map read-only */
    int rc = vmm_map_page(pml4, 0x500000, 0x600000, VMM_FLAG_PRESENT);
    assert(rc == VMM_OK);

    /* Update permissions to writable */
    rc = vmm_set_permissions(pml4, 0x500000, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, 0x500000) == 0x600000);

    /* Attempt permissions update on unmapped page */
    rc = vmm_set_permissions(pml4, 0x900000, VMM_FLAG_PRESENT);
    assert(rc == VMM_ERR_NOT_MAPPED);

    printf("[PASS] test_vmm_permission_update\n");
}

static void test_vmm_invalid_inputs(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /* NULL pml4 */
    assert(vmm_map_page(NULL, 0x100000, 0x200000, VMM_FLAG_PRESENT) == VMM_ERR_NULL);
    assert(vmm_unmap_page(NULL, 0x100000) == VMM_ERR_NULL);

    /* Non-canonical virtual address */
    assert(vmm_map_page(pml4, 0x0000800000000000ULL, 0x1000, VMM_FLAG_PRESENT) == VMM_ERR_NON_CANONICAL);
    assert(vmm_unmap_page(pml4, 0x0000800000000000ULL) == VMM_ERR_NON_CANONICAL);

    /* Unaligned address */
    assert(vmm_map_page(pml4, 0x1005, 0x2000, VMM_FLAG_PRESENT) == VMM_ERR_UNALIGNED);
    assert(vmm_map_page(pml4, 0x1000, 0x2005, VMM_FLAG_PRESENT) == VMM_ERR_UNALIGNED);
    assert(vmm_unmap_page(pml4, 0x1005) == VMM_ERR_UNALIGNED);

    /* Map page twice */
    assert(vmm_map_page(pml4, 0x1000, 0x2000, VMM_FLAG_PRESENT) == VMM_OK);
    assert(vmm_map_page(pml4, 0x1000, 0x3000, VMM_FLAG_PRESENT) == VMM_ERR_ALREADY_MAPPED);

    printf("[PASS] test_vmm_invalid_inputs\n");
}

static void test_vmm_table_reclamation_and_bulk_flush(void) {
    init_mock_pmm();

    uint64_t initial_free = pmm_get_free_frames();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    uint64_t free_after_pml4 = pmm_get_free_frames();
    assert(free_after_pml4 == initial_free - 1);

    /* Map a single page into a new PML4/PDPT/PD branch */
    uint64_t test_virt = 0x40000000ULL; /* 1 GiB */
    uint64_t test_phys = 0x1000000ULL;
    int rc = vmm_map_page(pml4, test_virt, test_phys, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);

    /* Mapping created PDPT, PD, and PT (3 new frames allocated) */
    uint64_t free_after_map = pmm_get_free_frames();
    assert(free_after_map == free_after_pml4 - 3);

    /* Unmap the page: should reclaim PT, PD, and PDPT tables */
    rc = vmm_unmap_page(pml4, test_virt);
    assert(rc == VMM_OK);
    assert(vmm_virt_to_phys(pml4, test_virt) == 0);

    /* Verify all intermediate table frames were reclaimed back to PMM */
    uint64_t free_after_unmap = pmm_get_free_frames();
    assert(free_after_unmap == free_after_pml4);

    /* Test bulk range mapping and unmapping exceeding TLB threshold */
    rc = vmm_map_range(pml4, 0x80000000ULL, 0x2000000ULL, 64 * PAGE_SIZE, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(rc == VMM_OK);

    rc = vmm_unmap_range(pml4, 0x80000000ULL, 64 * PAGE_SIZE);
    assert(rc == VMM_OK);
    assert(pmm_get_free_frames() == free_after_pml4);

    printf("[PASS] test_vmm_table_reclamation_and_bulk_flush\n");
}

/* Phase-B regression: VMM_FLAG_HUGE requests are rejected at every entry
   point (ADR-0135 amendment 2: 4 KiB leaves only). */
static void test_vmm_huge_flag_rejected(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    assert(vmm_map_page(pml4, 0x200000, 0x200000,
                        VMM_FLAG_PRESENT | VMM_FLAG_HUGE) == VMM_ERR_UNSUPPORTED);
    assert(vmm_map_range(pml4, 0x200000, 0x200000, 2 * 1024 * 1024,
                         VMM_FLAG_PRESENT | VMM_FLAG_HUGE) == VMM_ERR_UNSUPPORTED);
    /* set_permissions with HUGE must not corrupt an existing 4K mapping. */
    assert(vmm_map_page(pml4, 0x200000, 0x300000, VMM_FLAG_PRESENT) == VMM_OK);
    assert(vmm_set_permissions(pml4, 0x200000,
                               VMM_FLAG_PRESENT | VMM_FLAG_HUGE) == VMM_ERR_UNSUPPORTED);
    assert(vmm_virt_to_phys(pml4, 0x200000) == 0x300000);
    assert(pmm_get_free_frames() > 0);

    printf("[PASS] test_vmm_huge_flag_rejected\n");
}

/* Phase-B regression: range rounding overflow and physical width checks. */
static void test_vmm_range_overflow_checks(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /* Size that wraps when rounded up to a page boundary. */
    assert(vmm_map_range(pml4, 0x1000, 0x1000, SIZE_MAX - PAGE_SIZE + 2,
                         VMM_FLAG_PRESENT) == VMM_ERR_OVERFLOW);
    /* Size unrepresentable in pages. */
    assert(vmm_map_range(pml4, 0x1000, 0x1000, SIZE_MAX,
                         VMM_FLAG_PRESENT) == VMM_ERR_OVERFLOW);
    /* Zero size is a no-op, not an error. */
    assert(vmm_map_range(pml4, 0x1000, 0x1000, 0, VMM_FLAG_PRESENT) == VMM_OK);
    assert(vmm_unmap_range(pml4, 0x1000, 0) == VMM_OK);

    /* Physical address beyond the reported width (host reports 52 bits). */
    assert(vmm_map_page(pml4, 0x1000, 1ULL << 53,
                        VMM_FLAG_PRESENT) == VMM_ERR_OVERFLOW);
    assert(vmm_map_range(pml4, 0x1000, 1ULL << 53, PAGE_SIZE,
                         VMM_FLAG_PRESENT) == VMM_ERR_OVERFLOW);
    /* The failed calls must not have consumed or mapped anything. */
    assert(vmm_virt_to_phys(pml4, 0x1000) == 0);

    printf("[PASS] test_vmm_range_overflow_checks\n");
}

/* Phase-B regression: unmap_range aggregates the first error but still
   unmaps every valid page (VM05). */
static void test_vmm_unmap_range_error_aggregation(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    assert(vmm_map_range(pml4, 0x100000, 0x100000, 4 * PAGE_SIZE,
                         VMM_FLAG_PRESENT) == VMM_OK);
    /* Punch a hole in the middle. */
    assert(vmm_unmap_page(pml4, 0x102000) == VMM_OK);

    assert(vmm_unmap_range(pml4, 0x100000, 4 * PAGE_SIZE) == VMM_ERR_NOT_MAPPED);
    /* Every page is gone despite the aggregated error. */
    for (uint64_t v = 0x100000; v < 0x104000; v += PAGE_SIZE) {
        assert(vmm_virt_to_phys(pml4, v) == 0);
    }

    printf("[PASS] test_vmm_unmap_range_error_aggregation\n");
}

/* Phase-B regression: unmap_page_ex reports the frame that was released. */
static void test_vmm_unmap_page_ex_reports_frame(void) {
    init_mock_pmm();

    uint64_t pml4_phys = pmm_alloc_frame();
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    assert(vmm_map_page(pml4, 0x100000, 0xABC000, VMM_FLAG_PRESENT) == VMM_OK);
    uint64_t freed_phys = 0xDEAD0000;
    assert(vmm_unmap_page_ex(pml4, 0x100000, false, &freed_phys) == VMM_OK);
    assert(freed_phys == 0xABC000);
    assert(vmm_unmap_page_ex(pml4, 0x100000, false, &freed_phys) == VMM_ERR_NOT_MAPPED);

    printf("[PASS] test_vmm_unmap_page_ex_reports_frame\n");
}

/* Host translation contract: physical addresses translate identity so page
   tables in the mock pool stay dereferenceable. The direct-map translation
   mode is target behavior verified in QEMU. */
static void test_vmm_phys_to_virt_host_contract(void) {
    assert(vmm_direct_map_active() == false);
    assert((uintptr_t)vmm_phys_to_virt(0x2000) == 0x2000);
    assert((uintptr_t)vmm_phys_to_virt(0x100000ULL) == 0x100000ULL);

    printf("[PASS] test_vmm_phys_to_virt_host_contract\n");
}

static void test_vmm_map_mmio(void) {
    init_mock_pmm();
    assert(vmm_init(NULL) == VMM_OK);

    void *mmio_virt = NULL;
    assert(vmm_map_mmio(0, 0x1000, &mmio_virt) == VMM_ERR_NULL);
    assert(vmm_map_mmio(0xFEBF0000ULL, 0, &mmio_virt) == VMM_ERR_NULL);
    assert(vmm_map_mmio(0xFEBF0000ULL, 0x1000, NULL) == VMM_ERR_NULL);

    /* Unaligned BAR spanning 2 pages maps uncached into direct-map window. */
    assert(vmm_map_mmio(0xFEBF0800ULL, 0x1000, &mmio_virt) == VMM_OK);
    assert((uint64_t)(uintptr_t)mmio_virt == VMM_DIRECT_MAP_BASE + 0xFEBF0800ULL);
    assert(vmm_virt_to_phys(vmm_get_kernel_pml4(), VMM_DIRECT_MAP_BASE + 0xFEBF0000ULL) == 0xFEBF0000ULL);
    assert(vmm_virt_to_phys(vmm_get_kernel_pml4(), VMM_DIRECT_MAP_BASE + 0xFEBF1000ULL) == 0xFEBF1000ULL);

    uint64_t flags = 0;
    assert(vmm_get_page_flags(vmm_get_kernel_pml4(), VMM_DIRECT_MAP_BASE + 0xFEBF0000ULL, &flags) == VMM_OK);
    assert((flags & (VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE)) ==
           (VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE));

    /* Idempotent remap of identical MMIO pages succeeds. */
    void *mmio_again = NULL;
    assert(vmm_map_mmio(0xFEBF0000ULL, 0x2000, &mmio_again) == VMM_OK);
    assert((uint64_t)(uintptr_t)mmio_again == VMM_DIRECT_MAP_BASE + 0xFEBF0000ULL);

    /* Conflict with a different physical frame at same VA must fail. */
    assert(vmm_map_page(vmm_get_kernel_pml4(), VMM_DIRECT_MAP_BASE + 0xFEBF2000ULL,
                        0x123000ULL, VMM_FLAG_PRESENT) == VMM_OK);
    assert(vmm_map_mmio(0xFEBF1000ULL, 0x2000, &mmio_again) == VMM_ERR_ALREADY_MAPPED);

    printf("[PASS] test_vmm_map_mmio\n");
}

/* AU01 / VM02 regression: synthetic 2 MiB PDE and 1 GiB PDPTE huge-leaf
   translation, flags lookup, rejection on mutation/unmap, and safe destroy. */
static void test_vmm_synthetic_huge_leaves(void) {
    init_mock_pmm();
    assert(vmm_init(NULL) == VMM_OK);

    uint64_t pml4_phys = 0;
    page_table_t *pml4 = vmm_create_user_pml4(&pml4_phys);
    uint64_t pdpt_phys = pmm_alloc_frame();
    uint64_t pd_phys = pmm_alloc_frame();
    assert(pml4 != NULL && pml4_phys != 0 && pdpt_phys != PMM_FRAME_INVALID && pd_phys != PMM_FRAME_INVALID);

    page_table_t *pdpt = (page_table_t *)pdpt_phys;
    page_table_t *pd = (page_table_t *)pd_phys;
    memset(pdpt, 0, sizeof(page_table_t));
    memset(pd, 0, sizeof(page_table_t));

    /* Wire PML4[0] -> PDPT, PDPT[0] -> PD. */
    (*pml4)[0] = pdpt_phys | VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_USER;
    (*pdpt)[0] = pd_phys | VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_USER;

    /* Install synthetic 2 MiB leaf at VA 0x200000 -> PA 0x400000. */
    const uint64_t va_2m = 0x200000ULL;
    const uint64_t pa_2m = 0x400000ULL;
    const uint64_t flags_2m = VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_USER | VMM_FLAG_HUGE;
    (*pd)[VMM_PD_INDEX(va_2m)] = pa_2m | flags_2m;

    /* Install synthetic 1 GiB leaf at VA 0x40000000 -> PA 0x80000000. */
    const uint64_t va_1g = 0x40000000ULL;
    const uint64_t pa_1g = 0x80000000ULL;
    const uint64_t flags_1g = VMM_FLAG_PRESENT | VMM_FLAG_USER | VMM_FLAG_HUGE;
    (*pdpt)[VMM_PDPT_INDEX(va_1g)] = pa_1g | flags_1g;

    /* Level-aware translation inside both leaves. */
    assert(vmm_virt_to_phys(pml4, va_2m) == pa_2m);
    assert(vmm_virt_to_phys(pml4, va_2m + 0x12345ULL) == pa_2m + 0x12345ULL);
    assert(vmm_virt_to_phys(pml4, va_2m + 0x1FFFFFULL) == pa_2m + 0x1FFFFFULL);
    assert(vmm_virt_to_phys(pml4, va_1g) == pa_1g);
    assert(vmm_virt_to_phys(pml4, va_1g + 0x2345678ULL) == pa_1g + 0x2345678ULL);
    assert(vmm_virt_to_phys(pml4, va_1g + 0x3FFFFFFFULL) == pa_1g + 0x3FFFFFFFULL);

    /* Flags lookup reports leaf attributes accurately. */
    uint64_t out_flags = 0;
    assert(vmm_get_page_flags(pml4, va_2m + 0x2000ULL, &out_flags) == VMM_OK);
    assert((out_flags & flags_2m) == flags_2m);
    assert(vmm_get_page_flags(pml4, va_1g + 0x4000ULL, &out_flags) == VMM_OK);
    assert((out_flags & flags_1g) == flags_1g);

    /* Mutation and unmap must reject huge leaves without altering entries. */
    uint64_t orig_pde = (*pd)[VMM_PD_INDEX(va_2m)];
    uint64_t orig_pdpte = (*pdpt)[VMM_PDPT_INDEX(va_1g)];
    assert(vmm_set_permissions(pml4, va_2m, VMM_FLAG_PRESENT) == VMM_ERR_UNSUPPORTED);
    assert(vmm_set_permissions(pml4, va_1g, VMM_FLAG_PRESENT) == VMM_ERR_UNSUPPORTED);
    assert(vmm_unmap_page(pml4, va_2m) == VMM_ERR_UNSUPPORTED);
    assert(vmm_unmap_page(pml4, va_1g) == VMM_ERR_UNSUPPORTED);
    assert(vmm_map_page(pml4, va_2m, 0x500000ULL, VMM_FLAG_PRESENT) == VMM_ERR_ALREADY_MAPPED);
    assert(vmm_map_page(pml4, va_1g, 0x90000000ULL, VMM_FLAG_PRESENT) == VMM_ERR_ALREADY_MAPPED);
    assert((*pd)[VMM_PD_INDEX(va_2m)] == orig_pde);
    assert((*pdpt)[VMM_PDPT_INDEX(va_1g)] == orig_pdpte);

    /* Destroy must skip huge leaves instead of freeing unowned base frames;
       only the 3 intermediate/root table frames return to the pool. */
    uint64_t free_before_destroy = pmm_get_free_frames();
    assert(vmm_destroy_user_pml4(pml4, true) == VMM_OK);
    assert(pmm_get_free_frames() == free_before_destroy + 3ULL);

    printf("[PASS] test_vmm_synthetic_huge_leaves\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Virtual Memory Manager (4-Level Paging)\n");
    test_vmm_canonical();
    test_bootstrap_allocation_failure();
    test_range_failure_preserves_neighbor();
    test_vmm_map_and_lookup();
    test_vmm_unmap();
    test_vmm_range_mapping();
    test_vmm_permission_update();
    test_vmm_invalid_inputs();
    test_vmm_table_reclamation_and_bulk_flush();
    test_vmm_huge_flag_rejected();
    test_vmm_range_overflow_checks();
    test_vmm_unmap_range_error_aggregation();
    test_vmm_unmap_page_ex_reports_frame();
    test_vmm_phys_to_virt_host_contract();
    test_vmm_map_mmio();
    test_vmm_synthetic_huge_leaves();
    printf("All virtual memory manager unit tests passed successfully!\n");
    return 0;
}

