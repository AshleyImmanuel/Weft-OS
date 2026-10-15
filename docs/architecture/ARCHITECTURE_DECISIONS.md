# Weft OS — Consolidated Architecture Decisions (Kernel: Zefite)

Version 1.0 | 15 October 2026

## 1. System Architecture
**Weft OS** adopts a **microkernel-inspired hybrid architecture** powered by the freestanding **Zefite** microkernel. The privileged Zefite kernel core contains only mechanisms strictly requiring hardware privilege. Policy, drivers, and complex system services run in user space by default.

### 1.1 Privileged Kernel Space
- CPU setup, GDT, IDT, exception, and interrupt dispatch.
- Physical page allocator (PMM) and virtual address space paging (VMM).
- Thread lifecycle, context switching, synchronization primitives, and scheduler.
- Address space isolation and user/kernel privilege transitions.
- System call dispatch and argument validation.
- Core IPC primitives, capability handle verification, and access rights.
- Monotonic timer and early console serial output for debugging.

### 1.2 User Space
- Storage subsystem, block device cache, and filesystem drivers (VFS).
- Network protocol stack, device drivers, and socket services.
- Display server, window compositor, font rasterization, and desktop shell.
- Device discovery, hotplug manager, and service supervisor.
- Package manager, update engine, and recovery daemon.
- AI action broker, permission prompt engine, and model adapters.
- User applications and terminal shells.

Moving any user-space service into kernel space requires an approved Architecture Decision Record (ADR) demonstrating measurable performance benefits without unacceptable security compromise.

---

## 2. Technology Decision Classification Matrix

| Subsystem / Topic | Status | Decision / Current Recommendation | Rationale & Alternatives |
|---|---|---|---|
| **Kernel Implementation** | DECIDED | Original clean-room kernel | Core invariant. Linux, BSD, or other existing kernels may be researched for concepts but no code copied. |
| **Initial Platform Target** | DECIDED | x86-64 PC in QEMU | Universal developer availability; ARM64 evaluated only after x86-64 stabilization. |
| **Clean Install Ceiling** | DECIDED | <= 30 GB standard install | Strict size budgeting to maintain portable, lean, and deterministic footprint. |
| **Product Mode Strategy** | DECIDED | General Purpose default + optional Cybersecurity pack | Single shared base OS; no dual-kernel or divergent installations. |
| **Kernel Languages** | PROPOSED | C (C17/C23) + NASM assembly routines | Mature toolchain (GCC 16.2), predictable ABI, zero hidden runtime bloat. Rust evaluated for isolated drivers later. |
| **Boot Protocol** | PROPOSED | Multiboot2 / UEFI handoff | Validated via research in Phase Z04 and frozen via ADR in Z05. Custom bootloader is an out-of-scope non-goal. |
| **Build System** | PROPOSED | CMake + Ninja | Cross-platform, deterministic, already verified on host (CMake 4.4, Ninja 1.13). |
| **IPC Transport** | PROPOSED | Synchronous capability-checked message passing with shared memory channels | Balances isolation security with data transfer throughput. |
| **Graphics & UI Framework**| RESEARCH | Framebuffer-backed compositor prototype | Evaluated in Phase G-series; decoupled from underlying system services. |

---

## 3. Subsystem Architectural Boundaries

### 3.1 Boot & Hardware Initialization
- Kernel receives boot information table (memory map, framebuffer, ACPI tables) from bootloader.
- Architecture code initializes CPU control registers, segmentation (flat model), interrupts (IDT), and paging tables.

### 3.2 Memory Architecture
- **Physical Memory Manager (PMM)**: Bitmap or buddy allocator tracking physical page frames.
- **Virtual Memory Manager (VMM)**: 4-level paging (PML4) isolating user spaces from kernel space.
- **Kernel Heap**: Bounded, deterministic dynamic allocator for internal kernel structures.

### 3.3 Execution & Scheduling
- Preemptive, priority-based thread scheduler.
- Strict kernel-mode / user-mode boundary (`sysenter`/`sysexit` or `syscall`/`sysret` on x86-64).
- User processes encapsulated within isolated virtual address spaces and capability tables.

### 3.4 IPC & Capability Model
- Processes communicate through capability-gated IPC endpoints.
- Message schemas are typed and validated on ingress. Malformed messages are dropped without crashing recipient services.

### 3.5 Storage & Filesystem
- Asynchronous block device interface.
- Block cache with explicit flush semantics to prevent filesystem corruption on unexpected shutdown.
- VFS exposes standard POSIX-like file operations to user-mode processes.

### 3.6 Desktop & Presentation Layer
- Compositor directly controls the graphical framebuffer.
- Usability presets (Windows, macOS, Ubuntu) are presentation-layer themes and keybinding maps over the same window-management IPC APIs.
- Modifier key remapping engine decouples physical hardware keys from system modifiers.

### 3.7 AI Action Broker
- AI agents submit typed action requests (e.g., `File.Read`, `Network.Request`) to the user-space AI broker.
- Broker validates caller identity, checks security policy, and prompts user through system UI when permissions are required.
- Zero backdoors: AI operates strictly through the same APIs available to regular unprivileged applications.
