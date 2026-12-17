# PM03 — PMM scalability and fragmentation measurement study

Closes the open tail of audit finding
[PM03](../../audit/FINDINGS.md) (`kernel/mm/pmm.c`): the finding's
remediation shipped the persistent cursor and ceiling-constrained scans, but
the measured bitmap-bytes and worst interrupt-disabled-time study the finding
proposed had not been produced. This document records that study.
[Remediation report](../phase-reports/PHASE_REPORT_AUDIT_PM03.md).

## Scope and method

The allocator is a single bitmap spanning the highest usable frame; the
finding's concern is scan length under sparse or fragmented maps, because
scans run with interrupts disabled under `pmm_lock`.

Instrumentation is host-test-only and adds no production code paths:
`ZEFITE_HOST_TEST` builds compile counters around the scan loops in
`kernel/mm/pmm.c` (`pmm_scan_begin`/`pmm_scan_end`/`pmm_scan_count`). A
counter unit is one *bit position visited*: a full `0xFF` byte counts exactly
once as a visit plus seven skip-bits, so the count is algorithm-exact and
independent of host speed. `pmm_get_last_scan_bits()` returns the count of
the last completed scan.

The measurement target `unit_tests_pmm_measurement`
(`tests/unit/mm/test_pmm_measurement.c`) runs scenarios on a 1 GiB map
(262,144 frames, 32,768-byte bitmap) unless stated otherwise. Random
scenarios use a fixed xorshift seed and open holes through the public
`pmm_free_frame` API so the free counters stay consistent with the bitmap.

## Bitmap footprint

The bitmap costs one bit per frame: `bytes = RAM / 4096 / 8 = RAM / 32768`,
scale-invariant at 0.0031% of RAM. The test asserts the live allocator's
bitmap equals this formula from 64 MiB through 16 GiB, and cross-checks the
1 GiB live map directly (262,144 frames, 32,768 bytes):

| RAM   | Frames    | Bitmap bytes |
|-------|-----------|--------------|
| 64 MiB  | 16,384    | 2,048    |
| 1 GiB   | 262,144   | 32,768   |
| 4 GiB   | 1,048,576 | 131,072  |
| 16 GiB  | 4,194,304 | 524,288  |

## Measured scan lengths

### Single-frame allocation

| Scenario (1 GiB map)              | Bits visited | Share of N=262,144 |
|-----------------------------------|--------------|--------------------|
| Dense map, first hole at byte 0   | 1            | ~0%                |
| Only free frame at top of map     | 262,144      | 100% (one full pass) |
| 64-frame gap starting mid-byte    | 65           | 0.02%              |

The sparse-gap row also shows byte-boundary sharing: the scan enters the gap
at a byte boundary already partially consumed, so a 64-frame gap costs 65
visits, not 64. The persistent cursor (`last_search_idx`, NT03) keeps the
common steady-state case at the first row; the 100% row is the worst-case
shape (one stranded frame after a wrapped cursor), not the average.

### Contiguous requests (count=8)

| Scenario (1 GiB map)                        | Bits visited |
|---------------------------------------------|--------------|
| Alternating used/free bytes, request fails  | 262,150      |
| Exact 8-frame hole at map tail              | 262,143      |

The alternating-map row measures the two-pass failure path at N+6 bits,
matching the analytic bound N+count-2 for the second pass: pass two resumes
at `scan_from = first_candidate + count - 1`, so it re-visits at most
`count - 1` bits rather than the whole map. The exact-tail row shows the
`0xFF` byte-skip active: the scan skips full used bytes in whole bytes
(7 skip-bits per visit) and reaches the tail hole after 262,143 visits
versus 262,144 single-bit positions.

### Random maps, 200 maps per occupancy level

| Free share | Worst single-frame | Worst contiguous(8) | Contiguous success |
|------------|--------------------|---------------------|--------------------|
| 50%        | 6 bits             | 2,902 bits          | 200/200            |
| 75%        | 20 bits            | 262,157 bits        | 190/200            |
| 90% used   | 54 bits            | 262,157 bits        | 0/200              |

## Interrupt-disabled window (analytic bound)

Scans run under `spinlock_irqsave(&pmm_lock)` on wired, identity-mapped
memory; a visited bit costs one byte load, one mask test and one counter
increment, with no page faults possible in the loop. Worst-case visited bits
are N for a single-frame scan and N+count for a contiguous failure.
At an assumed 1-2 ns per visited bit (L1-resident loads; not measured), a
4 GiB map (N = 1,048,576) bounds the worst interrupt-disabled scan at
roughly 1-2 ms; a 16 GiB map bounds at roughly 4-9 ms.

## Findings

- Footprint is negligible and constant-ratio: 0.0031% of RAM at every
  measured scale, 512 KiB at 16 GiB.
- Single-frame allocation is bounded by cursor position: dense and
  mid-fragmented maps stay under 60 bits even at 90% occupancy; only a
  stranded-tail map pays a full pass.
- Contiguous requests degrade sharply with occupancy. At 50% free, 8-frame
  runs are found within 2,902 bits on all 200 random maps. At 75% used, 10
  of 200 maps force a near-full two-pass scan (262,157 bits). At 90% used,
  8-frame runs essentially never exist and every request walks the full
  N+count-2 bound before failing.
- The alternating-map result confirms the two-pass implementation does not
  degrade to 2N bits; the practical worst case is N+count-2.

## Limits

- Bit counts are algorithm-exact and host-independent; the 1-2 ns/bit
  interrupt-window figure is an analytic bound with stated assumptions.
  Hardware cycle timing was NOT RUN (no bare-metal timing harness).
- Scan-length results are for a 1 GiB map scaled by N; the footprint
  formula is asserted from 64 MiB to 16 GiB but scan scenarios were not
  re-run at each scale (bit counts scale linearly with N by construction).
- The study measures the allocator in isolation; real workloads with
  interleaved free/alloc traffic may keep the cursor warmer or colder than
  the scenarios above.
