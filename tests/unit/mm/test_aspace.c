#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#include "zefite/mm/aspace.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

#define MOCK_FRAMES 512
static uint8_t mock_memory_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t mock_bitmap[MOCK_FRAMES / 8];
static uint8_t mock_heap_arena[64 * 1024];

static void init_test_environment(void) {
    /* Initialize PMM */
    pmm_init(mock_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)mock_memory_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)mock_memory_pool + (uint64_t)i * PAGE_SIZE);
    }

    /* Initialize Heap */
    kmalloc_init(mock_heap_arena, sizeof(mock_heap_arena));

    /* Initialize VMM */
    vmm_init(NULL);

    /* Initialize Aspace Subsystem */
    aspace_init_subsystem();
}

static void test_aspace_create_and_structure(void) {
    init_test_environment();

    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);
    assert(aspace->refcount == 1);
    assert(aspace->mapped_pages == 0);
    assert(!aspace->is_kernel);
    assert(aspace->pml4_virt != NULL);
    assert(aspace->pml4_phys != 0);

    page_table_t *kernel_pml4 = vmm_get_kernel_pml4();
    assert(kernel_pml4 != NULL);

    /* Verify lower 256 entries (user space) are all 0 */
    for (size_t i = 0; i < VMM_USER_PML4_ENTRIES; i++) {
        assert((*aspace->pml4_virt)[i] == 0);
    }

    /* Verify upper 256 entries (kernel space) exactly mirror kernel PML4 */
    for (size_t i = VMM_KERNEL_PML4_START; i < VMM_ENTRIES_PER_TABLE; i++) {
        assert((*aspace->pml4_virt)[i] == (*kernel_pml4)[i]);
    }

    aspace_unref(aspace);
    printf("[PASS] test_aspace_create_and_structure\n");
}

static void test_aspace_isolation(void) {
    init_test_environment();

    aspace_t *space_a = aspace_create();
    aspace_t *space_b = aspace_create();
    assert(space_a && space_b);

    uint64_t test_vaddr = 0x400000ULL; /* 4 MiB user virtual address */

    /* Allocate physical frame 1 and map into space A */
    uint64_t frame_a = pmm_alloc_frame();
    assert(frame_a != PMM_FRAME_INVALID);
    int rc = aspace_map(space_a, test_vaddr, frame_a, PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_OK);

    /* Allocate physical frame 2 and map into space B at the SAME virtual address */
    uint64_t frame_b = pmm_alloc_frame();
    assert(frame_b != PMM_FRAME_INVALID);
    assert(frame_b != frame_a);
    rc = aspace_map(space_b, test_vaddr, frame_b, PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_OK);

    /* Verify complete address space isolation */
    assert(aspace_virt_to_phys(space_a, test_vaddr) == frame_a);
    assert(aspace_virt_to_phys(space_b, test_vaddr) == frame_b);

    /* Unmap from space A; verify space B remains intact */
    rc = aspace_unmap(space_a, test_vaddr, PAGE_SIZE, true);
    assert(rc == ASPACE_OK);
    assert(aspace_virt_to_phys(space_a, test_vaddr) == 0);
    assert(aspace_virt_to_phys(space_b, test_vaddr) == frame_b);

    aspace_unref(space_a);
    aspace_unref(space_b);
    printf("[PASS] test_aspace_isolation\n");
}

