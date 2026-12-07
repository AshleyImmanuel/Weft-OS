# Research Note: Clean-Room Legacy/Transitional VirtIO-Blk PCI Driver (Phase H17)

- Date: 2026-12-07
- Phase: H17 (VirtIO-Blk PCI Block Driver)
- Sources:
  - OASIS Virtual I/O Device (VIRTIO) Specification Version 1.2 (Sections 2.1 Device Status Field, 2.6 Split Virtqueues, 4.1.5 Legacy Interface PCI Device Layout, 5.2 Block Device)
  - PCI Local Bus Specification (Vendor `0x1AF4`, Device `0x1001`, BAR0 I/O Space, Command Register I/O & Bus Master)

## Problem Statement

QEMU's live-USB smoke harness (`scripts/test_qemu_usb.ps1`) attaches an internal disk via `-device virtio-blk-pci,drive=internal` (`0x1AF4:0x1001`), which `pci.c` enumerates at `0:3.0`, but Zefite lacks a block driver for VirtIO-Blk PCI.

## Concepts Learned

1. **Legacy PCI I/O Register Layout**: Transitional VirtIO-Blk (`0x1AF4:0x1001`) exposes device features (`0x00`), guest features (`0x04`), 4 KiB queue PFN (`0x08`), read-only queue depth (`0x0C`), queue select (`0x0E`), queue notify (`0x10`), device status (`0x12`), ISR (`0x13`), and block config (`0x14`+) over BAR0 I/O ports.
2. **Legacy Split Virtqueue Alignment**: Descriptor table (`16 * qsz`) and available ring (`6 + 2 * qsz`) start at the base physical page, while the used ring (`6 + 8 * qsz`) must be aligned to `4096` bytes (`VIRTIO_PCI_VRING_ALIGN`). Because `QUEUE_NUM` is device-reported (commonly 128 or 256), contiguous 4 KiB pages are allocated dynamically to fit `qsz`.
3. **Block Request Protocol**: Every I/O request uses a 3-descriptor chain (`virtio_blk_req_t` 16-byte header, data page, 1-byte device-writable status) or a 2-descriptor chain for zero-length `FLUSH`. Device capacity in config space (`0x14..0x1B`) and `req.sector` are always expressed in 512-byte sectors.
4. **Read-Only Feature Flag**: When QEMU attaches a disk with `readonly=on`, `VIRTIO_BLK_F_RO` (`1 << 5`) is advertised in host features, allowing the driver to mark `DEV_FLAG_READONLY` at probe time.

## Design Decision for Zefite

Implement an original polled VirtIO-Blk PCI driver (`virtio_blk.h` / `virtio_blk.c`) using injectable `virtio_blk_io_ops_t` (`read8/16/32`, `write8/16/32`) over BAR0 I/O space, negotiating `RO`, `BLK_SIZE`, and `FLUSH`, registering `vda`/`vdb`+ with `device_t` and `live_policy`.

No source code copied or adapted into Zefite.
