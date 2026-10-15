# Phase Report: Phase P06 — Handle & Capability Security Model

- Phase: P06
- Group: Phase P (Processes, Isolation, Syscall ABI, Capability IPC)
- Status: COMPLETED
- Date: 15 October 2026
- Deciders / Authors: Project Owner, Antigravity Engineering Agent
- Relevant ADRs: ADR-0004, ADR-0005, ADR-0006

---

## 1. Executive Summary

Phase P06 implements the production-grade Handle and Capability Security Model (`capability_t`, `handle_table_t`) in Zefite OS. In a modern capability-based microkernel, authority over kernel and system resources (console streams, IPC message channels, child processes, threads, and memory objects) is never ambient or governed by global IDs. Instead, authority is represented exclusively by unforgeable capability tokens residing in privileged kernel memory, indexed by process-local opaque integer handles (`handle_t`).

Phase P06 establishes fine-grained rights bitmasks (`CAP_RIGHT_READ`, `CAP_RIGHT_WRITE`, `CAP_RIGHT_EXEC`, `CAP_RIGHT_MAP`, `CAP_RIGHT_TRANSFER`, `CAP_RIGHT_REVOKE`, `CAP_RIGHT_INSPECT`), thread-safe per-process handle tables (`CAP_MAX_HANDLES = 256`), rights attenuation on inheritance/transfer, standard console handle initialization (stdin, stdout, stderr), fail-closed permission enforcement, and deep integration with the system call subsystem (`SYS_write`, `SYS_read`, `SYS_close`).

---

## 2. Deliverables Produced

1. **Architecture Decision Record (ADR-0006)**:
   - File: `docs/adr/ADR-0006-HANDLE-AND-CAPABILITY-SECURITY-MODEL.md`
   - Formally documented capability tokens, rights bitmasks, process handle tables, rights attenuation, and fail-closed security invariants.

2. **Capability & Handle Subsystem**:
   - Header: `kernel/include/zefite/capability.h`
   - Implementation: `kernel/core/capability.c`
   - Data Structures:
     - `capability_t`: encapsulates `cap_type_t type`, `uint32_t rights`, and `void *object`.
     - `handle_table_t`: spinlock-protected array of 256 capability slots per process.
   - Core Primitives:
     - `handle_table_init()`: zeroes entries, initializes spinlock, sets count to 0.
     - `handle_table_init_standard()`: populates standard console handles (stdin=0, stdout=1, stderr=2) with transfer rights.
     - `handle_table_destroy()`: clears all slots and reclaims resources under spinlock.
     - `handle_table_clone()`: clones transferable capabilities (`CAP_RIGHT_TRANSFER`) into child table; non-transferable capabilities remain uncopied.
     - `handle_allocate()`: allocates the lowest free slot, returns `handle_t` or `-ENFILE` if full.
     - `handle_allocate_exact()`: reserves an exact slot number, returns `-EBUSY` if occupied.
     - `handle_lookup()`: fail-closed validation verifying slot occupancy and required rights mask under spinlock; returns `-EBADF` on invalid/closed handle or `-EPERM` on deficient rights.
     - `handle_close()`: frees slot and decrements handle count; returns `-EBADF` on invalid handle.
     - `handle_revoke()`: attenuates rights bitmask; automatically closes handle if all rights are stripped.

3. **Core Types Definition**:
   - File: `kernel/include/zefite/types.h`
   - Added `typedef int32_t handle_t;` and `#define INVALID_HANDLE ((handle_t)-1)`.

4. **Process Lifecycle Integration**:
   - Files: `kernel/include/zefite/process.h`, `kernel/core/process.c`
   - Embedded `handle_table_t handles;` directly in `process_t`.
   - On `process_create()`: automatically inherits transferable capabilities from parent or initializes standard console handles.
   - On `process_destroy()`: calls `handle_table_destroy(&proc->handles)` to clean up tokens without leaks.
   - Guarded kernel process fallback to guarantee standard handles exist even before full subsystem bootstrap.

5. **Syscall Handlers Integration**:
   - File: `kernel/core/syscall.c`
   - Refactored `sys_write_handler` to look up handle with `CAP_RIGHT_WRITE` through the caller's handle table.
   - Implemented `sys_read_handler` requiring `CAP_RIGHT_READ`.
   - Implemented `sys_close_handler` closing the handle via `handle_close()`.
   - Registered `SYS_read` and `SYS_close` in `syscall_table` and validated bounds in `syscall_validate_call`.

6. **Build System & Subsystem Bundles**:
   - File: `CMakeLists.txt`
   - Added `kernel/core/capability.c` to `ZEFITE_SYSCALL_SOURCES`.
   - Registered `unit_tests_capability` under CTest.

7. **Unit Test Suite**:
   - File: `tests/unit/test_capability.c`
   - 9 test cases covering lifecycle, standard handles, dynamic allocation, rights checks, fail-closed invalid handles, revocation, closing and reuse, cloning and transfer rights attenuation, table capacity saturation (`CAP_MAX_HANDLES = 256`), and NULL safety.

