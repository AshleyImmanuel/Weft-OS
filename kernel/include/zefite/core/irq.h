#ifndef ZEFITE_CORE_IRQ_H
#define ZEFITE_CORE_IRQ_H

#include "zefite/types.h"
#include "zefite/arch/x86_64/idt.h"

#define IRQ_COUNT 16
#define IRQ_BASE_VECTOR 32

typedef void (*irq_handler_t)(const struct interrupt_frame *frame);
typedef void (*irq_resched_fn)(void);

typedef struct interrupt_controller {
    const char *name;
    void (*init)(void);
    void (*enable_irq)(uint8_t irq);
    void (*disable_irq)(uint8_t irq);
    void (*send_eoi)(uint8_t irq);
    bool (*is_spurious)(uint8_t irq);
} interrupt_controller_t;

void irq_init(void);
void irq_set_controller(const interrupt_controller_t *controller);
const interrupt_controller_t *irq_get_controller(void);

int irq_register_handler(uint8_t irq, irq_handler_t handler);
int irq_unregister_handler(uint8_t irq);
irq_handler_t irq_get_handler(uint8_t irq);

void irq_enable(uint8_t irq);
void irq_disable(uint8_t irq);

void irq_dispatch(struct interrupt_frame *frame);
void irq_set_resched_hook(irq_resched_fn hook);
bool irq_in_dispatch(void);
void irq_request_reschedule(void);
bool irq_is_resched_pending(void);

uint64_t irq_get_count(uint8_t irq);
uint64_t irq_get_unhandled_count(void);
uint64_t irq_get_spurious_count(void);

#endif /* ZEFITE_CORE_IRQ_H */
