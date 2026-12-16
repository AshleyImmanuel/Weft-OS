#include "zefite/core/ssp.h"
#include "zefite/serial.h"
#include "zefite/panic.h"
#include "zefite/arch/x86_64/cpu.h"

/* The single global canary. It stays zero (BSS) until the image entry calls
 * ssp_init_guard; no protected function may run before that. */
uintptr_t __stack_chk_guard;

#if !defined(ZEFITE_HOST_TEST)

static uint64_t ssp_rdtsc(void) {
    uint32_t lo = 0U;
    uint32_t hi = 0U;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static bool ssp_have_rdrand(void) {
    uint32_t eax = 0U;
    uint32_t ebx = 0U;
    uint32_t ecx = 0U;
    uint32_t edx = 0U;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1U));
    return (ecx & (1U << 30)) != 0U;
}

static bool ssp_rdrand64(uint64_t *out) {
    for (int attempt = 0; attempt < 16; attempt++) {
        uint64_t value = 0U;
        uint8_t ok = 0U;
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(value), "=q"(ok) :: "cc");
        if (ok) {
            *out = value;
            return true;
        }
    }
    return false;
}

void ssp_init_guard(void) {
    uint64_t value = 0U;

    if (ssp_have_rdrand()) {
        uint64_t rand_word = 0U;
        if (ssp_rdrand64(&rand_word)) {
            value = rand_word;
        }
    }

    /* Mix TSC samples from around the draw: different boot timing perturbs
     * the value even when the entropy source repeats. */
    uint64_t before = ssp_rdtsc();
    io_wait();
    uint64_t after = ssp_rdtsc();
    value ^= (before << 17) ^ (after >> 13) ^ (before * after);

    /* A zero guard is a constant any overwrite matches; force a nonzero
     * sentinel bit if the mix collapsed. */
    if (value == 0U) {
        value = 0x5A5A5A5A5A5A5A5AULL ^ after;
    }

    __stack_chk_guard = (uintptr_t)value;
}

#else /* ZEFITE_HOST_TEST */

void ssp_init_guard(void) {
    __stack_chk_guard = (uintptr_t)0x5A5A5A5A5A5A5A5AULL;
}

#endif /* ZEFITE_HOST_TEST */

__attribute__((no_stack_protector))
void __stack_chk_fail(void) {
#if defined(ZEFITE_HOST_TEST)
    /* Host targets compile kernel sources with the toolchain-default
     * protector (TLS guard, libssp runtime), so this global-guard fail
     * handler is dead code there; it only has to link and be loud. */
    __builtin_trap();
#else
    /* Deliberately minimal and unprotected: the caller's frame is corrupted,
     * so nothing here may rely on stack contents beyond its own frame. The
     * panic handler disables interrupts, dumps an rbp-chained backtrace and
     * halts. */
#if defined(ZEFITE_SSP_SELFTEST)
    serial_puts("[SSP_SELFTEST_TRIGGERED]\n");
#endif
    serial_puts("stack-protector: canary mismatch detected\n");
    kpanic_with_frame("Stack canary corrupted", NULL);
#endif
}

#if defined(ZEFITE_SSP_SELFTEST)

__attribute__((noinline))
static void ssp_selftest_smash_frame(void) {
    volatile char probe[16];
    probe[0] = 1;
    /* GCC on x86-64 places the canary slot immediately below the saved
     * frame pointer; verified in the built image's disassembly. */
    uintptr_t rbp = (uintptr_t)__builtin_frame_address(0);
    *(volatile uintptr_t *)(rbp - sizeof(uintptr_t)) = 0xDEADBEEFCAFEBABEULL;
    (void)probe;
}

void ssp_selftest_run(void) {
    serial_puts("[SSP_SELFTEST] corrupting canary\n");
    ssp_selftest_smash_frame();
    /* Returning must not reach this line: the epilogue check fails first. */
    serial_puts("[SSP_SELFTEST] ERROR: corrupted frame returned\n");
}

#endif /* ZEFITE_SSP_SELFTEST */
