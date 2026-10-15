#ifndef ZEFITE_SERIAL_H
#define ZEFITE_SERIAL_H

#include <stdint.h>

#define COM1_PORT 0x3F8

void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *str);
void serial_put_hex(uint64_t val);

#endif /* ZEFITE_SERIAL_H */
