cmake_minimum_required(VERSION 3.20)

project(WeftOS LANGUAGES C ASM_NASM)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Enforce freestanding bare-metal compilation flags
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
    kernel/arch/x86_64/boot.asm
    kernel/arch/x86_64/interrupts.asm
    kernel/arch/x86_64/switch.asm
    kernel/arch/x86_64/syscall_entry.asm
)

set(ZEFITE_ARCH_C_SOURCES
    kernel/arch/x86_64/gdt.c
    kernel/arch/x86_64/tss.c
    kernel/arch/x86_64/boundary.c
    kernel/arch/x86_64/idt.c
    kernel/arch/x86_64/exceptions.c
    kernel/arch/x86_64/pic.c
    kernel/arch/x86_64/pit.c
)

# Core freestanding library
set(ZEFITE_LIB_SOURCES
    kernel/lib/kstring.c
    kernel/lib/mbr.c
    kernel/lib/sha256.c
)

# Hardware device drivers
set(ZEFITE_DRIVERS_SOURCES
    kernel/drivers/serial.c
    kernel/drivers/vblk.c
    kernel/drivers/ata.c
    kernel/drivers/part.c
    kernel/drivers/vinput.c
)

# Core platform and diagnostics
set(ZEFITE_CORE_SOURCES
    kernel/core/bootinfo.c
    kernel/core/irq.c
    kernel/core/sync.c
    kernel/core/timer.c
    kernel/core/panic.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/bcache.c
    kernel/core/input.c
)

# Memory management subsystem
set(ZEFITE_MM_SOURCES
    kernel/core/mmap.c
    kernel/core/pmm.c
    kernel/core/vmm.c
    kernel/core/aspace.c
    kernel/core/heap.c
)

# Process lifecycle and multitasking scheduler subsystem
set(ZEFITE_SCHED_SOURCES
    kernel/core/thread.c
    kernel/core/sched.c
    kernel/core/process.c
    kernel/core/service.c
)

# System call ABI, capability handles, IPC channels, and user boundary validation
set(ZEFITE_SYSCALL_SOURCES
    kernel/core/capability.c
    kernel/core/channel.c
    kernel/core/uaccess.c
    kernel/core/syscall.c
    kernel/arch/x86_64/boundary.c
)

