# ADR-0006: Process Handle and Capability Security Model

- Status: ACCEPTED
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P06

## Context and Problem Statement

In Zefite OS, user-mode processes execute in Ring 3 and must interact with system resources (console streams, IPC message channels, child processes, threads, and shared memory regions). In traditional monolithic operating systems (such as legacy Unix), resources are represented by ambient authority, global identifiers, or ambient file descriptors where access control is often coarse-grained and vulnerable to confused deputy attacks, privilege escalation, and resource forgery.

To enforce the principle of least privilege, strict microkernel isolation, and modular security:
1. All authority in user space must be represented explicitly via unforgeable capability tokens (`capability_t`).
2. User applications must never manipulate raw kernel pointers, physical memory descriptors, or global resource identifiers directly.
3. Every operation requested through a system call (`SYS_write`, `SYS_read`, `SYS_close`, `SYS_channel_send`, `SYS_channel_recv`) must be mediated by an opaque process-local handle (`handle_t`).
4. Handles must carry fine-grained, cryptographically non-forgeable rights bitmasks (`CAP_RIGHT_READ`, `CAP_RIGHT_WRITE`, `CAP_RIGHT_EXEC`, `CAP_RIGHT_MAP`, `CAP_RIGHT_TRANSFER`, `CAP_RIGHT_REVOKE`, `CAP_RIGHT_INSPECT`).
5. Handle tables must support rights attenuation: when a parent process spawns a child or transfers a handle over an IPC channel, capabilities can only retain or reduce their privileges, never expand them.
6. Handles must fail closed on invalid descriptors (`-EBADF`), missing rights (`-EPERM`), or table exhaustion (`-ENFILE`).

## Decision Drivers

- **Principle of Least Privilege**: A process can only perform operations explicitly permitted by the rights bitmask in its handle table.
- **Fail-Closed Security**: Any lookup with invalid indices, unallocated slots, or deficient rights fails immediately without modifying state or leaking kernel information.
- **Microkernel Alignment**: Establishes a uniform abstraction for files, memory regions, process handles, and IPC channels before introducing complex drivers or binary loaders.
- **Concurrency & Spinlock Protection**: Handle table operations (allocation, lookup, revocation, cloning, destruction) must be protected by spinlocks to guarantee thread safety across multi-threaded processes.
- **Deterministic Resource Reclamation**: Closing a handle or destroying a process systematically frees associated handle table entries and drops underlying object references.

## Considered Alternatives

1. **Alternative 1: Global Kernel Resource Table with Ambient File Descriptors (Unix-style)**:
   - Global integer table where access rights are checked via global user ID / permission bits on open.
   - *Drawback*: Susceptible to confused deputy vulnerabilities, global race conditions, ambient authority abuse, and global namespace contention.
2. **Alternative 2: Raw Cryptographic Capability Tokens in User Space**:
   - Give user applications HMAC/crypto-signed tokens stored in user memory.
   - *Drawback*: Excessive cryptographic verification overhead on every system call; tokens can be leaked, replayed, or forged if keys are exposed.
3. **Alternative 3: Per-Process Kernel-Managed Handle Tables with Rights Bitmasks (Chosen)**:
   - Tokens (`capability_t`) reside strictly within privileged kernel memory.
   - User space holds only opaque, small positive integers (`handle_t` from `0` to `255`).
   - Every system call indexes the calling process's handle table and verifies required rights under a local spinlock.
   - Inheritance and transfer over IPC are explicitly filtered by `CAP_RIGHT_TRANSFER`.

## Decision Outcome

Adopt **Alternative 3: Per-Process Kernel-Managed Handle Tables with Rights Bitmasks (`handle_table_t`)**.

### 1. Capability Token Geometry

```c
typedef struct capability {
    cap_type_t type;    /* CAP_TYPE_CONSOLE, PROCESS, THREAD, MEMORY, CHANNEL */
    uint32_t rights;    /* CAP_RIGHT_* bitmask */
    void *object;       /* Pointer to underlying kernel subsystem object */
} capability_t;
```

### 2. Capability Rights Bitmask

| Right Constant | Bit Value | Description |
|---|---|---|
| `CAP_RIGHT_NONE` | `0x00000000` | No rights permitted. |
| `CAP_RIGHT_READ` | `0x00000001` | Read data from object (stream, file, IPC channel). |
| `CAP_RIGHT_WRITE` | `0x00000002` | Write data to object. |
| `CAP_RIGHT_EXEC` | `0x00000004` | Execute code from mapped object. |
| `CAP_RIGHT_MAP` | `0x00000008` | Map memory object into virtual address space. |
| `CAP_RIGHT_TRANSFER` | `0x00000010` | Capability may be cloned or passed to child/peer processes. |
| `CAP_RIGHT_REVOKE` | `0x00000020` | Holder may attenuate or revoke rights on this handle. |
| `CAP_RIGHT_INSPECT` | `0x00000040` | Inspect status, PID, thread ID, or size. |
| `CAP_RIGHT_ALL` | `0x0000007F` | Full administrative authority over object. |

### 3. Handle Lifecycle & Standard Descriptors

On process creation:
- Slot 0 (`CAP_STDIN_HANDLE`): Console input stream with `CAP_RIGHT_READ | CAP_RIGHT_TRANSFER`.
- Slot 1 (`CAP_STDOUT_HANDLE`): Console output stream with `CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER`.
- Slot 2 (`CAP_STDERR_HANDLE`): Console error stream with `CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER`.
- Slots 3..255: Unallocated (`CAP_TYPE_NONE`), available for dynamic handle allocation.

When a process exits or is destroyed:
- `handle_table_destroy()` clears all slots, zeroes tokens, and decrements object references.

### 4. Rights Attenuation Invariant

When `handle_table_clone()` executes (e.g. during process creation or handle passing):
- Capabilities without `CAP_RIGHT_TRANSFER` are strictly omitted from the destination table.
- Capabilities cannot gain rights during clone or IPC transfer; rights bitmasks can only be equal or a subset (`child_rights = parent_rights & allowed_mask`).

## Consequences

### Positive
- Strict separation between user-space opaque handle integers and kernel-space capability tokens.
- Eliminates hardcoded file descriptors and ambient privilege escalation across system calls.
- Provides a clean, unified security substrate for Phase P07 (IPC Channels) and Phase S (Storage / VFS).
- Thread-safe allocation, lookup, and revocation via spinlocks.

### Negative / Tradeoffs
- Fixed table capacity of 256 handles per process (can be dynamically paged if future requirements exceed 256 concurrent handles).
- Minor lookup overhead (spinlock acquire + bitmask check) on handle-mediated system calls.
