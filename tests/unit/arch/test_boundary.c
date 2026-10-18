#include <stdio.h>
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "zefite/arch/x86_64/tss.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/boundary.h"

static void test_tss_structure_layout(void) {
    assert(sizeof(struct tss64) == 104);
    assert(offsetof(struct tss64, reserved0) == 0);
    assert(offsetof(struct tss64, rsp0) == 4);
    assert(offsetof(struct tss64, rsp1) == 12);
    assert(offsetof(struct tss64, rsp2) == 20);
    assert(offsetof(struct tss64, reserved1) == 28);
    assert(offsetof(struct tss64, ist1) == 36);
    assert(offsetof(struct tss64, ist2) == 44);
    assert(offsetof(struct tss64, ist3) == 52);
    assert(offsetof(struct tss64, ist4) == 60);
    assert(offsetof(struct tss64, ist5) == 68);
    assert(offsetof(struct tss64, ist6) == 76);
    assert(offsetof(struct tss64, ist7) == 84);
    assert(offsetof(struct tss64, reserved2) == 92);
    assert(offsetof(struct tss64, reserved3) == 100);
    assert(offsetof(struct tss64, iopb_offset) == 102);

    /* Test runtime TSS initialization and stack pointer manipulation */
    tss_init();
    struct tss64 *tss = tss_get();
    assert(tss != NULL);
    assert(tss->iopb_offset == sizeof(struct tss64));
    assert(tss->rsp0 != 0);

    uint64_t mock_rsp0 = 0xFFFF800000100000ULL;
    tss_set_rsp0(mock_rsp0);
    assert(tss_get_rsp0() == mock_rsp0);
    assert(tss->rsp0 == mock_rsp0);

    uint64_t mock_ist1 = 0xFFFF800000200000ULL;
    tss_set_ist(1, mock_ist1);
    assert(tss->ist1 == mock_ist1);

    printf("[PASS] test_tss_structure_layout\n");
}

static void test_gdt_tss_packing(void) {
    assert(sizeof(struct gdt_tss_entry) == 16);

    struct gdt_tss_entry entry;
    memset(&entry, 0, sizeof(entry));

    uint64_t base = 0xFFFF800012345678ULL;
    uint32_t limit = sizeof(struct tss64) - 1;

    entry.limit_low   = (uint16_t)(limit & 0xFFFF);
    entry.base_low    = (uint16_t)(base & 0xFFFF);
    entry.base_middle = (uint8_t)((base >> 16) & 0xFF);
    entry.access      = 0x89; /* 64-bit TSS Available */
    entry.granularity = (uint8_t)((limit >> 16) & 0x0F);
    entry.base_high   = (uint8_t)((base >> 24) & 0xFF);
    entry.base_upper  = (uint32_t)((base >> 32) & 0xFFFFFFFF);
    entry.reserved    = 0;

    assert(entry.access == 0x89);
    assert(entry.limit_low == (sizeof(struct tss64) - 1));

    /* Reconstruct 64-bit base address from the 4 segmented base fields */
    uint64_t reconstructed_base = ((uint64_t)entry.base_upper << 32) |
                                  ((uint64_t)entry.base_high << 24)  |
                                  ((uint64_t)entry.base_middle << 16)|
                                  (uint64_t)entry.base_low;
    assert(reconstructed_base == base);

    printf("[PASS] test_gdt_tss_packing\n");
}

static void test_star_msr_calculation(void) {
    assert(KERNEL_CS == 0x08);
    assert(KERNEL_DS == 0x10);
    assert(USER_CS32 == 0x18);
    assert(USER_DS   == 0x20);
    assert(USER_CS64 == 0x28);
    assert(TSS_SELECTOR == 0x30);

    /* Verify IA32_STAR bitfield packing */
    uint64_t star = BOUNDARY_BUILD_STAR(KERNEL_CS, USER_CS32);

    uint16_t kernel_cs_in_star = (uint16_t)((star >> 32) & 0xFFFF);
    uint16_t user_cs32_in_star = (uint16_t)((star >> 48) & 0xFFFF);

    assert(kernel_cs_in_star == 0x08);
    assert(user_cs32_in_star == 0x18);

    /* Verify AMD64/Intel 64 hardware SYSRET target selector computation */
    uint16_t hw_sysret_ss = (uint16_t)((user_cs32_in_star + 8) | USER_RPL);
    uint16_t hw_sysret_cs = (uint16_t)((user_cs32_in_star + 16) | USER_RPL);

    assert(hw_sysret_ss == USER_DS_SELECTOR);
    assert(hw_sysret_cs == USER_CS_SELECTOR);
    assert(hw_sysret_ss == 0x23);
    assert(hw_sysret_cs == 0x2B);

    /* Verify FMASK clears interrupt and direction flags */
    assert((BOUNDARY_SYSCALL_FMASK & RFLAGS_IF) != 0);
    assert((BOUNDARY_SYSCALL_FMASK & RFLAGS_DF) != 0);
    assert((BOUNDARY_SYSCALL_FMASK & RFLAGS_TF) != 0);

    printf("[PASS] test_star_msr_calculation\n");
}

