# Phase Report — R12

- Title: Performance, Reliability, and Separate Size Baseline
- Date: 2026-12-06
- Branch / commit: `experimental/research-baseline` (`54e4d3d`)
- Phase authorization source: Stage L / Phase R12 (`docs/plans/ROADMAP_OVERVIEW.md`, Swarm Planner #6)
- Status: BLOCKED (Post-Integration Sizes & Host Baseline Timing PASS; QEMU Boot Timing BLOCKED)
- Environment and tool versions: Microsoft Windows NT 10.0.26300.0 (24 logical processors), Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64)

## Objective and acceptance criteria
- [PASS] Implement `scripts/measure_release_baseline.ps1` measuring `source_tree`, `build/`, `build/symbols/`, `dist/`, `zefite_kernel.bin`, `zefite_kernel.exe`, `zefite_disk.img`, and `build/zefite_live_usb.img` (fallback `build/zefite_usb.img`) separately.
- [PASS] Execute `scripts/measure_release_baseline.ps1 -RunHostBaselineTests` post-integration and record separate byte sizes, SHA-256 digests, and 3 repeated host baseline iterations into `dist/BASELINE_REPORT_R12.json`.
- [BLOCKED] QEMU boot latency and memory baseline (`-IncludeQemu`): `qemu-boot` status is `NOT_RUN` (`qemu-system-x86_64` absent on host).

## Files changed
- Added: `scripts/measure_release_baseline.ps1`, `docs/adr/ADR-0132-PERFORMANCE-AND-RELIABILITY-BASELINE.md`, `docs/phase-reports/PHASE_REPORT_R12.md`
- Modified: `scripts/measure_release_baseline.ps1` (updated by `@dualboot-release` in #25 to detect `build/zefite_live_usb.img`)
- Removed: None

## Commands and test evidence
| Test/command | Exit code | Result | Evidence/log |
|---|---:|---|---|
| `scripts/measure_release_baseline.ps1 -RunHostBaselineTests` (`dist/BASELINE_REPORT_R12.json`) | 0 | PASS | `source_tree_excl_build_dist_git`: `5,579,603` B; `build_output_dir`: `305,063,937` B; `debug_symbols_dir`: `89,569` B; `dist_artifacts_dir`: `48,561,004` B; `kernel_raw_bin`: `12,477,228` B (`6c8bc42a...`); `kernel_elf_exe`: `739,579` B (`22554605...`); `disk_image_raw`: `33,554,432` B (`2d5c7ad4...`); `usb_image_raw`: `67,108,864` B (`738fc4dc...`) |
| Host baseline 3-iteration timing (`integration_tests_gp_baseline_metrics.exe`) | 0 | PASS | Iteration 1: `297.46 ms` (`image_build_ms=233.00`, `settings_100frames_ms=49.00`); Iteration 2: `293.8 ms` (`232.00` / `50.00`); Iteration 3: `291.34 ms` (`230.00` / `49.00`) |
| `measure_release_baseline.ps1 -IncludeQemu` / `qemu_boot_status` | 2 | BLOCKED | `qemu_boot_status`: `NOT_RUN`, `qemu_boot_elapsed_ms`: `null` (`qemu-system-x86_64` missing on host) |

## Failures and repair attempts
- Initial baseline run (#23) reported `usb_image_raw` as `NOT_BUILT` because the script checked `zefite_usb.img` instead of `zefite_live_usb.img`; fixed by `@dualboot-release` (#25) and re-verified (`67,108,864` B `PRESENT`).

## Review
- Diff reviewed: YES (`dist/BASELINE_REPORT_R12.json` inspected directly)
- Security/privacy review: YES (read-only measurement, zero fabricated metrics)
- License/provenance review: YES
- Documentation updated: YES (`ADR-0132`, `PHASE_REPORT_R12.md`)
- Secrets check: PASS
- Tests weakened or skipped: NO

## Known limitations and unresolved questions
- Live QEMU boot latency and VM memory measurements remain `NOT_RUN` / `BLOCKED` until `qemu-system-x86_64` is installed.

## Owner decisions required
- None for R12 host measurement; provision `qemu-system-x86_64` to collect Tier 3 boot timings.

## Recommended next phase
- `R13` (Reproducible Release Packaging)

## Stop confirmation
I stopped after this phase and did not begin the next phase: YES
