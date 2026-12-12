# ADR-0094: AI GUI Controls and Independent Removability (I10)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Users must be able to enable/disable the AI platform, toggle local-only mode, inspect registered providers, and remove AI cleanly without impacting core OS functionality.

## Decision
Implement `ai_gui_state_t` in `kernel/include/zefite/ai/ai_gui_controls.h` and `kernel/ai/ai_gui_controls.c`. Controls synchronize with `ai_policy_ctx_t` and project `ai_provider_registry_t` into bounded `ai_gui_provider_view_t` snapshots, while `ai_gui_is_ai_removable()` affirms optionality.

## Consequences
- Positive: Core OS remains independent and functional when AI is disabled or removed.
- Negative: View snapshot is bounded by `AI_GUI_MAX_PROVIDER_VIEWS = 8`.
- Rollback: Remove `ai_gui_controls.c` from `ZEFITE_AI_SOURCES`.
