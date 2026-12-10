#include "zefite/mm/vmm.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/opt_package.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static page_table_t *kernel_pml4 = NULL;
static uint64_t kernel_pml4_phys = 0;
static uint64_t active_pml4_phys = 0;
static spinlock_t vmm_lock = SPINLOCK_INIT;

page_table_t *vmm_get_kernel_pml4(void) {
    return kernel_pml4;
}

uint64_t vmm_get_kernel_pml4_phys(void) {
    return kernel_pml4_phys;
}

void vmm_flush_tlb(void) {
    vmm_flush_tlb_all();
}

static page_table_t *alloc_table(uint64_t *phys) {
    uint64_t frame = pmm_alloc_frame();
    if (frame == PMM_FRAME_INVALID) {
        return NULL;
    }
#if !defined(ZEFITE_HOST_TEST)
    /* During bootstrap there is no kernel direct map for high frames. */
    if (!kernel_pml4 && frame >= VMM_KERNEL_IDENTITY_MAP_SIZE) {
        pmm_free_frame(frame);
        return NULL;
    }
#endif
    page_table_t *table = (page_table_t *)vmm_phys_to_virt(frame);
    kmemset(table, 0, sizeof(page_table_t));
    *phys = frame;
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

    const size_t index[] = {VMM_PML4_INDEX(virt_addr), VMM_PDPT_INDEX(virt_addr), VMM_PD_INDEX(virt_addr)};
    page_table_entry_t *parents[3];
    size_t first_new = 3;
    page_table_t *table = pml4;
    for (size_t level = 0; level < 3; level++) {
        parents[level] = &(*table)[index[level]];
        page_table_entry_t entry = *parents[level];
        if (entry & VMM_FLAG_PRESENT) {
            if (entry & VMM_FLAG_HUGE) return VMM_ERR_ALREADY_MAPPED;
            table = (page_table_t *)vmm_phys_to_virt(entry & VMM_FRAME_MASK);
            continue;
        }
        uint64_t frame;
        table = alloc_table(&frame);
        if (!table) {
            while (level > first_new) {
                page_table_entry_t *parent = parents[--level];
                uint64_t owned = *parent & VMM_FRAME_MASK;
                *parent = 0;
                pmm_free_frame(owned);
            }
            return VMM_ERR_OOM;
        }
        if (first_new == 3) first_new = level;
        *parents[level] = frame | VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE;
    }
    page_table_entry_t *leaf = &(*table)[VMM_PT_INDEX(virt_addr)];
    if (*leaf & VMM_FLAG_PRESENT) {
        return VMM_ERR_ALREADY_MAPPED;
    }
    for (size_t level = 0; level < 3; level++) {
        *parents[level] |= flags & VMM_FLAG_USER;
    }
    *leaf = (phys_addr & VMM_FRAME_MASK) | (flags & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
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

int vmm_init(void) {
    uint64_t pml4_frame;
    page_table_t *root = alloc_table(&pml4_frame);
    if (!root) {
        serial_puts("[VMM] Error: Failed to allocate root PML4 table\n");
        return VMM_ERR_OOM;
    }
    int rc = vmm_map_range(root, 0, 0, VMM_KERNEL_IDENTITY_MAP_SIZE, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        pmm_free_frame(pml4_frame);
        serial_puts("[VMM] Error identity mapping early kernel physical space\n");
        return rc;
    }
    kernel_pml4_phys = pml4_frame;
    kernel_pml4 = root;
#if defined(ZEFITE_HOST_TEST)
    active_pml4_phys = pml4_frame;
#else
    active_pml4_phys = read_cr3() & VMM_FRAME_MASK;
#endif
    serial_puts("[VMM] Bootstrap page tables prepared\n");
    serial_puts("  Kernel PML4: ");
    serial_put_hex(pml4_frame);
    serial_puts("\n  Active PML4: ");
    serial_put_hex(active_pml4_phys);
    serial_puts("\n");
    return VMM_OK;
}

int vmm_switch_pml4(uint64_t pml4_phys) {
    if (pml4_phys == 0 || (pml4_phys & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    active_pml4_phys = pml4_phys;
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    write_cr3(pml4_phys);
#endif
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

uint64_t vmm_get_active_pml4(void) {
    if (active_pml4_phys != 0) {
        return active_pml4_phys;
    }
    return kernel_pml4_phys;
}

page_table_t *vmm_create_user_pml4(uint64_t *out_pml4_phys) {
    if (!kernel_pml4) {
        return NULL;
    }

    uint64_t frame = pmm_alloc_frame();
    if (frame == PMM_FRAME_INVALID) {
        return NULL;
    }

    page_table_t *user_pml4 = (page_table_t *)vmm_phys_to_virt(frame);
    kmemset(user_pml4, 0, sizeof(page_table_t));

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    /* Clone higher-half kernel entries (256..511) */
    for (size_t i = VMM_KERNEL_PML4_START; i < VMM_ENTRIES_PER_TABLE; i++) {
        (*user_pml4)[i] = (*kernel_pml4)[i];
    }
    spinlock_irqrestore(&vmm_lock, irq_flags);

    if (out_pml4_phys) {
        *out_pml4_phys = frame;
    }

    return user_pml4;
}

int vmm_destroy_user_pml4(page_table_t *pml4, bool free_user_frames) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (pml4 == kernel_pml4) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t pml4_phys = vmm_virt_to_phys_direct(pml4);

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    /* If this pml4 is currently active in CR3, switch back to kernel_pml4 */
    if (active_pml4_phys != 0 && active_pml4_phys == pml4_phys) {
        active_pml4_phys = kernel_pml4_phys;
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
        if (kernel_pml4_phys != 0) {
            write_cr3(kernel_pml4_phys);
        }
#endif
    }

    /* Only traverse user space entries: 0 to 255 */
    for (size_t pml4_idx = 0; pml4_idx < VMM_USER_PML4_ENTRIES; pml4_idx++) {
        page_table_entry_t pml4e = (*pml4)[pml4_idx];
        if (!(pml4e & VMM_FLAG_PRESENT)) {
            continue;
        }

        uint64_t pdpt_frame = pml4e & VMM_FRAME_MASK;
        page_table_t *pdpt = (page_table_t *)vmm_phys_to_virt(pdpt_frame);

        for (size_t pdpt_idx = 0; pdpt_idx < VMM_ENTRIES_PER_TABLE; pdpt_idx++) {
            page_table_entry_t pdpte = (*pdpt)[pdpt_idx];
            if (!(pdpte & VMM_FLAG_PRESENT)) {
                continue;
            }

            if (pdpte & VMM_FLAG_HUGE) {
                if (free_user_frames) {
                    pmm_free_frame(pdpte & VMM_FRAME_MASK);
                }
                continue;
            }

            uint64_t pd_frame = pdpte & VMM_FRAME_MASK;
            page_table_t *pd = (page_table_t *)vmm_phys_to_virt(pd_frame);

            for (size_t pd_idx = 0; pd_idx < VMM_ENTRIES_PER_TABLE; pd_idx++) {
                page_table_entry_t pde = (*pd)[pd_idx];
                if (!(pde & VMM_FLAG_PRESENT)) {
                    continue;
                }

                if (pde & VMM_FLAG_HUGE) {
                    if (free_user_frames) {
                        pmm_free_frame(pde & VMM_FRAME_MASK);
                    }
                    continue;
                }

                uint64_t pt_frame = pde & VMM_FRAME_MASK;
                page_table_t *pt = (page_table_t *)vmm_phys_to_virt(pt_frame);

                if (free_user_frames) {
                    for (size_t pt_idx = 0; pt_idx < VMM_ENTRIES_PER_TABLE; pt_idx++) {
                        page_table_entry_t pte = (*pt)[pt_idx];
                        if (pte & VMM_FLAG_PRESENT) {
                            pmm_free_frame(pte & VMM_FRAME_MASK);
                        }
                    }
                }

                pmm_free_frame(pt_frame);
            }

            pmm_free_frame(pd_frame);
        }

        pmm_free_frame(pdpt_frame);
        (*pml4)[pml4_idx] = 0;
    }

    if (pml4_phys != 0) {
        pmm_free_frame(pml4_phys);
    }

    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

static page_table_entry_t *vmm_get_pte_unlocked(page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4 || !vmm_is_canonical(virt_addr)) {
        return NULL;
    }

    uint64_t pml4_idx = VMM_PML4_INDEX(virt_addr);
    uint64_t pdpt_idx = VMM_PDPT_INDEX(virt_addr);
    uint64_t pd_idx   = VMM_PD_INDEX(virt_addr);
    uint64_t pt_idx   = VMM_PT_INDEX(virt_addr);

    if (!(pml4[0][pml4_idx] & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    page_table_t *pdpt = (page_table_t *)vmm_phys_to_virt(pml4[0][pml4_idx] & VMM_FRAME_MASK);

    if (!(pdpt[0][pdpt_idx] & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    page_table_t *pd = (page_table_t *)vmm_phys_to_virt(pdpt[0][pdpt_idx] & VMM_FRAME_MASK);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    if (pd[0][pd_idx] & VMM_FLAG_HUGE) {
        return &pd[0][pd_idx];
    }

    page_table_t *pt = (page_table_t *)vmm_phys_to_virt(pd[0][pd_idx] & VMM_FRAME_MASK);
    if (!(pt[0][pt_idx] & VMM_FLAG_PRESENT)) {
        return NULL;
    }

    return &pt[0][pt_idx];
}

int vmm_get_page_flags(const page_table_t *pml4, uint64_t virt_addr, uint64_t *out_flags) {
    if (!pml4 || !out_flags) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked((page_table_t *)pml4, virt_addr);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }

    *out_flags = (*pte) & VMM_FLAGS_MASK;
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

bool vmm_is_page_accessed(const page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4 || !vmm_is_canonical(virt_addr)) {
        return false;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked((page_table_t *)pml4, virt_addr);
    bool accessed = (pte && ((*pte) & VMM_FLAG_ACCESSED)) ? true : false;
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return accessed;
}

int vmm_clear_page_accessed(page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked(pml4, virt_addr);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }

    *pte &= ~VMM_FLAG_ACCESSED;
    vmm_invlpg(virt_addr);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

bool vmm_is_page_dirty(const page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4 || !vmm_is_canonical(virt_addr)) {
        return false;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked((page_table_t *)pml4, virt_addr);
    bool dirty = (pte && ((*pte) & VMM_FLAG_DIRTY)) ? true : false;
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return dirty;
}

int vmm_clear_page_dirty(page_table_t *pml4, uint64_t virt_addr) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked(pml4, virt_addr);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }

    *pte &= ~VMM_FLAG_DIRTY;
    vmm_invlpg(virt_addr);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

int vmm_set_page_flags_bits(page_table_t *pml4, uint64_t virt_addr, uint64_t set_mask, uint64_t clear_mask) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_get_pte_unlocked(pml4, virt_addr);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }

    uint64_t flags = (*pte) & VMM_FLAGS_MASK;
    flags = (flags & ~clear_mask) | (set_mask & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
    *pte = ((*pte) & VMM_FRAME_MASK) | flags;
    vmm_invlpg(virt_addr);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

int vmm_demand_page_adaptive(page_table_t *pml4,
                            uint64_t fault_addr,
                            uint64_t flags,
                            struct adaptive_state *rep_state,
                            uint64_t *out_evicted_addr) {
    if (!pml4 || !rep_state) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(fault_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    if (out_evicted_addr) {
        *out_evicted_addr = REPLACEMENT_INVALID_ADDR;
    }

    uint64_t evicted_page = REPLACEMENT_INVALID_ADDR;
    int rep_rc = adaptive_policy_reference(rep_state, page_addr, (flags & VMM_FLAG_WRITABLE) != 0, &evicted_page);
    if (rep_rc < 0) {
        return -10;
    }

    if (rep_rc == 0) {
        /* Already mapped and resident */
        return VMM_OK;
    }

    /* Check if page is already mapped in PML4 (e.g. concurrent thread won race) */
    uint64_t existing_phys = vmm_virt_to_phys(pml4, page_addr);
    if (existing_phys != 0) {
        vmm_set_page_flags_bits(pml4, page_addr, VMM_FLAG_ACCESSED | (flags & VMM_FLAGS_MASK), 0);
        return VMM_OK;
    }

    /* Allocate physical frame for the faulting page */
    uint64_t phys_frame = pmm_alloc_frame();
    if (phys_frame == PMM_FRAME_INVALID) {
        return VMM_ERR_OOM;
    }

    /* If eviction occurred and victim is an existing resident page */
    if (rep_rc == 2 && evicted_page != REPLACEMENT_INVALID_ADDR && evicted_page != page_addr) {
        uint64_t victim_phys = vmm_virt_to_phys(pml4, evicted_page);
        if (victim_phys != 0) {
            vmm_unmap_page(pml4, evicted_page);
            pmm_free_frame(victim_phys);
        }
        if (out_evicted_addr) {
            *out_evicted_addr = evicted_page;
        }
    } else if (rep_rc == 2 && evicted_page == page_addr) {
        /* Transient / Scan bypass */
        if (out_evicted_addr) {
            *out_evicted_addr = evicted_page;
        }
    }

    /* Map the virtual page */
    uint64_t map_flags = flags | VMM_FLAG_PRESENT | VMM_FLAG_ACCESSED;
    int map_rc = vmm_map_page(pml4, page_addr, phys_frame, map_flags);
    if (map_rc != VMM_OK) {
        pmm_free_frame(phys_frame);
        return map_rc;
    }

    return VMM_OK;
}

int vmm_demand_page_opt_rip(page_table_t *pml4,
                           uint64_t fault_addr,
                           uint64_t fault_rip,
                           uint64_t flags,
                           struct opt_state *opt_state,
                           uint64_t *out_evicted_addr) {
    if (!pml4 || !opt_state) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(fault_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }

    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    if (out_evicted_addr) {
        *out_evicted_addr = OPT_INVALID_ADDR;
    }

    uint64_t evicted_page = OPT_INVALID_ADDR;
    int rep_rc = opt_package_reference_rip(opt_state, page_addr, fault_rip, (flags & VMM_FLAG_WRITABLE) != 0, &evicted_page);
    if (rep_rc < 0) {
        return -10;
    }

    if (rep_rc == 0) {
        /* Cache Hit: already resident in OPT state */
        return VMM_OK;
    }

    /* Check if already present in hardware PML4 (e.g. concurrent race) */
    uint64_t existing_phys = vmm_virt_to_phys(pml4, page_addr);
    if (existing_phys != 0) {
        vmm_set_page_flags_bits(pml4, page_addr, VMM_FLAG_ACCESSED | (flags & VMM_FLAGS_MASK), 0);
        return VMM_OK;
    }

    /* Allocate physical frame for newly faulted page */
    uint64_t phys_frame = pmm_alloc_frame();
    if (phys_frame == PMM_FRAME_INVALID) {
        return VMM_ERR_OOM;
    }

    /* If eviction occurred, unmap victim from PML4 and free frame */
    if (rep_rc == 2 && evicted_page != OPT_INVALID_ADDR && evicted_page != page_addr) {
        uint64_t victim_phys = vmm_virt_to_phys(pml4, evicted_page);
        if (victim_phys != 0) {
            vmm_unmap_page(pml4, evicted_page);
            pmm_free_frame(victim_phys);
        }
        if (out_evicted_addr) {
            *out_evicted_addr = evicted_page;
        }
    }

    /* Map the virtual page */
    uint64_t map_flags = flags | VMM_FLAG_PRESENT | VMM_FLAG_ACCESSED;
    int map_rc = vmm_map_page(pml4, page_addr, phys_frame, map_flags);
    if (map_rc != VMM_OK) {
        pmm_free_frame(phys_frame);
        return map_rc;
    }

    return VMM_OK;
}

int vmm_demand_page_opt(page_table_t *pml4,
                       uint64_t fault_addr,
                       uint64_t flags,
                       struct opt_state *opt_state,
                       uint64_t *out_evicted_addr) {
    return vmm_demand_page_opt_rip(pml4, fault_addr, 0, flags, opt_state, out_evicted_addr);
}



