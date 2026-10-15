# ADR-0010: Process Milestone Integration and ABI Freeze

- Status: ACCEPTED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P12

## Context and Problem Statement

Stage C (Phases P01 through P12) establishes the core process execution platform for Zefite OS:
1. Privilege separation between Ring 0 (kernel) and Ring 3 (user space).
2. The System Call ABI, argument validation, and dispatch engine.
3. Virtual address space (`aspace_t`) and page-table isolation.
4. Process and thread execution lifecycle.
5. The Capability and Handle security model.
6. The Bounded Inter-Process Communication (IPC) Channel transport.
7. The Service Supervisor and anti-flapping lifecycle engine.
8. Adversarial security boundary verification.

Before proceeding to Stage D (Storage and Devices), the execution platform must be integrated, verified across all regression test suites, and the ABI/service contracts frozen to provide a stable foundation for storage drivers, filesystems, and device services.

## Decision Drivers

- **Platform Stability**: All core interfaces (syscalls, capabilities, IPC channels, service lifecycle) must be frozen and documented.
- **Zero Regressions**: 100% test pass rate across all 25 unit, integration, stress, and security test suites.
- **Zero Leakage & Determinism**: All kernel resource tables (handles, processes, channels, services) enforce static upper bounds and zero memory leaks.
- **Clean Separation for Stage D**: Virtual block devices and file systems in Stage D interact with the kernel exclusively through the frozen capability, IPC, and service supervisor APIs.

## Frozen Architectural Contracts

### 1. System Call ABI (v1.0)
- Architecture: x86-64 long mode (`SYSCALL` / `SYSRET`).
- Arguments: `RAX` (syscall number), `RDI` (arg0), `RSI` (arg1), `RDX` (arg2), `R10` (arg3), `R8` (arg4), `R9` (arg5).
- Returns: `RAX` (non-negative on success, negative error code on failure).
- Error convention: Negative POSIX errno codes (`-EPERM`, `-ENOENT`, `-EBADF`, `-ENOMEM`, `-EFAULT`, `-EINVAL`, `-ENOSYS`, `-EPIPE`, `-EAGAIN`, `-EMSGSIZE`, `-ENAMETOOLONG`).
- Active Syscalls:
  - System: `SYS_version` (0), `SYS_sysinfo` (50), `SYS_time` (51).
  - Process/Thread: `SYS_exit` (1), `SYS_yield` (2), `SYS_sleep` (3), `SYS_getpid` (4), `SYS_gettid` (5), `SYS_spawn` (6), `SYS_waitpid` (7).
  - Virtual Memory: `SYS_mmap` (10), `SYS_munmap` (11), `SYS_mprotect` (12).
  - I/O & Handles: `SYS_write` (20), `SYS_read` (21), `SYS_open` (22), `SYS_close` (23).
  - Synchronization: `SYS_futex` (30).
  - IPC Channels: `SYS_channel_create` (40), `SYS_channel_send` (41), `SYS_channel_recv` (42).
  - Service Supervision: `SYS_service_ctrl` (45).

### 2. Capability Security Model
- Handle table per process: 256 capability slots.
- Standard handles: 0 (`stdin`), 1 (`stdout`), 2 (`stderr`), 3 (`service control`).
- Rights mask: `READ` (0x1), `WRITE` (0x2), `EXEC` (0x4), `MAP` (0x8), `TRANSFER` (0x10), `REVOKE` (0x20), `INSPECT` (0x40).
- Monotonic rights attenuation: Child processes or IPC receivers cannot receive greater rights than the sender possesses.

### 3. IPC Message Schema
- Bounded message struct: `zefite_msg_t`.
- Maximum inline payload: 1024 bytes.
- Maximum transferred handles: 4 handles.
- Ring buffer capacity: 16 messages per channel direction.
- Deadlock-free shared spinlock architecture between connected endpoints.

### 4. Service Supervisor Engine
- Managed services: up to 32 services.
- State machine: `STOPPED`, `STARTING`, `RUNNING`, `STOPPING`, `CRASHED`, `FAILED`.
- Restart policies: `NEVER`, `ON_FAILURE`, `ALWAYS`.
- Flapping detection: Sliding window (default 5000 ms) and max retry threshold (default 3 retries). Exceeding limit locks service into `FAILED` state.

## Decision Outcome

Adopt **Freeze Execution Platform for Stage C (P01–P12)**.
The core platform is certified production-ready, allowing work on Stage D (Storage and Devices) to commence.
