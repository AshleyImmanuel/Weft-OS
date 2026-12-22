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
/* Set once the allocator has issued or accepted any base-relative address.
   Frame identity is fixed from that point; rebasing would silently
   reinterpret every outstanding frame (PM04). */
static bool pmm_identity_established = false;
static spinlock_t pmm_lock = SPINLOCK_INIT;

/* Frames owned by the allocator itself or permanently unavailable. They stay
   marked used in the allocation bitmap and are additionally listed here so a
   release attempt is rejected instead of silently returning them to the pool. */
#define PMM_MAX_RESERVATIONS 8
typedef struct pmm_reservation {
    uint64_t start_frame;
    uint64_t frame_count;
} pmm_reservation_t;
static pmm_reservation_t pmm_reservations[PMM_MAX_RESERVATIONS];
static uint32_t pmm_reservation_count = 0;

#if ZEFITE_HOST_TEST
/* Scan-length instrumentation for the PM03 measurement study: bit positions
   examined by the allocator scan currently in progress and by the last
   completed one. Host test builds only; production builds carry no counter. */
static uint64_t pmm_scan_bits_in_progress = 0;
static uint64_t pmm_last_scan_bits = 0;

uint64_t pmm_get_last_scan_bits(void) {
    return pmm_last_scan_bits;
}

static void pmm_scan_begin(void) {
    pmm_scan_bits_in_progress = 0;
}

static void pmm_scan_end(void) {
    pmm_last_scan_bits = pmm_scan_bits_in_progress;
}

static void pmm_scan_count(uint64_t bits) {
    pmm_scan_bits_in_progress += bits;
}
#else
static inline void pmm_scan_begin(void) { }
static inline void pmm_scan_end(void) { }
static inline void pmm_scan_count(uint64_t bits) { (void)bits; }
#endif

int pmm_set_base_address(uint64_t base) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    if (pmm_identity_established) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_BASE_ERR_ACTIVE;
    }
    if ((base & (PAGE_SIZE - 1)) != 0) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_BASE_ERR_UNALIGNED;
    }
    pmm_base_address = base;
    spinlock_irqrestore(&pmm_lock, flags);
    return 0;
}

uint64_t pmm_get_base_address(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t base = pmm_base_address;
    spinlock_irqrestore(&pmm_lock, flags);
    return base;
}

static int reserve_frame_range_unlocked(uint64_t start_frame, uint64_t frame_count) {
    if (pmm_reservation_count >= PMM_MAX_RESERVATIONS) {
        return -1;
    }
    pmm_reservations[pmm_reservation_count].start_frame = start_frame;
    pmm_reservations[pmm_reservation_count].frame_count = frame_count;
    pmm_reservation_count++;
    return 0;
}

#if defined(ZEFITE_HOST_TEST)
int pmm_reserve_frame_range_for_test(uint64_t start_frame, uint64_t frame_count) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    int rc = reserve_frame_range_unlocked(start_frame, frame_count);
    spinlock_irqrestore(&pmm_lock, flags);
    return rc;
}
#endif

static bool is_frame_reserved_unlocked(uint64_t frame_idx) {
    for (uint32_t i = 0; i < pmm_reservation_count; i++) {
        if (frame_idx >= pmm_reservations[i].start_frame &&
            frame_idx < pmm_reservations[i].start_frame + pmm_reservations[i].frame_count) {
            return true;
        }
    }
    return false;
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
    pmm_identity_established = false;
    pmm_reservation_count = 0;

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

    /* The bitmap backing and page 0 are permanent reservations: they stay out
       of allocation and any release attempt is rejected. */
    uint64_t bm_start_frame = bitmap_phys_addr / PAGE_SIZE;
    uint64_t bm_frame_count = (bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t f = 0; f < bm_frame_count; f++) {
        mark_frame_used_unlocked(bm_start_frame + f);
    }
    (void)reserve_frame_range_unlocked(bm_start_frame, bm_frame_count);
    mark_frame_used_unlocked(0);
    (void)reserve_frame_range_unlocked(0, 1);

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

/* Shared first-fit scan. Scanning resumes at last_search_idx instead of the
   bitmap start so repeated allocations do not rescan already-occupied low
   frames while holding the lock (PM03). */
static uint64_t alloc_frame_in_window_unlocked(uint64_t first_idx, uint64_t end_idx) {
    uint64_t scan_from = last_search_idx;
    if (scan_from >= total_frames_count) {
        scan_from = 1;
    }

    for (uint64_t pass = 0; pass < 2; pass++) {
        uint64_t begin = (pass == 0) ? scan_from : 1;
        uint64_t stop = (pass == 0) ? total_frames_count : scan_from;
        for (uint64_t idx = begin; idx < stop; idx++) {
            pmm_scan_count(1);
            if (idx < first_idx) {
                continue;
            }
            if (idx >= end_idx) {
                break;
            }
            uint64_t byte = idx / 8;
            uint8_t bit = (uint8_t)(idx % 8);

            if (pmm_bitmap[byte] == 0xFF) {
                idx = byte * 8 + 7;
                pmm_scan_count(7);
                continue;
            }
            if (!(pmm_bitmap[byte] & (1U << bit))) {
                mark_frame_used_unlocked(idx);
                last_search_idx = (idx + 1 >= total_frames_count) ? 1 : idx + 1;
                return pmm_base_address + idx * PAGE_SIZE;
            }
        }
    }
    return PMM_FRAME_INVALID;
}

uint64_t pmm_alloc_frame(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);

    if (free_frames_count == 0 || !pmm_bitmap) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAME_INVALID;
    }

    pmm_scan_begin();
    uint64_t addr = alloc_frame_in_window_unlocked(1, total_frames_count);
    pmm_scan_end();
    if (addr != PMM_FRAME_INVALID) {
        pmm_identity_established = true;
    }
    spinlock_irqrestore(&pmm_lock, flags);
    return addr;
}

