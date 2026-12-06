#include "zefite/mm/mmap.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static struct zefite_memory_region normalized_regions[MMAP_MAX_NORMALIZED_REGIONS];
static uint32_t normalized_count;
static mmap_summary_t cached_summary;

static int reserve_pages(struct zefite_memory_region *region, uint64_t start, uint64_t end) {
    if (end > UINT64_MAX - (PAGE_SIZE - 1)) return MMAP_ERR_OVERFLOW;
    uint64_t base = PAGE_ALIGN_DOWN(start);
    *region = (struct zefite_memory_region){base, PAGE_ALIGN_UP(end) - base, ZEFITE_MEM_RESERVED, 0};
    return MMAP_OK;
}

static int emit_region(uint32_t *count, uint64_t start, uint64_t end, uint32_t type) {
    if (type == ZEFITE_MEM_USABLE) {
        if (start > UINT64_MAX - (PAGE_SIZE - 1)) return MMAP_OK;
        start = PAGE_ALIGN_UP(start);
        end = PAGE_ALIGN_DOWN(end);
    }
    if (start >= end) return MMAP_OK;
    if (*count == MMAP_MAX_NORMALIZED_REGIONS) return MMAP_ERR_CAPACITY;
    normalized_regions[(*count)++] = (struct zefite_memory_region){start, end - start, type, 0};
    return MMAP_OK;
}

int mmap_parse(const struct zefite_boot_info *info, uint64_t kernel_start, uint64_t kernel_end) {
    normalized_count = 0;
    kmemset(&cached_summary, 0, sizeof(cached_summary));
    if (!info) return MMAP_ERR_NULL;
    if (!info->memory_map_count) return MMAP_ERR_EMPTY;
    if (info->memory_map_count > ZEFITE_MAX_MMAP_ENTRIES) return MMAP_ERR_CAPACITY;

    /* Additional reservations cover page zero, the loaded kernel and the framebuffer. */
    struct zefite_memory_region input[ZEFITE_MAX_MMAP_ENTRIES + 3];
    input[0] = (struct zefite_memory_region){0, PAGE_SIZE, ZEFITE_MEM_RESERVED, 0};
    uint32_t count = 1;
    uint64_t kernel_bytes = 0;
    if (kernel_end > kernel_start) {
        int rc = reserve_pages(&input[count], kernel_start, kernel_end);
        if (rc != MMAP_OK) return rc;
        kernel_bytes = input[count++].length;
    }
    uint64_t fb_bytes = (uint64_t)info->fb.pitch * info->fb.height;
    if (info->fb.base_address && fb_bytes) {
        if (fb_bytes > UINT64_MAX - info->fb.base_address) return MMAP_ERR_OVERFLOW;
        int rc = reserve_pages(&input[count++], info->fb.base_address, info->fb.base_address + fb_bytes);
        if (rc != MMAP_OK) return rc;
    }

    for (uint32_t i = 0; i < info->memory_map_count; i++) {
        const struct zefite_memory_region *region = &info->memory_map[i];
        if (!region->length) continue;
        if (region->length > UINT64_MAX - region->base) return MMAP_ERR_OVERFLOW;
        input[count++] = *region;
    }

    /* Coverage only changes at a range boundary. Sweep the bounded boot map without
       modifying its ranges, and align usable runs only after identical spans join. */
    uint32_t written = 0, run_type = 0;
    uint64_t run_start = 0, pos = 0;
    bool in_run = false;
    while (pos < UINT64_MAX) {
        uint64_t next = UINT64_MAX;
        uint32_t type = ZEFITE_MEM_USABLE;
        bool covered = false;
        for (uint32_t i = 0; i < count; i++) {
            const struct zefite_memory_region *region = &input[i];
            uint64_t end = region->base + region->length;
            if (region->base > pos) {
                if (region->base < next) next = region->base;
            } else if (pos < end) {
                if (end < next) next = end;
                covered = true;
                if (type == ZEFITE_MEM_USABLE) {
                    type = region->type;
                } else if (region->type != ZEFITE_MEM_USABLE && region->type != type) {
                    /* Conflicting non-usable labels must never become reclaimable. */
                    type = ZEFITE_MEM_RESERVED;
                }
            }
        }
        if (in_run && (!covered || type != run_type)) {
            int rc = emit_region(&written, run_start, pos, run_type);
            if (rc != MMAP_OK) return rc;
        }
        if (covered && (!in_run || type != run_type)) {
            run_start = pos;
            run_type = type;
        }
        in_run = covered;
        pos = next;
    }
    if (in_run) {
        int rc = emit_region(&written, run_start, pos, run_type);
        if (rc != MMAP_OK) return rc;
    }

    cached_summary.kernel_image_bytes = kernel_bytes;
    for (uint32_t i = 0; i < written; i++) {
        const struct zefite_memory_region *region = &normalized_regions[i];
        cached_summary.total_memory_bytes += region->length;
        if (region->type == ZEFITE_MEM_USABLE) {
            cached_summary.usable_memory_bytes += region->length;
            cached_summary.highest_usable_address = region->base + region->length;
        } else {
            cached_summary.reserved_memory_bytes += region->length;
        }
    }
    normalized_count = cached_summary.region_count = written;
    return MMAP_OK;
}

const struct zefite_memory_region *mmap_get_regions(uint32_t *count) {
    if (count) {
        *count = normalized_count;
    }
    return normalized_regions;
}

const mmap_summary_t *mmap_get_summary(void) {
    return &cached_summary;
}

void mmap_dump_summary(void) {
    serial_puts("[MMAP] Normalized Physical Memory Map:\n");
    for (uint32_t i = 0; i < normalized_count; i++) {
        serial_puts("  Region ");
        serial_put_hex(i);
        serial_puts(": Base=");
        serial_put_hex(normalized_regions[i].base);
        serial_puts(" Len=");
        serial_put_hex(normalized_regions[i].length);
        serial_puts(" Type=");
        switch (normalized_regions[i].type) {
            case ZEFITE_MEM_USABLE:   serial_puts("USABLE\n"); break;
            case ZEFITE_MEM_RESERVED: serial_puts("RESERVED\n"); break;
            case ZEFITE_MEM_ACPI:     serial_puts("ACPI\n"); break;
            case ZEFITE_MEM_NVS:      serial_puts("NVS\n"); break;
            case ZEFITE_MEM_BAD:      serial_puts("BAD\n"); break;
            default:                  serial_puts("OTHER\n"); break;
        }
    }
    serial_puts("  Described address space: ");
    serial_put_hex(cached_summary.total_memory_bytes);
    serial_puts(" bytes\n  Usable RAM:   ");
    serial_put_hex(cached_summary.usable_memory_bytes);
    serial_puts(" bytes\n  Reserved address ranges: ");
    serial_put_hex(cached_summary.reserved_memory_bytes);
    serial_puts(" bytes\n");
}
