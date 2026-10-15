#include "zefite/irq.h"
#include "zefite/serial.h"

static irq_handler_t irq_handlers[IRQ_COUNT] = {0};
static uint64_t irq_counts[IRQ_COUNT] = {0};
static uint64_t unhandled_irq_count = 0;
static uint64_t spurious_irq_count = 0;

static const interrupt_controller_t *active_controller = NULL;

void irq_set_controller(const interrupt_controller_t *controller) {
    active_controller = controller;
}

const interrupt_controller_t *irq_get_controller(void) {
    return active_controller;
}

void irq_init(void) {
    for (int i = 0; i < IRQ_COUNT; i++) {
        irq_handlers[i] = NULL;
        irq_counts[i] = 0;
    }
    unhandled_irq_count = 0;
    spurious_irq_count = 0;

    if (active_controller && active_controller->init) {
        active_controller->init();
    }
}

int irq_register_handler(uint8_t irq, irq_handler_t handler) {
    if (irq >= IRQ_COUNT) {
        return -1;
    }
    irq_handlers[irq] = handler;
    return 0;
}

int irq_unregister_handler(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return -1;
    }
    irq_handlers[irq] = NULL;
    return 0;
}

irq_handler_t irq_get_handler(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return NULL;
    }
    return irq_handlers[irq];
}

void irq_enable(uint8_t irq) {
    if (active_controller && active_controller->enable_irq) {
        active_controller->enable_irq(irq);
    }
}

void irq_disable(uint8_t irq) {
    if (active_controller && active_controller->disable_irq) {
        active_controller->disable_irq(irq);
    }
}

void irq_dispatch(struct interrupt_frame *frame) {
    if (!frame) {
        return;
    }

    if (frame->int_no < IRQ_BASE_VECTOR || frame->int_no >= (IRQ_BASE_VECTOR + IRQ_COUNT)) {
        unhandled_irq_count++;
        return;
    }

    uint8_t irq = (uint8_t)(frame->int_no - IRQ_BASE_VECTOR);

    /* Handle spurious interrupts */
    if (active_controller && active_controller->is_spurious) {
        if (active_controller->is_spurious(irq)) {
            spurious_irq_count++;
            if (irq == 15 && active_controller->send_eoi) {
                /* Spurious IRQ 15 from slave requires EOI to master only */
                active_controller->send_eoi(2);
            }
            return;
        }
    }

    irq_counts[irq]++;

    irq_handler_t handler = irq_handlers[irq];
    if (handler) {
        handler(frame);
    } else {
        unhandled_irq_count++;
    }

    /* Send End of Interrupt to controller */
    if (active_controller && active_controller->send_eoi) {
        active_controller->send_eoi(irq);
    }
}

uint64_t irq_get_count(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return 0;
    }
    return irq_counts[irq];
}

uint64_t irq_get_unhandled_count(void) {
    return unhandled_irq_count;
}

uint64_t irq_get_spurious_count(void) {
    return spurious_irq_count;
}
