#ifndef ZEFITE_ARCH_X86_64_BOUNDARY_H
#define ZEFITE_ARCH_X86_64_BOUNDARY_H

#include "zefite/types.h"

/* Canonical 48-bit Virtual Address Boundaries */
#define USER_SPACE_MIN_ADDR     0x0000000000001000ULL /* Guard 4 KiB null page */
#define USER_SPACE_MAX_ADDR     0x00007FFFFFFFFFFFULL /* Lower 128 TiB canonical space */
#define CANONICAL_GAP_START     0x0000800000000000ULL
#define CANONICAL_GAP_END       0xFFFF7FFFFFFFFFFFULL
#define KERNEL_SPACE_MIN_ADDR   0xFFFF800000000000ULL /* Upper 128 TiB canonical space */
#define KERNEL_SPACE_MAX_ADDR   0xFFFFFFFFFFFFFFFFULL

/* Model-Specific Registers (MSRs) for SYSCALL/SYSRET */
#define MSR_IA32_EFER           0xC0000080
#define MSR_IA32_STAR           0xC0000081
#define MSR_IA32_LSTAR          0xC0000082
#define MSR_IA32_FMASK          0xC0000084
#define MSR_IA32_FS_BASE        0xC0000100
#define MSR_IA32_GS_BASE        0xC0000101
#define MSR_IA32_KERNEL_GS_BASE 0xC0000102

/* EFER Bitflags */
#define EFER_SCE                (1ULL << 0) /* System Call Extensions */
#define EFER_NXE                (1ULL << 11) /* No-Execute Enable */

/* RFLAGS Bitflags for FMASK Clearing */
#define RFLAGS_TF               (1ULL << 8)  /* Trap Flag */
#define RFLAGS_IF               (1ULL << 9)  /* Interrupt Enable Flag */
#define RFLAGS_DF               (1ULL << 10) /* Direction Flag */
#define RFLAGS_IOPL             (3ULL << 12) /* I/O Privilege Level */
#define RFLAGS_NT               (1ULL << 14) /* Nested Task Flag */
#define RFLAGS_AC               (1ULL << 18) /* Alignment Check */

#define BOUNDARY_SYSCALL_FMASK  (RFLAGS_IF | RFLAGS_DF | RFLAGS_TF | RFLAGS_IOPL | RFLAGS_NT | RFLAGS_AC)

/* STAR Register Layout Builder
 * Bits [47:32]: Target Kernel CS on SYSCALL (Hardware automatically adds 8 for SS)
 * Bits [63:48]: Base User CS on SYSRET (Hardware loads SS from base+8 and 64-bit CS from base+16)
 */
#define BOUNDARY_BUILD_STAR(kernel_cs, user_cs32_base) \
    (((uint64_t)(user_cs32_base) << 48) | ((uint64_t)(kernel_cs) << 32))

/* Register Sanitation Masks for Ring 0 -> Ring 3 Transitions */
#define REG_SANITIZE_RAX        (1U << 0)
#define REG_SANITIZE_RCX        (1U << 1)
#define REG_SANITIZE_RDX        (1U << 2)
#define REG_SANITIZE_RBX        (1U << 3)
#define REG_SANITIZE_RSP        (1U << 4)
#define REG_SANITIZE_RBP        (1U << 5)
#define REG_SANITIZE_RSI        (1U << 6)
#define REG_SANITIZE_RDI        (1U << 7)
#define REG_SANITIZE_R8         (1U << 8)
#define REG_SANITIZE_R9         (1U << 9)
#define REG_SANITIZE_R10        (1U << 10)
#define REG_SANITIZE_R11        (1U << 11)
#define REG_SANITIZE_R12        (1U << 12)
#define REG_SANITIZE_R13        (1U << 13)
#define REG_SANITIZE_R14        (1U << 14)
#define REG_SANITIZE_R15        (1U << 15)

#define REG_SANITIZE_CALLER_SAVED (REG_SANITIZE_RCX | REG_SANITIZE_RDX | REG_SANITIZE_RSI | \
                                   REG_SANITIZE_RDI | REG_SANITIZE_R8  | REG_SANITIZE_R9  | \
                                   REG_SANITIZE_R10 | REG_SANITIZE_R11)

#define REG_SANITIZE_CALLEE_SAVED (REG_SANITIZE_RBX | REG_SANITIZE_RBP | REG_SANITIZE_R12 | \
                                   REG_SANITIZE_R13 | REG_SANITIZE_R14 | REG_SANITIZE_R15)

#define REG_SANITIZE_ALL          0xFFFFU

/* Boundary Validation Contract */
bool boundary_is_canonical(uint64_t addr);
bool boundary_is_user_address(uint64_t addr);
bool boundary_is_user_range(uint64_t addr, size_t size);
bool boundary_is_kernel_address(uint64_t addr);
bool boundary_is_kernel_range(uint64_t addr, size_t size);

void boundary_init(void);

#endif /* ZEFITE_ARCH_X86_64_BOUNDARY_H */
