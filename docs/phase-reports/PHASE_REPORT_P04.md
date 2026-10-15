# Phase Report: Phase P04 — User Address-Space Model

- Phase: P04
- Group: Phase P (Processes, Isolation, Syscall ABI, Capability IPC)
- Status: COMPLETED
- Date: 15 October 2026
- Deciders / Authors: Project Owner, Antigravity Engineering Agent
- Relevant ADRs: ADR-0004, ADR-0005

---

## 1. Executive Summary

Phase P04 implements the per-process User Address-Space Model (`aspace_t`) and low-level VMM primitives for virtual address space isolation in Zefite OS. In x86-64 long mode, unprivileged user processes execute in Ring 3 with private PML4 page tables. The address space model enforces strict isolation: user entries 0..255 (`0x0000000000000000` to `0x00007FFFFFFFFFFF`) are private to each process, while kernel entries 256..511 (`0xFFFF800000000000` to `0xFFFFFFFFFFFFFFFF`) are cloned from `kernel_pml4` to share direct physical mappings, kernel code, and interrupt handlers.

All address space mappings are validated fail-closed against the canonical user boundary, with permanent null guard page protection (`< 0x1000`), alignment checks, and recursive memory reclamation on destruction that guarantees zero physical frame and kernel heap leaks.

---

## 2. Deliverables Produced

1. **Architecture Decision Record (ADR-0005)**:
   - File: `docs/adr/ADR-0005-USER-ADDRESS-SPACE-AND-ISOLATION-MODEL.md`
   - Formalized 48-bit canonical address partitioning, higher-half shallow copy invariants, private lower-half allocation, anonymous page zeroing, and recursive page table reclamation.
2. **Virtual Memory Manager Enhancements**:
   - Files: `kernel/include/zefite/mm/vmm.h`, `kernel/core/vmm.c`
   - Added `vmm_create_user_pml4()`: allocates root PML4 frame, zeroes user entries 0..255, clones kernel entries 256..511 from `kernel_pml4`.
   - Added `vmm_destroy_user_pml4()`: recursively traverses user-level tables (PDPT, PD, PT) in entries 0..255, reclaims frames back to PMM, and frees root PML4 frame.
   - Added `vmm_switch_pml4()` and `vmm_get_active_pml4()`: manages active CR3 / hardware page table pointer.
   - Enhanced `get_or_create_table()` to propagate `VMM_FLAG_USER` to intermediate table entries when mapping user pages.
3. **Address Space Subsystem (`aspace_t`)**:
   - Files: `kernel/include/zefite/mm/aspace.h`, `kernel/core/aspace.c`
   - Implemented thread-safe `aspace_t` container with spinlock protection and reference counting.
   - Implemented `aspace_create()`, `aspace_ref()`, `aspace_unref()`.
   - Implemented `aspace_map()`: validates user canonical range, enforces `VMM_FLAG_USER | VMM_FLAG_PRESENT`, and tracks mapped page counts.
   - Implemented `aspace_unmap()`: removes virtual mappings and optionally frees backing physical frames.
   - Implemented `aspace_alloc()`: allocates physical frames from PMM, zeroes page contents to eliminate data leakage, and maps them to user space.
   - Implemented `aspace_set_permissions()`: updates user page permissions (writable, no-execute).
   - Implemented `aspace_switch()`, `aspace_get_current()`, `aspace_switch_kernel()`: manages active address space transitions and automatic fallback to kernel space upon destruction of active space.
4. **Unit Test Suite**:
   - File: `tests/unit/test_aspace.c`
   - 7 test cases covering creation, structure mirroring, process isolation, boundary enforcement, anonymous memory zeroing, permissions, reference counting, recursive memory reclamation, and context switching.
5. **Build System Registration**:
   - File: `CMakeLists.txt`
   - Added `kernel/core/aspace.c` to `KERNEL_SOURCES`.
   - Added `unit_tests_aspace` test target.

---

## 3. Verification and Evidence

### 3.1 Test Suite Results
```
Running Zefite OS Unit Tests: User Address-Space Model (aspace_t)
[PASS] test_aspace_create_and_structure
[PASS] test_aspace_isolation
[PASS] test_aspace_fail_closed_validation
[PASS] test_aspace_alloc_anonymous_and_zeroed
[PASS] test_aspace_permissions
[PASS] test_aspace_refcounting_and_destruction
[PASS] test_aspace_context_switching
All user address-space unit tests passed successfully!
```

