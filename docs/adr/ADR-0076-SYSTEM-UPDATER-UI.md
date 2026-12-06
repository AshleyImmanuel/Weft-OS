# ADR-0076: System Updater UI State Machine and Error Reporting

- Status: Accepted (Stage H / Phase U06)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose users check for updates, stage upgrades, view progress/errors, and confirm recovery status from desktop Settings using real `pkg_update_manager_t`, `pkg_repo_cache_t`, and `pkg_txn_store_t` APIs without faking version numbers or hiding failures.

## Decision
Define `gp_updater_ui.h` / `gp_updater_ui.c` (`gp_updater_ui_t`):
1. Wraps `pkg_update_check`, `pkg_update_apply_target`, and `pkg_txn_recover_on_boot`.
2. Projects exact `gp_updater_state_t` (`IDLE`, `UP_TO_DATE`, `UPDATES_AVAILABLE`, `OFFLINE`, `FAILED_ROLLED_BACK`, `RECOVERY_REQUIRED`) and explicit version/status text.
3. Accurately surfaces offline (`-ENETDOWN` / stale cache `-ETIMEDOUT`), interrupted download, and health-check rollback states without updating displayed installed version unless committed.

## Consequences
- Updater UI reflects live repository/package manager truth across success, offline, interruption, and rollback flows.
