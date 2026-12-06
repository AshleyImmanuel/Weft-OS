# ADR-0118: Secret-Redacted Diagnostic Logging and Safe Export (H10)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Diagnostics & Privacy
- Related phase and requirements: Phase H10, `kernel/include/zefite/hw/hw_diag_log.h`, `kernel/hw/hw_diag_log.c`

## Context
Hardware diagnostics during live USB boot and dual-boot troubleshooting must capture subsystem, device, and error details while guaranteeing that passwords, Wi-Fi PSKs, API keys, and tokens are never stored or exported in cleartext, and that exports cannot overwrite system or block-device paths.

## Decision drivers
- Scrub all credential key-value patterns before storing entries in the diagnostic ring buffer.
- Reject path traversal and protected OS/device export paths.
- Integrity-seal exported diagnostic bundles with SHA-256.

## Options considered
1. **Export raw kernel serial logs**: Rejected; risks leaking Wi-Fi PSKs, tokens, or auth headers and lacks export path validation.
2. **Dedicated `hw_diag_log` ring buffer with mandatory inline redaction and path-validated SHA-256 export (Chosen)**: Guarantees secrets are scrubbed on ingestion and exports are integrity-checked.

## Decision
Implement `hw_diag_log` (`kernel/hw/hw_diag_log.c`):
- Fixed `HW_DIAG_MAX_ENTRIES` (`64`) ring buffer under `spinlock_t`.
- `hw_diag_redact_text()` scrubs key-value secrets (`password`, `passwd`, `passphrase`, `psk`, `secret`, `token`, `api_key`, `apikey`, `auth`, `bearer`, `private_key`, `privkey`, `credential`, `cookie`, `key`) into `[REDACTED]` before storing in `hw_diag_log_record()`.
- `hw_diag_validate_export_path()` rejects `..` traversal and sensitive prefixes (`/dev/`, `/boot/`, `/efi/`, `/etc/`).
- `hw_diag_export_bundle()` formats redacted entries, computes SHA-256 (`sha256_digest`, `sha256_hex`), and invokes an optional validated export sink.

## Consequences
- Positive: Zero credential leakage in diagnostic rings or exported files, with tamper-evident SHA-256 checksums.
- Negative: Ring capacity is bounded to 64 entries (`dropped_count` tracks older overwrites).

## Security and failure behavior
- Unsafe export paths fail closed (`-EPERM` / `-EINVAL`) before formatting or writing to `sink_opt`.

## Validation plan
- `unit_tests_hw_diag_log` (`tests/unit/hw/test_hw_diag_log.c`) and `e2e_tests_stage_kl` (`KL-HW-01`).

## Rollback or reconsideration trigger
- Increase `HW_DIAG_MAX_ENTRIES` or add new secret keyword patterns as subsystems expand.

## Sources and provenance
- `docs/security/SECURITY_AUDIT_R11.md` (`SEC-HW-01`); `docs/testing/HARDWARE_MATRIX.md` (accessed 2026-12-06).
