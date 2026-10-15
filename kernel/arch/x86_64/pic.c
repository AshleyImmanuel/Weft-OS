#include "zefite/arch/x86_64/pic.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"

static uint16_t current_mask = PIC_MASK_ALL_16;

void pic_send_eoi(uint8_t irq) {
    if (irq >= PIC_MASTER_IRQS) {
        outb(PIC2_COMMAND, PIC_EOI);
    }
    outb(PIC1_COMMAND, PIC_EOI);
}

void pic_enable_irq(uint8_t irq) {
    if (irq >= PIC_NUM_IRQS) return;
    current_mask = pic_compute_unmask(current_mask, irq);
    outb(PIC1_DATA, pic_compute_master_mask(current_mask));
    outb(PIC2_DATA, pic_compute_slave_mask(current_mask));
}

void pic_disable_irq(uint8_t irq) {
    if (irq >= PIC_NUM_IRQS) return;
    current_mask = pic_compute_mask(current_mask, irq);
    if (irq < PIC_MASTER_IRQS) {
        outb(PIC1_DATA, pic_compute_master_mask(current_mask));
    } else {
        outb(PIC2_DATA, pic_compute_slave_mask(current_mask));
    }
}

uint16_t pic_get_mask(void) {
    return (uint16_t)(inb(PIC1_DATA) | ((uint16_t)inb(PIC2_DATA) << 8));
}

static uint16_t pic_get_irq_reg(uint8_t ocw3) {
    outb(PIC1_COMMAND, ocw3);
    outb(PIC2_COMMAND, ocw3);
    return (uint16_t)(inb(PIC1_COMMAND) | ((uint16_t)inb(PIC2_COMMAND) << 8));
}

uint16_t pic_get_irr(void) {
    return pic_get_irq_reg(PIC_READ_IRR);
}

uint16_t pic_get_isr(void) {
    return pic_get_irq_reg(PIC_READ_ISR);
}

bool pic_is_spurious(uint8_t irq) {
    if (irq == 7) {
        outb(PIC1_COMMAND, PIC_READ_ISR);
        uint8_t isr = inb(PIC1_COMMAND);
        return !(isr & (1 << 7));
    }
    if (irq == 15) {
        outb(PIC2_COMMAND, PIC_READ_ISR);
        uint8_t isr = inb(PIC2_COMMAND);
        return !(isr & (1 << 7));
    }
    return false;
}

void pic_disable(void) {
    current_mask = PIC_MASK_ALL_16;
    outb(PIC1_DATA, PIC_MASK_ALL_8);
    outb(PIC2_DATA, PIC_MASK_ALL_8);
}

void pic_init(void) {
    /* Mask everything during initialization */
    outb(PIC1_DATA, PIC_MASK_ALL_8);
    outb(PIC2_DATA, PIC_MASK_ALL_8);

    /* ICW1: Start initialization sequence in cascade mode */
    outb(PIC1_COMMAND, PIC_ICW1_INIT | PIC_ICW1_ICW4);
    io_wait();
    outb(PIC2_COMMAND, PIC_ICW1_INIT | PIC_ICW1_ICW4);
    io_wait();

    /* ICW2: Vector offsets */
    outb(PIC1_DATA, PIC1_VECTOR_BASE);
    io_wait();
    outb(PIC2_DATA, PIC2_VECTOR_BASE);
    io_wait();

    /* ICW3: Cascade setup: Master has slave on IRQ2, Slave identity is 2 */
    outb(PIC1_DATA, PIC1_CASCADE_SLAVE);
    io_wait();
    outb(PIC2_DATA, PIC2_CASCADE_ID);
    io_wait();

    /* ICW4: 8086/88 mode */
    outb(PIC1_DATA, PIC_ICW4_8086);
    io_wait();
    outb(PIC2_DATA, PIC_ICW4_8086);
    io_wait();

    /* Leave all IRQ lines masked until drivers enable specific lines */
    pic_disable();

    serial_puts("[PIC] Dual 8259 PIC initialized and remapped to 0x20-0x2F\n");
}

const interrupt_controller_t pic_controller = {
    .name = "8259 PIC",
    .init = pic_init,
    .enable_irq = pic_enable_irq,
    .disable_irq = pic_disable_irq,
    .send_eoi = pic_send_eoi,
    .is_spurious = pic_is_spurious,
};
