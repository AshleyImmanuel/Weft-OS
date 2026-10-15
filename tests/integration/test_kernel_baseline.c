#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/kstring.h"
#include "zefite/bootinfo.h"
#include "zefite/mm/mmap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/sync.h"
#include "zefite/timer.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/panic.h"

/* Serial stubs for host test execution */
static char serial_log[8192];
static size_t serial_log_idx = 0;

void serial_puts(const char *str) {
    if (!str) return;
    while (*str && serial_log_idx < sizeof(serial_log) - 1) {
        serial_log[serial_log_idx++] = *str++;
    }
    serial_log[serial_log_idx] = '\0';
}

void serial_put_hex(uint64_t val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%llX", (unsigned long long)val);
    serial_puts(buf);
}

void serial_put_dec(uint64_t val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%llu", (unsigned long long)val);
    serial_puts(buf);
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static uint8_t host_phys_pool[256 * 4096] __attribute__((aligned(4096)));
static uint8_t host_heap_pool[128 * 1024] __attribute__((aligned(16)));

static int integration_worker_counter = 0;
static void integration_worker(void *arg) {
    int *c = (int *)arg;
    if (c) {
        (*c)++;
    }
    integration_worker_counter++;
}

static void test_kernel_baseline_complete_lifecycle(void) {
    printf("[STAGE 1] Testing Bootinfo and Memory Map Parsing...\n");

    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.memory_map_count = 2;

    /* Entry 0: 0x0 - 0x100000 Reserved */
    info.memory_map[0].base = 0x0;
    info.memory_map[0].length = 0x100000;
    info.memory_map[0].type = ZEFITE_MEM_RESERVED;

    /* Entry 1: 0x100000 - 0x2000000 Usable RAM (31 MiB) */
    info.memory_map[1].base = 0x100000;
    info.memory_map[1].length = 0x1F00000;
    info.memory_map[1].type = ZEFITE_MEM_USABLE;

    assert(bootinfo_validate(&info) == BOOTINFO_OK);
    assert(bootinfo_get_usable_memory(&info) == 0x1F00000);

    /* Parse into sanitized kernel memory map */
    uint64_t kstart = 0x100000;
    uint64_t kend = 0x200000;
    int mmap_rc = mmap_parse(&info, kstart, kend);
    assert(mmap_rc == MMAP_OK);
    const mmap_summary_t *sum = mmap_get_summary();
    assert(sum != NULL && sum->usable_memory_bytes > 0);

    printf("[STAGE 2] Testing Physical Page Allocator (PMM)...\n");
    static uint8_t host_pmm_bitmap[32]; /* 256 frames = 1 MiB */
    pmm_init(host_pmm_bitmap, 256);
    pmm_set_base_address((uint64_t)host_phys_pool);
    assert(pmm_get_total_frames() == 256);

    /* Free frames 1 to 255 (frame 0 reserved) */
    for (int i = 1; i < 256; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    assert(pmm_get_free_frames() == 255);

    uint64_t frame1 = pmm_alloc_frame();
    assert(frame1 != PMM_FRAME_INVALID);
    uint64_t frame2 = pmm_alloc_frame();
    assert(frame2 != PMM_FRAME_INVALID && frame2 != frame1);

    uint64_t chunk = pmm_alloc_frames(4);
    assert(chunk != PMM_FRAME_INVALID);

    pmm_free_frames(chunk, 4);
    pmm_free_frame(frame2);
    pmm_free_frame(frame1);

    printf("[STAGE 3] Testing Virtual Memory Manager (VMM)...\n");
    uint64_t pml4_phys = pmm_alloc_frame();
    assert(pml4_phys != PMM_FRAME_INVALID);
    page_table_t *pml4 = (page_table_t *)pml4_phys;
    memset(pml4, 0, sizeof(page_table_t));

    /* Map a virtual page to a physical frame */
    int vmm_rc = vmm_map_page(pml4, 0x400000, 0x100000, VMM_FLAG_PRESENT | VMM_FLAG_WRITABLE);
    assert(vmm_rc == VMM_OK);

    vmm_rc = vmm_unmap_page(pml4, 0x400000);
    assert(vmm_rc == VMM_OK);

    printf("[STAGE 4] Testing Kernel Heap Allocator...\n");
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    void *h1 = kmalloc(64);
    void *h2 = kmalloc(128);
    assert(h1 != NULL && h2 != NULL);
    assert(((uintptr_t)h1 % HEAP_ALIGNMENT) == 0);
    assert(((uintptr_t)h2 % HEAP_ALIGNMENT) == 0);
    kfree(h1);
    kfree(h2);
    assert(kmalloc_get_block_count() == 1); /* Coalesced */

    printf("[STAGE 5] Testing Synchronization Primitives (Spinlocks)...\n");
    spinlock_t lock = SPINLOCK_INIT;
    assert(!spinlock_is_locked(&lock));
    uint64_t irq_flags = spinlock_irqsave(&lock);
    assert(spinlock_is_locked(&lock));
    assert(!spinlock_try_acquire(&lock));
    spinlock_irqrestore(&lock, irq_flags);
    assert(!spinlock_is_locked(&lock));

    printf("[STAGE 6] Testing Timer and Preemptive Scheduling...\n");
    timer_init(100);
    thread_init_subsystem();
    sched_init();

    thread_t *curr = thread_get_current();
    assert(curr != NULL);
    assert(curr->tid == 1);
    assert(kstrcmp(curr->name, "kernel_main") == 0);

    int worker_arg = 0;
    thread_t *worker_th = thread_create("int_worker", integration_worker, &worker_arg, 4096);
    assert(worker_th != NULL);
    sched_add_thread(worker_th);
    assert(sched_get_ready_count() == 1);

    /* Yield cooperative dispatch */
    sched_yield();
    assert(thread_get_current() == worker_th);

    /* Simulate 5 timer ticks to trigger quantum preemption back to main */
    for (int t = 0; t < SCHED_DEFAULT_QUANTUM; t++) {
        sched_on_timer_tick();
    }
    assert(thread_get_current() == curr);

    /* Clean up worker */
    sched_remove_thread(worker_th);
    thread_destroy(worker_th);

    printf("[STAGE 7] Testing Diagnostics and Assertions...\n");
    KASSERT(100 + 200 == 300);

    printf("Kernel Baseline Complete Lifecycle: PASSED 100%%\n");
}

int main(void) {
    printf("=====================================================\n");
    printf("   ZEFITE OS KERNEL BASELINE INTEGRATION TEST GATE   \n");
    printf("=====================================================\n");
    test_kernel_baseline_complete_lifecycle();
    printf("=====================================================\n");
    printf("ALL KERNEL BASELINE GATES PASSED SUCCESSFULLY.\n");
    printf("=====================================================\n");
    return 0;
}
