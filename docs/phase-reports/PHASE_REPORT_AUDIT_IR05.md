# IR05 — IRQ unregister quiescence contract

15 December 2026. Baseline `be6c522` on `phase/e04-nt03-nt04-net-expiry`,
landed on `main` as `1939d1e` with test-only CI fix `8a2ef94`. This
micro-phase implements the [IR05](../../audit/FINDINGS.md#ir05--potential-defect--medium)
proposed action: define and test whether unregister synchronizes with in-flight
handlers before retiring callback state.

## Change

- **Lifetime contract** ([irq.h](../../kernel/include/zefite/core/irq.h)):
  `irq_unregister_handler` retires the slot atomically and never waits. After
  it returns, no new dispatch invokes the retired handler, because the slot
  clear and the dispatch snapshot are serialized under the IRQ lock — but one
  already-snapshotted invocation may still be running. `irq_unregister_handler`
  is safe from any context, including self-unregister from within the handler
  being retired: that in-flight invocation completes normally, with EOI and
  epilogue. New `irq_synchronize_unregister(irq)` blocks until every in-flight
  invocation of the IRQ has drained; a driver detach calls it from thread
  context after unregistering and before freeing handler state. Waiting from
  dispatch context is not supported — on a single CPU any other in-flight
  dispatch is nested on the caller's own stack, so waiting would deadlock.
- **In-flight tracking** ([irq.c](../../kernel/core/irq.c)): dispatch
  increments a per-IRQ `irq_inflight[]` counter in the same critical section
  that snapshots the handler and decrements it in the epilogue critical
  section, so the counter covers exactly the window between snapshot and
  epilogue. `irq_synchronize_unregister` spins on that counter with the
  caller's original interrupt state restored between polls (the slot is
  already retired, so the count only decreases). New `irq_get_inflight_count`
  getter exposes the counter for diagnostics and tests; `irq_init` resets it.
  The existing unregister semantics are unchanged for current callers — the
  change makes the in-flight window explicit and the quiescence step
  mandatory before state teardown.
- **Tests** ([test_irq.c](../../tests/unit/core/test_irq.c)): four new
  scenarios. Self-unregister from the handler (no deadlock, in-flight count
  is 1 inside the handler, EOI and epilogue complete, the retired handler is
  never invoked again). Dispatch-context unregister of another IRQ returns
  without waiting. Thread-context detach order (register, dispatch,
  unregister, synchronize, dispatch -> unhandled count with EOI still sent).
  A threaded in-flight regression: a worker thread dispatches a blocking
  handler, the main thread retires the slot, observes the invocation still in
  flight, then blocks in `irq_synchronize_unregister` until a deterministically
  ordered handshake releases the handler and the count drains. The threaded
  scenario compiles when CMake detects a thread library
  (`ZEFITE_IRQ_TEST_PTHREAD`); platforms without one run the single-threaded
  set ([CMakeLists.txt](../../tests/unit/core/CMakeLists.txt)).

## Verification

| Check | Result |
|---|---|
| Host suite | PASS. `ctest --test-dir build/b02 -j4` — 141/141, including the nine `unit_tests_irq` scenarios (four new). |
| Threaded in-flight regression | PASS locally (MinGW-w64 + winpthreads): unregister returned with the handler still in flight (count 1), synchronize blocked until the handshake released it, post-drain dispatch is unhandled. |
| Determinism pair, standard kernel | PASS. `ir05-clean`/`ir05-cleanb` bit-identical: kernel `3D8BFF90`, EFI `8A04F1BB` (new invariants; the IRQ dispatch change intentionally moves the previous `3CAE8EEA`/`A80CE581`). |
| Determinism pair, drift probe kernel | PASS. kernel `B3A7D7DC`, EFI `09E0F612` across `ir05-drift`/`ir05-driftb`. |
| Determinism pair, Ring 3 selftest kernel | PASS. kernel `62ABF853`, EFI `73EFE487` across `ir05-r3`/`ir05-r3b`. |
| QEMU boots | PASS. Standard headless and VGA (32-bpp framebuffer), Ring 3 selftest (`-ExpectRing3Selftest`), drift probe — 20-second window: guest uptime advanced 18999 ms against 20124 ms wall clock (ratio 0.94, gate 0.5-1.5). |
| CI gates execution | PASS on `8a2ef94`. All five triggered workflows green — Zefite OS CI (Linux gcc + clang host suites, MinGW-w64 native suite, kernel/UEFI cross-build with QEMU OVMF boot), Sanitizers & Static Analysis, CodeQL SAST, Reproducibility/Docs/Policy, Security Boundaries & Hygiene. The Live USB E2E workflow did not trigger: its push filter does not list `kernel/core/**` or `kernel/include/**` (pre-existing filter gap; the boot path was exercised by the main CI's QEMU gate and locally by the four QEMU runs above). The first CI run on `1939d1e` failed only the Linux clang host-test build: glibc hides `nanosleep` under strict ANSI, fixed by `8a2ef94` requesting `_POSIX_C_SOURCE` (same pattern as the HP03 clock_gettime fix). |

## Known limits

- On the single-CPU kernel, thread context structurally never overlaps
  interrupt context, so `irq_synchronize_unregister` returns immediately on
  bare metal today; the wait path is exercised by the host test that
  simulates the in-flight window with a second thread. The single-CPU global
  dispatch state (`irq_dispatch_depth`, `irq_inflight[]`) must become per-CPU
  at an SMP conversion (tracked under AR01).
- A handler unregistering a different currently in-flight IRQ defers
  quiescence for that IRQ to its dispatch's completion; the contract forbids
  freeing that handler's state from dispatch context.
- `irq_synchronize_unregister` waits unbounded, matching the semantics of a
  quiescence barrier; a handler that never returns blocks it by definition.
