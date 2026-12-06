# ADR-0116: Storage Read-Only Discovery and Guarded Write Policy (H08)

- Status: Accepted (Host-Verified; NVMe/AHCI Unsupported)
- Date: 2026-12-06
- Owner: Zefite OS Storage Safety
- Related phase and requirements: Phase H08, `kernel/include/zefite/hw/hw_storage_guard.h`, `kernel/hw/hw_storage_guard.c`

## Context
Hardware storage discovery must identify attached block devices and partition tables (MBR, GPT, RAW) without mutating any sectors, and must block destructive block writes unless an explicit disposable test plan authorizes the exact target and LBA bounds.

## Decision drivers
- Guarantee zero writes and zero flushes during storage identification and discovery.
- Block accidental destructive writes against internal, live-USB, read-only, or out-of-range targets.
- Keep NVMe/AHCI explicitly marked unsupported until verified drivers exist.

## Options considered
1. **Unchecked `device_write` calls guarded only by caller convention**: Rejected; any driver bug or test error could mutate wrong LBAs.
2. **Central `hw_storage_guard` RO discovery + LBA-bounded disposable test-plan gate (Chosen)**: Separates read-only identification from plan-gated test writes.

## Decision
Implement `hw_storage_guard` (`kernel/hw/hw_storage_guard.c`):
- `hw_storage_identify_ro()` and `hw_storage_discover_ro_all()` inspect sector 0 via read-only calls only (`ro_probes++`), classifying `MBR`, `GPT` (`0xEE` protective MBR), or `RAW` with zero writes.
- `hw_storage_authorize_write()` and `hw_storage_guarded_write_blocks()` deny writes (`-EPERM`, `-EROFS`, `-EACCES`, `-ERANGE`) unless an unexpired, owner-approved, disposable-media-confirmed `hw_storage_test_plan_t` matches the exact device name, total sector count, and `[allowed_lba_start, allowed_lba_end)` range.

## Consequences
- Positive: Storage identification is provably non-destructive, and test writes are strictly LBA-fenced.
- Negative: All future hardware storage tests must construct and clear explicit test plans.

## Security and failure behavior
- Blocked write attempts increment `blocked_write_attempts` and record redacted diagnostic entries in `hw_diag_log`.
- Expired plans, sector-count mismatches, or out-of-range LBAs fail closed before invoking `device_write`.

## Validation plan
- `unit_tests_hw_storage_guard` (`tests/unit/hw/test_hw_storage_guard.c`) and `integration_tests_hw_matrix` (`tests/integration/test_hw_matrix.c`).

## Rollback or reconsideration trigger
- Reconsider when adding AHCI DMA or NVMe PCIe block drivers in post-RC hardware phases.

## Sources and provenance
- `kernel/include/zefite/drivers/device.h`; `docs/testing/HARDWARE_MATRIX.md` (accessed 2026-12-06).
