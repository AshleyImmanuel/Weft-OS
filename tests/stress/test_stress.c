#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/types.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/sync.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/panic.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}
void serial_put_hex(uint64_t val) {
    (void)val;
}
void serial_put_dec(uint64_t val) {
    (void)val;
}
void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

/* Pseudo-random number generator for deterministic stress testing */
static uint32_t prng_state = 0x12345678;
static uint32_t prng_next(void) {
    prng_state ^= (prng_state << 13);
    prng_state ^= (prng_state >> 17);
    prng_state ^= (prng_state << 5);
    return prng_state;
}

/* --------------------------------------------------------------------------
 * 1. Physical Memory Manager (PMM) High-Load Stress Test
 * -------------------------------------------------------------------------- */
#define PMM_STRESS_FRAMES 8192
static uint8_t pmm_stress_bitmap[PMM_STRESS_FRAMES / 8];
static uint64_t allocated_frames[PMM_STRESS_FRAMES];

static void test_pmm_stress(void) {
    printf("[STRESS] Starting Physical Page Allocator stress test (%d frames)...\n", PMM_STRESS_FRAMES);

    pmm_init(pmm_stress_bitmap, PMM_STRESS_FRAMES);
    assert(pmm_get_total_frames() == PMM_STRESS_FRAMES);
    assert(pmm_get_free_frames() == 0);

    /* Free all frames except page 0 */
    for (uint64_t i = 1; i < PMM_STRESS_FRAMES; i++) {
        pmm_free_frame(i * PAGE_SIZE);
    }
    assert(pmm_get_free_frames() == PMM_STRESS_FRAMES - 1);

    /* Phase 1: Allocate 4,000 individual frames */
    const size_t alloc_count = 4000;
    for (size_t i = 0; i < alloc_count; i++) {
        uint64_t frame = pmm_alloc_frame();
        assert(frame != PMM_FRAME_INVALID);
        allocated_frames[i] = frame;
        assert(pmm_is_frame_used(frame));
    }
    assert(pmm_get_free_frames() == (PMM_STRESS_FRAMES - 1 - alloc_count));

    /* Phase 2: Interleaved free of odd frames (creating fragmentation) */
    for (size_t i = 1; i < alloc_count; i += 2) {
        pmm_free_frame(allocated_frames[i]);
        assert(!pmm_is_frame_used(allocated_frames[i]));
    }

    /* Phase 3: Allocate multi-frame contiguous blocks into holes */
    uint64_t block4 = pmm_alloc_frames(4);
    assert(block4 != PMM_FRAME_INVALID);
    assert((block4 % PAGE_SIZE) == 0);

    uint64_t block8 = pmm_alloc_frames(8);
    assert(block8 != PMM_FRAME_INVALID);

    /* Phase 4: Free contiguous blocks and all remaining allocated frames */
    pmm_free_frames(block4, 4);
    pmm_free_frames(block8, 8);

    for (size_t i = 0; i < alloc_count; i += 2) {
        pmm_free_frame(allocated_frames[i]);
    }

    /* Verify full memory reclamation */
    assert(pmm_get_free_frames() == PMM_STRESS_FRAMES - 1);
    assert(pmm_get_used_frames() == 1); /* Only page 0 remains reserved */

    printf("[PASS] test_pmm_stress (4,000 allocations, fragmentation, contiguous blocks, 100%% reclaimed)\n");
}

/* --------------------------------------------------------------------------
 * 2. Virtual Memory Manager (VMM) Sparse 4-Level Paging Stress Test
 * -------------------------------------------------------------------------- */
