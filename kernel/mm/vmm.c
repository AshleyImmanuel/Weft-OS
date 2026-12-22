#include "zefite/mm/vmm.h"
#include "zefite/mm/replacement.h"
#include "zefite/mm/opt_package.h"
#include "zefite/mm/mmap.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static page_table_t *kernel_pml4 = NULL;
static uint64_t kernel_pml4_phys = 0;
static uint64_t active_pml4_phys = 0;
static spinlock_t vmm_lock = SPINLOCK_INIT;
static bool direct_map_active = false;
#if defined(ZEFITE_HOST_TEST)
/* Host mock "physical" addresses are native pointers and can exceed any x86
   physical-address width; the CPUID-detected width is a target concept. */
static uint32_t vmm_phys_addr_bits = 52;
#else
/* Fail closed until CPUID reports the real width during vmm_init. */
static uint32_t vmm_phys_addr_bits = 36;
#endif
static bool vmm_nx_on = false;

page_table_t *vmm_get_kernel_pml4(void) {
    return kernel_pml4;
}

uint64_t vmm_get_kernel_pml4_phys(void) {
    return kernel_pml4_phys;
}

bool vmm_direct_map_active(void) {
    return direct_map_active;
}

uint32_t vmm_get_physical_address_bits(void) {
    return vmm_phys_addr_bits;
}

bool vmm_nx_enabled(void) {
    return vmm_nx_on;
}

void vmm_flush_tlb(void) {
    vmm_flush_tlb_all();
}

