# ADR-0092: Per-Task Model and Provider Selection (I08)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Users need to bind preferred providers and models per task kind (`GENERAL`, `CODE_ASSIST`, `TEXT_SUMMARY`, `TRANSLATION`, `ANALYSIS`) and UID without embedding secrets in preference records.

## Decision
Implement `ai_model_select_ctx_t` in `kernel/include/zefite/ai/ai_model_select.h` and `kernel/ai/ai_model_select.c`. Preferences store `(user_uid, task_kind, provider_id, model_id, max_tokens, temperature_tenths)` with fallback to explicit defaults and `-ENOENT` when unconfigured.

## Consequences
- Positive: Clean per-user, per-task routing with zero secret material in preference state.
- Negative: Fixed capacity (`AI_SELECT_MAX_PREFS = 16`).
- Rollback: Remove `ai_model_select.c` from `ZEFITE_AI_SOURCES`.
