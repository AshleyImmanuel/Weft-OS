# ADR-0069: End-to-End Update, Boot Verification, and Crash Recovery Integration

- Status: Accepted (Stage A / Phase A14)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Individual unit suites validate package signatures, previews, transactions, updates, sandboxes, capability UI, and footprint accounting in isolation. Before freezing Stage A, Zefite OS must demonstrate end-to-end integration linking bootable disk image verification (`image_builder`), Settings capability UI transitions (`cap_ui`), policy-gated AI actions (`ai_broker`), and update failure recovery (`pkg_update` + `pkg_txn_recover_on_boot`).

## Decision
Define integration suite `integration_tests_stage_a_recovery` (`tests/integration/test_stage_a_recovery.c`):

1. **Bootable Reference Image & Clean GP Baseline**: Builds and cryptographically verifies an MBR+ext2 disk image (`image_builder_create`, `image_builder_verify`), initializes GP baseline + shared dependencies, verifies clean footprint `<= 30 GB` (`pkg_accounting_verify_clean_gp_budget`), and attaches Settings UI (`cap_ui_sync`).
2. **Failed Bad-Update & Simulated Power-Loss Recovery**: Stages an update through `pkg_update_apply_target` with simulated `PKG_FAULT_HEALTH_CHECK_FAIL`, then an interrupted `PKG_FAULT_MID_COMMIT` power loss without auto-recover, followed by simulated reboot recovery (`pkg_txn_recover_on_boot`), proving prior binaries/services/version are intact and `pkg_txn_verify_consistency` passes.
3. **Recovery Re-Apply, Sandbox Check, & AI Broker Audit**: Applies valid v2.0 update cleanly after recovery, verifies Settings UI matches v2.0 installed state, binds updated app into `app_sandbox_ctx_t` with escape/revocation checks, and executes audited read-only & confirmed AI broker flows.

## Consequences
- Proves recovery across power-loss, bad-update health check failure, boot image validation, UI sync, and sandbox isolation under one integration binary.
