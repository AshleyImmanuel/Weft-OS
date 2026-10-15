# ADR-0008: Service Supervisor and Lifecycle Management

- Status: ACCEPTED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P10

## Context and Problem Statement

In Zefite OS's microkernel and hybrid subsystem architecture, essential operating system functions (such as virtual file systems, device managers, network daemons, and session coordinators) execute as discrete, isolated services. In a production environment, services may terminate due to transient hardware faults, unhandled user exceptions, or process crashes. 

Without active lifecycle supervision, a crashed system service leaves the OS in an inoperable state. Conversely, an uncontrolled automatic restart loop (restart thrashing or flapping) rapidly exhausts CPU cycles, floods kernel logs, and cascades failures across dependent subsystems.

Zefite OS requires a dedicated Service Supervisor subsystem that:
1. Manages service registration, startup, graceful stopping, and restart operations.
2. Applies declarative restart policies (`RESTART_NEVER`, `RESTART_ON_FAILURE`, `RESTART_ALWAYS`).
3. Enforces bounded restart loop prevention (flapping detection) using a sliding time window and retry counter.
4. Automatically provisions a bidirectional IPC control channel between the supervisor and the managed service.
5. Integrates deterministically with process termination hooks (`process_exit`).

## Decision Drivers

- **Bounded Flapping Prevention**: Must detect repeated rapid failures within a sliding window and transition the service to a permanent `FAILED` state rather than consuming infinite CPU resources.
- **Fail-Closed Security & Isolation**: Services execute in their own isolated address spaces and capability domains; supervisor controls are protected by capabilities (`CAP_RIGHT_MANAGE`).
- **Deterministic State Machine**: Explicit states (`STOPPED`, `STARTING`, `RUNNING`, `STOPPING`, `CRASHED`, `FAILED`) with atomic transitions under spinlock protection.
- **IPC Control Channel Integration**: Automatic generation of bidirectional IPC channels for heartbeat monitoring and supervisor RPC dispatch.
- **Zero Memory Leaks & Fixed Size**: Bounded service table (`SERVICE_MAX_COUNT = 32`) with zero unbounded heap allocations.

## Considered Alternatives

1. **Alternative 1: Unconditional Infinite Restart (Naive Supervisor)**:
   - Restarts any dead service immediately without rate limiting or retry budgets.
   - *Drawback*: A service with a deterministic crash (e.g. invalid configuration or missing hardware) causes an unrecoverable CPU-bound restart storm.

2. **Alternative 2: User-Space-Only Init Daemon (UNIX init / systemd style)**:
   - Relies purely on a user-space PID 1 process waiting on `waitpid()`.
   - *Drawback*: Cannot manage early bootstrap services, requires user-space runtime before storage or rootfs is available, and introduces high scheduling latency on critical service recovery.

3. **Alternative 3: Kernel-Integrated Service Supervisor with Sliding-Window Flapping Detection (Chosen)**:
   - Kernel-level service supervisor core capable of supervising both bootstrap services and user-space daemons.
   - Configurable per-service restart policies, retry thresholds, and time windows.
   - Integrated with `process_exit()` callback for zero-latency crash detection.
   - Exposes clean syscall/IPC control interface to user-space management utilities.

## Decision Outcome

Adopt **Alternative 3: Kernel-Integrated Service Supervisor with Sliding-Window Flapping Detection (`service.c`, `service.h`)**.

### 1. Finite State Machine (FSM)

```text
                  +-----------------------------------+
                  |                                   | (Manual restart / reset)
                  v                                   |
           +--------------+   service_start()   +--------------+
           |   STOPPED    | ------------------> |   STARTING   |
           +--------------+                     +--------------+
                  ^                                    |
                  | service_stop()                     v
                  |                             +--------------+
                  +---------------------------- |   RUNNING    |
                  |                             +--------------+
                  |                                    | (Unexpected exit)
                  |                                    v
                  |       policy = ALWAYS /     +--------------+
                  |       ON_FAILURE (under     |   CRASHED    |
                  |       retry limit)          +--------------+
                  |                                    |
                  |                                    | (Exceeded max_restarts
                  |                                    |  within window)
                  |                                    v
                  |                             +--------------+
                  +---------------------------- |    FAILED    |
                                                +--------------+
```

### 2. Flapping Detection and Loop Prevention Algorithm

Let $T_{\text{now}}$ be the current system time in milliseconds (`timer_get_uptime_ms()`).
Each service maintains:
- `window_start_ms`: Start timestamp of the current crash evaluation epoch.
- `restart_count`: Number of crash restarts recorded within the current window.
- `max_restarts`: Maximum permitted restarts (default: 3).
- `restart_window_ms`: Evaluation time window (default: 5000 ms).

Upon service process exit:
1. If $T_{\text{now}} - \text{window\_start\_ms} > \text{restart\_window\_ms}$:
   - Reset $\text{restart\_count} \leftarrow 0$.
   - Set $\text{window\_start\_ms} \leftarrow T_{\text{now}}$.
2. Increment $\text{restart\_count} \leftarrow \text{restart\_count} + 1$.
3. Increment $\text{total\_restarts} \leftarrow \text{total\_restarts} + 1$.
4. Record $\text{last\_exit\_ms} \leftarrow T_{\text{now}}$ and $\text{last\_exit\_code}$.
5. If $\text{restart\_count} > \text{max\_restarts}$:
   - Transition state to `SERVICE_STATE_FAILED`.
   - Set `is_flapping = true`.
   - Inhibit all automatic restart attempts.
6. Else:
   - Transition state to `SERVICE_STATE_CRASHED`.
   - Schedule or execute automatic restart, transitioning to `SERVICE_STATE_STARTING` -> `SERVICE_STATE_RUNNING`.

### 3. IPC Control Handover

When a service is started:
1. The supervisor allocates a connected bidirectional IPC channel pair (`channel_create_pair()`).
2. The server-side endpoint is registered as a capability handle in the new process's handle table (`HANDLE_SERVICE_CONTROL = 3`).
3. The supervisor stores the client-side endpoint in the service descriptor (`supervisor_channel`).
4. Communication for status queries, heartbeats, and configuration updates is routed through this private channel.
