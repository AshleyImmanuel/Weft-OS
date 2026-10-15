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
    tss_desc->access      = GDT_ACCESS_TSS64;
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

    /* Null descriptor */
    gdt_set_gate(GDT_GATE_NULL, 0, 0, 0, 0);

    /* Kernel 64-bit Code Segment */
    gdt_set_gate(GDT_GATE_KERNEL_CS, 0, GDT_LIMIT_MAX, GDT_ACCESS_KERNEL_CODE64, GDT_GRAN_64BIT_CODE);

    /* Kernel Data Segment */
    gdt_set_gate(GDT_GATE_KERNEL_DS, 0, GDT_LIMIT_MAX, GDT_ACCESS_KERNEL_DATA, GDT_GRAN_32BIT_COMPAT);

    /* User 32-bit Code Segment (STAR SYSRET Base Selector, DPL 3) */
    gdt_set_gate(GDT_GATE_USER_CS32, 0, GDT_LIMIT_MAX, GDT_ACCESS_USER_CODE32, GDT_GRAN_32BIT_COMPAT);

    /* User Data Segment (DPL 3, Read/Write) */
    gdt_set_gate(GDT_GATE_USER_DS, 0, GDT_LIMIT_MAX, GDT_ACCESS_USER_DATA, GDT_GRAN_32BIT_COMPAT);

    /* User 64-bit Code Segment (DPL 3, Executable, Read) */
    gdt_set_gate(GDT_GATE_USER_CS64, 0, GDT_LIMIT_MAX, GDT_ACCESS_USER_CODE64, GDT_GRAN_64BIT_CODE);

    /* 64-bit Task State Segment */
    tss_init();
    struct tss64 *tss = tss_get();
    gdt_set_tss(GDT_GATE_TSS, (uint64_t)tss, sizeof(struct tss64) - 1);

    load_gdt(&gp);
    reload_segments(KERNEL_CS, KERNEL_DS);
    load_tss(TSS_SELECTOR);

#if !defined(ZEFITE_HOST_TEST)
    serial_puts("[GDT] Initialized 64-bit GDT with user descriptors and TSS\n");
#endif
}
