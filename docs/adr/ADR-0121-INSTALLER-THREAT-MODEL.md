# ADR-0121: Dual-Boot Installer Threat Model and Safety Invariants (R01)

- Status: Proposed (Pending Owner R01 Gate)
- Date: 2026-12-06
- Owner: Zefite OS Security & Installer
- Related phase and requirements: Phase R01, `docs/security/THREAT_MODEL_INSTALLER.md`, `kernel/include/zefite/installer/installer.h`

## Context
Dual-boot installation modifies partition tables, EFI System Partitions (ESP), and firmware boot entries on systems holding existing operating systems and user data. Without an explicit threat model and hard safety invariants, ambiguous layouts, encrypted containers, or mid-write crashes could cause irreversible data loss.

## Decision drivers
- Protect existing host OS partitions, partition tables, ESP bootloaders, encrypted volumes, and recovery routes (`A1`-`A6`).
- Enforce strict separation between read-only discovery/preview (`T2`-`T3`), backup verification (`T4`), image-only simulation (`T5`), and journaled execution.
- Require owner threat-model approval before any physical disk installer path is enabled.

## Options considered
1. **Ad-hoc partitioner checks**: Rejected; omits formal TOCTOU plan binding, backup verification, and ambiguity refusal contracts.
2. **Formal `THREAT_MODEL_INSTALLER.md` with 8 mandatory invariants (`INV-1`-`INV-8`) (Chosen)**: Governs all Stage L installer (`R02`-`R06`) and boot-manager (`R07`-`R10`) modules.

## Decision
Publish `docs/security/THREAT_MODEL_INSTALLER.md` establishing:
- Protected assets `A1`-`A6` and trust boundaries `T1`-`T5`.
- Hazard mitigations `HAZ-1`-`HAZ-6` covering corrupt/hybrid tables, encrypted containers (`LUKS`, `BitLocker`, `LVM2`), ESP destruction, unverified backups, TOCTOU tampering, and mid-operation power loss.
- Mandatory invariants `INV-1`..`INV-8`: zero writes in discovery/preview, strict ambiguity refusal, 2048-sector aligned unallocated extents only (no automatic resizing), no implied backup, `physical_disk_ops == 0` in simulator, explicit dual-gate confirmation + `CONFIRM_ZEFITE_INSTALL` token, complete `ZITX` write-ahead undo log, and idempotent rollback.

## Consequences
- Positive: Uniform, auditable refusal error codes and recovery guarantees across `R02`-`R10`.
- Negative: Encrypted volumes and contiguous-space-lacking layouts are refused rather than resized automatically.

## Security and failure behavior
- Any violation of `INV-1`-`INV-8` aborts before mutation (`-EINVAL`, `-EBADMSG`, `-ENOTSUP`, `-EACCES`, `-EPERM`, `-ENOSPC`).

## Validation plan
- Traceability verified across `unit_tests_disk_inventory`, `unit_tests_install_preview`, `unit_tests_backup_gate`, `unit_tests_part_simulator`, `unit_tests_installer_txn`, `integration_tests_installer_sim`, and `SECURITY_AUDIT_R11.md`.
- Owner R01 threat model review gate.

## Rollback or reconsideration trigger
- Reconsider if future authorized phases add offline filesystem resizing or encrypted-container support.

## Sources and provenance
- `docs/security/THREAT_MODEL_INSTALLER.md` (accessed 2026-12-06).
