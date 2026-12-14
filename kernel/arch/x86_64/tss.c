#include "zefite/arch/x86_64/tss.h"
#include "zefite/kstring.h"
#include "zefite/serial.h"

static struct tss64 default_tss;
static struct zefite_cpu_local bsp_cpu_local;
static uint8_t early_kernel_stack[4096] __attribute__((aligned(16)));
static uint8_t double_fault_stack[4096] __attribute__((aligned(16)));
uint64_t zefite_active_kernel_rsp0 = 0;

void tss_init(void) {
    kmemset(&default_tss, 0, sizeof(default_tss));
    kmemset(&bsp_cpu_local, 0, sizeof(bsp_cpu_local));

    /* Initialize Ring 0 stack pointer for early interrupt/fault recovery */
    default_tss.rsp0 = (uint64_t)&early_kernel_stack[sizeof(early_kernel_stack)];
    zefite_active_kernel_rsp0 = default_tss.rsp0;
    bsp_cpu_local.kernel_rsp0 = default_tss.rsp0;

    /* Initialize IST1 with dedicated emergency stack for Double Fault (#DF) */
    tss_set_ist(1, (uint64_t)&double_fault_stack[sizeof(double_fault_stack)]);

    /* Point IOPB past end of TSS to deny direct Ring 3 user port I/O */
    default_tss.iopb_offset = (uint16_t)sizeof(struct tss64);

#if !defined(ZEFITE_HOST_TEST)
    serial_puts("[TSS] Initialized 64-bit Task State Segment (RSP0 and IST1 configured)\n");
#endif
}

void tss_set_rsp0(uint64_t rsp0) {
    default_tss.rsp0 = rsp0;
    zefite_active_kernel_rsp0 = rsp0;
    bsp_cpu_local.kernel_rsp0 = rsp0;
}

uint64_t tss_get_rsp0(void) {
    return default_tss.rsp0;
}

void tss_set_ist(int index, uint64_t stack_top) {
    switch (index) {
        case 1: default_tss.ist1 = stack_top; break;
        case 2: default_tss.ist2 = stack_top; break;
        case 3: default_tss.ist3 = stack_top; break;
        case 4: default_tss.ist4 = stack_top; break;
        case 5: default_tss.ist5 = stack_top; break;
        case 6: default_tss.ist6 = stack_top; break;
        case 7: default_tss.ist7 = stack_top; break;
        default: break;
    }
}

struct tss64 *tss_get(void) {
    return &default_tss;
}

struct zefite_cpu_local *tss_get_cpu_local(void) {
    return &bsp_cpu_local;
}
