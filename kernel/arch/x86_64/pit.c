#include "zefite/arch/x86_64/pit.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/irq.h"
#include "zefite/timer.h"
#include "zefite/serial.h"

static void pit_interrupt_handler(const struct interrupt_frame *frame) {
    (void)frame;
    timer_on_tick();
}

void pit_init(uint32_t frequency_hz) {
    uint16_t divisor = pit_compute_divisor(frequency_hz);

    /* Channel 0, access lobyte/hibyte, Mode 3 (Square Wave), 16-bit binary */
    outb(PIT_COMMAND_PORT, PIT_MODE_SQUARE_WAVE);
    io_wait();
    outb(PIT_CHANNEL0_DATA, (uint8_t)(divisor & 0xFF));
    io_wait();
    outb(PIT_CHANNEL0_DATA, (uint8_t)((divisor >> 8) & 0xFF));
    io_wait();

    /* Register IRQ 0 handler and unmask IRQ 0 on PIC */
    irq_register_handler(0, pit_interrupt_handler);
    irq_enable(0);

    serial_puts("[PIT] 8254 Timer configured on IRQ0\n");
}
