#ifndef ZEFITE_MM_ASPACE_H
#define ZEFITE_MM_ASPACE_H

#include "zefite/types.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/fault.h"
#include "zefite/sync.h"

#define ASPACE_USER_MIN_ADDR 0x1000ULL                  /* 4 KiB null guard page */
#define ASPACE_USER_MAX_ADDR 0x00007FFFFFFFFFFFULL       /* 128 TiB canonical user boundary */
#define ASPACE_USER_MMAP_BASE  0x0000000040000000ULL     /* Default per-process dynamic mmap start */
#define ASPACE_USER_MMAP_LIMIT 0x0000700000000000ULL     /* Upper ceiling for dynamic mmap search */

#define ASPACE_OK              0
#define ASPACE_ERR_NULL       -1
#define ASPACE_ERR_INVALID    -2
#define ASPACE_ERR_OOM        -3
#define ASPACE_ERR_ALREADY    -4
#define ASPACE_ERR_NOT_FOUND  -5
#define ASPACE_ERR_BUSY       -6

typedef struct aspace {
    uint64_t pml4_phys;          /* Physical base of root PML4 for CR3 */
    page_table_t *pml4_virt;     /* Virtual address of PML4 in kernel direct map */
    spinlock_t lock;             /* Spinlock protecting page table modifications */
    int32_t refcount;            /* Active references (threads / handles) */
    size_t mapped_pages;         /* Active user pages mapped */
    bool is_kernel;              /* True if this is the kernel singleton aspace */
    fault_telemetry_t fault_telemetry; /* Per-address-space fault & pattern telemetry */
} aspace_t;

/* Address space subsystem lifecycle */
int aspace_init_subsystem(void);

/* Address space creation & destruction */
aspace_t *aspace_create(void);
aspace_t *aspace_get_kernel(void);
void aspace_ref(aspace_t *aspace);
void aspace_unref(aspace_t *aspace);

/* Memory mapping within address space */
int aspace_map(aspace_t *aspace, uint64_t virt_addr, uint64_t phys_addr, size_t size, uint64_t flags);
int aspace_unmap(aspace_t *aspace, uint64_t virt_addr, size_t size, bool free_frames);
int aspace_alloc(aspace_t *aspace, uint64_t virt_addr, size_t size, uint64_t flags);
int aspace_set_permissions(aspace_t *aspace, uint64_t virt_addr, size_t size, uint64_t flags);

/* Address translation and region discovery */
uint64_t aspace_virt_to_phys(const aspace_t *aspace, uint64_t virt_addr);
int aspace_get_page_flags(const aspace_t *aspace, uint64_t virt_addr, uint64_t *out_flags);
int aspace_find_free_region(const aspace_t *aspace, uint64_t start_hint, size_t size, uint64_t *out_addr);

/* Context switching */
int aspace_switch(aspace_t *aspace);
aspace_t *aspace_get_current(void);
int aspace_switch_kernel(void);

/* Range validation */
bool aspace_is_valid_user_range(uint64_t virt_addr, size_t size);

#endif /* ZEFITE_MM_ASPACE_H */
