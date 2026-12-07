# Research Note: Clean-Room PCIe NVMe Block Driver (Phase H16)

- Date: 2026-12-07
- Phase: H16 (PCIe NVMe Storage Driver)
- Sources:
  - NVM Express Base Specification Revision 1.4 / 2.0 (Controller Registers, Admin Queue, Submission/Completion Queue Ring, Doorbells, Identify Controller/Namespace)
  - NVM Express NVM Command Set Specification (Read `0x02`, Write `0x01`, Flush `0x00`, LBA Format `LBADS`)
  - PCI Local Bus Specification (Class `0x01`, Subclass `0x08`, ProgIF `0x02`, BAR0 MMIO, Command Register `MEM`/`BME`)

## Problem Statement

`pci.c` already defines `PCI_SUBCLASS_NVME` (`0x08`) and `PCI_PROGIF_NVME` (`0x02`), and `hw_storage_guard.c` already classifies `nvme*` block devices as internal fixed disks, but Zefite lacks an NVMe driver (`nvme-pcie` returns `-ENOTSUP`).

## Concepts Learned

1. **MMIO Register & Doorbell Model**: NVMe exposes controller registers in PCI BAR0 (`CAP`, `VS`, `INTMS`, `CC`, `CSTS`, `AQA`, `ASQ`, `ACQ`), with Queue Submission Tail and Completion Head doorbells starting at `0x1000` spaced by `4 << CAP.DSTRD` bytes.
2. **Controller Reset & Enable**: Software must clear `CC.EN` and wait for `CSTS.RDY == 0` before programming `AQA`/`ASQ`/`ACQ`, then set `CC.IOSQES = 6` (64B), `CC.IOCQES = 4` (16B), `CC.MPS = 0` (4 KiB), and `CC.EN = 1`, waiting for `CSTS.RDY == 1`.
3. **Phase-Tag Polling**: Completion Queue entries carry a phase bit (`status & 1`) initialized by controller reset to `0`, so host polling starts expecting phase `1` and flips the expected phase bit whenever `cq_head` wraps to `0`.
4. **64-bit Register Access**: 64-bit MMIO registers (`CAP`, `ASQ`, `ACQ`) may be accessed via two 32-bit operations (lower 32 bits then upper 32 bits), allowing a unified 32-bit injectable `nvme_mmio_ops_t` interface for both hardware and host unit-test mocks.

## Design Decision for Zefite

Implement a polled, single-I/O-queue-pair NVMe driver (`nvme.h` / `nvme.c`) with a 4 KiB-aligned DMA bounce buffer (`PRP1` only, no multi-page PRP lists needed), injectable `nvme_mmio_ops_t`, non-wrapping offset/count bounds checks, and automatic `live_policy` internal-disk read-only registration. Interrupts are masked via `INTMS` so polling works without MSI-X setup.

No source code copied or adapted into Zefite.
