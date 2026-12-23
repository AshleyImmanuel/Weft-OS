# Zefite OS Known Issues and Limitations

Last Updated: `2026-12-23` (NT06: extend wire self-test to Intel e1000 PCI NIC)

## 1. Execution & Environment Gaps
1. **RC1 live USB lacks an executable kernel loader**:
   - The published RC1 archive contains the 512-byte built-in EFI fixture at `/EFI/BOOT/BOOTX64.EFI`. The image passes integrity verification, but the fixture has no executable section to load the kernel. The firmware boot preflight exits 1. See the [R14 report](phase-reports/PHASE_REPORT_R14.md).
   - Remediated for future packages: `scripts/package_release.ps1` now rebuilds the live USB image from the current kernel and EFI payloads and runs the `mkzefite_usb` boot preflight (`--check-boot-inputs`) before staging, so a placeholder EFI payload aborts packaging with exit 1. Verified: the rebuilt package embeds the real `BOOTX64.EFI` (SHA-256 `132fbb9f...`) byte-identical to the dedicated image-build flow; a stale stub image is refused. The already-published RC1 archive is unchanged.
   - `scripts/test_qemu.ps1` exits with status `2` (`BLOCKED`) when `qemu-system-x86_64` is not installed on the host.
   - The working-tree USB image boots under QEMU/OVMF, mounts the read-only live root (`/etc/version: 0.1.0-live`), initializes a 1280 x 800, 32-bpp framebuffer on emulated VGA, and renders the initial `desktop_session` welcome window and shell panel onto `fb0`. Interactive hardware PS/2 sign-in, installer transactions, and dual-boot recovery have host-harness evidence only.
2. **Physical Hardware & Real USB Media Unverified**:
   - No physical bare-metal laptop/desktop (`baremetal-laptop-x64`) or physical USB flash media has been booted or written.
   - Physical target writes remain blocked by policy (`usb_guard` and `dualboot_matrix`) until explicit owner authorization and Tier 3 QEMU gates pass.

## 2. Storage, Dual-Boot, and Installer Limitations
3. **Encrypted Volumes & Complex Layouts Explicitly Refused**:
   - BitLocker, LUKS, FileVault, Linux LVM, Linux RAID, hybrid MBR, multiple ESPs, and unknown partition tables are refused (`-EOPNOTSUPP` / `-EACCES`) with zero disk writes.
4. **No In-Place Filesystem Resizing**:
   - The dual-boot installer (`R03`/`R05`) does not shrink existing NTFS, ext4, or APFS partitions. Dual-booting requires pre-existing unallocated contiguous space (2048-sector aligned).
5. **In-Memory Boot-Entry Catalog Prototype (`bootmgr`)**:
   - `kernel/bootmgr/` implements and verifies the transactional EFI boot-entry catalog (`ZBMR`/`ZBMJ` SHA-256 sealing, external OS preservation, recovery route preservation, update compatibility, and uninstall rollback) plus the UEFI 2.10 `Boot####`/`BootOrder` codec and rollback-safe `bootmgr_efi_var_ops_t` bridge (R15); direct UEFI Runtime Services `SetVariable` hardware calls require QEMU OVMF / bare-metal integration. See the [R15 report](phase-reports/PHASE_REPORT_R15_BOOTMGR_EFI_VAR.md).

## 3. Hardware Drivers & Media Support
6. **Storage Controllers**:
   - Virtual block (`vblk`), IDE/ATA PIO (`ata.c`), AHCI SATA DMA (`ahci.c`), PCIe NVMe (`nvme.c`), and Legacy/Transitional VirtIO-Blk PCI (`virtio_blk.c`, discovered via `pci.c`) paths exist.
   - AHCI is polled, single command slot, 48-bit LBA ATA disks only (ATAPI and non-LBA48 devices are skipped). IDENTIFY, DMA read, and (via the boot disk self-test) DMA write and flush are verified on QEMU q35 (ICH9 AHCI). See the [H15 report](phase-reports/PHASE_REPORT_H15_AHCI_SATA.md).
   - NVMe is polled, single Admin SQ/CQ and single I/O SQ/CQ #1 with a 4 KiB DMA bounce page (512-4096 B sectors; no MSI-X or multi-queue). Identify, sector-0 read, and (via the boot disk self-test) DMA write and flush are verified on QEMU q35 (`0x1B36:0x0010`). Static H05 defaults keep `nvme-pcie` as `UNSUPPORTED` and promote it to `PARTIAL` at runtime when a namespace is probed. See the [H16 report](phase-reports/PHASE_REPORT_H16_NVME.md).
   - VirtIO-Blk PCI (`0x1AF4:0x1001`) uses the Legacy BAR0 I/O transport with a polled single split virtqueue and 4 KiB bounce page (modern-only `0x1042` capability transport and MSI-X are deferred). Probe, sector-0 read, and (via the boot disk self-test) write and flush are verified on QEMU i440FX (`test_qemu_usb.ps1`). See the [H17 report](phase-reports/PHASE_REPORT_H17_VIRTIO_BLK.md).
   - The boot disk write+flush self-test (`ZEFITE_DISK_SELFTEST`, CI-only) writes, flushes, verifies, and restores the last sector of one name-exempted disposable scratch disk (`vda`/`ahci0`/`nvme0n1`) per QEMU variant; the read-only-internal live policy and `DEV_FLAG_READONLY` refusals still protect every non-exempt device. See the [AR03 report](phase-reports/PHASE_REPORT_AUDIT_AR03_DISK_SELFTEST.md).
