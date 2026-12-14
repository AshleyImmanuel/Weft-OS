#ifndef ZEFITE_MM_VMM_H
#define ZEFITE_MM_VMM_H

#include "zefite/types.h"
#include "zefite/mm/pmm.h"
#include "zefite/sync.h"
#include "zefite/arch/x86_64/cpu.h"

/* x86-64 Paging Entry Flags */
#define VMM_FLAG_PRESENT       (1ULL << 0)
#define VMM_FLAG_WRITABLE      (1ULL << 1)
#define VMM_FLAG_USER          (1ULL << 2)
#define VMM_FLAG_WRITE_THROUGH (1ULL << 3)
#define VMM_FLAG_CACHE_DISABLE (1ULL << 4)
#define VMM_FLAG_ACCESSED      (1ULL << 5)
#define VMM_FLAG_DIRTY         (1ULL << 6)
#define VMM_FLAG_HUGE          (1ULL << 7)
#define VMM_FLAG_GLOBAL        (1ULL << 8)
#define VMM_FLAG_NO_EXEC       (1ULL << 63)

/* Masks */
#define VMM_FRAME_MASK         0x000FFFFFFFFFF000ULL
#define VMM_FLAGS_MASK         0xFFF0000000000FFFULL

/* Paging Geometry & Offsets */
#define VMM_PML4_INDEX(v)      (((v) >> 39) & 0x1FFULL)
#define VMM_PDPT_INDEX(v)      (((v) >> 30) & 0x1FFULL)
#define VMM_PD_INDEX(v)        (((v) >> 21) & 0x1FFULL)
#define VMM_PT_INDEX(v)        (((v) >> 12) & 0x1FFULL)
#define VMM_PAGE_OFFSET(v)     ((v) & 0xFFFULL)

/* System Constants */
#if defined(ZEFITE_HOST_TEST)
#define VMM_KERNEL_IDENTITY_MAP_SIZE 0x80000ULL   /* 512 KiB early map in host test harness */
#else
#define VMM_KERNEL_IDENTITY_MAP_SIZE 0x1000000ULL /* 16 MiB early identity map on target */
#endif
#define VMM_TLB_FLUSH_THRESHOLD       32
#define VMM_ENTRIES_PER_TABLE         512
#define VMM_DIRECT_MAP_BASE           0xFFFF800000000000ULL
#define VMM_USER_PML4_ENTRIES         256
#define VMM_KERNEL_PML4_START         256
#define VMM_KERNEL_PML4_ENTRIES       256

/* Status Return Codes */
#define VMM_OK                   0
#define VMM_ERR_NON_CANONICAL   -1
#define VMM_ERR_UNALIGNED       -2
#define VMM_ERR_ALREADY_MAPPED  -3
#define VMM_ERR_NOT_MAPPED      -4
#define VMM_ERR_OOM             -5
#define VMM_ERR_NULL            -6
#define VMM_ERR_BUSY            -7
#define VMM_ERR_NO_BACKING      -8
#define VMM_ERR_IO              -9
#define VMM_ERR_POLICY          -10
#define VMM_ERR_UNSUPPORTED     -11
#define VMM_ERR_OVERFLOW        -12

typedef uint64_t page_table_entry_t;
typedef page_table_entry_t page_table_t[VMM_ENTRIES_PER_TABLE];

/* Address Canonicality Verification */
static inline bool vmm_is_canonical(uint64_t virt_addr) {
    return cpu_is_canonical_address(virt_addr);
}

/* Single Page TLB Invalidation */
static inline void vmm_invlpg(uint64_t virt_addr) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    __asm__ volatile ("invlpg (%0)" : : "r"(virt_addr) : "memory");
#else
    (void)virt_addr;
#endif
}

/* Full TLB Invalidation via CR3 reload */
static inline void vmm_flush_tlb_all(void) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    uint64_t cr3_val;
    __asm__ volatile ("mov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3_val) : : "memory");
#endif
}

/* Physical to Virtual Address Translation for Page Table Access.
   Before the kernel root is active, only frames inside the bootstrap identity
   window are dereferenceable (the firmware tables map them). After activation
   every usable frame is reachable through the direct map. */
bool vmm_direct_map_active(void);
static inline void *vmm_phys_to_virt(uint64_t phys_addr) {
#if defined(ZEFITE_HOST_TEST)
    return (void *)(uintptr_t)phys_addr;
#else
    if (!vmm_direct_map_active() && phys_addr < VMM_KERNEL_IDENTITY_MAP_SIZE) {
        return (void *)(uintptr_t)phys_addr;
    }
    return (void *)(uintptr_t)(phys_addr + VMM_DIRECT_MAP_BASE);
#endif
}

