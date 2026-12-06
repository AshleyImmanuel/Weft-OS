# Phase Report — H08

- Title: Storage Read-Only Discovery and Guarded Write Policy
- Date: 2026-12-06
- Branch / commit: `experimental/research-baseline` (`54e4d3d`)
- Phase authorization source: Stage K / Phase H08 (`docs/plans/ROADMAP_OVERVIEW.md`, Swarm Planner #6)
- Status: PASS (Host Guard Verified; QEMU ATA Pending; NVMe UNSUPPORTED)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64)

## Objective and acceptance criteria
- [PASS] Implement `hw_storage_guard` (`kernel/include/zefite/hw/hw_storage_guard.h`, `kernel/hw/hw_storage_guard.c`) for zero-write sector 0 identification (`MBR`/`GPT`/`RAW`) across block devices.
- [PASS] Block destructive writes (`-EPERM`, `-EROFS`, `-EACCES`, `-ERANGE`) unless an explicit, unexpired, owner-approved, LBA-bounded disposable test plan is active.
- [PASS] Keep PCIe NVMe (`0x1B36:0x0010`) explicitly `UNSUPPORTED` (`-ENOTSUP`).

## Files changed
- Added: `kernel/include/zefite/hw/hw_storage_guard.h`, `kernel/hw/hw_storage_guard.c`, `tests/unit/hw/test_hw_storage_guard.c`, `docs/adr/ADR-0116-STORAGE-RO-WRITE-GUARD.md`, `docs/phase-reports/PHASE_REPORT_H08.md`
- Modified: None
- Removed: None

## Commands and test evidence
| Test/command | Exit code | Result | Evidence/log |
|---|---:|---|---|
| `unit_tests_hw_storage_guard` (scratch `-DZEFITE_HOST_TEST=1`) | 0 | PASS | Reported in #16: RO MBR/GPT probe (0 bytes mutated), destructive write block, LBA-bounded test-plan gate PASS |
| `test_hw_matrix` integration (scratch) | 0 | PASS | Reported in #16: `hw_probe_run_all` storage inventory verified |

## Failures and repair attempts
- None reported in `hw-matrix` (#16).

## Review
- Diff reviewed: YES
- Security/privacy review: YES (zero-write discovery; strict LBA fence on test writes)
- License/provenance review: YES
- Documentation updated: YES (`HARDWARE_MATRIX.md`, `ADR-0116`, `PHASE_REPORT_H08.md`)
- Secrets check: PASS
- Tests weakened or skipped: NO

## Known limitations and unresolved questions
- Live QEMU ATA PIO (`qemu-ata-pio`) run is `PARTIAL` (`qemu-system-x86_64` missing); NVMe/AHCI remain `UNSUPPORTED`.

## Owner decisions required
- None for H08 host guard.

## Recommended next phase
- `H09` (Power Control, Flush Hooks, and Crash Recovery)

## Stop confirmation
I stopped after this phase and did not begin the next phase: YES
