# Phase Report: Phase EXP01 - Hardware Page Telemetry and Recoverable Page Fault Dispatcher

## 1. Executive Summary

Phase EXP01 implements the first research mechanism of Zefite OS Experimental, targeting the foundational infrastructure required for **Research A** (Approximating optimal page replacement) and **Research B** (Historical resource-pressure detection):
1. **Recoverable Page Fault Dispatcher**: Implemented `kernel/include/zefite/mm/fault.h` and `kernel/core/fault.c`, providing thread-safe page fault handler registration, dispatching, and telemetry statistics.
2. **CPU Exception Dispatch Hook**: Refactored `kernel/arch/x86_64/exceptions.c` to route vector 14 (`#PF`) through `page_fault_dispatch` before defaulting to `kpanic_with_frame`. Recoverable faults return `PAGE_FAULT_HANDLED` (0), allowing `isr_common_stub` to restore CPU context and issue `iretq` to transparently resume execution.
3. **Hardware Page Telemetry**: Extended `kernel/include/zefite/mm/vmm.h` and `kernel/core/vmm.c` with thread-safe functions to query and clear x86-64 PTE hardware flags:
   - `vmm_get_page_flags`: Retrieves active flags on mapped 4 KiB and 2 MiB huge pages.
   - `vmm_is_page_accessed` / `vmm_clear_page_accessed`: Inspects and resets hardware Accessed bit (bit 5) with single-page TLB invalidation (`invlpg`).
   - `vmm_is_page_dirty` / `vmm_clear_page_dirty`: Inspects and resets hardware Dirty bit (bit 6) with TLB invalidation.
   - `vmm_set_page_flags_bits`: Atomic flag bit manipulation helper.
4. **Automated Unit Test Suite**: Implemented `tests/unit/test_page_fault.c` covering registration, unhandled faults, handled faults, telemetry bit manipulation, demand paging simulation, and boundary/error conditions.
5. **Verification**: 100% test pass rate across all 41 CTest targets (4.41s total runtime). Regenerated the 32 MiB VM disk image (`zefite_disk.img`).

---

## 2. Implemented Capabilities and Deliverables

### 2.1 Fault Subsystem Contract (`kernel/include/zefite/mm/fault.h`)
- Defined hardware page fault error code bits:
  - `PF_ERR_PRESENT` (1 << 0): 0 = non-present page, 1 = protection violation.
  - `PF_ERR_WRITE` (1 << 1): 0 = read, 1 = write.
  - `PF_ERR_USER` (1 << 2): 0 = kernel mode (CPL 0), 1 = user mode (CPL 3).
  - `PF_ERR_RESERVED` (1 << 3): Reserved bit violation.
  - `PF_ERR_INSTRUCTION` (1 << 4): Instruction fetch / execute-disable violation.
- Defined handler return status constants:
  - `PAGE_FAULT_HANDLED` (0): Fault was resolved; resume execution.
  - `PAGE_FAULT_UNHANDLED` (-1): Unresolvable fault; escalate to kernel panic.
- Defined `struct page_fault_stats` for runtime telemetry:
  - Tracks `total_faults`, `handled_faults`, `unhandled_faults`, `read_faults`, `write_faults`, `user_faults`, `kernel_faults`.
- Declared registration and dispatch APIs:
  - `page_fault_register_handler(page_fault_handler_t handler)`
  - `page_fault_unregister_handler(void)`
  - `page_fault_get_handler(void)`
  - `page_fault_dispatch(uint64_t fault_addr, uint64_t err_code, struct interrupt_frame *frame)`
  - `page_fault_get_stats(struct page_fault_stats *out_stats)`
  - `page_fault_reset_stats(void)`

### 2.2 Fault Dispatcher Core (`kernel/core/fault.c`)
- Thread-safe handler registry protected by `spinlock_t fault_lock` with interrupt preservation (`spinlock_irqsave` / `spinlock_irqrestore`).
- Atomic statistics recording on every dispatched fault.
- Safe delegation to registered callback with immediate return upon resolution.

### 2.3 Exception Handler Refactoring (`kernel/arch/x86_64/exceptions.c`)
- Vector 14 intercepts CR2 via `read_cr2()` and queries `page_fault_dispatch`.
- Returns immediately if handled, allowing the CPU to resume instruction execution without tearing down thread context.

