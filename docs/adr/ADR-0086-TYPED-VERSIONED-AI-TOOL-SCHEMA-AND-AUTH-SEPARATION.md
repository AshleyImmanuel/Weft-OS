# ADR-0086: Typed Versioned AI Tool Schema (ZAB) and Inference/Authorization Separation

- Status: Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.
- Date: 2026-11-26
- Owner: Zefite OS Architecture
- Related phase and requirements: Phase I02, Master Plan I02, `docs/security/THREAT_MODEL_AI.md` (`T2`, `T3`)

## Context
Model providers (`I05`-`I07`) produce untrusted structured tool calls. Passing raw model proposals directly into `ai_broker_execute` risks schema drift, unvalidated parameter injection, and type confusion between untrusted inference outputs and kernel-authorized execution requests.

## Decision drivers
- Enforce strict compile-time and runtime type separation between inference proposals and kernel authorization context.
- Version and magic-tag all tool descriptors and proposals (`ZAB1`, schema v1.0) so malformed or stale protocols fail closed with `-EBADMSG`.
- Bridge seamlessly to `A12` `ai_broker_t` while reserving extensibility (`broker_action = AI_ACT_COUNT`) for future `I11` tools.

## Options considered
1. **Extend `ai_action_request_t` directly with provider strings**: Rejected because mixing untrusted proposal fields with `user_confirmed`/`token_id` weakens trust-boundary enforcement.
2. **Separate `ai_tool_proposal_t`, `ai_tool_auth_ctx_t`, and HMAC-sealed `ai_zab_validated_call_t` (Chosen)**: Guarantees proposals cannot carry auth state and validated calls cannot be forged outside `ai_tool_registry_validate_proposal()`.

## Decision
Implement `kernel/include/zefite/ai/ai_tool_registry.h` and `kernel/ai/ai_tool_registry.c`:
1. `AI_TOOL_ZAB_MAGIC` (`0x5A414231U`) and `AI_TOOL_SCHEMA_VERSION_MAJOR` (`1U`) checked on every registration and proposal validation (`-EBADMSG` on mismatch).
2. Typed parameter descriptors (`AI_PARAM_TYPE_IDENT`, `AI_PARAM_TYPE_PATH`, `AI_PARAM_TYPE_UINT64`, `AI_PARAM_TYPE_BOOL`, `AI_PARAM_TYPE_ENUM`) enforcing required fields, unknown/duplicate key rejection, integer bounds (`-ERANGE`), leading-`/` path checks, and `ai_policy` metachar/traversal rules.
3. Strict allowlist (`AI_TOOL_MAX_TOOLS = 24`) registering 5 built-in ZAB tools (`zab.status.query`, `zab.settings.read`, `zab.cap.preview`, `zab.cap.install`, `zab.cap.remove`) and forbidding `AI_RISK_DISALLOWED` tool registration (`-EPERM`).
4. `ai_zab_validated_call_t` sealed with per-registry `hmac_sha256` and verified via `crypto_ct_equal` before constructing `ai_action_request_t` with kernel-supplied `ai_tool_auth_ctx_t`.

## Consequences
- Untrusted provider adapters can only emit `ai_tool_proposal_t` and cannot populate `token_id`, `user_confirmed`, or `has_preview_ack`.
- `I11` can register new typed ZAB tools using `broker_action = AI_ACT_COUNT` without altering `ai_broker.h` ABI.

## Security and failure behavior
- Unregistered tools return `-ENOENT`; disabled allowlist entries return `-EACCES`; forged `ai_zab_validated_call_t` returns `-EPERM` or `-EBADMSG`.

## Validation plan
- Verify with `unit_tests_ai_tool_registry` (`tests/unit/ai/test_ai_tool_registry.c`) covering schema mismatch, disallowed tool registration, typed param validation, forged validated-call rejection, and end-to-end `ai_broker_execute`.

## Rollback or reconsideration trigger
- Reconsider `AI_TOOL_MAX_TOOLS` or `AI_TOOL_MAX_PARAMS` static bounds if `I11` requires more than 24 tools or 6 parameters per tool.

## Sources and provenance
- `kernel/include/zefite/apps/ai_broker.h`, `kernel/include/zefite/lib/ed25519.h`, `kernel/include/zefite/ai/ai_policy.h`.
- Clean-room original C17 implementation.