### 3.2 Full CTest Run (20/20 Passing)
```
      Start  1: unit_tests_kstring
 1/20 Test  #1: unit_tests_kstring ..................   Passed    0.09 sec
      Start  2: unit_tests_bootinfo
 2/20 Test  #2: unit_tests_bootinfo .................   Passed    0.09 sec
      Start  3: unit_tests_idt
 3/20 Test  #3: unit_tests_idt ......................   Passed    0.09 sec
      Start  4: unit_tests_irq
 4/20 Test  #4: unit_tests_irq ......................   Passed    0.09 sec
      Start  5: unit_tests_mmap
 5/20 Test  #5: unit_tests_mmap .....................   Passed    0.08 sec
      Start  6: unit_tests_pmm
 6/20 Test  #6: unit_tests_pmm ......................   Passed    0.09 sec
      Start  7: unit_tests_vmm
 7/20 Test  #7: unit_tests_vmm ......................   Passed    0.08 sec
      Start  8: unit_tests_heap
 8/20 Test  #8: unit_tests_heap .....................   Passed    0.03 sec
      Start  9: unit_tests_timer
 9/20 Test  #9: unit_tests_timer ....................   Passed    0.05 sec
      Start 10: unit_tests_sync
10/20 Test #10: unit_tests_sync .....................   Passed    0.04 sec
      Start 11: unit_tests_thread
11/20 Test #11: unit_tests_thread ...................   Passed    0.08 sec
      Start 12: unit_tests_sched
12/20 Test #12: unit_tests_sched ....................   Passed    0.08 sec
      Start 13: unit_tests_preempt
13/20 Test #13: unit_tests_preempt ..................   Passed    0.08 sec
      Start 14: unit_tests_panic
14/20 Test #14: unit_tests_panic ....................   Passed    0.04 sec
      Start 15: integration_tests_kernel_baseline
15/20 Test #15: integration_tests_kernel_baseline ...   Passed    0.10 sec
      Start 16: stress_tests_kernel
16/20 Test #16: stress_tests_kernel .................   Passed    0.09 sec
      Start 17: unit_tests_boundary
17/20 Test #17: unit_tests_boundary .................   Passed    0.06 sec
      Start 18: unit_tests_syscall_abi
18/20 Test #18: unit_tests_syscall_abi ..............   Passed    0.08 sec
      Start 19: unit_tests_syscall_dispatch
19/20 Test #19: unit_tests_syscall_dispatch .........   Passed    0.07 sec
      Start 20: unit_tests_aspace
20/20 Test #20: unit_tests_aspace ...................   Passed    0.05 sec

100% tests passed out of 20
Total Test time (real) = 1.47 sec
```

### 3.3 Kernel Binary Footprint
- File: `build/zefite_kernel.bin`
- Size: 1,130,768 bytes (~1.08 MiB)
- Budget: Phase P installed target <= 512 MiB (Passing with 99.8% headroom)

---

## 4. Key Engineering Invariants Established

1. **Upper-Half Sharing Invariant**: When creating a user address space, entries 256..511 of the root PML4 are cloned by value from `kernel_pml4`. This guarantees identical higher-half kernel virtual mappings across all processes without requiring duplicate physical page tables.
2. **Lower-Half Isolation Invariant**: Entries 0..255 are strictly isolated. No process can read, write, or affect the page table structures of any other process.
3. **Null Guard Invariant**: All mappings below `0x1000` (the first 4 KiB page) are rejected fail-closed to catch NULL pointer dereferences.
4. **Information Disclosure Prevention**: All physical page frames allocated via `aspace_alloc` are zeroed prior to mapping into user address spaces.
5. **Memory Reclamation Invariant**: `vmm_destroy_user_pml4()` traverses only user PML4 entries (0..255) and frees all intermediate tables (PDPT, PD, PT) and user physical frames back to PMM, leaving kernel tables intact and avoiding both memory leaks and double-frees.

---

## 5. Next Steps

- With Phase P04 complete, the address space model is ready to support **Phase P05: Process Lifecycle Model** (process creation, PCB / `process_t`, PID allocation, parent/child relationships, association of threads with address spaces, and clean process termination).
