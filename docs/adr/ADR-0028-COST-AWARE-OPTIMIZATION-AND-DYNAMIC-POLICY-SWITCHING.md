# ADR-0028: Cost-Aware Optimization and Dynamic Policy Switching

- Status: PROPOSED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: EXP06

## Context and Problem Statement

Operating systems execute background optimization passes across various subsystems:
1. Physical page frame compaction and zone defragmentation.
2. Buffer cache dirty block writeback coalescing and slab shrinking.
3. Speculative user page prefetching and dynamic readahead.
4. Multicore scheduler thread queue load balancing.

Traditional kernel implementations suffer from two critical architectural deficiencies:
- **Heuristic Cost Blindness (Research E)**: Optimization passes are triggered by static binary conditions (e.g., `free_frames < threshold`), completely ignoring the computational cost (CPU cycles, memory bus bandwidth, lock stall latency). When optimization cost exceeds the actual resource gain, the system experiences self-induced thrashing.
- **Static Inflexible Policy Binding (Research F)**: Optimization policies are hardcoded at compile time or locked at boot. Experimental, aggressive policies cannot be tested safely in production workloads because an unexpected performance regression or pathology requires a complete kernel reboot or risks system deadlock.

This ADR addresses **Research Questions E & F**:
- *"Can a cost-benefit decision gate prevent optimization passes from degrading overall throughput?"*
- *"Can experimental operating system policies be dynamically switched at runtime with automatic safety rollback?"*

## Decision Drivers

- **Expected-Value Decision Gates**: Every optimization pass must evaluate $\text{Expected Gain} \ge \text{Cost Threshold} + \text{Safety Margin}$ prior to executing expensive work.
- **Adaptive Cost Modeling**: The cost threshold must adapt dynamically based on historical measured latency (Exponentially Weighted Moving Average, EWMA) rather than hardcoded magic cycle counts.
- **Zero-Downtime Dynamic Policy Switching**: Policies must support runtime activation and deactivation transitions without interrupting running threads.
- **Automated Anomaly Detection and Rollback**: If an experimental policy breaches its declared safety envelope (e.g., consecutive zero-gain passes or excessive execution latency), the engine must automatically restore the conservative baseline policy without operator intervention.
- **Bounded Footprint**: Zero dynamic memory allocations (`kmalloc`) during policy execution or switching.

## Decision Options

- **Option 1: Static Heuristic Triggers with Manual Rollback**: Keep hardcoded thresholds and rely on administrative userspace tools or reboots to disable faulty policies.
- **Option 2: Continuous Background Profiler Thread**: Run an asynchronous daemon thread that samples system counters and reconfigures sysctl knobs periodically.
- **Option 3: In-Kernel Cost-Benefit Decision Gate with Automated Fallback Engine (Adopted)**: An integrated, thread-safe policy coordinator that maintains running EWMA pass costs, evaluates pre-pass expected-gain gates, and enforces automatic rollback to a designated baseline policy upon constraint violations.

## Decision Outcome

Adopt **Option 3: In-Kernel Cost-Benefit Decision Gate with Automated Fallback Engine**.

### 1. Two-Tier Policy Model
Policies are classified into two structural tiers:
- `POLICY_TIER_BASELINE`: Conservative, well-characterized algorithm (e.g., classical FIFO/CLOCK page replacement, standard on-demand writeback). One baseline policy is designated as the fallback anchor (`baseline_policy_id`).
- `POLICY_TIER_EXPERIMENTAL`: Speculative, high-throughput heuristic algorithm (e.g., predictive prefetch, adaptive compaction).

### 2. Adaptive Cost Gate Algorithm
Prior to executing a compaction or rebalancing pass, the subsystem queries `policy_eval_cost_gate`:
$$\text{Cost Threshold} = \left(\text{EWMA\_Cost} \times \frac{\text{CostMultiplier}}{1000}\right) + \text{SafetyMargin}$$
- If $\text{Expected Gain} \ge \text{Cost Threshold}$, the gate returns `COST_GATE_PROCEED`.
- If $\text{Expected Gain} < \text{Cost Threshold}$, the pass is aborted immediately (`COST_GATE_REJECT`), preventing CPU thrashing.
- Post-pass actual metrics update the running EWMA: $\text{EWMA}_{t} = \frac{7}{8}\text{EWMA}_{t-1} + \frac{1}{8}\text{MeasuredCost}_{t}$.

### 3. Automatic Anomaly Rollback
Each experimental policy registers a `policy_constraints_t` envelope:
- `max_consecutive_failures`: Maximum consecutive passes yielding 0 gain before escalation (default: 3).
- `max_latency_cycles`: Maximum allowable execution time for a single pass.
When a pass violates any constraint:
1. The engine marks the experimental policy as `POLICY_STATE_ROLLED_BACK`.
2. The engine restores the designated `baseline_policy_id` as active.
3. Callbacks (`deactivate_cb` on faulty policy, `activate_cb` on baseline) execute outside global spinlocks.
4. Future attempts to activate the rolled-back policy are rejected until explicitly cleared.

## Consequences

### Positive
- Subsystems completely avoid executing expensive reorganization passes when expected gains are marginal.
- Enables safe field evaluation of aggressive experimental kernel algorithms with zero risk of unrecoverable degradation.
- Real-time cost modeling automatically accommodates CPU clock variations and hypervisor virtualization jitter.

### Negative / Trade-Offs
- Subsystems must formulate reasonable estimates of expected gain before triggering optimization passes.
- Maintaining EWMA metrics incurs minor arithmetic book-keeping overhead per pass (~15 instructions).