static void test_aspace_fail_closed_validation(void) {
    init_test_environment();

    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);

    uint64_t dummy_frame = pmm_alloc_frame();
    assert(dummy_frame != PMM_FRAME_INVALID);

    /* NULL aspace */
    assert(aspace_map(NULL, 0x10000, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_NULL);
    assert(aspace_unmap(NULL, 0x10000, PAGE_SIZE, false) == ASPACE_ERR_NULL);
    assert(aspace_alloc(NULL, 0x10000, PAGE_SIZE, 0) == ASPACE_ERR_NULL);

    /* Null Guard Page (< 0x1000) */
    assert(aspace_map(aspace, 0x0, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_map(aspace, 0x800, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_alloc(aspace, 0x0, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_unmap(aspace, 0x0, PAGE_SIZE, false) == ASPACE_ERR_INVALID);

    /* Unaligned addresses */
    assert(aspace_map(aspace, 0x1005, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_map(aspace, 0x1000, dummy_frame + 5, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_alloc(aspace, 0x1005, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_unmap(aspace, 0x1005, PAGE_SIZE, false) == ASPACE_ERR_INVALID);

    /* Non-canonical hole */
    assert(aspace_map(aspace, 0x0000800000000000ULL, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_alloc(aspace, 0x0000800000000000ULL, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);

    /* Kernel space addresses (>= 0xFFFF800000000000ULL) */
    assert(aspace_map(aspace, 0xFFFF800000000000ULL, dummy_frame, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);
    assert(aspace_alloc(aspace, 0xFFFF800000000000ULL, PAGE_SIZE, 0) == ASPACE_ERR_INVALID);

    /* Integer wrap-around attack */
    assert(aspace_map(aspace, 0xFFFFFFFFFFFFF000ULL, dummy_frame, 8192, 0) == ASPACE_ERR_INVALID);
    assert(aspace_alloc(aspace, 0xFFFFFFFFFFFFF000ULL, 8192, 0) == ASPACE_ERR_INVALID);

    pmm_free_frame(dummy_frame);
    aspace_unref(aspace);
    printf("[PASS] test_aspace_fail_closed_validation\n");
}

static void test_aspace_alloc_anonymous_and_zeroed(void) {
    init_test_environment();

    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);

    uint64_t target_vaddr = 0x200000ULL;
    size_t alloc_size = 2 * PAGE_SIZE; /* 8 KiB (2 pages) */

    int rc = aspace_alloc(aspace, target_vaddr, alloc_size, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_OK);
    assert(aspace->mapped_pages == 2);

    uint64_t phys_0 = aspace_virt_to_phys(aspace, target_vaddr);
    uint64_t phys_1 = aspace_virt_to_phys(aspace, target_vaddr + PAGE_SIZE);
    assert(phys_0 != 0 && phys_1 != 0);
    assert(phys_0 != phys_1);

    /* Verify newly allocated pages are clean zeroed */
    uint8_t *ptr0 = (uint8_t *)vmm_phys_to_virt(phys_0);
    uint8_t *ptr1 = (uint8_t *)vmm_phys_to_virt(phys_1);
    for (size_t i = 0; i < PAGE_SIZE; i++) {
        assert(ptr0[i] == 0);
        assert(ptr1[i] == 0);
    }

    /* Attempt to re-allocate already mapped region -> should fail with ASPACE_ERR_ALREADY */
    rc = aspace_alloc(aspace, target_vaddr, PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_ERR_ALREADY);

    /* Unmap and free frames */
    rc = aspace_unmap(aspace, target_vaddr, alloc_size, true);
    assert(rc == ASPACE_OK);
    assert(aspace->mapped_pages == 0);
    assert(aspace_virt_to_phys(aspace, target_vaddr) == 0);
    assert(aspace_virt_to_phys(aspace, target_vaddr + PAGE_SIZE) == 0);

    aspace_unref(aspace);
    printf("[PASS] test_aspace_alloc_anonymous_and_zeroed\n");
}

static void test_aspace_permissions(void) {
    init_test_environment();

    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);

    uint64_t test_va = 0x500000ULL;

    /* Allocate page read-only */
    int rc = aspace_alloc(aspace, test_va, PAGE_SIZE, 0);
    assert(rc == ASPACE_OK);

    /* Update permissions to writable | no-exec */
    rc = aspace_set_permissions(aspace, test_va, PAGE_SIZE, VMM_FLAG_WRITABLE | VMM_FLAG_NO_EXEC);
    assert(rc == ASPACE_OK);

    /* Update permissions on unmapped address -> returns ASPACE_ERR_NOT_FOUND */
    rc = aspace_set_permissions(aspace, 0x900000ULL, PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_ERR_NOT_FOUND);

    aspace_unref(aspace);
    printf("[PASS] test_aspace_permissions\n");
}

static void test_aspace_refcounting_and_destruction(void) {
    init_test_environment();

    uint64_t initial_free_frames = pmm_get_free_frames();
    size_t initial_heap_bytes = kmalloc_get_used_bytes();

    /* Create address space */
    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);

    /* Allocate multiple pages across different table branches */
    int rc = aspace_alloc(aspace, 0x1000000ULL, 8 * PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_OK);
    rc = aspace_alloc(aspace, 0x40000000ULL, 4 * PAGE_SIZE, VMM_FLAG_WRITABLE);
    assert(rc == ASPACE_OK);

    /* Free frames must have decreased */
    assert(pmm_get_free_frames() < initial_free_frames);

    /* Reference counting */
    aspace_ref(aspace);
    assert(aspace->refcount == 2);
    aspace_ref(aspace);
    assert(aspace->refcount == 3);

    /* Unref: should not destroy yet */
    aspace_unref(aspace);
    assert(aspace->refcount == 2);
    aspace_unref(aspace);
    assert(aspace->refcount == 1);

    /* Final unref: triggers complete destruction and memory reclamation */
    aspace_unref(aspace);

    /* Verify 100% reclamation of all physical frames back to PMM */
    uint64_t final_free_frames = pmm_get_free_frames();
    assert(final_free_frames == initial_free_frames);

    /* Verify 100% reclamation of heap bytes */
    size_t final_heap_bytes = kmalloc_get_used_bytes();
    assert(final_heap_bytes == initial_heap_bytes);

    printf("[PASS] test_aspace_refcounting_and_destruction\n");
}

static void test_aspace_context_switching(void) {
    init_test_environment();

    aspace_t *kernel_sp = aspace_get_kernel();
    assert(kernel_sp != NULL);
    assert(aspace_get_current() == kernel_sp);

    aspace_t *space_1 = aspace_create();
    aspace_t *space_2 = aspace_create();
    assert(space_1 && space_2);

    /* Switch to Space 1 */
    int rc = aspace_switch(space_1);
    assert(rc == ASPACE_OK);
    assert(aspace_get_current() == space_1);
    assert(vmm_get_active_pml4() == space_1->pml4_phys);

    /* Switch to Space 2 */
    rc = aspace_switch(space_2);
    assert(rc == ASPACE_OK);
    assert(aspace_get_current() == space_2);
    assert(vmm_get_active_pml4() == space_2->pml4_phys);

    /* Destroying active space 2 must automatically switch active aspace back to kernel */
    aspace_unref(space_2);
    assert(aspace_get_current() == kernel_sp);
    assert(vmm_get_active_pml4() == kernel_sp->pml4_phys);

    aspace_unref(space_1);
    printf("[PASS] test_aspace_context_switching\n");
}

static void test_aspace_unmap_holes_and_perm_preflight(void) {
    init_test_environment();

    aspace_t *aspace = aspace_create();
    assert(aspace != NULL);

    uint64_t base = 0x800000ULL;
    assert(aspace_alloc(aspace, base, 3 * PAGE_SIZE, 0) == ASPACE_OK);
    assert(aspace->mapped_pages == 3);

    /* Punch a hole in the middle, then unmap the full 3-page span (VM05). */
    assert(aspace_unmap(aspace, base + PAGE_SIZE, PAGE_SIZE, true) == ASPACE_OK);
    assert(aspace->mapped_pages == 2);
    assert(aspace_unmap(aspace, base, 3 * PAGE_SIZE, true) == ASPACE_OK);
    assert(aspace->mapped_pages == 0);
    for (size_t i = 0; i < 3; i++) {
        assert(aspace_virt_to_phys(aspace, base + i * PAGE_SIZE) == 0);
    }

    /* Allocate 2 pages read-only, leave page 2 unmapped, and fail permission update (VM06). */
    assert(aspace_alloc(aspace, base, 2 * PAGE_SIZE, 0) == ASPACE_OK);
    assert(aspace_set_permissions(aspace, base, 3 * PAGE_SIZE,
                                  VMM_FLAG_WRITABLE | VMM_FLAG_NO_EXEC) == ASPACE_ERR_NOT_FOUND);
    for (size_t i = 0; i < 2; i++) {
        uint64_t flags = 0;
        assert(vmm_get_page_flags(aspace->pml4_virt, base + i * PAGE_SIZE, &flags) == VMM_OK);
        assert((flags & (VMM_FLAG_WRITABLE | VMM_FLAG_NO_EXEC)) == 0);
    }

    aspace_unref(aspace);
    printf("[PASS] test_aspace_unmap_holes_and_perm_preflight\n");
}

int main(void) {
    assert(aspace_init_subsystem() == ASPACE_ERR_INVALID);
    assert(aspace_get_current() == NULL);
    printf("Running Zefite OS Unit Tests: User Address-Space Model (aspace_t)\n");
    test_aspace_create_and_structure();
    test_aspace_isolation();
    test_aspace_fail_closed_validation();
    test_aspace_alloc_anonymous_and_zeroed();
    test_aspace_permissions();
    test_aspace_refcounting_and_destruction();
    test_aspace_context_switching();
    test_aspace_unmap_holes_and_perm_preflight();
    printf("All user address-space unit tests passed successfully!\n");
    return 0;
}
