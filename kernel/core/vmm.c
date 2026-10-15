#include "zefite/mm/vmm.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static page_table_t *kernel_pml4 = NULL;
static spinlock_t vmm_lock = SPINLOCK_INIT;

page_table_t *vmm_get_kernel_pml4(void) {
    return kernel_pml4;
}

void vmm_flush_tlb(void) {
    vmm_flush_tlb_all();
}

static page_table_t *get_or_create_table(page_table_entry_t *entry, uint64_t flags) {
    if (!entry) return NULL;

    if (*entry & VMM_FLAG_PRESENT) {
        uint64_t phys_frame = *entry & VMM_FRAME_MASK;
        return (page_table_t *)vmm_phys_to_virt(phys_frame);
    }

    uint64_t frame = pmm_alloc_frame();
    if (frame == PMM_FRAME_INVALID) {
        return NULL;
    }

    page_table_t *table = (page_table_t *)vmm_phys_to_virt(frame);
    kmemset(table, 0, sizeof(page_table_t));

    *entry = (frame & VMM_FRAME_MASK) | VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | (flags & VMM_FLAG_USER);
    return table;
}

static inline bool is_table_empty(const page_table_t *table) {
    if (!table) return true;
    for (size_t i = 0; i < VMM_ENTRIES_PER_TABLE; i++) {
        if ((*table)[i] & VMM_FLAG_PRESENT) {
            return false;
        }
    }
    return true;
}

static int vmm_map_page_unlocked(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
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

int vmm_map_page(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    int rc = vmm_map_page_unlocked(pml4, virt_addr, phys_addr, flags);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return rc;
}

static int vmm_unmap_page_unlocked(page_table_t *pml4, uint64_t virt_addr, bool flush_tlb) {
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
    uint64_t pdpt_frame = pml4[0][pml4_idx] & VMM_FRAME_MASK;
    page_table_t *pdpt = (page_table_t *)vmm_phys_to_virt(pdpt_frame);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    uint64_t pd_frame = pdpt[0][pdpt_idx] & VMM_FRAME_MASK;
    page_table_t *pd = (page_table_t *)vmm_phys_to_virt(pd_frame);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    uint64_t pt_frame = pd[0][pd_idx] & VMM_FRAME_MASK;
    page_table_t *pt = (page_table_t *)vmm_phys_to_virt(pt_frame);

    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }

    /* Clear Page Table Entry */
    pt[0][pt_idx] = 0;
    if (flush_tlb) {
        vmm_invlpg(virt_addr);
    }

    /* Reclaim intermediate page tables if they become completely empty */
    if (is_table_empty(pt)) {
        pmm_free_frame(pt_frame);
        pd[0][pd_idx] = 0;

        if (is_table_empty(pd)) {
            pmm_free_frame(pd_frame);
            pdpt[0][pdpt_idx] = 0;

            if (is_table_empty(pdpt)) {
                pmm_free_frame(pdpt_frame);
                pml4[0][pml4_idx] = 0;
            }
        }
    }

    return VMM_OK;
}

int vmm_unmap_page(page_table_t *pml4, uint64_t virt_addr) {
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    int rc = vmm_unmap_page_unlocked(pml4, virt_addr, true);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return rc;
}

int vmm_unmap_page_opts(page_table_t *pml4, uint64_t virt_addr, bool flush_tlb) {
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    int rc = vmm_unmap_page_unlocked(pml4, virt_addr, flush_tlb);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return rc;
}

int vmm_map_range(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags) {
    if (size == 0) return VMM_OK;

    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    for (size_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        uint64_t p = phys_addr + i * PAGE_SIZE;
        int rc = vmm_map_page_unlocked(pml4, v, p, flags);
        if (rc != VMM_OK) {
            /* Roll back already mapped pages */
            for (size_t j = 0; j < i; j++) {
                vmm_unmap_page_unlocked(pml4, virt_addr + j * PAGE_SIZE, true);
            }
            spinlock_irqrestore(&vmm_lock, irq_flags);
            return rc;
        }
    }

    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

int vmm_unmap_range(page_table_t *pml4, uint64_t virt_addr, size_t size) {
    if (size == 0) return VMM_OK;

    size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    bool bulk_flush = (pages >= VMM_TLB_FLUSH_THRESHOLD);

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    for (size_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        vmm_unmap_page_unlocked(pml4, v, !bulk_flush);
    }

    if (bulk_flush) {
        vmm_flush_tlb_all();
    }

    spinlock_irqrestore(&vmm_lock, irq_flags);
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

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return 0;
    }
    const page_table_t *pdpt = (const page_table_t *)vmm_phys_to_virt(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return 0;
    }
    const page_table_t *pd = (const page_table_t *)vmm_phys_to_virt(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return 0;
    }

    /* Check for 2 MiB Huge Page */
    if (pd[0][pd_idx] & VMM_FLAG_HUGE) {
        uint64_t result = (pd[0][pd_idx] & 0x000FFFFFFFE00000ULL) | (virt_addr & 0x1FFFFFULL);
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return result;
    }

    const page_table_t *pt = (const page_table_t *)vmm_phys_to_virt(pd[0][pd_idx] & VMM_FRAME_MASK);
    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return 0;
    }

    uint64_t result = (pt[0][pt_idx] & VMM_FRAME_MASK) | VMM_PAGE_OFFSET(virt_addr);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return result;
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

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pdpt = (page_table_t *)vmm_phys_to_virt(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pd = (page_table_t *)vmm_phys_to_virt(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }
    page_table_t *pt = (page_table_t *)vmm_phys_to_virt(pd[0][pd_idx] & VMM_FRAME_MASK);

    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }

    uint64_t phys_frame = pt[0][pt_idx] & VMM_FRAME_MASK;
    pt[0][pt_idx] = phys_frame | (flags & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
    vmm_invlpg(virt_addr);

    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

void vmm_init(void) {
    uint64_t pml4_frame = pmm_alloc_frame();
    if (pml4_frame == PMM_FRAME_INVALID) {
        serial_puts("[VMM] Error: Failed to allocate root PML4 table\n");
        return;
    }

    kernel_pml4 = (page_table_t *)vmm_phys_to_virt(pml4_frame);
    kmemset(kernel_pml4, 0, sizeof(page_table_t));

    /* Identity map early physical memory for kernel executable and hardware buffers */
    int rc = vmm_map_range(kernel_pml4, 0x0, 0x0, VMM_KERNEL_IDENTITY_MAP_SIZE, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        serial_puts("[VMM] Error identity mapping early kernel physical space\n");
        return;
    }

    serial_puts("[VMM] Virtual Memory Manager initialized with 4-level paging\n");
    serial_puts("  Kernel PML4: ");
    serial_put_hex(pml4_frame);
    serial_puts("\n");
}
