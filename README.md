# Weft OS (Kernel: Zefite)

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

**Weft OS** is an open-source, clean-room, general-purpose operating system powered by **Zefite**, an original freestanding x86-64 microkernel. Both Weft OS and the Zefite kernel are written from scratch in freestanding C17 and 64-bit NASM assembly with zero Linux or BSD kernel code.

The Zefite kernel is also structured for standalone use and distribution with its Kernel Development Kit (KDK) headers, linker script, and UEFI (`BOOTX64.EFI`) boot support.

## Core Design Principles

- **Clean-Room Original Kernel**: Powered by the freestanding Zefite microkernel; no code is copied or adapted from Linux, BSD, or other existing OS kernels.
- **x86-64 First**: Targets x86-64 systems with UEFI (`BOOTX64.EFI`) and QEMU validation first.
- **Isolation-First Architecture**: Keeps the privileged kernel core minimal (CPU setup, paging, scheduling, capability checks, IPC) while drivers, filesystems, networking, compositor, and system services are structured around explicit capability boundaries.
- **Modular capability packs** extend the General Purpose installation with signed applications, utilities, and drivers.
- **Safety-Gated Storage & Installation**: Progresses from QEMU simulation to live USB images (`mkzefite_usb`) and simulated partition/dual-boot workflows before physical target execution.

## Implemented Subsystems

- **Architecture & Boot (`kernel/arch/x86_64/`)**: Multiboot/UEFI (`uefi_entry.c`, `BOOTX64.EFI`) boot handoff, GDT, TSS, IDT, exception handling, PIC/PIT timers, context switching, syscall entry, and user/kernel boundary validation.
- **Memory Management (`kernel/mm/`)**: Physical memory manager (PMM), 4-level virtual memory manager (VMM), address space isolation, kernel heap, page fault handling, demand paging, replacement, and pressure monitoring.
- **Scheduling, IPC & Syscalls (`kernel/sched/`, `kernel/syscall/`, `kernel/policy/`)**: Threads, processes, preemptive scheduler, service supervisor, capability handles, typed IPC channels, syscall dispatch, and cross-subsystem policy arbitration.
- **Device Drivers (`kernel/drivers/`)**: Device manager, input event queue, serial console, ATA, AHCI SATA, PCIe NVMe, VirtIO-blk, VirtIO-net (software + PCI), PS/2, PCI bus enumerator, and MBR/partition parsing.
- **Storage & Networking (`kernel/fs/`, `kernel/net/`)**: Block cache, VFS, ext2 read/write support, Ethernet, ARP, IPv4, ICMP, UDP, TCP, sockets, DHCP, DNS, and network diagnostics CLI.
- **Graphics, Shell & Packaging (`kernel/video/`, `kernel/apps/`, `kernel/gp/`)**: Linear framebuffer, surface/damage tracking, font rendering, input pipeline, window compositor, desktop shell, settings, clipboard, notifications, signed package verification (Ed25519/SHA-256/SHA-512), and app capability sandbox.
- **Live Media, Hardware & Installer (`kernel/live/`, `kernel/hw/`, `kernel/installer/`, `kernel/bootmgr/`)**: GPT/ESP live USB image builder (`tools/mkusb`), USB guardrails, hardware matrix/probes, power and redacted diagnostics, disk inventory, backup gate, partition simulator, and boot-entry management.

## Building and Testing

### Prerequisites

- **CMake** (>= 3.20) and **Ninja**
- **NASM** (64-bit assembler)
- **Host tests (Linux / macOS / Windows)**: GCC or Clang (C17)
- **Bare-metal x86-64 kernel & UEFI `BOOTX64.EFI`**: MinGW-w64 x86-64 GCC + binutils (`cmake/toolchain-mingw64.cmake` for Linux cross-builds, or MSYS2 UCRT64 on Windows)
- **Boot smoke tests (optional)**: `qemu-system-x86_64` and OVMF UEFI firmware

### Run Host Unit, Integration, and E2E Tests

Build and run the full CTest suite on Linux/macOS (without requiring a MinGW cross-compiler):

