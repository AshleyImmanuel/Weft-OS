# ADR-0122: Read-Only Disk Inventory and Ambiguity Refusal (R02)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Installer
- Related phase and requirements: Phase R02, `ADR-0121`, `kernel/include/zefite/installer/disk_inventory.h`, `kernel/installer/disk_inventory.c`

## Context
Before planning or simulating any dual-boot installation, the installer must inspect target disks and partition layouts without issuing a single write and must reject ambiguous, corrupt, or encrypted disks.

## Decision drivers
- Structural inability to write during disk discovery (`installer_ro_read_fn` read-only callback).
- Accurate classification of GPT, MBR, ESP, Zefite, foreign OS, and free extents.
- Fail-closed refusal of hybrid MBR, CRC32 mismatches, primary/backup GPT divergence, overlaps, multiple ESPs, encrypted volumes, and unknown tables.

## Options considered
1. **Best-effort parser ignoring minor GPT/MBR inconsistencies**: Rejected; risks silent partition overlap or data loss.
2. **Strict read-only `disk_inventory` with `INSTALLER_HAZARD_*` bitmask (Chosen)**: Probes via read-only callback and refuses any hazard flag.

## Decision
Implement `installer_crc32()`, `installer_inventory_probe()`, `installer_inventory_probe_buffer()`, and `installer_inventory_validate_target()` in `kernel/installer/disk_inventory.c`:
- Accepts sectors exclusively via `installer_ro_read_fn`.
- Validates Protective MBR, Primary/Backup GPT header & entry-array CRC32, LBA bounds, overlap, ESP uniqueness, and signatures for `LUKS`, `BitLocker`, `LVM2`, and `Linux RAID`.
- Sets `ambiguous = true`, `safe_to_target = false`, and specific `INSTALLER_HAZARD_*` flags whenever any anomaly is detected.

## Consequences
- Positive: Zero writes during probing (`INV-1`) and deterministic rejection of unsafe targets (`INV-2`).
- Negative: Disks with benignly out-of-sync backup GPT headers must be repaired externally before targeting.

## Security and failure behavior
- Corrupt CRC/divergence returns `-EBADMSG`; encrypted/hybrid/unknown layouts return `-EACCES` / `-ENOTSUP`; null/bad geometry returns `-EINVAL`.

## Validation plan
- `unit_tests_disk_inventory` (`tests/unit/installer/test_disk_inventory.c`) covering GPT, MBR, ESP, unknown, hybrid MBR, corrupt CRC, overlap, and LUKS/BitLocker refusal.

## Rollback or reconsideration trigger
- Reconsider when adding new recognized filesystem/container signatures or multi-ESP enterprise layouts.

## Sources and provenance
- UEFI Specification v2.10 (GPT); `docs/security/THREAT_MODEL_INSTALLER.md` (accessed 2026-12-06).
