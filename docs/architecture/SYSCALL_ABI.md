# Zefite OS System Call ABI Specification

- Status: FROZEN FOR PHASE P
- Relevant Phase: P02
- Architecture: x86-64 (AMD64 / Intel 64 Long Mode)

## 1. Overview and Design Principles

The Zefite OS System Call Application Binary Interface (ABI) defines the low-level contract between unprivileged user-mode applications (Ring 3) and the Zefite microkernel (Ring 0).

The design prioritizes:
1. **Low-Latency Transitions**: Leverages the x86-64 hardware `SYSCALL` and `SYSRET` instruction pair.
2. **Deterministic Calling Conventions**: Aligns with the AMD64 ABI standard to allow seamless compiler support and standard libc integration.
3. **Fail-Closed Security**: Every user-supplied argument, memory address, and length is strictly validated before kernel access. Malformed or malicious inputs fail immediately without side effects or information leakage.

---

## 2. Register Mapping & Calling Convention

### 2.1 Syscall Invocation Registers
When invoking a system call via the `SYSCALL` instruction:

| Register | Role | Description |
|---|---|---|
| `RAX` | **Syscall Number** | Identifies the requested kernel service (`SYS_*`). |
| `RDI` | **Argument 0** | First syscall parameter. |
| `RSI` | **Argument 1** | Second syscall parameter. |
| `RDX` | **Argument 2** | Third syscall parameter. |
| `R10` | **Argument 3** | Fourth syscall parameter (*Note: `RCX` is clobbered by `SYSCALL` hardware to save user `RIP`*). |
| `R8`  | **Argument 4** | Fifth syscall parameter. |
| `R9`  | **Argument 5** | Sixth syscall parameter. |

### 2.2 Return Registers
On return to user mode via `SYSRET`:

| Register | Role | Description |
|---|---|---|
| `RAX` | **Primary Return** | Non-negative integer (`0` to `2^63 - 1`) on success; Negative error code (`-1` to `-4095`) on failure. |
| `RDX` | **Secondary Return** | Optional secondary return value (used for 128-bit results or compound values). |

### 2.3 Register Preservation Invariant
- **Preserved across syscall**: `RBX`, `RBP`, `RSP`, `R12`, `R13`, `R14`, `R15`.
- **Clobbered by hardware/kernel**:
  - `RCX`: Overwritten by hardware with user `RIP`.
  - `R11`: Overwritten by hardware with user `RFLAGS`.
  - `RAX`: Overwritten with return code.
- **Scrubbed for security**: Any scratch register not carrying return data is zeroed on ring return to prevent leaking kernel stack or heap addresses.

---

## 3. Error Handling Convention

Zefite OS adheres to the negative `errno` convention:
- A successful syscall returns `0` or a positive integer (e.g., number of bytes read/written, handle descriptor, process ID).
- An error condition returns a negative value in the range `[-4095, -1]`. The absolute value corresponds to standard POSIX error codes defined in `zefite/errno.h`.
- Userland wrappers (libc / runtime) check if `(uint64_t)ret >= (uint64_t)-4095`: if true, set `errno = -ret` and return `-1`.

### Key Error Codes

| Code | Value | Meaning |
|---|---|---|
| `EOK` | `0` | Operation succeeded. |
| `EPERM` | `1` | Operation not permitted / insufficient capability rights. |
| `ENOENT` | `2` | No such process, handle, or resource. |
| `ESRCH` | `3` | No such process or thread. |
| `EBADF` | `9` | Bad or invalid handle descriptor. |
| `EAGAIN` | `11` | Resource temporarily unavailable; try again. |
| `ENOMEM` | `12` | Out of physical memory or virtual address space. |
| `EACCES` | `13` | Permission denied. |
| `EFAULT` | `14` | Bad address; pointer outside user space or unmapped. |
| `EBUSY` | `16` | Resource or device is busy. |
| `EEXIST` | `17` | Entity or resource already exists. |
| `EINVAL` | `22` | Invalid argument, unsupported flag, or alignment failure. |
| `ENAMETOOLONG` | `36` | String argument exceeds maximum allowed length. |
| `ENOSYS` | `38` | Syscall number is unallocated or unimplemented. |
| `ETIMEDOUT` | `110`| Operation timed out. |

---

## 4. Syscall Number Allocation Table

