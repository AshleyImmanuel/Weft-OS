# Phase Report: Extend Network Wire Self-Test to Intel e1000 PCI (NT06)

Date: 2026-12-23
Branch: `phase/nt06-e1000-wire` (based on `main` `74434f6`)
Scope: Extend the CI-only `ZEFITE_NET_SELFTEST` boot self-test to select and poll the Intel 82540EM (`e1000_pci`) driver when no `virtio-net-pci` NIC is present, and add `-NicModel e1000` coverage to the Live USB & E2E workflow. Production behavior (`ZEFITE_NET_SELFTEST=OFF` by default) is unchanged.

## Objective

`PHASE_REPORT_H19_E1000_PCI.md` noted that `net_wire_selftest.c` only polled and selected `virtio_net_pci_get_nic(0U)`, leaving the full DHCP/ARP/ICMP/DNS/TCP wire self-test unverified on `e1000`. NT06 removes that limitation with the smallest possible change.

## Changes

- `kernel/net/net_wire_selftest.c`:
  - Included `zefite/drivers/e1000_pci.h`.
  - Added `poll_hardware_nics()` calling both `virtio_net_pci_poll_all()` and `e1000_pci_poll_all()`, replacing the 6 direct `virtio_net_pci_poll_all()` calls in the self-test loops. Both helpers are no-ops when their respective `nic_count` is zero.
  - Updated `net_wire_selftest_run()` to select `virtio_net_pci_get_nic(0U)` when present, otherwise fall back to `e1000_pci_get_nic(0U)` (failure message `"no hardware NIC probed"`).
- `scripts/test_qemu_usb.ps1`:
  - Parameterized `-ExpectNetSelftest` failure/pass text to report `$effectiveNic` instead of hardcoding `virtio-net`.
- `.github/workflows/live-usb-and-e2e.yml`:
  - Ran `-ExpectNetSelftest` for both `-NicModel virtio-net-pci` and `-ExpectE1000Probe -NicModel e1000`.
- `docs/known-issues.md` and `docs/phase-reports/PHASE_REPORT_H19_E1000_PCI.md`:
  - Recorded NT06 local QEMU slirp verification and updated the H19 follow-up note.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_net_wire_selftest` | 0 | PASS |
| `ctest --test-dir build/b02 -R unit_tests_net_wire_selftest --output-on-failure` | 0 | PASS (1/1, 0.32 s) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (153/153, 38.54 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (only pre-existing warnings in `ssp.c:76` and `pmm.c:29`) |
| `nm build/kdef/zefite_kernel.exe \| Select-String 'net_wire_selftest'` | 0 | PASS (zero `net_wire_selftest` symbols in production build) |
| `cmake --build build/knet --target zefite_kernel zefite_efi` | 0 | PASS (`zefite_kernel.bin` 14,063,040 B SHA-256 `3CF6700559A393DFD62E9A5AE9B17613E3384C3965C67A54204118CA3C7CEB9C`; `BOOTX64.EFI` 704,512 B SHA-256 `452B8CCA145C5C5765E1361F32CE4F76FB2093456A9E0BC3641A9321F0CA637A`) |
| `./scripts/build_usb_image.ps1 -MkUsbPath build/b02/mkzefite_usb.exe -KernelPath build/knet/zefite_kernel.bin -EfiPath build/knet/BOOTX64.EFI -SkipBuild` | 0 | PASS, deterministic SHA-256 `31DDA6442D5B82039F5FDFE9FE2EFAAD3204779ADFD68E72C6A2CFD272C13F40` |
| `scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -ExpectNetSelftest -NicModel virtio-net-pci` (local QEMU slirp) | 0 | PASS (`build/qemu-usb-89e64582-6d01-4394-b43d-422380ece5d2`) |
| `scripts/test_qemu_usb.ps1 -TimeoutSeconds 40 -ExpectNetSelftest -ExpectE1000Probe -NicModel e1000` (local QEMU slirp) | 0 | PASS: `[E1000] PCI NIC initialized (1 NIC(s), net0 mac=52:54:00:12:34:56 link=up)` and `[NET_SELFTEST_OK] lease=10.0.2.15 icmp=ok dns=ok tcp=ok` (`build/qemu-usb-92f94b6e-9a7a-46b6-ada4-f9afbe1b2cad/serial.log`) |
| GitHub Actions CI | 0 | PASS on PR #9 (all 14 checks green, including `Live USB Reproducibility & E2E` run `51381830040`, 3m50s) and post-merge `main` (`2946b2b`) `Live USB Reproducibility & E2E` run `51387233248` (2m41s) |

## Debug iterations

None required; `build/b02`, `build/knet`, `build/kdef`, and both QEMU slirp NIC variants passed on the first run.

## Limits

- `ZEFITE_NET_SELFTEST` remains CI-only (`OFF` by default).
- Polled operation only on both NICs (no MSI/MSI-X, modern VirtIO `0x1041`, or physical hardware wire evidence).
- `e1000_pci` fallback selection in `net_wire_selftest_run()` is verified via live QEMU (`-NicModel e1000`) rather than a separate host-mock unit test.

## Files changed

- Modified: `kernel/net/net_wire_selftest.c`, `scripts/test_qemu_usb.ps1`, `.github/workflows/live-usb-and-e2e.yml`, `docs/known-issues.md`, `docs/phase-reports/PHASE_REPORT_H19_E1000_PCI.md`
- Added: `docs/phase-reports/PHASE_REPORT_NT06_E1000_WIRE.md`
