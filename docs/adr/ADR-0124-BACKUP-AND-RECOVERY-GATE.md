# ADR-0124: Backup Verification and Recovery Prerequisite Gate (R04)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Installer Safety
- Related phase and requirements: Phase R04, `ADR-0121`, `kernel/include/zefite/installer/backup_gate.h`, `kernel/installer/backup_gate.c`

## Context
Dual-boot installation must never proceed on the assumption that a backup exists. Missing backups, stale backups, unverified backup digests, incomplete scope (missing partition table or ESP backup), missing rescue media, or insufficient storage headroom must block installation with clear rescue guidance.

## Decision drivers
- Never imply or default `backup_verified = true`.
- Verify backup payload integrity via constant-time SHA-256 comparison (`crypto_ct_equal`).
- Bind gate verdict cryptographically (`verdict_sha256`) to `plan_sha256`.

## Options considered
1. **Boolean checkbox `user_has_backup`**: Rejected; allows proceeding without cryptographic proof, scope, or freshness verification.
2. **Mandatory `backup_gate` cryptographic verification + space/scope/freshness gate (Chosen)**: Blocks any unverified or expired backup before transaction execution.

## Decision
Implement `installer_backup_record_init()`, `installer_backup_verify_buffer()`, and `installer_backup_gate_evaluate()` in `kernel/installer/backup_gate.c`:
- Defaults `backup_present = false` and `verified_digest_present = false`.
- `installer_backup_verify_buffer()` hashes backup data with SHA-256 and compares against `expected_sha256` using `crypto_ct_equal`.
- `installer_backup_gate_evaluate()` checks `preview->feasible`, target disk match, digest verification, `max_backup_age_secs` (`86400` s default, `-ETIMEDOUT` if stale), required scopes (`PTABLE`, `ESP`, `USER_DATA`), recovery media requirement, and `min_headroom_bytes` (`-ENOSPC`), outputting `verdict_sha256` and actionable `rescue_instructions`.

## Consequences
- Positive: Eliminates "implied backup" data-loss scenarios (`HAZ-4`) and binds the verified gate directly to the installation transaction.
- Negative: Requires explicit backup digest verification before running `installer_txn_execute()`.

## Security and failure behavior
- Tampered backup digest fails with `-EBADMSG`; missing/unverified/scoped backup fails with `-EACCES`; expired backup fails with `-ETIMEDOUT`; low headroom fails with `-ENOSPC`.

## Validation plan
- `unit_tests_backup_gate` (`tests/unit/installer/test_backup_gate.c`) covering missing, tampered, expired, incomplete-scope, low-headroom, and valid gate verdicts.

## Rollback or reconsideration trigger
- Reconsider default `INSTALLER_BACKUP_DEFAULT_MAX_AGE_S` (`86400` s) based on operator workflow feedback.

## Sources and provenance
- `docs/security/THREAT_MODEL_INSTALLER.md` (`HAZ-4`, `INV-4`); `kernel/include/zefite/crypto/ct.h` (accessed 2026-12-06).
