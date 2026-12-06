# ADR-0120: USB Live Boot and Hardware Matrix Milestone Freeze (H12)

- Status: Proposed (Pending Owner H12 Gate & QEMU/Hardware Verification)
- Date: 2026-12-06
- Owner: Zefite OS Release Governance
- Related phase and requirements: Phase H12, Phases H01-H11, `docs/testing/HARDWARE_MATRIX.md`, `docs/testing/RELEASE_CHECKLIST.md`

## Context
Phase H12 marks the milestone freeze gate for Stage K (USB Live Boot & Hardware Matrix). Before promoting the live USB path beyond host-verified prototype status, all host unit/integration/E2E suites, deterministic image checksums, hardware matrix labels, and unresolved QEMU/physical-hardware blockers must be accurately recorded for owner review.

## Decision drivers
- Zero critical data-loss defects in live-RO internal disk policy, wrong-target USB guard, and storage write guard.
- Reproducible checksummed 64 MiB UEFI GPT+FAT32+Ext2 live USB image.
- Honest reporting separating host-verified results from `BLOCKED` QEMU runs and `UNVERIFIED` physical hardware.

## Options considered
1. **Claim full hardware/VM milestone completion from host tests alone**: Rejected; violates `AGENTS.md` accuracy rules because `qemu-system-x86_64` is missing on the host and physical hardware has not run.
2. **Conditional host-verified freeze gate recording exact checksums, test passes, and explicit QEMU/hardware blockers (Chosen)**: Locks Stage K software artifacts while gating bare-metal sign-off on owner-executed Tier 3/4 tests.

## Decision
Freeze Stage K (`H01`-`H12`) software interfaces and artifacts:
- Live media modules (`kernel/live/*.c`), `tools/mkusb`, `scripts/{build_usb_image.ps1,test_qemu_usb.ps1}`, hardware matrix modules (`kernel/hw/*.c`, `kernel/drivers/hw_probe.c`), `docs/research/USB_BOOT_DESIGN.md`, and `docs/testing/HARDWARE_MATRIX.md`.
- Record deterministic 64 MiB image metric (`67,108,864` bytes, SHA-256 `745666d94a34d46f5d82d3d2bb5617ec265b55d21970ed35d21f02467022b3c9` from `mkzefite_usb` scratch check) and full freestanding + host test pass status.
- Explicitly keep `qemu-system-x86_64` USB smoke execution as `BLOCKED` (QEMU absent on build host) and physical USB/laptop runs as `UNVERIFIED` / `NOT RUN` pending owner authorization.

## Consequences
- Positive: Stage L (`R01`-`R14`) builds on a frozen, verified live-USB and hardware-matrix foundation with zero fabricated hardware claims.
- Negative: Owner must approve H01/H03/H12 gates and run Tier 3 QEMU / Tier 4 disposable USB tests on a QEMU-equipped host before physical deployment.

## Security and failure behavior
- Physical USB writes and internal disk mutations remain blocked by default (`usb_guard` and `live_policy`) after milestone freeze.

## Validation plan
- Integrated CTest + `e2e_tests_stage_kl` (`KL-LIVE-01`, `KL-HW-01`) + `scripts/build_usb_image.ps1` + `scripts/test_qemu_usb.ps1` (once QEMU is installed).

## Rollback or reconsideration trigger
- Re-open H12 if Tier 3 QEMU OVMF or Tier 4 reference laptop testing reveals bootloader, GOP framebuffer, or USB controller incompatibilities.

## Sources and provenance
- `docs/research/USB_BOOT_DESIGN.md`; `docs/testing/HARDWARE_MATRIX.md`; `docs/testing/RELEASE_CHECKLIST.md` (accessed 2026-12-06).
