# ADR-0058: Package Signature and Trusted Publisher Model

- **Status**: ACCEPTED
- **Date**: 2026-11-25
- **Deciders**: Project Owner, Antigravity Engineering Agent
- **Consulted**: Security Subsystem, Application Packaging WG, Core Architecture Team
- **Informed**: All Engineering Agents, Contributor Community
- **Relevant Phase**: A03 — Package signature model

---

## 1. Context and Problem Statement

Phase A02 defined the declarative `cap_manifest_t` schema and fail-closed structural validation ([ADR-0057](ADR-0057-CAPABILITY-MANIFEST-SCHEMA-AND-VALIDATION.md)), leaving cryptographic public-key verification and trusted publisher/repository governance to Phase A03.

Without cryptographic signature verification, trusted key lifecycle controls (expiry and revocation), and repository anti-rollback protection:
1. Tampered manifests or substituted package payloads could bypass structural schema checks if an attacker recomputes unauthenticated digests.
2. Compromised publisher keys could continue signing packages indefinitely without revocation support.
3. Stale repository metadata could be replayed to downgrade capabilities to versions with known vulnerabilities (freeze/rollback attacks).

---

## 2. Decision Drivers

1. **No Custom Cryptography**: Standardize strictly on published, peer-reviewed cryptographic specifications (`RFC 8032 Ed25519`, `FIPS 180-4 SHA-512` & `SHA-256`, `RFC 2104 HMAC-SHA-256`) verified against official RFC test vectors.
2. **Proprietary License Compatibility**: Avoid copyleft dependencies (`GPL`/`LGPL`); document candidate permissive libraries (`Monocypher` `BSD-2-Clause OR CC0-1.0`, `TweetNaCl` `Public Domain`, `BearSSL` `MIT`) in [RESEARCH_NOTE_CRYPTO_PRIMITIVES_AND_SIGNATURES.md](../research/RESEARCH_NOTE_CRYPTO_PRIMITIVES_AND_SIGNATURES.md) and implement the selected standards cleanly with zero external source dependencies.
3. **Domain Separation**: Manifest signatures and repository metadata signatures must use distinct domain prefixes (`ZEFITE-CAP-V1`, `ZEFITE-REP-V1`) so a signature over one artifact type cannot be replayed as another.
4. **Role-Separated Keyring & Revocation**: Support `ROOT`, `PUBLISHER`, and `REPO_META` key roles, validity windows (`not_before_epoch`, `not_after_epoch`), SHA-256 key fingerprints, and explicit revocation.
5. **Anti-Rollback & Payload Integrity**: Enforce monotonic repository `serial` numbers, expiry timestamps, and constant-time SHA-256 verification of owned file payloads.

---

## 3. Architectural Specification

### 3.1 Cryptographic Primitives (`kernel/lib/`)
- **`sha512.h` / `sha512.c`**: Freestanding FIPS 180-4 SHA-512 engine.
- **`ed25519.h` / `ed25519.c`**:
  - RFC 8032 Ed25519 (`ed25519_public_key`, `ed25519_sign`, `ed25519_verify`) enforcing canonical field encoding (`y < p`), canonical scalar encoding (`S < L`), and constant-time comparison (`crypto_ct_equal`).
  - RFC 2104 `hmac_sha256` built over `sha256.c`.

### 3.2 Trust Store & Repository Metadata (`kernel/apps/pkg_signature.c`)
- **`pkg_trust_store_t`**: Spinlock-protected keyring storing up to `32` trusted Ed25519 keys with role separation, SHA-256 key fingerprints, validity bounds, revocation metadata, and `min_repo_serial`.
- **`pkg_repo_metadata_t`**: Signed repository metadata (`ZREP`, v1) carrying `repo_id`, `repo_url` (`https://` or `file:///`), `publisher_id`, `channel`, monotonic `serial`, `issued_epoch`, `expires_epoch`, `package_count`, `index_sha256`, `key_id`, and `signature[64]`.
- **`pkg_sig_verify_manifest()`**: Runs `cap_manifest_validate()`, verifies trusted publisher key presence, non-revocation, role, validity window, and Ed25519 signature over `("ZEFITE-CAP-V1" || manifest_sha256)`.
- **`pkg_sig_verify_file_payload()`**: Verifies exact byte length and constant-time SHA-256 match against `cap_owned_file_t`.

---

## 4. Consequences

### Positive
- Eliminates unauthenticated manifest acceptance and cross-artifact signature replay.
- Provides a complete trust, revocation, expiry, and anti-rollback substrate for Phase A04 (repository format) and Phases A06–A09 (transactions and updates).

### Negative / Trade-offs
- Keyring capacity is fixed at `32` concurrent trusted keys (`PKG_TRUST_MAX_KEYS`) to keep memory footprint bounded without dynamic allocation.

---

## 5. Verification Plan

1. Validate `sha512`, `hmac_sha256`, and `ed25519` against official RFC 8032 Section 7.1 (`TEST 1`, `TEST 2`, `TEST 3`) and RFC 4231 (`Test Case 1`, `Test Case 2`) vectors.
2. Test valid, invalid, revoked, expired, untrusted, tampered manifest, tampered file payload, domain-confusion, and repository rollback scenarios in `tests/unit/apps/test_pkg_signature.c`.
3. Build `zefite_kernel` and run the full CTest suite with zero compiler warnings.
