#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/serial.h"
#include "zefite/panic.h"
#include "zefite/mm/fault.h"
#include "zefite/syscall/uaccess.h"
#include "zefite/process.h"
#include "zefite/thread.h"

static uint64_t g_user_contained_faults = 0;
static int g_pending_user_abort_code = -142;

#if defined(ZEFITE_HOST_TEST)
static uint64_t host_mock_cr2 = 0;

void exception_set_mock_cr2(uint64_t cr2) {
    host_mock_cr2 = cr2;
}

static uint64_t exception_read_cr2(void) {
    return host_mock_cr2;
}
#else
extern void exception_user_abort_stub(void);

static uint64_t exception_read_cr2(void) {
    return read_cr2();
}
#endif

uint64_t exception_get_contained_user_faults(void) {
    return g_user_contained_faults;
}

void exception_user_abort_exit(int exit_code) {
    process_t *proc = process_get_current();
    int final_code = (exit_code != 0) ? exit_code : g_pending_user_abort_code;
    if (proc != NULL && proc->pid != PROCESS_KERNEL_PID) {
        process_exit(proc, final_code);
    }
    thread_exit();
}

static void exception_contain_user_fault(struct interrupt_frame *frame, const char *msg, uint64_t cr2) {
    int exit_code = -(int)(128U + (uint32_t)(frame->int_no & 0xFFU));
    g_user_contained_faults++;
    g_pending_user_abort_code = exit_code;

    process_t *proc = process_get_current();
    thread_t *curr = thread_get_current();

    serial_puts("[EXC] Contained user fault: ");
    serial_puts(msg);
    serial_puts(" vec=");
    serial_put_dec(frame->int_no);
    serial_puts(" err=");
    serial_put_hex(frame->err_code);
    serial_puts(" rip=");
    serial_put_hex(frame->rip);
    if (frame->int_no == 14) {
        serial_puts(" cr2=");
        serial_put_hex(cr2);
    }
    if (proc != NULL) {
        serial_puts(" pid=");
        serial_put_dec(proc->pid);
    }
    serial_puts("\n");

    /* Never panic the kernel for an isolated Ring 3 / user exception.
       If the fault came from a separate process context (not curr->process),
       reclaim/terminate immediately; otherwise mark zombie and pivot iretq
       to exception_user_abort_stub in CPL 0 with IF=1 so thread_exit switches
       cleanly to peer processes without halting interrupts. */
    if (proc != NULL && proc->pid != PROCESS_KERNEL_PID) {
        if (curr == NULL || curr->process != proc) {
            process_exit(proc, exit_code);
        } else {
            uint64_t flags = spinlock_irqsave(&proc->lock);
            proc->state = PROCESS_STATE_ZOMBIE;
            proc->exit_code = exit_code;
            spinlock_irqrestore(&proc->lock, flags);
        }
    }

#if !defined(ZEFITE_HOST_TEST)
    frame->rip = (uint64_t)(uintptr_t)exception_user_abort_stub;
#else
    frame->rip = (uint64_t)(uintptr_t)exception_user_abort_exit;
#endif
    frame->cs = KERNEL_CS;
    frame->ss = KERNEL_DS;
    frame->rdi = (uint64_t)(int64_t)exit_code;
    frame->rcx = (uint64_t)(int64_t)exit_code;
    frame->rflags = (frame->rflags & ~RFLAGS_IOPL) | RFLAGS_IF | 0x2ULL;
    if (curr != NULL && curr->kernel_stack_top != 0) {
        frame->rsp = curr->kernel_stack_top;
    }
}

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

    uint64_t cr2 = 0;
    bool from_user = ((frame->cs & 0x3U) == 0x3U);

    /* On Page Fault (14), attempt dispatch to registered recoverable / uaccess fault handler */
    if (frame->int_no == 14) {
        cr2 = exception_read_cr2();
        int rc = page_fault_dispatch(cr2, frame->err_code, frame);
        if (rc == PAGE_FAULT_HANDLED) {
            return;
        }
        if ((frame->err_code & PF_ERR_USER) != 0) {
            from_user = true;
        }
    }

    if (from_user) {
        exception_contain_user_fault(frame, msg, cr2);
        return;
    }

    if (frame->int_no == 14) {
        serial_puts("Faulting Virtual Address (CR2): ");
        serial_put_hex(cr2);
        serial_puts("\n");
    }

    kpanic_with_frame(msg, frame);
}

