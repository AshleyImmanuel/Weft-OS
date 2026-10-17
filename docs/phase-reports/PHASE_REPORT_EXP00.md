# Phase Report: Phase EXP00 - Repository Audit and Experimental Research Foundation

## 1. Executive Summary

This phase report establishes the experimental development baseline for **Zefite OS Experimental**, an experimental research edition of Zefite OS designed to investigate six interconnected operating system research questions:
- **Research A**: Approximating optimal page replacement
- **Research B**: Historical resource-pressure detection
- **Research C**: Coordination between competing OS policies
- **Research D**: Dependency-aware runtime monitoring
- **Research E**: Cost-aware optimization
- **Research F**: Reversible experimental policies

In accordance with Phase 0 directives:
1. Conducted an exhaustive audit of the existing codebase, directory structure, build system, linker configuration, toolchains, and existing architecture decision records (ADRs).
2. Verified that the current codebase is not a simulator, web application, mockup, or toy. It is a functional, bare-metal x86-64 microkernel with freestanding C libraries, memory managers, cooperative/preemptive scheduler, capability-based syscall ABI, block cache, and Ext2 filesystem drivers.
3. Created an isolated Git branch: `experimental/research-baseline` to preserve the original Zefite OS main line.
4. Executed the complete build system: compiled the kernel (`zefite_kernel.bin`, `zefite_kernel.exe`), the disk image builder (`mkzefite_image.exe`), and built the 32 MiB MBR+Ext2 disk image (`zefite_disk.img`).
5. Executed all 40 automated host test targets via CTest: **100% passed (40/40)**.
6. Evaluated QEMU boot readiness: `scripts/test_qemu.ps1` returned `[STATUS: BLOCKED]` because `qemu-system-x86_64` is not installed on the local Windows host.

---

## 2. Repository and Architectural Inventory

### 2.1 Workspace Layout
- `kernel/`: Freestanding microkernel source code.
  - `arch/x86_64/`: CPU bootstrapping (`boot.asm`), interrupt gates (`idt.c`, `interrupts.asm`), segmentation (`gdt.c`, `tss.c`), context switching (`switch.asm`), privilege boundaries (`boundary.c`), and PIC/PIT timer (`pic.c`, `pit.c`).
  - `core/`: Core kernel managers: physical memory (`pmm.c`), virtual memory (`vmm.c`), address spaces (`aspace.c`), dynamic heap (`heap.c`), threads (`thread.c`), scheduler (`sched.c`), processes (`process.c`), services (`service.c`), system calls (`syscall.c`, `uaccess.c`), capabilities (`capability.c`), IPC channels (`channel.c`), device manager (`device.c`, `devmgr.c`), block cache (`bcache.c`), virtual filesystem (`vfs.c`), and virtual input (`input.c`).
  - `drivers/`: Hardware and paravirtualized drivers: serial UART (`serial.c`), IDE/ATA (`ata.c`), virtual block (`vblk.c`), partition layer (`part.c`), virtual input (`vinput.c`), and network device contract (`net/netdev.c`).
  - `lib/`: Freestanding utility libraries: string manipulation (`kstring.c`), MBR partition parsing (`mbr.c`), SHA-256 cryptographic hashing (`sha256.c`), and disk image builder core (`image_builder.c`).
  - `include/`: Freestanding kernel headers (`zefite/*.h`).
- `tools/`: Host-side build tools:
  - `mkimage/`: Clean-room MBR + Ext2 raw disk generator (`mkzefite_image.exe`).
- `tests/`: Automated test suites:
  - `unit/`: 37 unit test suites targeting memory, synchronization, scheduling, capabilities, syscalls, filesystems, devices, and networking.
  - `integration/`: Integrated kernel baseline test (`test_kernel_baseline.c`).
  - `stress/`: Concurrency and memory stress test (`test_stress.c`).
- `scripts/`: PowerShell build and automation scripts (`build.ps1`, `build_image.ps1`, `test_qemu.ps1`, `package-kernel.ps1`, `clean.ps1`).
- `docs/`: Formal engineering documentation:
  - `adr/`: 25 Architectural Decision Records (`ADR-0001` through `ADR-0025`).
  - `architecture/`: Specifications for ABI, capability model, storage, and syscalls.
  - `phase-reports/`: 49 phase completion reports (`Z00`–`Z08`, `K01`–`K15`, `P01`–`P12`, `S01`–`S14`, `N01`).
  - `research/`: Research notes on toolchains, disk geometry, and virtual networking.

