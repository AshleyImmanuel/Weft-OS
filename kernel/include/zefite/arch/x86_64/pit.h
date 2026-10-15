#ifndef ZEFITE_ARCH_X86_64_PIT_H
#define ZEFITE_ARCH_X86_64_PIT_H

#include "zefite/types.h"

#define PIT_CHANNEL0_DATA 0x40
#define PIT_COMMAND_PORT  0x43
#define PIT_BASE_FREQ     1193182UL

#define PIT_MODE_SQUARE_WAVE 0x36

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

void pit_init(uint32_t frequency_hz);

#endif /* ZEFITE_ARCH_X86_64_PIT_H */
