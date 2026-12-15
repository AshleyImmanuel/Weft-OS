#ifndef ZEFITE_ARCH_X86_64_PIT_H
#define ZEFITE_ARCH_X86_64_PIT_H

#include "zefite/types.h"

#define PIT_CHANNEL0_DATA 0x40
#define PIT_COMMAND_PORT  0x43
#define PIT_BASE_FREQ     1193182UL

#define PIT_MODE_SQUARE_WAVE 0x36

/* Divisor bounds. Mode 3 square wave with a 16-bit divisor: 1 runs the
   channel at PIT_BASE_FREQ, 0xFFFF at ~18.2 Hz. Requested rates below
   ~18.2 Hz saturate the divisor; above PIT_BASE_FREQ they clamp to 1. The
   programmed divisor, not the request, defines the on-wire rate. */
#define PIT_MAX_DIVISOR 0xFFFFU

static inline uint16_t pit_compute_divisor(uint32_t frequency_hz) {
    if (frequency_hz == 0) {
        return 0xFFFF;
    }
    if (frequency_hz < 18) {
        return 0xFFFF; /* Minimum PIT frequency is ~18.2 Hz */
    }
    if (frequency_hz > PIT_BASE_FREQ) {
        return 1;
    }
    uint32_t divisor = PIT_BASE_FREQ / frequency_hz;
    if (divisor > 0xFFFF) divisor = 0xFFFF;
    return (uint16_t)divisor;
}

/* On-wire frequency for a programmed divisor, rounded to the nearest Hz.
   Divisor 0 never occurs from pit_compute_divisor but guards standalone use. */
static inline uint32_t pit_effective_frequency_hz(uint16_t divisor) {
    if (divisor == 0) {
        return 0;
    }
    return (uint32_t)((PIT_BASE_FREQ + divisor / 2U) / divisor);
}

/* Programs channel 0 and the IRQ 0 handler, then returns the effective
   on-wire frequency (pit_effective_frequency_hz of the divisor actually
   written). Callers must drive tick-to-time conversion from this rate:
   PIT_BASE_FREQ / divisor is rarely equal to the requested rate. */
uint32_t pit_init(uint32_t frequency_hz);

#endif /* ZEFITE_ARCH_X86_64_PIT_H */
