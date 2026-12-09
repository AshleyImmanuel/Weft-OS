# Phase Report — H18: Legacy/Transitional VirtIO-Net PCI Network Driver

- Title: Clean-Room Legacy/Transitional VirtIO-Net PCI Driver (`virtio_net_pci`)
- Date: 2026-12-09
- Branch: `main` (base `9587bc7`)
- Status: PASS (host suite `153/153`; QEMU OVMF i440FX `-nic none` fallback and `-device virtio-net-pci` hardware probe verified)
- Environment and tool versions: Windows PowerShell / pwsh, `gcc.exe` 16.2.0 (MinGW-W64 x86_64-ucrt-posix-seh), CMake 4.4.2, Ninja 1.13.2, QEMU (`build/qemu-runner/qemu-system-x86_64.exe`), OVMF `edk2-x86_64-code.fd` / `edk2-i386-vars.fd` (`build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an original clean-room Legacy/Transitional VirtIO-Net PCI driver (`virtio_net_pci.h` / `virtio_net_pci.c`) built on `pci.c` (`0x1AF4:0x1000`, BAR0 I/O), preserving the existing software `virtio_net` tests while probing hardware NICs in `kernel_main.c` and registering `net0`+ with `net_device_init` and `device_register`.

- `virtio_net_pci_init()` enumerates `0x1AF4:0x1000` PCI functions with valid I/O BAR0 (`>= 0x14` bytes), enables PCI I/O decoding and bus mastering, and returns `-ENODEV` when absent (allowing `kernel_main.c` to fall back to software `virtio_net_init`).
- `virtio_net_pci_init_with_ops()` executes OASIS Legacy device reset, `ACK`/`DRIVER`, negotiates `VIRTIO_NET_PCI_F_MAC` and `VIRTIO_NET_PCI_F_STATUS` (omitting `MRG_RXBUF` so the legacy wire header is 10 bytes), reads hardware MAC (`0x14..0x19`) and link status (`0x1A..0x1B`), allocates 4 KiB-aligned split virtqueues (`vring_pfn <= 0xFFFFFFFFULL`) and 2 KiB DMA buffer slots for RX (Queue 0) and TX (Queue 1), primes RX descriptors, sets `DRIVER_OK`, and notifies Queue 0.
- `net_device_ops_t` (`transmit`, `receive`, `set_link_state`, `get_stats`) enforces frame bounds, link state (`-ENETDOWN`), TX slot reclamation across wraparound, `-ENOBUFS` on queue exhaustion, RX completion polling into `net_queue_t`, and RX descriptor recycling.
- `unit_tests_virtio_net_pci` (`test_virtio_net_pci.c`) verifies invalid args, bad `QUEUE_NUM` rejections (`-ENOTSUP`), handshake & MAC/link-status readout (including link-down init), 32-packet TX reclamation, 24-packet RX recycling, malformed RX completion error accounting, link toggling, and TX exhaustion (`-ENOBUFS`).

## Review Note (Legacy Header & Device Status)

- Per OASIS VirtIO 1.2 Section 5.1.6.1, legacy devices without `VIRTIO_NET_F_MRG_RXBUF` use a 10-byte `virtio_net_pci_hdr_t` (`sizeof == 10`). Keeping `virtio_net_pci` separate from `virtio_net.c` preserves the 12-byte `virtio_net_hdr_t` and static 16-entry ring invariants asserted by `unit_tests_virtio_net`, `unit_tests_hw_net_path`, and `e2e_tests_u14_foundation`.
- `device_register()` unconditionally sets `dev->status = DEV_STATUS_ONLINE`; `virtio_net_pci_probe_controller()` restores `DEV_STATUS_OFFLINE` after registration when hardware reports link down (`!link_up`).
- Like `test_virtio_blk.c`, `test_virtio_net_pci.c` allocates its host heap pool below 16 TiB via `VirtualAlloc` / `mmap` so the 32-bit `QUEUE_PFN` check runs unchanged.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/virtio_net_pci.h`
  - `kernel/drivers/net/virtio_net_pci.c`
  - `tests/unit/drivers/test_virtio_net_pci.c`
  - `docs/research/RESEARCH_NOTE_VIRTIO_NET_PCI.md`
  - `docs/phase-reports/PHASE_REPORT_H18_VIRTIO_NET_PCI.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/net/virtio_net_pci.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_virtio_net_pci`)
  - `kernel/kernel_main.c` (probes `virtio_net_pci_init()` before software `virtio_net_init()` fallback; calls `virtio_net_pci_poll_all()` in event loop)
  - `docs/known-issues.md` (updated Networking status with `virtio_net_pci` scope and limits)
  - `docs/testing/HARDWARE_MATRIX.md` (updated `qemu-virtio-net` row with PCI probe evidence)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` & `cmake --build build -j 4` | 0 | PASS (0 compiler warnings) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`153/153`, `27.56 sec`, includes `unit_tests_virtio_net_pci` and `unit_tests_virtio_net`) |
| `scripts/build_usb_image.ps1 -SkipBuild` | 0 | PASS (determinism check, SHA-256 `E8C1FA1E809C698E4CB11C485BA947C1568EA4B4A85CAFF396B3B73E7AF26435`) |
| `scripts/test_qemu_usb.ps1 -Graphics -SkipBuild -TimeoutSeconds 35` (`-nic none`) | 0 | PASS; serial: `[NET] VirtIO-Net paravirtualized device (net0) initialized`; `internal.img` SHA-256 unchanged |
| Disposable QEMU OVMF i440FX boot with `-netdev user,id=net0 -device virtio-net-pci,netdev=net0,mac=52:54:00:12:34:78` | 0 | PASS; serial: `[PCI] 0:3.0 vendor=0x1af4 device=0x1000 class=2.0.0 irq=11`, `[VIRTIO-NET] PCI NIC initialized (1 NIC(s), net0 mac=52:54:00:12:34:78 link=up)`, `[HW] Matrix initialized ... probe rc=0 (scanned=6)` |

Measured artifacts:
- `build/zefite_kernel.bin`: `13,345,652` bytes (SHA-256 `CD9F2B92CE1A4BA48AC5290D332BA86674E3DADFF8BDBC43E2FA23003D4D31B7`)
- `build/BOOTX64.EFI`: `645,120` bytes (SHA-256 `4514B9F14BE593CA82BC689D89942266D8DCB32B6634A4144F9884E2E3A503D9`)
- `build/zefite_live_usb.img`: `67,108,864` bytes (SHA-256 `E8C1FA1E809C698E4CB11C485BA947C1568EA4B4A85CAFF396B3B73E7AF26435`)

Not run: Live QEMU wire packet exchange (ARP/ICMP/DHCP over `-netdev user`) and physical VirtIO-Net NIC hardware testing.

## Design Sources

Written independently from the OASIS Virtual I/O Device (VIRTIO) Specification v1.2 (Sections 2.1, 2.6/2.7, 4.1.5, 5.1). Recorded in [RESEARCH_NOTE_VIRTIO_NET_PCI.md](../research/RESEARCH_NOTE_VIRTIO_NET_PCI.md). No kernel source was copied or ported.

## Known Limitations

- Polled single RX/TX split virtqueues with 16 x 2 KiB DMA slots and 10-byte legacy header; no MSI-X/INTx interrupt handler, checksum/GSO offload, or modern `0x1041` MMIO PCI capabilities.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
