# ADR-0081: GUI-First Usability Scenario Without Terminal Dependency

- Status: Accepted (Stage H / Phase U11)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose users expect everyday workflows (account login, network config, display/accessibility presets, file management, app installation/launching, storage inspection, and update checks) through GUI interfaces without resorting to terminal commands.

## Decision
Add `integration_tests_gp_usability` (`tests/integration/test_gp_usability.c`) driving `gp_account_ui`, `gp_net_ui`, `gp_display_ui`, `gp_files_ui`, `gp_launcher_ui`, `gp_storage_ui`, `gp_updater_ui`, and `settings_app_t` end-to-end strictly via GUI/API actions.

## Consequences
- Proves ordinary General Purpose workflows succeed cleanly without shell invocation.
