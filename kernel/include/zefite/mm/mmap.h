#ifndef ZEFITE_MM_MMAP_H
#define ZEFITE_MM_MMAP_H

#include "zefite/types.h"
#include "zefite/bootinfo.h"

#define PAGE_SIZE 4096ULL
#define PAGE_ALIGN_DOWN(addr) ((addr) & ~(PAGE_SIZE - 1))
#define PAGE_ALIGN_UP(addr)   (((addr) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))

#define MMAP_MAX_NORMALIZED_REGIONS 128

#define MMAP_OK                     0
#define MMAP_ERR_NULL              -1
#define MMAP_ERR_OVERFLOW          -2
#define MMAP_ERR_EMPTY             -3
#define MMAP_ERR_CAPACITY          -4

typedef struct mmap_summary {
    uint64_t total_memory_bytes;
    uint64_t usable_memory_bytes;
    uint64_t reserved_memory_bytes;
    uint64_t kernel_image_bytes;
    uint64_t highest_usable_address;
    uint32_t region_count;
} mmap_summary_t;

int mmap_parse(const struct zefite_boot_info *info, uint64_t kernel_start, uint64_t kernel_end);
const struct zefite_memory_region *mmap_get_regions(uint32_t *count);
const mmap_summary_t *mmap_get_summary(void);
void mmap_dump_summary(void);

#endif /* ZEFITE_MM_MMAP_H */
