# Research Note: VirtIO 1.0+ Modern PCI Capability Layout (H20)

- Date: 2026-12-22
- Phase: H20 (`pci_find_cap` and `virtio_modern` capability parser)
- Sources:
  - OASIS Virtual I/O Device (VIRTIO) Version 1.2, Section 4.1.2 (PCI Device Discovery: `0x1041` net, `0x1042` block) and Section 4.1.4 (VirtIO Structure PCI Capabilities)
  - PCI Local Bus Specification, Revision 3.0, Section 6.7 (Capabilities List: `Status[4]`, `CapPtr 0x34`, Vendor-Specific ID `0x09`)

## Concepts Used

1. **PCI capability list**: gated by `PCI_STATUS_CAP_LIST` (`bit 4`); pointer at `0x34` (masked to DWORD alignment, `>= 0x40`); bounded traversal prevents hangs on cyclic or all-ones bus-fault config spaces.
2. **VirtIO PCI capability record**: `cap_vndr (0x09)`, `cap_next`, `cap_len (>= 16; >= 20 for NOTIFY_CFG)`, `cfg_type` (`1` COMMON, `2` NOTIFY, `3` ISR, `4` DEVICE, `5` PCI_CFG), `bar`, 3 padding bytes, `offset (u32)`, `length (u32)`, plus `notify_off_multiplier (u32)` for `NOTIFY_CFG`.
3. **Notification doorbell addressing**: queue notify offset is `notify.offset + queue_notify_off * notify_off_multiplier`, bounded within `notify.length`.

## Independent Design Decision for Zefite

Implement `pci_find_cap` directly in `kernel/drivers/pci.c` (bounded to `48` steps, `>= 0x40` DWORD-aligned) and an original read-only parser in `kernel/drivers/virtio_modern.c` with overflow-safe `offset + length <= bar.size` checks against decoded MMIO BARs. Existing legacy drivers (`virtio_blk.c`, `virtio_net_pci.c`) remain untouched. No external kernel or driver code copied.
