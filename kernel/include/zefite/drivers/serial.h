#ifndef ZEFITE_DRIVERS_SERIAL_H
#define ZEFITE_DRIVERS_SERIAL_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define COM1_PORT 0x3F8

void serial_init(void);
bool serial_is_available(void);
void serial_putc(char c);
void serial_puts(const char *str);
void serial_write(const char *buf, size_t len);
void serial_put_hex(uint64_t val);
void serial_put_dec(uint64_t val);

/* Formatted kernel console output */
void kprintf(const char *fmt, ...);

#endif /* ZEFITE_DRIVERS_SERIAL_H */
