# Phase Report — R14

- Title: Release Candidate 0.1.0-rc1 Acceptance Review
- Date: 2026-12-06
- Branch / commit: `experimental/research-baseline` (`54e4d3d`)
- Phase authorization source: Stage L / Phase R14 (`docs/plans/ROADMAP_OVERVIEW.md`, Swarm Planner #6)
- Status: The working-tree image boots under x86-64 OVMF with and without a display. The graphics run registers a 1280 × 800, 32-bpp framebuffer. The archived RC1 retains its placeholder. Release acceptance is pending.
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64), CMake, Ninja

## Firmware display and kernel memory verification, 2026-12-06

The previous VGA boot accepted the firmware memory map but reserved the address range between the kernel's preferred load address and its relocated end. This left about 1.5 MiB usable and prevented scheduler initialization. The assembly entry now passes both bounds relative to the running image. Memory normalization counts overlapping regions once and keeps reserved pages out of the allocator.

The firmware entry reads the active Graphics Output Protocol mode before acquiring its final memory map. It passes compatible BGR scanout geometry and pitch through the existing boot ABI. Unsupported modes leave the framebuffer empty. The graphics run reported `0xc486000` bytes of firmware-designated usable RAM and `0xc485000` after reservations. The kernel initialized its 16 MiB heap, scheduler and `fb0`.

| Check | Exit | Result |
|---|---:|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build_usb_image.ps1` | 0 | Two identical 67,108,864-byte images. SHA-256 `0b3010f52405cff2fe3e7f582eb6c97ab2621aa035818efc7c0ba251461768cf`. EFI payload 609,792 bytes, flat fallback kernel 12,469,036 bytes. |
| `cmake --build build/validation --parallel 12` and `ctest --test-dir build/validation -j 6 --output-on-failure --output-log build/validation/ctest-display.log` | 0 | All 145 registered tests passed in 26.61 s. Coverage includes firmware pixel formats, pitch and range limits, headless fallback and overlapping reservations. |
| USB smoke command below, run once as written and once with `-Graphics` | 0 each | Headless handoff passed. VGA run registered `fb0` at 1280 × 800 × 32 bpp. Both disposable disks retained their initial digests. |

The guest reported that it could not mount a boot filesystem and continued in memory-only mode. Desktop rendering, sign-in, installed size and idle desktop RAM remain unverified.

## Earlier firmware-only candidate, 2026-12-06

The default media build links the kernel and a UEFI entry point into `EFI/BOOT/BOOTX64.EFI`. Firmware handles PE relocation and BSS initialization. The entry translates the final firmware memory map into the existing kernel boot-info structure and exits boot services before handing control to the kernel. The media verifier now streams the EFI file and checks its entry point.

| Check | Exit | Evidence |
|---|---:|---|
| `cmake -S . -B build/validation -G Ninja` and `cmake --build build/validation --parallel 12` | 0 | Independent GCC 16.2.0, NASM and CMake 4.4.2 build |
| `ctest --test-dir build/validation -j 6 --output-on-failure --output-log build/validation/ctest-firmware.log` | 0 | 145/145 registered tests passed in 39.26 s. Stage I E2E is still gated on the missing headers listed below. |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build_usb_image.ps1` | 0 | Two local image builds and an independent clean build produced the same 67,108,864 bytes. SHA-256 `4d0e95be334b79a57607a5c3b6138cae820f869837d3c0d18bec1ade81b049fd`. |
| USB firmware smoke command below | 0 | OVMF selected the emulated USB device. Serial output reached `[ZEFITE_KERNEL_BOOT_OK]` and `Boot Info Validated.`. The disposable read-only disk SHA-256 matched after shutdown of the VM. |

The EFI file occupies 609,792 bytes and its PE image reserves 11,444,224 bytes when loaded. The fallback flat kernel in ext2 occupies 12,477,232 bytes. The 256 MiB configured for QEMU is a test setting. Installed desktop bytes and idle guest RAM still require the [Windows 11 comparison](../requirements/PRODUCT_REQUIREMENTS.md).