| Number | Name | Arguments | Description |
|---|---|---|---|
| `0` | `SYS_version` | `0` | Returns packed 32-bit ABI version (`major << 16 \| minor`). |
| `1` | `SYS_exit` | `1` (`int status`) | Terminates calling thread/process with exit code. |
| `2` | `SYS_yield` | `0` | Voluntarily yields remaining CPU time quantum. |
| `3` | `SYS_sleep` | `1` (`uint64_t ms`) | Suspends calling thread for specified milliseconds. Blocks on the kernel scheduler with a deadline wake on hardware (SC04). |
| `4` | `SYS_getpid` | `0` | Returns calling process ID. |
| `5` | `SYS_gettid` | `0` | Returns calling thread ID. |
| `6` | `SYS_spawn` | `3` (`const char *path`, `char **argv`, `uint32_t flags`) | Spawns a new isolated process image. |
| `7` | `SYS_waitpid`| `3` (`pid_t pid`, `int *status`, `uint32_t options`) | Waits for process state change. |
| `10` | `SYS_mmap` | `4` (`void *addr`, `size_t len`, `uint32_t prot`, `uint32_t flags`) | Maps virtual memory region into user address space. |
| `11` | `SYS_munmap` | `2` (`void *addr`, `size_t len`) | Unmaps virtual memory pages. |
| `12` | `SYS_mprotect`| `3` (`void *addr`, `size_t len`, `uint32_t prot`) | Modifies page permissions (R/W/X). |
| `20` | `SYS_write` | `3` (`handle_t h`, `const void *buf`, `size_t count`) | Writes bytes to handle / console. |
| `21` | `SYS_read` | `3` (`handle_t h`, `void *buf`, `size_t count`) | Reads bytes from handle. |
| `22` | `SYS_open` | `3` (`const char *path`, `uint32_t flags`, `uint32_t mode`) | Opens handle to resource. |
| `23` | `SYS_close` | `1` (`handle_t h`) | Closes handle descriptor. |
| `30` | `SYS_futex` | `4` (`uint32_t *uaddr`, `int op`, `uint32_t val`, `uint64_t timeout`) | Fast user-space mutex / synchronization primitive. |
| `40` | `SYS_channel_create` | `0` | Creates a bidirectional IPC message channel. |
| `41` | `SYS_channel_send` | `3` (`handle_t ch`, `const void *msg`, `uint32_t flags`) | Sends bounded message over IPC channel. |
| `42` | `SYS_channel_recv` | `3` (`handle_t ch`, `void *msg_buf`, `uint64_t timeout`) | Receives message from IPC channel. |
| `45` | `SYS_service_ctrl` | `3` (`uint32_t op`, `service_id_t id`, `void *arg`) | Service supervisor lifecycle management. |
| `50` | `SYS_sysinfo`| `1` (`struct sysinfo *info`) | Populates system memory and scheduling statistics. |
| `51` | `SYS_time` | `0` | Returns monotonic system uptime in milliseconds. |

---

## 5. Malformed-Input Rules and Boundary Contracts

Every user-space parameter is untrusted and must be verified against the following invariants:

### 5.1 Pointer and Buffer Validation
1. **Canonical User Space**: Pointer `ptr` and buffer `[ptr, ptr + len)` must reside entirely within `0x0000_0000_0000_1000` to `0x0000_7FFF_FFFF_FFFF`.
2. **Null Guard Enforcement**: Pointers in `0x0` to `0xFFF` are rejected with `-EFAULT`.
3. **Wrap-Around Rejection**: If `ptr + len < ptr`, the syscall immediately aborts with `-EFAULT`.
4. **Non-Canonical Hole & Kernel Space**: Any address `>= 0x0000_8000_0000_0000` is rejected with `-EFAULT`.
5. **Zero-Length Buffers**: A buffer length of `0` is rejected with `-EINVAL`.

### 5.2 String Validation
1. User strings (e.g., file paths, process names) must terminate with `\0` within the bounded limit (`max_len`).
2. Unterminated strings return `-ENAMETOOLONG`.
3. If a string crosses into the non-canonical hole or kernel space prior to finding `\0`, it is rejected with `-EFAULT`.

### 5.3 Alignment Rules
- Data structures passed by reference must be aligned to their natural boundary (e.g., 4 bytes for `uint32_t`, 8 bytes for `uint64_t`). Unaligned pointers return `-EINVAL`.

### 5.4 Syscall Range Checking
- If `RAX >= SYS_MAX_SYSCALL` or the corresponding table slot is unallocated, the kernel returns `-ENOSYS`.

### 5.5 Process Isolation, Wait Reaping, and W^X Memory Policy (SY01 / SY02)
1. **Per-Thread Kernel Entry Stack, Per-CPU SWAPGS Scratch & Canonical SYSRET**: Scheduler switches update active `TSS.RSP0`, `zefite_active_kernel_rsp0`, and per-CPU `zefite_cpu_local.kernel_rsp0` to the incoming thread's kernel stack top (`kernel_stack_top`). `syscall_entry_stub` uses `swapgs` (under `FMASK`-masked `IF=0`) to save user `RSP` into `[gs:8]` and load kernel `RSP` from `[gs:0]`, pushes user `RSP`, zeroes `[gs:8]`, and immediately restores user `GS.base` via `swapgs` before invoking C (`and rsp, -16`, `sub rsp, 32`, `cld`). On return it validates canonical lower-half Ring 3 `RCX` and user `RSP` before `pop rsp` / `o64 sysret`, sanitizes `R11`, and zeroes scratch registers.
2. **Wait Status Observation Before Reap**: `SYS_waitpid` observes a candidate zombie child (`process_wait_peek`) and delivers/validates the status copy before committing zombie reclamation (`process_wait`), so failed status copies leave the child reapable. With no zombie available, the kernel blocks the calling thread on the parent's child wait queue until a child exits (SC04); host test builds keep the historical non-blocking polling contract.
3. **Per-Process Free-Region `SYS_mmap` & Strict W^X**: Hintless `SYS_mmap(0, ...)` searches each process's own `aspace` from per-process `mmap_next_addr` (`[0x40000000, 0x0000700000000000)`). Both `SYS_mmap` and `SYS_mprotect` accept only `SYS_PROT_READ` (`1`), `SYS_PROT_WRITE` (`2`), `SYS_PROT_EXEC` (`4`) and enforce strict W^X by rejecting unknown bits or `SYS_PROT_WRITE | SYS_PROT_EXEC` with `-EINVAL`.
