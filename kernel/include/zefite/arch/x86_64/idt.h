#ifndef ZEFITE_ARCH_X86_64_IDT_H
#define ZEFITE_ARCH_X86_64_IDT_H

#include "zefite/types.h"

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attributes;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct interrupt_frame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rbp;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
    uint64_t int_no;
    uint64_t err_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} __attribute__((packed));

#define IDT_GATE_INTERRUPT 0x8E /* Present, DPL 0, 64-bit Interrupt Gate */
#define IDT_GATE_USER      0xEE /* Present, DPL 3, 64-bit Interrupt Gate */

void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags);
void idt_set_gate_ist(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags, uint8_t ist);
void idt_init(void);
void exception_handler(struct interrupt_frame *frame);
void exception_user_abort_exit(int exit_code);
uint64_t exception_get_contained_user_faults(void);

#if defined(ZEFITE_HOST_TEST)
void exception_set_mock_cr2(uint64_t cr2);
#endif

#endif /* ZEFITE_ARCH_X86_64_IDT_H */