### 2.4 VMM Hardware Page Telemetry (`kernel/core/vmm.c`, `kernel/include/zefite/mm/vmm.h`)
- Implemented `vmm_get_pte_unlocked` to walk PML4 -> PDPT -> PD -> PT and resolve the raw `page_table_entry_t *` for any mapped canonical virtual address.
- `vmm_get_page_flags`: Returns active flags for mapped pages.
- `vmm_is_page_accessed` & `vmm_clear_page_accessed`: Enables second-chance / CLOCK page replacement algorithms to observe whether a page has been read or written since last scan.
- `vmm_is_page_dirty` & `vmm_clear_page_dirty`: Enables page out/eviction routines to determine if a page frame requires writeback.
- `vmm_set_page_flags_bits`: Modifies flag bits while preserving frame address and present bit.

---

## 3. Verification and Evidence

### 3.1 Unit Test Suite (`tests/unit/test_page_fault.c`)
Added CTest target `unit_tests_page_fault` (Test #41) covering 6 test domains:
1. `test_fault_registration_and_query`: Tests null rejection, valid registration, handler replacement, and unregistration.
2. `test_fault_dispatch_unhandled_and_stats`: Tests unhandled return path, stats accounting (read/write, user/kernel), and statistics reset.
3. `test_fault_dispatch_handled`: Tests selective handling and verification of `handled_faults` metric.
4. `test_pte_accessed_and_dirty_telemetry`: Maps page, validates clean initial state, sets accessed bit, tests query and clear, sets dirty bit, tests query and clear.
5. `test_demand_paging_simulation`: Simulates demand allocation where handler intercepts an unmapped fault, allocates physical frame via PMM, maps page into address space, and returns handled status.
6. `test_boundary_error_handling`: Validates null PML4, non-canonical virtual addresses, unmapped pages, and null output parameters.

### 3.2 Automated Test Execution
- Command: `ctest --test-dir build --output-on-failure`
- Output Summary:
  ```
  Test project C:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/build
        Start  1: unit_tests_kstring ..................   Passed    0.02 sec
        ...
        Start 40: unit_tests_netdev ...................   Passed    0.01 sec
        Start 41: unit_tests_page_fault ...............   Passed    0.10 sec

  100% tests passed out of 41
  Total Test time (real) = 4.41 sec
  ```

### 3.3 Disk Image Regeneration
- Command: `powershell -ExecutionPolicy Bypass -File scripts/build_image.ps1`
- Output:
  ```
  Loaded kernel binary: build/zefite_kernel.bin (1651056 bytes)
  Disk Image:     build/zefite_disk.img (33554432 bytes, exact 32 MiB)
  Image SHA-256:  1b2b77ce2efc094137f830cc4ec0a086a661502e25cb93fbbb1716a9d8a15629
  Kernel SHA-256: 685f0a43759961c8cd3b0302b8f7f58ac1550bd7a4af50ea3183d0056feced5f
  ```

---

## 4. Architectural Invariants and Safety Analysis

| Component | Static Bound / Invariant | Safety Mechanism |
| :--- | :--- | :--- |
| Handler Registration | Single active handler pointer | Serialized with `spinlock_t` and `spinlock_irqsave` |
| Fault Statistics | Bounded 64-bit integer counters | Updated atomically under spinlock |
| Address Canonicality | x86-64 canonical bit 47 extension | Checked via `vmm_is_canonical` before traversing page tables |
| Hardware TLB Consistency | Translation cache coherence | Calls `vmm_invlpg(virt_addr)` upon clearing Accessed/Dirty bits |
| Unhandled Fault Fallback | Never hang or silently ignore fault | Falls through to `kpanic_with_frame` when unhandled |

---

## 5. Phase Boundary Status

Phase EXP01 is complete. In accordance with project rules (`AGENTS.md`), work stops at this phase boundary.

**Proposed Next Step (Phase EXP02: Page Replacement Policy Framework and Baseline Evaluator)**:
1. Define the formal page replacement policy interface `page_replacement_policy_t` in `kernel/include/zefite/mm/replacement.h` (`init`, `access`, `evict`, `reset`).
2. Implement standard baselines:
   - **FIFO** (First-In, First-Out queue of active page frames).
   - **True LRU** (Doubly linked list of page references).
   - **CLOCK / Second-Chance** (Circular scan checking PTE Accessed bit).
3. Implement an offline evaluation harness in `tests/unit/test_replacement.c` to run identical reference traces against FIFO, LRU, CLOCK, and Belady's Optimal (OPT) algorithm.