```bash
cmake -B build -G Ninja -DCMAKE_C_COMPILER=gcc -DZEFITE_BUILD_KERNEL=OFF
cmake --build build -j
ctest --test-dir build --output-on-failure
```

### Build Bare-Metal Kernel and UEFI `BOOTX64.EFI`

On Windows (PowerShell with MinGW-w64 UCRT64 and Ninja on `PATH`):

```powershell
./scripts/build.ps1
```

Or cross-compile from Linux using `cmake/toolchain-mingw64.cmake`:

```bash
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake -DZEFITE_BUILD_TESTS=OFF
cmake --build build --target zefite_kernel zefite_efi -j
```

### Component Switches (ADR-0137 Stage 1)

Four CMake options control which subsystems link into the privileged kernel
image; all default ON, and the default build is unchanged:

```bash
cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake -DZEFITE_BUILD_TESTS=OFF \
  -DZEFITE_COMPONENT_INSTALLER=OFF -DZEFITE_COMPONENT_DESKTOP=OFF -DZEFITE_COMPONENT_BOOTMGR=OFF
cmake --build build --target zefite_kernel zefite_efi -j
```

With installer, desktop and bootmgr excluded, the image links with 29 fewer
objects and still boots to `[ZEFITE_KERNEL_BOOT_OK]` and mounts the read-only
live root — CI verifies this boot on every push
(`ZEFITE_COMPONENT_NET=OFF` is also linkable and removes the network
subsystem). The component definitions must match the link filters, so build
both images through CMake rather than recompiling sources by hand. See
[ADR-0137](docs/adr/ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md) for the staged
boundary this implements.

### Build and Boot Live USB Image in QEMU

```powershell
./scripts/build_usb_image.ps1
./scripts/test_qemu_usb.ps1 -TimeoutSeconds 30
```

## Repository Structure

```text
.
├── CMakeLists.txt           # Top-level CMake build configuration
├── LICENSE                  # Apache License 2.0
├── NOTICE                   # Copyright and attribution notice
├── CONTRIBUTING.md          # Contribution, clean-room research, and verification rules
├── SECURITY.md              # Security policy and vulnerability reporting
├── cmake/                   # Cross-compilation toolchain files
├── docs/
│   ├── adr/                 # Architecture Decision Records
│   ├── architecture/        # Consolidated architecture decisions
│   ├── phase-reports/       # Micro-phase verification reports
│   ├── plans/               # Roadmap overview
│   ├── requirements/        # Product requirements
│   ├── research/            # Clean-room hardware and protocol research notes
│   ├── security/            # Threat models and security audits
│   └── testing/             # Test strategy, hardware matrix, release checklist
├── kernel/                  # Zefite kernel, drivers, filesystems, net, UI, and OS services
├── scripts/                 # Build, QEMU boot, and release packaging scripts
├── tests/
│   ├── unit/                # Subsystem unit tests
│   ├── integration/         # Cross-subsystem integration tests
│   └── e2e/                 # End-to-end milestone test suites
└── tools/                   # Host utilities (mkimage, mkzefite_usb)
```

## Contributing and Research Policy

Contributions are welcome. Please read [CONTRIBUTING.md](CONTRIBUTING.md) and [OPEN_SOURCE_KERNEL_RESEARCH_WITHOUT_CODE_COPYING.md](05_RESEARCH_POLICY/OPEN_SOURCE_KERNEL_RESEARCH_WITHOUT_CODE_COPYING.md) before submitting changes:

- **Clean-Room Rule**: Study official hardware manuals, RFCs, standards, and conceptual designs only; never copy or mechanically port GPL or proprietary kernel code into Weft OS or Zefite.
- **Verification**: All code changes must include tests (including failure-path and boundary tests) and pass `ctest` before merging.
- **Security Reporting**: See [SECURITY.md](SECURITY.md) for reporting vulnerabilities responsibly.

## License

This project is licensed under the **Apache License, Version 2.0**. See [LICENSE](LICENSE) and [NOTICE](NOTICE) for details.