The smoke test used a workspace-local QEMU 11.1.93 and the matching x86-64 code and variable templates from QEMU v10.2.0. The Windows QEMU download matched the publisher's SHA-512. Its runtime used SDL3 and OpenSSL 3 DLLs already present on this host. To repeat from the repository root with those paths:

```powershell
$env:Path = (Resolve-Path build/qemu-runner).Path + ';' + $env:Path
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 35 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd
```

Each invocation retains its serial and emulator error logs in the directory it prints. The firmware entry currently supplies memory information. GOP framebuffer handoff, a signed-in desktop, dual-boot VM installation and physical hardware remain outside the verified result.

## Earlier verification of the packaged candidate, 2026-12-06

The USB image in the unsigned RC1 archive has SHA-256 `738fc4dc494ef09d653f398a575f74b748dbf1b491dcb96c254976a1b33579a3`. The rebuilt image has the same digest. Image integrity verification reads the EFI payload from the ESP and checks it against the embedded manifest. Boot preflight identified the 512-byte built-in EFI fixture. Its PE header declares an entry point but its section table is empty.

The live-USB runner now checks the image before launch, requires OVMF and attaches the candidate as a USB mass-storage device. Only the guest's early kernel serial marker can pass the boot check. Each run uses its own firmware variables, serial log and disposable read-only internal disk.

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build --target mkzefite_usb` | 0 | PASS with CMake 4.4.2 and GCC 16.2.0 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build_usb_image.ps1` | 0 | PASS, two 67,108,864-byte images with the archive image digest |
| `build/mkzefite_usb.exe --verify build/zefite_live_usb.img` | 0 | PASS, GPT, filesystem and manifest integrity |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test_qemu_usb.ps1` | 1 | FAIL at image preflight, placeholder at `EFI/BOOT/BOOTX64.EFI`. VM NOT RUN. QEMU is also unavailable on this host. |
| `ctest --test-dir build -j 4 --output-on-failure --output-log build/r14-host-tests.log` | 0 | PASS, 144/144 in 30.78 s, including the missing-kernel and placeholder regression cases |

The flat kernel is 12,477,228 bytes. The default desktop's installed footprint and idle RAM comparison with Windows 11 remain unmeasured. The [product requirements](../requirements/PRODUCT_REQUIREMENTS.md) define the comparison. The next firmware test needs a loader that starts Zefite from this image and a QEMU/OVMF runner.

## Original acceptance review
- [PASS] Publish `docs/testing/RELEASE_CHECKLIST.md` (`RC-K01`..`RC-L11`), `docs/known-issues.md`, and `docs/security/SECURITY_AUDIT_R11.md` with accurate `TESTED`/`PARTIAL`/`UNSUPPORTED`/`UNVERIFIED` classifications.
- [PASS] Full integrated build (`2346/2346` targets) and `ctest --test-dir build --output-on-failure` pass (`143/143`, 100%, `57.75s`), plus `tests/e2e/run_e2e.ps1` in Isolated (`8.88s`, `2/2`) and Integrated (`7.60s`, `2/2`) modes including `e2e_tests_stage_kl` (`KL-LIVE-01`, `KL-HW-01`, `KL-INST-01`, `KL-BOOT-01`, `KL-NOGATE-01`).
- [PASS] Confirm Cybersecurity Mode (`kernel/cyber/`) absence via `rg -n -i "cyber"` (`0` hooks in active code; only `KL-NOGATE-01` negative check and removal audit notes).
- [PASS] Reproducible 64 MiB live USB image (`67,108,864` B, SHA-256 `738fc4dc...`), baseline JSON (`dist/BASELINE_REPORT_R12.json`), and unsigned RC archive (`dist/zefite-os-v0.1.0-rc1-x86_64.zip`, `1,388,947` B, `183/183` `SHA256SUMS.txt` verified) generated without autonomous signing keys.
- [BLOCKED] Tier 3 QEMU OVMF boot tests (`scripts/test_qemu.ps1`, `scripts/test_qemu_usb.ps1`): `qemu-system-x86_64` not installed on host (exit 2).
- [NOT RUN] Tier 4 physical USB & physical hardware runs (`baremetal-laptop-x64`): `UNVERIFIED` pending owner authorization.

## Files changed
- Added: `tests/e2e/e2e_tests_stage_kl.c`, `docs/known-issues.md`, `docs/testing/RELEASE_CHECKLIST.md`, `docs/adr/ADR-0134-RELEASE-CANDIDATE-ACCEPTANCE.md`, `docs/phase-reports/PHASE_REPORT_R14.md`
- Modified: `docs/plans/ROADMAP_OVERVIEW.md` (updated by `@integrator`)
- Removed: None

## Commands and test evidence
| Test/command | Exit code | Result | Evidence/log |
|---|---:|---|---|
| `cmake -B build -G Ninja` & `cmake --build build` | 0 | PASS | Reported in #22/#23: `2346/2346` targets; `zefite_kernel.bin` `12,477,228` B (`6c8bc42a...`) |
| `ctest --test-dir build --output-on-failure` | 0 | PASS | Reported in #23 (`@verifier`): `143/143` PASSED (`57.75s`) |
| `tests/e2e/run_e2e.ps1` (`-Mode Isolated` & `-Mode Integrated`) | 0 | PASS | Reported in #23: `2/2` PASSED in both modes (`e2e_tests_stage_kl` + `e2e_tests_u14_foundation`) |
| `scripts/build_usb_image.ps1` | 0 | PASS | Reported in #23: `build/zefite_live_usb.img` `67,108,864` B, 2-build bit-identical (`738fc4dc...`) |
| `scripts/measure_release_baseline.ps1 -RunHostBaselineTests` | 0 | PASS | Reported in #25 + `dist/BASELINE_REPORT_R12.json`: `3/3` host baseline (`297.46`/`293.8`/`291.34` ms) |
| `scripts/package_release.ps1 -SkipBuild -AllowUnsignedArtifacts` | 0 | PASS | Reported in #25: `dist/zefite-os-v0.1.0-rc1-x86_64.zip` (`1,388,947` B, `2092edf8...`), `183/183` `SHA256SUMS.txt` verified |
| `scripts/test_qemu_usb.ps1` | 2 | BLOCKED | Reported in #23: `qemu-system-x86_64` missing on host |

## Failures and repair attempts
- `e2e_tests_stage_i_ai` remains header-gated (`ai_task_router.h;ai_settings_ui.h;ai_actions.h` absent); all 143 active CTest targets and both Stage K/L and U14 E2E suites passed without skipped or weakened assertions.
- Initial `measure_release_baseline.ps1` / `package_release.ps1` path mismatch (`zefite_usb.img` vs `zefite_live_usb.img`) resolved in #25.

## Review
- Diff reviewed: YES
- Security/privacy review: YES (`SECURITY_AUDIT_R11.md` open scope constraint `R11-F01` respected)
- License/provenance review: YES
- Documentation updated: YES (`RELEASE_CHECKLIST.md`, `known-issues.md`, `ADR-0134`, `PHASE_REPORT_R14.md`)
- Secrets check: PASS (no autonomous signing keys)
- Tests weakened or skipped: NO

## Known limitations and unresolved questions
- `0.1.0-rc1` is cleared strictly as a host-verified software and disposable-image RC, not bare-metal GA (`docs/known-issues.md`).

## Owner decisions required
1. Review integrated verification (#23, #25), `docs/testing/RELEASE_CHECKLIST.md`, and `docs/known-issues.md` to decide `0.1.0-rc1` host-verified RC acceptance.
2. Decide provisioning `qemu-system-x86_64` + OVMF for Tier 3 VM boot, offline cryptographic signing (`R11-F02`), and any future physical hardware authorization.

## Recommended next phase
- None (Stage L / `R14` milestone gate reached; await owner RC decision)

## Stop confirmation
I stopped after this phase and did not begin the next phase: YES
