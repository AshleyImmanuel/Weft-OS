# ADR-0057: Capability Manifest Schema and Validation Subsystem

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Operating System Architecture, Application Packaging WG, Security Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A02 — Capability manifest

---

## 1. Context and Problem Statement

Phase A01 established the Native Application Contract (`app_contract_t`), semantic versioning primitives, lifecycle state machine, and checksummed IPC envelopes ([ADR-0056](ADR-0056-NATIVE-APPLICATION-CONTRACT-AND-LIFECYCLE-MODEL.md)).

To support modular operating system capabilities (General Purpose baseline, optional AI Capability Platform, and third-party feature bundles) without duplicating shared components or risking partial/corrupted state, Zefite OS requires a declarative **Capability Manifest Schema & Validation Subsystem** (`cap_manifest_t`).

As specified in the Zefite Technology Decision Document (Section 8) and Modes & Capability Architecture Specification (Section 3), every installable feature or capability pack must declare:
1. Unique reverse-DNS capability ID, semantic version, and minimum OS runtime version.
2. Pack classification (`BASE`, `OPTIONAL`, `MODE`, `AI_PLATFORM`, `DRIVER_EXT`), supported architectures, and update channel.
3. Explicit download size, installed footprint, and transaction staging space estimates.
4. Typed dependencies (`REQUIRED_RUNTIME`, `OPTIONAL_INTEGRATION`, `SHARED_SERVICE`, `MUTUALLY_EXCLUSIVE`) and explicit conflicts.
5. Scoped permission requests (filesystem, network, device, service, IPC, display, AI broker, administrative elevation, and security-boundary reboot flags).
6. Managed services with startup and restart policies plus deterministic stop ordering.
7. Owned files with roles, file modes, preservation flags, and per-file SHA-256 digests.
8. Explicit removal behavior (base protection, shared dependency retention, user-data preservation/prompting, and mode fallback target).
9. Health verification and rollback/recovery plans.
10. Publisher identity, cryptographic signature metadata, and a canonical SHA-256 manifest digest.

All external manifest inputs are untrusted and must fail closed against malformed schemas, path traversal, dependency-conflict contradictions, missing integrity digests, or unsigned payloads.

---

## 2. Decision Drivers

1. **Fail-Closed Untrusted Input Validation**: Any malformed field, traversal sequence (`..`), non-absolute owned file path, missing signature metadata, or canonical SHA-256 mismatch must be rejected with a specific error code and structured diagnostic (`cap_manifest_validation_result_t`).
2. **Unified Dependency & Conflict Model**: Distinguish all four dependency kinds required by TDD Section 8 so later phases (A05 dependency resolver, A07 install transaction, A08 removal transaction) can protect shared services from premature deletion.
3. **Mode & Storage Budget Accounting**: Keep download size, installed size, and staging size separate, and classify base OS packs (`CAP_PACK_BASE`) as protected against accidental removal.
4. **Canonical Digest Integrity**: Compute SHA-256 deterministically over structured manifest fields in fixed little-endian order rather than hashing raw in-memory structs with compiler padding.
5. **Freestanding Conformance**: Zero dynamic memory allocation, zero external libraries, zero warnings under `-Wall -Wextra`, and strict zero-emoji hygiene.

---

## 3. Architectural Specification

### 3.1 Core Schema (`cap_manifest_t`)
- **Header**: `CAP_MANIFEST_MAGIC` (`0x5A434150`, `"ZCAP"`), `CAP_MANIFEST_SCHEMA_VERSION` (`1`).
- **Identity & Compatibility**: `cap_id` (reverse-DNS), `display_name`, `description`, `version`, `min_os_version`, `pack_class`, `supported_archs` bitmask, `update_channel`.
- **Storage Estimates**: `download_size_bytes`, `installed_size_bytes`, `staging_size_bytes`.
- **Graph Edges**: Fixed-capacity `dependencies[16]` (with `cap_dep_kind_t` and version bounds) and `conflicts[16]`.
- **Security & Runtime**: `permissions` (`cap_permission_spec_t`), `services[8]` (`cap_service_entry_t`), `files[32]` (`cap_owned_file_t`).
- **Lifecycle Safety**: `removal` (`cap_removal_plan_t`), `recovery` (`cap_recovery_plan_t`), and `signature` (`cap_signature_meta_t`).

### 3.2 Validation Invariants
`cap_manifest_validate()` enforces:
- Valid magic (`CAP_MANIFEST_MAGIC`) and schema version (`CAP_MANIFEST_SCHEMA_VERSION`).
- Valid reverse-DNS `cap_id`, non-empty `display_name`/`description`, non-zero `version`, valid `pack_class`, non-zero `supported_archs`, valid `update_channel`, and `installed_size_bytes > 0`.
- Dependencies: valid IDs, no self-dependency, no duplicate IDs, valid version range (`min <= max`).
- Conflicts: valid IDs, no self-conflict, no duplicate IDs, and no contradiction with non-mutually-exclusive dependencies.
- Permissions: valid `cap_perm_scope_t` bits, valid `CAP_RIGHT_*` subset, filesystem scope requires declared paths, admin scope requires `requires_elevation = true`.
- Services: unique non-empty names, valid absolute non-traversing binary paths, valid startup/restart policies, bounded `max_restarts <= 100`.
- Owned Files: unique absolute non-traversing paths, valid mode (`<= 07777`), non-zero SHA-256 digest for executable/library/service-unit roles.
- Removal & Recovery: `CAP_PACK_BASE` must use `CAP_REMOVAL_PROTECTED_BASE`; non-empty `recovery_instructions`; non-empty target and non-zero timeout when health checks are enabled.
- Signature & Digest: non-`NONE` signature algorithm, non-empty `publisher_id` and `key_id`, non-zero timestamp, non-zero signature bytes, and exact match between `signature.manifest_sha256` and `cap_manifest_compute_digest()`.

### 3.3 Text Manifest Parser (`cap_manifest_parse_kv`)
A bounded (`<= 8192` bytes) freestanding `key=value` parser enables unit testing and tooling ingestion of untrusted manifest text without heap allocation, rejecting unknown keys, truncated records, capacity overflows, and invalid field formats.

---

## 4. Consequences

### Positive
- Establishes the single canonical capability metadata contract for Phases A03 (package signature model), A04 (repository format), A05 (dependency resolver), A06-A08 (transactions), and A11 (capability UI).
- Prevents path traversal, self-referential dependency cycles, and unsigned/tampered manifests from entering later pipeline stages.

### Negative / Trade-offs
- Fixed per-manifest bounds (`16` deps, `16` conflicts, `8` services, `32` files) bound stack/static memory usage in kernel/early-boot contexts; large multi-package bundles should decompose into sub-capabilities.

---

## 5. Verification Plan

1. Implement `kernel/include/zefite/apps/cap_manifest.h` and `kernel/apps/cap_manifest.c`.
2. Register `cap_manifest.c` in `CMakeLists.txt` (`ZEFITE_APPS_SOURCES`) and export `<zefite/apps/cap_manifest.h>` from `kernel/include/zefite/kernel.h`.
3. Add `unit_tests_cap_manifest` in `tests/unit/apps/test_cap_manifest.c` covering valid base/mode/optional manifests, version constraints, host checks, canonical digest verification, and comprehensive malformed/adversarial inputs.
4. Build `zefite_kernel` and execute the full CTest suite with zero warnings and 100% pass rate.
