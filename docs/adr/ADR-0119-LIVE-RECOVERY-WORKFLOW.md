# ADR-0119: Live USB Boot Failure and Recovery Workflow (H11)

- Status: Accepted (Host-Verified; Physical USB Unverified)
- Date: 2026-12-06
- Owner: Zefite OS Live Media & Recovery
- Related phase and requirements: Phase H11, `kernel/include/zefite/live/live_boot.h`, `kernel/live/live_boot.c`, `docs/research/USB_BOOT_DESIGN.md`

## Context
Corrupted USB media (damaged primary GPT, missing `BOOTX64.EFI`, corrupted `LIVE.MAN`, or tampered `/boot/kernel.bin`) must never blindly boot unverified payloads or overwrite internal disks. Instead, live boot must diagnose the exact failure, repair primary GPT from a verified backup GPT only when explicitly authorized on disposable media, or enter a safe recovery mode with clear media-recreation instructions.

## Decision drivers
- Fail closed on corrupt ESP, missing EFI binary, invalid manifest CRC, or kernel SHA-256 mismatch.
- Support deterministic Backup-to-Primary GPT recovery (`gpt_recover_primary_from_backup`) strictly on writable disposable media.
- Emit secret-free diagnostics (`diagnostic_msg`, `recovery_hint`) guiding safe image recreation via `mkzefite_usb`.

## Options considered
1. **Ignore GPT/manifest checksum errors and attempt best-effort boot**: Rejected; risks booting tampered or truncated kernels.
2. **Explicit `live_boot` state machine with `LIVE_STATE_RECOVERY_MODE` and disposable GPT repair (Chosen)**: Pinpoints failure cause (`live_recovery_reason_t`), preserves internal RO protection, and restricts repair writes to explicit disposable media.

## Decision
Implement `live_boot_probe_and_verify()`, `live_boot_recover_gpt_from_backup()`, and `live_boot_format_diagnostics()` in `kernel/live/live_boot.c`:
- Transitions through `PROBING_MEDIA` -> `VALIDATING_GPT_ESP` -> `VALIDATING_MANIFEST` -> `ENFORCING_RO_INTERNAL` -> `MOUNTING_LIVE_ROOT` -> `READY`.
- Classifies failures via `live_recovery_reason_t` (`LIVE_REC_CORRUPT_PRIMARY_GPT`, `LIVE_REC_CORRUPT_BACKUP_GPT`, `LIVE_REC_CORRUPT_ESP`, `LIVE_REC_MISSING_EFI`, `LIVE_REC_CORRUPT_MANIFEST`, `LIVE_REC_KERNEL_HASH_MISMATCH`, `LIVE_REC_ROOT_FS_INVALID`) and transitions to `LIVE_STATE_RECOVERY_NEEDED` / `LIVE_STATE_RECOVERY_MODE`.
- `live_boot_recover_gpt_from_backup()` restores Primary GPT from a verified Backup GPT only when `allow_disposable_repair == true`.

## Consequences
- Positive: Safe, deterministic recovery diagnostics and disposable GPT repair without risking internal disks.
- Negative: Corrupt Backup+Primary GPT, ESP, or kernel payload requires recreating USB media externally with `mkzefite_usb --verify`.

## Security and failure behavior
- Always enforces RO internal disk policy even when live media enters recovery mode (`LIVE_STATE_RECOVERY_MODE`).

## Validation plan
- `unit_tests_live_policy_and_recovery` (`tests/unit/live/test_live_policy_and_recovery.c`) testing primary GPT corruption repair and unrecoverable ESP/manifest/kernel failure modes.

## Rollback or reconsideration trigger
- Reconsider if future live media adds A/B redundant kernel slots inside the live image.

## Sources and provenance
- `UEFI Specification v2.10` (GPT backup header recovery); `docs/research/USB_BOOT_DESIGN.md` (accessed 2026-12-06).
