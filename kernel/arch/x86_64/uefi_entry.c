#include "uefi_entry.h"
#include "uefi_live_root.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/bootinfo.h"

/* Both the handoff and the kernel stack reside in the loaded PE image. */
static struct zefite_boot_info boot_info;

#ifdef ZEFITE_HOST_TEST
_Noreturn void EFI_CALL zefite_test_kernel_start(struct zefite_boot_info *);
_Noreturn void zefite_test_efi_stop(uint64_t);
#define enter_kernel zefite_test_kernel_start
#define stop_after_exit_attempt zefite_test_efi_stop
#else
extern _Noreturn void EFI_CALL _start(struct zefite_boot_info *);
#define enter_kernel _start
static _Noreturn void stop_after_exit_attempt(uint64_t status) {
    (void)status;
    cli();
    for (;;) hlt();
}
#endif

static struct zefite_framebuffer current_framebuffer(struct efi_boot_services *bs) {
    static const struct efi_guid gop_id = {
        0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}
    };
    struct zefite_framebuffer fb = {0};
    void *protocol = NULL;
    if (bs->header.header_size < sizeof(*bs) || !bs->locate_protocol ||
        bs->locate_protocol(&gop_id, NULL, &protocol) || !protocol) return fb;
    const struct efi_graphics_mode *mode = ((struct efi_graphics_output *)protocol)->mode;
    if (!mode || mode->active_mode >= mode->max_mode || mode->info_size < sizeof(*mode->info) ||
        !mode->info || !mode->fb_base || mode->fb_base % sizeof(uint32_t)) return fb;

    const struct efi_graphics_info *info = mode->info;
    bool bgr_mask = info->pixel_format == EFI_PIXEL_BIT_MASK &&
                    info->red_mask == 0x00ff0000 && info->green_mask == 0x0000ff00 &&
                    info->blue_mask == 0x000000ff && info->reserved_mask == 0xff000000;
    if (info->pixel_format != EFI_PIXEL_BGRX && !bgr_mask) return fb;
    if (!info->width || !info->height || info->width > INT32_MAX / 4 ||
        info->pixels_per_line < info->width || info->pixels_per_line > UINT32_MAX / 4) return fb;
    uint32_t pitch = info->pixels_per_line * 4;
    uint64_t bytes = (uint64_t)pitch * info->height;
    /* The renderer uses 32-bit row offsets and dereferences the physical base in
       the lower canonical half of the x86-64 four-level address space. */
    const uint64_t identity_limit = UINT64_C(1) << 47;
    if (bytes > UINT32_MAX || bytes > mode->fb_size || mode->fb_base >= identity_limit ||
        bytes > identity_limit - mode->fb_base || mode->fb_size > UINT64_MAX - mode->fb_base) return fb;

    fb.base_address = mode->fb_base;
    fb.width = info->width;
    fb.height = info->height;
    fb.pitch = pitch;
    fb.bpp = 32;
    return fb;
}

static uint32_t kernel_memory_type(const struct efi_memory_descriptor *d) {
    if (d->attributes & EFI_MEMORY_RUNTIME) return ZEFITE_MEM_RESERVED;
    switch (d->type) {
        case EFI_CONVENTIONAL_MEMORY: return ZEFITE_MEM_USABLE;
        case EFI_ACPI_RECLAIM_MEMORY: return ZEFITE_MEM_ACPI;
        case EFI_ACPI_MEMORY_NVS:     return ZEFITE_MEM_NVS;
        case EFI_UNUSABLE_MEMORY:     return ZEFITE_MEM_BAD;
        default:                      return ZEFITE_MEM_RESERVED;
    }
}

