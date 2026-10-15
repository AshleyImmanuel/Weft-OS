#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"

static const char *exception_messages[] = {
    "Division By Zero",
    "Debug",
    "Non-Maskable Interrupt",
    "Breakpoint",
    "Into Detected Overflow",
    "Out of Bounds",
    "Invalid Opcode",
    "No Coprocessor",
    "Double Fault",
    "Coprocessor Segment Overrun",
    "Bad TSS",
    "Segment Not Present",
    "Stack Fault",
    "General Protection Fault",
    "Page Fault",
    "Unknown Interrupt",
    "Coprocessor Fault",
    "Alignment Check",
    "Machine Check",
    "SIMD Floating-Point Exception",
    "Virtualization Exception",
    "Control Protection Exception",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Hypervisor Injection Exception",
    "VMM Communication Exception",
    "Security Exception",
    "Reserved"
};

void exception_handler(struct interrupt_frame *frame) {
    serial_puts("\n[EXCEPTION] Fatal CPU Trap Occurred!\n");

    if (frame->int_no < 32) {
        serial_puts("Name: ");
        serial_puts(exception_messages[frame->int_no]);
        serial_puts("\n");
    }

    serial_puts("Interrupt Number: ");
    serial_put_hex(frame->int_no);
    serial_puts(" | Error Code: ");
    serial_put_hex(frame->err_code);
    serial_puts("\n");

    serial_puts("RIP: ");
    serial_put_hex(frame->rip);
    serial_puts(" | CS: ");
    serial_put_hex(frame->cs);
    serial_puts(" | RFLAGS: ");
    serial_put_hex(frame->rflags);
    serial_puts("\n");

    serial_puts("RSP: ");
    serial_put_hex(frame->rsp);
    serial_puts(" | SS: ");
    serial_put_hex(frame->ss);
    serial_puts("\n");

    serial_puts("RAX: ");
    serial_put_hex(frame->rax);
    serial_puts(" | RBX: ");
    serial_put_hex(frame->rbx);
    serial_puts(" | RCX: ");
    serial_put_hex(frame->rcx);
    serial_puts(" | RDX: ");
    serial_put_hex(frame->rdx);
    serial_puts("\n");

    serial_puts("RSI: ");
    serial_put_hex(frame->rsi);
    serial_puts(" | RDI: ");
    serial_put_hex(frame->rdi);
    serial_puts(" | RBP: ");
    serial_put_hex(frame->rbp);
    serial_puts("\n");

    /* On Page Fault (14), print CR2 containing the faulting address */
    if (frame->int_no == 14) {
        uint64_t cr2 = read_cr2();
        serial_puts("Faulting Virtual Address (CR2): ");
        serial_put_hex(cr2);
        serial_puts("\n");
    }

    serial_puts("[PANIC] System halted due to unhandled exception.\n");

    while (1) {
        cli();
        hlt();
    }
}