uint64_t pmm_alloc_frame_below(uint64_t max_phys) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);

    if (free_frames_count == 0 || !pmm_bitmap || max_phys <= pmm_base_address) {
        spinlock_irqrestore(&pmm_lock, flags);
        return PMM_FRAME_INVALID;
    }

    uint64_t limit_frames = (max_phys - pmm_base_address) / PAGE_SIZE;
    if (limit_frames > total_frames_count) {
        limit_frames = total_frames_count;
    }

    pmm_scan_begin();
    uint64_t addr = alloc_frame_in_window_unlocked(1, limit_frames);
    pmm_scan_end();
    if (addr != PMM_FRAME_INVALID) {
        pmm_identity_established = true;
    }
    spinlock_irqrestore(&pmm_lock, flags);
    return addr;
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
    uint64_t scan_from = last_search_idx;
    if (scan_from >= total_frames_count) {
        scan_from = 1;
    }

    pmm_scan_begin();
    for (uint64_t pass = 0; pass < 2; pass++) {
        uint64_t begin = (pass == 0) ? scan_from : 1;
        uint64_t stop = total_frames_count;
        if (pass == 1) {
            /* Extend past scan_from by count - 1 so a run straddling the
               cursor is not split across passes. */
            uint64_t extra = (uint64_t)count - 1;
            if (scan_from <= total_frames_count - extra) {
                stop = scan_from + extra;
            }
        }
        consecutive = 0;
        start_frame = 0;

        for (uint64_t idx = begin; idx < stop; idx++) {
            pmm_scan_count(1);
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
                    last_search_idx = (start_frame + count >= total_frames_count)
                                          ? 1
                                          : start_frame + count;
                    pmm_identity_established = true;
                    uint64_t addr = pmm_base_address + start_frame * PAGE_SIZE;
                    pmm_scan_end();
                    spinlock_irqrestore(&pmm_lock, flags);
                    return addr;
                }
            } else {
                consecutive = 0;
                /* If entire byte is 0xFF, skip remaining bits in this byte */
                if (bit == 0 && pmm_bitmap[byte] == 0xFF) {
                    idx += 7;
                    pmm_scan_count(7);
                }
            }
        }
    }

    pmm_scan_end();
    spinlock_irqrestore(&pmm_lock, flags);
    return PMM_FRAME_INVALID;
}

static int validate_release_unlocked(uint64_t frame_idx) {
    if (frame_idx == 0 || frame_idx >= total_frames_count) {
        return PMM_FREE_ERR_RANGE;
    }
    if (is_frame_reserved_unlocked(frame_idx)) {
        return PMM_FREE_ERR_RESERVED;
    }
    uint64_t byte = frame_idx / 8;
    uint8_t bit = (uint8_t)(frame_idx % 8);
    if (!(pmm_bitmap[byte] & (1U << bit))) {
        return PMM_FREE_ERR_STATE;
    }
    return PMM_FREE_OK;
}

int pmm_free_frame(uint64_t phys_addr) {
    if (phys_addr < pmm_base_address || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return PMM_FREE_ERR_RANGE;
    }
    uint64_t frame_idx = (phys_addr - pmm_base_address) / PAGE_SIZE;

    uint64_t flags = spinlock_irqsave(&pmm_lock);
    int rc = validate_release_unlocked(frame_idx);
    if (rc == PMM_FREE_OK) {
        mark_frame_free_unlocked(frame_idx);
        pmm_identity_established = true;
    }
    spinlock_irqrestore(&pmm_lock, flags);
    return rc;
}

int pmm_free_frames(uint64_t phys_addr, size_t count) {
    if (count == 0) {
        return PMM_FREE_OK;
    }
    if (phys_addr < pmm_base_address || (phys_addr & (PAGE_SIZE - 1)) != 0) {
        return PMM_FREE_ERR_RANGE;
    }
    if (count > (SIZE_MAX / PAGE_SIZE) ||
        phys_addr - pmm_base_address > UINT64_MAX - (uint64_t)(count - 1) * PAGE_SIZE) {
        return PMM_FREE_ERR_RANGE;
    }

    uint64_t flags = spinlock_irqsave(&pmm_lock);

    /* Validate the complete range before mutating anything so a rejected
       release leaves accounting and reservation state untouched. */
    for (size_t i = 0; i < count; i++) {
        uint64_t frame_idx = (phys_addr - pmm_base_address) / PAGE_SIZE + i;
        int rc = validate_release_unlocked(frame_idx);
        if (rc != PMM_FREE_OK) {
            spinlock_irqrestore(&pmm_lock, flags);
            return rc;
        }
    }
    for (size_t i = 0; i < count; i++) {
        mark_frame_free_unlocked((phys_addr - pmm_base_address) / PAGE_SIZE + i);
    }
    pmm_identity_established = true;

    spinlock_irqrestore(&pmm_lock, flags);
    return PMM_FREE_OK;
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

uint64_t pmm_get_bitmap_base(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t base = (uint64_t)(uintptr_t)pmm_bitmap;
    spinlock_irqrestore(&pmm_lock, flags);
    return base;
}

uint64_t pmm_get_bitmap_bytes(void) {
    uint64_t flags = spinlock_irqsave(&pmm_lock);
    uint64_t bytes = (total_frames_count + 7) / 8;
    spinlock_irqrestore(&pmm_lock, flags);
    return bytes;
}
