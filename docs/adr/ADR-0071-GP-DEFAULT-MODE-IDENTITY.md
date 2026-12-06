# ADR-0071: General Purpose Default-Mode Identity and Clean Install Policy

- Status: Accepted (Stage H / Phase U01)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose (GP) mode is Zefite OS's everyday GUI-first default operating profile. Optional capability packs (`CAP_PACK_AI_PLATFORM`) must not be silently pre-installed or auto-activated in clean GP installs.

## Decision
Define `gp_mode.h` / `gp_mode.c` (`gp_mode_profile_t`):
1. Initializes with `GP` enabled by default (`gp_mode_enabled = true`), `ai_platform_active = false`, and `silent_optional_install_blocked = true`.
2. `gp_mode_sync_from_store` derives `ai_pack_installed` strictly from active installed capabilities in `pkg_txn_store_t`, synchronizing `settings_app_t->caps`.
3. `gp_mode_verify_clean_install` checks that GP base mode is active and `CAP_PACK_AI_PLATFORM` is not silently installed in clean GP defaults, returning `-EEXIST` if found.
4. `gp_mode_request_switch` refuses switching to AI mode (`-ENOENT`) unless the matching optional pack is explicitly installed.

## Consequences
- Clean GP installations deterministically prevent silent AI pack installation.
