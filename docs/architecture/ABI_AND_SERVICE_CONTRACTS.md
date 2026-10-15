# Zefite OS ABI and Service Contracts Specification

- Version: 1.0 (Frozen at Milestone P12)
- Architecture: x86-64 (AMD64 / Long Mode)
- Status: FROZEN

## 1. System Call ABI Contract

### 1.1 Instruction and Register Convention

System call invocations use the x86-64 `SYSCALL` instruction. Returns to user mode execute via `SYSRETQ`.

- Syscall Number: `RAX`
- Input Arguments:
  - Arg 0: `RDI`
  - Arg 1: `RSI`
  - Arg 2: `RDX`
  - Arg 3: `R10` (Note: `RCX` holds user `RIP` saved by hardware)
  - Arg 4: `R8`
  - Arg 5: `R9`
- Primary Return: `RAX` (`>= 0` on success, `< 0` negative POSIX errno on failure)
- Secondary Return: `RDX`
- Hardware Clobbers: `RCX` (user RIP), `R11` (user RFLAGS)
- Preserved Across Syscalls: `RBX`, `RBP`, `RSP`, `R12`, `R13`, `R14`, `R15`

### 1.2 Active System Call Table

| Syscall | Number | Arguments | Description | Error Returns |
|---|---|---|---|---|
| `SYS_version` | 0 | 0 | Query 32-bit ABI version (`major << 16 \| minor`) | Never fails |
| `SYS_exit` | 1 | `int status` | Terminate process with exit code | Never fails |
| `SYS_yield` | 2 | 0 | Yield CPU time slice | Never fails |
| `SYS_sleep` | 3 | `uint64_t ms` | Sleep for milliseconds | `-EINVAL` |
| `SYS_getpid` | 4 | 0 | Return current process ID | Never fails |
| `SYS_gettid` | 5 | 0 | Return current thread ID | Never fails |
| `SYS_spawn` | 6 | `const char *path, char **argv, uint32_t flags` | Spawn new process image | `-EFAULT`, `-ENAMETOOLONG`, `-ENOENT` |
| `SYS_waitpid` | 7 | `pid_t pid, int *status, uint32_t options` | Wait on child process exit | `-ECHILD`, `-EINVAL`, `-EFAULT` |
| `SYS_mmap` | 10 | `void *addr, size_t len, uint32_t prot, uint32_t flags` | Map virtual memory region | `-EINVAL`, `-ENOMEM`, `-EFAULT` |
| `SYS_munmap` | 11 | `void *addr, size_t len` | Unmap virtual memory pages | `-EINVAL`, `-EFAULT` |
| `SYS_mprotect` | 12 | `void *addr, size_t len, uint32_t prot` | Modify memory permissions | `-EINVAL`, `-EFAULT` |
| `SYS_write` | 20 | `handle_t h, const void *buf, size_t count` | Write to handle / console | `-EBADF`, `-EPERM`, `-EFAULT` |
| `SYS_read` | 21 | `handle_t h, void *buf, size_t count` | Read from handle | `-EBADF`, `-EPERM`, `-EFAULT` |
| `SYS_open` | 22 | `const char *path, uint32_t flags, uint32_t mode` | Open resource handle | `-EFAULT`, `-ENAMETOOLONG`, `-ENOENT` |
| `SYS_close` | 23 | `handle_t h` | Close resource handle | `-EBADF` |
| `SYS_futex` | 30 | `uint32_t *uaddr, int op, uint32_t val, uint64_t timeout` | Fast user mutex | `-EINVAL`, `-EFAULT`, `-ETIMEDOUT` |
| `SYS_channel_create` | 40 | `handle_t *ends_out` | Create connected channel endpoint pair | `-EINVAL`, `-ENFILE`, `-EFAULT` |
| `SYS_channel_send` | 41 | `handle_t ch, const zefite_msg_t *msg, uint32_t flags` | Send message over channel | `-EBADF`, `-EPERM`, `-EFAULT`, `-EMSGSIZE`, `-EAGAIN`, `-EPIPE` |
| `SYS_channel_recv` | 42 | `handle_t ch, zefite_msg_t *msg, uint64_t timeout_ms` | Receive message from channel | `-EBADF`, `-EPERM`, `-EFAULT`, `-ETIMEDOUT`, `-EAGAIN`, `-EPIPE` |
| `SYS_service_ctrl` | 45 | `uint32_t op, service_id_t id, void *arg` | Service supervisor lifecycle control | `-EINVAL`, `-ENOENT`, `-EALREADY`, `-EFAULT` |
| `SYS_sysinfo` | 50 | `struct zefite_sysinfo *info` | Query system memory & scheduling stats | `-EFAULT` |
| `SYS_time` | 51 | 0 | Query monotonic uptime in milliseconds | Never fails |

