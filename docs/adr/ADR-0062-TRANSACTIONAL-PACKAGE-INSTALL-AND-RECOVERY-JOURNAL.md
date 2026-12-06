# ADR-0062: Transactional Package Install and Recovery Journal

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Filesystem & Storage WG, Security Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A07 — Install transaction

---

## 1. Context and Problem Statement

Phases A02–A06 established signed capability manifests (`cap_manifest_t`), Ed25519 trust stores (`pkg_trust_store_t`), signed repository indexes (`pkg_repo`), the dependency resolver (`pkg_resolver`), and read-only transaction previews (`pkg_preview`).

Without an atomic staging and recovery-journaled install engine, an interrupted installation (power loss, crash, cancellation, signature/hash error, or failed post-install health check) could leave partial files on disk, broken upgraded binaries, orphaned services, or an inconsistent package database.

---

## 2. Decision Drivers

1. **Pre-Flight Gate**: Run `pkg_preview_install()` and verify all manifest Ed25519 signatures and per-file SHA-256 digests before modifying live installed state.
2. **Staged Isolation**: Write payloads to staging slots first (`PKG_TXN_STAGING`) and snapshot any existing files/manifests being upgraded before entering `PKG_TXN_COMMITTING`.
3. **Deterministic Crash Recovery (`pkg_txn_recover_on_boot`)**: Any transaction journal left in `PREPARED`, `STAGING`, `VERIFYING`, or `COMMITTING` state after an interruption must roll back cleanly to the exact pre-transaction file bytes and package registry state.
4. **Health Check Verification**: If post-commit service/health verification fails (`PKG_FAULT_HEALTH_CHECK_FAIL`), automatically roll back all changes from the transaction.
5. **Freestanding & Testable**: Fixed-capacity journal, staging, and backup tables with explicit fault-injection hooks (`pkg_txn_fault_point_t`) for deterministic interrupted-install testing.

---

## 3. Architectural Specification

- **Journal State Machine (`pkg_txn_state_t`)**: `IDLE -> PREPARED -> STAGING -> VERIFYING -> COMMITTING -> COMMITTED`, with fail-closed rollback transitions to `ROLLED_BACK` on any error, cancellation, or simulated crash.
- **Snapshot & Backup**: Captures `backup_universe` and `backup_files[]` prior to promotion so both fresh installs and upgrades restore cleanly.
- **Integrity**: Verifies `pkg_sig_verify_manifest()` and `pkg_sig_verify_file_payload()` for every step before live promotion, and verifies `pkg_txn_journal_t` checksum integrity.

---

## 4. Verification Plan

1. Implement `kernel/include/zefite/apps/pkg_txn.h` and `kernel/apps/pkg_txn.c`.
2. Add `tests/unit/apps/test_pkg_txn.c` covering multi-package install, upgrade with old-version snapshot backup, untrusted/tampered rejection, and crash/interruption rollback at `AFTER_PREPARE`, `MID_STAGE`, `MID_COMMIT`, `HEALTH_CHECK_FAIL`, and `CANCEL_REQUESTED`.
3. Build `zefite_kernel` and run the full CTest matrix with zero compiler warnings.
