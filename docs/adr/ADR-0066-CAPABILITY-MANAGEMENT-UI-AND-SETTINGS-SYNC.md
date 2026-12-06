# ADR-0066: Capability Management UI and Settings State Synchronization

- Status: Accepted (Stage A / Phase A11)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose users inspect, enable, install, and remove optional capabilities (including AI Platform packs) from the desktop Settings application (`SETTINGS_TAB_MODES`). The UI must display factual dependency counts, download/installed sizes, requested permission scopes, conflicts, and reboot requirements from signed manifests/previews, synchronize directly with the transactional package store (`pkg_txn_store_t`), and never activate absent optional services when their pack is not installed.

## Decision
Introduce a freestanding bridge module (`cap_ui.h` / `cap_ui.c`) connecting `settings_app_t` cleanly to `pkg_txn_store_t`, `pkg_repo_cache_t`, and `pkg_preview_*`:

1. **Snapshot Synchronization (`cap_ui_sync`)**: Builds deterministic capability UI rows (`cap_ui_item_t`) combining installed status from `pkg_txn_store_t->universe` and repository candidates from `pkg_repo_cache_t`, computing dry-run preview metrics (`dep_count`, `download_bytes`, `installed_delta_bytes`, `permission_scopes`, `conflicts`, `conflict_reason`, `requires_reboot`, `prompts_user_data`). Synchronizes `settings_app_t->caps` (`ai_platform_enabled`) so GUI toggles always reflect actual installed capability state.
2. **Guided Mode & Action Dispatch (`cap_ui_execute_install`, `cap_ui_execute_remove`)**: Executes transactional install/remove against `pkg_txn_store_t` and immediately re-syncs `cap_ui_state_t` and `settings_app_t->caps`. Enforces `user_confirmed_purge` visibility for user-data removal prompts.
3. **Settings Render Integration**: Extends `settings_app_t` with an optional non-owning `cap_ui_view` pointer (`const cap_ui_state_t *`) initialized to `NULL` so existing Settings flows remain 100% compatible while `SETTINGS_TAB_MODES` renders live capability status, sizes, dependencies, permissions, conflicts, and reboot indicators when attached.

## Consequences
- Settings GUI displays exact dependency/size/permission/conflict/reboot metadata driven by real package state.
- Attempting to enable an optional mode in Settings without the installed pack stays blocked/disabled until installed cleanly through the UI bridge.