static void test_canonical_and_user_address_validation(void) {
    /* Canonical testing */
    assert(boundary_is_canonical(0x0000000000000000ULL));
    assert(boundary_is_canonical(0x00007FFFFFFFFFFFULL));
    assert(!boundary_is_canonical(0x0000800000000000ULL));
    assert(!boundary_is_canonical(0xFFFF7FFFFFFFFFFFULL));
    assert(boundary_is_canonical(0xFFFF800000000000ULL));
    assert(boundary_is_canonical(0xFFFFFFFFFFFFFFFFULL));

    /* User address boundary testing */
    assert(!boundary_is_user_address(0x0000000000000000ULL)); /* Null pointer guarded */
    assert(!boundary_is_user_address(0x0000000000000FFFULL)); /* Guard page */
    assert(boundary_is_user_address(USER_SPACE_MIN_ADDR));    /* 0x1000 */
    assert(boundary_is_user_address(0x0000000000400000ULL));  /* Standard user text */
    assert(boundary_is_user_address(USER_SPACE_MAX_ADDR));    /* 0x00007FFFFFFFFFFF */
    assert(!boundary_is_user_address(CANONICAL_GAP_START));   /* Non-canonical gap */
    assert(!boundary_is_user_address(KERNEL_SPACE_MIN_ADDR)); /* Kernel space */

    /* User buffer range validation */
    assert(boundary_is_user_range(0x10000, 4096));
    assert(boundary_is_user_range(USER_SPACE_MAX_ADDR - 0xFFF, 0x1000));
    assert(!boundary_is_user_range(0, 16));                    /* Null range rejected */
    assert(!boundary_is_user_range(USER_SPACE_MAX_ADDR, 2));   /* Extends into gap */
    assert(!boundary_is_user_range(CANONICAL_GAP_START, 100)); /* Gap rejected */
    assert(!boundary_is_user_range(KERNEL_SPACE_MIN_ADDR, 64));/* Kernel space rejected */

    /* Integer overflow attack prevention */
    assert(!boundary_is_user_range(USER_SPACE_MAX_ADDR - 0x10, 0x1000));
    assert(!boundary_is_user_range(0x1000, 0xFFFFFFFFFFFFFFFFULL));

    /* Kernel address & range testing */
    assert(!boundary_is_kernel_address(0x0000000000400000ULL));
    assert(!boundary_is_kernel_address(CANONICAL_GAP_START));
    assert(boundary_is_kernel_address(KERNEL_SPACE_MIN_ADDR));
    assert(boundary_is_kernel_range(KERNEL_SPACE_MIN_ADDR, 0x100000));
    assert(!boundary_is_kernel_range(0x400000, 1024));

    printf("[PASS] test_canonical_and_user_address_validation\n");
}

static void test_register_sanitation_bitmask(void) {
    /* Verify caller-saved registers mask */
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_RAX) == 0); /* RAX holds return code */
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_RCX) != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_RDX) != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_RSI) != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_RDI) != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_R8)  != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_R9)  != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_R10) != 0);
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_R11) != 0);

    /* Verify callee-saved registers mask */
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_RBX) != 0);
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_RBP) != 0);
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_R12) != 0);
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_R13) != 0);
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_R14) != 0);
    assert((REG_SANITIZE_CALLEE_SAVED & REG_SANITIZE_R15) != 0);

    /* Caller and callee-saved masks must be completely disjoint */
    assert((REG_SANITIZE_CALLER_SAVED & REG_SANITIZE_CALLEE_SAVED) == 0);

    printf("[PASS] test_register_sanitation_bitmask\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: Kernel/User Boundary & TSS64 (Phase P01)\n");
    test_tss_structure_layout();
    test_gdt_tss_packing();
    test_star_msr_calculation();
    test_canonical_and_user_address_validation();
    test_register_sanitation_bitmask();
    printf("All Kernel/User Boundary unit tests passed successfully!\n");
    return 0;
}
