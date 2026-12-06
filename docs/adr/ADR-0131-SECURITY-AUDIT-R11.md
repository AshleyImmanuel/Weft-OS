# ADR-0131: Pre-Release Security Boundary Audit (R11)

- Status: Accepted (Host Scope Cleared; Bare-Metal Scope Gated by R11-F01)
- Date: 2026-12-06
- Owner: Zefite OS Security Audit
- Related phase and requirements: Phase R11, `docs/security/SECURITY_AUDIT_R11.md`, `docs/known-issues.md`

## Context
Before releasing Zefite OS `0.1.0-rc1`, an independent boundary audit must review kernel syscall/uaccess, IPC, capability sandbox, package signature/updater, optional AI broker, live-USB RO guard, diagnostic redaction, installer transactions, boot-entry manager, and release packaging hygiene.

## Decision drivers
- Zero unmitigated critical or high defects in implemented boundaries.
- Verify complete removal of retired Cybersecurity Mode (`kernel/cyber/`) and zero cyber hooks in active code/E2E gates.
- Accurately record scope gaps (`R11-F01` absent QEMU/bare-metal execution, `R11-F02` offline signing policy) rather than overstating clearance.

## Options considered
1. **Informal checklist without boundary matrix**: Rejected; cannot trace each trust boundary to concrete negative tests.
2. **Formal `SECURITY_AUDIT_R11.md` boundary matrix + findings register (Chosen)**: Maps `SEC-KRN-01`..`SEC-REL-01` to exact verification tests and registers `R11-F01`..`R11-F04`.

## Decision
Adopt `docs/security/SECURITY_AUDIT_R11.md` findings:
- All 11 audited boundaries (`SEC-KRN-01`, `SEC-IPC-01`, `SEC-PKG-01`, `SEC-UPD-01`, `SEC-SBX-01`, `SEC-AI-01`, `SEC-USB-01`, `SEC-HW-01`, `SEC-INS-01`, `SEC-BM-01`, `SEC-REL-01`) pass host/scripted policy checks; Cybersecurity Mode removal verified.
- Critical defects: `0`; High defects in host logic: `0`; Open High scope constraint `R11-F01` restricts `0.1.0-rc1` strictly to host-verified software and disposable-image scope until Tier 3 QEMU and Tier 4 hardware verification pass.

## Consequences
- Positive: Clear security clearance boundary and transparent risk register for the `R14` owner decision.
- Negative: Blocks bare-metal or unattended physical-disk installation until `R11-F01` is closed.

## Security and failure behavior
- Any release promotion bypassing `R11-F01` or `R11-F02` (offline owner signing) violates release policy.

## Validation plan
- Maintain traceability across `unit_tests_*`, `integration_tests_*`, `e2e_tests_stage_kl` (`KL-NOGATE-01`), and cyber-grep clean scans.

## Rollback or reconsideration trigger
- Re-audit `R11-F01` once Tier 3 QEMU OVMF and Tier 4 hardware tests execute.

## Sources and provenance
- `docs/security/SECURITY_AUDIT_R11.md`; `docs/known-issues.md` (accessed 2026-12-06).
