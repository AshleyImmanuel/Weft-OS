# PM03 — PMM scalability and fragmentation measurement study

PM03 was marked RESOLVED when the persistent cursor and ceiling-constrained
scan remediation landed, with one open tail: the measured bitmap-bytes and
worst interrupt-disabled-time study the finding proposed had not been
produced. This micro-phase produces that study. It is a measurement and
documentation phase; allocator semantics are unchanged.

## Change

- `kernel/mm/pmm.c`: `ZEFITE_HOST_TEST`-guarded scan counters
  (`pmm_scan_begin`/`pmm_scan_end`/`pmm_scan_count`) wired around the
  existing scan loops; production builds compile them to no-op static
  inlines, so the freestanding kernel objects are unaffected.
- `kernel/include/zefite/mm/pmm.h`: host-test-only declaration of
  `pmm_get_last_scan_bits()`.
- `tests/unit/mm/test_pmm_measurement.c` (new) and its CMake target
  `unit_tests_pmm_measurement`: footprint formula assertions from 64 MiB to
  16 GiB with a 1 GiB live-map cross-check, single-frame and contiguous-8
  scan-shape scenarios, and 200 seeded random maps each at 50%, 75% and 90%
  occupancy. Scenarios open holes through `pmm_free_frame` so free counters
  stay consistent with the bitmap (direct bitmap edits desync the counts and
  the allocator early-returns without scanning).
- `docs/architecture/PMM_SCALABILITY_MEASUREMENT.md` (new): the study
  document with the measured tables.
- `audit/FINDINGS.md`: PM03 record updated to cite the study; status stays
  RESOLVED.

A counter unit is one bit position visited; a full `0xFF` byte counts as one
visit plus seven skip-bits, making counts algorithm-exact and independent of
host speed. Random scenarios use a fixed xorshift seed for reproducibility.

## Verification

- PASS: `unit_tests_pmm_measurement` standalone — exit 0, 3.2 s.
- PASS: 145/145 CTest at this commit (144 prior plus the new target), 172 s
  wall time, repeated after an interrupted run.
- PASS: full suite green after restart confirms the instrumentation builds
  cleanly under the host test configuration.
- NOT RUN: hardware cycle timing of interrupt-disabled windows; the study
  states the 1-2 ms bound at 4 GiB as an analytic estimate with explicit
  per-bit cost assumptions, not a measurement.
- NOT RUN: bare-metal (QEMU) re-verification. The production kernel is
  byte-identical in behavior — instrumentation is compiled out and no
  allocator logic changed — and QEMU coverage of `pmm_alloc_frame`/
  `pmm_alloc_frames` is unchanged from prior phases.

## Limits

- Scan lengths were measured on a 1 GiB map and scale linearly with N;
  per-scale scan re-runs were not done.
- The freestanding CI job compiles `kernel/*.c` without `ZEFITE_HOST_TEST`,
  so CI verifies the production objects exclude the counters only by
  compilation success, not by object diff.
