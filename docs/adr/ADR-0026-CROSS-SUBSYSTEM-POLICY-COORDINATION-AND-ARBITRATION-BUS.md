# ADR-0026: Cross-Subsystem Policy Coordination and Arbitration Bus

- Status: PROPOSED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: EXP04

## Context and Problem Statement

In Zefite OS, multiple kernel subsystems consume and cache memory frames independently:
1. Virtual Memory Manager (`vmm.c` / `replacement.c`): Manages active and inactive physical pages for user address spaces.
2. Block Buffer Cache (`bcache.c`): Caches block device sectors to accelerate ext2 filesystem reads and coalesce writes.
3. Kernel Heap (`heap.c`): Dynamically manages kernel allocations and slab objects.
4. Thread Scheduler (`sched.c`): Manages runnable thread contexts and CPU timeslices.
5. Network Subsystem (`netdev.c`): Maintains bounded packet buffers and ring queues.

Under physical memory pressure, these independent subsystems make uncoordinated eviction and reclaim decisions. This lack of coordination introduces severe failure modes:
- **Oscillatory Thrashing**: Subsystem A evicts clean cached pages, forcing Subsystem B to evict dirty disk buffers, which then forces I/O writebacks and page re-reads, generating cascading contention.
- **Priority Inversion**: Low-priority or disposable caches (e.g., speculative clean read buffers) can starve essential kernel structures if reclaim does not account for replacement latency and domain protection priorities.
- **Lock Contention**: A monolithic global reclaim lock would serialize all thread allocations and disk I/O, degrading multicore throughput.

This ADR addresses **Research Question C**: *"Can a unified arbitration mechanism coordinate competing policies without centralized lock contention?"*

## Decision Drivers

- **Zero Monolithic Lock Contention**: Arbitration must never hold bus locks while invoking subsystem reclaim or notification callbacks.
- **Cost and Priority Sensitivity**: Reclaim ordering must evaluate both domain protection priority (e.g., disposable cache vs. core metadata) and eviction cost (I/O latency, dirty writeback penalty).
- **Anti-Thrashing Oscillation Detection**: The bus must monitor recent reclaim patterns to detect and dampen rapid alternating evictions between competing domains.
- **Bounded Footprint**: Zero dynamic allocations (`kmalloc`) at runtime; all registration tables and event circular buffers must be strictly static and bounded.
- **Deterministic Host-Side Testability**: The coordinator must be fully testable without requiring hardware interrupts or real disk drives.

## Decision Options

- **Option 1: Centralized Monolithic Memory Governor**: A single master governor thread periodically queries all subsystems and commands evictions under a global kernel lock.
- **Option 2: Decentralized Uncoordinated Pressure Watermarks**: Each subsystem independently samples the physical memory manager's free frame counter and executes local eviction when thresholds are breached.
- **Option 3: Event-Driven Priority/Cost Arbitration Bus with Dampening (Adopted)**: An asynchronous arbitration bus with registered domain descriptors, multi-criteria ranking ($Score = Priority \times 1000 + Cost$), lock-released callback invocations, circular event auditing, and cyclic oscillation dampening.

## Decision Outcome

Adopt **Option 3: Event-Driven Priority/Cost Arbitration Bus with Dampening**.

### 1. Domain Registration and Capability Contract
Participating subsystems register with `arbitration_bus_t` via `arbitration_register_domain`:
- Domain Classification: `POLICY_DOMAIN_MM_PAGE`, `POLICY_DOMAIN_FS_BCACHE`, `POLICY_DOMAIN_HEAP`, `POLICY_DOMAIN_SCHED`, `POLICY_DOMAIN_NET`.
- Protection Priority: `ARBITRATION_PRIO_LOW` (1), `ARBITRATION_PRIO_MEDIUM` (2), `ARBITRATION_PRIO_HIGH` (3), `ARBITRATION_PRIO_CRITICAL` (4).
- Cost Weight: Integer rating (1 to 1000) representing eviction overhead (e.g., clean RAM pages = 10, dirty block buffers = 300).
- Reclaim Callback: `size_t (*policy_reclaim_fn)(size_t requested_units, void *context)`.
- Event Notification Callback: `int (*policy_notify_fn)(arbitration_event_type_t event_type, void *event_data, void *context)`.

### 2. Lock-Released Callback Dispatch
To eliminate centralized lock contention:
1. The coordinator acquires `bus->lock` briefly to rank eligible domains, compute target quotas, and mark allocations.
2. The coordinator drops `bus->lock` *before* invoking `reclaim_cb` or `notify_cb`.
3. The coordinator re-acquires `bus->lock` to update yielded unit tallies, record the event, and evaluate oscillation status.

### 3. Multi-Criteria Ranking Algorithm
Eligible domains are ordered by composite eviction score:
$$\text{Score} = (\text{Priority} \times 1000) + \text{CostWeight}$$
Domains with the lowest score are contacted first. Domains with equal priority are ordered strictly by eviction cost, ensuring low-latency clean buffers are yielded prior to high-latency dirty blocks.

### 4. Cyclic Oscillation Dampening
The bus tracks the last 32 events in a circular ring buffer (`arbitration_event_t history[32]`).
When consecutive reclaims alternate between two specific domains ($A \leftrightarrow B$) for $\ge N$ cycles (default $N = 4$):
- An oscillation condition is flagged (`ARBITRATION_EVENT_OSCILLATION_DETECTED`).
- The higher-cost (or lower-priority) domain is temporarily masked in `dampened_mask` for 5 cycles.
- While dampened, subsequent reclaim requests skip the dampened domain, breaking the thrashing cycle.

## Consequences

### Positive
- Subsystems coordinate cooperative memory recovery while retaining local locking autonomy.
- Elimination of lock contention during long-running disk flushes or page writebacks.
- Prevents thrashing between file buffer cache and virtual memory pagers.
- Bounded memory footprint (2,816 bytes static footprint for `arbitration_bus_t`).

### Negative / Trade-Offs
- Subsystems must implement cooperative reclaim callbacks that yield partial quotas cleanly without blocking indefinitely.
- Dampened domains may temporarily hold reclaimable memory if alternative domains become exhausted.
