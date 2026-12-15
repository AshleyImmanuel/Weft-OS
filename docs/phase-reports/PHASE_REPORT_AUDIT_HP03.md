# Phase Report: Audit HP03 — Heap Measurement and Accounting Verification

Phase ID: HP03 (owner items 69, 71-76)
Branch: `phase/e04-nt03-nt04-net-expiry`
Status: RESOLVED on the development branch

## Objective

Run the ledger's focused regression: measure live bytes, largest free extent
and scan latency on controlled workloads against the production heap, verify
accounting across expansion and coalescing churn, and record the alignment
contract. No allocator replacement: the ledger's proposed action is to
measure before choosing another allocator.

## Survey findings

- Items 69 and 70 (krealloc and kfree against freed, interior, stale or
  foreign pointers) were already implemented by HP01's membership proof
  (`lookup_block_unlocked` walks the list, verifies magic and monotonic
  linkage, refuses non-members) and are covered by existing tests
  (`test_heap_invalid_free`, `test_heap_disjoint_arenas_and_membership`,
  `test_heap_overflow_bounds`). No code change was needed.
- The only missing introspection for the regression check was the largest
  free extent.

## Changes

### `kernel/mm/heap.c`, `kernel/include/zefite/mm/heap.h`

- New `kmalloc_get_largest_free_bytes()`: largest single free-block payload,
  walked under the heap lock; used by the bench and available to future
  fragmentation monitoring.
- Alignment contract documented in the header: `kmalloc`/`kcalloc`/
  `krealloc` return 16-byte aligned payloads; the heap does not provide
  page, DMA or cache-line-specific alignment — consumers allocate whole
  physical pages through the PMM instead (owner item 75, contract defined
  at the consumer).

### `tests/unit/mm/test_heap_bench.c` (new), registered as `unit_tests_heap_bench`

Compiles the production `kernel/mm/heap.c`. Fixed-seed xorshift64*
workloads with portable high-resolution timing (QPC on Windows,
`clock_gettime` elsewhere):

- W0 baseline: single-arena accounting, 16-byte payload alignment check.
- W1 uniform churn: 4000 ops of 64B allocations at a 512-slot live cap.
- W2 mixed churn: 4000 ops of 16B..4KiB (power-of-two) allocations at a
  1024-slot live cap.
- W3 fill/drain/expand: fill to exhaustion (26214 x 128B), drain, require
  full re-coalescing to one block with the exact original free payload;
  then register a discontiguous arena, fill both, drain, require two
  separate blocks (HP01's no-cross-arena-merge rule) with largest free
  extent equal to the maximum arena payload, not the sum.
- W4 scan tail: fill both arenas to exhaustion, free every other block
  (32767-node list of 128B holes), then measure a failing 4KiB first-fit
  scan against a 128B first-fit hit.

Accounting invariants checked at every sample: byte conservation
(`total == used + free`), `used >= live + blocks * H` under load, exact
`used == blocks * H` at every drain checkpoint with H constant, and
`0 < largest_free <= free_bytes` whenever free bytes exist. H was never
hardcoded; the harness derived it (32 bytes/block).

## Measurements (host build, gcc 16.2.0 MinGW UCRT, measured run)

- Uniform 64B churn: mean 1.3-1.5 us/op, max 48 us; largest free extent
  equal to free bytes in every sample (no fragmentation at uniform sizes).
- Mixed 16B..4KiB churn: mean 10-11 us/op at 1230-1303 blocks, max 221 us;
  largest/free ratio 0.95-0.98 (mild fragmentation from size mixing and
  unsplittable remainders).
- Fill to exhaustion: 26214 x 128B blocks, largest free extent falls to 32
  bytes (one unsplittable remainder); drain restores exactly one block with
  the original free payload.
- Expansion: 32769 nodes across two arenas; drain leaves exactly two
  blocks; largest free extent 4194272 (the larger arena), free bytes
  5242816 (the sum) — discontiguous arenas never merge.
- Scan tail: 32767-node list, failing 4096B first-fit scan 0.2996 ms vs
  128B first-hit 0.0004 ms (749x; about 9 ns per node on host).
- Per-block list overhead H = 32 bytes, constant across every drain
  checkpoint in every workload.

## Verdict on the allocator (ledger's "measure before choosing")

First-fit's linear scan is real but bounded: the measured worst case is
about 9 ns per node on host, so a 33000-block heap pays 0.3 ms per
unsatisfiable large request, and realistic kernel heap shapes (a few
thousand blocks) pay tens of microseconds. Fragmentation under the mixed
workload stayed mild (largest/free 0.95+). The evidence does not justify
replacing first-fit or the single lock now; the numbers and the harness are
in place to re-evaluate if heap sizes or allocation rates grow. The global
lock is not a measurable bottleneck on this single-threaded, pre-SMP
kernel.

## Evidence

- Build: clean, 0 warnings / 0 errors.
- Tests: `ctest --test-dir build/b02 -j4` — 141/141 pass (140 prior targets
  plus `unit_tests_heap_bench`).
- Determinism: independent build dirs produce bit-identical images —
  kernel `5AA4DCD3`, EFI `13042178`; live USB image SHA-256
  `F604DDE425FD631EE34D77D3DA5BEA944068A8086F80EDDC7E57E35A031467CE`
  reproduced twice by the build script's determinism check.
- QEMU: headless boot PASS (firmware handoff, read-only live root,
  `/etc/version` read, disk digest match) and VGA boot PASS (32-bpp
  framebuffer initialized).
- Model corrections made while building the harness (documented because
  they define the heap's observable semantics, verified against the
  implementation and probe programs):
  - `used_bytes` charges aligned payloads; when a free block's remainder is
    too small to split (less than header + 16), the whole block stays
    charged to the allocation (internal fragmentation).
  - Live blocks remain in the block list; a release never adds a node and
    only coalescing removes one.
  - Accepted arenas stay registered for the heap's lifetime; there is no
    unregister API, so arena storage must outlive the heap.

## Remaining limitations

- All latency numbers are host-arena evidence (Windows/Linux host timing of
  the production allocator logic); bare-metal timing was not measured.
- Lock contention under concurrency is unmeasured: the kernel is pre-SMP
  and the bench is single-threaded (owner item 73 stays open as an
  architectural note for the SMP milestone).
- The bench exercises 5 MiB of arenas; production heap sizing and
  workload mix may differ, and the harness is the tool to re-run when they
  change.
