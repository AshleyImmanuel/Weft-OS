# ADR-0007: Inter-Process Communication and Synchronous Channel Architecture

- Status: ACCEPTED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P07

## Context and Problem Statement

In Zefite OS's microkernel architecture, policy, device drivers, and system services (VFS, networking stack, service supervisor) reside in unprivileged user space. Strict virtual address space isolation prevents direct memory access across process boundaries. Therefore, high-performance, capability-checked, bounded Inter-Process Communication (IPC) is the vital backbone connecting user processes with system services.

To guarantee system stability, predictability, and defense against denial-of-service (DoS):
1. IPC message queues must be strictly bounded in payload size and message capacity to eliminate memory exhaustion attacks.
2. Channel endpoints must be mediated by the capability system, requiring `CAP_RIGHT_WRITE` to send and `CAP_RIGHT_READ` to receive.
3. IPC message channels must support first-class capability passing (transferring handle tokens across process boundaries with rights attenuation).
4. Sender process identities (`sender_pid`) must be verified and populated by the kernel to prevent spoofing or impersonation attacks.
5. Peer disconnection must be detected deterministically without blocking indefinite waits (returning `-EPIPE`).
6. Zero deadlocks: channel operations between bidirectional peers must never produce AB-BA lock inversion.

## Decision Drivers

- **Zero-Deadlock Invariant**: Channel state between connected peers must share a single synchronization lock.
- **Fail-Closed Security**: Invalid handles, unauthorized rights, out-of-bounds user buffers, or oversized messages immediately abort with standard POSIX error codes (`-EBADF`, `-EPERM`, `-EFAULT`, `-EMSGSIZE`).
- **Capability Delegation**: Enables fine-grained capability transfer (e.g. file descriptors, shared memory regions) between client and server without exposing global namespaces.
- **Deterministic Queue Bounds**: Fixed queue capacity of 16 messages and 1024-byte payload limits guarantee deterministic kernel memory footprint under heavy IPC churn.

## Considered Alternatives

1. **Alternative 1: Unbounded Asynchronous Message Queues (Traditional UNIX Sockets)**:
   - Dynamic message allocation with variable queue sizing.
   - *Drawback*: Vulnerable to memory exhaustion DoS when a malicious process spams an unreading service.
2. **Alternative 2: Synchronous-Only Direct Rendezvous without Queuing (L4-style)**:
   - Threads block until sender and receiver rendezvous simultaneously; data copied directly between address spaces.
   - *Drawback*: Severe scheduler coupling; client blocked unconditionally if server is momentarily busy processing another request.
3. **Alternative 3: Bounded Bidirectional Channel Pair with Capability Transfer (Chosen)**:
   - Bidirectional channel endpoints created in connected pairs (`channel_endpoint_t`).
   - Fixed 16-message ring buffer per direction.
   - Explicit inline handle passing up to 4 capabilities per message.
   - Shared spinlock for both directions, eliminating all lock-ordering deadlocks.

## Decision Outcome

Adopt **Alternative 3: Bounded Bidirectional Channel Pair with Capability Transfer (`channel_t`, `zefite_msg_t`)**.

### 1. IPC Message Schema (`zefite_msg_t`)

```c
typedef struct zefite_msg {
    uint32_t opcode;                  /* Service method or protocol opcode */
    uint32_t flags;                   /* IPC transmission flags */
    pid_t sender_pid;                 /* Populated and verified by kernel */
    uint32_t payload_size;            /* Length of active data payload (<= 1024) */
    uint32_t handle_count;            /* Number of attached handles (<= 4) */
    handle_t handles[IPC_MAX_ATTACHED_HANDLES]; /* Capability handles transferred */
    uint8_t payload[IPC_MAX_PAYLOAD_SIZE];      /* Inline message data */
} zefite_msg_t;
```

### 2. System Call Contract

| Syscall | Arguments | Description | Errors |
|---|---|---|---|
| `SYS_channel_create` (`40`) | `handle_t *ends_out` | Creates connected bidirectional endpoint pair | `-EINVAL`, `-ENFILE`, `-EFAULT` |
| `SYS_channel_send` (`41`) | `handle_t ch, const zefite_msg_t *msg, uint32_t flags` | Sends bounded message over channel | `-EBADF`, `-EPERM`, `-EFAULT`, `-EMSGSIZE`, `-EAGAIN`, `-EPIPE` |
| `SYS_channel_recv` (`42`) | `handle_t ch, zefite_msg_t *msg, uint64_t timeout_ms` | Receives next message with timeout | `-EBADF`, `-EPERM`, `-EFAULT`, `-ETIMEDOUT`, `-EAGAIN`, `-EPIPE` |

### 3. Capability Transfer Semantics

When `SYS_channel_send` executes with attached handles:
1. `flags` is validated against `IPC_FLAG_VALID_MASK` (`IPC_FLAG_NONE`, `IPC_FLAG_NONBLOCK`); unsupported flags fail with `-EINVAL`. Both `IPC_FLAG_NONE` and `IPC_FLAG_NONBLOCK` fail closed with `-EAGAIN` when the bounded destination ring buffer (`16` entries) is full.
2. Kernel validates and retains each attached handle in the sender process's handle table, requiring `CAP_RIGHT_TRANSFER`.
3. Attached capability tokens are copied into the kernel message queue entry.
4. When `SYS_channel_recv` executes, the kernel reserves all required destination handle slots (`handle_reserve`) before popping the queue entry and commits them atomically (`handle_commit_reserved`). If the receiver handle table lacks capacity (`-ENFILE`), neither the queue entry/order nor the receiver handle table is mutated, allowing retry after freeing slots.
5. Waiting `channel_recv` loops (`timeout_ms > 0`) check `timer_compute_sleep_deadline` and yield only when peers are ready (`sched_yield`), using `hlt()`/`pause()` otherwise.
6. Non-transferable capabilities return `-EPERM` during send and are blocked at the boundary.

### 4. Lifecycle and Disconnection Invariant

- Closing an endpoint marks that side closed under lock and drains pending messages destined to it.
- If the peer attempts to send, `-EPIPE` is returned immediately.
- If the peer attempts to receive after remaining queue messages are drained, `-EPIPE` is returned.
- When both endpoints are closed, the shared `channel_t` is automatically freed.