### 2.2 Target Architecture, Entry Point and Linker Configuration
- **Target Architecture**: x86-64 (AMD64 / Intel 64) Long Mode.
- **Kernel Entry Point**: Symbol `_start` in `kernel/arch/x86_64/boot.asm`.
  - Sets up Direction Flag (`cld`), 16-byte stack alignment at `stack_top` (16 KiB reserved stack).
  - Preserves boot info pointer (`rdi = rcx` for System V / Microsoft x64 ABI interop).
  - Calls `kernel_main` in `kernel/kernel_main.c`.
- **Linker Configuration**: `kernel/arch/x86_64/linker.ld`.
  - Output Format: `pei-x86-64` (PE32+ executable compatible with UEFI loaders).
  - Physical Load Address: 1 MiB (`0x100000`).
  - Memory Sections: `.text` (aligned 4K), `.rodata`/`.rdata`, `.data`, `.bss` with `__kernel_start` and `__kernel_end` exported symbols.
  - Post-build step: GNU `objcopy -O binary` converts `zefite_kernel.exe` into flat `zefite_kernel.bin`.

### 2.3 Host Toolchain and Build Environment
- **Host Operating System**: Windows 11 Build 26100 (x86-64).
- **C Compiler**: GCC 16.2.0 (MinGW-W64 `x86_64-ucrt-posix-seh`).
- **Assembler**: NASM 3.01 (`-f win64`).
- **Build Generator**: CMake 4.4.2 + Ninja 1.13.2.
- **Git**: 2.55.0.windows.3.
- **Freestanding C Flags**: `-ffreestanding -mno-red-zone -fno-stack-protector -mno-stack-arg-probe -fno-pie -m64 -O2 -fno-asynchronous-unwind-tables -fno-exceptions -Wall -Wextra`.

---

## 3. Subsystem Implementation Status

| Subsystem | Implemented Components | Current Limitations / Research Gaps |
| :--- | :--- | :--- |
| **PMM (Physical Memory)** | Bitmap frame allocator (`pmm.c`), frame alloc/free, multi-frame contiguous allocation, frame count metrics. | Fixed bitmap; lacks page replacement, eviction, or active/inactive frame classifications needed for Research A. |
| **VMM (Virtual Memory)** | 4-level page tables (`vmm.c`), user/kernel split, 4 KiB mapping/unmapping, page invalidation (`invlpg`). | Eager allocation only; page faults (`#PF` in `exceptions.c`) panic rather than handling demand paging or page eviction. |
| **Address Space (`aspace`)** | Per-process address spaces (`aspace.c`), refcounting, validation of user ranges (`ASPACE_USER_MIN_ADDR` to `ASPACE_USER_MAX_ADDR`). | No Working Set tracking or page access bit scanning. |
| **Heap Allocator** | Kernel arena allocator (`kmalloc`, `kfree`), header/footer block headers, coalesce on free. | Fixed-size arena determined at boot; not wired to dynamic page expansion or eviction. |
| **CPU and Interrupts** | GDT, IDT (vectors 0-255), TSS, 8259 PIC, PIT 100 Hz timer, APIC CPUID probe, spinlocks with IRQ state preservation. | PIT-driven timer ticks only; LAPIC timer not yet initialized. |
| **Threads and Scheduler** | Thread creation/destruction, round-robin cooperative and tick-preemptive scheduler (`sched.c`), idle thread. | Fixed quantum (`SCHED_DEFAULT_QUANTUM`); lacks priority aging, multi-level feedback, or coordination with memory pressure (Research C). |
| **Process Lifecycle** | Process Control Blocks (`process_t`), parent/child tracking, PID allocator, clean exit/waitpid. | Static process table capacity (32 processes max); user processes mapped but full userland executable loading is in development. |
| **Syscall ABI** | 64 syscall slots (`SYS_version`, `SYS_exit`, `SYS_yield`, `SYS_mmap`, `SYS_write`, `SYS_futex`, `SYS_channel_*`), capability validation, safe user copy (`uaccess.c`). | Synchronous execution; no runtime invariant monitoring on state transitions (Research D). |
| **Storage and VFS** | ATA IDE PIO driver, virtual block device, MBR partition parser, unified block cache (`bcache.c`), Ext2 filesystem read/write, VFS mount table. | Cache uses basic LRU eviction; not coordinated with page frame reclaimer or memory allocator (Research C). |
| **Networking** | Interface contract (`net_device_t`), ring buffer FIFO queue (`net_queue_t`), bounded packet buffers (`net_pkt_t`). | Core contract implemented (Phase N01); loopback driver (`lo0`) and VirtIO-Net drivers pending subsequent phases. |

