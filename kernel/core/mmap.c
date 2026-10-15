#include "zefite/mm/mmap.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static struct zefite_memory_region normalized_regions[MMAP_MAX_NORMALIZED_REGIONS];
static uint32_t normalized_count = 0;
static mmap_summary_t cached_summary;

static struct zefite_memory_region usable_pool[MMAP_MAX_NORMALIZED_REGIONS];
static uint32_t usable_count = 0;

static struct zefite_memory_region reserved_pool[MMAP_MAX_NORMALIZED_REGIONS];
static uint32_t reserved_count = 0;

static int add_reserved(uint64_t base, uint64_t length, uint32_t type) {
    if (length == 0) return 0;
    if (reserved_count >= MMAP_MAX_NORMALIZED_REGIONS) {
        return MMAP_ERR_CAPACITY;
    }
    reserved_pool[reserved_count].base = base;
    reserved_pool[reserved_count].length = length;
    reserved_pool[reserved_count].type = type;
    reserved_pool[reserved_count].reserved = 0;
    reserved_count++;
    return 0;
}

static void sort_regions(struct zefite_memory_region *arr, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t j = i + 1; j < n; j++) {
            if (arr[j].base < arr[i].base) {
                struct zefite_memory_region tmp = arr[i];
                arr[i] = arr[j];
                arr[j] = tmp;
            }
        }
    }
}