# Filesystem subsystem
set(ZEFITE_FS_SOURCES
    kernel/fs/ext2.c
    kernel/core/vfs.c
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

# Complete Kernel Target Sources
set(KERNEL_SOURCES
    ${ZEFITE_ARCH_ASM_SOURCES}
    ${ZEFITE_ARCH_C_SOURCES}
    ${ZEFITE_DRIVERS_SOURCES}
    ${ZEFITE_KERNEL_FULL_CORE}
    kernel/kernel_main.c
)

add_executable(zefite_kernel ${KERNEL_SOURCES})

target_compile_options(zefite_kernel PRIVATE
    $<$<COMPILE_LANGUAGE:C>:${KERNEL_C_FLAGS}>
)

target_include_directories(zefite_kernel PRIVATE
    kernel/include
)

# Linker flags for bare-metal x86-64 executable
target_link_options(zefite_kernel PRIVATE
    -nostdlib
    -Wl,--image-base=0x100000
    -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/kernel/arch/x86_64/linker.ld
)

# Generate flat binary and raw image alongside the PE executable
add_custom_command(TARGET zefite_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:zefite_kernel> ${CMAKE_BINARY_DIR}/zefite_kernel.bin
    COMMENT "Generating raw kernel binary zefite_kernel.bin"
)

# Host-executable unit tests (Tier 1)
enable_testing()

add_executable(unit_tests_kstring
    tests/unit/test_kstring.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_kstring PRIVATE kernel/include)
add_test(NAME unit_tests_kstring COMMAND unit_tests_kstring)

add_executable(unit_tests_bootinfo
    tests/unit/test_bootinfo.c
    kernel/core/bootinfo.c
)
target_include_directories(unit_tests_bootinfo PRIVATE kernel/include)
add_test(NAME unit_tests_bootinfo COMMAND unit_tests_bootinfo)

add_executable(unit_tests_idt
    tests/unit/test_idt.c
)
target_include_directories(unit_tests_idt PRIVATE kernel/include)
add_test(NAME unit_tests_idt COMMAND unit_tests_idt)

add_executable(unit_tests_irq
    tests/unit/test_irq.c
    kernel/core/irq.c
    kernel/core/sync.c
)
target_include_directories(unit_tests_irq PRIVATE kernel/include)
target_compile_definitions(unit_tests_irq PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_irq COMMAND unit_tests_irq)

add_executable(unit_tests_mmap
    tests/unit/test_mmap.c
    kernel/core/mmap.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_mmap PRIVATE kernel/include)
add_test(NAME unit_tests_mmap COMMAND unit_tests_mmap)

add_executable(unit_tests_pmm
    tests/unit/test_pmm.c
    kernel/core/pmm.c
    kernel/core/mmap.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_pmm PRIVATE kernel/include)
target_compile_definitions(unit_tests_pmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pmm COMMAND unit_tests_pmm)

add_executable(unit_tests_vmm
    tests/unit/test_vmm.c
    kernel/core/vmm.c
    kernel/core/pmm.c
    kernel/core/mmap.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_vmm PRIVATE kernel/include)
target_compile_definitions(unit_tests_vmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vmm COMMAND unit_tests_vmm)

add_executable(unit_tests_heap
    tests/unit/test_heap.c
    kernel/core/heap.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_heap PRIVATE kernel/include)
target_compile_definitions(unit_tests_heap PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_heap COMMAND unit_tests_heap)

add_executable(unit_tests_timer
    tests/unit/test_timer.c
    kernel/core/timer.c
    kernel/core/sync.c
)
target_include_directories(unit_tests_timer PRIVATE kernel/include)
target_compile_definitions(unit_tests_timer PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_timer COMMAND unit_tests_timer)

add_executable(unit_tests_sync
    tests/unit/test_sync.c
    kernel/core/sync.c
)
target_include_directories(unit_tests_sync PRIVATE kernel/include)
target_compile_definitions(unit_tests_sync PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sync COMMAND unit_tests_sync)

add_executable(unit_tests_thread
    tests/unit/test_thread.c
    kernel/core/thread.c
    kernel/core/sched.c
    kernel/core/timer.c
    kernel/core/sync.c
    kernel/core/heap.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_thread PRIVATE kernel/include)
target_compile_definitions(unit_tests_thread PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_thread COMMAND unit_tests_thread)

add_executable(unit_tests_sched
    tests/unit/test_sched.c
    kernel/core/sched.c
    kernel/core/thread.c
    kernel/core/timer.c
    kernel/core/sync.c
    kernel/core/heap.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_sched PRIVATE kernel/include)
target_compile_definitions(unit_tests_sched PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sched COMMAND unit_tests_sched)

add_executable(unit_tests_preempt
    tests/unit/test_preempt.c
    kernel/core/sched.c
    kernel/core/thread.c
    kernel/core/timer.c
    kernel/core/sync.c
    kernel/core/heap.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_preempt PRIVATE kernel/include)
target_compile_definitions(unit_tests_preempt PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_preempt COMMAND unit_tests_preempt)

add_executable(unit_tests_panic
    tests/unit/test_panic.c
    kernel/core/panic.c
)
target_include_directories(unit_tests_panic PRIVATE kernel/include)
target_compile_definitions(unit_tests_panic PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_panic COMMAND unit_tests_panic)

add_executable(integration_tests_kernel_baseline
    tests/integration/test_kernel_baseline.c
    kernel/core/bootinfo.c
    kernel/core/mmap.c
    kernel/core/pmm.c
    kernel/core/vmm.c
    kernel/core/heap.c
    kernel/core/sync.c
    kernel/core/timer.c
    kernel/core/thread.c
    kernel/core/sched.c
    kernel/core/panic.c
    kernel/lib/kstring.c
)
target_include_directories(integration_tests_kernel_baseline PRIVATE kernel/include)
target_compile_definitions(integration_tests_kernel_baseline PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME integration_tests_kernel_baseline COMMAND integration_tests_kernel_baseline)

add_executable(stress_tests_kernel
    tests/stress/test_stress.c
    kernel/core/bootinfo.c
    kernel/core/mmap.c
    kernel/core/pmm.c
    kernel/core/vmm.c
    kernel/core/heap.c
    kernel/core/sync.c
    kernel/core/timer.c
    kernel/core/thread.c
    kernel/core/sched.c
    kernel/core/panic.c
    kernel/lib/kstring.c
)
target_include_directories(stress_tests_kernel PRIVATE kernel/include)
target_compile_definitions(stress_tests_kernel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME stress_tests_kernel COMMAND stress_tests_kernel)

add_executable(unit_tests_boundary
    tests/unit/test_boundary.c
    kernel/arch/x86_64/tss.c
    kernel/arch/x86_64/boundary.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_boundary PRIVATE kernel/include)
target_compile_definitions(unit_tests_boundary PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_boundary COMMAND unit_tests_boundary)

add_executable(unit_tests_syscall_abi
    tests/unit/test_syscall_abi.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_abi PRIVATE kernel/include)
target_compile_definitions(unit_tests_syscall_abi PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_abi COMMAND unit_tests_syscall_abi)

add_executable(unit_tests_syscall_dispatch
    tests/unit/test_syscall_dispatch.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_dispatch PRIVATE kernel/include)
target_compile_definitions(unit_tests_syscall_dispatch PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_dispatch COMMAND unit_tests_syscall_dispatch)

add_executable(unit_tests_aspace
    tests/unit/test_aspace.c
    ${ZEFITE_MM_SOURCES}
    kernel/arch/x86_64/boundary.c
    ${ZEFITE_LIB_SOURCES}
    kernel/core/sync.c
)
target_include_directories(unit_tests_aspace PRIVATE kernel/include)
target_compile_definitions(unit_tests_aspace PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_aspace COMMAND unit_tests_aspace)

add_executable(unit_tests_process
    tests/unit/test_process.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_process PRIVATE kernel/include)
target_compile_definitions(unit_tests_process PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_process COMMAND unit_tests_process)
add_executable(unit_tests_capability
    tests/unit/test_capability.c
    kernel/core/capability.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_capability PRIVATE kernel/include)
target_compile_definitions(unit_tests_capability PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_capability COMMAND unit_tests_capability)

add_executable(unit_tests_ipc_channel
    tests/unit/test_ipc_channel.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_ipc_channel PRIVATE kernel/include)
target_compile_definitions(unit_tests_ipc_channel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ipc_channel COMMAND unit_tests_ipc_channel)

add_executable(unit_tests_service_supervisor
    tests/unit/test_service_supervisor.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_service_supervisor PRIVATE kernel/include)
target_compile_definitions(unit_tests_service_supervisor PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_service_supervisor COMMAND unit_tests_service_supervisor)

add_executable(unit_tests_security_adversarial
    tests/unit/test_security_adversarial.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_security_adversarial PRIVATE kernel/include)
target_compile_definitions(unit_tests_security_adversarial PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_security_adversarial COMMAND unit_tests_security_adversarial)

add_executable(unit_tests_device
    tests/unit/test_device.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_device PRIVATE kernel/include)
target_compile_definitions(unit_tests_device PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_device COMMAND unit_tests_device)

add_executable(unit_tests_vblk
    tests/unit/test_vblk.c
    kernel/drivers/vblk.c
    kernel/drivers/ata.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_vblk PRIVATE kernel/include)
target_compile_definitions(unit_tests_vblk PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vblk COMMAND unit_tests_vblk)

add_executable(unit_tests_bcache
    tests/unit/test_bcache.c
    kernel/core/bcache.c
    kernel/drivers/vblk.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_bcache PRIVATE kernel/include)
target_compile_definitions(unit_tests_bcache PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_bcache COMMAND unit_tests_bcache)

add_executable(unit_tests_fs_decision
    tests/unit/test_fs_decision.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_fs_decision PRIVATE kernel/include)
target_compile_definitions(unit_tests_fs_decision PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_fs_decision COMMAND unit_tests_fs_decision)

add_executable(unit_tests_ext2_read
    tests/unit/test_ext2_read.c
    kernel/fs/ext2.c
    kernel/core/bcache.c
    kernel/drivers/vblk.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_read PRIVATE kernel/include)
target_compile_definitions(unit_tests_ext2_read PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_read COMMAND unit_tests_ext2_read)

add_executable(unit_tests_ext2_write
    tests/unit/test_ext2_write.c
    kernel/fs/ext2.c
    kernel/core/bcache.c
    kernel/drivers/vblk.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_write PRIVATE kernel/include)
target_compile_definitions(unit_tests_ext2_write PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_write COMMAND unit_tests_ext2_write)

add_executable(unit_tests_vfs
    tests/unit/test_vfs.c
    ${ZEFITE_KERNEL_FULL_CORE}
    kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs PRIVATE kernel/include)
target_compile_definitions(unit_tests_vfs PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs COMMAND unit_tests_vfs)

add_executable(unit_tests_vfs_mount
    tests/unit/test_vfs_mount.c
    ${ZEFITE_KERNEL_FULL_CORE}
    kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs_mount PRIVATE kernel/include)
target_compile_definitions(unit_tests_vfs_mount PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs_mount COMMAND unit_tests_vfs_mount)

add_executable(unit_tests_persistence
    tests/unit/test_persistence.c
    ${ZEFITE_KERNEL_FULL_CORE}
    kernel/drivers/vblk.c
)
target_include_directories(unit_tests_persistence PRIVATE kernel/include)
target_compile_definitions(unit_tests_persistence PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_persistence COMMAND unit_tests_persistence)

add_executable(unit_tests_input
    tests/unit/test_input.c
    kernel/core/input.c
    kernel/drivers/vinput.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_input PRIVATE kernel/include)
target_compile_definitions(unit_tests_input PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_input COMMAND unit_tests_input)

add_executable(unit_tests_devmgr
    tests/unit/test_devmgr.c
    kernel/core/devmgr.c
    kernel/core/device.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_devmgr PRIVATE kernel/include)
target_compile_definitions(unit_tests_devmgr PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_devmgr COMMAND unit_tests_devmgr)

add_executable(unit_tests_storage_fault
    tests/unit/test_storage_fault.c
    kernel/fs/ext2.c
    kernel/core/bcache.c
    kernel/drivers/vblk.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_storage_fault PRIVATE kernel/include)
target_compile_definitions(unit_tests_storage_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_storage_fault COMMAND unit_tests_storage_fault)

# Disk image builder utility
add_executable(mkzefite_image
    tools/mkimage/main.c
    kernel/lib/image_builder.c
    kernel/lib/mbr.c
    kernel/lib/sha256.c
    kernel/fs/ext2.c
    kernel/drivers/vblk.c
    kernel/core/bcache.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(mkzefite_image PRIVATE kernel/include)
target_compile_definitions(mkzefite_image PRIVATE ZEFITE_HOST_TEST=1)

# Disk image builder unit tests
add_executable(unit_tests_image_builder
    tests/unit/test_image_builder.c
    kernel/lib/image_builder.c
    kernel/lib/mbr.c
    kernel/lib/sha256.c
    kernel/fs/ext2.c
    kernel/drivers/vblk.c
    kernel/core/bcache.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
)
target_include_directories(unit_tests_image_builder PRIVATE kernel/include)
target_compile_definitions(unit_tests_image_builder PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_image_builder COMMAND unit_tests_image_builder)

# Partition block device and MBR probe unit tests
add_executable(unit_tests_part
    tests/unit/test_part.c
    kernel/drivers/part.c
    kernel/drivers/vblk.c
    kernel/drivers/ata.c
    kernel/lib/mbr.c
    kernel/lib/sha256.c
    kernel/lib/image_builder.c
    kernel/core/bcache.c
    kernel/core/device.c
    kernel/core/devmgr.c
    kernel/core/sync.c
    kernel/lib/kstring.c
    kernel/fs/ext2.c
)
target_include_directories(unit_tests_part PRIVATE kernel/include)
target_compile_definitions(unit_tests_part PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_part COMMAND unit_tests_part)
