#include "zefite/mm/pmm.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"
#include "zefite/sync.h"

static uint8_t *pmm_bitmap = NULL;
static uint64_t total_frames_count = 0;
static uint64_t used_frames_count = 0;
static uint64_t free_frames_count = 0;
static uint64_t last_search_idx = 1;
static uint64_t pmm_base_address = 0;
static spinlock_t pmm_lock = SPINLOCK_INIT;

void pmm_set_base_address(uint64_t base) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    pmm_base_address = base;
    spinlock_irqrestore(&pmm_lock, flags);
}

uint64_t pmm_get_base_address(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t base = pmm_base_address;
    spinlock_irqrestore(&pmm_lock, flags);
    return base;
}

static void mark_frame_free_unlocked(uint64_t frame_idx) {
    if (frame_idx == 0 || frame_idx >= total_frames_count) {
        return;
    }
    uint64_t byte = frame_idx / 8;
    uint8_t bit = (uint8_t)(frame_idx % 8);

    if (pmm_bitmap[byte] & (1U << bit)) {
        pmm_bitmap[byte] &= (uint8_t)~(1U << bit);
        used_frames_count--;
        free_frames_count++;
    }
}

static void mark_frame_used_unlocked(uint64_t frame_idx) {
    if (frame_idx >= total_frames_count) {
        return;
    }
    uint64_t byte = frame_idx / 8;
    uint8_t bit = (uint8_t)(frame_idx % 8);

    if (!(pmm_bitmap[byte] & (1U << bit))) {
        pmm_bitmap[byte] |= (uint8_t)(1U << bit);
        used_frames_count++;
        if (free_frames_count > 0) {
            free_frames_count--;
        }
    }
}

void pmm_init(uint8_t *bitmap, uint64_t total_frames) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);

    pmm_bitmap = bitmap;
    total_frames_count = total_frames;
    used_frames_count = total_frames;
    free_frames_count = 0;
    last_search_idx = 1;
    pmm_base_address = 0;

    /* Mark all frames used by default */
    if (pmm_bitmap && total_frames_count > 0) {
        uint64_t bytes = (total_frames_count + 7) / 8;
        kmemset(pmm_bitmap, 0xFF, bytes);
    }

    spinlock_irqrestore(&pmm_lock, flags);
}

int pmm_init_from_mmap(void) {
    const mmap_summary_t *summary = mmap_get_summary();
    if (!summary || summary->highest_usable_address == 0) {
        return -1;
    }

    uint32_t region_count = 0;
    const struct zefite_memory_region *regions = mmap_get_regions(&region_count);
    if (!regions || region_count == 0) {
        return -1;
    }

    uint64_t total_frames = summary->highest_usable_address / PAGE_SIZE;
    uint64_t bitmap_bytes = (total_frames + 7) / 8;

    /* Find a usable memory region with enough room to host the bitmap */
    uint64_t bitmap_phys_addr = 0;
    for (uint32_t i = 0; i < region_count; i++) {
        if (regions[i].type == ZEFITE_MEM_USABLE && regions[i].length >= bitmap_bytes) {
            bitmap_phys_addr = regions[i].base;
            break;
        }
    }

    if (bitmap_phys_addr == 0) {
        serial_puts("[PMM] Error: Failed to find memory for physical bitmap\n");
        return -2;
    }

    pmm_init((uint8_t *)bitmap_phys_addr, total_frames);

    uint64_t flags = spinlock_irqsave(&pmm_lock);

    /* Free all frames that are marked USABLE in the normalized memory map */
    for (uint32_t i = 0; i < region_count; i++) {
        if (regions[i].type == ZEFITE_MEM_USABLE) {
            uint64_t start_frame = regions[i].base / PAGE_SIZE;
            uint64_t frame_count = regions[i].length / PAGE_SIZE;

            for (uint64_t f = 0; f < frame_count; f++) {
                mark_frame_free_unlocked(start_frame + f);
            }
        }
    }

    /* Reserve the bitmap's own frames */
    uint64_t bm_start_frame = bitmap_phys_addr / PAGE_SIZE;
    uint64_t bm_frame_count = (bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t f = 0; f < bm_frame_count; f++) {
        mark_frame_used_unlocked(bm_start_frame + f);
    }

    /* Page 0 is permanently reserved */
    mark_frame_used_unlocked(0);

    spinlock_irqrestore(&pmm_lock, flags);

    serial_puts("[PMM] Physical Page Allocator initialized\n");
    serial_puts("  Total Frames: ");
    serial_put_hex(total_frames_count);
    serial_puts("\n  Free Frames:  ");
    serial_put_hex(free_frames_count);
    serial_puts("\n  Used Frames:  ");
    serial_put_hex(used_frames_count);
    serial_puts("\n");

    return 0;
}