/* Virtual to Physical Translation for Direct-Mapped Kernel Space */
static inline uint64_t vmm_virt_to_phys_direct(const volatile void *virt_addr) {
#if defined(ZEFITE_HOST_TEST)
    return (uint64_t)(uintptr_t)virt_addr;
#else
    uintptr_t v = (uintptr_t)virt_addr;
    if (v >= VMM_DIRECT_MAP_BASE) {
        return (uint64_t)(v - VMM_DIRECT_MAP_BASE);
    }
    return (uint64_t)v;
#endif
}

/* Public VMM API Declarations */

/* Loader-provided live ranges the kernel root must carry across the CR3
   transition (ADR-0135). A zero base marks an absent optional range. */
struct vmm_handoff {
    uintptr_t image_start;
    uintptr_t image_end;
    uint64_t framebuffer_base;
    uint64_t framebuffer_bytes;
    uint64_t snapshot_base;
    uint64_t snapshot_bytes;
};

/* Build, verify and activate the kernel-owned root. On the target this ends
   with a CR3 write and the published root matches hardware; on host tests the
   CR3 step is absent and handoff may be NULL to request the legacy bootstrap
   map. Failure returns before any global publication and releases the frames
   the construction acquired. */
int vmm_init(const struct vmm_handoff *handoff);

/* Detected physical-address width (CPUID 0x80000008, fallback 36). */
uint32_t vmm_get_physical_address_bits(void);
/* True when the CPU reports the NX feature and EFER.NXE was enabled. */
bool vmm_nx_enabled(void);

page_table_t *vmm_get_kernel_pml4(void);

int vmm_map_page(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, uint64_t flags);
int vmm_unmap_page(page_table_t *pml4, uint64_t virt_addr);
int vmm_unmap_page_opts(page_table_t *pml4, uint64_t virt_addr, bool flush_tlb);
/* Unmap one page; the released physical frame is reported through out_phys
   so callers can free it only after the mapping is gone. */
int vmm_unmap_page_ex(page_table_t *pml4, uint64_t virt_addr, bool flush_tlb, uint64_t *out_phys);

int vmm_map_range(page_table_t *pml4, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags);
int vmm_unmap_range(page_table_t *pml4, uint64_t virt_addr, size_t size);
/* Map a physical MMIO BAR span uncached into the kernel direct-map window. */
int vmm_map_mmio(uint64_t phys_base, size_t size, void **out_virt);

uint64_t vmm_virt_to_phys(const page_table_t *pml4, uint64_t virt_addr);
int vmm_set_permissions(page_table_t *pml4, uint64_t virt_addr, uint64_t flags);
void vmm_flush_tlb(void);

/* User PML4 lifecycle and context switching */
page_table_t *vmm_create_user_pml4(uint64_t *out_pml4_phys);
int vmm_destroy_user_pml4(page_table_t *pml4, bool free_user_frames);
uint64_t vmm_get_kernel_pml4_phys(void);
int vmm_switch_pml4(uint64_t pml4_phys);
uint64_t vmm_get_active_pml4(void);

/* Hardware Page Telemetry and Flag Manipulation (Research A/B) */
int vmm_get_page_flags(const page_table_t *pml4, uint64_t virt_addr, uint64_t *out_flags);
bool vmm_is_page_accessed(const page_table_t *pml4, uint64_t virt_addr);
int vmm_clear_page_accessed(page_table_t *pml4, uint64_t virt_addr);
bool vmm_is_page_dirty(const page_table_t *pml4, uint64_t virt_addr);
int vmm_clear_page_dirty(page_table_t *pml4, uint64_t virt_addr);
int vmm_set_page_flags_bits(page_table_t *pml4, uint64_t virt_addr, uint64_t set_mask, uint64_t clear_mask);

/* Demand Paging with Adaptive Pattern Replacement */
struct adaptive_state;
int vmm_demand_page_adaptive(page_table_t *pml4,
                            uint64_t fault_addr,
                            uint64_t flags,
                            struct adaptive_state *rep_state,
                            uint64_t *out_evicted_addr);

/* Demand Paging with Online Belady OPT Package */
struct opt_state;
int vmm_demand_page_opt(page_table_t *pml4,
                       uint64_t fault_addr,
                       uint64_t flags,
                       struct opt_state *opt_state,
                       uint64_t *out_evicted_addr);

int vmm_demand_page_opt_rip(page_table_t *pml4,
                           uint64_t fault_addr,
                           uint64_t fault_rip,
                           uint64_t flags,
                           struct opt_state *opt_state,
                           uint64_t *out_evicted_addr);

#endif /* ZEFITE_MM_VMM_H */
