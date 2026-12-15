#ifndef ZEFITE_ARCH_X86_64_RING3_SELFTEST_H
#define ZEFITE_ARCH_X86_64_RING3_SELFTEST_H

#include <stdint.h>

/* Ring 3 syscall/sysretq round-trip boot self-test (TE01). Compiled into the
   kernel only when ZEFITE_RING3_SELFTEST is defined; the production image
   never transitions to Ring 3 (ADR-0137, boundary proposal still owner-gated).

   The test drops to Ring 3 through IRETQ on a dedicated kernel stack and
   requires two full round trips through the production syscall_entry_stub:
   a ping whose argument must return bitwise inverted, then an exit whose
   handler restores the kernel address space and resumes the boot thread. */

void ring3_selftest_run(uint64_t image_start, uint64_t image_end);
int64_t ring3_selftest_sys_ping(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5);
int64_t ring3_selftest_sys_exit(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5);

/* Position-independent Ring 3 payload; see ring3_selftest.asm. */
extern const uint8_t ring3_selftest_user_start[];
extern const uint8_t ring3_selftest_user_end[];

/* Asm control transfers: enter never returns normally; the exit syscall
   handler calls finish, which resumes ring3_selftest_run. */
void ring3_selftest_enter(uint64_t user_rip, uint64_t user_rsp, uint64_t kernel_stack_top);
void ring3_selftest_finish(void);

#endif /* ZEFITE_ARCH_X86_64_RING3_SELFTEST_H */
