# ADR-0031: Online Belady's Optimal (OPT) Memory Package and Lookahead Engine

## Status
Accepted

## Context
In theoretical computer science, Laszlo Belady's 1966 MIN/OPT algorithm establishes the theoretical upper bound on paging efficiency: when an eviction is required, it evicts the page that will not be accessed for the longest period of time in the future. Because general-purpose operating systems do not possess clairvoyance of arbitrary future instruction streams, OPT has historically been relegated to offline trace benchmarks.

However, modern operating systems can realize online OPT in practice through two distinct architectural capabilities:
1. **Profile-Guided / Manifest-Driven Trace Execution (PGOE)**: For deterministic pipelines, machine learning inference loops, matrix computations, batch kernels, and pre-profiled binaries, the application's page reference sequence is known ahead of time. By embedding an access trace manifest alongside the binary, the OS can execute exact Belady MIN replacement online during runtime demand paging.
2. **Rolling Predictive Lookahead Horizon**: When a static trace is unavailable, the OS can extrapolate upcoming page references using the sliding-window stride and period models from PRMS to construct a rolling future lookahead horizon $\mathcal{H} = [t+1, \dots, t+W]$ and select the optimal victim over that horizon.

## Decision
1. **Package Architecture (`kernel/include/zefite/mm/opt_package.h`, `kernel/core/opt_package.c`)**:
   - Provide a self-contained, high-performance OS package: `opt_package`.
   - Maintain `opt_state_t` tracking resident frames (`entries`), registered execution trace pointer (`trace`, `trace_len`), active cursor (`current_step`), and speculative lookahead buffer (`lookahead_horizon`, `horizon_depth`).
2. **Online Eviction Mechanism**:
   - When a page fault requires eviction, `opt_policy_reference()` scans the future sequence from `current_step + 1` to `trace_len` (or within the rolling predictive lookahead horizon).
   - Computes $d(f) = \min \{ k > \text{current\_step} : \text{trace}[k] == f \}$ for every resident frame $f$.
   - Any frame with $d(f) = \infty$ (never accessed again) is selected immediately.
   - Otherwise, the frame with the maximum future distance $\arg\max_f d(f)$ is evicted.
3. **Demand Paging Integration (`vmm.c`)**:
   - Implement `vmm_demand_page_opt(pml4, fault_addr, flags, opt_state, out_evicted_addr)`:
     Connects the online OPT package directly into the x86-64 4-level paging hardware, executing synchronous TLB shootdown (`vmm_invlpg`) and physical frame recycling via PMM.
4. **Safety and Freestanding Discipline**:
   - Zero dynamic allocations in the critical path; all storage bounded by static constants (`OPT_MAX_CAPACITY`, `OPT_MAX_HORIZON`).
   - Thread safety enforced via spinlocks with interrupt disabling (`spinlock_irqsave`).

## Consequences
- Transforms Belady's theoretical benchmark into an active, runnable OS capability.
- Achieves the mathematical minimum fault count for profiled and deterministic tasks.
- Fully compatible with Zefite's demand paging and physical memory allocator.
