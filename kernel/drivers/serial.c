#include "zefite/serial.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/kstring.h"

#define SERIAL_TIMEOUT_CYCLES 100000U

static bool serial_initialized = false;
static bool serial_hardware_present = false;

void serial_init(void) {
#if !defined(ZEFITE_HOST_TEST)
    /* Disable all interrupts */
    outb(COM1_PORT + 1, 0x00);

    /* Enable DLAB (set baud rate divisor) */
    outb(COM1_PORT + 3, 0x80);

    /* Set divisor to 3 (38400 baud) */
    outb(COM1_PORT + 0, 0x03);
    outb(COM1_PORT + 1, 0x00);

    /* 8 bits, no parity, one stop bit */
    outb(COM1_PORT + 3, 0x03);

    /* Enable FIFO, clear transmit/receive queues, 14-byte threshold */
    outb(COM1_PORT + 2, 0xC7);

    /* Set in loopback mode to verify hardware loopback */
    outb(COM1_PORT + 4, 0x1E);

    /* Send test byte 0xAE */
    outb(COM1_PORT + 0, 0xAE);

    /* Check if byte was received back */
    if (inb(COM1_PORT + 0) == 0xAE) {
        serial_hardware_present = true;
    }

    /* Set normal operation mode: RTS/DSR set, aux output 2 (interrupts enabled) */
    outb(COM1_PORT + 4, 0x0F);
#else
    serial_hardware_present = true;
#endif

    serial_initialized = true;
}

bool serial_is_available(void) {
    return serial_initialized && serial_hardware_present;
}

void serial_putc(char c) {
#if !defined(ZEFITE_HOST_TEST)
    if (!serial_initialized) {
        serial_init();
    }

    uint32_t timeout = SERIAL_TIMEOUT_CYCLES;
    while ((inb(COM1_PORT + 5) & 0x20) == 0) {
        if (--timeout == 0) {
            return; /* Prevent hanging CPU if hardware is unplugged */
        }
        pause();
    }

    outb(COM1_PORT, (uint8_t)c);
#else
    (void)c;
#endif
}

void serial_write(const char *buf, size_t len) {
    if (buf == NULL) return;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n') {
            serial_putc('\r');
        }
        serial_putc(buf[i]);
    }
}

void serial_puts(const char *str) {
    if (str == NULL) return;
    while (*str) {
        if (*str == '\n') {
            serial_putc('\r');
        }
        serial_putc(*str++);
    }
}

void serial_put_hex(uint64_t val) {
    const char hex_chars[] = "0123456789ABCDEF";
    serial_puts("0x");
    for (int i = 60; i >= 0; i -= 4) {
        serial_putc(hex_chars[(val >> i) & 0xF]);
    }
}

void serial_put_dec(uint64_t val) {
    char buf[32];
    int pos = 0;
    if (val == 0) {
        serial_putc('0');
        return;
    }
    while (val > 0) {
        buf[pos++] = (char)('0' + (val % 10));
        val /= 10;
    }
    while (pos > 0) {
        serial_putc(buf[--pos]);
    }
}

void kprintf(const char *fmt, ...) {
    char kprint_buf[512];
    va_list args;
    va_start(args, fmt);
    int len = kvsnprintf(kprint_buf, sizeof(kprint_buf), fmt, args);
    va_end(args);

    if (len > 0) {
        serial_write(kprint_buf, (size_t)len);
    }
}
