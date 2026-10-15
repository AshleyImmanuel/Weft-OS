#include "zefite/panic.h"
#include "zefite/serial.h"
#include "zefite/arch/x86_64/cpu.h"

#if defined(ZEFITE_HOST_TEST)
static panic_test_hook_fn test_panic_hook = NULL;

void kpanic_set_test_hook(panic_test_hook_fn hook) {
    test_panic_hook = hook;
}
#endif

struct stack_frame {
    struct stack_frame *rbp;
    uint64_t rip;
};

static inline bool is_canonical(uintptr_t addr) {
    uintptr_t sign_ext = (uintptr_t)((intptr_t)addr >> 47);
    return (sign_ext == 0 || sign_ext == (uintptr_t)-1);
}

void kpanic_dump_backtrace(uint64_t rbp_start, size_t max_depth) {
    if (max_depth == 0) {
        max_depth = PANIC_MAX_BACKTRACE_FRAMES;
    }
    struct stack_frame *frame = (struct stack_frame *)rbp_start;

    serial_puts("--- Stack Backtrace ---\n");
    size_t depth = 0;
    while (frame != NULL && depth < max_depth) {
        uintptr_t frame_addr = (uintptr_t)frame;
        if ((frame_addr & 7) != 0 || frame_addr < 0x1000 || !is_canonical(frame_addr)) {
            break;
        }
        serial_puts("  Frame #");
        serial_put_dec((uint64_t)depth);
        serial_puts(" | RIP: ");
        serial_put_hex(frame->rip);
        serial_puts(" | RBP: ");
        serial_put_hex(frame_addr);
        serial_puts("\n");

        frame = frame->rbp;
        depth++;
    }
    serial_puts("-----------------------\n");
}

#define VGA_TEXT_BUFFER_PHYS   0x000B8000ULL
#define VGA_SCREEN_WIDTH       80
#define VGA_COLOR_WHITE        0x0F
#define VGA_COLOR_RED          0x04
#define VGA_PANIC_ATTR         ((uint16_t)(((VGA_COLOR_RED) << 12) | ((VGA_COLOR_WHITE) << 8)))

static void panic_vga_alert(const char *msg) {
#if !defined(ZEFITE_HOST_TEST)
    volatile uint16_t *vga = (volatile uint16_t *)VGA_TEXT_BUFFER_PHYS;
    const char *prefix = "KERNEL PANIC: ";
    int idx = 0;
    for (int i = 0; prefix[i] != '\0' && idx < VGA_SCREEN_WIDTH; i++) {
        vga[idx++] = (uint16_t)(VGA_PANIC_ATTR | (uint8_t)prefix[i]);
    }
    for (int i = 0; msg && msg[i] != '\0' && idx < VGA_SCREEN_WIDTH; i++) {
        vga[idx++] = (uint16_t)(VGA_PANIC_ATTR | (uint8_t)msg[i]);
    }
#else
    (void)msg;
#endif
}

void kpanic_with_frame(const char *message, const struct interrupt_frame *frame) {
    cpu_interrupts_disable();

    panic_vga_alert(message);

    serial_puts("\n=======================================================\n");
    serial_puts("               ZEFITE KERNEL PANIC                     \n");
    serial_puts("=======================================================\n");
    if (message != NULL) {
        serial_puts("Message: ");
        serial_puts(message);
        serial_puts("\n");
    }

    if (frame != NULL) {
        serial_puts("--- Register Dump ---\n");
        serial_puts("RAX: "); serial_put_hex(frame->rax);
        serial_puts(" RBX: "); serial_put_hex(frame->rbx);
        serial_puts(" RCX: "); serial_put_hex(frame->rcx);
        serial_puts(" RDX: "); serial_put_hex(frame->rdx);
        serial_puts("\n");

        serial_puts("RSI: "); serial_put_hex(frame->rsi);
        serial_puts(" RDI: "); serial_put_hex(frame->rdi);
        serial_puts(" RBP: "); serial_put_hex(frame->rbp);
        serial_puts(" RSP: "); serial_put_hex(frame->rsp);
        serial_puts("\n");

        serial_puts("R8:  "); serial_put_hex(frame->r8);
        serial_puts(" R9:  "); serial_put_hex(frame->r9);
        serial_puts(" R10: "); serial_put_hex(frame->r10);
        serial_puts(" R11: "); serial_put_hex(frame->r11);
        serial_puts("\n");

        serial_puts("R12: "); serial_put_hex(frame->r12);
        serial_puts(" R13: "); serial_put_hex(frame->r13);
        serial_puts(" R14: "); serial_put_hex(frame->r14);
        serial_puts(" R15: "); serial_put_hex(frame->r15);
        serial_puts("\n");

        serial_puts("RIP: "); serial_put_hex(frame->rip);
        serial_puts(" CS:  "); serial_put_hex(frame->cs);
        serial_puts(" RFLAGS: "); serial_put_hex(frame->rflags);
        serial_puts(" SS: "); serial_put_hex(frame->ss);
        serial_puts("\n");

        serial_puts("Interrupt: "); serial_put_hex(frame->int_no);
        serial_puts(" Error Code: "); serial_put_hex(frame->err_code);
        serial_puts("\n");

        kpanic_dump_backtrace(frame->rbp, PANIC_MAX_BACKTRACE_FRAMES);
    } else {
        uintptr_t curr_rbp = (uintptr_t)__builtin_frame_address(0);
        kpanic_dump_backtrace((uint64_t)curr_rbp, PANIC_MAX_BACKTRACE_FRAMES);
    }

    serial_puts("=======================================================\n");
    serial_puts("System halted. Please reboot hardware.\n");

#if defined(ZEFITE_HOST_TEST)
    if (test_panic_hook != NULL) {
        test_panic_hook(message);
        return;
    }
#endif

    while (1) {
        hlt();
    }
}

void kpanic(const char *message) {
    kpanic_with_frame(message, NULL);
}

void kassert_failed(const char *expr, const char *file, int line) {
    serial_puts("\n[ASSERTION FAILED] ");
    if (file) serial_puts(file);
    serial_puts(":");
    serial_put_dec((uint64_t)line);
    serial_puts(" -> Expression: ");
    if (expr) serial_puts(expr);
    serial_puts("\n");

    kpanic("Kernel Assertion Failed");
}
