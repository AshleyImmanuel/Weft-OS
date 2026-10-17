#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/serial.h"
#include "zefite/panic.h"
#include "zefite/mm/fault.h"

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
    const char *msg = "Fatal CPU Trap Occurred";
    if (frame->int_no < 32) {
        msg = exception_messages[frame->int_no];
    }

    /* On Page Fault (14), attempt dispatch to registered recoverable fault handler */
    if (frame->int_no == 14) {
        uint64_t cr2 = read_cr2();
        int rc = page_fault_dispatch(cr2, frame->err_code, frame);
        if (rc == PAGE_FAULT_HANDLED) {
            return;
        }

        serial_puts("Faulting Virtual Address (CR2): ");
        serial_put_hex(cr2);
        serial_puts("\n");
    }

    kpanic_with_frame(msg, frame);
}

