# Phase Report: Boot Disk Write+Flush Self-Test (AR03)

Date: 2026-12-18
Branch: `phase/e04-nt03-nt04-net-expiry` (fast-forwarded to `origin/main` before work)
Scope: Convert the "DMA write and flush have host-mock evidence only" known-issue clauses for virtio-blk, AHCI, and NVMe into QEMU-verified evidence, without changing production behavior.

## Objective

The production-readiness audit identified that all three storage paths verified read-only on QEMU still had write/flush paths proven only against host mocks. A boot self-test exercising the real controller DMA write and flush paths on disposable QEMU scratch disks closes that gap. Hardware evidence, SMP, and ADR-0137 Stages 2-3 remain owner-gated and untouched.

## Design

- New CMake option `ZEFITE_DISK_SELFTEST` (default OFF). Production builds do not compile the self-test module or the scratch exemption; the default `zefite_kernel.bin` and `BOOTX64.EFI` remain byte-identical to the recorded baselines.
- `kernel/hw/disk_write_selftest.c`: `disk_write_selftest_arm()` registers the exempt scratch names `{vda, vdb, ahci0, nvme0n1}` before storage probes; `disk_write_selftest_run()` (after `[ZEFITE_KERNEL_BOOT_OK]`, before the halting SSP self-test) selects exactly one registered writable scratch block device, then reads, writes (bit-inverted pattern), flushes, verifies, restores, flushes, and re-verifies its last sector, printing `[DISK_SELFTEST_SCAN]`/`[DISK_SELFTEST_TRIGGERED]`/`[DISK_SELFTEST_OK]`/`[DISK_SELFTEST_FAIL]` serial markers.
- Live policy: under the define, exempt names are treated as `LIVE_MEDIA_RAM_SCRATCH` in `live_policy_register_device` — the single funnel every registration path shares, including the explicit-role calls the virtio-blk, AHCI, and NVMe drivers make. `DEV_FLAG_READONLY` refusals still apply, so read-only media can never be exempted into writability.
- `scripts/test_qemu_usb.ps1`: `-ExpectDiskSelftest` and `-ScratchBus virtio|ahci|nvme` attach a disposable 16 MiB writable scratch disk (virtio on the default i440FX machine with the read-only internal frontend dropped but its backing file kept for the unchanged-digest check; AHCI and NVMe on q35 matching the H15/H16 verification setups) and assert the markers. Serial log tails are dumped into the CI output on failure.
- CI: the Live USB workflow builds the self-test kernel and runs all three variants after the default boot checks.
- Host test `unit_tests_disk_write_selftest` covers the exemption (classification and explicit-role registration), the write/flush/restore roundtrip, the failing-write path, the no-scratch path, and exemption API edge cases.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `ctest --test-dir build/b02 -j 4` | 0 | PASS: 146/146 including the new `unit_tests_disk_write_selftest` |
| `cmake --build build/kdef --target zefite_kernel zefite_efi` + `sha256sum` | 0 | PASS: `5e53f18d...` / `132fbb9f...` byte-identical to the recorded production baselines |
| Local cross-build of the self-test kernel (mingw) | 0 | PASS: `BOOTX64.EFI` links (682,496 B); flat-binary objcopy step is CI-only due to a local toolchain prefix quirk |
| CI run 50255277070, Live USB workflow | 0 | PASS: all three QEMU variants print three `[PASS] The kernel wrote, flushed, verified, and restored the scratch disk last sector.` lines |
| CI full workflow set on `4604a0c` | 0 | PASS: Zefite OS CI, Sanitizers & Static Analysis, CodeQL, Reproducibility/Docs, Security Boundaries, Live USB & E2E all success |

## Debug iterations (recorded honestly)

Three CI failures were required to land the design, each fixed by CI evidence rather than guessing:

1. Run 50250977015: the new workflow step mixed PowerShell backtick continuations into a bash step (`-MkUsbPath: command not found`). Fixed by splitting the cmake build (bash) from the image build (`shell: pwsh`).
2. Run 50251736127: `[DISK_SELFTEST_FAIL] no writable scratch device registered`. Two contributors: the script's default-bus check compared only the empty string, so the read-only internal virtio frontend was still attached; and (root cause) the virtio-blk, AHCI, and NVMe drivers register with an explicit `LIVE_MEDIA_INTERNAL_FIXED` role that bypasses `live_policy_classify_device`, so the classify-path exemption never applied to real probes. Fixed by treating an unset `-ScratchBus` as virtio and moving the exemption into `live_policy_register_device`.
3. Run 50254022108 (after the single-scratch change): the scan diagnostic showed the lone scratch `vda: readonly`, isolating the explicit-role bypass as the sole remaining cause; the funnel-level fix landed green on the next run.

## Limits

- The self-test exercises the polled single-queue write and flush paths exactly as production uses them; MSI-X, multi-queue, and the modern virtio transport remain deferred (unchanged known issues).
- AHCI and NVMe variants run on q35 in CI for the first time; H15/H16 originally verified those controllers with a workspace-local QEMU. Both now pass in CI.
- Physical hardware write/flush evidence remains owner-gated (Tier 4).

## Files changed

- Added: `kernel/hw/disk_write_selftest.c`, `kernel/include/zefite/hw/disk_write_selftest.h`, `tests/unit/live/test_disk_write_selftest.c`, `docs/phase-reports/PHASE_REPORT_AUDIT_AR03_DISK_SELFTEST.md`
- Modified: `CMakeLists.txt`, `kernel/CMakeLists.txt`, `kernel/live/live_policy.c`, `kernel/include/zefite/live/live_policy.h`, `kernel/kernel_main.c`, `scripts/test_qemu_usb.ps1`, `.github/workflows/live-usb-and-e2e.yml`, `docs/known-issues.md`, `docs/testing/TEST_STRATEGY.md`
