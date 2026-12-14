# ADR-0029: Pattern-Recognizing Memory Subsystem and Adaptive Access Classifier

- Status: PROPOSED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: EXP07

## Context and Problem Statement

Virtual memory subsystems in modern operating systems face diverse, non-stationary memory access patterns:
1. **Sequential Linear Scans**: Table scans, file copies, video streaming, and buffer initialization traverse contiguous virtual pages ($v_0, v_0+1, v_0+2, \dots$) exactly once.
2. **Strided Accesses**: Numerical matrix column traversals, multi-dimensional tensor indexing, and struct-of-arrays traversals jump by a fixed offset $S$ ($v_0, v_0+S, v_0+2S, \dots$).
3. **Cyclical Loops (Belady's Anomaly / Loop Thrashing)**: Tight iterative loops over a working set of size $K$ where $K > C$ (cache/physical frame capacity). Under Least Recently Used (LRU) replacement, every access produces a cache miss ($0\%$ hit rate), causing severe system thrashing.
4. **Localized Hot Sets**: High temporal and spatial locality where a compact set of pages is repeatedly referenced.
5. **Poisson / Uniform Random Accesses**: Hash table lookups, pointer chasing in graph databases, and uncoordinated random faults with near-zero short-term re-reference probability.

Conventional page replacement algorithms (such as global LRU or pure FIFO) are pattern-blind:
- A single sequential scan or loop over a large dataset evicts the entire active working set from physical memory (known as **scan pollution** or **cache washing**).
- Under cyclical loops, LRU evicts the exact page that will be referenced in the immediate future, achieving zero efficiency.

This ADR establishes the **Pattern-Recognizing Memory Subsystem (PRMS)** for Zefite OS, grounding virtual memory management in formal theoretical computer science principles rather than heuristic hacks.

## Theoretical Foundations

The subsystem synthesizes four established theoretical foundations:

1. **Denning's Working Set Theory (Peter J. Denning, 1968)**:
   The working set $W(t, \Delta)$ represents the set of distinct virtual pages referenced during the process-time window $[t - \Delta, t]$. The size $|W(t, \Delta)|$ dictates the minimum physical frame allocation required to avoid thrashing.
2. **Chu & Opderbeck's Page Fault Frequency (PFF, 1976)**:
   Inter-fault intervals $I_k = t_k - t_{k-1}$ are modeled as a renewal process. If $I_k > \tau$ (low fault frequency), the working set is stable or contracting; if $I_k \le \tau$, allocation must expand to capture working set growth or phase transitions.
3. **Jiang & Zhang's LIRS (ACM SIGMETRICS 2002)**:
   Distinguishes between **Recency** (time since last reference) and **Inter-Reference Recency (IRR)** (time between consecutive references). Pages with low IRR (LIR set) remain resident; pages with high IRR (HIR set) are treated as transient candidates, immunizing the system against scan pollution.
4. **Finite-State Stride & Recurrence Pattern Recognition**:
   A deterministic online sliding window classifier computes first-order differences $\Delta v_k = v_k - v_{k-1}$ and recurrence intervals $\tau = \min \{ \delta > 0 : v_k = v_{k-\delta} \}$ to detect linear strides and loop periods in real time.

## Decision Drivers

- **Theoretical Rigor**: Implement formal mathematical models from published literature, rejecting ad-hoc heuristics and arbitrary magic numbers.
- **Scan Resistance**: Guarantee that sequential scans do not evict localized hot pages.
- **Thrashing Mitigation**: Detect loop periods $K > C$ and automatically invert replacement to MRU or bypass mode, guaranteeing a non-zero hit rate $\frac{C-1}{K}$ instead of $0\%$.
- **Real-Time Bounded Complexity**: Online classification must execute in $O(1)$ amortized time with zero dynamic heap allocation (`kmalloc`), preserving hard real-time latency bounds.
- **Thread Safety**: Complete isolation with spinlock concurrency controls.

## Decision Options

- **Option 1: Static Dual-List LRU (Active/Inactive)**: Classical two-list LRU (similar to BSD/early Linux). Fails under strided loops or cyclical access with period $K > C$.
- **Option 2: Offline Trace Optimization**: Run Belady's OPT on recorded traces. Inapplicable to online kernel page fault handling because future references are unknowable.
- **Option 3: Online Pattern-Recognizing Memory Subsystem (PRMS) (Adopted)**: An integrated online classifier maintaining a bounded sliding reference window, calculating first-order stride consistency, recurrence period, and statistical inter-fault variance to dynamically steer replacement and prefetching.

## Decision Outcome

Adopt **Option 3: Online Pattern-Recognizing Memory Subsystem (PRMS)**.

### 1. Architectural Model

```
Virtual Memory Access / Page Fault
                |
                v
+-------------------------------------------------------+
|          PRMS Online Stream Classifier                |
|  - Circular Sliding Reference Window (N = 16)         |
|  - Stride Vector: Delta_k = V_k - V_{k-1}             |
|  - Recurrence Detector: Period K Detection            |
|  - Welford Online Variance Estimator (Mean, Var)       |
+-------------------------------------------------------+
                |
                v
+-------------------------------------------------------+
|             Pattern Recognition State                 |
|   [LOCALIZED | SEQUENTIAL | STRIDED | CYCLIC | RANDOM]|
+-------------------------------------------------------+
                |
                v
+-------------------------------------------------------+
|            Adaptive Replacement Advisor               |
|  - SEQUENTIAL: ACTION_BYPASS_LRU (Protect Working Set)|
|  - STRIDED:    ACTION_PREFETCH_STRIDE (Anticipate)    |
|  - CYCLIC:     ACTION_MRU_DEFENSE (Break 0% Thrash)   |
|  - LOCALIZED:  ACTION_RETAIN_LIR (Lock Core Working Set)
+-------------------------------------------------------+
```

### 2. Formal Pattern Classification Rules

Let the recent virtual page references be represented as sequence $V = (v_1, v_2, \dots, v_N)$ where $N$ is the sliding window size (default $N = 16$).

1. **Sequential Pattern (`MEM_PATTERN_SEQUENTIAL`)**:
   $$\forall i \in [2, N], \quad v_i - v_{i-1} = +1 \quad \text{or} \quad \forall i \in [2, N], \quad v_i - v_{i-1} = -1$$
   - Confidence threshold: At least 3 consecutive matches.
   - Recommended action: Bypass LRU promotion; mark page as transient (`HIR`).
2. **Strided Pattern (`MEM_PATTERN_STRIDED`)**:
   $$\exists S \in \mathbb{Z}, |S| > 1 \quad \text{s.t.} \quad \forall i \in [2, N], \quad v_i - v_{i-1} = S$$
   - Confidence threshold: At least 3 consecutive identical strides.
   - Recommended action: Prefetch page $v_N + S$.
3. **Cyclical Pattern (`MEM_PATTERN_CYCLIC`)**:
   $$\exists K \in [2, N/2] \quad \text{s.t.} \quad \forall i \in [K+1, N], \quad v_i = v_{i-K}$$
   - When loop period $K > \text{Allocated Capacity}$, classical LRU achieves $0\%$ hit rate.
   - Recommended action: Switch replacement policy to `MRU_DEFENSE`, preserving $C-1$ pages in cache and boosting hit rate to $\frac{C-1}{K}$.
4. **Localized Hot Set (`MEM_PATTERN_LOCALIZED`)**:
   $$\text{UniquePages}(V) \le \frac{N}{3} \quad \text{and} \quad \text{RecurrenceFrequency} \ge \text{Threshold}$$
   - Recommended action: Protect in Low Inter-Reference Recency (`LIR`) resident set.
5. **Random / Noise (`MEM_PATTERN_RANDOM`)**:
   - High unique page entropy without stride or recurrence.
   - Recommended action: Cold transient allocation without prefetch.

### 3. Statistical Phase-Transition Detection

Using Welford's algorithm for numerically stable online variance calculation:
$$M_k = M_{k-1} + \frac{x_k - M_{k-1}}{k}$$
$$S_k = S_{k-1} + (x_k - M_{k-1})(x_k - M_k)$$
$$\sigma^2_k = \frac{S_k}{k - 1}$$
When the inter-fault arrival time drops sharply:
$$\Delta t_k < M_k - 2\sigma_k$$
PRMS detects a **Phase Transition**, signaling that the working set has expanded or changed domain, triggering an adaptive working-set re-evaluation.

## Invariants and Safety Guarantees

1. **Static Memory Bound**: All internal tables, sliding windows, and statistical structures are statically sized ($N = 16$). Zero runtime `kmalloc` during fault evaluation.
2. **Deterministic Time Complexity**: Every reference update and pattern evaluation executes in $O(N)$ operations where $N \le 16$, guaranteeing $O(1)$ worst-case execution time ($< 1$ microsecond).
3. **Scan Immunity Guarantee**: A sequential scan of arbitrary size $M \gg C$ cannot evict more than 1 localized hot page.
4. **Concurrency Safety & Lock-Preserving Reset**: Protected by `spinlock_t` with IRQ preservation (`spinlock_irqsave`). Policy reset routines (`fifo_policy_reset`, `lru_policy_reset`, `clock_policy_reset`, `adaptive_policy_reset`, `pattern_tracker_reset`, `page_fault_telemetry_reset`) reset data fields under lock without reinitializing or clearing the held lock itself.
5. **Per-Address-Space Fault Telemetry & Real Clock Semantics**: Fault-dispatcher telemetry (`fault_telemetry_t` embedded in `aspace_t`) isolates fault counts and `pattern_tracker_t` state per address space (`page_fault_dispatch` routes to `aspace_get_current()`, with explicit `page_fault_dispatch_for` / `page_fault_get_aspace_stats` / `page_fault_get_aspace_tracker`). Fault samples represent observed page-fault events (`fault_event_samples`), not complete CPU memory-reference traces, and timestamps are sampled from `page_fault_set_clock_hook(timer_get_uptime_ms)` rather than synthetic increments.
