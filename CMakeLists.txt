cmake_minimum_required(VERSION 3.20)

project(WeftOS LANGUAGES C ASM_NASM)

enable_testing()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Enforce consistent binary output directory across all subdirectories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Global freestanding bare-metal compilation flags
set(KERNEL_C_FLAGS
    -ffreestanding
    -mno-red-zone
    -fno-stack-protector
    -mno-stack-arg-probe
    -fno-pie
    -m64
    -O2
    -fno-asynchronous-unwind-tables
    -fno-exceptions
    -Wall
    -Wextra
)

# NASM 64-bit flags
set(CMAKE_ASM_NASM_FLAGS "-f win64")

# ==============================================================================
# Subsystem Source Module Definitions
# ==============================================================================

# Architecture-specific x86_64 sources
set(ZEFITE_ARCH_ASM_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boot.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/interrupts.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/switch.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/syscall_entry.asm
)

set(ZEFITE_ARCH_C_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/gdt.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/tss.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/idt.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/exceptions.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/pic.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/pit.c
)

# Core freestanding library
set(ZEFITE_LIB_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
)

# Hardware device drivers
set(ZEFITE_DRIVERS_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
)

# Core platform and diagnostics
set(ZEFITE_CORE_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/core/input.c
    ${CMAKE_SOURCE_DIR}/kernel/core/arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/core/invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/core/policy_engine.c
)

# Memory management subsystem
set(ZEFITE_MM_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/aspace.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pressure.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
)

# Process lifecycle and multitasking scheduler subsystem
set(ZEFITE_SCHED_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/process.c
    ${CMAKE_SOURCE_DIR}/kernel/core/service.c
)

# System call ABI, capability handles, IPC channels, and user boundary validation
set(ZEFITE_SYSCALL_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/core/capability.c
    ${CMAKE_SOURCE_DIR}/kernel/core/channel.c
    ${CMAKE_SOURCE_DIR}/kernel/core/uaccess.c
    ${CMAKE_SOURCE_DIR}/kernel/core/syscall.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
)

# Filesystem subsystem
set(ZEFITE_FS_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vfs.c
)

# Network stack subsystem
set(ZEFITE_NET_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/udp.c
)

# Composite kernel runtime bundle for process / syscall / integration tests
set(ZEFITE_KERNEL_FULL_CORE
    ${ZEFITE_LIB_SOURCES}
    ${ZEFITE_CORE_SOURCES}
    ${ZEFITE_MM_SOURCES}
    ${ZEFITE_SCHED_SOURCES}
    ${ZEFITE_SYSCALL_SOURCES}
    ${ZEFITE_FS_SOURCES}
)

# ==============================================================================
# Modular Subdirectories
# ==============================================================================

add_subdirectory(kernel)
add_subdirectory(tools)
add_subdirectory(tests)
