# ADR-0129: Clean Zefite Uninstall and Prior Boot Restoration (R09)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Boot Manager
- Related phase and requirements: Phase R09, `ADR-0127`, `kernel/include/zefite/bootmgr/bootmgr_uninstall.h`, `kernel/bootmgr/bootmgr_uninstall.c`

## Context
Users who remove Zefite OS from a dual-boot system must be able to uninstall Zefite boot entries cleanly and restore their prior OS default boot entry and boot order without risking the other OS or OEM recovery partition.

## Decision drivers
- Require explicit operator confirmation (`BOOTMGR_UNINSTALL_CONFIRM_TOKEN`) before removing boot entries.
- Restore `prior_default_entry_id` and `prior_boot_order` atomically via `ZBMJ` journal.
- Preserve all `protected_external` OS and firmware recovery entries and reclaim Zefite ESP footprint.

## Options considered
1. **Manual EFI file deletion**: Rejected; leaves stale default boot entries or breaks prior `BootOrder`.
2. **Previewable, token-gated `bootmgr_uninstall` transaction (Chosen)**: Previews impact and performs journaled atomic removal/restoration.

## Decision
Implement `bootmgr_uninstall_preview()` and `bootmgr_uninstall_execute()` in `kernel/bootmgr/bootmgr_uninstall.c`:
- `bootmgr_uninstall_preview()` reports `entries_to_remove`, `external_entries_preserved`, `restored_default_id`, `reclaimed_esp_bytes`, and `recovery_route_intact`.
- `bootmgr_uninstall_execute()` requires `explicit_confirmed == true` and exact `BOOTMGR_UNINSTALL_CONFIRM_TOKEN` (`"CONFIRM_UNINSTALL_ZEFITE"`), removes `BOOTMGR_OS_ZEFITE_PRIMARY` / `BOOTMGR_OS_ZEFITE_RECOVERY`, restores `prior_default_entry_id` and `prior_boot_order`, and preserves `protected_external` entries across faults via `ZBMJ` rollback.

## Consequences
- Positive: Reversible dual-boot exit path that restores original boot behavior cleanly.
- Negative: Partition deletion itself remains governed by external OS disk tools or installer partition operations.

## Security and failure behavior
- Missing or mismatched confirmation token fails with `-EACCES`/`-EINVAL`; read-only ESP fails with `-EROFS`; mid-commit faults roll back to pre-uninstall state.

## Validation plan
- `unit_tests_bootmgr_uninstall` (`tests/unit/bootmgr/test_bootmgr_uninstall.c`) and `e2e_tests_stage_kl` (`KL-BOOT-01`).

## Rollback or reconsideration trigger
- Extend to reclaim Zefite OS data partition automatically once live UEFI + storage unmount workflows are verified in QEMU.

## Sources and provenance
- `kernel/include/zefite/bootmgr/bootmgr_uninstall.h`; `docs/testing/RELEASE_CHECKLIST.md` (`RC-L06`) (accessed 2026-12-06).
