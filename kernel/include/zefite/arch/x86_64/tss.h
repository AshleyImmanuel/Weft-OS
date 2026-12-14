#ifndef ZEFITE_ARCH_X86_64_TSS_H
#define ZEFITE_ARCH_X86_64_TSS_H

#include "zefite/types.h"

#define TSS_SIZE 104

/* Hardware 64-bit Task State Segment (AMD64 / Intel 64 Architecture) */
struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
} __attribute__((packed));

/* Per-CPU SYSCALL kernel stack and temporary user-RSP scratch accessed via SWAPGS. */
struct zefite_cpu_local {
    uint64_t kernel_rsp0;      /* Offset 0: active thread kernel stack top */
    uint64_t user_rsp_scratch; /* Offset 8: transient user RSP while IF=0 on entry */
    uint32_t cpu_id;
    uint32_t reserved;
} __attribute__((packed));

void tss_init(void);
void tss_set_rsp0(uint64_t rsp0);
uint64_t tss_get_rsp0(void);
void tss_set_ist(int index, uint64_t stack_top);
struct tss64 *tss_get(void);
struct zefite_cpu_local *tss_get_cpu_local(void);

extern uint64_t zefite_active_kernel_rsp0;

#endif /* ZEFITE_ARCH_X86_64_TSS_H */
