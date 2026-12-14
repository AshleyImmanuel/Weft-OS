# ADR-0030: Adaptive Demand Paging and PRMS Eviction Integration

## Status
Accepted

## Context
Standard virtual memory architectures (such as pure LRU, FIFO, or unweighted CLOCK) suffer from severe theoretical performance degradation when memory access streams diverge from strict temporal locality:
1. **Belady's Loop Anomaly and Cyclic Thrashing**: When an application scans an array or loop of $N$ pages repeatedly with an allocated physical capacity $C < N$, pure LRU evicts the page that will be referenced earliest in the next cycle, resulting in a 0% cache hit rate. In contrast, MRU (Most Recently Used) replacement retains $C - 1$ pages across cycles, yielding a hit rate of $(C - 1) / N$.
2. **Buffer Cache / Sequential Scan Pollution**: Large streaming memory scans (e.g. file copying, bulk sequential memory copies) wipe out the active working set under standard LRU, evicting frequently-used hot pages for transient pages referenced only once.
3. **Working Set Phase Transitions**: During phase transitions (e.g. task initiation or algorithmic shifts), fault rates spike abruptly. Classical fixed-capacity pools cause page thrashing unless the allocation dynamically expands based on renewal process models (Chu & Opderbeck, 1976).

Phase EXP07 established the mathematical classification and pattern detection engine (PRMS). In Phase EXP08, PRMS must be integrated directly into the kernel's demand paging flow, page fault dispatcher (`fault.c`), virtual memory subsystem (`vmm.c`), and replacement policies (`replacement.c`).

## Decision

1. **Dispatcher-Level Pattern Observability (`fault.c`)**:
   - `page_fault_dispatch()` passes fault events to PRMS to evaluate access patterns and updates telemetry counters (`prms_bypassed_lru`, `prms_mru_defended`, `prms_prefetch_hints`, `prms_working_set_expansions`, `prms_lir_retained`).
   - A runtime switch `page_fault_enable_prms(bool enable)` permits benchmark comparisons against unclassified baseline fault processing.

2. **Adaptive Replacement Policy Engine (`replacement.h`, `replacement.c`)**:
   - Implement `adaptive_policy_t` conforming to `page_replacement_ops_t`.
   - On eviction:
     - Under `MEM_PATTERN_CYCLIC` (`ACTION_MRU_DEFENSE`): Evict the newest/MRU frame to preserve the resident $(C - 1)$ working set pages.
     - Under `MEM_PATTERN_SEQUENTIAL` (`ACTION_BYPASS_LRU`): Evict the newly referenced streaming page immediately, isolating the scan from resident hot pages.
     - Under `MEM_PATTERN_LOCALIZED` (`ACTION_RETAIN_LIR`): Evict pages with the longest inter-reference interval, protecting low inter-reference recency (LIR) pages.
     - Under `MEM_PATTERN_UNKNOWN` / `MEM_PATTERN_RANDOM`: Fall back to second-chance CLOCK / LRU.

3. **Transactional Demand Paging, Zeroing, Pinning, and Backing (`vmm.c`)**:
   - `vmm_demand_page_adaptive(pml4, fault_addr, flags, adaptive_state, out_evicted_addr)`:
     - Verifies hardware `pml4` residency (`vmm_virt_to_phys`) independently of policy state so stale policy hits never return `VMM_OK` without a real present mapping or increment `hits`.
     - Zero-fills every freshly allocated physical frame before mapping; if `backing.read_page` is registered, restores persisted contents (treating `PAGE_BACKING_NOT_FOUND` as fresh anonymous zero memory).
     - Performs allocation, backing restore, and `vmm_map_page` before committing policy mutations or unmapping any victim, so OOM or mapping failure leaves resident data and policy accounting unchanged.
     - Enforces resident pinning (`REPLACEMENT_ENTRY_PINNED` / `VMM_ERR_BUSY`) and victim preservation: dirty or non-zero victims require `backing.write_page` (`VMM_ERR_NO_BACKING` if absent; `VMM_ERR_IO` with full mapping rollback on write failure).
     - `page_fault_dispatch()` remains telemetry/custom-handler based in production until user-fault policy integration is explicitly wired and authorized.

4. **Zero Float / Pure Freestanding Compliance**:
   - All heuristics, fixed-point confidence weights, and statistics strictly use 64-bit integer arithmetic.
   - Synchronized with `spinlock_irqsave` / `spinlock_irqrestore`.

## Consequences
- Prevents cache pollution during bulk operations and sequential scans.
- Mitigates cyclic loop thrashing by dynamically selecting MRU eviction.
- Zero dynamic allocations; all replacement pools bounded by static capacities (`REPLACEMENT_MAX_CAPACITY`).
- Retains 100% backward compatibility with basic FIFO, LRU, and CLOCK policies.
