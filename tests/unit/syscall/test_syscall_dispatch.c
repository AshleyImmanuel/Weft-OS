#include <stdio.h>
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "zefite/syscall.h"
#include "zefite/uaccess.h"
#include "zefite/errno.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/tss.h"

/* Stubs for host testing */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

void serial_put_dec(uint64_t val) {
    (void)val;
}

void serial_write(const char *buf, size_t len) {
    (void)buf;
    (void)len;
}

void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

static void test_assembly_frame_layout(void) {
    assert(sizeof(struct syscall_regs) == 128);

    assert(offsetof(struct syscall_regs, r15) == 0);
    assert(offsetof(struct syscall_regs, r14) == 8);
    assert(offsetof(struct syscall_regs, r13) == 16);
    assert(offsetof(struct syscall_regs, r12) == 24);
    assert(offsetof(struct syscall_regs, r11) == 32);
    assert(offsetof(struct syscall_regs, r10) == 40);
    assert(offsetof(struct syscall_regs, r9)  == 48);
    assert(offsetof(struct syscall_regs, r8)  == 56);
    assert(offsetof(struct syscall_regs, rbp) == 64);
    assert(offsetof(struct syscall_regs, rdi) == 72);
    assert(offsetof(struct syscall_regs, rsi) == 80);
    assert(offsetof(struct syscall_regs, rdx) == 88);
    assert(offsetof(struct syscall_regs, rcx) == 96);
    assert(offsetof(struct syscall_regs, rbx) == 104);
    assert(offsetof(struct syscall_regs, rax) == 112);
    assert(offsetof(struct syscall_regs, rsp) == 120);

    printf("[PASS] test_assembly_frame_layout\n");
}

static void test_dispatch_bridge_execution(void) {
    struct syscall_regs regs;
    memset(&regs, 0, sizeof(regs));

    /* SYS_version */
    regs.rax = SYS_version;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == (uint64_t)SYS_ABI_VERSION);

    /* SYS_yield */
    regs.rax = SYS_yield;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == 0);

    /* SYS_getpid */
    regs.rax = SYS_getpid;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == 1);

    /* SYS_gettid */
    regs.rax = SYS_gettid;
    syscall_dispatch_entry(&regs);
    assert(regs.rax >= 1);

    /* SYS_time */
    regs.rax = SYS_time;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax >= 0);

    /* SYS_sleep */
    regs.rax = SYS_sleep;
    regs.rdi = 0;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == 0);

    /* SYS_write */
    const char *test_msg = "test user output";
    regs.rax = SYS_write;
    regs.rdi = 1; /* stdout */
    regs.rsi = (uint64_t)test_msg;
    regs.rdx = strlen(test_msg);
    syscall_dispatch_entry(&regs);
    assert(regs.rax == (uint64_t)strlen(test_msg));

    /* SYS_write with zero count */
    regs.rax = SYS_write;
    regs.rdi = 1;
    regs.rsi = (uint64_t)test_msg;
    regs.rdx = 0;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == 0);

    /* SYS_write with invalid fd */
    regs.rax = SYS_write;
    regs.rdi = 99;
    regs.rsi = (uint64_t)test_msg;
    regs.rdx = 5;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EBADF);

    /* SYS_sysinfo */
    struct zefite_sysinfo sysinfo_buf;
    memset(&sysinfo_buf, 0, sizeof(sysinfo_buf));
    regs.rax = SYS_sysinfo;
    regs.rdi = (uint64_t)&sysinfo_buf;
    syscall_dispatch_entry(&regs);
    assert(regs.rax == 0);
    assert(sysinfo_buf.process_count >= 1);
    assert(sysinfo_buf.thread_count >= 1);

    /* Unknown / unallocated syscall returns -ENOSYS */
    regs.rax = 999;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -ENOSYS);

    regs.rax = SYS_MAX_SYSCALL;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -ENOSYS);

    printf("[PASS] test_dispatch_bridge_execution\n");
}

static void test_validated_dispatch_failure_paths(void) {
    struct syscall_regs regs;
    memset(&regs, 0, sizeof(regs));

    /* SYS_munmap with kernel memory pointer must fail closed with -EFAULT */
    regs.rax = SYS_munmap;
    regs.rdi = KERNEL_SPACE_MIN_ADDR;
    regs.rsi = 4096;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    /* SYS_munmap with zero length must fail with -EINVAL */
    regs.rax = SYS_munmap;
    regs.rdi = 0x20000;
    regs.rsi = 0;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EINVAL);

    /* SYS_munmap with 64-bit integer wrap-around attack */
    regs.rax = SYS_munmap;
    regs.rdi = USER_SPACE_MAX_ADDR - 0x10;
    regs.rsi = 0x1000;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    /* SYS_mmap with zero length must fail with -EINVAL */
    regs.rax = SYS_mmap;
    regs.rdi = 0;
    regs.rsi = 0;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EINVAL);

    /* SYS_write with NULL buffer and non-zero count */
    regs.rax = SYS_write;
    regs.rdi = 1;
    regs.rsi = 0;
    regs.rdx = 128;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    /* SYS_read with kernel buffer pointer */
    regs.rax = SYS_read;
    regs.rdi = 0;
    regs.rsi = KERNEL_SPACE_MIN_ADDR;
    regs.rdx = 64;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    /* SYS_futex with unaligned user pointer */
    regs.rax = SYS_futex;
    regs.rdi = 0x1003; /* Odd address */
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EINVAL);

    /* SYS_open with kernel string pointer */
    regs.rax = SYS_open;
    regs.rdi = KERNEL_SPACE_MIN_ADDR;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    /* SYS_open with NULL string */
    regs.rax = SYS_open;
    regs.rdi = 0;
    syscall_dispatch_entry(&regs);
    assert((int64_t)regs.rax == -EFAULT);

    printf("[PASS] test_validated_dispatch_failure_paths\n");
}