uint64_t pmm_alloc_frame(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);

    if (free_frames_count == 0 || !pmm_bitmap) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAME_INVALID;
    }

    uint64_t bytes = (total_frames_count + 7) / 8;
    uint64_t start_byte = last_search_idx / 8;

    for (uint64_t b = 0; b < bytes; b++) {
        uint64_t curr_byte = (start_byte + b) % bytes;

        if (pmm_bitmap[curr_byte] != 0xFF) {
            for (uint8_t bit = 0; bit < 8; bit++) {
                uint64_t frame_idx = curr_byte * 8 + bit;
                if (frame_idx == 0 || frame_idx >= total_frames_count) {
                    continue;
                }

                if (!(pmm_bitmap[curr_byte] & (1U << bit))) {
                    mark_frame_used_unlocked(frame_idx);
                    last_search_idx = frame_idx + 1;
                    uint64_t addr = pmm_base_address + frame_idx * PAGE_SIZE;
                    spinlock_irqrestore(&pmm_lock, flags);
                    return addr;
                }
            }
        }
    }

    spinlock_irqrestore(&pmm_lock, flags);
    return PMM_FRAME_INVALID;
}

uint64_t pmm_alloc_frames(size_t count) {
    if (count == 0) {
        return PMM_FRAME_INVALID;
    }
    if (count == 1) {
        return pmm_alloc_frame();
    }

    uint64_t flags = spinlock_irqsave(&pmm_lock);

    if (!pmm_bitmap || free_frames_count < count) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAME_INVALID;
    }

    uint64_t consecutive = 0;
    uint64_t start_frame = 0;

    for (uint64_t idx = 1; idx < total_frames_count; idx++) {
        uint64_t byte = idx / 8;
        uint8_t bit = (uint8_t)(idx % 8);

        if (!(pmm_bitmap[byte] & (1U << bit))) {
            if (consecutive == 0) {
                start_frame = idx;
            }
            consecutive++;
            if (consecutive == count) {
                for (uint64_t i = 0; i < count; i++) {
                    mark_frame_used_unlocked(start_frame + i);
                }
                uint64_t addr = pmm_base_address + start_frame * PAGE_SIZE;
                spinlock_irqrestore(&pmm_lock, flags);
                return addr;
            }
        } else {
            consecutive = 0;
            /* If entire byte is 0xFF, skip remaining bits in this byte */
            if (bit == 0 && pmm_bitmap[byte] == 0xFF) {
                idx += 7;
            }
        }
    }

    spinlock_irqrestore(&pmm_lock, flags);
    return PMM_FRAME_INVALID;
}

void pmm_free_frame(uint64_t phys_addr) {
    if (phys_addr < pmm_base_address || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return;
    }
    uint64_t frame_idx = (phys_addr - pmm_base_address) / PAGE_SIZE;

    uint64_t flags = spinlock_irqsave(&pmm_lock);
    mark_frame_free_unlocked(frame_idx);
    spinlock_irqrestore(&pmm_lock, flags);
}

void pmm_free_frames(uint64_t phys_addr, size_t count) {
    if (phys_addr < pmm_base_address || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    for (size_t i = 0; i < count; i++) {
        uint64_t frame_idx = (phys_addr + (uint64_t)i * PAGE_SIZE - pmm_base_address) / PAGE_SIZE;
        mark_frame_free_unlocked(frame_idx);
    }
    spinlock_irqrestore(&pmm_lock, flags);
}

uint64_t pmm_get_free_frames(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t val = free_frames_count;
    spinlock_irqrestore(&pmm_lock, flags);
    return val;
}

uint64_t pmm_get_used_frames(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t val = used_frames_count;
    spinlock_irqrestore(&pmm_lock, flags);
    return val;
}

uint64_t pmm_get_total_frames(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t val = total_frames_count;
    spinlock_irqrestore(&pmm_lock, flags);
    return val;
}

bool pmm_is_frame_used(uint64_t phys_addr) {
    if (phys_addr < pmm_base_address) {
        return true;
    }
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t frame_idx = (phys_addr - pmm_base_address) / PAGE_SIZE;
    if (frame_idx >= total_frames_count || !pmm_bitmap) {
        spinlock_irqrestore(&pmm_lock, flags);
        return true;
    }
    uint64_t byte = frame_idx / 8;
    uint8_t bit = (uint8_t)(frame_idx % 8);
    bool is_used = (pmm_bitmap[byte] & (1U << bit)) != 0;
    spinlock_irqrestore(&pmm_lock, flags);
    return is_used;
}
