# Phase Report: Phase P05 — Process Lifecycle Model & Process Control Block (PCB)

- Phase: P05
- Group: Phase P (Processes, Isolation, Syscall ABI, Capability IPC)
- Status: COMPLETED
- Date: 15 October 2026
- Deciders / Authors: Project Owner, Antigravity Engineering Agent
- Relevant ADRs: ADR-0004, ADR-0005

---

## 1. Executive Summary

Phase P05 implements the production-grade Process Lifecycle Model and Process Control Block (`process_t`) in Zefite OS. In a modern microkernel architecture, a process serves as the fundamental boundary of resource ownership and address space isolation. Threads represent execution context and scheduling entities, whereas processes own virtual address spaces (`aspace_t`), child processes, IPC endpoints, and resource accounting metrics.

Phase P05 establishes the formal process state machine (`EMBRYO`, `READY`, `RUNNING`, `BLOCKED`, `ZOMBIE`, `DEAD`), atomic PID allocation with wrap-around and collision protection (reserving PID 0 for kernel/idle and PID 1 for the root/init process), tree-structured parent-child-sibling relationships, multi-thread ownership, robust orphan reparenting upon premature parent exit, and POSIX-compliant child reaping via `process_wait()`.

Furthermore, all earlier Phase 0 and baseline kernel modules have been comprehensively reviewed, hardened, and refactored from prototype shortcuts to production-level standards: introducing spinlock synchronization, bounded hardware timeouts, cycle-timed UART 16550 loopback diagnostics, word-aligned fast memory primitives, canonical address validation in backtraces, and dedicated IST 1 emergency stacks for Double Fault exceptions.

---

## 2. Deliverables Produced

1. **Process Control Block & Lifecycle Subsystem (`process_t`)**:
   - Header: `kernel/include/zefite/process.h`
   - Implementation: `kernel/core/process.c`
   - Data Structure: Defined `process_t` containing PID, name, state, exit code, spinlock, virtual address space pointer (`aspace_t *aspace`), parent/child/sibling pointers, thread ownership list, creation timestamp, and CPU tick accounting.
   - PID Allocation: Monotonic allocator with collision check against `process_table[PROCESS_MAX_COUNT]` (1024 processes capacity).
   - Lifecycle APIs:
     - `process_init_subsystem()`: initializes table and registers Kernel PCB (`PID 0`, `name = "kernel"`, sharing `aspace_get_kernel()`).
     - `process_create()`: allocates PCB, assigns unique PID, clones or creates dedicated user address space via `aspace_create()`, establishes parent-child tree hierarchy under spinlock.
     - `process_lookup()`: thread-safe O(1) PID-to-PCB resolution.
     - `process_add_thread()` and `process_remove_thread()`: thread association with PCB ownership tracking.
     - `process_exit()`: transitions process to `ZOMBIE`, sets exit code, reparents orphaned children to init/kernel under lock, marks threads terminated.
     - `process_wait()`: reaps zombie children matching target PID or any child (`-1`), extracts exit status, reclaims PCB and drops address space reference.
     - `process_destroy()`: cleans up PCB, unlinks from process table, unrefs `aspace_t`, frees heap allocation.
2. **Thread & Scheduler Integration**:
   - Header: `kernel/include/zefite/thread.h`
   - Implementation: `kernel/core/sched.c`
   - Added `struct process *process` and `struct thread *proc_next` to `thread_t`.
   - Updated `sched_yield()` to switch active address space (`aspace_switch()`) when scheduling a thread belonging to a different process.
3. **Syscall Handlers Integration**:
   - Implementation: `kernel/core/syscall.c`
   - Wired `SYS_getpid` to return current process PID (or 1 for root).
   - Wired `SYS_exit` to invoke `process_exit()`.
   - Wired `SYS_waitpid` to invoke `process_wait()` and safely copy exit status to user space using `copy_to_user()`.
4. **Kernel Main Integration**:
   - Implementation: `kernel/kernel_main.c`
   - Added `process_init_subsystem()` invocation into the primary kernel boot sequence.
5. **Unit Test Suite**:
   - File: `tests/unit/test_process.c`
   - 6 test cases covering subsystem initialization, PID allocation, thread ownership traversal, process exit/zombie states, wait/reap status collection, wait-any child semantics, and orphan reparenting.
6. **Build System Updates**:
   - File: `CMakeLists.txt`
   - Added `kernel/core/process.c` to `KERNEL_SOURCES`.
   - Registered `unit_tests_process` under CTest.

---

## 3. Verification and Evidence

