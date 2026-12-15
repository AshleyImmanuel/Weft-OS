/* HP03 focused regression: measure live bytes, largest free extent and
   scan latency on controlled workloads against the production heap, and
   verify accounting across expansion and coalescing churn. Timing values
   are host-arena evidence only; they do not measure bare-metal behavior. */

/* POSIX declarations (clock_gettime, CLOCK_MONOTONIC) are hidden by glibc
   under -std=c17 strict ANSI unless requested before the first include. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 199309L
#endif

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
/* Minimal QPC bindings: including windows.h here would collide with the
   kernel's types.h (handle_t via the RPC headers). LARGE_INTEGER is ABI
   identical to long long. */
__attribute__((dllimport)) int __stdcall QueryPerformanceCounter(long long *count);
__attribute__((dllimport)) int __stdcall QueryPerformanceFrequency(long long *freq);
static double bench_now_ms(void) {
    long long count = 0;
    long long freq = 0;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&freq);
    return (double)count * 1000.0 / (double)freq;
}
#else
#include <time.h>
static double bench_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1.0e6;
}
#endif

#include "zefite/mm/heap.h"

/* Serial stubs for host execution of the production heap. */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}

#define BENCH_ARENA_BYTES (4u * 1024u * 1024u)
#define BENCH_EXPAND_BYTES (1u * 1024u * 1024u)
#define SAMPLE_EVERY 500

static uint8_t bench_arena[BENCH_ARENA_BYTES] __attribute__((aligned(16)));
/* Host-heap backing for the discontiguous expansion arena. Accepted arenas
   stay registered with the kernel heap for its lifetime, so this buffer is
   allocated once and never released. */
static void *bench_expand_buf = NULL;

