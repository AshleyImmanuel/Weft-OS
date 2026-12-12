# ADR-0093: Interim Secret Storage Integration (I09)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
AI provider credentials require access-controlled, lockable storage in kernel memory with UID ownership checks, TTL expiration, and SHA-256 integrity digests, avoiding plaintext secrets in logs, configs, or source.

## Decision
Implement `ai_secret_store_t` in `kernel/include/zefite/ai/ai_secret_store.h` and `kernel/ai/ai_secret_store.c`. Store entries encrypted with a 32-byte unlocked session key (prototype XOR stream cipher, documented interim pending hardware-backed/AEAD keystore), enforce lock state (`-EPERM`), UID ownership (`-EPERM`), and TTL expiry (`-ETIMEDOUT`).

## Consequences
- Positive: Clear lock/unlock, ownership, and expiry semantics with zero plaintext in logs/repo.
- Negative: Prototype XOR obfuscation is an interim mechanism and not equivalent to AEAD (AES-GCM/ChaCha20-Poly1305); disclosed as prototype limitation.
- Rollback: Lock or zeroize store and remove `ai_secret_store.c`.
