# ADR-0079: Storage Manager UI and Measured Usage Reconciliation

- Status: Accepted (Stage H / Phase U09)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
The desktop Storage Manager must present usage broken down by System, Applications, Optional Packs, User Data, Cache, and Free space derived strictly from live measured sources (`pkg_accounting_measure`, `gp_files_ui`, `image_manifest_info_t`), never hardcoded placeholder numbers.

## Decision
Define `gp_storage_ui.h` / `gp_storage_ui.c` (`gp_storage_ui_t`):
1. Queries live `pkg_accounting_measure`, user profile file byte sums, and backing volume capacity (`total_capacity_bytes`).
2. Computes exact `system_bytes`, `apps_bytes`, `optional_packs_bytes`, `user_data_bytes`, `cache_bytes`, `used_bytes`, and `free_bytes`.
3. Enforces conservation (`used_bytes + free_bytes == total_capacity_bytes`) and MiB rounding reconciliation verification (`gp_storage_ui_verify_reconciliation`).

## Consequences
- Storage breakdowns automatically stay consistent with actual file writes, app installs, and optional pack removals.
