#include <stdio.h>
#include <stddef.h>
#include <assert.h>
#include <string.h>
#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/gdt.h"

static void test_idt_packing(void) {
    struct idt_entry entry;
    memset(&entry, 0, sizeof(entry));

    uint64_t handler_addr = 0x123456789ABCDEF0ULL;
    uint16_t selector = 0x08;
    uint8_t flags = IDT_GATE_INTERRUPT;

    /* Pack using the same bitfield algorithm as idt_set_gate */
    entry.offset_low      = (uint16_t)(handler_addr & 0xFFFF);
    entry.selector        = selector;
    entry.ist             = 0;
    entry.type_attributes = flags;
    entry.offset_middle   = (uint16_t)((handler_addr >> 16) & 0xFFFF);
    entry.offset_high     = (uint32_t)((handler_addr >> 32) & 0xFFFFFFFF);
    entry.zero            = 0;

    assert(entry.offset_low == 0xDEF0);
    assert(entry.offset_middle == 0x9ABC);
    assert(entry.offset_high == 0x12345678);
    assert(entry.selector == 0x08);
    assert(entry.type_attributes == 0x8E);
    assert(entry.zero == 0);

    /* Reconstruct 64-bit target address */
    uint64_t reconstructed = ((uint64_t)entry.offset_high << 32) |
                             ((uint64_t)entry.offset_middle << 16) |
                             (uint64_t)entry.offset_low;
    assert(reconstructed == handler_addr);

    printf("[PASS] test_idt_packing\n");
}

static void test_gdt_packing(void) {
    struct gdt_entry entry;
    memset(&entry, 0, sizeof(entry));

    uint32_t base = 0x00000000;
    uint32_t limit = 0xFFFFFFFF;
    uint8_t access = 0x9A; /* Kernel Code Segment */
    uint8_t gran = 0xA0;   /* 64-bit long mode */

    entry.base_low    = (uint16_t)(base & 0xFFFF);
    entry.base_middle = (uint8_t)((base >> 16) & 0xFF);
    entry.base_high   = (uint8_t)((base >> 24) & 0xFF);

    entry.limit_low   = (uint16_t)(limit & 0xFFFF);
    entry.granularity = (uint8_t)((limit >> 16) & 0x0F);
    entry.granularity |= (uint8_t)(gran & 0xF0);
    entry.access      = access;

    assert(entry.access == 0x9A);
    assert((entry.granularity & 0x20) != 0); /* 64-bit code flag */

    printf("[PASS] test_gdt_packing\n");
}

static void test_interrupt_frame_abi_layout(void) {
    /* 15 GPRs + int_no + err_code + 5-slot hardware frame = 22 * 8 = 176 bytes (16-byte aligned). */
    assert(sizeof(struct interrupt_frame) == 176U);
    assert((sizeof(struct interrupt_frame) % 16U) == 0U);
    assert(offsetof(struct interrupt_frame, r15) == 0U);
    assert(offsetof(struct interrupt_frame, rbx) == 104U);
    assert(offsetof(struct interrupt_frame, rax) == 112U);
    assert(offsetof(struct interrupt_frame, int_no) == 120U);
    assert(offsetof(struct interrupt_frame, err_code) == 128U);
    assert(offsetof(struct interrupt_frame, rip) == 136U);
    assert(offsetof(struct interrupt_frame, cs) == 144U);
    assert(offsetof(struct interrupt_frame, rflags) == 152U);
    assert(offsetof(struct interrupt_frame, rsp) == 160U);
    assert(offsetof(struct interrupt_frame, ss) == 168U);

    printf("[PASS] test_interrupt_frame_abi_layout\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: GDT & IDT bitfield packing\n");
    test_idt_packing();
    test_gdt_packing();
    test_interrupt_frame_abi_layout();
    printf("All GDT/IDT unit tests passed successfully!\n");
    return 0;
}