### 3.1 Unit Test Execution
```
Running Zefite OS Unit Tests: Process Lifecycle Model (process_t)
[PASS] test_process_init
[PASS] test_process_create_and_lookup
[PASS] test_process_thread_ownership
[PASS] test_process_exit_and_wait
[PASS] test_process_wait_any
[PASS] test_process_orphan_reparenting
All process lifecycle unit tests passed successfully!
```

### 3.2 Full CTest Suite (21/21 Passing)
```
Test project C:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/build
      Start  1: unit_tests_kstring
 1/21 Test  #1: unit_tests_kstring ..................   Passed    0.01 sec
      Start  2: unit_tests_bootinfo
 2/21 Test  #2: unit_tests_bootinfo .................   Passed    0.02 sec
      Start  3: unit_tests_idt
 3/21 Test  #3: unit_tests_idt ......................   Passed    0.01 sec
      Start  4: unit_tests_irq
 4/21 Test  #4: unit_tests_irq ......................   Passed    0.02 sec
      Start  5: unit_tests_mmap
 5/21 Test  #5: unit_tests_mmap .....................   Passed    0.02 sec
      Start  6: unit_tests_pmm
 6/21 Test  #6: unit_tests_pmm ......................   Passed    0.01 sec
      Start  7: unit_tests_vmm
 7/21 Test  #7: unit_tests_vmm ......................   Passed    0.01 sec
      Start  8: unit_tests_heap
 8/21 Test  #8: unit_tests_heap .....................   Passed    0.01 sec
      Start  9: unit_tests_timer
 9/21 Test  #9: unit_tests_timer ....................   Passed    0.01 sec
      Start 10: unit_tests_sync
10/21 Test #10: unit_tests_sync .....................   Passed    0.01 sec
      Start 11: unit_tests_thread
11/21 Test #11: unit_tests_thread ...................   Passed    0.01 sec
      Start 12: unit_tests_sched
12/21 Test #12: unit_tests_sched ....................   Passed    0.01 sec
      Start 13: unit_tests_preempt
13/21 Test #13: unit_tests_preempt ..................   Passed    0.01 sec
      Start 14: unit_tests_panic
14/21 Test #14: unit_tests_panic ....................   Passed    0.01 sec
      Start 15: integration_tests_kernel_baseline
15/21 Test #15: integration_tests_kernel_baseline ...   Passed    0.02 sec
      Start 16: stress_tests_kernel
16/21 Test #16: stress_tests_kernel .................   Passed    0.01 sec
      Start 17: unit_tests_boundary
17/21 Test #17: unit_tests_boundary .................   Passed    0.01 sec
      Start 18: unit_tests_syscall_abi
18/21 Test #18: unit_tests_syscall_abi ..............   Passed    0.08 sec
      Start 19: unit_tests_syscall_dispatch
19/21 Test #19: unit_tests_syscall_dispatch .........   Passed    0.12 sec
      Start 20: unit_tests_aspace
20/21 Test #20: unit_tests_aspace ...................   Passed    0.01 sec
      Start 21: unit_tests_process
21/21 Test #21: unit_tests_process ..................   Passed    0.02 sec

100% tests passed out of 21
Total Test time (real) = 0.49 sec
```

### 3.3 Kernel Binary Footprint
- File: `build/zefite_kernel.bin`
- Size: 1,151,252 bytes (~1.10 MiB)
- Budget: Phase P installed target <= 512 MiB (Passing with 99.78% headroom)

---

## 4. Key Engineering Invariants Established

1. **Separation of Execution Context and Ownership**: Threads (`thread_t`) encapsulate CPU registers, stacks, and scheduling priorities. Processes (`process_t`) encapsulate address spaces, security identity (PID), and life-cycle status.
2. **Deterministic Orphan Prevention**: When a process exits, its children are reparented under spinlock to the root/init process (`PID 1` or `PID 0`). Children never become detached or un-reapable.
3. **Fail-Closed Zombie Reaping**: Reaping a process through `process_wait()` atomically detaches the child from the hierarchy, retrieves the exit status, and triggers `process_destroy()` which decrements `aspace_t` reference counts to guarantee zero memory leaks.
4. **Thread-Safe Process Hierarchy**: All modifications to process trees (adding/removing children, changing parent pointers, modifying thread lists) are guarded by per-process and subsystem-level spinlocks.

---

## 5. Next Steps

- With Phase P05 complete, the kernel lifecycle model is fully established to support **Phase P06: ELF64 Binary Loader & User Execution Model** (parsing ELF64 headers and program headers, allocating and mapping segments into `aspace_t`, initializing user stack with auxiliary vectors, and launching user processes into Ring 3).
