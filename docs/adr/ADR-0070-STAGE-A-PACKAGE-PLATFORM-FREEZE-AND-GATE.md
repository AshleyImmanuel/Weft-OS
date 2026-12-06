# ADR-0070: Stage A Package Platform Freeze and General Purpose Readiness Gate

- Status: Accepted (Stage A / Phase A15 Milestone)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Phases A01 through A14 built Zefite OS's General Purpose capability architecture, declarative manifest schema, Ed25519 + SHA-256 package signing, signed repository metadata and retrieval cache, dependency/conflict resolver, dry-run preview engine, transactional install/remove with write-ahead crash recovery, update manager, handle-backed app isolation sandbox, Settings capability UI bridge, AI action broker base, and installed footprint accounting. Phase A15 freezes the Stage A schema/ABI contracts prior to Stage U hardening and GP milestone sign-off.

## Decision
1. **Contract Freeze**: Freeze `APP_CONTRACT_SCHEMA_VERSION`, `CAP_MANIFEST_SCHEMA_VERSION`, `PKG_SIG_TRUST_SCHEMA_VERSION`, `PKG_REPO_INDEX_SCHEMA_VERSION`, `PKG_TXN_JOURNAL_MAGIC` (`0x5A54584EU`), and the typed `ai_action_kind_t` allow-list (`AI_ACT_QUERY_STATUS..AI_ACT_REMOVE_CAPABILITY`). Future schema extensions require backward-compatible minor revisions or a dedicated superseding ADR.
2. **Milestone Regression Matrix (`integration_tests_stage_a_milestone`)**: Add a single consolidated regression binary exercising the complete Stage A lifecycle: app contract registration, manifest serialization/parsing, Ed25519 signing/verification, repository cache verification, dependency resolution, dry-run budgeting, transactional install/upgrade/remove/recovery, update rollback, app sandbox escape checks, Settings UI state sync, AI broker policy enforcement, and clean GP `<= 30 GB` size accounting.
3. **Phase Gate Stop**: Stop at Phase A15 for owner approval before authorizing Stage U (Hardening, Installer, Hardware & General Purpose Release Readiness).

## Consequences
- Stage A General Purpose capability packaging and isolation interfaces are frozen and continuously covered by automated CTest regression.
