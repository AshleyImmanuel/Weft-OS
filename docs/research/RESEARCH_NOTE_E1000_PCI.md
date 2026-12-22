# Research Note: Clean-Room Intel e1000 (82540EM) PCI Ethernet Driver (Phase H19)

- Date: 2026-12-09
- Phase: H19 (e1000 PCI Network Driver)
- Sources:
  - Intel 8254x/82540EM Gigabit Ethernet Controller Datasheet (register map, descriptor ring semantics, EEPROM access, initialization sequence)
  - PCI Local Bus Specification (Vendor `0x8086`, Device `0x100E`, BAR0 32-bit memory-mapped register space, Command Register Memory Space + Bus Master)
  - QEMU device documentation (`-device e1000`, default NIC model 82540EM `0x8086:0x100E` with BAR0 MMIO)

## Problem Statement

`kernel/drivers/net/virtio_net_pci.c` (H18) only probes Legacy/Transitional VirtIO-Net (`0x1AF4:0x1000`). QEMU's default NIC model (`-netdev user -device e1000`, 82540EM) and real 8254x-family NICs are left unprobed, so the guest has no network path unless a virtio NIC is attached.

## Concepts Learned

1. **Register space**: The 82540EM exposes all registers as 32-bit words in BAR0 memory space: `CTRL 0x0000` (soft reset bit 26, SLU bit 6), `STATUS 0x0008` (link-up bit 1), `EERD 0x0014` (EEPROM read: START bit 0, DONE bit 4, word address bits 15:8, data bits 31:16), `ICR 0x00C0` / `IMC 0x00D8` (interrupt clear/mask), `RCTL 0x0100`, `TCTL 0x0400`, receive ring registers `RDBAL/RDBAH/RDLEN/RDH/RDT` at `0x2800..0x2818`, transmit ring registers `TDBAL/TDBAH/TDLEN/TDH/TDT` at `0x3800..0x3818`, multicast table `MTA 0x5200` (128 words), and station address `RAL0/RAH0` at `0x5400/0x5404` (RAH bit 31 = address valid).
2. **Legacy descriptor rings**: Both rings use 16-byte descriptors; ring length (RDLEN/TDLEN) is bytes and must be a multiple of 128. Legacy TX descriptor: buffer address (64-bit), length (16-bit), `CMD` byte (`EOP 0x01`, `IFCS 0x02`, `RS 0x04`) and `STATUS` byte (`DD 0x01` set by hardware on completion). Legacy RX descriptor: buffer address (64-bit), length and checksum written by hardware, `STATUS` (`DD 0x01`, `EOP 0x02`) and `ERRORS` bytes. Hardware consumes TX descriptors between TDH and TDT and sets `DD` when done; hardware fills RX descriptors at RDH and advances RDH, while the driver re-arms consumed buffers by rewriting RDT.
3. **MAC readout**: The 6-byte station address can be read from the serial EEPROM word-by-word through `EERD` (words 0-2, low byte first within each word) or directly from `RAL0/RAH0` after reset; writing `RAL0/RAH0` also programs the exact-match unicast filter.
4. **Minimal bring-up**: mask all interrupts (`IMC = 0xFFFFFFFF`), soft-reset through `CTRL.RST`, set `SLU`, clear `ICR`, program both descriptor rings, then enable `RCTL.EN` (2048-byte buffers, unicast/multicast/broadcast accept) and `TCTL.EN` with full-duplex collision parameters (`CT = 0xF`, `COLD = 0x40`). All operation can be polled; no MSI/MSI-X needed.

## Design Decision for Zefite

Implement an original polled e1000 PCI driver (`e1000_pci.h` / `e1000_pci.c`) using injectable `e1000_pci_io_ops_t` (32-bit register reads/writes over BAR0 MMIO; the hardware backend maps BAR0 through `vmm_map_mmio` and reuses `driver_mmio_read32`/`driver_mmio_write32` from `dma_io.h`, matching `ahci.c` and `nvme.c`), 16-entry RX and TX rings with 2048-byte buffers allocated via `driver_dma_alloc_pages` and addressed through `driver_dma_phys`, bounded `CTRL.RST` self-clear polling, `RDH` range guarding against bus-fault reads, MAC readout preferring `EERD` with `RAL0/RAH0` fallback, and `net_device_ops_t` registration following the H18 pattern. `kernel_main.c` probes in order under `ZEFITE_COMPONENT_NET`: VirtIO-Net PCI (H18), then e1000 PCI, then the software `virtio_net` device - preserving the single-active-NIC-path invariant. In host tests the mock implements the register semantics above so the driver's handshake, reset timeout, MAC readout, TX reclamation, RX recycling, and invalid `RDH` guard are exercised without hardware.

No source code copied or adapted into Zefite; descriptor structures and register constants were written from the datasheet's tables and the driver logic was written from the initialization sequence description above.
