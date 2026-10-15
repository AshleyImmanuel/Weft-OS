# ADR-0009: Security Isolation Invariants and Adversarial Test Harness

- Status: ACCEPTED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P11

## Context and Problem Statement

Zefite OS isolates untrusted user-space applications from the kernel and from other processes through hardware-assisted virtual memory (paging), rings of privilege (Ring 0 vs. Ring 3), and capability-based access control.

In production operating systems, subtle isolation flaws frequently arise at interface boundaries:
1. **Memory Bounds Flaws**: Syscall handlers accepting user-provided pointers without verifying they lie strictly within user space (`boundary_is_user_range`), or integer overflow vulnerabilities where `ptr + length` wraps around the 64-bit address space into kernel addresses.
2. **Capability Escalation**: Processes attempting to forge integer handles, forge capability rights, execute write operations using read-only handles, or transfer non-transferable authority tokens across IPC channels.
3. **Denial-of-Service (DoS) and Resource Exhaustion**: Flooding kernel IPC message queues to exhaust kernel heap, or sending oversized message payloads.
4. **Syscall ABI Injection**: Invoking unregistered or out-of-range syscall numbers, or passing non-null-terminated strings to file/service routines.
5. **Cascading Service Failure Storms**: Crashing repeatedly to consume all scheduler time slices.

To ensure production-grade security, Zefite OS requires an adversarial test harness that explicitly challenges every security boundary and proves all unauthorized access attempts fail closed.

## Decision Drivers

- **Fail-Closed Default**: Every API, syscall, handle operation, and IPC endpoint must default to denying access on any invalid, missing, unaligned, or unauthorized input.
- **Strict User/Kernel Separation**: User pointers must never point into the kernel address range (`>= USER_SPACE_MAX_ADDR`), must never wrap, and must conform to canonical AMD64 virtual address form.
- **Unforgeable Authority**: Handles must be opaque process-local indexes into kernel-managed tables; cross-process handle theft must be structurally impossible.
- **Bounded Resource Guarantees**: IPC payloads, handle attachments, and service registries must enforce hard compile-time upper bounds.
- **Reproducible Adversarial Coverage**: Dedicated test target (`unit_tests_security_adversarial`) executing automated exploit simulations.

## Threat Model and Isolation Invariants

| Threat / Attack Vector | Target Subsystem | Enforced Invariant | Expected Error |
|---|---|---|---|
| User probe of kernel memory | `uaccess.c`, `syscall.c` | Virtual addresses must satisfy `addr + len <= USER_SPACE_MAX_ADDR` and no overflow | `-EFAULT` |
| Non-canonical address injection | `boundary.c`, `uaccess.c` | Addresses outside canonical 48-bit address space rejected | `-EFAULT` |
| Mandatory buffer null pointer | `syscall.c` | Null pointers rejected for output buffers | `-EINVAL` / `-EFAULT` |
| Unaligned pointer injection | `syscall.c` (`futex`) | Strict 4-byte or 8-byte alignment verification | `-EINVAL` / `-EFAULT` |
| Forged handle identifier | `capability.c`, `syscall.c` | Handles must be `< CAP_MAX_HANDLES` and exist in process table | `-EBADF` |
| Handle rights escalation | `capability.c` | Operations require exact capability right flags (`CAP_RIGHT_READ`, `CAP_RIGHT_WRITE`, etc.) | `-EPERM` |
| Non-transferable handle leakage | `channel.c`, `capability.c` | Handle transfer requires `CAP_RIGHT_TRANSFER` on source handle | `-EPERM` |
| Cross-process handle theft | `process.c`, `capability.c` | Handle tables are strictly process-local; foreign process handles invalid | `-EBADF` |
| Oversized IPC payload | `channel.c` | `payload_size <= IPC_MAX_PAYLOAD_SIZE` (1024) | `-EMSGSIZE` |
| Oversized handle attachment | `channel.c` | `handle_count <= IPC_MAX_ATTACHED_HANDLES` (4) | `-EINVAL` |
| IPC queue exhaustion attack | `channel.c` | Queue capacity capped at 16 messages; non-blocking send returns immediately | `-EAGAIN` |
| Peer disconnection hang | `channel.c` | Operations on disconnected endpoints immediately return | `-EPIPE` |
| Out-of-bounds syscall number | `syscall.c` | Syscall numbers `>= SYS_MAX_SYSCALL` rejected | `-ENOSYS` |
| Unregistered syscall invocation | `syscall.c` | Syscall table entries without registered handlers return | `-ENOSYS` |
| Unbounded string attack | `syscall.c`, `uaccess.c` | Strings exceeding `SYS_MAX_PATH_LEN` without null terminator rejected | `-ENAMETOOLONG` |
| Rapid service crash storm | `service.c` | Flapping detection halts restart loop when crashes exceed threshold within window | `SERVICE_STATE_FAILED` |

## Decision Outcome

Adopt **Alternative: Comprehensive Adversarial Security Verification Suite (`test_security_adversarial.c`)**.
All security invariants are tested in an automated regression suite integrated with CTest.
