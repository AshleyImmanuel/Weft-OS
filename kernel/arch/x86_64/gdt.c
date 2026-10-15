#include "zefite/arch/x86_64/gdt.h"
#include "zefite/serial.h"

static struct gdt_entry gdt[5];
static struct gdt_ptr   gp;

static void gdt_set_gate(int num, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran) {
    gdt[num].base_low    = (uint16_t)(base & 0xFFFF);
    gdt[num].base_middle = (uint8_t)((base >> 16) & 0xFF);
    gdt[num].base_high   = (uint8_t)((base >> 24) & 0xFF);

    gdt[num].limit_low   = (uint16_t)(limit & 0xFFFF);
    gdt[num].granularity = (uint8_t)((limit >> 16) & 0x0F);
    gdt[num].granularity |= (uint8_t)(gran & 0xF0);
    gdt[num].access      = access;
}

static inline void load_gdt(struct gdt_ptr *ptr) {
    __asm__ volatile ("lgdt (%0)" : : "r"(ptr) : "memory");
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

    /* 0x18: User Data Segment (DPL 3, Read/Write) */
    gdt_set_gate(3, 0, 0xFFFFFFFF, 0xF2, 0xC0);

    /* 0x20: User 64-bit Code Segment (DPL 3, Executable, Read, 64-bit long mode bit=1) */
    gdt_set_gate(4, 0, 0xFFFFFFFF, 0xFA, 0xA0);

    load_gdt(&gp);
    serial_puts("[GDT] Initialized flat 64-bit descriptors\n");
}