---

## 2. Capability and Handle Security Contract

### 2.1 Capability Rights Mask

```c
#define CAP_RIGHT_NONE       0x00000000U
#define CAP_RIGHT_READ       0x00000001U
#define CAP_RIGHT_WRITE      0x00000002U
#define CAP_RIGHT_EXEC       0x00000004U
#define CAP_RIGHT_MAP        0x00000008U
#define CAP_RIGHT_TRANSFER   0x00000010U
#define CAP_RIGHT_REVOKE     0x00000020U
#define CAP_RIGHT_INSPECT    0x00000040U
#define CAP_RIGHT_ALL        0x0000007FU
```

### 2.2 Standard Handles

Each process table inherits or initializes with:
- Handle 0: Standard Input (`CAP_TYPE_CONSOLE`, `CAP_RIGHT_READ`)
- Handle 1: Standard Output (`CAP_TYPE_CONSOLE`, `CAP_RIGHT_WRITE`)
- Handle 2: Standard Error (`CAP_TYPE_CONSOLE`, `CAP_RIGHT_WRITE`)
- Handle 3: Service Control Endpoint (`CAP_TYPE_CHANNEL`, if started under supervisor)

### 2.3 Rights Attenuation Rule
When handles are cloned, delegated, or transferred over IPC:
$$\text{rights}_{\text{dest}} \subseteq \text{rights}_{\text{source}}$$
Privileges can only be retained or stripped; rights expansion is impossible.

---

## 3. IPC Channel Messaging Contract

### 3.1 Message Structure

```c
#define IPC_MAX_PAYLOAD_SIZE        1024
#define IPC_MAX_ATTACHED_HANDLES    4
#define IPC_CHANNEL_QUEUE_CAPACITY  16

typedef struct zefite_msg {
    uint32_t opcode;
    uint32_t flags;
    pid_t sender_pid;
    uint32_t payload_size;
    uint32_t handle_count;
    handle_t handles[IPC_MAX_ATTACHED_HANDLES];
    uint8_t payload[IPC_MAX_PAYLOAD_SIZE];
} zefite_msg_t;
```

### 3.2 Invariants
1. Sender identity `sender_pid` is authenticated and written by the kernel; user space cannot spoof it.
2. Transferring handles requires `CAP_RIGHT_TRANSFER`.
3. Disconnected peers receive `-EPIPE` immediately.
4. Channel queues are bounded to 16 entries per direction; non-blocking sends return `-EAGAIN` when full.

---

## 4. Service Supervisor Contract

### 4.1 State Machine

- `SERVICE_STATE_STOPPED` (0): Service is inactive.
- `SERVICE_STATE_STARTING` (1): Service process is being spawned.
- `SERVICE_STATE_RUNNING` (2): Service is active.
- `SERVICE_STATE_STOPPING` (3): Graceful stop in progress.
- `SERVICE_STATE_CRASHED` (4): Process exited unexpectedly; candidate for restart.
- `SERVICE_STATE_FAILED` (5): Runaway crash loop detected; flapping lockout engaged.

### 4.2 Restart Policies

- `SERVICE_RESTART_NEVER`: Never automatically restarts.
- `SERVICE_RESTART_ON_FAILURE`: Restarts if exit code != 0 or if terminated by crash signal.
- `SERVICE_RESTART_ALWAYS`: Restarts on any termination (unless explicitly stopped).

### 4.3 Flapping Prevention
If a service crashes more than `max_restarts` (default: 3) within `restart_window_ms` (default: 5000 ms), the supervisor locks the service in `SERVICE_STATE_FAILED` and halts restart loops.
