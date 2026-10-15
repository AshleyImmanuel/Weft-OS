#ifndef ZEFITE_ARCH_X86_64_GDT_H
#define ZEFITE_ARCH_X86_64_GDT_H

#include "zefite/types.h"

/* GDT Selectors */
#define KERNEL_CS        0x08
#define KERNEL_DS        0x10
#define USER_CS32        0x18
#define USER_DS          0x20
#define USER_CS64        0x28
#define TSS_SELECTOR     0x30

#define USER_RPL         0x03
#define USER_DS_SELECTOR (USER_DS | USER_RPL)
#define USER_CS_SELECTOR (USER_CS64 | USER_RPL)

/* Standard 8-byte GDT Entry */
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

/* 16-byte System Segment (TSS64) GDT Entry for x86-64 Long Mode */
struct gdt_tss_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
    uint32_t base_upper;
    uint32_t reserved;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

void gdt_init(void);
void gdt_set_gate(int num, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran);
void gdt_set_tss(int num, uint64_t base, uint32_t limit);
void load_tss(uint16_t selector);

#endif /* ZEFITE_ARCH_X86_64_GDT_H */
