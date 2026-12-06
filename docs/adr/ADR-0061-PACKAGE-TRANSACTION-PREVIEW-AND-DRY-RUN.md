# ADR-0061: Package Transaction Preview and Dry-Run Accounting

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Size & Hygiene WG, Settings UI Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A06 — Transaction preview

---

## 1. Context and Problem Statement

Phase A05 ([ADR-0060](ADR-0060-CAPABILITY-GRAPH-AND-DEPENDENCY-RESOLVER.md)) computes dependency-ordered install and removal plans (`pkg_resolution_plan_t`). Before executing any mutating transaction (Phases A07–A08) or displaying confirmation dialogs in Settings or CLI (Phase A11), Zefite OS must present an accurate, deterministic **Transaction Preview** (`pkg_transaction_preview_t`) without modifying any installed state, repository cache, or filesystem state.

As required by `Zefite_OS_Modes_and_Capabilities_Architecture_v1.0.docx` and `SIZE_BUDGETS_AND_CODE_HYGIENE.md`:
1. Users must see exact download size, installed-footprint delta, peak staging space, affected services, requested permissions, reboot requirements, and user-data retention prompts prior to confirmation.
2. General Purpose base footprint changes (`base_delta_bytes`) must be accounted separately from optional capability pack deltas (`optional_pack_delta_bytes`).
3. Insufficient disk space (`available_disk_bytes < peak_required_free_bytes`) or base-ceiling violations must fail closed (`-ENOSPC`) while still reporting the computed space numbers for diagnostic presentation.

---

## 2. Decision Drivers

1. **Zero State Mutation**: Preview APIs accept `const pkg_resolver_universe_t *` and perform zero mutations on the universe, trust store, repository cache, or VFS.
2. **Deterministic Output & Canonical Digest**: Identical universe + target inputs always produce identical step ordering, byte deltas, summary text, and canonical `preview_sha256`.
3. **Separate Base vs Optional Pack Accounting**: Tracks `base_delta_bytes` against `gp_base_ceiling_bytes` separately from `optional_pack_delta_bytes`.
4. **Full Permission & Service Transparency**: Aggregates `combined_perm_scopes`, `combined_cap_rights`, `requires_elevation`, `requires_reboot`, `requires_user_data_prompt`, and deduplicated service names across all mutating steps.

---

## 3. Architectural Specification

- **`pkg_preview_install()` / `pkg_preview_remove()`**: Invokes `pkg_resolver_plan_install()` / `pkg_resolver_plan_remove()`, enriches each step from its manifest (`cap_manifest_t`), computes disk headroom (`total_download_bytes + peak_staging_bytes + max(0, total_installed_delta_bytes)`), aggregates permissions/services/prompts, seals `preview_sha256`, and validates budget constraints.
- **`pkg_preview_format_summary()`**: Formats a deterministic human-readable transaction summary without emojis or hidden state.

---

## 4. Verification Plan

1. Implement `kernel/include/zefite/apps/pkg_preview.h` and `kernel/apps/pkg_preview.c`.
2. Add `tests/unit/apps/test_pkg_preview.c` verifying universe immutability (SHA-256 of universe before == after), deterministic `preview_sha256` and summary formatting, disk-budget & GP-ceiling enforcement, separate base/optional accounting, permission/service aggregation, and removal prompts.
3. Build `zefite_kernel` and run the full CTest matrix with zero compiler warnings.
