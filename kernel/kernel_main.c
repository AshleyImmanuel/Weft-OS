#include <stdint.h>
#include "zefite/bootinfo.h"

/* Port I/O helpers */
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

#define COM1_PORT 0x3F8

static void serial_init(void) {
    outb(COM1_PORT + 1, 0x00); /* Disable interrupts */
    outb(COM1_PORT + 3, 0x80); /* Enable DLAB (set baud rate divisor) */
    outb(COM1_PORT + 0, 0x03); /* Set divisor to 3 (38400 baud) */
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03); /* 8 bits, no parity, one stop bit */
    outb(COM1_PORT + 2, 0xC7); /* Enable FIFO, clear them, with 14-byte threshold */
    outb(COM1_PORT + 4, 0x0B); /* IRQs enabled, RTS/DSR set */
}

static void serial_write_char(char c) {
    while ((inb(COM1_PORT + 5) & 0x20) == 0) {
        /* Wait for transmit buffer to be empty */
    }
    outb(COM1_PORT, (uint8_t)c);
}

static void serial_write_string(const char *str) {
    while (*str) {
        if (*str == '\n') {
            serial_write_char('\r');
        }
        serial_write_char(*str++);
    }
}

void kernel_main(struct zefite_boot_info *info) {
    (void)info;

    /* Initialize COM1 serial port */
    serial_init();

    /* Write success marker for QEMU smoke test */
    serial_write_string("[ZEFITE_KERNEL_BOOT_OK]\n");

    /* Also write to standard VGA text memory for visual verification */
    volatile uint16_t *vga = (volatile uint16_t *)0xb8000;
    const char *msg = "ZEFITE OS";
    for (int i = 0; msg[i] != '\0'; i++) {
        vga[i] = (uint16_t)((0x0F << 8) | (uint8_t)msg[i]);
    }

    while (1) {
        __asm__ volatile ("hlt");
    }
}
