#ifndef ZEFITE_CORE_BOOTINFO_H
#define ZEFITE_CORE_BOOTINFO_H

#include "zefite/types.h"

#define ZEFITE_BOOT_MAGIC 0x5A45464954454F53ULL /* "ZEFITEOS" */

#define BOOTINFO_OK               0
#define BOOTINFO_ERR_NULL        -1
#define BOOTINFO_ERR_BAD_MAGIC   -2
#define BOOTINFO_ERR_INVALID_FB  -3
#define BOOTINFO_ERR_INVALID_MMAP -4

#define ZEFITE_MEM_USABLE   1
#define ZEFITE_MEM_RESERVED 2
#define ZEFITE_MEM_ACPI     3
#define ZEFITE_MEM_NVS      4
#define ZEFITE_MEM_BAD      5

struct zefite_framebuffer {
    uint64_t base_address;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t  bpp;
    uint8_t  reserved[3];
};

struct zefite_memory_region {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
};

#define ZEFITE_MAX_MMAP_ENTRIES 64

struct zefite_boot_info {
    uint64_t magic;
    uint64_t total_memory_bytes;
    struct zefite_framebuffer fb;
    uint32_t memory_map_count;
    uint32_t reserved;
    struct zefite_memory_region memory_map[ZEFITE_MAX_MMAP_ENTRIES];
};

int      bootinfo_validate(const struct zefite_boot_info *info);
uint64_t bootinfo_get_usable_memory(const struct zefite_boot_info *info);
void     kernel_main(struct zefite_boot_info *info, uintptr_t image_start, uintptr_t image_end);

#endif /* ZEFITE_CORE_BOOTINFO_H */
