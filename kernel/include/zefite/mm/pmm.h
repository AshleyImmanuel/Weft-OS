#ifndef ZEFITE_MM_PMM_H
#define ZEFITE_MM_PMM_H

#include "zefite/types.h"
#include "zefite/mm/mmap.h"

#define PMM_FRAME_INVALID 0ULL

/* Release status codes. Reservations (allocator bitmap, page 0) are permanent
   and must never re-enter the free pool. */
#define PMM_FREE_OK            0
#define PMM_FREE_ERR_RANGE     -1
#define PMM_FREE_ERR_RESERVED  -2
#define PMM_FREE_ERR_STATE     -3

/* pmm_set_base_address status codes. */
#define PMM_BASE_ERR_ACTIVE    -1
#define PMM_BASE_ERR_UNALIGNED -2

void pmm_init(uint8_t *bitmap, uint64_t total_frames);
/* Sets the physical address of frame 0, which defines frame identity: every
   address the allocator issues or accepts is base + frame_index * PAGE_SIZE.
   Production initializes with base 0 via pmm_init_from_mmap; rebasing is an
   initialization-time operation for the host test harness and is rejected
   once any frame has been allocated or released, so outstanding frames keep
   their physical identity. */
int  pmm_set_base_address(uint64_t base);
uint64_t pmm_get_base_address(void);
int  pmm_init_from_mmap(void);

uint64_t pmm_alloc_frame(void);
uint64_t pmm_alloc_frames(size_t count);
/* First-fit allocation restricted to addresses strictly below max_phys.
   Used while only the bootstrap identity window is accessible. */
uint64_t pmm_alloc_frame_below(uint64_t max_phys);

int pmm_free_frame(uint64_t phys_addr);
int pmm_free_frames(uint64_t phys_addr, size_t count);

uint64_t pmm_get_free_frames(void);
uint64_t pmm_get_used_frames(void);
uint64_t pmm_get_total_frames(void);

bool pmm_is_frame_used(uint64_t phys_addr);

/* Backing storage of the allocator bitmap, for callers that must keep the
   range mapped and reserved across paging transitions. */
uint64_t pmm_get_bitmap_base(void);
uint64_t pmm_get_bitmap_bytes(void);

#if defined(ZEFITE_HOST_TEST)
/* PM03 measurement instrumentation: bit positions examined by the most
   recently completed allocator scan. Defined only in host test builds. */
uint64_t pmm_get_last_scan_bits(void);
/* AU01/PM01 host test hook to register a reserved frame range directly. */
int pmm_reserve_frame_range_for_test(uint64_t start_frame, uint64_t frame_count);
#endif

#endif /* ZEFITE_MM_PMM_H */
