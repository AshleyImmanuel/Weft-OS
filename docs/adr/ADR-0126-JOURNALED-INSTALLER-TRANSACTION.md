# ADR-0126: Journaled Installer Transaction and Atomic Rollback (R06)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Installer
- Related phase and requirements: Phase R06, `ADR-0121`..`ADR-0125`, `kernel/include/zefite/installer/installer_txn.h`, `kernel/installer/installer_txn.c`

## Context
Even after passing inventory (`R02`), preview (`R03`), and backup gates (`R04`), an installer write sequence can be interrupted by power loss, I/O errors, verification failure, or operator cancellation. Partial writes to GPT/MBR headers or ESP structures must be atomically reversible.

## Decision drivers
- Enforce dual authorization (`design_security_approved`, `user_confirmed`, exact `INSTALLER_CONFIRM_TOKEN`) and TOCTOU `plan_sha256` match in constant time.
- Capture pre-image bytes of every modified 512-byte sector in a SHA-256-sealed write-ahead undo journal (`ZITX`) before mutating the target.
- Support both immediate rollback on error and deferred crash recovery (`installer_txn_recover`) after simulated power loss.

## Options considered
1. **Forward-only installation relying solely on external backups**: Rejected; leaves the disk unbootable on mid-write interruption when local undo could restore exact state immediately.
2. **`ZITX` SHA-256 write-ahead sector undo journal with idempotent `installer_txn_recover()` (Chosen)**: Restores pre-image SHA-256 byte-for-byte on any interruption.

## Decision
Implement `installer_txn_ctx_init()`, `installer_txn_verify_journal()`, `installer_txn_execute()`, and `installer_txn_recover()` in `kernel/installer/installer_txn.c`:
- Refuses execution unless `gate->passed`, `req->design_security_approved`, `req->user_confirmed`, `req->confirm_token == "CONFIRM_ZEFITE_INSTALL"`, and constant-time `plan_sha256 == expected_plan_sha256`.
- Attaches `pre_write_hook` to `installer_part_sim_t` to snapshot up to `INSTALLER_TXN_MAX_UNDO_SECTORS` (`96`) original sectors into `installer_txn_journal_t` (`ZITX`, sealed with `journal_sha256`).
- Supports `auto_recover_on_failure` (immediate rollback) and `false` (leaving journal active so `installer_txn_recover()` verifies `ZITX` + SHA-256, replays undo sectors in reverse order, and proves `final_image_sha256 == pre_image_sha256`).

## Consequences
- Positive: Byte-exact atomic rollback across all simulated crash/interruption points (`AFTER_PREPARE`, `MID_PTABLE_WRITE`, `MID_BOOT_STAGE`, `VERIFY_FAIL`, `USER_CANCEL`).
- Negative: Undo capacity is bounded at `96` modified sectors (`48 KiB`), sufficient for MBR/GPT/ESP metadata writes; exceeding capacity aborts before mutation.

## Security and failure behavior
- Missing approval/confirmation returns `-EACCES`/`-EPERM`; TOCTOU or journal tamper returns `-EBADMSG`; injected interruptions roll back cleanly (`INSTALLER_TXN_ROLLED_BACK`).

## Validation plan
- `unit_tests_installer_txn` and `integration_tests_installer_sim` (`tests/integration/test_installer_sim.c`) plus `e2e_tests_stage_kl` (`KL-INST-01`).

## Rollback or reconsideration trigger
- Increase `INSTALLER_TXN_MAX_UNDO_SECTORS` if future installer steps touch larger metadata spans.

## Sources and provenance
- `docs/security/THREAT_MODEL_INSTALLER.md` (`INV-6`..`INV-8`); `kernel/include/zefite/apps/pkg_txn.h` (journal pattern, accessed 2026-12-06).
