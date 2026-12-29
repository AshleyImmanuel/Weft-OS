# Phase Report: Live QEMU Modern VirtIO CI Probes (H23)

Date: 2026-12-27
Branch: `phase/h23-virtio-modern-ci` (based on `main` `19326b1`)
Scope: Add `virtio-modern` (`0x1042`, `disable-legacy=on,disable-modern=off`) and `virtio-net-modern` (`0x1041`, `disable-legacy=on,disable-modern=off`) options to `scripts/test_qemu_usb.ps1` and execute production auto-DHCP, disk write+flush self-test, and full network wire self-test against non-transitional modern VirtIO devices in `.github/workflows/live-usb-and-e2e.yml`.

## Objective

H22 implemented and host/build-verified the VirtIO 1.2 modern MMIO transport for `0x1042` (block) and `0x1041` (net), leaving live QEMU `disable-legacy=on` runtime execution unverified. H23 adds CI QEMU coverage for both non-transitional devices.

## Changes

- `scripts/test_qemu_usb.ps1`:
  - Added `"virtio-modern"` to `$ScratchBus` (attaches `virtio-blk-pci,drive=scratch,disable-legacy=on,disable-modern=off` as the sole `virtio-blk` device).
  - Added `"virtio-net-modern"` to `$NicModel` (attaches `-netdev user,id=zfnet -device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=zfnet` for auto-DHCP and reuses the existing `guestfwd` + `filter-dump` netdev path for `ZEFITE_NET_SELFTEST`).
- `.github/workflows/live-usb-and-e2e.yml`:
  - Added `-NicModel virtio-net-modern -ExpectAutoDhcp`, `-ExpectDiskSelftest -ScratchBus virtio-modern`, and `-ExpectNetSelftest -NicModel virtio-net-modern`.
- `docs/phase-reports/PHASE_REPORT_H22_VIRTIO_MODERN_TRANSPORT.md`:
  - Recorded PR #11 14/14 CI pass and merge commit `19326b1`.

## Verification

| Command | Exit | Result |
|---|---:|---|
| PowerShell parser check on `scripts/test_qemu_usb.ps1` | 0 | PASS (`test_qemu_usb.ps1 syntax OK`) |
| GitHub Actions `Live USB Reproducibility & E2E` (PR #12 `ae0746a`) | 0 | PASS (run `52146872539`, 2m14s; all 14/14 PR #12 checks green; merged to `main` as `7b7eceb`) |
| GitHub Actions `Live USB Reproducibility & E2E` (`main` `7b7eceb`) | 0 | PASS (run `52614228202`, 3m0s) |

Observed `[PASS]` lines in both runs `52146872539` and `52614228202`:

- `[PASS] Production boot acquired DHCP lease 10.0.2.15 gw=10.0.2.2 over virtio-net-modern.`
- `[PASS] The kernel wrote, flushed, verified, and restored the scratch disk last sector.` (with `-ScratchBus virtio-modern`)
- `[PASS] The kernel completed DHCP DISCOVER..BOUND (10.0.2.15), ARP/ICMP echo, DNS A query, and TCP echo over the emulated virtio-net-modern NIC.`

## Limits

- `disable-legacy=on` QEMU probes run in GitHub Actions (`ubuntu-24.04` QEMU/OVMF) rather than locally (`qemu-system-x86_64` absent on host).
- Polled split virtqueues only (no MSI/MSI-X, packed virtqueues, or physical hardware).

## Files changed

- Modified: `scripts/test_qemu_usb.ps1`, `.github/workflows/live-usb-and-e2e.yml`, `docs/phase-reports/PHASE_REPORT_H22_VIRTIO_MODERN_TRANSPORT.md`
- Added: `docs/phase-reports/PHASE_REPORT_H23_VIRTIO_MODERN_CI.md`
