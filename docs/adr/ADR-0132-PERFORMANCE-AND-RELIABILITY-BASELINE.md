# ADR-0132: Release Performance, Reliability, and Separate Size Baseline (R12)

- Status: Accepted (Sizes Measured; QEMU Boot Timing Pending)
- Date: 2026-12-06
- Owner: Zefite OS Performance & Build Hygiene
- Related phase and requirements: Phase R12, `scripts/measure_release_baseline.ps1`, `SIZE_BUDGETS_AND_CODE_HYGIENE.md`

## Context
Release Candidate `0.1.0-rc1` requires a repeatable measurement harness that records source tree, build outputs, debug symbols, disk/USB images, and test/boot timings in separate buckets without fabricating missing metrics.

## Decision drivers
- Measure installed image, source tree, build output, debug symbols, and dist artifacts separately per `AGENTS.md` and `SIZE_BUDGETS_AND_CODE_HYGIENE.md`.
- Record repeated host/VM timing runs when executable, and explicitly emit `NOT_RUN` / `BLOCKED` when `qemu-system-x86_64` is unavailable.
- Keep GP clean baseline well within `30 GB` (`<= 10 GiB` provisional ceiling).

## Options considered
1. **Single aggregate directory size number**: Rejected; violates separate accounting rules.
2. **Structured PowerShell harness `scripts/measure_release_baseline.ps1` outputting JSON + SHA-256 hashes (Chosen)**: Separates all footprint buckets and handles missing QEMU/USB artifacts transparently.

## Decision
Adopt `scripts/measure_release_baseline.ps1`:
- Computes separate byte totals and SHA-256 digests into `BASELINE_REPORT_R12.json` for `source_tree`, `build/`, `build/symbols/`, `dist/`, `zefite_kernel.bin`, `zefite_kernel.exe`, `zefite_disk.img`, and `zefite_usb.img`.
- Supports `-Iterations` repeated host baseline test timing (`-RunHostBaselineTests`) and optional QEMU timing (`-IncludeQemu`), cleanly marking QEMU `BLOCKED` if `qemu-system-x86_64` is absent.

## Consequences
- Positive: Reproducible, honest size and timing telemetry tied to exact binary hashes.
- Negative: QEMU boot latency and live VM memory baselines remain `UNVERIFIED` until executed on a QEMU-equipped runner.

## Security and failure behavior
- Read-only measurement harness; emits `NOT_BUILT` or `BLOCKED` rather than synthetic defaults.

## Validation plan
- Run `scripts/measure_release_baseline.ps1 -RunHostBaselineTests` after final build wiring (`@verifier`) and re-run with `-IncludeQemu` once QEMU is installed.

## Rollback or reconsideration trigger
- Reconsider JSON schema if CI dashboards require additional per-pack breakdown fields.

## Sources and provenance
- `scripts/measure_release_baseline.ps1`; `SIZE_BUDGETS_AND_CODE_HYGIENE.md` (accessed 2026-12-06).
