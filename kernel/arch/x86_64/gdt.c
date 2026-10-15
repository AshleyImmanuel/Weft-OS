#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/tss.h"
#include "zefite/serial.h"

/* GDT with 8 entries: 6 standard 8-byte descriptors + 1 16-byte TSS descriptor */
static struct gdt_entry gdt[8];
static struct gdt_ptr   gp;

void gdt_set_gate(int num, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt[num].base_low    = (uint16_t)(base & 0xFFFF);
    gdt[num].base_middle = (uint8_t)((base >> 16) & 0xFF);
    gdt[num].base_high   = (uint8_t)((base >> 24) & 0xFF);

    gdt[num].limit_low   = (uint16_t)(limit & 0xFFFF);
    gdt[num].granularity = (uint8_t)((limit >> 16) & 0x0F);
    gdt[num].granularity |= (uint8_t)(gran & 0xF0);
    gdt[num].access      = access;
}

void gdt_set_tss(int num, uint64_t base, uint32_t limit) {
    struct gdt_tss_entry *tss_desc = (struct gdt_tss_entry *)&gdt[num];

    tss_desc->limit_low   = (uint16_t)(limit & 0xFFFF);
    tss_desc->base_low    = (uint16_t)(base & 0xFFFF);
    tss_desc->base_middle = (uint8_t)((base >> 16) & 0xFF);
    tss_desc->access      = 0x89; /* Present, DPL 0, 64-bit TSS Available */
    tss_desc->granularity = (uint8_t)((limit >> 16) & 0x0F);
    tss_desc->base_high   = (uint8_t)((base >> 24) & 0xFF);
    tss_desc->base_upper  = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    tss_desc->reserved    = 0;
}

static inline void load_gdt(struct gdt_ptr *ptr) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    __asm__ volatile ("lgdt (%0)" : : "r"(ptr) : "memory");
#else
    (void)ptr;
#endif
}

static inline void reload_segments(uint16_t code_sel, uint16_t data_sel) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    __asm__ volatile (
        "mov %0, %%ds\n\t"
        "mov %0, %%es\n\t"
        "mov %0, %%ss\n\t"
        "mov %0, %%fs\n\t"
        "mov %0, %%gs\n\t"
        "pushq %1\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        :
        : "r"((uint64_t)data_sel), "r"((uint64_t)code_sel)
        : "rax", "memory"
    );
#else
    (void)code_sel;
    (void)data_sel;
#endif
}

void load_tss(uint16_t selector) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    __asm__ volatile ("ltr %0" : : "r"(selector) : "memory");
#else
    (void)selector;
#endif
}

void gdt_init(void) {
    gp.limit = (uint16_t)(sizeof(gdt) - 1);
    gp.base  = (uint64_t)&gdt;

    /* 0x00: Null descriptor */
    gdt_set_gate(0, 0, 0, 0, 0);

    /* 0x08: Kernel 64-bit Code Segment (Executable, Read, Conforming=0, 64-bit long mode bit=1) */
    gdt_set_gate(1, 0, 0xFFFFFFFF, 0x9A, 0xA0);

    /* 0x10: Kernel Data Segment (Read/Write, Expand-down=0) */
    gdt_set_gate(2, 0, 0xFFFFFFFF, 0x92, 0xC0);

    /* 0x18: User 32-bit Code Segment (STAR SYSRET Base Selector, DPL 3) */
    gdt_set_gate(3, 0, 0xFFFFFFFF, 0xFA, 0xC0);

    /* 0x20: User Data Segment (DPL 3, Read/Write) */
    gdt_set_gate(4, 0, 0xFFFFFFFF, 0xF2, 0xC0);

    /* 0x28: User 64-bit Code Segment (DPL 3, Executable, Read, 64-bit long mode bit=1) */
    gdt_set_gate(5, 0, 0xFFFFFFFF, 0xFA, 0xA0);

    /* 0x30: 64-bit Task State Segment (16 bytes, occupying slots 6 and 7) */
    tss_init();
    struct tss64 *tss = tss_get();
    gdt_set_tss(6, (uint64_t)tss, sizeof(struct tss64) - 1);

    load_gdt(&gp);
    reload_segments(KERNEL_CS, KERNEL_DS);
    load_tss(TSS_SELECTOR);

#if !defined(ZEFITE_HOST_TEST)
    serial_puts("[GDT] Initialized 64-bit GDT with user descriptors and TSS\n");
#endif
}
