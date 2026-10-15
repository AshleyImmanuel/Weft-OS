#ifndef ZEFITE_MM_PMM_H
#define ZEFITE_MM_PMM_H

#include "zefite/types.h"
#include "zefite/mm/mmap.h"

#define PMM_FRAME_INVALID 0ULL

void pmm_init(uint8_t *bitmap, uint64_t total_frames);
void pmm_set_base_address(uint64_t base);
uint64_t pmm_get_base_address(void);
int  pmm_init_from_mmap(void);

uint64_t pmm_alloc_frame(void);
uint64_t pmm_alloc_frames(size_t count);

void pmm_free_frame(uint64_t phys_addr);
void pmm_free_frames(uint64_t phys_addr, size_t count);

uint64_t pmm_get_free_frames(void);
uint64_t pmm_get_used_frames(void);
uint64_t pmm_get_total_frames(void);

bool pmm_is_frame_used(uint64_t phys_addr);

#endif /* ZEFITE_MM_PMM_H */