static void test_dispatch_stress_and_churn(void) {
    struct syscall_regs regs;

    for (int i = 0; i < 10000; i++) {
        memset(&regs, 0xAA, sizeof(regs)); /* Dirty registers */

        if (i % 3 == 0) {
            regs.rax = SYS_version;
            syscall_dispatch_entry(&regs);
            assert(regs.rax == (uint64_t)SYS_ABI_VERSION);
        } else if (i % 3 == 1) {
            regs.rax = SYS_yield;
            syscall_dispatch_entry(&regs);
            assert(regs.rax == 0);
        } else {
            regs.rax = SYS_munmap;
            regs.rdi = KERNEL_SPACE_MIN_ADDR;
            regs.rsi = 4096;
            syscall_dispatch_entry(&regs);
            assert((int64_t)regs.rax == -EFAULT);
        }
    }

    printf("[PASS] test_dispatch_stress_and_churn (10,000 dispatches verified)\n");
}

static void test_sysret_frame_validation(void) {
    struct syscall_regs regs;
    memset(&regs, 0, sizeof(regs));

    /* Valid canonical lower-half Ring 3 RIP and RSP */
    regs.rcx = 0x0000000000401000ULL;
    regs.rsp = 0x0000000070000000ULL;
    assert(syscall_validate_sysret_frame(&regs));

    regs.rcx = USER_SPACE_MIN_ADDR;
    regs.rsp = USER_SPACE_MAX_ADDR;
    assert(syscall_validate_sysret_frame(&regs));

    /* Null / guard page rejection */
    regs.rcx = 0;
    regs.rsp = 0x0000000070000000ULL;
    assert(!syscall_validate_sysret_frame(&regs));

    regs.rcx = 0x0FFFULL;
    assert(!syscall_validate_sysret_frame(&regs));

    /* Non-canonical hole and kernel address rejection for RIP and RSP */
    regs.rcx = CANONICAL_GAP_START;
    assert(!syscall_validate_sysret_frame(&regs));

    regs.rcx = KERNEL_SPACE_MIN_ADDR;
    assert(!syscall_validate_sysret_frame(&regs));

    regs.rcx = 0x0000000000401000ULL;
    regs.rsp = CANONICAL_GAP_START;
    assert(!syscall_validate_sysret_frame(&regs));

    regs.rsp = KERNEL_SPACE_MIN_ADDR;
    assert(!syscall_validate_sysret_frame(&regs));

    regs.rsp = 0x100ULL;
    assert(!syscall_validate_sysret_frame(&regs));

    assert(!syscall_validate_sysret_frame(NULL));

    printf("[PASS] test_sysret_frame_validation\n");
}

static void test_cpu_local_swapgs_layout_and_rsp0_sync(void) {
    assert(offsetof(struct zefite_cpu_local, kernel_rsp0) == 0);
    assert(offsetof(struct zefite_cpu_local, user_rsp_scratch) == 8);

    tss_init();
    struct zefite_cpu_local *cpu = tss_get_cpu_local();
    assert(cpu != NULL);
    assert(cpu->kernel_rsp0 == tss_get_rsp0());
    assert(cpu->kernel_rsp0 == zefite_active_kernel_rsp0);
    assert(cpu->user_rsp_scratch == 0);

    const uint64_t custom_rsp0 = 0xFFFF80000040FFF0ULL;
    tss_set_rsp0(custom_rsp0);
    assert(tss_get_rsp0() == custom_rsp0);
    assert(zefite_active_kernel_rsp0 == custom_rsp0);
    assert(cpu->kernel_rsp0 == custom_rsp0);

    printf("[PASS] test_cpu_local_swapgs_layout_and_rsp0_sync\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Syscall Dispatch & Low-Level Frame (Phase P03)\n");
    test_assembly_frame_layout();
    test_dispatch_bridge_execution();
    test_validated_dispatch_failure_paths();
    test_sysret_frame_validation();
    test_cpu_local_swapgs_layout_and_rsp0_sync();
    test_dispatch_stress_and_churn();
    printf("All Syscall Dispatch unit tests passed successfully!\n");
    return 0;
}
