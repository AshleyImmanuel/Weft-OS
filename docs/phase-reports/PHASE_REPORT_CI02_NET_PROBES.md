# Phase Report: CI QEMU Probes for Production Auto-DHCP and e1000 PCI (CI02)

Date: 2026-12-22
Branch: `phase/ci02-qemu-net-probes` (based on `phase/au01-audit-test-limits`)
Scope: Extend `scripts/test_qemu_usb.ps1` with `-NicModel`, `-ExpectE1000Probe`, and `-ExpectAutoDhcp`, and add production QEMU slirp probes for N13 (`virtio-net-pci` auto-DHCP) and H19 (`e1000` BAR0 MMIO init + auto-DHCP) to `.github/workflows/live-usb-and-e2e.yml`.

## Objective

H19 (`e1000_pci`) and N13 (`dhcp_auto`) were host- and bare-metal build-verified locally, where `qemu-system-x86_64` is absent. Adding both probes to the existing `live-usb-and-e2e.yml` workflow verifies both features against the unmodified production kernel image (`build/zefite_live_usb.img`) on every PR and kernel-touching push in CI, with zero extra cross-compile steps.

## Changes

- `scripts/test_qemu_usb.ps1`:
  - Added `-NicModel` (`""`, `"virtio-net-pci"`, `"e1000"`), `-ExpectE1000Probe`, and `-ExpectAutoDhcp`.
  - Defaults remain unchanged (`-nic none`) when none of the network flags are passed; `-ExpectNetSelftest` retains its existing `virtio-net-pci` default.
  - Added wait conditions and strict post-run assertions for `[E1000] PCI NIC initialized`, `[NET] Automatic DHCP discovery started on net0`, absence of `[NET] DHCP auto-configuration failed`, and `[NET] DHCP lease acquired: 10.0.2.15 gw=10.0.2.2`.
- `.github/workflows/live-usb-and-e2e.yml`:
  - Added step `Run production auto-DHCP and e1000 PCI probes in QEMU` reusing `build/zefite_live_usb.img` to test both `-NicModel virtio-net-pci -ExpectAutoDhcp` and `-NicModel e1000 -ExpectE1000Probe -ExpectAutoDhcp`.

## Verification

| Command | Exit | Result |
|---|---:|---|
| PowerShell `Parser::ParseFile` on `scripts/test_qemu_usb.ps1` | 0 | PASS (`PS1 AST OK`) |
| Python `yaml.safe_load` on `.github/workflows/live-usb-and-e2e.yml` | 0 | PASS (`YAML OK, steps: 15`) |
| Live QEMU execution of both new probes | N/A | BLOCKED / NOT RUN locally (`qemu-system-x86_64` missing on host; will execute on CI push/PR) |

## Limits

- CI has not yet executed these two new probes because this branch is local-only until pushed.
- Does not change any kernel or test binary; `ctest` was not re-run.

## Next Step

Push the branch stack (`phase/h19-e1000-mmio` -> `phase/n13-auto-dhcp` -> `phase/au01-audit-test-limits` -> `phase/ci02-qemu-net-probes`) as a PR to verify both new QEMU probes in GitHub Actions, or authorize the next single micro-phase (e.g., TCP wire self-test, `bootmgr` UEFI `SetVariable` design, or explicit owner approval for `ADR-0138` P1–P4 / `ADR-0137` Stage 2).
