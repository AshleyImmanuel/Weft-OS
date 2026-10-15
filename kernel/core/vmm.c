#include "zefite/mm/vmm.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static page_table_t *kernel_pml4 = NULL;

page_table_t *vmm_get_kernel_pml4(void) {
    return kernel_pml4;
}

static page_table_t *get_or_create_table(page_table_entry_t *entry, uint64_t flags) {
    if (!entry) return NULL;

    if (*entry & VMM_FLAG_PRESENT) {
        return (page_table_t *)(*entry & VMM_FRAME_MASK);
    }

    uint64_t frame = pmm_alloc_frame();
    if (frame == PMM_FRAME_INVALID) {
        return NULL;
    }

    kmemset((void *)frame, 0, sizeof(page_table_t));

    *entry = (frame & VMM_FRAME_MASK) | VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | (flags & VMM_FLAG_USER);
    return (page_table_t *)frame;
}

int vmm_map_page(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }
    if ((virt_addr & (PAGE_SIZE - 1)) != 0 || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }

    uint64_t pml4_idx = VMM_PML4_INDEX(virt_addr);
    uint64_t pdpt_idx = VMM_PDPT_INDEX(virt_addr);
    uint64_t pd_idx   = VMM_PD_INDEX(virt_addr);
    uint64_t pt_idx   = VMM_PT_INDEX(virt_addr);

    page_table_t *pdpt = get_or_create_table(&pml4[0][pml4_idx], flags);
    if (!pdpt) return VMM_ERR_OOM;

    page_table_t *pd = get_or_create_table(&pdpt[0][pdpt_idx], flags);
    if (!pd) return VMM_ERR_OOM;

    page_table_t *pt = get_or_create_table(&pd[0][pd_idx], flags);
    if (!pt) return VMM_ERR_OOM;

    if (pt[0][pt_idx] & VMM_FLAG_PRESENT) {
        return VMM_ERR_ALREADY_MAPPED;
    }

    pt[0][pt_idx] = (phys_addr & VMM_FRAME_MASK) | (flags & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
    vmm_invlpg(virt_addr);

    return VMM_OK;
}

int vmm_unmap_page(page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }
    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }

    uint64_t pml4_idx = VMM_PML4_INDEX(virt_addr);
    uint64_t pdpt_idx = VMM_PDPT_INDEX(virt_addr);
    uint64_t pd_idx   = VMM_PD_INDEX(virt_addr);
    uint64_t pt_idx   = VMM_PT_INDEX(virt_addr);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pdpt = (page_table_t *)(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pd = (page_table_t *)(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pt = (page_table_t *)(pd[0][pd_idx] & VMM_FRAME_MASK);

    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }

    pt[0][pt_idx] = 0;
    vmm_invlpg(virt_addr);

    return VMM_OK;
}

int vmm_map_range(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags) {
    if (size == 0) return VMM_OK;

    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (size_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        uint64_t p = phys_addr + i * PAGE_SIZE;
        int rc = vmm_map_page(pml4, v, p, flags);
        if (rc != VMM_OK) {
            /* Roll back already mapped pages */
            for (size_t j = 0; j < i; j++) {
                vmm_unmap_page(pml4, virt_addr + j * PAGE_SIZE);
            }
            return rc;
        }
    }
    return VMM_OK;
}

int vmm_unmap_range(page_table_t *pml4, uint64_t virt_addr, size_t size) {
    if (size == 0) return VMM_OK;

    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (size_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        vmm_unmap_page(pml4, v);
    }
    return VMM_OK;
}

uint64_t vmm_virt_to_phys(const page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4 || !vmm_is_canonical(virt_addr)) {
        return 0;
    }

    uint64_t pml4_idx = VMM_PML4_INDEX(virt_addr);
    uint64_t pdpt_idx = VMM_PDPT_INDEX(virt_addr);
    uint64_t pd_idx   = VMM_PD_INDEX(virt_addr);
    uint64_t pt_idx   = VMM_PT_INDEX(virt_addr);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) {
        return 0;
    }
    const page_table_t *pdpt = (const page_table_t *)(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        return 0;
    }
    const page_table_t *pd = (const page_table_t *)(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        return 0;
    }

    /* Check for 2 MiB Huge Page */
    if (pd[0][pd_idx] & VMM_FLAG_HUGE) {
        return (pd[0][pd_idx] & 0x000FFFFFFFE00000ULL) | (virt_addr & 0x1FFFFFULL);
    }

    const page_table_t *pt = (const page_table_t *)(pd[0][pd_idx] & VMM_FRAME_MASK);
    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        return 0;
    }

    return (pt[0][pt_idx] & VMM_FRAME_MASK) | VMM_PAGE_OFFSET(virt_addr);
}

int vmm_set_permissions(page_table_t *pml4, uint64_t virt_addr, uint64_t flags) {
    if (!pml4 || !vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }
    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }

    uint64_t pml4_idx = VMM_PML4_INDEX(virt_addr);
    uint64_t pdpt_idx = VMM_PDPT_INDEX(virt_addr);
    uint64_t pd_idx   = VMM_PD_INDEX(virt_addr);
    uint64_t pt_idx   = VMM_PT_INDEX(virt_addr);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) return VMM_ERR_NOT_MAPPED;
    page_table_t *pdpt = (page_table_t *)(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) return VMM_ERR_NOT_MAPPED;
    page_table_t *pd = (page_table_t *)(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) return VMM_ERR_NOT_MAPPED;
    page_table_t *pt = (page_table_t *)(pd[0][pd_idx] & VMM_FRAME_MASK);

    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) return VMM_ERR_NOT_MAPPED;

    uint64_t phys_frame = pt[0][pt_idx] & VMM_FRAME_MASK;
    pt[0][pt_idx] = phys_frame | (flags & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
    vmm_invlpg(virt_addr);

    return VMM_OK;
}

void vmm_init(void) {
    uint64_t pml4_frame = pmm_alloc_frame();
    if (pml4_frame == PMM_FRAME_INVALID) {
        serial_puts("[VMM] Error: Failed to allocate root PML4 table\n");
        return;
    }

    kernel_pml4 = (page_table_t *)pml4_frame;
    kmemset(kernel_pml4, 0, sizeof(page_table_t));

    /* Identity map the first 16 MiB for kernel executable and low memory */
    int rc = vmm_map_range(kernel_pml4, 0x0, 0x0, 16 * 1024 * 1024, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        serial_puts("[VMM] Error identity mapping first 16 MiB\n");
        return;
    }

    serial_puts("[VMM] Virtual Memory Manager initialized with 4-level paging\n");
    serial_puts("  Kernel PML4: ");
    serial_put_hex(pml4_frame);
    serial_puts("\n");
}
