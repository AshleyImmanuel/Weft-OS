# ADR-0087: AI Risk-Class Permission Engine and Segment-Bounded Scope Enforcement

- Status: Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.
- Date: 2026-11-26
- Owner: Zefite OS Architecture
- Related phase and requirements: Phase I03, Master Plan I03, `docs/security/THREAT_MODEL_AI.md` (`T4`)

## Context
`A12` `ai_broker` validates HMAC-signed scoped tokens against target strings but does not bind caller `uid_t` (`identity.h`), enforce live identity rights, match segment-bounded path scopes, or verify token bindings in constant time (`crypto_ct_equal`).

## Decision drivers
- Prevent cross-UID token replay and privilege escalation above caller `identity.h` rights.
- Eliminate scope prefix confusion (e.g., `/home/alice/doc` matching `/home/alice/documents`) and ban all wildcards (`*`, `?`, `..`) on mutating risk tiers (`>= AI_RISK_LOW_IMPACT`).
- Bind permission grants cleanly to `ai_broker_t` tokens with unified grant and UID revocation.

## Options considered
1. **Modify `ai_broker_t` structs directly**: Rejected to preserve `A12` frozen ABI compatibility and keep all 106 baseline tests intact.
2. **Layer `ai_perm_engine` (`I03`) atop `identity.h` and `ai_broker.h` (Chosen)**: Enforces UID binding, live rights, segment-bounded scopes, budgets, TTLs, and `crypto_ct_equal` token binding while synchronizing revocations into `ai_broker_t`.

## Decision
Implement `kernel/include/zefite/ai/ai_perm_engine.h` and `kernel/ai/ai_perm_engine.c`:
1. Bind every `ai_perm_grant_t` to `uid_t caller_uid`, checking `identity_lookup_uid()` (`-ENOENT`) and `identity_has_rights()` (`-EPERM`) both at grant issuance and at every preview/consumption check.
2. Enforce `AI_PERM_MAX_TTL_SECS` (`300`s) ceiling, monotonic `[issued_epoch, expires_epoch]` bounds (`-ETIMEDOUT`), and positive `max_invocations` budgets (`-EACCES` when exhausted).
3. Enforce `ai_perm_scope_matches()` rejecting `*`, `?`, and `..` on `>= AI_RISK_LOW_IMPACT`, permitting exact `"*"` solely for `AI_RISK_READ_ONLY`, and requiring `/` segment boundaries on absolute path prefixes.
4. Bind grants to `ai_broker_t` scoped tokens via SHA-256 binding digests verified with `crypto_ct_equal()`, and cascade `ai_perm_revoke_grant()` / `ai_perm_revoke_uid()` into `ai_broker_revoke_token()`.

## Consequences
- Unprivileged callers (`UID_USER`) are blocked at grant issuance and execution from `AI_RISK_SYSTEM_CHANGE` and `AI_RISK_HIGH_IMPACT` operations.
- Revoking a user or grant immediately invalidates both permission-engine state and bound broker tokens.

## Security and failure behavior
- Unknown UIDs return `-ENOENT`; insufficient rights, cross-UID replay, scope mismatch, and forged token bindings return `-EPERM`; expired grants return `-ETIMEDOUT`; revoked or exhausted grants return `-EACCES`.

## Validation plan
- Verify with `unit_tests_ai_perm_engine` (`tests/unit/ai/test_ai_perm_engine.c`) testing UID rights, wildcard bans, path segment boundaries, TTL/budget limits, forged token binding, and cascading revocation.

## Rollback or reconsideration trigger
- Reconsider `AI_PERM_MAX_GRANTS` (`32`) if multi-user concurrent sessions exceed 32 active AI permission grants.

## Sources and provenance
- `kernel/include/zefite/identity.h`, `kernel/include/zefite/apps/ai_broker.h`, `kernel/include/zefite/lib/ed25519.h`.
- Clean-room original C17 implementation.
