# ADR-0059: Package Repository Format, Signed Index, Cache, and Retrieval

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Application Packaging WG, Security Subsystem, Networking Subsystem
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A04 — Package repository format

---

## 1. Context and Problem Statement

Phase A02 ([ADR-0057](ADR-0057-CAPABILITY-MANIFEST-SCHEMA-AND-VALIDATION.md)) defined capability manifests (`cap_manifest_t`), and Phase A03 ([ADR-0058](ADR-0058-PACKAGE-SIGNATURE-AND-TRUST-MODEL.md)) established Ed25519 trust stores and signed repository root metadata (`pkg_repo_metadata_t` carrying `index_sha256`, `serial`, `issued_epoch`, and `expires_epoch`).

To enable dependency resolution (Phase A05), transaction previews (Phase A06), and safe package installation/updates (Phases A07–A09), Zefite OS requires a formal **Package Repository Index Format, Cache, and Retrieval Subsystem** (`pkg_repo`) that defines:
1. Canonical repository index schema (`pkg_repo_index_t`) bound cryptographically to `pkg_repo_metadata_t`.
2. Versioned serialization and fail-closed parsing for untrusted repository indexes (`index.zrix`).
3. Content-addressed retrieval and local cache semantics with explicit handling of missing, corrupt, stale, expired, and rolled-back indexes.
4. Atomic cache-commit guarantees so failed refreshes never clobber previously verified repository state.

---

## 2. Decision Drivers

1. **Cryptographic Binding**: Every repository index (`ZRIX` v1) must match the signed `pkg_repo_metadata_t.index_sha256`, `serial`, `repo_id`, `channel`, and `package_count` before any entry becomes visible to callers.
2. **Path Safety**: Package archive relative paths (`archive_rel_path`) must be strictly validated against leading slashes, backslashes, `..` traversal segments, and control characters.
3. **Cache Integrity & Atomic Refresh**: Cached indexes and payloads are validated on read. A corrupted cache entry is automatically evicted and re-fetched, and an invalid/corrupt/stale/rolled-back refresh never overwrites a previously valid cached index.
4. **Transport Agnosticism**: Retrieval uses a clean `pkg_repo_transport_t` callback contract so local VFS (`file:///`) repositories and future HTTPS clients share identical verification and caching semantics.
5. **Freestanding Bounds**: Fixed-capacity arrays and zero heap allocations in kernel/core paths, zero compiler warnings under `-Wall -Wextra`, and zero emojis.

---

## 3. Architectural Specification

### 3.1 Repository Index (`pkg_repo_index_t`)
- **Header**: `PKG_REPO_INDEX_MAGIC` (`0x5A524958U`, `"ZRIX"`), `PKG_REPO_INDEX_SCHEMA_VERSION` (`1U`), `repo_id`, `channel`, `serial`, `issued_epoch`, `expires_epoch`, `entry_count`.
- **Entry (`pkg_repo_entry_t`)**: `cap_id`, `display_name`, `publisher_id`, `version`, `min_os_version`, `pack_class`, `supported_archs`, `download_size_bytes`, `installed_size_bytes`, `staging_size_bytes`, `archive_rel_path`, `archive_sha256`, and `manifest_sha256`.
- **Canonical Digest**: `pkg_repo_index_compute_digest()` computes little-endian SHA-256 over the index header and all entries.

### 3.2 Cache, Staleness, and Failure Semantics (`pkg_repo_cache_t`)
- **Missing Index**: Returns `-ENOENT` when no cached index exists and no transport or upstream index is available.
- **Corrupt Index**: Malformed syntax, bad magic, schema mismatch, traversal path, duplicate `(cap_id, version, arch)` entry, `package_count` mismatch, or `index_sha256` mismatch returns `-EBADMSG` / `-EINVAL` / `-EILSEQ` and preserves prior valid cache state.
- **Stale / Expired Index**: `current_epoch > expires_epoch` or cache age exceeding `cache_ttl_seconds` returns `-ETIMEDOUT` when freshness is enforced.
- **Content-Addressed Retrieval**: `pkg_repo_retrieve_package()` verifies exact byte count (`download_size_bytes`) and constant-time SHA-256 (`archive_sha256`) before caching or returning a package archive.

---

## 4. Consequences

### Positive
- Separates index parsing/serialization (`pkg_repo_index.c`) from cache & retrieval (`pkg_repo_cache.c`) for clean modularity.
- Guarantees untrusted mirrors or corrupted cache files cannot supply unverified payloads or downgrade package views.

### Negative / Trade-offs
- Fixed static bounds (`PKG_REPO_MAX_ENTRIES = 64`, `PKG_CACHE_MAX_PAYLOAD_BYTES = 16384` per in-memory cache slot) bound early-phase memory use; large streaming archives in user space will stream through VFS staging files in Phase A07.

---

## 5. Verification Plan

1. Implement `kernel/include/zefite/apps/pkg_repo.h`, `kernel/apps/pkg_repo_index.c`, and `kernel/apps/pkg_repo_cache.c`.
2. Register new files in `CMakeLists.txt`, `kernel/include/zefite/kernel.h`, and `tests/unit/apps/CMakeLists.txt`.
3. Add `tests/unit/apps/test_pkg_repo.c` covering round-trip serialization, missing index, corrupt/tampered index, stale/expired index, rollback preservation, cache hit/eviction, and package retrieval verification.
4. Build `zefite_kernel` and pass 100% of CTest targets with zero warnings.
