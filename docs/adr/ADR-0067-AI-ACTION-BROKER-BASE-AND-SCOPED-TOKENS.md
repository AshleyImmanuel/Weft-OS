# ADR-0067: AI Action Broker Base Schema, Scoped Tokens, and Policy Boundary

- Status: Superseded by [ADR-0136](ADR-0136-RETIRE-AI-PLATFORM.md) on 12 December 2026.
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Zefite OS supports an optional AI Assistance Platform (`CAP_PACK_AI_PLATFORM`). Any AI agent acting on OS configuration or package state must operate strictly through a typed, policy-mediated broker rather than arbitrary shell execution, using short-lived scoped tokens, dry-run preview verification, explicit user confirmation for mutating changes, and tamper-evident audit logs.

## Decision
Define `ai_broker.h` / `ai_broker.c`:

1. **Typed Operation Allow-List (No Arbitrary Shell)**: Only explicit enum opcodes `AI_ACT_QUERY_STATUS`, `AI_ACT_READ_SETTING`, `AI_ACT_PREVIEW_CAPABILITY`, `AI_ACT_INSTALL_CAPABILITY`, and `AI_ACT_REMOVE_CAPABILITY` are permitted. Any opcode >= `AI_ACT_COUNT` or reserved/arbitrary-shell attempt is denied (`-EOPNOTSUPP` / `-EPERM`). Shell metacharacters (`;`, `|`, `&`, `` ` ``, `$`, `<`, `>`, newline) in targets or parameters are rejected immediately.
2. **Short-Lived Scoped Tokens**: `ai_broker_issue_token` mints a bounded-TTL token (`<= AI_BROKER_MAX_TOKEN_TTL_SECS = 300s`), bound to an action bitmask, explicit target scope (or `"*"` for read-only queries; wildcards forbidden for mutating actions), bounded invocation budget (`max_uses`), and HMAC-SHA256 tag over canonical fields using the broker's session key.
3. **Dry-Run Link & Confirmation Gate**: Mutating actions (`INSTALL`, `REMOVE`) require both explicit `user_confirmed == true` and a prior matching dry-run preview digest, denying unconfirmed or unpreviewed mutations with `-EPERM` / `-EACCES`.
4. **Structured Audit Log**: Every granted and denied broker invocation appends an immutable entry (`seq`, `epoch`, `action`, `token_id`, `target_id`, `status_code`, `outcome_note`) to the bounded audit ring (`ai_broker_t->audit`).

## Consequences
- Compromise or prompt-injection of an AI client cannot escalate to arbitrary shell commands or unconfirmed package changes.
- Token expiration, replay exhaustion, scope mismatch, and revocation invalidate invocations immediately.
