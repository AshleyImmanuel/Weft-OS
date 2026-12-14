#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/tss.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/syscall.h"
#include "zefite/serial.h"

bool boundary_is_canonical(uint64_t addr) {
    return cpu_is_canonical_address(addr);
}

bool boundary_is_user_address(uint64_t addr) {
    return (addr >= USER_SPACE_MIN_ADDR) && (addr <= USER_SPACE_MAX_ADDR);
}

bool boundary_is_user_range(uint64_t addr, size_t size) {
    if (size == 0) {
        return boundary_is_user_address(addr);
    }

    if (!boundary_is_user_address(addr)) {
        return false;
    }

    /* Guard against 64-bit unsigned integer wrap-around attacks */
    uint64_t end = addr + size - 1;
    if (end < addr) {
        return false;
    }

    return (end <= USER_SPACE_MAX_ADDR);
}

bool boundary_is_kernel_address(uint64_t addr) {
    return (addr >= KERNEL_SPACE_MIN_ADDR);
}

bool boundary_is_kernel_range(uint64_t addr, size_t size) {
    if (size == 0) {
        return boundary_is_kernel_address(addr);
    }

    if (!boundary_is_kernel_address(addr)) {
        return false;
    }

    uint64_t end = addr + size - 1;
    if (end < addr) {
        return false;
    }

    return true;
}

void boundary_init(void) {
#if !defined(ZEFITE_HOST_TEST) && (defined(__x86_64__) || defined(_M_X64))
    /* Enable System Call Extensions in IA32_EFER */
    uint64_t efer = read_msr(MSR_IA32_EFER);
    write_msr(MSR_IA32_EFER, efer | EFER_SCE);

    /* Program IA32_STAR MSR with Kernel CS (0x08) and User Base (0x18) */
    uint64_t star = BOUNDARY_BUILD_STAR(KERNEL_CS, USER_CS32);
    write_msr(MSR_IA32_STAR, star);

    /* Program IA32_LSTAR MSR with address of low-level syscall entry stub */
    write_msr(MSR_IA32_LSTAR, (uint64_t)&syscall_entry_stub);

    /* Program IA32_FMASK to clear RFLAGS flags on SYSCALL entry */
    write_msr(MSR_IA32_FMASK, BOUNDARY_SYSCALL_FMASK);

    /* Point IA32_KERNEL_GS_BASE at the per-CPU syscall state for SWAPGS */
    write_msr(MSR_IA32_GS_BASE, 0ULL);
    write_msr(MSR_IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)tss_get_cpu_local());

    serial_puts("[BOUNDARY] Configured IA32_EFER.SCE, IA32_STAR, IA32_LSTAR, IA32_FMASK, and KERNEL_GS_BASE\n");
#endif
}
