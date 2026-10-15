#ifndef ZEFITE_BOOTINFO_H
#define ZEFITE_BOOTINFO_H

#include <stdint.h>

#define ZEFITE_BOOT_MAGIC 0x5A45464954454F53ULL /* "ZEFITEOS" */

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
    uint32_t type; /* 1: Usable, 2: Reserved, 3: ACPI, 4: NVS, 5: Bad */
    uint32_t reserved;
};

struct zefite_boot_info {
    uint64_t magic;
    uint64_t total_memory_bytes;
    struct zefite_framebuffer fb;
    uint32_t memory_map_count;
    uint32_t reserved;
    struct zefite_memory_region memory_map[32];
};

#endif /* ZEFITE_BOOTINFO_H */
