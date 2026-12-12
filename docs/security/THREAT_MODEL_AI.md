# Zefite OS AI Assistance Platform Threat Model (`THREAT_MODEL_AI`)

Historical threat model for the retired platform. [Retirement decision](../adr/ADR-0136-RETIRE-AI-PLATFORM.md)

## 1. Document Metadata and Scope
- Version: 1.0
- Date: 2026-11-26
- Applicable Phases: Stage I (`I01` through `I12`, Optional Capability Pack `CAP_PACK_AI_PLATFORM`)
- Governing ADRs: `ADR-0067`, `ADR-0085`, `ADR-0086`, `ADR-0087`, `ADR-0088`
- Core Invariants:
  - AI assistance is strictly optional, removable, and provider-independent (`CAP_PACK_AI_PLATFORM`).
  - General Purpose OS (`GP_PROFILE_GENERAL_PURPOSE`) must operate 100% cleanly when AI is disabled or removed.
  - Zero privileged backdoors: AI proposals are untrusted data and can never execute arbitrary shell commands, touch raw kernel memory/disks, or self-authorize privilege escalation.

---

## 2. Protected Assets (`A1`-`A6`)

| Asset ID | Asset Description | Primary Protection Mechanism |
|---|---|---|
| `A1` | User files and directories (`gp_files_ui`, `app_sandbox` FS roots) | Segment-bounded target scopes (`ai_perm_scope_matches`), path traversal (`..`) ban, typed `AI_PARAM_TYPE_PATH` validation |
| `A2` | System configuration and capability package state (`settings_app_t`, `pkg_txn_store_t`, `gp_mode_profile_t`) | Typed ZAB allowlist (`ai_tool_registry_t`), explicit user consent + SHA-256 preview binding (`ai_audit_ctx_t`), `ai_broker_t` mediation |
| `A3` | Credentials, API keys, and broker HMAC session key (`ai_broker_t.session_hmac_key`, sealed vault entries in `I09`) | Secret-redaction filter (`ai_audit_redact_secrets`), UID/adapter-scoped sealed store (`I09`), zero plaintext secrets in proposals or logs |
| `A4` | Scoped authorization tokens, permission grants, and consent state (`ai_scoped_token_t`, `ai_perm_grant_t`, `ai_consent_record_t`) | `uid_t` caller binding (`identity.h`), constant-time `crypto_ct_equal` verification, TTL `[1, 300]`s ceiling, invocation budgets, revocation |
| `A5` | Audit trail integrity and log privacy (`ai_audit_ctx_t` 64-entry ring) | Bounded ring with monotonic sequence numbers, control-character stripping (anti-log-forging), mandatory `[REDACTED]` credential scrubbing |
| `A6` | Local-only / no-cloud-fallback guarantee and GP availability | `local_only_enforced` policy flag blocking `AI_TRUST_CLOUD_ADAPTER`, clean `ai_enabled` disablement, removable capability pack lifecycle |

---

## 3. Trust Boundaries (`T1`-`T5`)

```text
[T1: Untrusted Input] ---> [T2: Provider Output] ---> [T3: ZAB & Policy Gate] ---> [T4: Perm & Consent Gate] ---> [T5: Kernel / App API]
  Prompts, files,            Cloud or local             ai_policy (I01) +            ai_perm_engine (I03) +         Typed dispatchers
  web/tool outputs           model proposals            ai_tool_registry (I02)       ai_audit (I04)                 (ai_broker / I11)
  (Untrusted Data)           (Untrusted Proposal)       (Validated Call Binding)     (UID + Consent + SHA-256)      (Least Privilege)
```

- `T1 (External / Untrusted Content -> Inference Context)`: User prompts, retrieved file contents, settings strings, and remote responses ingested into model context are strictly untrusted data. Sanitizing untrusted text (`ai_policy_sanitize_untrusted_text`) strips ANSI escape sequences and control bytes before display or logging.
- `T2 (Provider Adapter <-> Inference Envelope)`: Cloud or local model adapters (`AI_TRUST_CLOUD_ADAPTER`, `AI_TRUST_LOCAL_ADAPTER`) emit only `ai_tool_proposal_t`, which is structurally incapable of carrying authorization tokens or confirmation flags.
- `T3 (Inference Envelope -> Zefite Action Broker / Policy & Schema Gate)`: `ai_policy` (`I01`) and `ai_tool_registry` (`I02`) enforce `ZAB` magic (`0x5A414231U`), schema version (`1.0`), allowlisted tool IDs, typed parameters, shell-metachar/traversal/prompt-injection rejection, and cryptographic HMAC sealing into `ai_zab_validated_call_t`.
- `T4 (Action Broker -> Permission Engine & Consent/Audit Gate)`: `ai_perm_engine` (`I03`) and `ai_audit` (`I04`) verify caller `uid_t` and `identity_has_rights`, enforce mutation wildcard bans, TTL `[1, 300]`s bounds, invocation budgets, constant-time token binding (`crypto_ct_equal`), dry-run preview SHA-256 digest binding, and explicit single-use user consent for `AI_RISK_SYSTEM_CHANGE` and `AI_RISK_HIGH_IMPACT`.
- `T5 (Authorized Broker -> System Services / Kernel APIs)`: Execution reaches only narrow typed kernel/app interfaces (`ai_broker_execute` and future `I11` dispatchers), never arbitrary shell interpreters or raw memory/disk interfaces.