static page_table_t *alloc_table(uint64_t *phys) {
    uint64_t frame;
#if !defined(ZEFITE_HOST_TEST)
    /* Before the kernel root is active only the bootstrap identity window is
       dereferenceable, so paging structures must come from there. */
    if (!direct_map_active) {
        frame = pmm_alloc_frame_below(VMM_KERNEL_IDENTITY_MAP_SIZE);
    } else {
        frame = pmm_alloc_frame();
    }
    if (frame == PMM_FRAME_INVALID) {
        return NULL;
    }
#else
    frame = pmm_alloc_frame();
    if (frame == PMM_FRAME_INVALID) {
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

/* Leaf geometry per level: 0 = 4 KiB PTE, 1 = 2 MiB PDE, 2 = 1 GiB PDPTE. */
static uint64_t vmm_leaf_phys(uint64_t entry, int level, uint64_t va) {
    static const uint64_t addr_mask[3] = {
        0x000FFFFFFFFFF000ULL, 0x000FFFFFFFE00000ULL, 0x000FFFFFC0000000ULL
    };
    static const uint64_t off_mask[3] = { 0xFFFULL, 0x1FFFFFULL, 0x3FFFFFFFULL };
    return (entry & addr_mask[level]) | (va & off_mask[level]);
}

/* Shared level-aware walk (ADR-0135 amendment 2). Returns the leaf entry at
   whatever level it lives and reports that level; NULL when not mapped. */
static page_table_entry_t *vmm_walk_leaf_unlocked(page_table_t *pml4, uint64_t va, int *out_level) {
    if (!pml4 || !vmm_is_canonical(va)) {
        return NULL;
    }
    page_table_entry_t *pml4e = &(*pml4)[VMM_PML4_INDEX(va)];
    if (!(*pml4e & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    page_table_t *pdpt = (page_table_t *)vmm_phys_to_virt(*pml4e & VMM_FRAME_MASK);
    page_table_entry_t *pdpte = &(*pdpt)[VMM_PDPT_INDEX(va)];
    if (!(*pdpte & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    if (*pdpte & VMM_FLAG_HUGE) {
        if (out_level) *out_level = 2;
        return pdpte;
    }
    page_table_t *pd = (page_table_t *)vmm_phys_to_virt(*pdpte & VMM_FRAME_MASK);
    page_table_entry_t *pde = &(*pd)[VMM_PD_INDEX(va)];
    if (!(*pde & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    if (*pde & VMM_FLAG_HUGE) {
        if (out_level) *out_level = 1;
        return pde;
    }
    page_table_t *pt = (page_table_t *)vmm_phys_to_virt(*pde & VMM_FRAME_MASK);
    page_table_entry_t *pte = &(*pt)[VMM_PT_INDEX(va)];
    if (!(*pte & VMM_FLAG_PRESENT)) {
        return NULL;
    }
    if (out_level) *out_level = 0;
    return pte;
}

static int vmm_map_page_unlocked(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags) {
    if (!pml4) {
        return VMM_ERR_NULL;
    }
    if (flags & VMM_FLAG_HUGE) {
        /* The mapper creates 4 KiB leaves only (ADR-0135 amendment 2). */
        return VMM_ERR_UNSUPPORTED;
    }
    if ((phys_addr >> vmm_phys_addr_bits) != 0) {
        return VMM_ERR_OVERFLOW;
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
    if (pdpt[0][pdpt_idx] & VMM_FLAG_HUGE) {
        return VMM_ERR_UNSUPPORTED;
    }
    uint64_t pd_frame = pdpt[0][pdpt_idx] & VMM_FRAME_MASK;
    page_table_t *pd = (page_table_t *)vmm_phys_to_virt(pd_frame);

    if (!(pd[0][pd_idx] & VMM_FLAG_PRESENT)) {
        return VMM_ERR_NOT_MAPPED;
    }
    if (pd[0][pd_idx] & VMM_FLAG_HUGE) {
        return VMM_ERR_UNSUPPORTED;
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

int vmm_unmap_page_ex(page_table_t *pml4, uint64_t virt_addr, bool flush_tlb, uint64_t *out_phys) {
    if (out_phys) {
        *out_phys = 0;
    }
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    page_table_entry_t *pte = vmm_walk_leaf_unlocked(pml4, virt_addr, NULL);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }
    uint64_t phys = *pte & VMM_FRAME_MASK;
    int rc = vmm_unmap_page_unlocked(pml4, virt_addr, flush_tlb);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    if (rc == VMM_OK && out_phys) {
        *out_phys = phys;
    }
    return rc;
}

/* Validate a range before any mutation: overflow-safe rounding, canonical
   bounds and representable physical addresses (VM04). */
static int vmm_range_pages(uint64_t va, uint64_t size, uint64_t *out_pages) {
    if (size == 0) {
        *out_pages = 0;
        return VMM_OK;
    }
    if (size > UINT64_MAX - (PAGE_SIZE - 1)) {
        return VMM_ERR_OVERFLOW;
    }
    uint64_t rounded = size + (PAGE_SIZE - 1);
    if (va > UINT64_MAX - (rounded - 1)) {
        return VMM_ERR_OVERFLOW;
    }
    if (!vmm_is_canonical(va) || !vmm_is_canonical(va + rounded - 1)) {
        return VMM_ERR_NON_CANONICAL;
    }
    *out_pages = rounded >> 12;
    return VMM_OK;
}

static int vmm_check_phys_range(uint64_t phys_addr, uint64_t rounded) {
    if ((phys_addr >> vmm_phys_addr_bits) != 0) {
        return VMM_ERR_OVERFLOW;
    }
    if (((phys_addr + rounded - 1) >> vmm_phys_addr_bits) != 0) {
        return VMM_ERR_OVERFLOW;
    }
    if ((phys_addr & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }
    return VMM_OK;
}

int vmm_map_range(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags) {
    uint64_t pages = 0;
    int rc = vmm_range_pages(virt_addr, size, &pages);
    if (rc != VMM_OK) {
        return rc;
    }
    if (pages == 0) {
        return VMM_OK;
    }
    rc = vmm_check_phys_range(phys_addr, pages * PAGE_SIZE);
    if (rc != VMM_OK) {
        return rc;
    }
    if (flags & VMM_FLAG_HUGE) {
        return VMM_ERR_UNSUPPORTED;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        uint64_t p = phys_addr + i * PAGE_SIZE;
        rc = vmm_map_page_unlocked(pml4, v, p, flags);
        if (rc != VMM_OK) {
            /* Roll back already mapped pages */
            for (uint64_t j = 0; j < i; j++) {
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
    uint64_t pages = 0;
    int rc = vmm_range_pages(virt_addr, size, &pages);
    if (rc != VMM_OK) {
        return rc;
    }
    if (pages == 0) {
        return VMM_OK;
    }

    bool bulk_flush = (pages >= VMM_TLB_FLUSH_THRESHOLD);
    int first_error = VMM_OK;

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t v = virt_addr + i * PAGE_SIZE;
        int page_rc = vmm_unmap_page_unlocked(pml4, v, !bulk_flush);
        if (page_rc != VMM_OK && first_error == VMM_OK) {
            first_error = page_rc;
        }
    }

    if (bulk_flush) {
        vmm_flush_tlb_all();
    }

    spinlock_irqrestore(&vmm_lock, irq_flags);
    return first_error;
}

uint64_t vmm_virt_to_phys(const page_table_t *pml4, uint64_t virt_addr) {
    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    int level = 0;
    page_table_entry_t *pte = vmm_walk_leaf_unlocked((page_table_t *)pml4, virt_addr, &level);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return 0;
    }
    uint64_t result = vmm_leaf_phys(*pte, level, virt_addr);
    spinlock_irqrestore(&vmm_lock, irq_flags);
    return result;
}

int vmm_set_permissions(page_table_t *pml4, uint64_t virt_addr, uint64_t flags) {
    if (!pml4 || (flags & VMM_FLAG_HUGE) != 0) {
        return (flags & VMM_FLAG_HUGE) != 0 ? VMM_ERR_UNSUPPORTED : VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(virt_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }
    if ((virt_addr & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_UNALIGNED;
    }

    uint64_t irq_flags = spinlock_irqsave(&vmm_lock);
    int level = 0;
    page_table_entry_t *pte = vmm_walk_leaf_unlocked(pml4, virt_addr, &level);
    if (!pte) {
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_NOT_MAPPED;
    }
    if (level != 0 || (*pte & VMM_FLAG_HUGE) != 0) {
        /* Refuse mutating pre-existing 2 MiB / 1 GiB leaves so PS is never stripped. */
        spinlock_irqrestore(&vmm_lock, irq_flags);
        return VMM_ERR_UNSUPPORTED;
    }

    uint64_t phys_frame = *pte & VMM_FRAME_MASK;
    *pte = phys_frame | (flags & VMM_FLAGS_MASK) | VMM_FLAG_PRESENT;
    vmm_invlpg(virt_addr);

    spinlock_irqrestore(&vmm_lock, irq_flags);
    return VMM_OK;
}

static int vmm_align_span(uint64_t base, uint64_t bytes, uint64_t *out_va, uint64_t *out_end) {
    if (bytes > UINT64_MAX - base) {
        return VMM_ERR_OVERFLOW;
    }
    uint64_t raw_end = base + bytes;
    if (raw_end > UINT64_MAX - (PAGE_SIZE - 1)) {
        return VMM_ERR_OVERFLOW;
    }
    *out_va = base & ~(uint64_t)(PAGE_SIZE - 1);
    *out_end = (raw_end + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    return VMM_OK;
}

/* ---- Target-only feature detection and kernel-image layout (PE32+ COFF) ---- */
#if !defined(ZEFITE_HOST_TEST)

static int vmm_detect_cpu_features(void) {
    vmm_phys_addr_bits = 36;
    vmm_nx_on = false;
#if !defined(ZEFITE_HOST_TEST)
    uint32_t max_ext = 0, ebx = 0, ecx = 0, edx = 0;
    cpuid(0x80000000, &max_ext, &ebx, &ecx, &edx);
    if (max_ext >= 0x80000008) {
        uint32_t width = 0;
        cpuid(0x80000008, &width, &ebx, &ecx, &edx);
        width &= 0xFF;
        if (width >= 32 && width <= 52) {
            vmm_phys_addr_bits = width;
        }
    }
    if (max_ext >= 0x80000001) {
        cpuid(0x80000001, &max_ext, &ebx, &ecx, &edx);
        if (edx & (1U << 20)) {
            uint64_t efer = read_msr(MSR_IA32_EFER);
            write_msr(MSR_IA32_EFER, efer | EFER_NXE);
            vmm_nx_on = true;
        }
    }
#else
    vmm_phys_addr_bits = 52;
#endif
    return 0;
}

/* ---- Kernel image layout (PE32+ COFF section discovery) ---- */

#define VMM_MAX_IMAGE_SPANS 16
struct vmm_image_span {
    uint64_t va;
    uint64_t bytes;
    uint64_t flags; /* page flags for the constructed root */
};

static int vmm_parse_pe_sections(uintptr_t image_start, uintptr_t image_end,
                                 struct vmm_image_span *spans, uint32_t max_spans,
                                 uint32_t *out_count) {
    *out_count = 0;
    if (image_end <= image_start || image_end - image_start < 0x200) {
        return VMM_ERR_UNALIGNED;
    }
    const uint8_t *base = (const uint8_t *)image_start;
    uint16_t dos_magic = base[0] | ((uint16_t)base[1] << 8);
    if (dos_magic != 0x5A4D) {
        return VMM_ERR_UNALIGNED;
    }
    uint32_t e_lfanew = (uint32_t)base[0x3C] | ((uint32_t)base[0x3D] << 8) |
                        ((uint32_t)base[0x3E] << 16) | ((uint32_t)base[0x3F] << 24);
    if (e_lfanew > (image_end - image_start) - 248 || e_lfanew < 0x40) {
        return VMM_ERR_UNALIGNED;
    }
    const uint8_t *pe = base + e_lfanew;
    uint32_t pe_sig = (uint32_t)pe[0] | ((uint32_t)pe[1] << 8) |
                      ((uint32_t)pe[2] << 16) | ((uint32_t)pe[3] << 24);
    if (pe_sig != 0x00004550) {
        return VMM_ERR_UNALIGNED;
    }
    uint16_t machine = (uint16_t)pe[4] | ((uint16_t)pe[5] << 8);
    if (machine != 0x8664) {
        return VMM_ERR_UNALIGNED;
    }
    uint16_t num_sections = (uint16_t)pe[6] | ((uint16_t)pe[7] << 8);
    uint16_t opt_size = (uint16_t)pe[20] | ((uint16_t)pe[21] << 8);
    const uint8_t *sec = pe + 4 + 20 + opt_size;
    if ((uintptr_t)sec + (uintptr_t)num_sections * 40 > image_end) {
        return VMM_ERR_OVERFLOW;
    }

    for (uint16_t i = 0; i < num_sections; i++) {
        const uint8_t *s = sec + (size_t)i * 40;
        uint32_t vsize = (uint32_t)s[8] | ((uint32_t)s[9] << 8) | ((uint32_t)s[10] << 16) | ((uint32_t)s[11] << 24);
        uint32_t rva = (uint32_t)s[12] | ((uint32_t)s[13] << 8) | ((uint32_t)s[14] << 16) | ((uint32_t)s[15] << 24);
        uint32_t chars = (uint32_t)s[36] | ((uint32_t)s[37] << 8) | ((uint32_t)s[38] << 16) | ((uint32_t)s[39] << 24);
        if (vsize == 0) {
            continue;
        }
        bool exec = (chars & 0x20000000U) != 0;
        bool writable = (chars & 0x80000000U) != 0;
        if (exec && writable) {
            /* W^X: a writable executable image section is rejected. */
            return VMM_ERR_UNSUPPORTED;
        }
        uint64_t va = image_start + rva;
        if (va < image_start || va > image_end || vsize > (uint32_t)(image_end - va)) {
            return VMM_ERR_OVERFLOW;
        }
        if (va & (PAGE_SIZE - 1)) {
            return VMM_ERR_UNALIGNED;
        }
        uint64_t nx = vmm_nx_on ? VMM_FLAG_NO_EXEC : 0;
        uint64_t flags = VMM_FLAG_PRESENT | nx;
        if (exec) {
            flags &= ~nx;
        } else if (writable) {
            flags |= VMM_FLAG_WRITABLE;
        }
        if (*out_count >= max_spans) {
            return VMM_ERR_OVERFLOW;
        }
        spans[*out_count].va = va;
        spans[*out_count].bytes = ((uint64_t)vsize + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
        spans[*out_count].flags = flags;
        (*out_count)++;
    }
    return VMM_OK;
}

/* ---- Private root construction, verification and activation (ADR-0135) ---- */

struct vmm_live_span {
    uint64_t va;
    uint64_t bytes;
    uint64_t flags;
};

static uint64_t vmm_nx_flag(void) {
    return vmm_nx_on ? VMM_FLAG_NO_EXEC : 0;
}

static int vmm_map_live_span(page_table_t *root, const struct vmm_live_span *span) {
    if (span->bytes == 0) {
        return VMM_OK;
    }
    /* Loader-provided bases (pool memory, framebuffer) need not be page
       aligned: round the span out to whole pages. */
    uint64_t va = 0;
    uint64_t end = 0;
    int rc = vmm_align_span(span->va, span->bytes, &va, &end);
    if (rc != VMM_OK) {
        return rc;
    }
    /* The guard page stays unmapped: an aligned span reaching page zero still
       starts above it. */
    if (va < PAGE_SIZE) {
        va = PAGE_SIZE;
    }
    if (end <= va) {
        return VMM_OK;
    }
    return vmm_map_range(root, va, va, end - va, span->flags);
}

/* Walk the physical root and verify one live span at both ends. Table frames
   are inside the bootstrap identity window at this point. */
static int vmm_verify_span_phys(uint64_t root_phys, uint64_t va, uint64_t bytes,
                                uint64_t want, uint64_t forbid) {
    static const uint64_t index_shift[3] = { 39, 30, 21 };
    uint64_t ends[2] = { va, va + bytes - PAGE_SIZE };
    for (int e = 0; e < 2; e++) {
        uint64_t table_phys = root_phys;
        page_table_entry_t entry = 0;
        int level = -1;
        for (int l = 0; l < 3; l++) {
            const page_table_entry_t *table =
                (const page_table_entry_t *)vmm_phys_to_virt(table_phys);
            entry = table[(ends[e] >> index_shift[l]) & 0x1FF];
            if (!(entry & VMM_FLAG_PRESENT)) {
                return VMM_ERR_NOT_MAPPED;
            }
            if (l > 0 && (entry & VMM_FLAG_HUGE)) {
                level = l;
                break;
            }
            table_phys = entry & VMM_FRAME_MASK;
        }
        if (level < 0) {
            const page_table_entry_t *pt =
                (const page_table_entry_t *)vmm_phys_to_virt(table_phys);
            entry = pt[(ends[e] >> 12) & 0x1FF];
            if (!(entry & VMM_FLAG_PRESENT)) {
                return VMM_ERR_NOT_MAPPED;
            }
            level = 0;
        }
        if ((entry & want) != want || (entry & forbid) != 0) {
            return VMM_ERR_UNSUPPORTED;
        }
        (void)level;
    }
    return VMM_OK;
}
#endif /* !ZEFITE_HOST_TEST */

/* Release every paging-structure frame of a private root that never became
   active. Leaf entries reference real RAM and are left alone. */
static void vmm_free_construction_tree(uint64_t root_phys) {
    if (root_phys == 0) {
        return;
    }
    const page_table_entry_t *pml4 = (const page_table_entry_t *)vmm_phys_to_virt(root_phys);
    for (size_t i = 0; i < VMM_ENTRIES_PER_TABLE; i++) {
        page_table_entry_t pdpte = pml4[i];
        if (!(pdpte & VMM_FLAG_PRESENT) || (pdpte & VMM_FLAG_HUGE)) continue;
        const page_table_entry_t *pdpt = (const page_table_entry_t *)vmm_phys_to_virt(pdpte & VMM_FRAME_MASK);
        for (size_t j = 0; j < VMM_ENTRIES_PER_TABLE; j++) {
            page_table_entry_t pde = pdpt[j];
            if (!(pde & VMM_FLAG_PRESENT) || (pde & VMM_FLAG_HUGE)) continue;
            const page_table_entry_t *pd = (const page_table_entry_t *)vmm_phys_to_virt(pde & VMM_FRAME_MASK);
            for (size_t k = 0; k < VMM_ENTRIES_PER_TABLE; k++) {
                page_table_entry_t pte = pd[k];
                if (!(pte & VMM_FLAG_PRESENT) || (pte & VMM_FLAG_HUGE)) continue;
                pmm_free_frame(pte & VMM_FRAME_MASK);
            }
            pmm_free_frame(pde & VMM_FRAME_MASK);
        }
        pmm_free_frame(pdpte & VMM_FRAME_MASK);
    }
    pmm_free_frame(root_phys);
}

/* Extend the direct map for one usable region once the root is active. Table
   frames may come from any range the direct map already covers, so mapping
   proceeds in chunks and the allocatable frontier grows with coverage. */
#if !defined(ZEFITE_HOST_TEST)
#define VMM_DIRECT_MAP_CHUNK (256ULL * 1024 * 1024)
static int vmm_extend_direct_map(page_table_t *root, uint64_t base, uint64_t length) {
    uint64_t mapped_end = base;
    const uint64_t region_end = base + length;
    while (mapped_end < region_end) {
        uint64_t chunk = region_end - mapped_end;
        if (chunk > VMM_DIRECT_MAP_CHUNK) {
            chunk = VMM_DIRECT_MAP_CHUNK;
        }
        int rc = vmm_map_range(root, VMM_DIRECT_MAP_BASE + mapped_end, mapped_end,
                               chunk, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | vmm_nx_flag());
        if (rc != VMM_OK) {
            return rc;
        }
        vmm_flush_tlb_all();
        mapped_end += chunk;
    }
    return VMM_OK;
}

static uint64_t vmm_compat_window_end(void) {
    /* Paging structures for the first switch come from the bootstrap window;
       the direct map must cover that window once active. */
    return VMM_KERNEL_IDENTITY_MAP_SIZE;
}
#endif /* !ZEFITE_HOST_TEST */

int vmm_init(const struct vmm_handoff *handoff) {
#if defined(ZEFITE_HOST_TEST)
    (void)handoff;
    vmm_phys_addr_bits = 52;
    vmm_nx_on = false;
    uint64_t pml4_frame;
    page_table_t *root = alloc_table(&pml4_frame);
    if (!root) {
        serial_puts("[VMM] Error: Failed to allocate root PML4 table\n");
        return VMM_ERR_OOM;
    }
    int rc = vmm_map_range(root, PAGE_SIZE, PAGE_SIZE,
                           VMM_KERNEL_IDENTITY_MAP_SIZE - PAGE_SIZE,
                           VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    if (rc != VMM_OK) {
        vmm_free_construction_tree(pml4_frame);
        serial_puts("[VMM] Error identity mapping early kernel physical space\n");
        return rc;
    }
    kernel_pml4_phys = pml4_frame;
    kernel_pml4 = root;
    active_pml4_phys = pml4_frame;
    serial_puts("[VMM] Bootstrap page tables prepared\n");
    return VMM_OK;
#else
    if (!handoff || handoff->image_end <= handoff->image_start ||
        (handoff->image_start & (PAGE_SIZE - 1)) != 0) {
        return VMM_ERR_NULL;
    }

    vmm_detect_cpu_features();

    /* Live set: image sections (W^X from the PE headers), loader snapshot,
       allocator bitmap and the validated framebuffer. */
    struct vmm_image_span image_spans[VMM_MAX_IMAGE_SPANS];
    uint32_t image_span_count = 0;
    int rc = vmm_parse_pe_sections(handoff->image_start, handoff->image_end,
                                   image_spans, VMM_MAX_IMAGE_SPANS, &image_span_count);
    if (rc != VMM_OK) {
        serial_puts("[VMM] Error: kernel image section discovery failed\n");
        return rc;
    }

    uint64_t root_phys = 0;
    page_table_t *root = alloc_table(&root_phys);
    if (!root) {
        serial_puts("[VMM] Error: Failed to allocate root PML4 table\n");
        return VMM_ERR_OOM;
    }

    uint32_t region_count = 0;
    const struct zefite_memory_region *regions = mmap_get_regions(&region_count);
    uint64_t compat_end = vmm_compat_window_end();

    /* Phase 1: live set plus the direct map for RAM inside the bootstrap
       window, so paging structures stay dereferenceable across the switch. */
    for (uint32_t i = 0; i < image_span_count; i++) {
        struct vmm_live_span span = {
            image_spans[i].va, image_spans[i].bytes, image_spans[i].flags
        };
        rc = vmm_map_live_span(root, &span);
        if (rc != VMM_OK) goto fail;
    }

    if (handoff->snapshot_base != 0 && handoff->snapshot_bytes != 0) {
        struct vmm_live_span span = {
            handoff->snapshot_base,
            handoff->snapshot_bytes,
            VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | vmm_nx_flag()
        };
        rc = vmm_map_live_span(root, &span);
        if (rc != VMM_OK) goto fail;
    }

    uint64_t bitmap_base = pmm_get_bitmap_base();
    uint64_t bitmap_bytes = pmm_get_bitmap_bytes();
    if (bitmap_base != 0 && bitmap_bytes != 0) {
        struct vmm_live_span span = {
            bitmap_base,
            bitmap_bytes,
            VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | vmm_nx_flag()
        };
        rc = vmm_map_live_span(root, &span);
        if (rc != VMM_OK) goto fail;
    }

    if (handoff->framebuffer_base != 0 && handoff->framebuffer_bytes != 0) {
        struct vmm_live_span span = {
            handoff->framebuffer_base,
            handoff->framebuffer_bytes,
            VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | vmm_nx_flag() | VMM_FLAG_CACHE_DISABLE
        };
        rc = vmm_map_live_span(root, &span);
        if (rc != VMM_OK) goto fail;
    }

    /* The panic path writes the legacy VGA text buffer through its identity
       address; it must stay reachable from the kernel root or every panic
       becomes a triple fault before its message reaches serial. */
    {
        struct vmm_live_span vga_span = {
            0xB8000, PAGE_SIZE,
            VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE | vmm_nx_flag()
        };
        rc = vmm_map_live_span(root, &vga_span);
        if (rc != VMM_OK) goto fail;
    }

    if (regions) {
        for (uint32_t i = 0; i < region_count; i++) {
            if (regions[i].type != ZEFITE_MEM_USABLE) continue;
            uint64_t base = regions[i].base;
            uint64_t end = base + regions[i].length;
            if (base >= compat_end) continue;
            uint64_t span_end = end < compat_end ? end : compat_end;
            if (span_end <= base) continue;
            rc = vmm_map_range(root, VMM_DIRECT_MAP_BASE + base, base, span_end - base,
                               VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | vmm_nx_flag());
            if (rc != VMM_OK) goto fail;
            /* Verify both ends of the phase-1 direct map for this region. */
            rc = vmm_verify_span_phys(root_phys, VMM_DIRECT_MAP_BASE + base, PAGE_SIZE,
                                      VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE, 0);
            if (rc != VMM_OK) goto fail;
            rc = vmm_verify_span_phys(root_phys,
                                      VMM_DIRECT_MAP_BASE + span_end - PAGE_SIZE, PAGE_SIZE,
                                      VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE, 0);
            if (rc != VMM_OK) goto fail;
        }
    }

    /* Verify the live set at both ends of every span, plus the guard page. */
    serial_puts("[VMM] Live set mapped; verifying\n");
    for (uint32_t i = 0; i < image_span_count; i++) {
        uint64_t want = image_spans[i].flags & (VMM_FLAG_WRITABLE | vmm_nx_flag());
        uint64_t forbid = (image_spans[i].flags & VMM_FLAG_WRITABLE) ? 0 : VMM_FLAG_WRITABLE;
        rc = vmm_verify_span_phys(root_phys, image_spans[i].va, image_spans[i].bytes, want, forbid);
        if (rc != VMM_OK) goto fail;
    }
    if (handoff->snapshot_base != 0 && handoff->snapshot_bytes != 0) {
        uint64_t snap_va = 0;
        uint64_t snap_end = 0;
        rc = vmm_align_span(handoff->snapshot_base, handoff->snapshot_bytes, &snap_va, &snap_end);
        if (rc != VMM_OK) goto fail;
        rc = vmm_verify_span_phys(root_phys, snap_va, snap_end - snap_va,
                                  VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE, 0);
        if (rc != VMM_OK) goto fail;
    }
    {
        /* The guard contract is the null page only: the kernel image may
           legitimately live inside PML4 entry 0 when the loader places it
           in the lower canonical half. */
        page_table_entry_t *guard_pte = vmm_walk_leaf_unlocked(root, 0, NULL);
        if (guard_pte != NULL) {
            rc = VMM_ERR_UNSUPPORTED;
            goto fail;
        }
    }

    /* Activation: interrupts masked, NX enabled, CR3 installed and read back.
       Everything the continuation touches (image text, stack, serial ports)
       is mapped by the spans verified above. */
    serial_puts("[VMM] Activation verified; switching CR3\n");
    cli();
    write_cr3(root_phys);
    if ((read_cr3() & VMM_FRAME_MASK) != root_phys) {
        serial_puts("[VMM] FATAL: CR3 readback mismatch after activation\n");
        cli();
        for (;;) hlt();
    }

    direct_map_active = true;
    kernel_pml4_phys = root_phys;
    kernel_pml4 = (page_table_t *)vmm_phys_to_virt(root_phys);
    active_pml4_phys = root_phys;
    /* Re-derive the local root: the construction pointer is an identity
       address that is no longer valid under the activated root. */
    root = kernel_pml4;

    /* Phase 2: extend the direct map over the remaining usable RAM now that
       newly mapped frames are themselves reachable. */
    serial_puts("[VMM] Extending direct map\n");
    uint64_t covered = 0, usable_total = 0;
    if (regions) {
        for (uint32_t i = 0; i < region_count; i++) {
            if (regions[i].type != ZEFITE_MEM_USABLE) continue;
            usable_total += regions[i].length;
            uint64_t base = regions[i].base;
            uint64_t end = base + regions[i].length;
            uint64_t from = base > compat_end ? base : compat_end;
            if (from >= end) {
                continue;
            }
            rc = vmm_extend_direct_map(root, from, end - from);
            if (rc != VMM_OK) {
                serial_puts("[VMM] FATAL: direct map extension failed\n");
                return rc;
            }
            covered += end - from;
        }
    }

    serial_puts("[VMM] Kernel root active: ");
    serial_put_hex(root_phys);
    serial_puts("\n[VMM] Physical address width: ");
    serial_put_hex(vmm_phys_addr_bits);
    serial_puts(vmm_nx_on ? " bits, NX enabled" : " bits, NX unavailable");
    serial_puts("\n[VMM] Direct map: ");
    serial_put_hex(covered >> 20);
    serial_puts(" of ");
    serial_put_hex(usable_total >> 20);
    serial_puts(" MiB usable\n");
    return VMM_OK;

fail:
    vmm_free_construction_tree(root_phys);
    serial_puts("[VMM] Error: kernel root construction failed, stage rc=");
    serial_put_hex((uint64_t)(-rc));
    serial_puts("\n");
    return rc;
#endif
}

int vmm_map_mmio(uint64_t phys_base, size_t size, void **out_virt) {
    if (!out_virt || phys_base == 0 || size == 0) {
        return VMM_ERR_NULL;
    }
    if (!kernel_pml4) {
        return VMM_ERR_NOT_MAPPED;
    }
    uint64_t aligned_phys = 0;
    uint64_t aligned_end = 0;
    int rc = vmm_align_span(phys_base, (uint64_t)size, &aligned_phys, &aligned_end);
    if (rc != VMM_OK) {
        return rc;
    }
    if (aligned_phys > UINT64_MAX - VMM_DIRECT_MAP_BASE ||
        aligned_end - aligned_phys > UINT64_MAX - (VMM_DIRECT_MAP_BASE + aligned_phys)) {
        return VMM_ERR_OVERFLOW;
    }
    uint64_t virt_base = VMM_DIRECT_MAP_BASE + aligned_phys;
    uint64_t flags = VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE | VMM_FLAG_CACHE_DISABLE |
                     (vmm_nx_on ? VMM_FLAG_NO_EXEC : 0);
    bool all_unmapped = true;
    for (uint64_t off = 0; off < aligned_end - aligned_phys; off += PAGE_SIZE) {
        uint64_t existing = vmm_virt_to_phys(kernel_pml4, virt_base + off);
        if (existing != 0) {
            if (existing != aligned_phys + off) {
                return VMM_ERR_ALREADY_MAPPED;
            }
            all_unmapped = false;
        }
    }
    if (all_unmapped) {
        rc = vmm_map_range(kernel_pml4, virt_base, aligned_phys, aligned_end - aligned_phys, flags);
        if (rc != VMM_OK) {
            return rc;
        }
    } else {
        for (uint64_t off = 0; off < aligned_end - aligned_phys; off += PAGE_SIZE) {
            if (vmm_virt_to_phys(kernel_pml4, virt_base + off) == 0) {
                rc = vmm_map_page(kernel_pml4, virt_base + off, aligned_phys + off, flags);
                if (rc != VMM_OK) {
                    return rc;
                }
            }
        }
    }
    *out_virt = (void *)(uintptr_t)(VMM_DIRECT_MAP_BASE + phys_base);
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
    /* Clone higher-half kernel entries (256..511): the direct map and all
       shared kernel mappings live there. */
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

    bool reported_huge = false;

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
                /* Huge leaves cannot be created by the mapper; their frame
                   ownership is unspecified, so the subtree is left alone. */
                if (!reported_huge) {
                    serial_puts("[VMM] Warning: user root holds huge leaf; subtree skipped\n");
                    reported_huge = true;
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
                    if (!reported_huge) {
                        serial_puts("[VMM] Warning: user root holds huge leaf; subtree skipped\n");
                        reported_huge = true;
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
    return vmm_walk_leaf_unlocked(pml4, virt_addr, NULL);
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

typedef struct demand_policy_ops {
    uint64_t invalid_addr;
    size_t max_capacity;
    size_t capacity;
    page_backing_ops_t backing;
    bool (*contains)(const void *state, uint64_t page_addr);
    int (*preview_eviction)(const void *state, uint64_t page_addr, bool is_write,
                            bool *out_would_evict, uint64_t *out_victim_addr);
    int (*reference)(void *state, uint64_t page_addr, uint64_t fault_rip,
                     bool is_write, uint64_t *out_evicted);
    int (*record_reload)(void *state, uint64_t page_addr, uint64_t fault_rip, bool is_write);
    bool (*is_pinned)(const void *state, uint64_t page_addr);
} demand_policy_ops_t;

static bool vmm_frame_is_zero(uint64_t phys_addr) {
    const uint64_t *words = (const uint64_t *)vmm_phys_to_virt(phys_addr);
    for (size_t i = 0; i < PAGE_SIZE / sizeof(uint64_t); i++) {
        if (words[i] != 0ULL) {
            return false;
        }
    }
    return true;
}

static int vmm_unmap_page_get_phys(page_table_t *pml4, uint64_t virt_addr, uint64_t *out_phys) {
    return vmm_unmap_page_ex(pml4, virt_addr, true, out_phys);
}

static int vmm_check_victim_evictable(const page_table_t *pml4,
                                      uint64_t victim_addr,
                                      const demand_policy_ops_t *ops,
                                      const void *policy_state,
                                      uint64_t *out_victim_phys,
                                      bool *out_victim_dirty) {
    *out_victim_phys = 0;
    *out_victim_dirty = false;

    if (ops->is_pinned && ops->is_pinned(policy_state, victim_addr)) {
        return VMM_ERR_BUSY;
    }

    uint64_t victim_phys = vmm_virt_to_phys(pml4, victim_addr);
    if (victim_phys == 0) {
        return VMM_OK;
    }

    uint64_t victim_flags = 0;
    bool dirty = false;
    if (vmm_get_page_flags(pml4, victim_addr, &victim_flags) == VMM_OK) {
        if ((victim_flags & VMM_FLAG_DIRTY) != 0) {
            dirty = true;
        }
    }
    if (!dirty && !vmm_frame_is_zero(victim_phys)) {
        dirty = true;
    }

    if (dirty && ops->backing.write_page == NULL) {
        return VMM_ERR_NO_BACKING;
    }

    *out_victim_phys = victim_phys;
    *out_victim_dirty = dirty;
    return VMM_OK;
}

static int vmm_demand_page_tx(page_table_t *pml4,
                              uint64_t fault_addr,
                              uint64_t fault_rip,
                              uint64_t flags,
                              void *policy_state,
                              const demand_policy_ops_t *ops,
                              uint64_t *out_evicted_addr) {
    if (!pml4 || !policy_state || !ops) {
        return VMM_ERR_NULL;
    }
    if (!vmm_is_canonical(fault_addr)) {
        return VMM_ERR_NON_CANONICAL;
    }
    if (ops->capacity == 0 || ops->capacity > ops->max_capacity) {
        return VMM_ERR_POLICY;
    }

    uint64_t page_addr = fault_addr & ~(PAGE_SIZE - 1);
    bool is_write = (flags & VMM_FLAG_WRITABLE) != 0;
    uint64_t map_flags = flags | VMM_FLAG_PRESENT | VMM_FLAG_ACCESSED;

    if (out_evicted_addr) {
        *out_evicted_addr = ops->invalid_addr;
    }

    for (int attempt = 0; attempt < 4; attempt++) {
        uint64_t existing_phys = vmm_virt_to_phys(pml4, page_addr);
        bool in_policy = ops->contains(policy_state, page_addr);

        if (existing_phys != 0 && in_policy) {
            uint64_t dummy_evicted = ops->invalid_addr;
            int ref_rc = ops->reference(policy_state, page_addr, fault_rip, is_write, &dummy_evicted);
            if (ref_rc < 0) {
                return (ref_rc == -2) ? VMM_ERR_BUSY : VMM_ERR_POLICY;
            }
            vmm_set_page_flags_bits(pml4, page_addr, VMM_FLAG_ACCESSED | (flags & VMM_FLAGS_MASK), 0);
            if (ref_rc == 2 && dummy_evicted != ops->invalid_addr && dummy_evicted != page_addr) {
                uint64_t vphys = 0;
                if (vmm_unmap_page_get_phys(pml4, dummy_evicted, &vphys) == VMM_OK && vphys != 0) {
                    pmm_free_frame(vphys);
                }
                if (out_evicted_addr) {
                    *out_evicted_addr = dummy_evicted;
                }
            } else if (ref_rc == 2 && out_evicted_addr) {
                *out_evicted_addr = dummy_evicted;
            }
            return VMM_OK;
        }

        bool would_evict = false;
        uint64_t preview_victim = ops->invalid_addr;
        uint64_t preview_victim_phys = 0;
        bool preview_victim_dirty = false;

        if (!in_policy) {
            int pv_rc = ops->preview_eviction(policy_state, page_addr, is_write,
                                              &would_evict, &preview_victim);
            if (pv_rc == -2) {
                return VMM_ERR_BUSY;
            }
            if (pv_rc < 0) {
                return VMM_ERR_POLICY;
            }
            if (would_evict && preview_victim != ops->invalid_addr && preview_victim != page_addr) {
                int ev_rc = vmm_check_victim_evictable(pml4, preview_victim, ops, policy_state,
                                                       &preview_victim_phys, &preview_victim_dirty);
                if (ev_rc != VMM_OK) {
                    return ev_rc;
                }
            }
        }

        uint64_t new_phys = PMM_FRAME_INVALID;
        if (existing_phys == 0) {
            new_phys = pmm_alloc_frame();
            if (new_phys == PMM_FRAME_INVALID) {
                return VMM_ERR_OOM;
            }
            void *frame_virt = vmm_phys_to_virt(new_phys);
            kmemset(frame_virt, 0, PAGE_SIZE);

            if (ops->backing.read_page != NULL) {
                int rd_rc = ops->backing.read_page(ops->backing.ctx, page_addr, frame_virt);
                if (rd_rc < 0) {
                    pmm_free_frame(new_phys);
                    return VMM_ERR_IO;
                }
            }

            int map_rc = vmm_map_page(pml4, page_addr, new_phys, map_flags);
            if (map_rc == VMM_ERR_ALREADY_MAPPED) {
                pmm_free_frame(new_phys);
                continue;
            }
            if (map_rc != VMM_OK) {
                pmm_free_frame(new_phys);
                return map_rc;
            }
        } else {
            vmm_set_page_flags_bits(pml4, page_addr, VMM_FLAG_ACCESSED | (flags & VMM_FLAGS_MASK), 0);
        }

        if (would_evict && preview_victim_phys != 0 && preview_victim_dirty &&
            ops->backing.write_page != NULL) {
            int wr_rc = ops->backing.write_page(ops->backing.ctx, preview_victim,
                                                vmm_phys_to_virt(preview_victim_phys));
            if (wr_rc != 0) {
                if (new_phys != PMM_FRAME_INVALID) {
                    vmm_unmap_page(pml4, page_addr);
                    pmm_free_frame(new_phys);
                }
                return VMM_ERR_IO;
            }
        }

        if (in_policy) {
            int rel_rc = ops->record_reload(policy_state, page_addr, fault_rip, is_write);
            if (rel_rc < 0) {
                if (new_phys != PMM_FRAME_INVALID) {
                    vmm_unmap_page(pml4, page_addr);
                    pmm_free_frame(new_phys);
                }
                return (rel_rc == -2) ? VMM_ERR_BUSY : VMM_ERR_POLICY;
            }
            return VMM_OK;
        }

        uint64_t evicted_page = ops->invalid_addr;
        int rep_rc = ops->reference(policy_state, page_addr, fault_rip, is_write, &evicted_page);
        if (rep_rc < 0) {
            if (new_phys != PMM_FRAME_INVALID) {
                vmm_unmap_page(pml4, page_addr);
                pmm_free_frame(new_phys);
            }
            return (rep_rc == -2) ? VMM_ERR_BUSY : VMM_ERR_POLICY;
        }

        if (rep_rc == 2 && evicted_page != ops->invalid_addr && evicted_page != page_addr) {
            if (evicted_page != preview_victim) {
                uint64_t alt_phys = 0;
                bool alt_dirty = false;
                if (vmm_check_victim_evictable(pml4, evicted_page, ops, policy_state,
                                               &alt_phys, &alt_dirty) == VMM_OK &&
                    alt_phys != 0 && alt_dirty && ops->backing.write_page != NULL) {
                    ops->backing.write_page(ops->backing.ctx, evicted_page,
                                            vmm_phys_to_virt(alt_phys));
                }
            }
            uint64_t victim_phys = 0;
            if (vmm_unmap_page_get_phys(pml4, evicted_page, &victim_phys) == VMM_OK &&
                victim_phys != 0) {
                pmm_free_frame(victim_phys);
            }
            if (out_evicted_addr) {
                *out_evicted_addr = evicted_page;
            }
        } else if (rep_rc == 2 && evicted_page == page_addr) {
            if (out_evicted_addr) {
                *out_evicted_addr = evicted_page;
            }
        }

        return VMM_OK;
    }

    return VMM_ERR_ALREADY_MAPPED;
}

static bool adaptive_contains_adapter(const void *state, uint64_t page_addr) {
    return adaptive_policy_contains((const adaptive_state_t *)state, page_addr);
}

static int adaptive_preview_adapter(const void *state, uint64_t page_addr, bool is_write,
                                    bool *out_would_evict, uint64_t *out_victim_addr) {
    return adaptive_policy_preview_eviction((const adaptive_state_t *)state, page_addr, is_write,
                                          out_would_evict, out_victim_addr);
}

static int adaptive_reference_adapter(void *state, uint64_t page_addr, uint64_t fault_rip,
                                      bool is_write, uint64_t *out_evicted) {
    (void)fault_rip;
    return adaptive_policy_reference((adaptive_state_t *)state, page_addr, is_write, out_evicted);
}

static int adaptive_reload_adapter(void *state, uint64_t page_addr, uint64_t fault_rip, bool is_write) {
    (void)fault_rip;
    return adaptive_policy_record_reload((adaptive_state_t *)state, page_addr, is_write);
}

static bool adaptive_pinned_adapter(const void *state, uint64_t page_addr) {
    return adaptive_policy_is_pinned((const adaptive_state_t *)state, page_addr);
}

static bool opt_contains_adapter(const void *state, uint64_t page_addr) {
    return opt_package_contains((const opt_state_t *)state, page_addr);
}

static int opt_preview_adapter(const void *state, uint64_t page_addr, bool is_write,
                               bool *out_would_evict, uint64_t *out_victim_addr) {
    return opt_package_preview_eviction((const opt_state_t *)state, page_addr, is_write,
                                        out_would_evict, out_victim_addr);
}

static int opt_reference_adapter(void *state, uint64_t page_addr, uint64_t fault_rip,
                                 bool is_write, uint64_t *out_evicted) {
    return opt_package_reference_rip((opt_state_t *)state, page_addr, fault_rip, is_write, out_evicted);
}

static int opt_reload_adapter(void *state, uint64_t page_addr, uint64_t fault_rip, bool is_write) {
    return opt_package_record_reload_rip((opt_state_t *)state, page_addr, fault_rip, is_write);
}

static bool opt_pinned_adapter(const void *state, uint64_t page_addr) {
    return opt_package_is_pinned((const opt_state_t *)state, page_addr);
}

int vmm_demand_page_adaptive(page_table_t *pml4,
                            uint64_t fault_addr,
                            uint64_t flags,
                            struct adaptive_state *rep_state,
                            uint64_t *out_evicted_addr) {
    if (!pml4 || !rep_state) {
        return VMM_ERR_NULL;
    }

    demand_policy_ops_t ops = {
        .invalid_addr = REPLACEMENT_INVALID_ADDR,
        .max_capacity = REPLACEMENT_MAX_CAPACITY,
        .capacity = rep_state->capacity,
        .backing = rep_state->backing,
        .contains = adaptive_contains_adapter,
        .preview_eviction = adaptive_preview_adapter,
        .reference = adaptive_reference_adapter,
        .record_reload = adaptive_reload_adapter,
        .is_pinned = adaptive_pinned_adapter
    };

    return vmm_demand_page_tx(pml4, fault_addr, 0, flags, rep_state, &ops, out_evicted_addr);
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

    demand_policy_ops_t ops = {
        .invalid_addr = OPT_INVALID_ADDR,
        .max_capacity = OPT_MAX_CAPACITY,
        .capacity = opt_state->capacity,
        .backing = opt_state->backing,
        .contains = opt_contains_adapter,
        .preview_eviction = opt_preview_adapter,
        .reference = opt_reference_adapter,
        .record_reload = opt_reload_adapter,
        .is_pinned = opt_pinned_adapter
    };

    return vmm_demand_page_tx(pml4, fault_addr, fault_rip, flags, opt_state, &ops, out_evicted_addr);
}

int vmm_demand_page_opt(page_table_t *pml4,
                       uint64_t fault_addr,
                       uint64_t flags,
                       struct opt_state *opt_state,
                       uint64_t *out_evicted_addr) {
    return vmm_demand_page_opt_rip(pml4, fault_addr, 0, flags, opt_state, out_evicted_addr);
}
