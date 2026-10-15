#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "zefite/syscall.h"
#include "zefite/uaccess.h"
#include "zefite/errno.h"
#include "zefite/arch/x86_64/boundary.h"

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

static void test_abi_version(void) {
    int64_t ver = syscall_dispatch(SYS_version, 0, 0, 0, 0, 0, 0);
    assert(ver == (int64_t)SYS_ABI_VERSION);

    uint16_t major = (uint16_t)((ver >> 16) & 0xFFFF);
    uint16_t minor = (uint16_t)(ver & 0xFFFF);

    assert(major == SYS_ABI_VERSION_MAJOR);
    assert(minor == SYS_ABI_VERSION_MINOR);
    assert(major == 1);
    assert(minor == 0);

    printf("[PASS] test_abi_version\n");
}

static void test_syscall_bounds_and_unknown(void) {
    /* Out of bounds syscall numbers must return -ENOSYS */
    int64_t ret_max = syscall_dispatch(SYS_MAX_SYSCALL, 0, 0, 0, 0, 0, 0);
    assert(ret_max == -ENOSYS);

    int64_t ret_high = syscall_dispatch(999, 0, 0, 0, 0, 0, 0);
    assert(ret_high == -ENOSYS);

    /* Unallocated slots must return -ENOSYS */
    int64_t ret_unalloc = syscall_dispatch(8, 0, 0, 0, 0, 0, 0);
    assert(ret_unalloc == -ENOSYS);

    /* Metadata lookup */
    assert(syscall_lookup(SYS_MAX_SYSCALL) == NULL);
    assert(syscall_lookup(8) == NULL);

    const struct syscall_entry *v_entry = syscall_lookup(SYS_version);
    assert(v_entry != NULL);
    assert(strcmp(v_entry->name, "sys_version") == 0);
    assert(v_entry->nargs == 0);

    const struct syscall_entry *w_entry = syscall_lookup(SYS_write);
    assert(w_entry != NULL);
    assert(strcmp(w_entry->name, "sys_write") == 0);
    assert(w_entry->nargs == 3);

    printf("[PASS] test_syscall_bounds_and_unknown\n");
}

static void test_implemented_baseline_syscalls(void) {
    int64_t yield_rc = syscall_dispatch(SYS_yield, 0, 0, 0, 0, 0, 0);
    assert(yield_rc == 0);

    int64_t pid = syscall_dispatch(SYS_getpid, 0, 0, 0, 0, 0, 0);
    assert(pid >= 1);

    int64_t tid = syscall_dispatch(SYS_gettid, 0, 0, 0, 0, 0, 0);
    assert(tid >= 1);

    int64_t uptime = syscall_dispatch(SYS_time, 0, 0, 0, 0, 0, 0);
    assert(uptime >= 0);

    printf("[PASS] test_implemented_baseline_syscalls\n");
}

static void test_pointer_validation_contracts(void) {
    /* Null and null guard page rejection */
    assert(validate_user_ptr(NULL, 16, UACCESS_READ) == -EFAULT);
    assert(validate_user_ptr((const void *)0x10, 4, UACCESS_READ) == -EFAULT);
    assert(validate_user_ptr((const void *)0xFFF, 1, UACCESS_READ) == -EFAULT);

    /* Zero length validation */
    assert(validate_user_ptr((const void *)0x1000, 0, UACCESS_READ) == -EINVAL);

    /* Valid user address range */
    assert(validate_user_ptr((const void *)0x1000, 64, UACCESS_READ) == 0);
    assert(validate_user_ptr((const void *)0x400000, 4096, UACCESS_READ | UACCESS_WRITE) == 0);

    /* Upper bound user limit */
    assert(validate_user_ptr((const void *)(USER_SPACE_MAX_ADDR - 7), 8, UACCESS_READ) == 0);
    assert(validate_user_ptr((const void *)(USER_SPACE_MAX_ADDR - 3), 8, UACCESS_READ) == -EFAULT);

    /* Integer overflow attack */
    assert(validate_user_ptr((const void *)(USER_SPACE_MAX_ADDR - 16), 32, UACCESS_READ) == -EFAULT);
    assert(validate_user_ptr((const void *)0x1000, 0xFFFFFFFFFFFFFFFFULL, UACCESS_READ) == -EFAULT);

    /* Kernel space and canonical gap rejection */
    assert(validate_user_ptr((const void *)KERNEL_SPACE_MIN_ADDR, 64, UACCESS_READ) == -EFAULT);
    assert(validate_user_ptr((const void *)CANONICAL_GAP_START, 64, UACCESS_READ) == -EFAULT);

    /* Alignment validation */
    assert(validate_user_ptr((const void *)0x1001, 4, UACCESS_ALIGNED_4) == -EINVAL);
    assert(validate_user_ptr((const void *)0x1004, 4, UACCESS_ALIGNED_4) == 0);
    assert(validate_user_ptr((const void *)0x1004, 8, UACCESS_ALIGNED_8) == -EINVAL);
    assert(validate_user_ptr((const void *)0x1008, 8, UACCESS_ALIGNED_8) == 0);

    printf("[PASS] test_pointer_validation_contracts\n");
}

