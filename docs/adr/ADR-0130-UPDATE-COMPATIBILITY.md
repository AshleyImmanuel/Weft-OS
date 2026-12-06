# ADR-0130: Dual-Boot Safe Update Compatibility (R10)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Updater & Boot Manager
- Related phase and requirements: Phase R10, `ADR-0127`, `kernel/include/zefite/bootmgr/bootmgr_update.h`, `kernel/bootmgr/bootmgr_update.c`

## Context
Zefite OS updates that touch kernel or EFI boot paths in a dual-boot installation must never overwrite, reorder, or delete unrelated OS boot entries or OEM recovery routes, and must roll back cleanly if an update fails mid-commit or fails post-update health checks.

## Decision drivers
- Refuse any update request flagged `touches_external_entries` (`-EPERM`).
- Refuse unapproved version downgrades (`-EPERM`), insufficient ESP space (`-ENOSPC`), and corrupt ESP catalogs (`-EILSEQ`).
- Guarantee atomic `ZBMJ` rollback on mid-commit or post-update health-check failure.

## Options considered
1. **Unconditional EFI entry rewrite during OS update**: Rejected; violates dual-boot safety and risks breaking foreign bootloaders.
2. **Pre-flight compatibility check (`bootmgr_update_check_compat`) + journaled apply (`bootmgr_update_apply_safe`) (Chosen)**: Validates compatibility invariants before mutating Zefite entries only.

## Decision
Implement `bootmgr_update_check_compat()` and `bootmgr_update_apply_safe()` in `kernel/bootmgr/bootmgr_update.c`:
- Verifies Zefite entries exist, `touches_external_entries == false`, `target_version` satisfies anti-rollback (`allow_downgrade == false` blocks older versions), ESP free space covers `esp_delta_bytes`, and catalog integrity passes (`bootmgr_store_verify_integrity`).
- Updates only `BOOTMGR_OS_ZEFITE_PRIMARY` / `BOOTMGR_OS_ZEFITE_RECOVERY` under `ZBMJ` protection and rolls back automatically on `BOOTMGR_FAULT_MID_COMMIT` or `BOOTMGR_FAULT_HEALTH_CHECK_FAIL`.

## Consequences
- Positive: Dual-boot OS and firmware recovery entries remain untouched across Zefite updates and failed update rollbacks.
- Negative: Requires explicit `allow_downgrade` override for intentional diagnostic rollbacks.

## Security and failure behavior
- Unrelated entry mutation attempt returns `-EPERM`; unapproved downgrade returns `-EPERM`; over-ESP-budget returns `-ENOSPC`; corrupt catalog returns `-EILSEQ`.

## Validation plan
- `unit_tests_bootmgr_update` (`tests/unit/bootmgr/test_bootmgr_update.c`) and `e2e_tests_stage_kl` (`KL-BOOT-01`).

## Rollback or reconsideration trigger
- Integrate with `pkg_update.c` A/B slot state transitions when full UEFI firmware updates are tested on QEMU OVMF.

## Sources and provenance
- `kernel/include/zefite/bootmgr/bootmgr_update.h`; `docs/security/SECURITY_AUDIT_R11.md` (`SEC-UPD-01`) (accessed 2026-12-06).
