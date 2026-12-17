# Phase Report: Production Readiness Fix Sweep (AR02)

Date: 2026-12-17
Branch: `phase/e04-nt03-nt04-net-expiry` (fast-forwarded to `origin/main` before work)
Scope: Non-gated production-readiness fixes identified in the Weft-OS production audit. Hardware evidence, SMP, and ADR-0137 Stages 2-3 remain owner-gated and untouched.

## Objective

Close two fixable findings from the production-readiness audit without crossing owner gates:

1. RC1 release packaging can ship a non-bootable USB image (R14 finding: the published RC1 archive embeds the 512-byte mkusb stub EFI because packaging staged a pre-built image without inspecting its EFI payload).
2. FZ04 records the CI libFuzzer budget (200k runs / 180 s) as a smoke budget with longer campaigns "assigned to scheduled workflows"; no such workflow existed.

## Changes

1. `scripts/package_release.ps1`
   - Rebuilds the live USB image from the current `zefite_kernel.bin` and `BOOTX64.EFI` via `mkzefite_usb --deterministic` instead of staging whatever image file exists; the silent `zefite_usb.img` fallback was removed.
   - Runs `mkzefite_usb --check-boot-inputs` and `--verify` on the image before staging; a placeholder EFI payload or integrity failure aborts packaging with exit 1.
   - New optional `-MkUsbPath` parameter mirrors `build_usb_image.ps1`; when `mkzefite_usb` is absent the script warns and stages without preflight (docs-only `-AllowUnsignedArtifacts` path preserved).
2. `.github/workflows/fuzz-scheduled.yml` (new)
   - Weekly cron (Monday 04:00 UTC) plus manual dispatch with a configurable budget (default 900 s).
   - Same clang + libFuzzer + ASan/UBSan configuration as the smoke job; direct harness invocation with `-max_len=640 -rss_limit_mb=4096 -artifact_prefix`, `pipefail` so the fuzzer's exit code is preserved, crash artifacts uploaded on failure.
3. Docs: `known-issues.md` item 1 remediation note; `TEST_STRATEGY.md` sustained-campaign paragraph; `RELEASE_CHECKLIST.md` RC-L10 evidence updated.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `powershell -File scripts/package_release.ps1 -SkipBuild -BuildDir build/kdef -DistDir dist-verify -MkUsbPath build/b02/mkzefite_usb.exe` | 0 | PASS: image rebuilt (67,108,864 B), `--check-boot-inputs` and `--verify` PASS, archive created with 184-entry SHA256SUMS |
| `grep efi_sha256 build/kdef/live_usb_manifest.json` | 0 | PASS: packaged image embeds the real `BOOTX64.EFI` (`132fbb9f06f6400ecd7adf211bdfd366a19c2f1bc5cdf6267c1957ac52019602`), 679,936 B |
| `mkzefite_usb` reference build + `sha256sum` (image vs image) | 0 | PASS: packaging-rebuilt image byte-identical to the dedicated image-build flow (`f3c78ff2b873774916a50f20aa08d88cc1f509f06dd5aff89fba4a0a7521dde2`) |
| Stub-image negative test: `mkzefite_usb --kernel ... ` (no `--efi`) into an empty build dir, then `package_release.ps1 -AllowUnsignedArtifacts` | 1 | PASS (gate works): "Boot preflight failed ... refusing to package an image without an executable EFI payload", PowerShell exit 1 |
| Host CTest suite | NOT RUN | No C code changed in this sweep; scripts and workflow only |

The sustained-fuzzing workflow itself is NOT RUN locally (no clang host); it will first execute on its Monday cron or a manual dispatch. It reuses the exact configure/build flags proven in the `Sanitizers & Static Analysis` workflow.

## Limits

- The published RC1 archive is a historical artifact and remains non-bootable; only future packages are protected.
- The scheduled workflow has not executed yet; its first run should be checked in the Actions tab.
- All other production-readiness blockers from the audit (physical hardware evidence, SMP, Ring 0 severance Stages 2-3, polled single-slot storage, Wi-Fi/audio/USB HID, memory-pressure story) remain open and owner-gated where applicable.

## Files changed

- Modified: `scripts/package_release.ps1`, `docs/known-issues.md`, `docs/testing/TEST_STRATEGY.md`, `docs/testing/RELEASE_CHECKLIST.md`
- Added: `.github/workflows/fuzz-scheduled.yml`, `docs/phase-reports/PHASE_REPORT_AUDIT_AR02_FIXSWEEP.md`