7. **Networking**:
   - Single active Ethernet path (`virtio_net`, `virtio_net_pci`, `e1000_pci`, `hw_net_path`) is supported: `virtio_net_pci.c` probes Legacy/Transitional VirtIO-Net PCI (`0x1AF4:0x1000`, BAR0 I/O, polled RX/TX split virtqueues, 10-byte legacy header), `e1000_pci.c` (H19) probes Intel 82540EM (`0x8086:0x100E`, BAR0 mapped via `vmm_map_mmio`, polled legacy 16-byte RX/TX rings, `dma_io.h` buffers; BAR0 probe and auto-DHCP verified in CI QEMU runs `51136507193` and `main` `51137111501` after moving the probe state out of stack into static BSS in `9048b23`), and software `virtio_net` acts as fallback when absent (`-nic none`). PCI probe, hardware MAC readout, and link state are verified on QEMU i440FX (`-device virtio-net-pci`); the boot network wire self-test (`ZEFITE_NET_SELFTEST`, CI-only) additionally drives a full DISCOVER..OFFER..REQUEST..ACK..BOUND exchange (lease 10.0.2.15), ARP resolution plus ICMP echo to gateway 10.0.2.2, a DNS A query for `localhost` (127.0.0.1) to resolver 10.0.2.3, and (NT05) a TCP handshake, `"zefite-tcp-wire"` echo, and FIN teardown against `10.0.2.100:7777` via QEMU slirp `guestfwd` over both `virtio-net-pci` (CI runs `51136507193`, `51137111501` after `50bd13b`, and local QEMU slirp) and (NT06) `e1000` (CI runs `51381830040` on PR #9, `51387233248` on `main` `2946b2b`, and local QEMU slirp). `dhcp_auto` (N13) starts non-blocking automatic DHCP acquisition and bounded Ethernet RX pumping on link-up hardware NICs in production boots (verified in CI QEMU runs `51136507193` and `main` `51137111501` over both `virtio-net-pci` and `e1000`), while staying inactive when `ZEFITE_NET_SELFTEST` is enabled. Modern `0x1041` MMIO capabilities and MSI-X remain deferred. 802.11 Wi-Fi adapters (`wifi-generic`) are `UNSUPPORTED` (`-ENOTSUP`) due to absent firmware loader and 802.11 stack. See the [H18 report](phase-reports/PHASE_REPORT_H18_VIRTIO_NET_PCI.md), the [H19 report](phase-reports/PHASE_REPORT_H19_E1000_PCI.md), the [N13 report](phase-reports/PHASE_REPORT_N13_AUTO_DHCP.md), the [NT05 report](phase-reports/PHASE_REPORT_NT05_TCP_WIRE.md), the [NT06 report](phase-reports/PHASE_REPORT_NT06_E1000_WIRE.md), the [AR04 report](phase-reports/PHASE_REPORT_AUDIT_AR04_NET_WIRE.md), and the [AR05 report](phase-reports/PHASE_REPORT_AUDIT_AR05_ICMP_DNS_WIRE.md).
8. **Audio Codecs**:
   - Virtual PCM sink (`gp_audio` `VIRT_PCM_SINK`) is tested; AC97, Intel HDA, and `virtio-snd` hardware codecs remain deferred (`PARTIAL`).
9. **Display & Input**:
   - Double-buffered 32-bpp BGRA8888 GOP/VGA framebuffer, virtual input (`vinput`), and i8042 PS/2 keyboard/mouse (`ps2`, IRQ1/IRQ12) initialization are tested; the USB HID 1.11 Boot Protocol keyboard/mouse report codec (`usb_hid_boot`, H21) is host/build-verified ahead of xHCI controller bring-up. HDR, VRR, multi-GPU, 16-bpp modes, live xHCI USB HID transfers, and multitouch remain unsupported. See the [H21 report](phase-reports/PHASE_REPORT_H21_USB_HID_BOOT.md).

## 4. Security & Release Packaging
10. **No Autonomous Production Signing Keys**:
    - `scripts/package_release.ps1` generates deterministic SHA-256 manifests (`SHA256SUMS.txt`) and `RELEASE_METADATA.json` without any embedded or automated production signing keys. Official distribution requires out-of-band owner signing.
11. **No Hardware TPM/HSM Root of Trust in Host Prototype**:
    - Host tests do not exercise hardware TPM sealing.

## 5. Kernel Architecture
12. **Privileged Image Is Monolithic (Ring 0)**:
    - Every kernel object — drivers, filesystems, networking, desktop session, installer, boot manager — links into one privileged image and executes at CPL 0. Severable build components (ADR-0137 Stage 1) landed on 17 December 2026: `ZEFITE_COMPONENT_INSTALLER/DESKTOP/BOOTMGR/NET` CMake switches exclude subsystems from the image (all-on default byte-identical; installer+desktop+bootmgr-excluded boot verified in QEMU per push; `NET=OFF` kernel image 2,214,624 bytes), but the components remain in Ring 0 when present. Moving installer/desktop/bootmgr to Ring 3 services (Stage 2) and driver isolation behind a kernel DMA/IRQ shim (Stage 3) are implemented-and-verified proposals awaiting per-stage owner authorization. See [ADR-0137](adr/ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md).
13. **Single-CPU Execution Assumed**:
    - The kernel runs uniprocessor: no SMP bring-up, per-CPU runqueues, or remote TLB invalidation (vacuously satisfied single-CPU per the [VM08 report](phase-reports/PHASE_REPORT_AUDIT_VM08.md)). SMP decisions are owner-gated under [ADR-0138](adr/ADR-0138-MEMORY-MAPPING-CONTRACT.md).
