#ifndef ZEFITE_AI_TEST_HARNESS_H
#define ZEFITE_AI_TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static inline void ai_test_init_env(void) {
    timer_init(100);
    identity_init();
}

#endif /* ZEFITE_AI_TEST_HARNESS_H */
