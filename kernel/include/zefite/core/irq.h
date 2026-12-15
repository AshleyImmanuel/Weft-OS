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

/* Handler lifetime contract. Registration, the dispatch snapshot and
 * unregistration are serialized under the IRQ lock, but a dispatch invokes
 * the snapshotted handler after releasing the lock, so one invocation can
 * outlive the unregister call that removed the slot.
 *
 * irq_unregister_handler retires the slot atomically and never waits: after
 * it returns, no new dispatch invokes the retired handler, but an in-flight
 * invocation may still be running. It is safe from any context, including
 * from within the handler being retired (self-unregister); that in-flight
 * invocation then completes normally, with EOI and epilogue.
 *
 * irq_synchronize_unregister blocks until every in-flight invocation of the
 * IRQ has drained. A driver detach calls it from thread context after
 * unregistering and before freeing handler state. Waiting from dispatch
 * context can deadlock against a nested in-flight dispatch on the same
 * stack and is not supported. */
int irq_register_handler(uint8_t irq, irq_handler_t handler);
int irq_unregister_handler(uint8_t irq);
int irq_synchronize_unregister(uint8_t irq);
irq_handler_t irq_get_handler(uint8_t irq);
/* Number of in-flight dispatches currently invoking a handler on this IRQ.
 * Diagnostics companion to the unregister quiescence contract above. */
uint32_t irq_get_inflight_count(uint8_t irq);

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
