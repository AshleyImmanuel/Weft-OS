# ==============================================================================
# Zefite OS - Automated Host Test Suites (Tier 1 CTest)
# ==============================================================================

enable_testing()

# ------------------------------------------------------------------------------
# 1. Kernel Architecture, Core Primitives, and Memory Management
# ------------------------------------------------------------------------------

add_executable(unit_tests_kstring
    ${CMAKE_SOURCE_DIR}/tests/unit/test_kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_kstring PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_kstring COMMAND unit_tests_kstring)

add_executable(unit_tests_bootinfo
    ${CMAKE_SOURCE_DIR}/tests/unit/test_bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
)
target_include_directories(unit_tests_bootinfo PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_bootinfo COMMAND unit_tests_bootinfo)

add_executable(unit_tests_idt
    ${CMAKE_SOURCE_DIR}/tests/unit/test_idt.c
)
target_include_directories(unit_tests_idt PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_idt COMMAND unit_tests_idt)

add_executable(unit_tests_irq
    ${CMAKE_SOURCE_DIR}/tests/unit/test_irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_irq PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_irq PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_irq COMMAND unit_tests_irq)

add_executable(unit_tests_mmap
    ${CMAKE_SOURCE_DIR}/tests/unit/test_mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_mmap PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_mmap COMMAND unit_tests_mmap)

add_executable(unit_tests_pmm
    ${CMAKE_SOURCE_DIR}/tests/unit/test_pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pmm PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pmm COMMAND unit_tests_pmm)

add_executable(unit_tests_vmm
    ${CMAKE_SOURCE_DIR}/tests/unit/test_vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_vmm PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vmm COMMAND unit_tests_vmm)

add_executable(unit_tests_heap
    ${CMAKE_SOURCE_DIR}/tests/unit/test_heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_heap PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_heap PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_heap COMMAND unit_tests_heap)

add_executable(unit_tests_timer
    ${CMAKE_SOURCE_DIR}/tests/unit/test_timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_timer PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_timer PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_timer COMMAND unit_tests_timer)

add_executable(unit_tests_sync
    ${CMAKE_SOURCE_DIR}/tests/unit/test_sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_sync PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_sync PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sync COMMAND unit_tests_sync)

add_executable(unit_tests_thread
    ${CMAKE_SOURCE_DIR}/tests/unit/test_thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_thread PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_thread PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_thread COMMAND unit_tests_thread)

add_executable(unit_tests_sched
    ${CMAKE_SOURCE_DIR}/tests/unit/test_sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_sched PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_sched PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sched COMMAND unit_tests_sched)

add_executable(unit_tests_preempt
    ${CMAKE_SOURCE_DIR}/tests/unit/test_preempt.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_preempt PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_preempt PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_preempt COMMAND unit_tests_preempt)

add_executable(unit_tests_panic
    ${CMAKE_SOURCE_DIR}/tests/unit/test_panic.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
)
target_include_directories(unit_tests_panic PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_panic PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_panic COMMAND unit_tests_panic)

# ------------------------------------------------------------------------------
# 2. Integration & Stress Suites
# ------------------------------------------------------------------------------

