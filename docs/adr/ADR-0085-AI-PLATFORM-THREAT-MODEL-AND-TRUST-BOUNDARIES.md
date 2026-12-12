# ADR-0085: AI Platform Threat Model, Five Risk Tiers, and Trust Boundaries

- Status: Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.
- Date: 2026-11-26
- Owner: Zefite OS Architecture
- Related phase and requirements: Phase I01, Master Plan I01, `PRODUCT_INVARIANTS` #5/#11, `docs/security/THREAT_MODEL_AI.md`

## Context
Zefite OS Stage I introduces an optional AI Assistance Platform (`CAP_PACK_AI_PLATFORM`) layered atop the A12 `ai_broker` primitive. Before adding provider adapters, permission engines, or AI-triggered OS actions, the system requires a formal threat model and a freestanding kernel policy enforcement layer (`ai_policy.h` / `ai_policy.c`) defining risk tiers, trust boundaries, and input/output sanitization invariants.

## Decision drivers
- Maintain optionality and 100% General Purpose OS operation when AI is disabled or removed.
- Eliminate prompt-injection escalation paths (arbitrary shell execution, metacharacters, `..` traversal, self-authorization).
- Enforce strict local-only / no-cloud-fallback boundaries when requested by policy.
- Comply with freestanding C17 zero-stdlib and zero-dynamic-allocation rules.

## Options considered
1. **Rely solely on `ai_broker.c` (`A12`) checks**: Rejected because `A12` lacks a 5-tier risk matrix, trust-zone labeling, local-only cloud blocking, prompt-injection pattern checks, and untrusted output ANSI/control sanitization.
2. **Dedicated freestanding `ai_policy` module backed by `THREAT_MODEL_AI.md` (Chosen)**: Provides explicit 5-tier risk classification, 5 trust boundaries (`T1`-`T5`), strict input/identifier validation, and untrusted output sanitization reusable by `I02`-`I12`.

## Decision
1. Publish `docs/security/THREAT_MODEL_AI.md` specifying assets `A1`-`A6`, trust boundaries `T1`-`T5`, adversaries `ADV-1`-`ADV-4`, 5-tier risk matrix, misuse cases `MU-01`-`MU-10`, and explicit prototype limitations.
2. Implement `kernel/include/zefite/ai/ai_policy.h` and `kernel/ai/ai_policy.c` defining:
   - Five `ai_risk_tier_t` classes (`AI_RISK_READ_ONLY`, `AI_RISK_LOW_IMPACT`, `AI_RISK_SYSTEM_CHANGE`, `AI_RISK_HIGH_IMPACT`, `AI_RISK_DISALLOWED`), failing closed to `-EOPNOTSUPP` on `AI_RISK_DISALLOWED` or out-of-range values.
   - Five `ai_trust_zone_t` zones (`AI_TRUST_UNTRUSTED_TEXT`..`AI_TRUST_KERNEL_POLICY`), rejecting `AI_TRUST_CLOUD_ADAPTER` under `local_only_enforced` (`-EACCES`) and rejecting self-authorization from `<= AI_TRUST_LOCAL_ADAPTER` (`-EACCES`).
   - Exact `"*"` wildcard allowed ONLY for `AI_RISK_READ_ONLY`; partial globs (`*`, `?`), shell metacharacters, control bytes, `..` path traversal, and prompt-injection markers rejected with `-EPERM`.
   - `ai_policy_sanitize_untrusted_text()` stripping ANSI escape sequences and control bytes cleanly in caller-owned buffers.

## Consequences
- All Stage I modules share one authoritative risk taxonomy and boundary-checking primitive.
- Read-only `ai_broker` wildcard queries (`"*"`) remain backward-compatible with `A12`, while all mutating or partial-glob wildcards are blocked.

## Security and failure behavior
- Uninitialized `ai_policy_ctx_t` returns `-EINVAL`.
- Disabled AI platform returns `-EACCES`.
- Any metacharacter, NUL-truncation mismatch, traversal, or prompt-injection indicator returns `-EPERM` and increments audit counters under `spinlock_t`.

## Validation plan
- Verify with `unit_tests_ai_policy` (`tests/unit/ai/test_ai_policy.c`) exercising all 5 tiers, trust boundaries, local-only cloud blocking, metacharacter/traversal/injection rejection, and ANSI/control sanitization.

## Rollback or reconsideration trigger
- Reconsider if `I05`-`I11` introduces new non-broker risk categories requiring finer sub-tier granularity.

## Sources and provenance
- `kernel/include/zefite/apps/ai_broker.h`, `kernel/apps/ai_broker.c`, `docs/adr/ADR-0067-AI-ACTION-BROKER-BASE-AND-SCOPED-TOKENS.md`.
- Clean-room original C17 implementation.
