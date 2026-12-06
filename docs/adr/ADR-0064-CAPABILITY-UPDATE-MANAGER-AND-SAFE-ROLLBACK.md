# ADR-0064: Capability Update Manager and Safe Rollback Integration

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Security Subsystem, Recovery Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A09 — Update manager

---

## 1. Context and Problem Statement

Combining signed repository indexes (Phase A04), dependency resolution (Phase A05), dry-run accounting (Phase A06), and journaled transactions (Phase A07), Zefite OS requires an **Update Manager** (`pkg_update`) that checks for compatible capability upgrades, stages them safely, validates health checks, and rolls back automatically on bad updates or simulated power loss.

---

## 2. Decision Specification

- **`pkg_update_check()`**: Verifies repository freshness/integrity (`pkg_repo_cache_check_index_freshness`), compares installed capability versions against compatible repository entries (`host_arch`, `min_os_version`), and reports available upgrades.
- **`pkg_update_apply()`**: Applies targeted or batch updates through `pkg_txn_apply_install()` with Ed25519 verification, payload digest checks, health-check enforcement, and automatic/boot-time rollback on bad updates or power-loss faults.
