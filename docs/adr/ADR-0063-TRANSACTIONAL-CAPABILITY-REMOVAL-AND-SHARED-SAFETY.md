# ADR-0063: Transactional Capability Removal and Shared-Dependency Safety

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Filesystem & Storage WG, Security Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A08 — Removal transaction

---

## 1. Context and Problem Statement

Phase A07 ([ADR-0062](ADR-0062-TRANSACTIONAL-PACKAGE-INSTALL-AND-RECOVERY-JOURNAL.md)) established atomic staged installation and write-ahead journal recovery (`pkg_txn`). Removal requires equally strong guarantees:
1. Removing a capability must delete **only** files owned by the removed capability (never files owned by retained packages or shared services).
2. Shared dependencies (`CAP_DEP_SHARED_SERVICE`, `PKG_ACTION_KEEP_SHARED`) still required by another installed capability must remain intact with their files and services running.
3. User-created data (`preserve_on_remove` / `CAP_REMOVAL_KEEP_USER_DATA`) must be preserved unless explicitly confirmed for purge.
4. Interrupted or crashed removals must roll back deterministically via `pkg_txn_recover_on_boot()`, restoring deleted files, services, and installed state.

---

## 2. Decision Specification

- Add `pkg_txn_apply_remove()` in `kernel/apps/pkg_txn_remove.c` sharing the write-ahead `pkg_txn_journal_t` and `rollback_journal_locked()` primitives via `pkg_txn_internal.h`.
- Enforce base protection (`-EPERM`), active-dependent blocks (`-EBUSY`), user-data preservation (`preserve_on_remove` / `user_data_path`), selective service stop, and crash-safe restoration of backed-up deleted files.