int mmap_parse(const struct zefite_boot_info *info, uint64_t kernel_start, uint64_t kernel_end) {
    if (!info) {
        return MMAP_ERR_NULL;
    }
    if (info->memory_map_count == 0) {
        return MMAP_ERR_EMPTY;
    }

    usable_count = 0;
    reserved_count = 0;
    normalized_count = 0;
    kmemset(&cached_summary, 0, sizeof(cached_summary));

    /* 1. Reserve Page 0 (0x0 - 0x1000) for real-mode IVT and BIOS structures */
    add_reserved(0, 0x1000, ZEFITE_MEM_RESERVED);

    /* 2. Reserve Kernel image */
    if (kernel_end > kernel_start) {
        uint64_t k_start_aligned = PAGE_ALIGN_DOWN(kernel_start);
        uint64_t k_end_aligned   = PAGE_ALIGN_UP(kernel_end);
        add_reserved(k_start_aligned, k_end_aligned - k_start_aligned, ZEFITE_MEM_RESERVED);
        cached_summary.kernel_image_bytes = k_end_aligned - k_start_aligned;
    }

    /* 3. Reserve Framebuffer if present */
    if (info->fb.base_address != 0 && info->fb.pitch != 0 && info->fb.height != 0) {
        uint64_t fb_size = (uint64_t)info->fb.pitch * info->fb.height;
        uint64_t fb_start = PAGE_ALIGN_DOWN(info->fb.base_address);
        uint64_t fb_end   = PAGE_ALIGN_UP(info->fb.base_address + fb_size);
        add_reserved(fb_start, fb_end - fb_start, ZEFITE_MEM_RESERVED);
    }

    /* 4. Validate and classify bootloader regions */
    for (uint32_t i = 0; i < info->memory_map_count; i++) {
        const struct zefite_memory_region *r = &info->memory_map[i];

        if (r->length == 0) {
            continue;
        }

        /* 64-bit integer overflow check */
        if (r->base + r->length < r->base) {
            return MMAP_ERR_OVERFLOW;
        }

        if (r->type == ZEFITE_MEM_USABLE) {
            if (usable_count >= MMAP_MAX_NORMALIZED_REGIONS) {
                return MMAP_ERR_CAPACITY;
            }
            usable_pool[usable_count++] = *r;
        } else {
            int err = add_reserved(r->base, r->length, r->type);
            if (err != 0) return err;
        }
    }

    /* 5. Carve reserved regions out of all usable regions */
    for (uint32_t r_idx = 0; r_idx < reserved_count; r_idx++) {
        uint64_t r_start = reserved_pool[r_idx].base;
        uint64_t r_end   = r_start + reserved_pool[r_idx].length;

        uint32_t current_usable = usable_count;
        for (uint32_t u_idx = 0; u_idx < current_usable; u_idx++) {
            uint64_t u_start = usable_pool[u_idx].base;
            uint64_t u_end   = u_start + usable_pool[u_idx].length;

            if (usable_pool[u_idx].length == 0) {
                continue;
            }

            /* Check if reserved region overlaps this usable region */
            if (r_end <= u_start || r_start >= u_end) {
                continue; /* No overlap */
            }

            /* Overlap exists: replace current usable region with left piece (if any) */
            if (r_start > u_start) {
                usable_pool[u_idx].length = r_start - u_start;
            } else {
                usable_pool[u_idx].length = 0; /* Fully covered from start */
            }

            /* Add right piece (if any) to usable pool */
            if (r_end < u_end) {
                if (usable_count >= MMAP_MAX_NORMALIZED_REGIONS) {
                    return MMAP_ERR_CAPACITY;
                }
                usable_pool[usable_count].base   = r_end;
                usable_pool[usable_count].length = u_end - r_end;
                usable_pool[usable_count].type   = ZEFITE_MEM_USABLE;
                usable_pool[usable_count].reserved = 0;
                usable_count++;
            }
        }
    }

    /* 6. Page-align usable regions inward and discard empty fragments */
    for (uint32_t i = 0; i < usable_count; i++) {
        if (usable_pool[i].length == 0) continue;

        uint64_t u_start = PAGE_ALIGN_UP(usable_pool[i].base);
        uint64_t u_end   = PAGE_ALIGN_DOWN(usable_pool[i].base + usable_pool[i].length);

        if (u_end > u_start) {
            if (normalized_count >= MMAP_MAX_NORMALIZED_REGIONS) {
                return MMAP_ERR_CAPACITY;
            }
            normalized_regions[normalized_count].base = u_start;
            normalized_regions[normalized_count].length = u_end - u_start;
            normalized_regions[normalized_count].type = ZEFITE_MEM_USABLE;
            normalized_regions[normalized_count].reserved = 0;
            normalized_count++;
        }
    }

    /* 7. Add reserved regions into normalized pool */
    for (uint32_t i = 0; i < reserved_count; i++) {
        if (reserved_pool[i].length == 0) continue;
        if (normalized_count >= MMAP_MAX_NORMALIZED_REGIONS) {
            return MMAP_ERR_CAPACITY;
        }
        normalized_regions[normalized_count++] = reserved_pool[i];
    }

    /* 8. Sort all normalized regions by base address */
    sort_regions(normalized_regions, normalized_count);

    /* 9. Coalesce adjacent regions of identical type */
    if (normalized_count > 1) {
        uint32_t write_idx = 0;
        for (uint32_t read_idx = 1; read_idx < normalized_count; read_idx++) {
            uint64_t curr_end = normalized_regions[write_idx].base + normalized_regions[write_idx].length;
            if (normalized_regions[read_idx].base == curr_end &&
                normalized_regions[read_idx].type == normalized_regions[write_idx].type) {
                normalized_regions[write_idx].length += normalized_regions[read_idx].length;
            } else {
                write_idx++;
                normalized_regions[write_idx] = normalized_regions[read_idx];
            }
        }
        normalized_count = write_idx + 1;
    }

    /* 10. Compute cached summary metrics */
    for (uint32_t i = 0; i < normalized_count; i++) {
        cached_summary.total_memory_bytes += normalized_regions[i].length;
        if (normalized_regions[i].type == ZEFITE_MEM_USABLE) {
            cached_summary.usable_memory_bytes += normalized_regions[i].length;
            uint64_t reg_end = normalized_regions[i].base + normalized_regions[i].length;
            if (reg_end > cached_summary.highest_usable_address) {
                cached_summary.highest_usable_address = reg_end;
            }
        } else {
            cached_summary.reserved_memory_bytes += normalized_regions[i].length;
        }
    }
    cached_summary.region_count = normalized_count;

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
    serial_puts("  Total RAM:    ");
    serial_put_hex(cached_summary.total_memory_bytes);
    serial_puts(" bytes\n  Usable RAM:   ");
    serial_put_hex(cached_summary.usable_memory_bytes);
    serial_puts(" bytes\n  Reserved RAM: ");
    serial_put_hex(cached_summary.reserved_memory_bytes);
    serial_puts(" bytes\n");
}