add_executable(integration_tests_kernel_baseline
    ${CMAKE_SOURCE_DIR}/tests/integration/test_kernel_baseline.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(integration_tests_kernel_baseline PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_kernel_baseline PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME integration_tests_kernel_baseline COMMAND integration_tests_kernel_baseline)

add_executable(stress_tests_kernel
    ${CMAKE_SOURCE_DIR}/tests/stress/test_stress.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(stress_tests_kernel PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(stress_tests_kernel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME stress_tests_kernel COMMAND stress_tests_kernel)

# ------------------------------------------------------------------------------
# 3. Privilege Boundary, Syscall ABI, Capabilities, and IPC
# ------------------------------------------------------------------------------

add_executable(unit_tests_boundary
    ${CMAKE_SOURCE_DIR}/tests/unit/test_boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/tss.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_boundary PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_boundary PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_boundary COMMAND unit_tests_boundary)

add_executable(unit_tests_syscall_abi
    ${CMAKE_SOURCE_DIR}/tests/unit/test_syscall_abi.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_abi PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_syscall_abi PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_abi COMMAND unit_tests_syscall_abi)

add_executable(unit_tests_syscall_dispatch
    ${CMAKE_SOURCE_DIR}/tests/unit/test_syscall_dispatch.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_syscall_dispatch PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_dispatch COMMAND unit_tests_syscall_dispatch)

add_executable(unit_tests_aspace
    ${CMAKE_SOURCE_DIR}/tests/unit/test_aspace.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${ZEFITE_LIB_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_aspace PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_aspace PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_aspace COMMAND unit_tests_aspace)

add_executable(unit_tests_process
    ${CMAKE_SOURCE_DIR}/tests/unit/test_process.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_process PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_process PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_process COMMAND unit_tests_process)

add_executable(unit_tests_capability
    ${CMAKE_SOURCE_DIR}/tests/unit/test_capability.c
    ${CMAKE_SOURCE_DIR}/kernel/core/capability.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_capability PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_capability PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_capability COMMAND unit_tests_capability)

add_executable(unit_tests_ipc_channel
    ${CMAKE_SOURCE_DIR}/tests/unit/test_ipc_channel.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_ipc_channel PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ipc_channel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ipc_channel COMMAND unit_tests_ipc_channel)

add_executable(unit_tests_service_supervisor
    ${CMAKE_SOURCE_DIR}/tests/unit/test_service_supervisor.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_service_supervisor PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_service_supervisor PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_service_supervisor COMMAND unit_tests_service_supervisor)

add_executable(unit_tests_security_adversarial
    ${CMAKE_SOURCE_DIR}/tests/unit/test_security_adversarial.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_security_adversarial PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_security_adversarial PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_security_adversarial COMMAND unit_tests_security_adversarial)

# ------------------------------------------------------------------------------
# 4. Storage, Block Cache, Filesystem Drivers, and Devices
# ------------------------------------------------------------------------------

add_executable(unit_tests_device
    ${CMAKE_SOURCE_DIR}/tests/unit/test_device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_device PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_device PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_device COMMAND unit_tests_device)

add_executable(unit_tests_vblk
    ${CMAKE_SOURCE_DIR}/tests/unit/test_vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_vblk PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vblk PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vblk COMMAND unit_tests_vblk)

add_executable(unit_tests_bcache
    ${CMAKE_SOURCE_DIR}/tests/unit/test_bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_bcache PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_bcache PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_bcache COMMAND unit_tests_bcache)

add_executable(unit_tests_fs_decision
    ${CMAKE_SOURCE_DIR}/tests/unit/test_fs_decision.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_fs_decision PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_fs_decision PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_fs_decision COMMAND unit_tests_fs_decision)

add_executable(unit_tests_ext2_read
    ${CMAKE_SOURCE_DIR}/tests/unit/test_ext2_read.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_read PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ext2_read PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_read COMMAND unit_tests_ext2_read)

add_executable(unit_tests_ext2_write
    ${CMAKE_SOURCE_DIR}/tests/unit/test_ext2_write.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_write PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ext2_write PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_write COMMAND unit_tests_ext2_write)

add_executable(unit_tests_vfs
    ${CMAKE_SOURCE_DIR}/tests/unit/test_vfs.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vfs PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs COMMAND unit_tests_vfs)

add_executable(unit_tests_vfs_mount
    ${CMAKE_SOURCE_DIR}/tests/unit/test_vfs_mount.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs_mount PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vfs_mount PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs_mount COMMAND unit_tests_vfs_mount)

add_executable(unit_tests_persistence
    ${CMAKE_SOURCE_DIR}/tests/unit/test_persistence.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_persistence PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_persistence PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_persistence COMMAND unit_tests_persistence)

add_executable(unit_tests_input
    ${CMAKE_SOURCE_DIR}/tests/unit/test_input.c
    ${CMAKE_SOURCE_DIR}/kernel/core/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_input PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_input PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_input COMMAND unit_tests_input)

add_executable(unit_tests_devmgr
    ${CMAKE_SOURCE_DIR}/tests/unit/test_devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_devmgr PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_devmgr PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_devmgr COMMAND unit_tests_devmgr)

add_executable(unit_tests_storage_fault
    ${CMAKE_SOURCE_DIR}/tests/unit/test_storage_fault.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_storage_fault PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_storage_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_storage_fault COMMAND unit_tests_storage_fault)

add_executable(unit_tests_image_builder
    ${CMAKE_SOURCE_DIR}/tests/unit/test_image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_image_builder PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_image_builder PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_image_builder COMMAND unit_tests_image_builder)

add_executable(unit_tests_part
    ${CMAKE_SOURCE_DIR}/tests/unit/test_part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
)
target_include_directories(unit_tests_part PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_part PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_part COMMAND unit_tests_part)

# ------------------------------------------------------------------------------
# 5. Network Subsystem & Virtual NIC Drivers (Stage E)
# ------------------------------------------------------------------------------

add_executable(unit_tests_netdev
    ${CMAKE_SOURCE_DIR}/tests/unit/test_netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_netdev PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_netdev PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_netdev COMMAND unit_tests_netdev)

add_executable(unit_tests_loopback
    ${CMAKE_SOURCE_DIR}/tests/unit/test_loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_loopback PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_loopback PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_loopback COMMAND unit_tests_loopback)

add_executable(unit_tests_ethernet
    ${CMAKE_SOURCE_DIR}/tests/unit/test_ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ethernet PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ethernet PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ethernet COMMAND unit_tests_ethernet)

add_executable(unit_tests_arp
    ${CMAKE_SOURCE_DIR}/tests/unit/test_arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_arp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_arp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_arp COMMAND unit_tests_arp)

add_executable(unit_tests_ipv4
    ${CMAKE_SOURCE_DIR}/tests/unit/test_ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ipv4 PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ipv4 PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ipv4 COMMAND unit_tests_ipv4)

add_executable(unit_tests_icmp
    ${CMAKE_SOURCE_DIR}/tests/unit/test_icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_icmp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_icmp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_icmp COMMAND unit_tests_icmp)

add_executable(unit_tests_udp
    ${CMAKE_SOURCE_DIR}/tests/unit/test_udp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/udp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/core/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_udp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_udp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_udp COMMAND unit_tests_udp)



# ------------------------------------------------------------------------------
# 6. Experimental Subsystem: Hardware Telemetry and Page Faults (Phase EXP01)
# ------------------------------------------------------------------------------

add_executable(unit_tests_page_fault
    ${CMAKE_SOURCE_DIR}/tests/unit/test_page_fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_page_fault PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_page_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_page_fault COMMAND unit_tests_page_fault)

# ------------------------------------------------------------------------------
# 7. Experimental Subsystem: Page Replacement & Belady's OPT (Phase EXP02)
# ------------------------------------------------------------------------------

add_executable(unit_tests_replacement
    ${CMAKE_SOURCE_DIR}/tests/unit/test_replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_replacement PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_replacement PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_replacement COMMAND unit_tests_replacement)

# ------------------------------------------------------------------------------
# 8. Experimental Subsystem: Resource-Pressure & Phase Detection (Phase EXP03)
# ------------------------------------------------------------------------------

add_executable(unit_tests_pressure
    ${CMAKE_SOURCE_DIR}/tests/unit/test_pressure.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pressure.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pressure PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pressure PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pressure COMMAND unit_tests_pressure)

# ------------------------------------------------------------------------------
# 9. Experimental Subsystem: Cross-Subsystem Arbitration Bus (Phase EXP04)
# ------------------------------------------------------------------------------

add_executable(unit_tests_arbitration
    ${CMAKE_SOURCE_DIR}/tests/unit/test_arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/core/arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_arbitration PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_arbitration PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_arbitration COMMAND unit_tests_arbitration)

# ------------------------------------------------------------------------------
# 10. Experimental Subsystem: Runtime Invariant Monitoring (Phase EXP05)
# ------------------------------------------------------------------------------

add_executable(unit_tests_invariant
    ${CMAKE_SOURCE_DIR}/tests/unit/test_invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/core/invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_invariant PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_invariant PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_invariant COMMAND unit_tests_invariant)

# ------------------------------------------------------------------------------
# 11. Experimental Subsystem: Policy Engine and Cost Gates (Phase EXP06)
# ------------------------------------------------------------------------------

add_executable(unit_tests_policy_engine
    ${CMAKE_SOURCE_DIR}/tests/unit/test_policy_engine.c
    ${CMAKE_SOURCE_DIR}/kernel/core/policy_engine.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_policy_engine PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_policy_engine PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_policy_engine COMMAND unit_tests_policy_engine)

# ------------------------------------------------------------------------------
# 12. Experimental Subsystem: Pattern-Recognizing Memory (Phase EXP07)
# ------------------------------------------------------------------------------

add_executable(unit_tests_pattern_memory
    ${CMAKE_SOURCE_DIR}/tests/unit/test_pattern_memory.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pattern_memory PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pattern_memory PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pattern_memory COMMAND unit_tests_pattern_memory)

# ------------------------------------------------------------------------------
# 13. Experimental Subsystem: Adaptive Demand Paging & PRMS Eviction (Phase EXP08)
# ------------------------------------------------------------------------------

add_executable(unit_tests_adaptive_demand_paging
    ${CMAKE_SOURCE_DIR}/tests/unit/test_adaptive_demand_paging.c
    ${CMAKE_SOURCE_DIR}/kernel/core/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_adaptive_demand_paging PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_adaptive_demand_paging PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_adaptive_demand_paging COMMAND unit_tests_adaptive_demand_paging)

# ------------------------------------------------------------------------------
# 14. Experimental Subsystem: Memory Deadlock Freedom & Concurrency Stress
# ------------------------------------------------------------------------------

add_executable(unit_tests_memory_deadlock_and_concurrency
    ${CMAKE_SOURCE_DIR}/tests/unit/test_memory_deadlock_and_concurrency.c
    ${CMAKE_SOURCE_DIR}/kernel/core/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_memory_deadlock_and_concurrency PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_memory_deadlock_and_concurrency PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_memory_deadlock_and_concurrency COMMAND unit_tests_memory_deadlock_and_concurrency)

# ------------------------------------------------------------------------------
# 15. Experimental Subsystem: Online Belady OPT Package (Phase OPT01)
# ------------------------------------------------------------------------------

add_executable(unit_tests_opt_package
    ${CMAKE_SOURCE_DIR}/tests/unit/test_opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/core/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/core/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_opt_package PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_opt_package PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_opt_package COMMAND unit_tests_opt_package)






