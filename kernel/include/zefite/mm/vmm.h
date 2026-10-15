#ifndef ZEFITE_MM_VMM_H
#define ZEFITE_MM_VMM_H

#include "zefite/types.h"
#include "zefite/mm/pmm.h"

#define VMM_FLAG_PRESENT      (1ULL << 0)
#define VMM_FLAG_WRITABLE     (1ULL << 1)
#define VMM_FLAG_USER         (1ULL << 2)
#define VMM_FLAG_WRITE_THROUGH (1ULL << 3)
#define VMM_FLAG_CACHE_DISABLE (1ULL << 4)
#define VMM_FLAG_ACCESSED     (1ULL << 5)
#define VMM_FLAG_DIRTY        (1ULL << 6)
#define VMM_FLAG_HUGE         (1ULL << 7)
#define VMM_FLAG_GLOBAL       (1ULL << 8)
#define VMM_FLAG_NO_EXEC      (1ULL << 63)

#define VMM_FRAME_MASK        0x000FFFFFFFFFF000ULL
#define VMM_FLAGS_MASK        0xFFF0000000000FFFULL

#define VMM_PML4_INDEX(v)     (((v) >> 39) & 0x1FFULL)
#define VMM_PDPT_INDEX(v)     (((v) >> 30) & 0x1FFULL)
#define VMM_PD_INDEX(v)       (((v) >> 21) & 0x1FFULL)
#define VMM_PT_INDEX(v)       (((v) >> 12) & 0x1FFULL)
#define VMM_PAGE_OFFSET(v)    ((v) & 0xFFFULL)

#define VMM_OK                   0
#define VMM_ERR_NON_CANONICAL   -1
#define VMM_ERR_UNALIGNED       -2
#define VMM_ERR_ALREADY_MAPPED  -3
#define VMM_ERR_NOT_MAPPED      -4
#define VMM_ERR_OOM             -5
#define VMM_ERR_NULL            -6

typedef uint64_t page_table_entry_t;
typedef page_table_entry_t page_table_t[512];

static inline bool vmm_is_canonical(uint64_t virt_addr) {
    int64_t saddr = (int64_t)virt_addr;
    int64_t sign_extended = (saddr << 16) >> 16;
    return saddr == sign_extended;
}

static inline void vmm_invlpg(uint64_t virt_addr) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    __asm__ volatile ("invlpg (%0)" : : "r"(virt_addr) : "memory");
#else
    (void)virt_addr;
#endif
}

void vmm_init(void);
page_table_t *vmm_get_kernel_pml4(void);

int vmm_map_page(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags);
int vmm_unmap_page(page_table_t *pml4, uint64_t virt_addr);

int vmm_map_range(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags);
int vmm_unmap_range(page_table_t *pml4, uint64_t virt_addr, size_t size);

uint64_t vmm_virt_to_phys(const page_table_t *pml4, uint64_t virt_addr);
int vmm_set_permissions(page_table_t *pml4, uint64_t virt_addr, uint64_t flags);

#endif /* ZEFITE_MM_VMM_H */
