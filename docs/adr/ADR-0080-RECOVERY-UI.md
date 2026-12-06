# ADR-0080: Safe Recovery UI and Destructive Action Confirmation Gate

- Status: Accepted (Stage H / Phase U10)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose users need a safe desktop Recovery panel to inspect pending recovery journals, repair interrupted updates (`pkg_txn_recover_on_boot`), verify package consistency (`pkg_txn_verify_consistency`), and reset user configuration only after explicit confirmation and backup warning acknowledgement.

## Decision
Define `gp_recovery_ui.h` / `gp_recovery_ui.c` (`gp_recovery_ui_t`):
1. `gp_recovery_ui_scan` inspects `pkg_txn_store_t->journal.state` and `pkg_txn_verify_consistency`, surfacing actionable recovery recommendations.
2. `gp_recovery_ui_repair_interrupted` executes `pkg_txn_recover_on_boot` cleanly to restore clean pre-transaction files and metadata.
3. `gp_recovery_ui_reset_profile` refuses execution (`-EPERM` / `-EACCES`) unless `backup_warning_acknowledged == true`, `destructive_confirmed == true`, and exact confirmation string (`"CONFIRM_RESET"`) matches.

## Consequences
- Unattended or accidental destructive resets are impossible, while interrupted update recovery succeeds safely through GUI controls.
