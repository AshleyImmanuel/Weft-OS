# Phase Report: Audit SC04 — Blocking/Wakeup Semantics, TID Wrap Handling

Phase ID: SC04 (owner items 92-93, 98-100, 103, 173)
Branch: `phase/e04-nt03-nt04-net-expiry`
Status: RESOLVED on the development branch

## Objective

Replace polling and yield-spin waiting with real blocking and wakeup
semantics, define thread-ID exhaustion behavior, and verify idle/no-ready
behavior, without expanding the scheduling policy (FIFO retained per the
ledger's proposed action).

## Changes

### New wait-queue primitive (`kernel/sched/waitq.c`, `kernel/include/zefite/sched/waitq.h`)

- Intrusive `wait_queue_t` with its own spinlock; members linked through
  new `thread_t` fields `wait_queue` (backpointer) and `wait_next`.
- `wait_queue_prepare_to_wait` marks the caller BLOCKED and links it. The
  caller must hold its condition lock (the lock guarding the predicate)
  across the check and the prepare, so a concurrent wake cannot slip
  between check and sleep. Lock order: condition lock, wait-queue lock,
  scheduler lock, timer lock.
- `wait_queue_dequeue_one` / `wait_queue_wake_one` / `wait_queue_wake_all`:
  dequeue under the queue lock; BLOCKED waiters are made READY and
  enqueued via `sched_wake_thread`; TERMINATED waiters are only unlinked —
  destruction stays with the owner subsystem's reclaim walk, so a foreign
  drain can never free a TCB still linked in a process list.
- `wait_queue_arm_timeout` / `wait_queue_disarm_timeout`: one-shot wake
  timer per thread (`thread_t.wait_timer`); the callback runs in tick
  context, takes only the queue and scheduler locks, and unlinks before
  waking, so a real wake and a timeout race safely (the loser finds the
  thread already unlinked).
- `wait_queue_cancel_prepare` and `wait_queue_unlink` for error paths and
  pre-destruction detachment.
- `sched_block_timed`: queue-less timed block used by `SYS_sleep`.
- `sched_can_block`: false on host-test builds (no stack switch exists)
  and in interrupt context; host callers keep their historical polling
  behavior. A host-only `sched_host_set_blocking_enabled` switch lets
  `unit_tests_waitq` exercise the state machine deterministically.

### Scheduler (`kernel/sched/sched.c`)

- `sched_wake_thread`, `sched_block_current`, `sched_can_block`,
  `sched_set_thread_blocked`, `sched_set_thread_running` added.
- `sched_yield` fix: when the dequeued candidate is the current thread
  (woken between prepare and yield), the thread re-enters RUNNING.
  Without this, a woken-but-not-yielded thread could strand outside the
  run queue and never be re-enqueued by the tick handler.
- `sched_reclaim_thread` detaches the thread from any wait queue before
  reclamation bookkeeping.

### Thread lifecycle (`kernel/sched/thread.c`)

- TID exhaustion: `thread_create` fails closed when the 32-bit TID
  counter wraps to the invalid TID, instead of wrapping onto live IDs.
- `thread_destroy` cancels a still-armed wake timer so a tick callback
  cannot touch a freed TCB.

### Process waits (`kernel/sched/process.c`, `kernel/include/zefite/sched/process.h`)

- `process_t` gained `children_wait`.
- `process_wait` (consume) blocks until a matching child is a zombie;
  `process_wait_peek` is unchanged (non-blocking, used by the service
  supervisor and the waitpid status path); new `process_wait_block`
  blocks without consuming.
- `process_exit` wakes the parent's wait queue under `parent->lock` after
  setting ZOMBIE. Because the waiter's scan-and-prepare also runs under
  `parent->lock`, a child exiting concurrently cannot be missed.
- Host builds keep the historical contract (`process_wait` returns 0 for
  live children) because the host scheduler cannot switch stacks.

### IPC channels (`kernel/syscall/channel.c`)

- `channel_recv` blocks on a per-direction wait queue (`wait_to_a` /
  `wait_to_b`) instead of yield-spinning; timeouts use the deadline wake
  and are re-checked against the live clock after each resume.
- The receive path holds one channel reference for the whole call
  (`channel_retain` / `channel_release_ref`), so a concurrent endpoint
  close cannot free the channel while a receiver inspects or sleeps on
  it. The body no longer dereferences the endpoint after entry, tolerating
  concurrent close of the receiver's own endpoint.
- `channel_endpoint_close` drains both wait queues under the channel
  lock: woken BLOCKED waiters drop their own reference on resume;
  TERMINATED waiters (killed while blocked) have their reference dropped
  by the drain. `channel_send` wakes one waiting receiver and drops the
  reference of any terminated waiter it dequeues, freeing the channel
  after unlock when the last reference goes.
- Receivers recheck their own endpoint's open state as well as the
  peer's, returning `-EPIPE` when either side closed.

### Syscalls (`kernel/syscall/syscall.c`)

- `sys_waitpid` keeps the UA01 peek-copy-consume order; when no zombie is
  available it blocks via `process_wait_block` and retries the peek.
- `sys_sleep` blocks with a deadline wake (`sched_block_timed`) instead
  of yield-spinning; the historical spin remains only for contexts that
  cannot block.

### Build and tests

- `kernel/sched/waitq.c` added to `ZEFITE_SCHED_SOURCES`, the kernel
  binary, full-core test bundle, and the sched/stress/integration targets
  that compile the scheduler directly.
- New `tests/unit/sched/test_waitq.c` + `unit_tests_waitq` target.
- `docs/architecture/SYSCALL_ABI.md`: `SYS_sleep` blocking note and the
  waitpid blocking retry documented (section 5.5).

## Evidence

- Build: clean, 0 warnings / 0 errors, gcc 16.2.0 MinGW UCRT, CMake+Ninja
  (`build/b02`), 7512-step build.
- Tests: `ctest --test-dir build/b02 -j4` — 140/140 pass (139 prior
  targets plus `unit_tests_waitq`). The waitq suite covers: queue init
  and empty-queue ops, prepare/link state, double-prepare rejection,
  cancel-restore, terminated-waiter skip, timer-driven deadline wake
  (driven via `timer_on_tick` at 1000 Hz), host non-blocking gate,
  timed-block parking, and woken-thread redispatch as RUNNING.
- Determinism: independent build dirs produce bit-identical images —
  kernel `A49DD33F`, EFI `49DF004E`; live USB image SHA-256
  `3F511B0826C0739705FFCFA920B98A4246152252403768A31E12B1F942304031`
  reproduced twice.
- QEMU: headless boot PASS (firmware handoff, read-only live root,
  `/etc/version` read, disk digest match) and VGA boot PASS (32-bpp
  framebuffer initialized). Serial log contains no scheduler errors.
- Issues found and fixed during verification: the initial `next == curr`
  fix dereferenced NULL when both were NULL (`SYS_yield` with no
  scheduler on host tests — caught by `unit_tests_syscall_abi`/`dispatch`
  segfaults, root-caused under gdb, guarded).

## Remaining limitations

- FIFO ready selection and the unused `thread_t.priority` field are
  unchanged by design; fairness/starvation measurement and policy
  expansion remain future work (owner items 92, 99).
- A hardware wake-latency measurement through a live Ring 3 waiter is
  NOT RUN; it depends on the TE01 residual (production Ring 3 round-trip
  probe). Host tests prove the mechanics, QEMU proves no boot regression.
- A channel waiter terminated while blocked whose peer endpoint is never
  closed leaks one channel reference (bounded to the channel and its
  queued entries; no use-after-free). All process-owned endpoints close
  at process destroy, so the practical exposure is kernel-held peers.
- TID wrap exhaustion is source-verified only (exercising 2^32
  allocations is not practical in tests); the guard fails creation
  closed rather than wrapping.
- Guard pages (SC03), per-CPU scheduler state, and priority scheduling
  remain open under their own ledger entries.
