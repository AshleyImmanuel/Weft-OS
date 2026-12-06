# ADR-0134: Release Candidate 0.1.0-rc1 Acceptance Gate (R14)

- Status: Proposed (Pending Integrated Verification & Owner R14 Decision)
- Date: 2026-12-06
- Owner: Zefite OS Owner / Release Governance
- Related phase and requirements: Phase R14, `docs/testing/RELEASE_CHECKLIST.md`, `docs/known-issues.md`, `docs/security/SECURITY_AUDIT_R11.md`

## Context
Phase R14 concludes Stage L with the Release Candidate (`0.1.0-rc1`) acceptance review. It consolidates the scenario acceptance matrix (`RC-K01`..`RC-K08`, `RC-L01`..`RC-L11`), hardware compatibility matrix, known limitations, security audit status, and release artifact metadata for the owner's go/no-go decision.

## Decision drivers
- Strict truthfulness in `TESTED`, `PARTIAL`, `UNSUPPORTED`, and `UNVERIFIED` classifications.
- Documented recovery demonstrations (`H11` backup GPT repair, `R06` `ZITX` rollback, `R07`/`R09`/`R10` `ZBMJ` rollback) and published known limitations (`docs/known-issues.md`).
- Clear separation between host-verified RC acceptance and remaining Tier 3 QEMU / Tier 4 hardware / offline signing gates.

## Options considered
1. **Declare General Availability (GA) based on host test passes**: Rejected; QEMU boot (`qemu-system-x86_64` absent) and physical hardware runs have not executed (`R11-F01`).
2. **Present `0.1.0-rc1` strictly as a Host-Verified Software & Disposable-Image RC with explicit Tier 3/4 owner gates (Chosen)**: Satisfies all `AGENTS.md` honesty and governance requirements.

## Decision
Publish `docs/testing/RELEASE_CHECKLIST.md` (`RC-K01`..`RC-L11`) and `docs/known-issues.md` for Owner Gate `R14`:
- Software modules across Stages A-L (with retired Cybersecurity Mode removed cleanly and `KL-NOGATE-01` verifying un-gated GP + optional AI mode) are submitted for integrated build/CTest verification.
- Explicitly classify QEMU OVMF boot (`qemu-system-x86_64` missing -> `BLOCKED`), physical hardware (`baremetal-laptop-x64` -> `UNVERIFIED`), NVMe/Wi-Fi (`UNSUPPORTED`), and unsigned RC archive (`R11-F02` -> offline owner signing required).

## Consequences
- Positive: Complete, transparent RC package ready for owner review and Tier 3/4 promotion steps.
- Negative: Cannot be promoted to bare-metal GA until QEMU OVMF tests, named hardware matrix runs, and offline signing complete.

## Security and failure behavior
- Physical disk installation and physical USB writes remain disabled by default in `usb_guard`, `hw_storage_guard`, and `dualboot_matrix`.

## Validation plan
- Full integrated `ctest`, `e2e_tests_stage_kl`, `build_usb_image.ps1`, `measure_release_baseline.ps1`, `package_release.ps1`, and `docs/testing/RELEASE_CHECKLIST.md` audit.

## Rollback or reconsideration trigger
- Owner rejection or regression found during Tier 3 QEMU OVMF or Tier 4 reference laptop validation.

## Sources and provenance
- `docs/testing/RELEASE_CHECKLIST.md`; `docs/known-issues.md`; `docs/security/SECURITY_AUDIT_R11.md` (accessed 2026-12-06).
