# ADR-0123: Deterministic Side-Effect-Free Installation Plan Preview (R03)

- Status: Accepted (Host-Verified)
- Date: 2026-12-06
- Owner: Zefite OS Installer
- Related phase and requirements: Phase R03, `ADR-0121`, `ADR-0122`, `kernel/include/zefite/installer/install_preview.h`, `kernel/installer/install_preview.c`

## Context
Operators and verification gates must be able to inspect every planned partition, LBA extent, ESP action, boot entry change, and risk flag before any backup gate or write transaction runs, with cryptographic proof that the executed plan matches the previewed plan.

## Decision drivers
- Zero disk I/O during plan calculation (`const installer_disk_inventory_t *` input only).
- Strict 2048-sector (1 MiB) alignment using unallocated contiguous extents only (never shrinking existing partitions).
- Tamper-evident `plan_sha256` binding preview to downstream gates (`R04`, `R06`).

## Options considered
1. **Implicit partition selection inside transaction execution**: Rejected; prevents operator inspection and TOCTOU verification.
2. **Pure `installer_plan_preview_build()` + `installer_plan_preview_format()` sealed with `plan_sha256` (Chosen)**: Produces deterministic step list and human-readable summary with zero I/O.

## Decision
Implement `install_preview` (`kernel/installer/install_preview.c`):
- Consumes validated `installer_disk_inventory_t` and `installer_plan_request_t`.
- Reuses existing ESP (`INSTALLER_OP_VERIFY_EXISTING_ESP`) when present, or plans ESP creation (`INSTALLER_OP_CREATE_ESP_PARTITION`) only if `create_esp_if_missing == true` and space suffices.
- Allocates `Zefite` partition strictly from contiguous unallocated 2048-sector aligned extents, computes `risk_flags` and `risk_summary`, and seals the plan with `plan_sha256`.

## Consequences
- Positive: Deterministic, inspectable installation plan with strong TOCTOU binding.
- Negative: Users lacking unallocated contiguous space must shrink an existing OS partition using that OS's native tools first.

## Security and failure behavior
- Ambiguous/unsafe inventories (`safe_to_target == false`) or insufficient contiguous space (`-ENOSPC`) produce `feasible = false` and explicit `refusal_reason`.

## Validation plan
- `unit_tests_install_preview` (`tests/unit/installer/test_install_preview.c`) testing deterministic sizing, ESP reuse vs creation, insufficient space refusal, and `plan_sha256` stability.

## Rollback or reconsideration trigger
- Revisit if future phases add multi-partition (separate `/home` or swap) layout requests.

## Sources and provenance
- `docs/security/THREAT_MODEL_INSTALLER.md`; `kernel/include/zefite/installer/install_preview.h` (accessed 2026-12-06).
