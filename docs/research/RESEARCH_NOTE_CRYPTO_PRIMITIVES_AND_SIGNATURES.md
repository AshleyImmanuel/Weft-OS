# Research Note — Cryptographic Primitives & Package Signature Library Review

- Phase ID: A03
- Date: 2026-11-25
- Problem statement: Select proven, license-compatible cryptographic primitives for package and repository signature verification in a freestanding proprietary microkernel (`Zefite`) without inventing custom cryptography.

## Sources
| Source / Document | URL or Identifier | Access Date | License Notes |
|---|---|---|---|
| IETF RFC 8032 (EdDSA: Ed25519) | https://datatracker.ietf.org/doc/html/rfc8032 | 2026-11-25 | IETF Standard (public specification) |
| NIST FIPS 180-4 (SHA-256 / SHA-512) | NIST FIPS PUB 180-4 | 2026-11-25 | U.S. Federal Standard (public specification) |
| IETF RFC 2104 & RFC 4231 (HMAC-SHA-256) | https://datatracker.ietf.org/doc/html/rfc4231 | 2026-11-25 | IETF Standard (public specification) |
| Monocypher 4.x Documentation | https://monocypher.org/ | 2026-11-25 | Dual-licensed `BSD-2-Clause OR CC0-1.0` |
| TweetNaCl / BearSSL / MbedTLS / libsodium | Upstream license manifests | 2026-11-25 | Public Domain / MIT / Apache-2.0 / ISC |

## Concepts Learned
1. **Ed25519 (RFC 8032)**:
   - Deterministic Schnorr-style signatures over twisted Edwards curve `-x^2 + y^2 = 1 + d*x^2*y^2` modulo `p = 2^255 - 19`, using SHA-512 for key expansion and challenge generation (`k = SHA-512(R || A || M) mod L`).
   - Fixed small sizes: 32-byte seed, 32-byte public key, 64-byte signature.
   - Verification checks canonical encoding, `S < L` to prevent signature malleability, valid curve membership, and constant-time comparison of `[S]B - [k]A` against `R`.
2. **HMAC-SHA-256 (RFC 2104) & Constant-Time Comparison**:
   - Standard keyed hash construction `H((K' ^ opad) || H((K' ^ ipad) || m))` building directly on Zefite's existing `sha256` engine.
   - Constant-time byte equality (`crypto_ct_equal`) prevents timing side-channels when comparing digests, tags, or encoded curve points.
3. **Trust Store & Anti-Rollback Metadata**:
   - Key rotation and compromise containment require key IDs (`key_id`), validity intervals (`not_before_epoch`, `not_after_epoch`), explicit key revocation flags, and monotonic repository serial numbers to block freeze/rollback attacks.

## Library & License Review
| Candidate | Primitives | Footprint / Deps | License | Compatibility with Zefite `LICENSE` |
|---|---|---|---|---|
| **Monocypher 4.x** | Ed25519 (BLAKE2b / optional SHA-512), X25519 | Single `.c/.h`, zero heap | `BSD-2-Clause OR CC0-1.0` | Compatible (permissive; notice required if BSD chosen) |
| **TweetNaCl** | Ed25519 (SHA-512) | Single `.c/.h`, zero heap | Public Domain | Compatible (unmaintained upstream; non-standard RNG hook) |
| **BearSSL** | RSA, ECDSA P-256, SHA-2 | Modular C, zero heap | MIT | Compatible (larger code surface for RSA/ASN.1) |
| **MbedTLS** | RSA, ECDSA, EdDSA | Large multi-file tree | Apache-2.0 | Compatible but heavy for freestanding core |
| **GPL/LGPL libs** | Various | Dynamic/static issues | GPL / LGPL | Incompatible with proprietary static kernel builds |
| **Independent RFC 8032 + FIPS 180-4 + RFC 2104** | Ed25519 (SHA-512), SHA-512, SHA-256, HMAC-SHA-256 | Minimal freestanding C, zero external deps | Original Zefite implementation from open RFC specs | 100% compatible; zero third-party source dependency |

## Independent Zefite Design Proposal
- Implement **FIPS 180-4 SHA-512** (`kernel/lib/sha512.c`), **RFC 8032 Ed25519** (`kernel/lib/ed25519.c`), and **RFC 2104 HMAC-SHA-256** cleanly from the published standards, verified byte-for-byte against official RFC 8032 Section 7.1 and RFC 4231 test vectors.
- Expose a clean verification abstraction in `kernel/apps/pkg_signature.c` (`pkg_trust_store_t`, `pkg_repo_metadata_t`) so an audited external backend such as Monocypher (`BSD-2-Clause OR CC0-1.0`) could also be plugged in later without changing callers.
- Enforce strict fail-closed verification: canonical SHA-256 manifest digest binding, domain-separated Ed25519 signing, key revocation, key expiry, repository anti-rollback serial checks, and per-file SHA-256 verification.

## Tests Needed
- Official RFC 8032 Section 7.1 TEST 1, TEST 2, TEST 3 vectors (public key derivation, deterministic signing, verification).
- Official RFC 4231 Test Cases 1 and 2 for HMAC-SHA-256.
- Valid signed manifest & repository metadata acceptance.
- Invalid signature, wrong publisher/key ID, revoked key, expired key, tampered manifest field, tampered file payload, and rolled-back repository serial rejection.

## Outcome
- Decision: Standardize on RFC 8032 Ed25519 + FIPS 180-4 SHA-512/SHA-256 + RFC 2104 HMAC-SHA-256.
- Owner approval required: Security review gate at Phase A03 completion.
- No source code copied or adapted into Zefite: YES