---

## 4. Verification and Evidence

### 4.1 Git Branching
- Base commit: `409de37` (Phase N01 completion on `phase-0/foundation`).
- Created and checked out experimental branch:
  ```powershell
  git checkout -b experimental/research-baseline
  ```

### 4.2 Build Execution
- Command: `cmake --build build`
- Output:
  ```
  ninja: no work to do.
  ```
- Artifacts Verified:
  - `build/zefite_kernel.bin`: 1,646,960 bytes
  - `build/zefite_kernel.exe`: 148,700 bytes
  - `build/mkzefite_image.exe`: 125,163 bytes
  - `build/zefite_disk.img`: 33,554,432 bytes (exact 32 MiB)

### 4.3 Automated Test Suites (CTest)
- Command: `ctest --test-dir build --output-on-failure`
- Output:
  ```
  100% tests passed out of 40
  Total Test time (real) = 7.08 sec
  ```
- All 40 test targets passed cleanly across all domains:
  - Memory and Strings: `unit_tests_kstring`, `unit_tests_bootinfo`, `unit_tests_mmap`, `unit_tests_pmm`, `unit_tests_vmm`, `unit_tests_heap`, `unit_tests_aspace`.
  - Architecture and Concurrency: `unit_tests_idt`, `unit_tests_irq`, `unit_tests_timer`, `unit_tests_sync`, `unit_tests_boundary`.
  - Multitasking and Scheduler: `unit_tests_thread`, `unit_tests_sched`, `unit_tests_preempt`, `unit_tests_process`, `unit_tests_panic`.
  - Syscall ABI, Capability, IPC: `unit_tests_syscall_abi`, `unit_tests_syscall_dispatch`, `unit_tests_capability`, `unit_tests_ipc_channel`, `unit_tests_service_supervisor`, `unit_tests_security_adversarial`.
  - Storage, Devices, Filesystems: `unit_tests_device`, `unit_tests_devmgr`, `unit_tests_vblk`, `unit_tests_bcache`, `unit_tests_fs_decision`, `unit_tests_ext2_read`, `unit_tests_ext2_write`, `unit_tests_vfs`, `unit_tests_vfs_mount`, `unit_tests_persistence`, `unit_tests_storage_fault`, `unit_tests_image_builder`, `unit_tests_part`, `unit_tests_input`.
  - Integration and Stress: `integration_tests_kernel_baseline`, `stress_tests_kernel`.
  - Networking: `unit_tests_netdev`.

### 4.4 QEMU Smoke Test Execution
- Command: `powershell -ExecutionPolicy Bypass -File scripts/test_qemu.ps1`
- Exit Code: `1` (PowerShell wrapper exit code for underlying script return 2).
- Output:
  ```
  [STATUS: BLOCKED] qemu-system-x86_64 is not installed or not found on PATH.
  ```
- Result: **BLOCKED** on local Windows host.
- Cloud CI Status: The repository contains `.github/workflows/ci.yml` which installs `qemu-system-x86` on Ubuntu runners and executes `qemu-system-x86_64 -kernel build/zefite_kernel.bin` capturing `[ZEFITE_KERNEL_BOOT_OK]`.

---

## 5. Research Gap Analysis and Integration Roadmap

To transition the existing kernel into an experimental testbed for Computer Science research, the following incremental foundations are required:

