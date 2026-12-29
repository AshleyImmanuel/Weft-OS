cmake_minimum_required(VERSION 3.20)

project(WeftOS LANGUAGES C ASM_NASM)

enable_testing()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Enforce consistent binary output directory across all subdirectories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

option(ZEFITE_BUILD_KERNEL "Build bare-metal PE64 kernel and UEFI BOOTX64.EFI (requires MinGW x86_64)" ON)
option(ZEFITE_BUILD_TESTS "Build unit, integration, and e2e test targets" ON)
option(ZEFITE_RING3_SELFTEST "Compile the Ring 3 syscall/sysretq round-trip boot self-test into the kernel (TE01)" OFF)
option(ZEFITE_TIMER_DRIFT_SELFTEST "Compile the sustained timer-accuracy probe into the kernel (IR04)" OFF)
option(ZEFITE_SSP_SELFTEST "Compile the stack-canary corruption self-test into the kernel (BL01)" OFF)
option(ZEFITE_DISK_SELFTEST "Compile the boot disk write+flush self-test into the kernel (writes only a name-exempted disposable QEMU scratch disk)" OFF)
option(ZEFITE_NET_SELFTEST "Compile the boot DHCP wire self-test into the kernel (drives DISCOVER..BOUND over the virtio-net NIC against QEMU user-mode networking)" OFF)
# ADR-0137 Stage 1: severable kernel-image composition. Default ON keeps the
# privileged image identical to the pre-Stage-1 build.
option(ZEFITE_COMPONENT_INSTALLER "Link the installer subsystem into the privileged kernel image (ADR-0137 Stage 1)" ON)
option(ZEFITE_COMPONENT_DESKTOP "Link the desktop session/compositor subsystem into the privileged kernel image (ADR-0137 Stage 1)" ON)
option(ZEFITE_COMPONENT_BOOTMGR "Link the boot manager subsystem into the privileged kernel image (ADR-0137 Stage 1)" ON)
option(ZEFITE_COMPONENT_NET "Link the network subsystem into the privileged kernel image (ADR-0137 Stage 1)" ON)

if(ZEFITE_BUILD_TESTS)
    # Host test targets compile kernel sources without the kernel object
    # library's per-target definitions; pin the components ON so guarded
    # behavior in tests matches the default image.
    add_compile_definitions(ZEFITE_COMPONENT_INSTALLER=1 ZEFITE_COMPONENT_DESKTOP=1 ZEFITE_COMPONENT_BOOTMGR=1 ZEFITE_COMPONENT_NET=1)
endif()

# Global freestanding bare-metal compilation flags
set(KERNEL_C_FLAGS
    -ffreestanding
    -mgeneral-regs-only
    -mno-red-zone
    -fstack-protector-strong
    -mstack-protector-guard=global
    -fno-pie
    -m64
    -O2
    -fno-asynchronous-unwind-tables
    -fno-exceptions
    -Wall
    -Wextra
    -Wshadow
    -Wundef
    -Wstrict-prototypes
    -Wmissing-prototypes
    -Wcast-qual
)

if(MINGW OR WIN32)
    list(APPEND KERNEL_C_FLAGS -mno-stack-arg-probe)
    set(CMAKE_ASM_NASM_FLAGS "-f win64")
else()
    set(CMAKE_ASM_NASM_FLAGS "-f elf64")
endif()

# ==============================================================================
# Subsystem Source Module Definitions
# ==============================================================================

# Architecture-specific x86_64 sources
set(ZEFITE_ARCH_ASM_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boot.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/interrupts.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/switch.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/syscall_entry.asm
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/uaccess_asm.asm
)

if(ZEFITE_RING3_SELFTEST)
    list(APPEND ZEFITE_ARCH_ASM_SOURCES
        ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/ring3_selftest.asm
    )
endif()

set(ZEFITE_ARCH_C_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/gdt.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/tss.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/idt.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/exceptions.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/pic.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/pit.c
)

