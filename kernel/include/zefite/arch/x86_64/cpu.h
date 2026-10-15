#ifndef ZEFITE_ARCH_X86_64_CPU_H
#define ZEFITE_ARCH_X86_64_CPU_H

#include "zefite/types.h"

#if defined(ZEFITE_HOST_TEST)
static inline void cli(void) {}
static inline void sti(void) {}
static inline void hlt(void) {}
static inline void pause(void) {
#if defined(__x86_64__) || defined(_M_X64)
    __asm__ volatile ("pause" ::: "memory");
#endif
}
static inline void io_wait(void) {}

static inline void cpu_interrupts_enable(void) {}
static inline void cpu_interrupts_disable(void) {}
static inline uint64_t cpu_interrupts_save_and_disable(void) {
    return 1; /* Mock interrupts were enabled */
}
static inline void cpu_interrupts_restore(uint64_t flags) {
    (void)flags;
}
static inline bool cpu_interrupts_enabled(void) {
    return true;
}
#else
static inline void cli(void) {
    __asm__ volatile ("cli" ::: "memory");
}

static inline void sti(void) {
    __asm__ volatile ("sti" ::: "memory");
}

static inline void hlt(void) {
    __asm__ volatile ("hlt" ::: "memory");
}

static inline void pause(void) {
    __asm__ volatile ("pause" ::: "memory");
}

static inline void io_wait(void) {
    __asm__ volatile ("outb %0, %1" : : "a"((uint8_t)0), "Nd"((uint16_t)0x80));
}

static inline void cpu_interrupts_enable(void) {
    sti();
}

static inline void cpu_interrupts_disable(void) {
    cli();
}

static inline uint64_t cpu_interrupts_save_and_disable(void) {
    uint64_t flags;
    __asm__ volatile (
        "pushfq\n\t"
        "popq %0\n\t"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );
    return flags;
}

static inline void cpu_interrupts_restore(uint64_t flags) {
    __asm__ volatile (
        "pushq %0\n\t"
        "popfq"
        :
        : "r"(flags)
        : "memory", "cc"
    );
}

static inline bool cpu_interrupts_enabled(void) {
    uint64_t flags;
    __asm__ volatile (
        "pushfq\n\t"
        "popq %0"
        : "=r"(flags)
    );
    return (flags & (1ULL << 9)) != 0;
}
#endif


static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outw(uint16_t port, uint16_t val) {
    __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    __asm__ volatile ("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline uint64_t read_cr0(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(val));
    return val;
}

static inline void write_cr0(uint64_t val) {
    __asm__ volatile ("mov %0, %%cr0" : : "r"(val) : "memory");
}

static inline uint64_t read_cr2(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(val));
    return val;
}

static inline uint64_t read_cr3(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(val));
    return val;
}

static inline void write_cr3(uint64_t val) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(val) : "memory");
}

static inline uint64_t read_cr4(void) {
    uint64_t val;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(val));
    return val;
}

static inline void write_cr4(uint64_t val) {
    __asm__ volatile ("mov %0, %%cr4" : : "r"(val) : "memory");
}

static inline uint64_t read_rflags(void) {
    uint64_t flags;
    __asm__ volatile (
        "pushfq\n\t"
        "popq %0"
        : "=r"(flags)
    );
    return flags;
}

static inline uint64_t read_msr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile ("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void write_msr(uint32_t msr, uint64_t val) {
    uint32_t low = (uint32_t)val;
    uint32_t high = (uint32_t)(val >> 32);
    __asm__ volatile ("wrmsr" : : "a"(low), "d"(high), "c"(msr) : "memory");
}

static inline void cpuid(uint32_t leaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    __asm__ volatile ("cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(0));
}

static inline bool apic_supported(void) {
    uint32_t eax, ebx, ecx, edx;
    cpuid(1, &eax, &ebx, &ecx, &edx);
    return (edx & (1U << 9)) != 0;
}

static inline bool cpu_is_canonical_address(uint64_t addr) {
    int64_t saddr = (int64_t)addr;
    int64_t sign_extended = (saddr << 16) >> 16;
    return saddr == sign_extended;
}

#endif /* ZEFITE_ARCH_X86_64_CPU_H */