### 5.1 Research A: Page Replacement and Demand Paging
- **Current State**: All page mappings in `aspace.c` and `vmm.c` are eager. Page fault exception handler in `kernel/arch/x86_64/exceptions.c` dumps registers and invokes `panic()`.
- **Required Foundation**:
  1. Add a non-fatal page fault dispatcher hook in `exceptions.c` capable of inspecting CR2 (fault address) and error code (present, write, user, instruction fetch).
  2. Implement an active/inactive page frame tracking list and page replacement policy interface (`page_replacement_policy_t`) with baseline implementations:
     - FIFO (First-In, First-Out)
     - True LRU (using simulated access sequences)
     - CLOCK / Second-Chance algorithm leveraging x86-64 PTE Accessed (A) and Dirty (D) hardware bits.
  3. Create an offline evaluation module to compare runtime replacement decisions against Belady's Optimal (OPT) algorithm given recorded access traces.

### 5.2 Research B: Historical Resource-Pressure Detection
- **Current State**: Kernel reports instantaneous snapshots (`pmm_get_free_frames()`, `kmalloc_get_free_bytes()`, scheduler `ready_count`).
- **Required Foundation**:
  1. Implement a bounded, fixed-size circular history buffer in `kernel/core/telemetry.c` updated on timer ticks (100 Hz).
  2. Track first-order derivatives: allocation velocity ($d(\text{free\_frames})/dt$), fault frequency, and scheduler queue churn.
  3. Formulate lightweight prediction rules (linear trend, ewma filter) to forecast contention before exhaustion occurs.

### 5.3 Research C: Policy Coordination
- **Current State**: Subsystems operate independently (PMM allocates frames until empty; block cache manages disk buffers; scheduler executes threads).
- **Required Foundation**:
  1. Define explicit policy contracts with state dependencies.
  2. Implement a cross-subsystem coordinator to synchronize memory reclamation across the block cache, heap arenas, and process resident sets.
  3. Detect oscillatory corrective actions (e.g., thrashing between eviction and cache eviction).

### 5.4 Research D: Dependency-Aware Runtime Monitoring
- **Current State**: Security invariants and bounds are checked only during explicit syscall entry (`uaccess.c`, `boundary.c`) or in test assertions.
- **Required Foundation**:
  1. Map invariant dependencies to specific kernel state variables.
  2. Trigger safety checks on state transitions rather than on fixed-frequency polling.

### 5.5 Research E: Cost-Aware Optimization
- **Current State**: Static heuristics are unconditionally executed.
- **Required Foundation**:
  1. Measure cycle/time cost of compaction, rebalancing, and replacement passes using TSC (`rdtsc`).
  2. Implement expected-value decision gates: intervene only if Expected Gain > Measured Cost + Safety Margin.

### 5.6 Research F: Reversible Experimental Policies
- **Current State**: Fixed compile-time and boot-time policies.
- **Required Foundation**:
  1. Provide dynamic policy switching between baseline (known safe) and experimental policies.
  2. Monitor safety constraints with automatic rollback to baseline upon anomaly detection.

---

## 6. Known Limitations and Remaining Issues

1. **Host Virtualization Dependency**: `qemu-system-x86_64` is not installed on the Windows host PATH. Local automated VM smoke tests cannot execute until QEMU is installed or run via CI container.
2. **Demand Paging Missing**: The kernel does not yet handle lazy page allocation; page faults immediately trigger a kernel panic.
3. **PTE Access/Dirty Bit Inspection**: The existing `vmm.c` maps and unmaps pages, but does not expose APIs to read or clear PTE Accessed (bit 5) and Dirty (bit 6) flags required for the CLOCK replacement algorithm.

---

## 7. Recommended Next Implementation Step

In accordance with the agent rules and phase boundaries, work pauses here for owner review.

**Proposed Next Step (Phase EXP01 - Page Table Telemetry and Page Fault Dispatcher)**:
- Extend `kernel/core/vmm.c` to expose PTE flag inspection (`vmm_is_page_accessed`, `vmm_clear_page_accessed`, `vmm_is_page_dirty`).
- Refactor `kernel/arch/x86_64/exceptions.c` to dispatch recoverable `#PF` exceptions to a registered handler before falling back to panic.
- Add host-side unit tests in `tests/unit/test_page_fault.c` to verify fault interception and PTE bit manipulation.
