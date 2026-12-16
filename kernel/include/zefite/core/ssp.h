#ifndef ZEFITE_CORE_SSP_H
#define ZEFITE_CORE_SSP_H

#include "zefite/types.h"

/* Stack-protector runtime contract.
 *
 * The kernel and the UEFI loader compile with -fstack-protector-strong and
 * -mstack-protector-guard=global, so every protected function reads and
 * verifies the single global `__stack_chk_guard` (no TLS, which the
 * freestanding image does not set up).
 *
 * Entropy: the guard value is drawn at boot from RDRAND when the CPU
 * advertises it (CPUID.01H:ECX bit 30), mixed with RDTSC samples taken
 * around the draw. Without RDRAND the fallback mixes two RDTSC samples
 * separated by an I/O-port delay; that fallback is low-entropy and is a
 * documented first-line measure. The value is forced nonzero and is never
 * baked into the image: it lives in .bss until the entry path initializes
 * it, so the binary leaks nothing about the boot-time guard.
 *
 * Guard lifetime: initialized exactly once per boot by the image entry
 * (kernel_main for the loaded kernel, zefite_efi_main for the loader) as
 * its first action, before any other stack-protected C function runs; both
 * entry functions are exempt from protection so their own prologues never
 * read the uninitialized guard. The guard is never reseeded afterwards.
 *
 * Failure path: a mismatched epilogue calls __stack_chk_fail, which is
 * itself unprotected, reports through the serial console and enters the
 * panic handler (interrupts disabled, register-independent backtrace,
 * halt). It must stay safe to call with a corrupted caller frame. */

/* Draw and publish the boot-time guard. Call exactly once, from the image
 * entry, before any other protected function is entered. */
void ssp_init_guard(void);

#if defined(ZEFITE_SSP_SELFTEST)
/* Deliberately corrupts a protected frame's canary and returns; the
 * epilogue must trip __stack_chk_fail and the boot must end in the panic
 * handler. Runs only in the flag-gated selftest image. */
void ssp_selftest_run(void);
#endif

#endif /* ZEFITE_CORE_SSP_H */