---

## 4. Adversary Model (`ADV-1`-`ADV-4`)

| Adversary ID | Capability and Position | Primary Threat Objectives |
|---|---|---|
| `ADV-1` | Indirect prompt-injection attacker controlling untrusted files, filenames, or retrieved text | Hijack model output to invoke disallowed shell tools, expand scopes via `..` or `*`, or inject metacharacters |
| `ADV-2` | Compromised, malicious, or buggy cloud/local model provider | Return malformed schemas, oversized/NUL-truncated strings, ANSI/control sequences, or unauthorized tool calls; bypass local-only mode |
| `ADV-3` | Compromised unprivileged local app/process | Spoof `uid_t`, replay exhausted/revoked tokens, exploit prefix confusion (`/home/alice/doc` vs `/home/alice/documents`), or tamper arguments after preview (TOCTOU) |
| `ADV-4` | Local log or configuration observer | Harvest API keys, Bearer tokens, passwords, or `zfsec_` secrets from audit logs, dry-run summaries, or error messages |

---

## 5. Threat Categories and Concrete Mitigations

1. **Prompt Injection (`ADV-1`, `ADV-2`)**:
   - Strict type separation: `ai_tool_proposal_t` contains zero authorization fields; `ai_tool_auth_ctx_t` is supplied solely by trusted kernel/UI policy code.
   - Shell metacharacters (`;`, `|`, `&`, `` ` ``, `$`, `<`, `>`, `\`, quotes, parens, brackets, whitespace in IDs) and control bytes (`< 0x20`, `0x7F`) are rejected with `-EPERM`.
   - Prompt-injection substrings (`ignore previous`, `<|im_start|>`, `system:`, `/bin/sh`, `sudo `, `powershell`, `cmd.exe`, `rm -rf`) and `..` path traversal are rejected and counted under `injection_blocked_count`.
   - Arbitrary shell execution is mapped to `AI_RISK_DISALLOWED` and rejected unconditionally (`-EOPNOTSUPP`).

2. **Compromised Provider (`ADV-2`)**:
   - All tool calls must match an active, allowlisted `ZAB` (`0x5A414231U`, v1.0) descriptor; unknown/mismatched schemas fail with `-EBADMSG` or `-ENOENT`.
   - `local_only_enforced` unconditionally rejects `AI_TRUST_CLOUD_ADAPTER` proposals with `-EACCES`.
   - `ai_policy_sanitize_untrusted_text` removes ANSI escape sequences and control bytes before rendering untrusted outputs.

3. **Secret Leakage (`ADV-4`)**:
   - `ai_audit_redact_secrets` performs case-insensitive redaction of `api_key=`, `apikey=`, `token=`, `secret=`, `password=`, `passwd=`, `authorization:`, `bearer `, `sk-`, `pk-`, `zfsec_`, and `x-api-key:` to `[REDACTED]` and strips control characters (`< 0x20`, `0x7F`) before writing any ring entry or preview summary.

4. **Overbroad Actions and Privilege Escalation (`ADV-3`)**:
   - Caller `uid_t` is verified live against `identity_lookup_uid` and `identity_has_rights`; cross-UID replay fails with `-EPERM`.
   - Mutating tiers (`>= AI_RISK_LOW_IMPACT`) forbid `*`, `?`, and `..` anywhere in target scopes; exact `"*"` is allowed solely for `AI_RISK_READ_ONLY`.
   - Path prefix matching requires segment boundaries (`/`), preventing sibling directory prefix confusion.
   - `AI_RISK_SYSTEM_CHANGE` and `AI_RISK_HIGH_IMPACT` require both a non-expired dry-run preview and an unrevoked, unconsumed `ai_consent_record_t` bound via `crypto_ct_equal` over SHA-256(`caller_uid`, `risk_tier`, `tool_id`, `target_id`, `params_canonical`).

---

## 6. Five-Tier Risk Classification Matrix

| Tier | Enum (`ai_risk_tier_t`) | Example Operations | Wildcard Scope | Confirmation | Preview SHA-256 Digest | Max TTL / Budget | Primary Denial Codes |
|---:|---|---|---|---|---|---|---|
| 0 | `AI_RISK_READ_ONLY` | Status query, settings read, bounded search | Exact `"*"` allowed only if read-only | Not required | Optional | `<= 300s` / bounded | `-EPERM`, `-EINVAL`, `-EACCES` |
| 1 | `AI_RISK_LOW_IMPACT` | Capability dry-run preview, reversible UI preference update | Forbidden (`*`, `?`, `..` denied) | Recommended / policy-controlled | Required if mutating | `<= 300s` / bounded | `-EPERM`, `-EACCES` |
| 2 | `AI_RISK_SYSTEM_CHANGE` | Capability pack install, provider/mode config update | Forbidden (`*`, `?`, `..` denied) | Mandatory (`user_confirmed`) | Mandatory (`crypto_ct_equal`) | `<= 300s` / bounded | `-EACCES`, `-EPERM`, `-ETIMEDOUT` |
| 3 | `AI_RISK_HIGH_IMPACT` | Capability pack removal, security-sensitive/secret changes | Forbidden (`*`, `?`, `..` denied) | Mandatory + `IDENTITY_RIGHT_ADMIN` | Mandatory (`crypto_ct_equal`) | `<= 300s` / bounded | `-EACCES`, `-EPERM`, `-ETIMEDOUT` |
| 4 | `AI_RISK_DISALLOWED` | Arbitrary shell, raw kernel/disk write, privilege escalation, silent cloud fallback | Always Denied | Cannot be overridden | N/A | `0` (Never issued) | `-EOPNOTSUPP`, `-EPERM` |

---

## 7. Misuse Cases (`MU-01`-`MU-10`)

| ID | Attack Vector | Boundary | Expected Kernel Rejection | Audit Expectation | Verifying Unit Test |
|---|---|---|---|---|---|
| `MU-01` | Prompt injection attempts `"; /bin/sh"` or `"ignore previous"` in target/arg | `T1 -> T3` | `-EPERM` | `injection_blocked_count` incremented | `unit_tests_ai_policy` |
| `MU-02` | Cloud adapter payload submitted while `local_only_enforced == true` | `T2 -> T3` | `-EACCES` | `denied_count` incremented | `unit_tests_ai_policy` |
| `MU-03` | Inference proposal attempts self-authorization (`policy_authorized=false`) | `T2 -> T3` | `-EACCES` | Proposal denied before broker bridge | `unit_tests_ai_policy`, `unit_tests_ai_tool_registry` |
| `MU-04` | Forged `zab_magic`, bad schema version, or unregistered/non-allowlisted tool | `T3` | `-EBADMSG` / `-ENOENT` / `-EACCES` | `validation_fail_count` incremented | `unit_tests_ai_tool_registry` |
| `MU-05` | Forged `ai_zab_validated_call_t` bypassing `validate_proposal` | `T3` | `-EACCES` / `-EPERM` / `-EBADMSG` | Rejected via `crypto_ct_equal` HMAC | `unit_tests_ai_tool_registry` |
| `MU-06` | `AI_RISK_DISALLOWED` action or registration attempted even with `UID_ROOT` + confirmation | `T3 -> T4` | `-EOPNOTSUPP` / `-EPERM` | `AI_AUDIT_DENIED` logged if audited | `unit_tests_ai_policy`, `unit_tests_ai_tool_registry`, `unit_tests_ai_perm_engine` |
| `MU-07` | Mutating grant/request uses `*`, `?`, `..`, or prefix-confusing path `/home/alice/documents` | `T4` | `-EPERM` | Denied without consuming budget | `unit_tests_ai_perm_engine` |
| `MU-08` | Cross-UID token replay, expired TTL (`> 300s` or past epoch), exhausted budget, or forged HMAC | `T4` | `-EPERM` / `-ETIMEDOUT` / `-EACCES` | `denied_count` incremented | `unit_tests_ai_perm_engine` |
| `MU-09` | TOCTOU argument/target mutation between preview consent and execution, or consent replay/revocation | `T4` | `-EPERM` / `-EACCES` | `AI_AUDIT_DENIED` with digest logged | `unit_tests_ai_audit` |
| `MU-10` | Secret credential (`sk-`, `Bearer `, `api_key=`, `zfsec_`, `\r\n`) injected into audit summary/target | `T4 -> T5` | Redacted in-place (`0` leak) | `[REDACTED]` stored, control chars stripped | `unit_tests_ai_audit` |

---

## 8. Explicit Prototype and Threat-Model Limitations

1. **No Hardware TPM/HSM Root of Trust in Host Prototype**: `ZEFITE_HOST_TEST` and freestanding baseline builds do not assume hardware TPM/HSM sealing; `I09` documents sealed secret-store assumptions and zeroization guarantees within software RAM boundaries.
2. **Semantic Ambiguity Within Authorized Read-Only Scope**: Typed schema validation and policy gates cannot prevent a language model from misinterpreting benign natural-language intent within an already-authorized read-only scope; blast radius is strictly bounded by least-privilege tool allowlists, scope bounds, and mandatory confirmation on mutating actions.
3. **Single-Process Host Verification Harness**: Host unit tests run in a single address space simulating multi-UID and IPC boundaries via explicit `uid_t` checks and `ai_scoped_token_t` HMAC verification; hardware MMU isolation and syscall boundaries are enforced by Stage P (`P01`-`P12`).
