#include "zefite/bootinfo.h"

int bootinfo_validate(const struct zefite_boot_info *info) {
    if (!info) {
        return BOOTINFO_ERR_NULL;
    }

    if (info->magic != ZEFITE_BOOT_MAGIC) {
        return BOOTINFO_ERR_BAD_MAGIC;
    }

    /* Validate framebuffer configuration if present */
    if (info->fb.width > 0 || info->fb.height > 0) {
        if (info->fb.width == 0 || info->fb.height == 0) {
            return BOOTINFO_ERR_INVALID_FB;
        }
        if (info->fb.bpp != 16 && info->fb.bpp != 24 && info->fb.bpp != 32) {
            return BOOTINFO_ERR_INVALID_FB;
        }
        uint64_t min_pitch = (uint64_t)info->fb.width * (info->fb.bpp / 8);
        uint64_t scanout_bytes = (uint64_t)info->fb.pitch * info->fb.height;
        if (info->fb.pitch < min_pitch || scanout_bytes > UINT64_MAX - info->fb.base_address) {
            return BOOTINFO_ERR_INVALID_FB;
        }
    }

    /* Validate memory map entries */
    if (info->memory_map_count == 0 || info->memory_map_count > ZEFITE_MAX_MMAP_ENTRIES) {
        return BOOTINFO_ERR_INVALID_MMAP;
    }

    for (uint32_t i = 0; i < info->memory_map_count; i++) {
        if (info->memory_map[i].length == 0 ||
            (info->memory_map[i].base + info->memory_map[i].length < info->memory_map[i].base)) {
            return BOOTINFO_ERR_INVALID_MMAP;
        }
    }

    return BOOTINFO_OK;
}

uint64_t bootinfo_get_usable_memory(const struct zefite_boot_info *info) {
    if (!info || info->magic != ZEFITE_BOOT_MAGIC) {
        return 0;
    }

    uint64_t usable = 0;
    for (uint32_t i = 0; i < info->memory_map_count; i++) {
        if (info->memory_map[i].type == ZEFITE_MEM_USABLE) {
            usable += info->memory_map[i].length;
        }
    }
    return usable;
}
