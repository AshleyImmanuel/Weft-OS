/* PM03 measurement study: bitmap footprint and allocator scan lengths for
   the physical page allocator. Complements the functional tests in
   test_pmm.c; every scenario runs against the real pmm.c scan code with
   host-only instrumentation. Bit counts are algorithm-exact and independent
   of the executing host; wall-clock timing is deliberately not reported
   (see docs/architecture/PMM_SCALABILITY_MEASUREMENT.md). */

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "zefite/mm/pmm.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }

#define MEAS_FRAMES 262144u              /* 1 GiB at 4 KiB pages */
#define MEAS_BITMAP_BYTES (MEAS_FRAMES / 8)
#define RANDOM_MAPS_PER_OCCUPANCY 200
#define SCAN_BOUND_SINGLE (MEAS_FRAMES + 16)
#define SCAN_BOUND_CONTIG (2 * MEAS_FRAMES + 16)

static uint8_t big_bitmap[MEAS_BITMAP_BYTES];

/* Deterministic PRNG, same discipline as the fuzz targets: fixed seed,
   reproducible measurements. */
static uint64_t rng_state;

static uint64_t rng_next(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

static uint32_t rng_below(uint32_t bound) {
    return (uint32_t)(rng_next() % bound);
}

/* pmm_init marks every frame used; scenarios open holes through the API so
   the free counter stays consistent with the bitmap. */
static void free_frame(uint64_t f) {
    assert(pmm_free_frame(f * PAGE_SIZE) == PMM_FREE_OK);
}

static void print_footprint_row(const char *label, uint64_t ram_bytes) {
    uint64_t frames = ram_bytes / PAGE_SIZE;
    uint64_t bitmap_bytes = (frames + 7) / 8;
    printf("  %-8s %10llu frames %8llu bytes  %.4f%% of RAM\n",
           label,
           (unsigned long long)frames,
           (unsigned long long)bitmap_bytes,
           100.0 * (double)bitmap_bytes / (double)ram_bytes);
}

static void test_footprint(void) {
    printf("[PMM footprint: bitmap_bytes = (highest_usable/4096 + 7) / 8]\n");
    print_footprint_row("64 MiB", 64ULL * 1024 * 1024);
    print_footprint_row("128 MiB", 128ULL * 1024 * 1024);
    print_footprint_row("512 MiB", 512ULL * 1024 * 1024);
    print_footprint_row("1 GiB", 1ULL * 1024 * 1024 * 1024);
    print_footprint_row("4 GiB", 4ULL * 1024 * 1024 * 1024);
    print_footprint_row("16 GiB", 16ULL * 1024 * 1024 * 1024);

    /* The getter must agree with the formula on a live 1 GiB-scale map. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    assert(pmm_get_total_frames() == MEAS_FRAMES);
    assert(pmm_get_bitmap_bytes() == MEAS_BITMAP_BYTES);
    printf("[PASS] pmm_footprint_formula\n");
}

static void test_single_frame_scan_shapes(void) {
    /* Dense: every frame free. The cursor sits on the first hole. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    for (uint64_t f = 1; f < MEAS_FRAMES; f++) {
        free_frame(f);
    }
    assert(pmm_alloc_frame() == PAGE_SIZE);
    assert(pmm_get_last_scan_bits() == 1);

    /* Stranded tail: only the last frame free. One full pass. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    free_frame(MEAS_FRAMES - 1);
    assert(pmm_alloc_frame() == (MEAS_FRAMES - 1) * PAGE_SIZE);
    uint64_t stranded = pmm_get_last_scan_bits();
    printf("  single-frame stranded-tail scan: %llu bits of %llu (%.1f%%)\n",
           (unsigned long long)stranded, (unsigned long long)MEAS_FRAMES,
           100.0 * (double)stranded / (double)MEAS_FRAMES);
    assert(stranded >= MEAS_FRAMES - 16 && stranded <= SCAN_BOUND_SINGLE);

    /* Sparse: one free frame every 64. The cursor walks one gap plus at
       most one byte-boundary visit. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    for (uint64_t f = 64; f < MEAS_FRAMES; f += 64) {
        free_frame(f);
    }
    assert(pmm_alloc_frame() == 64 * PAGE_SIZE);
    assert(pmm_get_last_scan_bits() <= 72);
    printf("[PASS] pmm_single_frame_scan_shapes\n");
}

static void test_contiguous_scan_shapes(void) {
    /* Alternating used/free: no two adjacent free frames exist, so a
       contiguous request of 8 must fail after nearly two passes. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    for (uint64_t f = 1; f < MEAS_FRAMES; f += 2) {
        free_frame(f);
    }
    assert(pmm_alloc_frames(8) == PMM_FRAME_INVALID);
    uint64_t alternating = pmm_get_last_scan_bits();
    printf("  contiguous(8) on alternating map, failure scan: %llu bits "
           "(two-pass bound %.1f%%)\n",
           (unsigned long long)alternating,
           100.0 * (double)alternating / (2.0 * (double)MEAS_FRAMES));
    assert(alternating <= SCAN_BOUND_CONTIG);

    /* A hole of exactly the requested size at the far end: nearly one full
       pass, and the 0xFF byte-skip fast path keeps it at byte granularity. */
    pmm_init(big_bitmap, MEAS_FRAMES);
    for (uint64_t f = MEAS_FRAMES - 8; f < MEAS_FRAMES; f++) {
        free_frame(f);
    }
    assert(pmm_alloc_frames(8) == (MEAS_FRAMES - 8) * PAGE_SIZE);
    uint64_t tail_hole = pmm_get_last_scan_bits();
    printf("  contiguous(8) exact-tail-hole scan: %llu bits of %llu\n",
           (unsigned long long)tail_hole, (unsigned long long)MEAS_FRAMES);
    assert(tail_hole >= MEAS_FRAMES - 32 && tail_hole <= MEAS_FRAMES + 16);
    printf("[PASS] pmm_contiguous_scan_shapes\n");
}

static void test_random_fragmentation(void) {
    struct {
        uint32_t used_pct;
        uint64_t max_single;
        uint64_t max_contig8;
        uint64_t contig8_ok;
    } stats[3] = { { 50, 0, 0, 0 }, { 75, 0, 0, 0 }, { 90, 0, 0, 0 } };

    for (size_t s = 0; s < 3; s++) {
        for (int m = 0; m < RANDOM_MAPS_PER_OCCUPANCY; m++) {
            pmm_init(big_bitmap, MEAS_FRAMES);
            for (uint64_t f = 1; f < MEAS_FRAMES; f++) {
                if (rng_below(100) >= stats[s].used_pct) {
                    free_frame(f);
                }
            }

            (void)pmm_alloc_frame();
            assert(pmm_get_last_scan_bits() <= SCAN_BOUND_SINGLE);
            if (pmm_get_last_scan_bits() > stats[s].max_single) {
                stats[s].max_single = pmm_get_last_scan_bits();
            }

            if (pmm_alloc_frames(8) != PMM_FRAME_INVALID) {
                stats[s].contig8_ok++;
            }
            assert(pmm_get_last_scan_bits() <= SCAN_BOUND_CONTIG);
            if (pmm_get_last_scan_bits() > stats[s].max_contig8) {
                stats[s].max_contig8 = pmm_get_last_scan_bits();
            }
        }
        printf("  occupancy %u%% used: worst single-frame scan %llu bits, "
               "worst contiguous(8) scan %llu bits, contiguous succeeded %d/%d\n",
               stats[s].used_pct,
               (unsigned long long)stats[s].max_single,
               (unsigned long long)stats[s].max_contig8,
               (int)stats[s].contig8_ok,
               RANDOM_MAPS_PER_OCCUPANCY);
    }
    printf("[PASS] pmm_random_fragmentation (%d maps per occupancy, fixed seed)\n",
           RANDOM_MAPS_PER_OCCUPANCY);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    rng_state = 0x5A45464954454631ULL; /* "ZEFITEF1" */

    test_footprint();
    test_single_frame_scan_shapes();
    test_contiguous_scan_shapes();
    test_random_fragmentation();

    printf("[PASS] test_pmm_measurement: footprint, scan shapes and "
           "fragmentation within the two-pass bound\n");
    return 0;
}
