# ADR-0091: Local Model Adapter and No-Cloud-Fallback Invariant (I07)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Local-only mode requires that local inference requests never silently fall back to cloud providers when the local runtime is unavailable or a model is not loaded.

## Decision
Implement `ai_local_adapter_ctx_t` in `kernel/include/zefite/ai/ai_local_adapter.h` and `kernel/ai/ai_local_adapter.c`. Enforce `cloud_fallback_blocked = true` at initialization, return `-EOPNOTSUPP` when `runtime_available` is false, `-ENOENT` for unknown models, and `-EAGAIN` when a model is not loaded.

## Consequences
- Positive: Strict offline/local-only guarantee with zero implicit cloud egress.
- Negative: Requests fail explicitly when local runtime or model weights are absent.
- Rollback: Remove `ai_local_adapter.c` from `ZEFITE_AI_SOURCES`.
