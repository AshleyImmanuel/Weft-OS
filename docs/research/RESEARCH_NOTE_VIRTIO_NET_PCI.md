# Research Note: Clean-Room Legacy/Transitional VirtIO-Net PCI Driver (Phase H18)

- Date: 2026-12-09
- Phase: H18 (VirtIO-Net PCI Network Driver)
- Sources:
  - OASIS Virtual I/O Device (VIRTIO) Specification Version 1.2 (Sections 2.1 Device Status Field, 2.6/2.7 Split Virtqueues, 4.1.5 Legacy Interface PCI Device Layout, 5.1 Network Device)
  - PCI Local Bus Specification (Vendor `0x1AF4`, Device `0x1000`, BAR0 I/O Space, Command Register I/O & Bus Master)

## Problem Statement

`kernel/drivers/net/virtio_net.c` provides an in-memory software `net0` ring (`virtio_net_init(&default_net0, NULL)`), leaving QEMU `-device virtio-net-pci` (`0x1AF4:0x1000`) hardware BAR0 I/O discovery, split virtqueue DMA, hardware MAC readout, and device link-status polling unimplemented.

## Concepts Learned

1. **Legacy PCI I/O Register Layout**: Transitional VirtIO-Net (`0x1AF4:0x1000`) exposes host features (`0x00`), guest features (`0x04`), 4 KiB queue PFN (`0x08`), queue depth (`0x0C`), queue select (`0x0E`), queue notify (`0x10`), device status (`0x12`), ISR (`0x13`), 6-byte hardware MAC (`0x14..0x19` when `VIRTIO_NET_F_MAC` bit 5 is negotiated), and 16-bit link status (`0x1A..0x1B` when `VIRTIO_NET_F_STATUS` bit 16 is negotiated, bit 0 `VIRTIO_NET_S_LINK_UP`).
2. **Legacy Split Virtqueue Alignment & Dual Queues**: Queue 0 is RX (device writes packets into guest buffers marked `VRING_DESC_F_WRITE`) and Queue 1 is TX (driver posts `[header | frame]` buffers without `VRING_DESC_F_WRITE`). Descriptor table (`16 * qsz`) and available ring (`6 + 2 * qsz`) occupy the start of the queue allocation, while the used ring (`6 + 8 * qsz`) is aligned to `4096` bytes (`VIRTIO_PCI_VRING_ALIGN`), matching Legacy `QUEUE_PFN`.
3. **Legacy Network Header Size**: Per OASIS VirtIO 1.2 Section 5.1.6.1, when `VIRTIO_NET_F_MRG_RXBUF` (bit 15) and `VIRTIO_F_VERSION_1` are not negotiated on a legacy device, the wire `virtio_net_hdr` is 10 bytes (`flags`, `gso_type`, `hdr_len`, `gso_size`, `csum_start`, `csum_offset`), without the 2-byte `num_buffers` field.

## Design Decision for Zefite

Implement an original polled Legacy/Transitional VirtIO-Net PCI driver (`virtio_net_pci.h` / `virtio_net_pci.c`) alongside the existing software `virtio_net.c` (preserving all existing host network tests), using injectable `virtio_net_pci_io_ops_t` over BAR0 I/O space, negotiating `VIRTIO_NET_F_MAC` and `VIRTIO_NET_F_STATUS`, allocating 4 KiB-aligned RX/TX split virtqueues and 2 KiB DMA slots below 16 TiB, and registering `net0` (`net1`+ for extra NICs) with `net_device_init` and `device_register`. In `kernel_main.c`, probe `virtio_net_pci_init()` first and fall back to software `virtio_net_init()` when `-ENODEV` (e.g. `-nic none`).

No source code copied or adapted into Zefite.