/* Fixed-seed xorshift64* keeps every workload reproducible. */
static uint64_t bench_rng_state = 0x9E3779B97F4A7C15ULL;
static uint64_t bench_rng_next(void) {
    uint64_t x = bench_rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    bench_rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

/* Per-sample measurement row. */
typedef struct bench_row {
    const char *workload;
    size_t ops;
    double mean_ms;
    double max_ms;
    size_t live_bytes;
    size_t used_bytes;
    size_t free_bytes;
    size_t largest_free;
    size_t blocks;
} bench_row_t;

#define MAX_ROWS 64
static bench_row_t bench_rows[MAX_ROWS];
static size_t bench_row_count = 0;

static void bench_record(const char *workload, size_t ops, double sum_ms,
                         double max_ms, size_t live_bytes) {
    assert(bench_row_count < MAX_ROWS);
    bench_row_t *row = &bench_rows[bench_row_count++];
    row->workload = workload;
    row->ops = ops;
    row->mean_ms = (ops > 0) ? sum_ms / (double)ops : 0.0;
    row->max_ms = max_ms;
    row->live_bytes = live_bytes;
    row->used_bytes = kmalloc_get_used_bytes();
    row->free_bytes = kmalloc_get_free_bytes();
    row->largest_free = kmalloc_get_largest_free_bytes();
    row->blocks = kmalloc_get_block_count();
}

/* Accounting invariants (HP03 regression check):
   I1: total == used + free (byte conservation, exact at every sample).
   I2: used >= live_aligned_payload + blocks * H while allocations are live;
       used may exceed the sum because an unsplittable remainder stays
       charged to the allocation (internal fragmentation).
   I3: 0 < largest_free <= free_bytes whenever free_bytes > 0.
   Drain checkpoints (live == 0) are exact: used == blocks * H with H
   constant across all checkpoints (H = per-block list overhead, never
   hardcoded by the harness). */
static size_t bench_header_bytes = 0;

static size_t bench_aligned(size_t n) {
    return (n + HEAP_ALIGNMENT - 1) & ~(size_t)(HEAP_ALIGNMENT - 1);
}

static void bench_check_invariants(const char *workload, size_t live_bytes) {
    size_t total = kmalloc_get_total_bytes();
    size_t used = kmalloc_get_used_bytes();
    size_t free_b = kmalloc_get_free_bytes();
    size_t largest = kmalloc_get_largest_free_bytes();
    size_t blocks = kmalloc_get_block_count();

    if (total != used + free_b) {
        printf("I1 BROKEN in %s: total=%zu used=%zu free=%zu\n",
               workload, total, used, free_b);
        assert(total == used + free_b);
    }
    if (free_b > 0) {
        if (!(largest > 0 && largest <= free_b)) {
            printf("I3 BROKEN in %s: largest=%zu free=%zu\n",
                   workload, largest, free_b);
            assert(largest > 0 && largest <= free_b);
        }
    } else {
        assert(largest == 0);
    }

    if (live_bytes == 0) {
        /* Drain checkpoint: exact header accounting, H constant. */
        if (bench_header_bytes == 0) {
            assert(used % blocks == 0);
            bench_header_bytes = used / blocks;
        } else {
            if (used != blocks * bench_header_bytes) {
                printf("DRAIN INVARIANT BROKEN in %s: used=%zu blocks=%zu "
                       "expected=%zu\n",
                       workload, used, blocks,
                       blocks * bench_header_bytes);
                assert(used == blocks * bench_header_bytes);
            }
        }
    } else if (bench_header_bytes > 0) {
        if (used < live_bytes + blocks * bench_header_bytes) {
            printf("I2 BROKEN in %s: used=%zu live=%zu blocks=%zu H=%zu\n",
                   workload, used, live_bytes, blocks, bench_header_bytes);
            assert(used >= live_bytes + blocks * bench_header_bytes);
        }
    }
    (void)workload;
}

static void bench_print_rows(void) {
    printf("\n  %-22s %6s %10s %10s %9s %9s %9s %9s %7s\n",
           "workload", "ops", "mean_ms", "max_ms", "live", "used", "free",
           "largest", "blocks");
    for (size_t i = 0; i < bench_row_count; i++) {
        bench_row_t *r = &bench_rows[i];
        printf("  %-22s %6zu %10.4f %10.4f %9zu %9zu %9zu %9zu %7zu\n",
               r->workload, r->ops, r->mean_ms, r->max_ms, r->live_bytes,
               r->used_bytes, r->free_bytes, r->largest_free, r->blocks);
    }
}

/* Slot tables: occupied entries stay packed at [0, live_count); a free
   swaps in the last occupied slot. */
typedef struct bench_slots {
    void *ptr[2048];
    size_t size[2048];
    size_t count;
    size_t live_bytes;
} bench_slots_t;

static void bench_slot_add(bench_slots_t *s, void *ptr, size_t size) {
    assert(s->count < 2048);
    s->ptr[s->count] = ptr;
    s->size[s->count] = size;
    s->count++;
    s->live_bytes += bench_aligned(size);
}

static void bench_slot_remove(bench_slots_t *s, size_t idx) {
    assert(idx < s->count);
    s->live_bytes -= bench_aligned(s->size[idx]);
    s->count--;
    s->ptr[idx] = s->ptr[s->count];
    s->size[idx] = s->size[s->count];
}

/* Churn: fill to capacity, then each op frees one random live slot and
   allocates a fresh block of the workload's size. */
static void bench_churn(const char *workload, size_t total_ops,
                        size_t slot_cap, size_t (*next_size)(void)) {
    static bench_slots_t slots;
    memset(&slots, 0, sizeof(slots));

    double sum_ms = 0.0;
    double max_ms = 0.0;
    size_t segment_ops = 0;
    double segment_sum = 0.0;
    double segment_max = 0.0;

    for (size_t op = 0; op < total_ops; op++) {
        if (slots.count >= slot_cap) {
            size_t victim = bench_rng_next() % slots.count;
            void *ptr = slots.ptr[victim];
            double t0 = bench_now_ms();
            kfree(ptr);
            double dt = bench_now_ms() - t0;
            bench_slot_remove(&slots, victim);
            sum_ms += dt;
            segment_sum += dt;
            if (dt > max_ms) {
                max_ms = dt;
            }
            if (dt > segment_max) {
                segment_max = dt;
            }
        }

        size_t size = next_size();
        double t0 = bench_now_ms();
        void *ptr = kmalloc(size);
        double dt = bench_now_ms() - t0;
        assert(ptr != NULL);
        memset(ptr, (int)(op & 0xFF), size);
        bench_slot_add(&slots, ptr, size);

        sum_ms += dt;
        segment_sum += dt;
        if (dt > max_ms) {
            max_ms = dt;
        }
        if (dt > segment_max) {
            segment_max = dt;
        }

        segment_ops++;
        if (segment_ops == SAMPLE_EVERY) {
            bench_check_invariants(workload, slots.live_bytes);
            bench_record(workload, segment_ops, segment_sum, segment_max,
                         slots.live_bytes);
            segment_ops = 0;
            segment_sum = 0.0;
            segment_max = 0.0;
        }
    }

    /* Drain: every live block freed; keep invariants under observation. */
    while (slots.count > 0) {
        size_t victim = bench_rng_next() % slots.count;
        void *ptr = slots.ptr[victim];
        bench_slot_remove(&slots, victim);
        kfree(ptr);
    }
    bench_check_invariants(workload, 0);
    bench_record(workload, 0, 0.0, 0.0, 0);
}

static size_t bench_size_uniform(void) {
    return 64;
}

static size_t bench_size_mixed(void) {
    return (size_t)16 << (bench_rng_next() % 9);
}

/* Fill the single arena to exhaustion, drain it, verify full coalescing;
   then register a discontiguous arena, fill both, drain, and verify that
   arenas stay separate (HP01): no cross-arena merge, largest free extent
   is the maximum arena payload, not the sum. */
static void bench_fill_drain_and_expand(void) {
    static void *fill_ptrs[40000];
    size_t fill_count = 0;
    size_t fill_live = 0;

    double sum_ms = 0.0;
    double max_ms = 0.0;

    size_t arena_free_before = kmalloc_get_free_bytes();
    for (;;) {
        double t0 = bench_now_ms();
        void *ptr = kmalloc(128);
        double dt = bench_now_ms() - t0;
        if (!ptr) {
            break;
        }
        sum_ms += dt;
        if (dt > max_ms) {
            max_ms = dt;
        }
        assert(fill_count < 40000);
        fill_ptrs[fill_count++] = ptr;
        fill_live += bench_aligned(128);
    }
    assert(fill_count > 10000);
    printf("  fill-drain: peak %zu x 128B blocks, largest_free=%zu\n",
           fill_count, kmalloc_get_largest_free_bytes());
    bench_check_invariants("fill", fill_live);
    bench_record("fill/128B", 0, 0.0, 0.0, fill_live);

    for (size_t i = fill_count; i > 0; i--) {
        double t0 = bench_now_ms();
        kfree(fill_ptrs[i - 1]);
        double dt = bench_now_ms() - t0;
        fill_live -= bench_aligned(128);
        sum_ms += dt;
        if (dt > max_ms) {
            max_ms = dt;
        }
    }
    fill_count = 0;
    bench_check_invariants("drain", 0);
    /* Full coalescing restores the arena to a single free block. */
    assert(kmalloc_get_block_count() == 1);
    assert(kmalloc_get_largest_free_bytes() == arena_free_before);
    printf("  fill-drain: single arena re-coalesced to 1 block, "
           "largest_free restored to %zu\n", arena_free_before);

    /* Discontiguous expansion: the expand buffer comes from the host heap so
       it cannot sit adjacent to the static arena (two .bss arrays would be
       merged legitimately by HP01's physical-adjacency rule). Accepted
       arenas stay registered for the heap's lifetime and there is no
       unregister API, so the buffer must never be released. */
    if (!bench_expand_buf) {
        bench_expand_buf = malloc(BENCH_EXPAND_BYTES);
        assert(bench_expand_buf != NULL);
        assert(((uintptr_t)bench_expand_buf & (HEAP_ALIGNMENT - 1)) == 0);
        assert(kmalloc_expand(bench_expand_buf, BENCH_EXPAND_BYTES) == 0);
    }
    size_t both_free = kmalloc_get_free_bytes();
    for (;;) {
        void *ptr = kmalloc(128);
        if (!ptr) {
            break;
        }
        assert(fill_count < 40000);
        fill_ptrs[fill_count++] = ptr;
        fill_live += bench_aligned(128);
    }
    bench_check_invariants("fill-expanded", fill_live);
    bench_record("fill-expanded", 0, 0.0, 0.0, fill_live);

    for (size_t i = fill_count; i > 0; i--) {
        kfree(fill_ptrs[i - 1]);
        fill_live -= bench_aligned(128);
    }
    fill_count = 0;
    bench_check_invariants("drain-expanded", 0);
    assert(kmalloc_get_block_count() == 2);
    assert(kmalloc_get_free_bytes() == both_free);
    printf("  expand-drain: 2 arenas stay separate (no cross-arena merge), "
           "largest_free=%zu <= free=%zu\n",
           kmalloc_get_largest_free_bytes(), kmalloc_get_free_bytes());
    bench_record("drain-expanded", 0, 0.0, 0.0, 0);

    (void)sum_ms;
    (void)max_ms;
}

/* Worst-case first-fit scan: interleaved 64B holes force a full-list scan
   for a 4KiB request that cannot succeed, contrasted with a 64B request
   served from the first hole. */
static void bench_scan_latency(void) {
    /* Fill both arenas to exhaustion so no large extent remains, then free
       every other block: maximum hole count, no contiguous 4KiB anywhere. */
    static void *fill[40000];
    size_t n = 0;
    for (;;) {
        void *p = kmalloc(128);
        if (!p) {
            break;
        }
        assert(n < 40000);
        fill[n++] = p;
    }
    size_t nodes_after_fill = kmalloc_get_block_count();
    for (size_t i = 0; i < n; i += 2) {
        kfree(fill[i]);
    }
    /* Live blocks stay in the block list and interleaved live neighbors
       prevent coalescing between holes; the node count may only drop where
       an arena's last filled block bordered that arena's tail remainder
       (at most one merge per arena). */
    size_t list_nodes = kmalloc_get_block_count();
    assert(list_nodes <= nodes_after_fill);
    assert(list_nodes + 2 >= nodes_after_fill);

    double t0 = bench_now_ms();
    void *doomed = kmalloc(4096);
    double long_scan_ms = bench_now_ms() - t0;
    assert(doomed == NULL);

    t0 = bench_now_ms();
    void *short_alloc = kmalloc(128);
    double short_scan_ms = bench_now_ms() - t0;
    assert(short_alloc != NULL);

    printf("  scan-tail: %zu-node list, failing 4096B scan %.4f ms vs "
           "128B first-fit hit %.4f ms (%.0fx)\n",
           list_nodes, long_scan_ms, short_scan_ms,
           long_scan_ms / (short_scan_ms > 0 ? short_scan_ms : 1e-9));

    /* Drain: freeing the surviving blocks chain-merges the hole pattern
       back into one free block per arena. */
    kfree(short_alloc);
    for (size_t i = 1; i < n; i += 2) {
        kfree(fill[i]);
    }
    bench_check_invariants("scan-tail", 0);
    assert(kmalloc_get_block_count() == 2);
    bench_record("scan-tail", 0, 0.0, 0.0, 0);
}

static void bench_baseline(void) {
    size_t total = kmalloc_get_total_bytes();
    assert(total == BENCH_ARENA_BYTES);
    assert(kmalloc_get_used_bytes() + kmalloc_get_free_bytes() == total);
    assert(kmalloc_get_block_count() == 1);

    void *p = kmalloc(1);
    assert(p != NULL);
    assert(((uintptr_t)p & (HEAP_ALIGNMENT - 1)) == 0);
    bench_check_invariants("baseline", bench_aligned(1));
    kfree(p);
    bench_check_invariants("baseline-drained", 0);

    /* A single fully-coalesced free block: free_bytes counts only its
       payload (its header is charged to used), so largest == free. */
    assert(kmalloc_get_block_count() == 1);
    assert(kmalloc_get_largest_free_bytes() == kmalloc_get_free_bytes());
    printf("  baseline: total=%zu used=%zu free=%zu largest=%zu blocks=%zu "
           "per-block-overhead=%zu\n",
           total, kmalloc_get_used_bytes(), kmalloc_get_free_bytes(),
           kmalloc_get_largest_free_bytes(), kmalloc_get_block_count(),
           bench_header_bytes);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("Running Zefite OS Heap Bench (HP03): production heap.c, "
           "fixed-seed workloads\n");
    assert(kmalloc_init(bench_arena, BENCH_ARENA_BYTES) == 0);
    bench_baseline();

    bench_churn("uniform-64B", 4000, 512, bench_size_uniform);
    bench_churn("mixed-16B..4KiB", 4000, 1024, bench_size_mixed);
    bench_fill_drain_and_expand();
    bench_scan_latency();

    bench_print_rows();
    printf("[PASS] heap bench: accounting invariants held across all "
           "workloads\n");
    return 0;
}
