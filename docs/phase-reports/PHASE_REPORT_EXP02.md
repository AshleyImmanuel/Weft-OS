# Phase Report: Phase EXP02 - Page Replacement Policy Framework and Baseline Evaluator

## 1. Executive Summary

Phase EXP02 implements the core evaluation and policy framework for **Research A** (Approximating optimal page replacement), establishing the baseline algorithms and offline theoretical comparison against Belady's Optimal (OPT) algorithm:
1. **Replacement Interface Contract**: Defined `page_frame_desc_t`, `page_replacement_stats_t`, and the unified operations interface in `kernel/include/zefite/mm/replacement.h`.
2. **First-In, First-Out (FIFO) Baseline**: Implemented queue-based page frame eviction in `kernel/core/replacement.c`. Evicts the oldest loaded frame when capacity is reached.
3. **True Least-Recently-Used (LRU) Baseline**: Implemented recency-ordered list tracking with bounded capacity in `kernel/core/replacement.c`. Reorders hits to the most-recently-used slot (MRU) and evicts the tail entry (LRU) on page fault.
4. **CLOCK (Second-Chance) Algorithm**: Implemented a circular buffer with a sweeping clock hand inspecting the Accessed hardware flag. Gives pages a second chance by clearing the flag; evicts the first unreferenced frame encountered.
5. **Belady's Optimal (OPT) Offline Evaluator**: Implemented `opt_evaluate_trace` in `kernel/core/replacement.c`. Given a reference trace, evicts the frame whose next reference occurs furthest in the future (or never). Confined strictly to offline comparative evaluation.
6. **Automated Comparative Unit Test Suite**: Implemented `tests/unit/test_replacement.c` (registered as CTest Target #42: `unit_tests_replacement`). Verified textbook trace benchmarks:
   - Reference trace (20 refs, 3 frames): OPT (9 faults, 11 hits), LRU (12 faults, 8 hits), CLOCK (14 faults, 6 hits), FIFO (15 faults, 5 hits).
7. **Verification**: 100% pass rate across all 42 CTest targets (2.56s). Regenerated the 32 MiB VM disk image (`zefite_disk.img`).

---

## 2. Implemented Capabilities and Deliverables

### 2.1 Interface Contract (`kernel/include/zefite/mm/replacement.h`)
- `page_frame_desc_t`: Holds `virt_addr`, `phys_frame`, `flags`, `accessed`, and `dirty` state per frame.
- `page_replacement_stats_t`: Records `total_references`, `hits`, `faults`, and `evictions`.
- State descriptors with spinlock serialization:
  - `fifo_state_t` (head, tail, bounded array).
  - `lru_state_t` (MRU-at-0 array, bounded capacity).
  - `clock_state_t` (circular array, sweeping hand pointer).
- Evaluator contract:
  - `opt_evaluate_trace(const uint64_t *trace, size_t trace_len, size_t capacity, page_replacement_stats_t *out_stats)`

### 2.2 Policy Implementations (`kernel/core/replacement.c`)
- **FIFO**:
  - `fifo_policy_init(state, capacity)`: Validates capacity <= `REPLACEMENT_MAX_CAPACITY`.
  - `fifo_policy_reference(state, virt_addr, is_write, out_evicted)`: Scans for hit; on fault with full capacity, evicts `entries[head]` and advances `head`.
- **True LRU**:
  - `lru_policy_init(state, capacity)`: Initializes bounded recency list.
  - `lru_policy_reference(state, virt_addr, is_write, out_evicted)`: On hit, shifts preceding elements and moves hit entry to index 0. On full fault, evicts `entries[capacity - 1]`.
- **CLOCK / Second-Chance**:
  - `clock_policy_init(state, capacity)`: Sets up circular buffer and hand at index 0.
  - `clock_policy_reference(state, virt_addr, is_write, out_evicted)`: On hit, sets `accessed = 1`. On full fault, rotates hand: if `accessed == 1`, clears to 0; if `accessed == 0`, selects victim, replaces entry, and advances hand.
- **Belady's OPT**:
  - Given complete trace sequence, looks ahead to calculate future distance for each active frame. Selects frame with maximum distance (or $\infty$ if not reused).

---

## 3. Verification and Evidence

### 3.1 Unit Test Suite (`tests/unit/test_replacement.c`)
Registered CTest target `unit_tests_replacement` (Test #42) covering 6 test domains:
1. `test_fifo_basic_and_eviction`: Validates cold loads, FIFO hit tracking, sequential eviction of oldest entries, and reset.
2. `test_lru_recency_reordering`: Validates MRU promotion on hits, preserving older entries, and correct LRU victim selection.
3. `test_clock_second_chance`: Tests second-chance bit preservation, hand sweep, and eviction of first unreferenced page.
4. `test_belady_opt_classic_trace`: Evaluates the classic 20-reference textbook trace (`7, 0, 1, 2, 0, 3, 0, 4, 2, 3, 0, 3, 2, 1, 2, 0, 1, 7, 0, 1`) with capacity 3. Verifies exactly 9 faults and 11 hits.
5. `test_comparative_policy_evaluation`: Runs the 20-reference trace across all 4 policies simultaneously and validates theoretical invariant:
   $$\text{Faults}(\text{OPT}) \le \text{Faults}(\text{LRU}) \le \text{Faults}(\text{CLOCK}) \le \text{Faults}(\text{FIFO})$$
6. `test_edge_cases_and_boundaries`: Tests capacity 1, repeated identical references, capacity larger than trace, and null/out-of-range parameters.

### 3.2 Benchmark Output
```
Starting Zefite OS Unit Tests: Page Replacement Policies & OPT Evaluator...
[PASS] test_fifo_basic_and_eviction
[PASS] test_lru_recency_reordering
[PASS] test_clock_second_chance
[PASS] test_belady_opt_classic_trace (Faults: 9, Hits: 11)
[COMPARISON] Trace: 20 refs, Capacity: 3 frames
  OPT Faults:   9 (Hits: 11)
  FIFO Faults:  15 (Hits: 5)
  LRU Faults:   12 (Hits: 8)
  CLOCK Faults: 14 (Hits: 6)
[PASS] test_comparative_policy_evaluation
[PASS] test_edge_cases_and_boundaries
All Unit Tests Passed Successfully!
```

### 3.3 Automated Regression Results
- Command: `ctest --test-dir build --output-on-failure`
- Output: `100% tests passed out of 42. Total Test time (real) = 2.56 sec`

### 3.4 Disk Image Regeneration
- Command: `powershell -ExecutionPolicy Bypass -File scripts/build_image.ps1`
- Output:
  ```
  Loaded kernel binary: build/zefite_kernel.bin (1655160 bytes)
  Disk Image:     build/zefite_disk.img (33554432 bytes, exact 32 MiB)
  Image SHA-256:  38606bc02af4e9bb8d6b4328d3864683cd103e49ed6cacd25d84ad1ba1d23846
  Kernel SHA-256: 40421d637930d3a04fabb646a57a5ac26b666f6654067e23a5932d0d74e201a6
  ```

---

## 4. Architectural Invariants and Safety Analysis

| Component | Static Bound / Invariant | Safety Mechanism |
| :--- | :--- | :--- |
| Table Allocation | Fixed array (`REPLACEMENT_MAX_CAPACITY = 256`) | Static compile-time allocation; zero heap dependency |
| Thread Safety | Re-entrant policy state access | `spinlock_t` with `spinlock_irqsave` / `spinlock_irqrestore` |
| Future Knowledge Isolation | Strictly confined to offline evaluator | Online policies (`fifo`, `lru`, `clock`) receive only past/current addresses |
| Address Alignment | Page-aligned virtual addresses | Masked with `~(4095ULL)` before lookup and storage |

---

## 5. Phase Boundary Status

Phase EXP02 is complete. In accordance with project rules (`AGENTS.md`), work stops at this phase boundary.

**Proposed Next Step (Phase EXP03: Historical Resource-Pressure Ring Buffer & Workload Phase Detection)**:
1. Target **Research B** (Historical resource-pressure detection):
   - Implement `kernel/include/zefite/mm/pressure.h` and `kernel/core/pressure.c`.
   - Maintain a bounded time-series ring buffer (e.g., 64 historical windows) sampled on timer ticks (100 Hz).
   - Track allocation velocity ($d(\text{free\_frames})/dt$), fault frequency, and scheduler queue depth over sliding intervals.
   - Formulate lightweight, interpretable rules (trend detection, threshold crossing) to forecast upcoming memory pressure.
2. Add dedicated unit tests in `tests/unit/test_pressure.c` registered in CTest.
