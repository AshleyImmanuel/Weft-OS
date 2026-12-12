# ADR-0089: AI Provider Adapter Interface (I05)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Zefite OS AI Platform requires a provider-neutral request/response contract so cloud and local inference backends remain isolated and independently removable without modifying core policy, permission, or tool registry code.

## Decision
Define `ai_provider_registry_t`, `ai_provider_ops_t` vtable (`init`, `query`, `health_check`, `shutdown`), `ai_provider_request_t`, and `ai_provider_response_t` in `kernel/include/zefite/ai/ai_provider.h` and `kernel/ai/ai_provider.c`. Adapters register by `provider_id` and `ai_provider_kind_t` (`CLOUD` or `LOCAL`), with explicit state transitions (`REGISTERED`, `READY`, `ERROR`, `DISABLED`) and spinlock-protected dispatch.

## Consequences
- Positive: Providers can be registered, disabled, health-checked, and unregistered at runtime without affecting core OS or other adapters.
- Negative: Fixed capacity (`AI_PROVIDER_MAX_ADAPTERS = 8`) bounds concurrent registered adapters.
- Rollback: Remove `ai_provider.c` from `ZEFITE_AI_SOURCES` and `ai_provider.h` from `kernel.h`.
