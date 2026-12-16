#include "uefi_entry.h"
#include "uefi_live_root.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/bootinfo.h"
#include "zefite/core/ssp.h"

/* Both the handoff and the kernel stack reside in the loaded PE image. */
static struct zefite_boot_info boot_info;

#ifdef ZEFITE_HOST_TEST
void zefite_test_linked_bounds(uintptr_t *start, uintptr_t *end);
#define linked_bounds zefite_test_linked_bounds
_Noreturn void EFI_CALL zefite_test_kernel_start(struct zefite_boot_info *, uintptr_t, uintptr_t);
_Noreturn void zefite_test_efi_stop(uint64_t);
#define enter_kernel zefite_test_kernel_start
#define stop_after_exit_attempt zefite_test_efi_stop
#else
static void linked_bounds(uintptr_t *start, uintptr_t *end) {
    /* Absolute linker symbols can retain the preferred base in COFF refptr slots. */
    __asm__("lea __kernel_start(%%rip), %0" : "=r"(*start));
    __asm__("lea __kernel_end(%%rip), %0" : "=r"(*end));
}
extern _Noreturn void EFI_CALL zefite_efi_start(struct zefite_boot_info *, uintptr_t, uintptr_t);
#define enter_kernel zefite_efi_start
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
    if (bytes > UINT32_MAX || bytes > mode->fb_size || mode->fb_base >= EFI_IDENTITY_LIMIT ||
        bytes > EFI_IDENTITY_LIMIT - mode->fb_base || mode->fb_size > UINT64_MAX - mode->fb_base) return fb;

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

/* Descriptors are sorted. The cursor is the first byte still requiring coverage. */
static bool cover_loader_range(const struct efi_memory_descriptor *d, uint64_t descriptor_end,
                               uint64_t *cursor, uint64_t range_end, bool allow_code) {
    if (*cursor >= range_end || descriptor_end <= *cursor) return true;
    if (d->physical_start > *cursor || (d->attributes & EFI_MEMORY_RUNTIME)) return false;
    if (d->type != EFI_LOADER_DATA && !(allow_code && d->type == EFI_LOADER_CODE)) return false;
    *cursor = descriptor_end;
    return true;
}

static uint64_t collect_regions(uint8_t *map, size_t bytes, size_t stride,
                                uintptr_t image_start, uintptr_t image_end,
                                const struct live_root_snapshot *snapshot) {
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
    uint64_t image_cursor = image_start;
    uint64_t snapshot_cursor = (uintptr_t)snapshot->data;
    uint64_t snapshot_end = snapshot_cursor + snapshot->bytes;
    if (snapshot_cursor < image_end && image_start < snapshot_end) return EFI_UNSUPPORTED;
    for (size_t offset = 0; offset < bytes; offset += stride) {
        const struct efi_memory_descriptor *d = (const void *)(map + offset);
        if (d->physical_start % EFI_PAGE_BYTES || !d->pages ||
            d->pages > (UINT64_MAX - d->physical_start) / EFI_PAGE_BYTES) {
            return EFI_UNSUPPORTED;
        }
        uint64_t length = d->pages * EFI_PAGE_BYTES;
        uint64_t end = d->physical_start + length;
        /* Check coverage before code, data and unrelated reserved types coalesce. */
        if (!cover_loader_range(d, end, &image_cursor, image_end, true) ||
            !cover_loader_range(d, end, &snapshot_cursor, snapshot_end, false))
            return EFI_UNSUPPORTED;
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
    if (image_cursor < image_end || snapshot_cursor < snapshot_end) return EFI_UNSUPPORTED;
    boot_info.magic = ZEFITE_BOOT_MAGIC;
    return 0;
}

/* Entry exemption + first-action guard init, matching kernel_main: the
 * loader's protected callees must never read an uninitialized guard. */
__attribute__((no_stack_protector))
uint64_t EFI_CALL zefite_efi_main(void *image, struct efi_system_table *system) {
    ssp_init_guard();

    if (!image || !system || system->header.signature != EFI_SYSTEM_SIGNATURE ||
        system->header.header_size < sizeof(*system)) return EFI_INVALID_PARAMETER;
    struct efi_boot_services *bs = system->boot_services;
    if (!bs || bs->header.signature != EFI_BOOT_SIGNATURE ||
        bs->header.header_size < offsetof(struct efi_boot_services, before_locate_protocol) ||
        !bs->get_memory_map || !bs->allocate_pool || !bs->free_pool || !bs->exit_boot_services)
        return EFI_INVALID_PARAMETER;

    static const struct efi_guid loaded_id = {
        0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}
    };
    if (!bs->handle_protocol) return EFI_INVALID_PARAMETER;
    void *protocol = NULL;
    uint64_t status = bs->handle_protocol(image, &loaded_id, &protocol);
    if (status) return status;
    const struct efi_loaded_image *loaded = protocol;
    if (!loaded) return EFI_UNSUPPORTED;
    uintptr_t base = (uintptr_t)loaded->image_base;
    uint64_t size = loaded->image_size;
    uintptr_t linked_start, linked_end;
    linked_bounds(&linked_start, &linked_end);
    if (!base || base % EFI_PAGE_BYTES || base != linked_start ||
        base >= EFI_IDENTITY_LIMIT || size > EFI_IDENTITY_LIMIT - base || linked_end <= base ||
        size < linked_end - base) return EFI_UNSUPPORTED;
    uintptr_t end = base + size;

    boot_info.fb = current_framebuffer(bs);
    struct live_root_snapshot snapshot = {0};
    void *root_allocation = NULL;
    status = uefi_snapshot_live_root(bs, loaded->device, &snapshot, &root_allocation);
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
        status = collect_regions(map, bytes, stride, base, end, &snapshot);
        if (status) break;
        attempted_exit = true;
        status = bs->exit_boot_services(image, key);
        if (!status) {
            live_root_snapshot = snapshot;
            enter_kernel(&boot_info, base, end);
        }
        if (status != EFI_INVALID_PARAMETER) break;
        /* A firmware event changed the map. Only memory services remain safe. */
    }
    if (attempted_exit) stop_after_exit_attempt(status);
    if (map) bs->free_pool(map);
    if (root_allocation) bs->free_pool(root_allocation);
    return status;
}
