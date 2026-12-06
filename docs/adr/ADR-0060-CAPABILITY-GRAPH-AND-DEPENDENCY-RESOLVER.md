# ADR-0060: Capability Graph and Dependency Resolver

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Core Architecture Team, Security Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A05 — Dependency resolver

---

## 1. Context and Problem Statement

Phases A02–A04 established declarative capability manifests (`cap_manifest_t`), Ed25519 trust verification (`pkg_sig`), and signed repository indexes (`pkg_repo`).

Before previewing transactions (Phase A06) or mutating system state during install/remove operations (Phases A07–A08), Zefite OS requires a deterministic **Capability Graph and Dependency Resolver** (`pkg_resolver`) that computes ordered install and removal plans while enforcing TDD Section 8 invariants:
1. Distinguish all four dependency kinds: `REQUIRED_RUNTIME`, `OPTIONAL_INTEGRATION`, `SHARED_SERVICE`, and `MUTUALLY_EXCLUSIVE`.
2. Protect base OS capabilities (`CAP_PACK_BASE` / `CAP_REMOVAL_PROTECTED_BASE`) from removal.
3. Never delete a shared service or dependency still needed by another remaining installed capability.
4. Detect and reject dependency cycles, missing capabilities, incompatible host architectures/OS versions, unsatisfiable version constraints, and mutual conflicts before any disk or service mutation occurs.

---

## 2. Decision Drivers

1. **Deterministic Topological Ordering**: Installs order dependencies before dependents; removals order dependents before dependencies.
2. **Fail-Closed Cycle & Conflict Detection**: Three-color DFS (`UNVISITED`, `VISITING`, `VISITED`) rejects cycles with `-EDEADLK`; bidirectional conflict checks and `MUTUALLY_EXCLUSIVE` edges fail with `-EEXIST` / `-EPERM`.
3. **Multi-Constraint Candidate Selection**: When multiple capabilities depend on the same target with different version bounds, the resolver selects the highest compatible candidate satisfying all active constraints, or fails with `-EPROTONOSUPPORT` if unsatisfiable.
4. **Shared-Service Reference Safety**: Removal marks still-referenced shared services and explicitly installed dependencies as `PKG_ACTION_KEEP_SHARED` rather than removing them.
5. **Freestanding & Modular**: Fixed-capacity graph structures (`PKG_RESOLVER_MAX_INSTALLED = 32`, `PKG_RESOLVER_MAX_CANDIDATES = 64`), zero heap allocation, split cleanly across `pkg_resolver.c` (universe & constraint helpers) and `pkg_resolver_plan.c` (install/remove solvers).

---

## 3. Architectural Specification

- **Universe (`pkg_resolver_universe_t`)**: Holds installed capability records (`explicitly_installed` flag + manifest), available candidate manifests, and target host (`host_arch`, `host_os_ver`).
- **Plan (`pkg_resolution_plan_t`)**: Emits ordered `pkg_plan_step_t` records (`PKG_ACTION_INSTALL`, `PKG_ACTION_UPGRADE`, `PKG_ACTION_REMOVE`, `PKG_ACTION_KEEP_SHARED`, `PKG_ACTION_SKIP_OPTIONAL`) along with aggregate `total_download_bytes`, `total_installed_delta_bytes`, `total_staging_bytes`, and structured failure diagnostics (`status_code`, `conflict_cap_id`, `detail`).

---

## 4. Verification Plan

1. Implement `kernel/include/zefite/apps/pkg_resolver.h`, `kernel/apps/pkg_resolver.c`, and `kernel/apps/pkg_resolver_plan.c`.
2. Add `tests/unit/apps/test_pkg_resolver.c` covering transitive topological resolution, optional integration skip/accept, shared service preservation across removals, cycle detection, bidirectional conflicts, version constraint intersection, base protection, and footprint accounting.
3. Build `zefite_kernel` and run the full CTest suite with zero warnings and 100% pass rate.
