# ADR-0095: AI Usability Scenario Smoke Test (I11)

## Status
Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.

## Context
Stage I requires an end-to-end smoke test verifying that all AI platform subsystems initialize coherently, interoperate, and uphold removability.

## Decision
Implement `ai_usability_report_t` and `ai_usability_run_smoke_test()` in `kernel/include/zefite/ai/ai_usability.h` and `kernel/ai/ai_usability.c`, accompanied by `tests/unit/ai/test_ai_usability.c` and `tests/integration/test_ai_usability.c`.

## Consequences
- Positive: Deterministic 9-check verification of policy, providers, model selection, secret store, GUI, audit, permissions, tools, and removability.
- Negative: Tests kernel-side contracts in host-test mode.
- Rollback: Remove `ai_usability.c` and associated tests.
