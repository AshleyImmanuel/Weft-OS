#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/serial.h"

static struct idt_entry idt[256];
static struct idt_ptr   idtp;

extern void load_idt(struct idt_ptr *ptr);

/* Declare external ISR stubs from interrupts.asm */
extern void isr0(void);
extern void isr1(void);
extern void isr2(void);
extern void isr3(void);
extern void isr4(void);
extern void isr5(void);
extern void isr6(void);
extern void isr7(void);
extern void isr8(void);
extern void isr9(void);
extern void isr10(void);
extern void isr11(void);
extern void isr12(void);
extern void isr13(void);
extern void isr14(void);
extern void isr15(void);
extern void isr16(void);
extern void isr17(void);
extern void isr18(void);
extern void isr19(void);
extern void isr20(void);
extern void isr21(void);
extern void isr22(void);
extern void isr23(void);
extern void isr24(void);
extern void isr25(void);
extern void isr26(void);
extern void isr27(void);
extern void isr28(void);
extern void isr29(void);
extern void isr30(void);
extern void isr31(void);

/* Declare external IRQ stubs from interrupts.asm (vectors 32-47) */
extern void irq0(void);
extern void irq1(void);
extern void irq2(void);
extern void irq3(void);
extern void irq4(void);
extern void irq5(void);
extern void irq6(void);
extern void irq7(void);
extern void irq8(void);
extern void irq9(void);
extern void irq10(void);
extern void irq11(void);
extern void irq12(void);
extern void irq13(void);
extern void irq14(void);
extern void irq15(void);

void idt_set_gate_ist(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags, uint8_t ist) {
    idt[num].offset_low      = (uint16_t)(base & 0xFFFF);
    idt[num].selector        = sel;
    idt[num].ist             = ist & 0x07;
    idt[num].type_attributes = flags;
    idt[num].offset_middle   = (uint16_t)((base >> 16) & 0xFFFF);
    idt[num].offset_high     = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    idt[num].zero            = 0;
}

void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags) {
    idt_set_gate_ist(num, base, sel, flags, 0);
}

void idt_init(void) {
    idtp.limit = (uint16_t)(sizeof(idt) - 1);
    idtp.base  = (uint64_t)&idt;

    /* Initialize all gates to zero initially */
    for (int i = 0; i < 256; i++) {
        idt_set_gate((uint8_t)i, 0, 0, 0);
    }

    /* Register CPU exceptions 0 to 31 */
    idt_set_gate(0,  (uint64_t)isr0,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(1,  (uint64_t)isr1,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(2,  (uint64_t)isr2,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(3,  (uint64_t)isr3,  KERNEL_CS, IDT_GATE_USER);
    idt_set_gate(4,  (uint64_t)isr4,  KERNEL_CS, IDT_GATE_USER);
    idt_set_gate(5,  (uint64_t)isr5,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(6,  (uint64_t)isr6,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(7,  (uint64_t)isr7,  KERNEL_CS, IDT_GATE_INTERRUPT);
    /* Double fault: configured with dedicated emergency IST stack (IST 1) */
    idt_set_gate_ist(8,  (uint64_t)isr8,  KERNEL_CS, IDT_GATE_INTERRUPT, 1);
    idt_set_gate(9,  (uint64_t)isr9,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(10, (uint64_t)isr10, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(11, (uint64_t)isr11, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(12, (uint64_t)isr12, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(13, (uint64_t)isr13, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(14, (uint64_t)isr14, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(15, (uint64_t)isr15, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(16, (uint64_t)isr16, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(17, (uint64_t)isr17, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(18, (uint64_t)isr18, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(19, (uint64_t)isr19, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(20, (uint64_t)isr20, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(21, (uint64_t)isr21, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(22, (uint64_t)isr22, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(23, (uint64_t)isr23, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(24, (uint64_t)isr24, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(25, (uint64_t)isr25, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(26, (uint64_t)isr26, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(27, (uint64_t)isr27, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(28, (uint64_t)isr28, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(29, (uint64_t)isr29, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(30, (uint64_t)isr30, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(31, (uint64_t)isr31, KERNEL_CS, IDT_GATE_INTERRUPT);

    /* Register Hardware IRQs 0 to 15 (vectors 32 to 47) */
    idt_set_gate(32, (uint64_t)irq0,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(33, (uint64_t)irq1,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(34, (uint64_t)irq2,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(35, (uint64_t)irq3,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(36, (uint64_t)irq4,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(37, (uint64_t)irq5,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(38, (uint64_t)irq6,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(39, (uint64_t)irq7,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(40, (uint64_t)irq8,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(41, (uint64_t)irq9,  KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(42, (uint64_t)irq10, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(43, (uint64_t)irq11, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(44, (uint64_t)irq12, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(45, (uint64_t)irq13, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(46, (uint64_t)irq14, KERNEL_CS, IDT_GATE_INTERRUPT);
    idt_set_gate(47, (uint64_t)irq15, KERNEL_CS, IDT_GATE_INTERRUPT);

    load_idt(&idtp);
    serial_puts("[IDT] Loaded 64-bit exception and IRQ gates\n");
}