static void test_string_validation_contracts(void) {
    /* Null pointer check */
    size_t out_len = 0;
    assert(validate_user_string(NULL, 64, &out_len) == -EFAULT);

    /* Invalid pointer check */
    assert(validate_user_string((const char *)KERNEL_SPACE_MIN_ADDR, 64, &out_len) == -EFAULT);

    /* In-memory mock string located in valid user address range */
    /* Note: In host test, standard user memory is mapped in the process lower half */
    const char *test_msg = "test_path/file.txt";
    size_t actual_len = strlen(test_msg);

    int rc = validate_user_string(test_msg, 64, &out_len);
    assert(rc == 0);
    assert(out_len == actual_len);

    /* Unterminated string exceeds limit */
    assert(validate_user_string(test_msg, actual_len, &out_len) == -ENAMETOOLONG);

    /* Safe string copying */
    char kernel_buf[64];
    memset(kernel_buf, 0, sizeof(kernel_buf));

    int copy_rc = copy_string_from_user(kernel_buf, test_msg, sizeof(kernel_buf));
    assert(copy_rc == (int)actual_len);
    assert(strcmp(kernel_buf, test_msg) == 0);

    printf("[PASS] test_string_validation_contracts\n");
}

static void test_safe_copy_operations(void) {
    uint32_t user_data = 0xCAFEBABE;
    uint32_t kernel_data = 0;

    int rc = copy_from_user(&kernel_data, &user_data, sizeof(uint32_t));
    assert(rc == 0);
    assert(kernel_data == 0xCAFEBABE);

    /* Invalid source rejected */
    assert(copy_from_user(&kernel_data, (const void *)KERNEL_SPACE_MIN_ADDR, 4) == -EFAULT);

    /* Invalid destination rejected */
    assert(copy_from_user(NULL, &user_data, 4) == -EINVAL);

    /* Copy to user */
    uint64_t kernel_val = 0x0123456789ABCDEFULL;
    uint64_t user_target = 0;

    rc = copy_to_user(&user_target, &kernel_val, sizeof(uint64_t));
    assert(rc == 0);
    assert(user_target == kernel_val);

    /* Typed scaled helpers */
    uint32_t u32_target = 0;
    assert(put_user_u32(&u32_target, 0x12345678) == 0);
    assert(u32_target == 0x12345678);

    uint32_t read_u32 = 0;
    assert(get_user_u32(&u32_target, &read_u32) == 0);
    assert(read_u32 == 0x12345678);

    printf("[PASS] test_safe_copy_operations\n");
}

static void test_error_macros_and_ranges(void) {
    void *valid_ptr = (void *)0x400000;
    assert(!IS_ERR(valid_ptr));

    void *err_ptr_fault = ERR_PTR(-EFAULT);
    assert(IS_ERR(err_ptr_fault));
    assert(PTR_ERR(err_ptr_fault) == -EFAULT);

    void *err_ptr_inval = ERR_PTR(-EINVAL);
    assert(IS_ERR(err_ptr_inval));
    assert(PTR_ERR(err_ptr_inval) == -EINVAL);

    /* Boundary of MAX_ERRNO (4095) */
    void *max_err = ERR_PTR(-MAX_ERRNO);
    assert(IS_ERR(max_err));
    assert(PTR_ERR(max_err) == -MAX_ERRNO);

    void *beyond_err = ERR_PTR(-MAX_ERRNO - 1);
    assert(!IS_ERR(beyond_err));

    printf("[PASS] test_error_macros_and_ranges\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Syscall ABI & User Memory Validation (Phase P02)\n");
    test_abi_version();
    test_syscall_bounds_and_unknown();
    test_implemented_baseline_syscalls();
    test_pointer_validation_contracts();
    test_string_validation_contracts();
    test_safe_copy_operations();
    test_error_macros_and_ranges();
    printf("All Syscall ABI unit tests passed successfully!\n");
    return 0;
}