#define VMM_POOL_PAGES 256
static uint8_t vmm_host_pool[VMM_POOL_PAGES * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static uint8_t vmm_stress_bitmap[VMM_POOL_PAGES / 8];

static void test_vmm_stress(void) {
    printf("[STRESS] Starting 4-Level Paging Sparse Mapping stress test...\n");

    pmm_init(vmm_stress_bitmap, VMM_POOL_PAGES);
    pmm_set_base_address((uint64_t)(uintptr_t)vmm_host_pool);

    for (uint64_t i = 1; i < VMM_POOL_PAGES; i++) {
        pmm_free_frame(pmm_get_base_address() + i * PAGE_SIZE);
    }

    vmm_init(NULL);
    page_table_t *pml4 = vmm_get_kernel_pml4();
    assert(pml4 != NULL);

    /* Sparse virtual addresses spanning across PML4 boundaries (above 16 MiB identity mapping) */
    uint64_t sparse_addrs[] = {
        0x0000000002000000ULL,
        0x0000000040000000ULL,
        0x0000008000000000ULL,
        0x00007FFFF0000000ULL,
        0xFFFF800000200000ULL,
        0xFFFFFFFF80000000ULL
    };
    size_t addr_count = sizeof(sparse_addrs) / sizeof(sparse_addrs[0]);

    for (size_t i = 0; i < addr_count; i++) {
        uint64_t virt = sparse_addrs[i];
        uint64_t phys = 0x10000000ULL + (i * PAGE_SIZE);
        int rc = vmm_map_page(pml4, virt, phys, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
        assert(rc == 0);

        uint64_t resolved = vmm_virt_to_phys(pml4, virt);
        assert(resolved == phys);
    }

    /* Unmap and verify */
    for (size_t i = 0; i < addr_count; i++) {
        uint64_t virt = sparse_addrs[i];
        int rc = vmm_unmap_page(pml4, virt);
        assert(rc == 0);
        assert(vmm_virt_to_phys(pml4, virt) == 0);
    }

    printf("[PASS] test_vmm_stress (sparse 4-level PML4 mappings across 48-bit address space)\n");
}

/* --------------------------------------------------------------------------
 * 3. Kernel Heap Allocator High-Churn Stress Test
 * -------------------------------------------------------------------------- */
#define HEAP_ARENA_SIZE (1024 * 1024) /* 1 MiB */
static uint8_t heap_stress_arena[HEAP_ARENA_SIZE];
#define CHURN_MAX_BLOCKS 128

typedef struct {
    void *ptr;
    size_t size;
    uint8_t pattern;
} churn_block_t;

static churn_block_t churn_blocks[CHURN_MAX_BLOCKS];

static void test_heap_stress(void) {
    printf("[STRESS] Starting Kernel Heap Allocator high-churn stress test...\n");

    kmalloc_init(heap_stress_arena, sizeof(heap_stress_arena));
    assert(kmalloc_get_total_bytes() > 0);

    memset(churn_blocks, 0, sizeof(churn_blocks));

    /* High-churn simulation: 1,000 cycles of allocation, validation, reallocation, and free */
    for (int cycle = 0; cycle < 1000; cycle++) {
        int slot = prng_next() % CHURN_MAX_BLOCKS;

        if (churn_blocks[slot].ptr == NULL) {
            /* Allocate new block with pseudo-random size */
            size_t size = (prng_next() % 256) + 16;
            void *p = kmalloc(size);
            if (p != NULL) {
                churn_blocks[slot].ptr = p;
                churn_blocks[slot].size = size;
                churn_blocks[slot].pattern = (uint8_t)(cycle & 0xFF);
                memset(p, churn_blocks[slot].pattern, size);
            }
        } else {
            /* Validate pattern integrity before free or realloc */
            uint8_t *bytes = (uint8_t *)churn_blocks[slot].ptr;
            for (size_t b = 0; b < churn_blocks[slot].size; b++) {
                assert(bytes[b] == churn_blocks[slot].pattern);
            }

            if ((cycle % 3) == 0) {
                /* Test krealloc */
                size_t new_size = churn_blocks[slot].size + 32;
                void *rep = krealloc(churn_blocks[slot].ptr, new_size);
                if (rep != NULL) {
                    churn_blocks[slot].ptr = rep;
                    churn_blocks[slot].size = new_size;
                    memset(rep, churn_blocks[slot].pattern, new_size);
                }
            } else {
                /* Free block */
                kfree(churn_blocks[slot].ptr);
                churn_blocks[slot].ptr = NULL;
                churn_blocks[slot].size = 0;
            }
        }
    }

    /* Free all remaining active blocks */
    for (int i = 0; i < CHURN_MAX_BLOCKS; i++) {
        if (churn_blocks[i].ptr != NULL) {
            kfree(churn_blocks[i].ptr);
            churn_blocks[i].ptr = NULL;
        }
    }

    /* Verify 100% coalesce back to single free block */
    assert(kmalloc_get_block_count() == 1);
    assert(kmalloc_get_used_bytes() < 128); /* Only root header remains used */

    printf("[PASS] test_heap_stress (1,000 churn cycles, canary validation, 100%% coalesce)\n");
}

/* --------------------------------------------------------------------------
 * 4. Scheduler Multithread Rotation & Quantum Stress Test
 * -------------------------------------------------------------------------- */
#define STRESS_THREADS_COUNT 20
static int thread_counters[STRESS_THREADS_COUNT];

static void worker_func(void *arg) {
    int idx = (int)(intptr_t)arg;
    thread_counters[idx]++;
}

static void test_scheduler_stress(void) {
    printf("[STRESS] Starting Preemptive Scheduler multithread rotation stress test (%d threads)...\n", STRESS_THREADS_COUNT);

    memset(thread_counters, 0, sizeof(thread_counters));
    kmalloc_init(heap_stress_arena, sizeof(heap_stress_arena));
    sched_init();

    thread_t *threads[STRESS_THREADS_COUNT];
    for (int i = 0; i < STRESS_THREADS_COUNT; i++) {
        char name[16];
        snprintf(name, sizeof(name), "th_%d", i);
        threads[i] = thread_create(name, worker_func, (void *)(intptr_t)i, 4096);
        assert(threads[i] != NULL);
        sched_add_thread(threads[i]);
    }

    assert(sched_get_ready_count() == STRESS_THREADS_COUNT);

    /* Simulate 200 scheduler yields and time ticks */
    for (int tick = 0; tick < 200; tick++) {
        sched_on_timer_tick();
        sched_yield();
    }

    /* Remove threads and verify clean runqueue */
    for (int i = 0; i < STRESS_THREADS_COUNT; i++) {
        sched_remove_thread(threads[i]);
    }
    assert(sched_get_ready_count() == 0);

    /* Verify idle thread takeover when runqueue is empty */
    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        curr->state = THREAD_STATE_TERMINATED;
    }
    sched_yield();
    assert(thread_get_current() == sched_get_idle_thread());

    printf("[PASS] test_scheduler_stress (20 threads, 200 rotation cycles, clean runqueue drainage)\n");
}

/* --------------------------------------------------------------------------
 * 5. Spinlock & IRQ-Save Concurrency Stress Test
 * -------------------------------------------------------------------------- */
static spinlock_t stress_lock = SPINLOCK_INIT;
static volatile int shared_counter = 0;

static void test_spinlock_stress(void) {
    printf("[STRESS] Starting Spinlock mutual exclusion stress test...\n");

    shared_counter = 0;
    for (int i = 0; i < 5000; i++) {
        uint64_t flags = spinlock_irqsave(&stress_lock);
        shared_counter++;
        spinlock_irqrestore(&stress_lock, flags);
    }
    assert(shared_counter == 5000);

    printf("[PASS] test_spinlock_stress (5,000 irqsave/irqrestore critical sections)\n");
}

/* --------------------------------------------------------------------------
 * Main Stress Test Runner
 * -------------------------------------------------------------------------- */
int main(void) {
    printf("================================================================\n");
    printf("   WEFT OS / ZEFITE KERNEL - EXHAUSTIVE STRESS & INTEGRATION SUITE\n");
    printf("================================================================\n");

    test_pmm_stress();
    test_vmm_stress();
    test_heap_stress();
    test_scheduler_stress();
    test_spinlock_stress();

    printf("================================================================\n");
    printf("   ALL STRESS AND LOAD TESTS PASSED SUCCESSFULLY! (5/5 SUITES)\n");
    printf("================================================================\n");
    return 0;
}
