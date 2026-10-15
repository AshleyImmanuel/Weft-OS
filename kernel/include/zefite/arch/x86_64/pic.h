#ifndef ZEFITE_ARCH_X86_64_PIC_H
#define ZEFITE_ARCH_X86_64_PIC_H

#include "zefite/types.h"
#include "zefite/irq.h"

#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1

#define PIC_EOI      0x20

#define PIC_READ_IRR 0x0A
#define PIC_READ_ISR 0x0B

#define PIC1_VECTOR_BASE 0x20 /* Vector 32 */
#define PIC2_VECTOR_BASE 0x28 /* Vector 40 */

#define PIC_NUM_IRQS         16
#define PIC_MASTER_IRQS      8

#define PIC_ICW1_INIT        0x10
#define PIC_ICW1_ICW4        0x01
#define PIC_ICW4_8086        0x01

#define PIC1_CASCADE_SLAVE   0x04 /* Master has slave on IRQ2 (bit 2) */
#define PIC2_CASCADE_ID      0x02 /* Slave identity is IRQ2 */

#define PIC_MASK_ALL_8       0xFF
#define PIC_MASK_ALL_16      0xFFFF

void pic_init(void);
void pic_send_eoi(uint8_t irq);
void pic_enable_irq(uint8_t irq);
void pic_disable_irq(uint8_t irq);
bool pic_is_spurious(uint8_t irq);
void pic_disable(void);

uint16_t pic_get_irr(void);
uint16_t pic_get_isr(void);
uint16_t pic_get_mask(void);

static inline uint8_t pic_compute_master_mask(uint16_t mask16) {
    return (uint8_t)(mask16 & 0xFF);
}

static inline uint8_t pic_compute_slave_mask(uint16_t mask16) {
    return (uint8_t)((mask16 >> 8) & 0xFF);
}

static inline uint16_t pic_compute_unmask(uint16_t current_mask, uint8_t irq) {
    if (irq >= 16) return current_mask;
    current_mask &= (uint16_t)~(1U << irq);
    if (irq >= 8) {
        /* Cascade IRQ 2 on master must also be unmasked for slave IRQs */
        current_mask &= (uint16_t)~(1U << 2);
    }
    return current_mask;
}

static inline uint16_t pic_compute_mask(uint16_t current_mask, uint8_t irq) {
    if (irq >= 16) return current_mask;
    return current_mask | (uint16_t)(1U << irq);
}

extern const interrupt_controller_t pic_controller;

#endif /* ZEFITE_ARCH_X86_64_PIC_H */
