#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include "zefite/panic.h"
#include "zefite/arch/x86_64/idt.h"

/* Serial stubs capturing output for test assertions */
static char serial_buffer[4096];
static size_t serial_buf_pos = 0;

void serial_puts(const char *str) {
    if (!str) return;
    while (*str && serial_buf_pos < sizeof(serial_buffer) - 1) {
        serial_buffer[serial_buf_pos++] = *str++;
    }
    serial_buffer[serial_buf_pos] = '\0';
}

void serial_put_hex(uint64_t val) {
    char hex[20];
    snprintf(hex, sizeof(hex), "0x%llX", (unsigned long long)val);
    serial_puts(hex);
}

void serial_put_dec(uint64_t val) {
    char dec[32];
    snprintf(dec, sizeof(dec), "%llu", (unsigned long long)val);
    serial_puts(dec);
}

static int panic_hook_invocations = 0;
static char last_panic_msg[128];

static void mock_panic_hook(const char *msg) {
    panic_hook_invocations++;
    if (msg) {
        strncpy(last_panic_msg, msg, sizeof(last_panic_msg) - 1);
        last_panic_msg[sizeof(last_panic_msg) - 1] = '\0';
    }
}

static void test_kpanic_basic(void) {
    panic_hook_invocations = 0;
    serial_buf_pos = 0;
    kpanic_set_test_hook(mock_panic_hook);

    kpanic("Out of memory in critical section");
    assert(panic_hook_invocations == 1);
    assert(strcmp(last_panic_msg, "Out of memory in critical section") == 0);
    assert(strstr(serial_buffer, "ZEFITE KERNEL PANIC") != NULL);

    printf("[PASS] test_kpanic_basic\n");
}

static void test_kpanic_with_frame(void) {
    panic_hook_invocations = 0;
    serial_buf_pos = 0;
    kpanic_set_test_hook(mock_panic_hook);

    struct interrupt_frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.rax = 0xCAFEBABE;
    frame.rip = 0x100050;
    frame.cs = 0x08;
    frame.int_no = 14; /* Page fault */
    frame.err_code = 0x02; /* Write fault */

    kpanic_with_frame("Fatal Page Fault Exception", &frame);
    assert(panic_hook_invocations == 1);
    assert(strcmp(last_panic_msg, "Fatal Page Fault Exception") == 0);
    assert(strstr(serial_buffer, "Register Dump") != NULL);
    assert(strstr(serial_buffer, "0xCAFEBABE") != NULL);

    printf("[PASS] test_kpanic_with_frame\n");
}

static void test_kassert(void) {
    panic_hook_invocations = 0;
    serial_buf_pos = 0;
    kpanic_set_test_hook(mock_panic_hook);

    /* True assertion should not trigger panic */
    KASSERT(42 == 42);
    assert(panic_hook_invocations == 0);

    /* False assertion must trigger panic */
    KASSERT(10 == 999);
    assert(panic_hook_invocations == 1);
    assert(strcmp(last_panic_msg, "Kernel Assertion Failed") == 0);
    assert(strstr(serial_buffer, "ASSERTION FAILED") != NULL);

    printf("[PASS] test_kassert\n");
}

struct mock_frame {
    struct mock_frame *rbp;
    uint64_t rip;
};

static void test_backtrace_walker(void) {
    serial_buf_pos = 0;

    struct mock_frame frames[3];
    frames[0].rip = 0x100100;
    frames[0].rbp = &frames[1];

    frames[1].rip = 0x100200;
    frames[1].rbp = &frames[2];

    frames[2].rip = 0x100300;
    frames[2].rbp = NULL; /* Terminates chain */

    kpanic_dump_backtrace((uint64_t)&frames[0], 5);
    assert(strstr(serial_buffer, "0x100100") != NULL);
    assert(strstr(serial_buffer, "0x100200") != NULL);
    assert(strstr(serial_buffer, "0x100300") != NULL);

    printf("[PASS] test_backtrace_walker\n");
}

int main(void) {
    printf("=== Zefite OS Kernel Panic and Diagnostics Unit Tests ===\n");
    test_kpanic_basic();
    test_kpanic_with_frame();
    test_kassert();
    test_backtrace_walker();
    printf("All Kernel Panic tests PASSED successfully.\n");
    return 0;
}
