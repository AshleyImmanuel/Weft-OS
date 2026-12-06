# ADR-0078: General Purpose Application Launcher and Contract Sync

- Status: Accepted (Stage H / Phase U08)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose users install optional applications, browse installed GUI apps, launch instances through `app_launcher_t`, inspect launch failures cleanly, and uninstall apps via Settings/package transactions.

## Decision
Define `gp_launcher_ui.h` / `gp_launcher_ui.c` (`gp_launcher_ui_t`):
1. Synchronizes desktop `app_registry_*` with installed capabilities in `pkg_txn_store_t` (`gp_launcher_ui_install_and_register`, `gp_launcher_ui_sync`).
2. Launches installed apps via `app_launcher_spawn` only when active in both package store and registry, returning clear errors on absent or corrupted manifests (`-ENOENT`).
3. Removes apps cleanly (`pkg_txn_apply_remove` + `app_registry_unregister`), preventing subsequent launches of removed apps.

## Consequences
- Launcher visibility, install/remove transitions, and runtime spawning always match actual package state.