---

## 3. Verification and Evidence

### 3.1 Build Output
```
ninja -C build
ninja: Entering directory `build'
[1/9] Building C object CMakeFiles/unit_tests_syscall_dispatch.dir/tests/unit/test_syscall_dispatch.c.obj
[2/9] Building C object CMakeFiles/unit_tests_syscall_abi.dir/kernel/core/process.c.obj
[3/9] Building C object CMakeFiles/unit_tests_syscall_dispatch.dir/kernel/core/process.c.obj
[4/9] Building C object CMakeFiles/unit_tests_process.dir/kernel/core/process.c.obj
[5/9] Building C object CMakeFiles/zefite_kernel.dir/kernel/core/process.c.obj
[6/9] Linking C executable unit_tests_syscall_abi.exe
[7/9] Linking C executable unit_tests_syscall_dispatch.exe
[8/9] Linking C executable unit_tests_process.exe
[9/9] Linking C executable zefite_kernel.exe; Generating raw kernel binary zefite_kernel.bin
```

### 3.2 Automated Test Execution
```
ctest --test-dir build --output-on-failure
Test project C:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/build
      Start  1: unit_tests_kstring
 1/22 Test  #1: unit_tests_kstring ..................   Passed    0.01 sec
      Start  2: unit_tests_bootinfo
 2/22 Test  #2: unit_tests_bootinfo .................   Passed    0.01 sec
      Start  3: unit_tests_idt
 3/22 Test  #3: unit_tests_idt ......................   Passed    0.01 sec
      Start  4: unit_tests_irq
 4/22 Test  #4: unit_tests_irq ......................   Passed    0.01 sec
      Start  5: unit_tests_mmap
 5/22 Test  #5: unit_tests_mmap .....................   Passed    0.01 sec
      Start  6: unit_tests_pmm
 6/22 Test  #6: unit_tests_pmm ......................   Passed    0.01 sec
      Start  7: unit_tests_vmm
 7/22 Test  #7: unit_tests_vmm ......................   Passed    0.01 sec
      Start  8: unit_tests_heap
 8/22 Test  #8: unit_tests_heap .....................   Passed    0.01 sec
      Start  9: unit_tests_timer
 9/22 Test  #9: unit_tests_timer ....................   Passed    0.01 sec
      Start 10: unit_tests_sync
10/22 Test #10: unit_tests_sync .....................   Passed    0.01 sec
      Start 11: unit_tests_thread
11/22 Test #11: unit_tests_thread ...................   Passed    0.01 sec
      Start 12: unit_tests_sched
12/22 Test #12: unit_tests_sched ....................   Passed    0.01 sec
      Start 13: unit_tests_preempt
13/22 Test #13: unit_tests_preempt ..................   Passed    0.01 sec
      Start 14: unit_tests_panic
14/22 Test #14: unit_tests_panic ....................   Passed    0.02 sec
      Start 15: integration_tests_kernel_baseline
15/22 Test #15: integration_tests_kernel_baseline ...   Passed    0.03 sec
      Start 16: stress_tests_kernel
16/22 Test #16: stress_tests_kernel .................   Passed    0.01 sec
      Start 17: unit_tests_boundary
17/22 Test #17: unit_tests_boundary .................   Passed    0.01 sec
      Start 18: unit_tests_syscall_abi
18/22 Test #18: unit_tests_syscall_abi ..............   Passed    0.11 sec
      Start 19: unit_tests_syscall_dispatch
19/22 Test #19: unit_tests_syscall_dispatch .........   Passed    0.12 sec
      Start 20: unit_tests_aspace
20/22 Test #20: unit_tests_aspace ...................   Passed    0.01 sec
      Start 21: unit_tests_process
21/22 Test #21: unit_tests_process ..................   Passed    0.10 sec
      Start 22: unit_tests_capability
22/22 Test #22: unit_tests_capability ...............   Passed    0.01 sec

100% tests passed out of 22

Total Test time (real) =   0.59 sec
```

---

## 4. Invariants & Acceptance Criteria Met

- [x] All capabilities stored strictly in privileged kernel memory; user space receives only opaque integer handles.
- [x] Fine-grained rights bitmask enforced on all lookups fail-closed.
- [x] Out-of-bounds, negative, or unallocated handle lookups return `-EBADF`.
- [x] Deficient permissions return `-EPERM`.
- [x] Table capacity exhaustion returns `-ENFILE`.
- [x] Concurrency safety guaranteed via spinlocks.
- [x] Rights attenuation verified: cloning omits non-transferable capabilities.
- [x] Syscalls `SYS_write`, `SYS_read`, and `SYS_close` wired to capability tables.
- [x] 100% test pass rate across all 22 test suites.

---

## 5. Next Steps

- With Phase P06 complete, the security substrate is established to support **Phase P07: IPC Message Schema & Synchronous Channel Transport** (`kernel/core/channel.c`, `SYS_channel_create`, `SYS_channel_send`, `SYS_channel_recv`), or **Phase P08: Service Supervisor Prototype & User Execution Model**.