if(ZEFITE_RING3_SELFTEST)
    list(APPEND ZEFITE_ARCH_C_SOURCES
        ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/ring3_selftest.c
    )
endif()

# Core freestanding library
set(ZEFITE_LIB_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
)

# Agnostic device model, device manager, and input queue framework
set(ZEFITE_DEV_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
)

# Hardware device drivers and network interface drivers
set(ZEFITE_DRIVERS_SOURCES
    ${ZEFITE_DEV_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ps2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/usb_hid_boot.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ahci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/nvme.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_blk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_modern.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/e1000_pci.c
)

# Core platform and diagnostics
set(ZEFITE_CORE_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/core/ssp.c
    ${CMAKE_SOURCE_DIR}/kernel/core/identity.c
)

if(ZEFITE_TIMER_DRIFT_SELFTEST)
    list(APPEND ZEFITE_CORE_SOURCES
        ${CMAKE_SOURCE_DIR}/kernel/core/timer_drift.c
    )
endif()

# Cross-subsystem policy coordination and runtime invariant monitoring
set(ZEFITE_POLICY_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/policy/arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/policy/invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/policy/policy_engine.c
)

# Memory management subsystem
set(ZEFITE_MM_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/aspace.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/fault.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pressure.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/opt_package.c
)

# Process lifecycle and multitasking scheduler subsystem
set(ZEFITE_SCHED_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/process.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/service.c
)

# System call ABI, capability handles, IPC channels, and user boundary validation
set(ZEFITE_SYSCALL_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/syscall/capability.c
    ${CMAKE_SOURCE_DIR}/kernel/syscall/channel.c
    ${CMAKE_SOURCE_DIR}/kernel/syscall/uaccess.c
    ${CMAKE_SOURCE_DIR}/kernel/syscall/syscall.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
)

# Filesystem subsystem
set(ZEFITE_FS_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/vfs.c
)

# Network stack subsystem
set(ZEFITE_NET_PROTO_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/udp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/tcp.c
)

set(ZEFITE_NET_SOURCES
    ${ZEFITE_NET_PROTO_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/net/socket.c
    ${CMAKE_SOURCE_DIR}/kernel/net/dhcp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/dhcp_auto.c
    ${CMAKE_SOURCE_DIR}/kernel/net/dns.c
    ${CMAKE_SOURCE_DIR}/kernel/net/http.c
    ${CMAKE_SOURCE_DIR}/kernel/net/http_client.c
    ${CMAKE_SOURCE_DIR}/kernel/net/diag.c
    ${CMAKE_SOURCE_DIR}/kernel/net/netcli.c
    ${CMAKE_SOURCE_DIR}/kernel/net/net.c
)

# Video and graphics subsystem
set(ZEFITE_VIDEO_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/video/font.c
    ${CMAKE_SOURCE_DIR}/kernel/video/input_pipeline.c
    ${CMAKE_SOURCE_DIR}/kernel/video/compositor.c
    ${CMAKE_SOURCE_DIR}/kernel/video/compositor_service.c
    ${CMAKE_SOURCE_DIR}/kernel/video/winclient.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_launch.c
    ${CMAKE_SOURCE_DIR}/kernel/video/shell.c
    ${CMAKE_SOURCE_DIR}/kernel/video/accessories.c
    ${CMAKE_SOURCE_DIR}/kernel/video/settings.c
    ${CMAKE_SOURCE_DIR}/kernel/video/notification.c
    ${CMAKE_SOURCE_DIR}/kernel/video/lockscreen.c
    ${CMAKE_SOURCE_DIR}/kernel/video/clipboard.c
    ${CMAKE_SOURCE_DIR}/kernel/video/workspace.c
    ${CMAKE_SOURCE_DIR}/kernel/video/multimon.c
    ${CMAKE_SOURCE_DIR}/kernel/video/desktop_session.c
)

# Applications & packaging subsystem
set(ZEFITE_APPS_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_digest.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_manifest_parser.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_signature.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_index.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_repo_cache.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_resolver_plan.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_txn_remove.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_update.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_sandbox.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/cap_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/pkg_accounting.c
)

# General Purpose mode UI & workflow subsystem
set(ZEFITE_GP_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_mode.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_account_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_net_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_display_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_audio.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_updater_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_files_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_launcher_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_storage_ui.c
    ${CMAKE_SOURCE_DIR}/kernel/gp/gp_recovery_ui.c
)

# Live USB boot, media guard, and recovery subsystem (Phases H01-H04, H11-H12)
set(ZEFITE_LIVE_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_gpt.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_esp.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_guard.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_policy.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_boot.c
)

# Hardware matrix, probes, power, and redacted diagnostics (Phases H05-H10)
set(ZEFITE_HW_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_matrix.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_display_input.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_net_path.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_storage_guard.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_power.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_diag_log.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/hw_probe.c
)

if(ZEFITE_DISK_SELFTEST)
    list(APPEND ZEFITE_HW_SOURCES
        ${CMAKE_SOURCE_DIR}/kernel/hw/disk_write_selftest.c
    )
endif()

if(ZEFITE_NET_SELFTEST)
    list(APPEND ZEFITE_NET_SOURCES
        ${CMAKE_SOURCE_DIR}/kernel/net/net_wire_selftest.c
    )
endif()

# Installer inventory, preview, backup gate, simulator, and txn (Phases R01-R06)
set(ZEFITE_INSTALLER_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/installer/disk_inventory.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/install_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/backup_gate.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/part_simulator.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/installer_txn.c
)

# Boot-entry manager, dual-boot matrix, uninstall, and update (Phases R07-R10)
set(ZEFITE_BOOTMGR_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_efi_var.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_uninstall.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_update.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/dualboot_matrix.c
)

# Composite kernel runtime bundle for process / syscall / integration tests
set(ZEFITE_KERNEL_FULL_CORE
    ${ZEFITE_LIB_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${ZEFITE_CORE_SOURCES}
    ${ZEFITE_MM_SOURCES}
    ${ZEFITE_SCHED_SOURCES}
    ${ZEFITE_SYSCALL_SOURCES}
    ${ZEFITE_FS_SOURCES}
    ${ZEFITE_POLICY_SOURCES}
    ${ZEFITE_DEV_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ps2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/usb_hid_boot.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ahci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/nvme.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_blk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_modern.c
    ${ZEFITE_NET_SOURCES}
    ${ZEFITE_VIDEO_SOURCES}
    ${ZEFITE_APPS_SOURCES}
    ${ZEFITE_GP_SOURCES}
    ${ZEFITE_LIVE_SOURCES}
    ${ZEFITE_HW_SOURCES}
    ${ZEFITE_INSTALLER_SOURCES}
    ${ZEFITE_BOOTMGR_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/e1000_pci.c
)
list(REMOVE_DUPLICATES ZEFITE_KERNEL_FULL_CORE)

# Shared full network stack bundle for network protocol tests
set(ZEFITE_NET_FULL_STACK
    ${ZEFITE_NET_PROTO_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
)

# Shared memory management test bundle
set(ZEFITE_MM_CORE_BUNDLE
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)

# ==============================================================================
# Modular Subdirectories
# ==============================================================================

if(ZEFITE_BUILD_KERNEL AND (MINGW OR WIN32))
    add_subdirectory(kernel)
else()
    message(STATUS "[zefite] Skipping bare-metal PE64/UEFI kernel targets (requires MinGW x86_64 and ZEFITE_BUILD_KERNEL=ON)")
endif()
add_subdirectory(tools)
if(ZEFITE_BUILD_TESTS)
    add_subdirectory(tests)
    add_subdirectory(tests/e2e)
endif()
