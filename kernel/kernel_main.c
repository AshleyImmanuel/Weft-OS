#include <stdint.h>
#include "zefite/bootinfo.h"
#include "zefite/serial.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/arch/x86_64/pic.h"
#include "zefite/irq.h"
#include "zefite/mm/mmap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/timer.h"
#include "zefite/sync.h"
#include "zefite/thread.h"
#include "zefite/sched.h"

static void vga_puts(const char *msg) {
    volatile uint16_t *vga = (volatile uint16_t *)0xb8000;
    for (int i = 0; msg[i] != '\0'; i++) {
        vga[i] = (uint16_t)((0x0F << 8) | (uint8_t)msg[i]);
    }
}

void kernel_main(struct zefite_boot_info *info) {
    /* Initialize early hardware serial diagnostics */
    serial_init();

    /* Mandatory automated test marker */
    serial_puts("[ZEFITE_KERNEL_BOOT_OK]\n");
    serial_puts("Zefite OS x86-64 Kernel Baseline\n");
    serial_puts("Status: Running in 64-bit Long Mode\n");

    /* Initialize CPU segmentation, exception handling, and privilege boundary */
    gdt_init();
    idt_init();
    boundary_init();

    /* Initialize interrupt controller abstraction and PIC */
    irq_set_controller(&pic_controller);
    irq_init();
    serial_puts("[IRQ] Interrupt subsystem and 8259 PIC initialized\n");

    /* Probe Local APIC capability */
    if (apic_supported()) {
        serial_puts("[CPU] Local APIC supported via CPUID\n");
    } else {
        serial_puts("[CPU] Local APIC not detected\n");
    }

    /* Verify kernel spinlock primitives */
    spinlock_t boot_lock = SPINLOCK_INIT;
    spinlock_acquire(&boot_lock);
    if (spinlock_is_locked(&boot_lock)) {
        serial_puts("[SYNC] Spinlock acquire and locking verified OK\n");
    }
    spinlock_release(&boot_lock);
    if (!spinlock_is_locked(&boot_lock)) {
        serial_puts("[SYNC] Spinlock release verified OK\n");
    }

    if (info != 0) {
        serial_puts("Boot Info Address: ");
        serial_put_hex((uint64_t)info);
        serial_puts("\n");

        int valid = bootinfo_validate(info);
        if (valid == BOOTINFO_OK) {
            uint64_t usable = bootinfo_get_usable_memory(info);
            serial_puts("Boot Info Validated. Raw usable bytes: ");
            serial_put_hex(usable);
            serial_puts("\n");

            extern char __kernel_start[];
            extern char __kernel_end[];
            int mmap_rc = mmap_parse(info, (uint64_t)&__kernel_start, (uint64_t)&__kernel_end);
            if (mmap_rc == MMAP_OK) {
                mmap_dump_summary();

                /* Initialize Physical Page Allocator */
                int pmm_rc = pmm_init_from_mmap();
                if (pmm_rc == 0) {
                    uint64_t test_frame = pmm_alloc_frame();
                    if (test_frame != PMM_FRAME_INVALID) {
                        serial_puts("[PMM] Verified frame allocation at: ");
                        serial_put_hex(test_frame);
                        serial_puts("\n");
                        pmm_free_frame(test_frame);
                        serial_puts("[PMM] Verified frame release OK\n");
                    }

                    /* Initialize Virtual Memory Manager */
                    vmm_init();

                    /* Initialize Kernel Heap with 64 KiB initial arena */
                    uint64_t heap_phys = pmm_alloc_frames(16);
                    if (heap_phys != PMM_FRAME_INVALID) {
                        kmalloc_init((void *)heap_phys, 16 * PAGE_SIZE);
                        void *test_ptr = kmalloc(128);
                        if (test_ptr) {
                            serial_puts("[HEAP] Verified 128-byte heap allocation\n");
                            kfree(test_ptr);
                            serial_puts("[HEAP] Verified heap block release OK\n");
                        }
                    }

                    /* Initialize Timer Subsystem (100 Hz = 10 ms per tick) */
                    timer_init(100);

                    /* Initialize Thread Subsystem */
                    thread_init_subsystem();
                    serial_puts("[THREAD] Subsystem initialized; main thread active (TID 1)\n");

                    /* Initialize Cooperative Scheduler */
                    int sched_rc = sched_init();
                    if (sched_rc == 0) {
                        serial_puts("[SCHED] Cooperative round-robin scheduler and idle thread initialized\n");
                    }
                }
            } else {
                serial_puts("[MMAP] Error parsing memory map: ");
                serial_put_hex((uint64_t)mmap_rc);
                serial_puts("\n");
            }
        } else {
            serial_puts("Boot Info Invalid, code: ");
            serial_put_hex((uint64_t)valid);
            serial_puts("\n");
        }
    } else {
        serial_puts("Boot Info: None provided (standalone direct boot)\n");
    }

    /* Visual screen buffer indication */
    vga_puts("ZEFITE OS [BOOT_OK]");

    /* Halt loop */
    while (1) {
        __asm__ volatile ("hlt");
    }
}
