# ADR-0090: Cloud Provider Adapter and Key-Ref Isolation (I06)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Cloud AI inference requires endpoint configuration, model catalog validation, rate limiting, and credential referencing without ever storing plaintext API keys in source, configuration, or logs.

## Decision
Implement `ai_cloud_adapter_ctx_t` in `kernel/include/zefite/ai/ai_cloud_adapter.h` and `kernel/ai/ai_cloud_adapter.c`. Store only an opaque `key_ref` identifier (`AI_CLOUD_KEY_REF_MAX = 64`), enforce `AI_CLOUD_AUTH_NONE` rejection (`-EPERM`), validate registered model IDs, and enforce sliding-window rate limits (`AI_CLOUD_RATE_LIMIT_MAX = 30` per `60s` window, returning `-EBUSY`). Actual network transport is stubbed in freestanding kernel mode pending userspace/TLS bridge.

## Consequences
- Positive: Plaintext keys never enter adapter context, logs, or source; rate limits and auth failures are handled deterministically.
- Negative: Freestanding kernel stub returns synthetic response until connected to TLS/network transport.
- Rollback: Unregister cloud adapter via `ai_provider_unregister` or remove `ai_cloud_adapter.c`.