static uint64_t collect_regions(uint8_t *map, size_t bytes, size_t stride) {
    if (stride < sizeof(struct efi_memory_descriptor) ||
        stride % _Alignof(struct efi_memory_descriptor) || bytes == 0 || bytes % stride) {
        return EFI_UNSUPPORTED;
    }
    boot_info.memory_map_count = 0;
    boot_info.total_memory_bytes = 0;
    /* Firmware may return descriptors in allocation order. Sort their known prefixes
       before coalescing so the boot ABI limit applies to final region count. */
    for (size_t offset = stride; offset < bytes; offset += stride) {
        struct efi_memory_descriptor current = *(struct efi_memory_descriptor *)(map + offset);
        size_t pos = offset;
        while (pos) {
            struct efi_memory_descriptor *prev = (void *)(map + pos - stride);
            if (prev->physical_start <= current.physical_start) break;
            *(struct efi_memory_descriptor *)(map + pos) = *prev;
            pos -= stride;
        }
        *(struct efi_memory_descriptor *)(map + pos) = current;
    }
    for (size_t offset = 0; offset < bytes; offset += stride) {
        const struct efi_memory_descriptor *d = (const void *)(map + offset);
        if (d->physical_start % EFI_PAGE_BYTES || !d->pages ||
            d->pages > (UINT64_MAX - d->physical_start) / EFI_PAGE_BYTES) {
            return EFI_UNSUPPORTED;
        }
        uint64_t length = d->pages * EFI_PAGE_BYTES;
        if (boot_info.total_memory_bytes > UINT64_MAX - length) return EFI_UNSUPPORTED;
        boot_info.total_memory_bytes += length;

        uint32_t type = kernel_memory_type(d);
        uint32_t count = boot_info.memory_map_count;
        if (count) {
            struct zefite_memory_region *last = &boot_info.memory_map[count - 1];
            uint64_t last_end = last->base + last->length;
            if (last_end > d->physical_start) return EFI_UNSUPPORTED;
            if (last->type == type && last_end == d->physical_start) {
                last->length += length;
                continue;
            }
        }
        if (count == ZEFITE_MAX_MMAP_ENTRIES) return EFI_OUT_OF_RESOURCES;
        boot_info.memory_map[count] = (struct zefite_memory_region){d->physical_start, length, type, 0};
        ++boot_info.memory_map_count;
    }
    boot_info.magic = ZEFITE_BOOT_MAGIC;
    return 0;
}

uint64_t EFI_CALL zefite_efi_main(void *image, struct efi_system_table *system) {
    if (!image || !system || system->header.signature != EFI_SYSTEM_SIGNATURE ||
        system->header.header_size < sizeof(*system)) return EFI_INVALID_PARAMETER;
    struct efi_boot_services *bs = system->boot_services;
    if (!bs || bs->header.signature != EFI_BOOT_SIGNATURE ||
        bs->header.header_size < offsetof(struct efi_boot_services, before_locate_protocol) ||
        !bs->get_memory_map || !bs->allocate_pool || !bs->free_pool || !bs->exit_boot_services)
        return EFI_INVALID_PARAMETER;

    boot_info.fb = current_framebuffer(bs);
    void *root_allocation = NULL;
    uint64_t status = uefi_snapshot_live_root(bs, image, &live_root_snapshot, &root_allocation);
    if (status) return status;
    void *map = NULL;
    size_t capacity = 0;
    bool attempted_exit = false;
    for (;;) {
        size_t bytes = capacity, key = 0, stride = 0;
        uint32_t version = 0;
        status = bs->get_memory_map(&bytes, map, &key, &stride, &version);
        if (status == EFI_BUFFER_TOO_SMALL) {
            if (bytes <= capacity || bytes > SIZE_MAX - EFI_PAGE_BYTES) {
                status = EFI_OUT_OF_RESOURCES;
                break;
            }
            if (map) {
                status = bs->free_pool(map);
                if (status) break;
                map = NULL;
            }
            /* Allocating the map can itself split a firmware memory descriptor. */
            capacity = bytes + EFI_PAGE_BYTES;
            status = bs->allocate_pool(EFI_LOADER_DATA, capacity, &map);
            if (status) break;
            continue;
        }
        if (status) break;
        if (!map || bytes > capacity || version == 0) {
            status = EFI_UNSUPPORTED;
            break;
        }
        status = collect_regions(map, bytes, stride);
        if (status) break;
        attempted_exit = true;
        status = bs->exit_boot_services(image, key);
        if (!status) enter_kernel(&boot_info);
        if (status != EFI_INVALID_PARAMETER) break;
        /* A firmware event changed the map. Only memory services remain safe. */
    }
    if (attempted_exit) stop_after_exit_attempt(status);
    if (map) bs->free_pool(map);
    if (root_allocation) {
        bs->free_pool(root_allocation);
        live_root_snapshot = (struct live_root_snapshot){0};
    }
    return status;
}
