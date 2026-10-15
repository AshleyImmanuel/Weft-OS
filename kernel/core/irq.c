#include "zefite/irq.h"
#include "zefite/serial.h"
#include "zefite/sync.h"

static irq_handler_t irq_handlers[IRQ_COUNT] = {0};
static uint64_t irq_counts[IRQ_COUNT] = {0};
static uint64_t unhandled_irq_count = 0;
static uint64_t spurious_irq_count = 0;
static spinlock_t irq_lock = SPINLOCK_INIT;

static const interrupt_controller_t *active_controller = NULL;

void irq_set_controller(const interrupt_controller_t *controller) {
    uint64_t flags = spinlock_irqsave(&irq_lock);
    active_controller = controller;
    spinlock_irqrestore(&irq_lock, flags);
}

const interrupt_controller_t *irq_get_controller(void) {
    uint64_t flags = spinlock_irqsave(&irq_lock);
    const interrupt_controller_t *ctrl = active_controller;
    spinlock_irqrestore(&irq_lock, flags);
    return ctrl;
}

void irq_init(void) {
    uint64_t flags = spinlock_irqsave(&irq_lock);
    for (int i = 0; i < IRQ_COUNT; i++) {
        irq_handlers[i] = NULL;
        irq_counts[i] = 0;
    }
    unhandled_irq_count = 0;
    spurious_irq_count = 0;

    const interrupt_controller_t *ctrl = active_controller;
    spinlock_irqrestore(&irq_lock, flags);

    if (ctrl && ctrl->init) {
        ctrl->init();
    }
}

int irq_register_handler(uint8_t irq, irq_handler_t handler) {
    if (irq >= IRQ_COUNT) {
        return -1;
    }
    uint64_t flags = spinlock_irqsave(&irq_lock);
    irq_handlers[irq] = handler;
    spinlock_irqrestore(&irq_lock, flags);
    return 0;
}

int irq_unregister_handler(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return -1;
    }
    uint64_t flags = spinlock_irqsave(&irq_lock);
    irq_handlers[irq] = NULL;
    spinlock_irqrestore(&irq_lock, flags);
    return 0;
}

irq_handler_t irq_get_handler(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return NULL;
    }
    uint64_t flags = spinlock_irqsave(&irq_lock);
    irq_handler_t handler = irq_handlers[irq];
    spinlock_irqrestore(&irq_lock, flags);
    return handler;
}

void irq_enable(uint8_t irq) {
    const interrupt_controller_t *ctrl = irq_get_controller();
    if (ctrl && ctrl->enable_irq) {
        ctrl->enable_irq(irq);
    }
}

void irq_disable(uint8_t irq) {
    const interrupt_controller_t *ctrl = irq_get_controller();
    if (ctrl && ctrl->disable_irq) {
        ctrl->disable_irq(irq);
    }
}

void irq_dispatch(struct interrupt_frame *frame) {
    if (!frame) {
        return;
    }

    if (frame->int_no < IRQ_BASE_VECTOR || frame->int_no >= (IRQ_BASE_VECTOR + IRQ_COUNT)) {
        uint64_t flags = spinlock_irqsave(&irq_lock);
        unhandled_irq_count++;
        spinlock_irqrestore(&irq_lock, flags);
        return;
    }

    uint8_t irq = (uint8_t)(frame->int_no - IRQ_BASE_VECTOR);
    const interrupt_controller_t *ctrl = irq_get_controller();

    /* Handle spurious interrupts */
    if (ctrl && ctrl->is_spurious) {
        if (ctrl->is_spurious(irq)) {
            uint64_t flags = spinlock_irqsave(&irq_lock);
            spurious_irq_count++;
            spinlock_irqrestore(&irq_lock, flags);
            if (irq == 15 && ctrl->send_eoi) {
                ctrl->send_eoi(2);
            }
            return;
        }
    }

    uint64_t flags = spinlock_irqsave(&irq_lock);
    irq_counts[irq]++;
    irq_handler_t handler = irq_handlers[irq];
    if (!handler) {
        unhandled_irq_count++;
    }
    spinlock_irqrestore(&irq_lock, flags);

    if (handler) {
        handler(frame);
    }

    /* Send End of Interrupt to controller */
    if (ctrl && ctrl->send_eoi) {
        ctrl->send_eoi(irq);
    }
}

uint64_t irq_get_count(uint8_t irq) {
    if (irq >= IRQ_COUNT) {
        return 0;
    }
    uint64_t flags = spinlock_irqsave(&irq_lock);
    uint64_t val = irq_counts[irq];
    spinlock_irqrestore(&irq_lock, flags);
    return val;
}

uint64_t irq_get_unhandled_count(void) {
    uint64_t flags = spinlock_irqsave(&irq_lock);
    uint64_t val = unhandled_irq_count;
    spinlock_irqrestore(&irq_lock, flags);
    return val;
}

uint64_t irq_get_spurious_count(void) {
    uint64_t flags = spinlock_irqsave(&irq_lock);
    uint64_t val = spurious_irq_count;
    spinlock_irqrestore(&irq_lock, flags);
    return val;
}
