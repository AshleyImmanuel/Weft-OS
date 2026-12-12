# ADR-0088: AI Dry-Run Confirmation Gate and Secret-Redacted Audit Trail

- Status: Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.
- Date: 2026-11-26
- Owner: Zefite OS Architecture
- Related phase and requirements: Phase I04, Master Plan I04, `docs/security/THREAT_MODEL_AI.md` (`A4`, `A5`, `T4`)

## Context
Even with scoped tokens and schema validation, mutating AI actions remain vulnerable to two critical hazards: (1) TOCTOU parameter/target tampering between user preview and final execution, and (2) plaintext credential or log-injection leakage into the persistent audit ring.

## Decision drivers
- Bind dry-run previews cryptographically to exact execution arguments, target, tool, risk tier, and caller UID.
- Require explicit, revocable, single-use user consent for `AI_RISK_SYSTEM_CHANGE` and `AI_RISK_HIGH_IMPACT` actions.
- Scrub sensitive credentials and control characters deterministically before storing any audit or preview string.

## Options considered
1. **Boolean `user_confirmed` flag without preview digest binding**: Rejected because post-preview parameter mutation (TOCTOU) would bypass user intent.
2. **SHA-256 preview-to-execution digest binding + 64-entry secret-redacted ring (Chosen)**: Verifies exact payload equality via `crypto_ct_equal()`, enforces single-use revocable consent, and guarantees zero plaintext secret persistence.

## Decision
Implement `kernel/include/zefite/ai/ai_audit.h` and `kernel/ai/ai_audit.c`:
1. `ai_audit_create_preview()` canonicalizes arguments (with redaction) and computes `preview_sha256` over `(caller_uid, risk_tier, tool_id, target_id, params_canonical)`.
2. `ai_audit_record_consent()` binds a single-use, time-bounded `ai_consent_record_t` to the preview's `preview_sha256` and owner `caller_uid`, revocable by the owner or `UID_ROOT` via `ai_audit_revoke_consent()`.
3. `ai_audit_verify_consent_and_consume()` mandates active unrevoked, unconsumed consent for `>= AI_RISK_SYSTEM_CHANGE` (and any `requires_confirmation` tool) and verifies `crypto_ct_equal(approved_preview_sha256, exec_digest, 32)` before marking consent consumed.
4. `ai_audit_redact_secrets()` performs case-insensitive scrubbing of `api_key=`, `apikey=`, `token=`, `secret=`, `password=`, `passwd=`, `authorization:`, `bearer `, `sk-`, `pk-`, `zfsec_`, and `x-api-key:` to `[REDACTED]` while stripping control characters (`< 0x20`, `0x7F`).
5. Bounded 64-entry ring (`AI_AUDIT_RING_CAPACITY`) records previews, consent grants/revocations, executions, and denials, queryable via `ai_audit_query_records()` and `ai_audit_query_consents()`.

## Consequences
- Any argument or target change after user confirmation fails with `-EPERM` and emits an `AI_AUDIT_DENIED` entry.
- Secrets passed into error notes, parameters, or targets are scrubbed prior to storage.

## Security and failure behavior
- Missing, revoked, or consumed consent returns `-EACCES`.
- Cross-UID consent use or preview digest mismatch returns `-EPERM`.
- Expired preview/consent returns `-ETIMEDOUT`.

## Validation plan
- Verify with `unit_tests_ai_audit` (`tests/unit/ai/test_ai_audit.c`) testing unconsented mutation denial, TOCTOU tampering, consent revocation, replay blocking, secret redaction across all 12 patterns, and 64-entry ring wrap-around.

## Rollback or reconsideration trigger
- Reconsider `AI_AUDIT_RING_CAPACITY` (`64`) if downstream `I10` UI diagnostics require deeper in-memory retention.

## Sources and provenance
- `kernel/include/zefite/lib/sha256.h`, `kernel/include/zefite/lib/ed25519.h`, `kernel/include/zefite/apps/ai_broker.h`.
- Clean-room original C17 implementation.
