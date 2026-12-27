# Research Note: VirtIO 1.0+ Modern PCI Capability Layout (H20)

- Date: 2026-12-27 (updated from H20 2026-12-22)
- Phase: H20 (`pci_find_cap` and `virtio_modern` capability parser), H22 (VirtIO 1.2 modern MMIO transport for `0x1041` net and `0x1042` block)
- Sources:
  - OASIS Virtual I/O Device (VIRTIO) Version 1.2, Section 2.7 (Split Virtqueues alignment), Section 3.1.1 (Device Initialization), Section 4.1.2 (PCI Device Discovery: `0x1041` net, `0x1042` block), Section 4.1.4.3 (Common Configuration Structure Layout), and Section 5.1.6 (Network Device Packet Transmission: `num_buffers` in 12-byte modern header)
  - PCI Local Bus Specification, Revision 3.0, Section 6.7 (Capabilities List: `Status[4]`, `CapPtr 0x34`, Vendor-Specific ID `0x09`)

## Concepts Used

1. **PCI capability list**: gated by `PCI_STATUS_CAP_LIST` (`bit 4`); pointer at `0x34` (masked to DWORD alignment, `>= 0x40`); bounded traversal prevents hangs on cyclic or all-ones bus-fault config spaces.
2. **VirtIO PCI capability record**: `cap_vndr (0x09)`, `cap_next`, `cap_len (>= 16; >= 20 for NOTIFY_CFG)`, `cfg_type` (`1` COMMON, `2` NOTIFY, `3` ISR, `4` DEVICE, `5` PCI_CFG), `bar`, 3 padding bytes, `offset (u32)`, `length (u32)`, plus `notify_off_multiplier (u32)` for `NOTIFY_CFG`.
3. **Notification doorbell addressing**: queue notify offset is `notify.offset + queue_notify_off * notify_off_multiplier`, bounded within `notify.length`.
4. **Common configuration handshake (H22)**: reset (`device_status = 0`, wait for `0`), `ACKNOWLEDGE | DRIVER`, negotiate 64-bit feature words requiring `VIRTIO_F_VERSION_1` (bit 32), set and read back `FEATURES_OK`, program `queue_select`/`queue_size` (power-of-two, capped at 64), `queue_msix_vector = 0xFFFF`, 64-bit `queue_desc`/`queue_driver`/`queue_device` addresses, read `queue_notify_off`, write and verify `queue_enable = 1`, then set `DRIVER_OK`.
5. **Split virtqueue alignment (H22)**: `desc` 16-byte aligned (page-aligned allocation), `avail` 2-byte aligned, `used` 4-byte aligned, total allocation rounded to 4 KiB pages.
6. **Modern `virtio-net` header (H22)**: when `VIRTIO_F_VERSION_1` is negotiated, the header is 12 bytes (10-byte legacy header plus 2-byte `num_buffers`, zeroed on TX) even without `MRG_RXBUF`.

## Independent Design Decision for Zefite

Implement `pci_find_cap` in `kernel/drivers/pci.c` (bounded to `48` steps, `>= 0x40` DWORD-aligned) and shared modern MMIO capability parsing plus transport helpers in `kernel/drivers/virtio_modern.c` with overflow-safe `offset + length <= bar.size` checks and `vmm_map_mmio` region mapping. Wire `0x1042` and `0x1041` into `kernel/drivers/virtio_blk.c` and `kernel/drivers/net/virtio_net_pci.c` alongside unchanged legacy `0x1001`/`0x1000` paths. No external kernel or driver code copied.
