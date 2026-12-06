# ADR-0127: Safe Dual-Boot Boot-Entry Integration (R07)

- Status: Accepted (Host Store Verified; UEFI NVRAM Runtime Pending)
- Date: 2026-12-06
- Owner: Zefite OS Boot Manager
- Related phase and requirements: Phase R07, `kernel/include/zefite/bootmgr/bootmgr.h`, `kernel/bootmgr/bootmgr.c`

## Context
Installing Zefite OS alongside an existing OS requires adding Zefite primary and recovery boot entries without altering, deleting, or breaking existing OS boot entries or OEM/firmware recovery paths, while surviving mid-commit failures cleanly.

## Decision drivers
- Mark pre-existing OS and firmware recovery entries as `protected_external` and verify immutability via SHA-256 snapshots.
- Record `prior_default_entry_id` and `prior_boot_order` so uninstall (`R09`) can restore exact prior state.
- Use a SHA-256-sealed catalog (`ZBMR`) and write-ahead journal (`ZBMJ`) for crash-safe rollback.

## Options considered
1. **Overwrite default UEFI `BootOrder` / `BOOTX64.EFI` directly**: Rejected; risks stranding existing OS or vendor recovery entries.
2. **Transactional `bootmgr` catalog (`ZBMR`) and journal (`ZBMJ`) enforcing `protected_external` invariants (Chosen)**: Preserves all existing entries and supports deterministic boot-time journal recovery (`bootmgr_recover_on_boot`).

## Decision
Implement `bootmgr` (`kernel/bootmgr/bootmgr.c`):
- Catalog `bootmgr_store_t` (`BOOTMGR_STORE_MAGIC = 0x5A424D52U`, `"ZBMR"`) up to `BOOTMGR_MAX_ENTRIES` (`16`) entries, sealed with `catalog_sha256`.
- `bootmgr_store_register_existing()` registers `BOOTMGR_OS_EXISTING` and `BOOTMGR_OS_FIRMWARE_RECOVERY` entries with `protected_external = true`.
- `bootmgr_add_zefite_entries()` captures `prior_default_entry_id` / `prior_boot_order`, snapshots backup state into `ZBMJ` (`0x5A424D4AU`), stages `\EFI\zefite\bootx64.efi` (`Zefite OS`) and `\EFI\zefite\recoveryx64.efi` (`Zefite OS Recovery`), verifies `bootmgr_verify_external_preserved()`, and rolls back automatically or via `bootmgr_recover_on_boot()` on fault.

## Consequences
- Positive: Existing OS and firmware recovery routes remain byte-identical across add, failure, and recovery.
- Negative: Current implementation verifies against virtual/ESP catalog structures; live UEFI Runtime Services `SetVariable` integration awaits Tier 3 QEMU OVMF execution.

## Security and failure behavior
- Read-only ESP returns `-EROFS`; corrupt catalog returns `-EILSEQ`; mid-staging/commit faults trigger `ZBMJ` rollback restoring `prior_default_entry_id` and `catalog_sha256`.

## Validation plan
- `unit_tests_bootmgr` (`tests/unit/bootmgr/test_bootmgr.c`) and `e2e_tests_stage_kl` (`KL-BOOT-01`).

## Rollback or reconsideration trigger
- Extend with UEFI NVRAM variable backend (`RT->SetVariable`) when OVMF runtime tests are active.

## Sources and provenance
- `UEFI Specification v2.10` (Boot Manager); `docs/known-issues.md` Sec. 2 (accessed 2026-12-06).
