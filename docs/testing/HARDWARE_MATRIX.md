# Zefite OS Hardware Compatibility Matrix (Phase H05-H10)

## Classification Labels

- `TESTED`: Exercised with automated pass evidence on the named target environment.
- `PARTIAL`: Core driver/logic works or passes in host tests, with known feature gaps or pending QEMU/bare-metal execution.
- `UNSUPPORTED`: Explicitly refused by kernel hardware policy; no production driver or firmware support exists.
- `UNVERIFIED`: Not yet executed on the named physical or virtual target.

The evidence column identifies the test environment for each device. The working-tree USB image has also been tested in QEMU/OVMF. Physical hardware remains unverified.

## Hardware & Virtual Target Matrix

| Target ID | Machine / Device | Class | Driver / Module | Status | Evidence | Known Issues / Limits |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `host-test-env` | Host x86_64 C17 Unit/Integration Harness | Platform | `hw_probe` / `hw_matrix` | `TESTED` | Host GCC 16.2 unit + integration suites (`tests/unit/hw/`, `tests/integration/test_hw_matrix.c`) | Simulated hardware backends; not bare-metal |
| `qemu-fb0` | QEMU x86_64 Standard VGA / GOP Framebuffer (`0x1234:0x1111`) | Display | `fb0` (`framebuffer.c`, `hw_display_input.c`) | `TESTED` | USB smoke with `-Graphics` registered 1280 × 800 × 32 bpp in the guest. Host tests cover presentation. [R14 report](../phase-reports/PHASE_REPORT_R14.md) | Desktop output remains unverified. HDR, VRR and multi-GPU are unsupported. |
| `qemu-vinput-kbd` | QEMU Virtual / PS/2 Keyboard | Input | `vinput` (`hw_display_input.c`) | `TESTED` | `unit_tests_hw_display_input` queue health + PS/2 scancode vector `0x1E` PASS | USB HID boot protocol not implemented |
| `qemu-vinput-mouse` | QEMU Virtual / PS/2 Mouse | Input | `vinput` (`hw_display_input.c`) | `TESTED` | `test_hw_matrix` integration probe + PS/2 3-byte decoder | Multitouch / touchscreen unsupported |
| `qemu-virtio-net` | QEMU VirtIO-Net Paravirtual NIC (`0x1AF4:0x1000`) | Network | `virtio_net`, `virtio_net_pci`, `hw_net_path` | `TESTED` | `unit_tests_hw_net_path`, `unit_tests_virtio_net`, `unit_tests_virtio_net_pci` + QEMU i440FX `-device virtio-net-pci` (`0:3.0` probe, MAC `52:54:00:12:34:78`, `link=up`) | Polled legacy BAR0 I/O; modern `0x1041`, MSI-X, and live QEMU wire TX/RX deferred; 1 active path |
| `qemu-ata-pio` | QEMU IDE/ATA PIO Primary Disk (`0x8086:0x7010`) | Storage | `ata`, `hw_storage_guard` | `PARTIAL` | Host fixtures exercise read-only identification and write protection. | The USB smoke run probed ATA controllers and continued without a mounted root filesystem. |
| `qemu-vblk-ram` | Virtual Block Device (`vblk`) | Storage | `vblk`, `hw_storage_guard` | `TESTED` | `unit_tests_hw_storage_guard` RO MBR/GPT probe (0 bytes mutated) + destructive write block + plan gate | In-memory image only |
| `qemu-virtio-blk` | QEMU VirtIO-Blk PCI Disk (`0x1AF4:0x1001`) | Storage | `virtio_blk` | `PARTIAL` | `unit_tests_virtio_blk` host suite + QEMU i440FX `test_qemu_usb.ps1` (`vda` probed, sector 0 RO read, digest invariant) | Legacy BAR0 I/O polled single queue; modern `0x1042` & MSI-X deferred; write/flush host-mock only |
| `acpi-pm-fadt` | QEMU / PC ACPI S5 & 8042 Reset | Power | `hw_power` | `PARTIAL` | `unit_tests_hw_power` clean shutdown/reboot, flush failure abort, crash marker recovery | Bare-metal `outw(0x604)`/`outb(0x64)` ports compiled freestanding, QEMU execution pending |
| `virt-pcm-audio` | Virtual PCM Audio Sink | Audio | `gp_audio` | `PARTIAL` | Stage H `unit_tests_gp_audio` virtual PCM ring verified | AC97 / Intel HDA / virtio-snd deferred |
| `nvme-pcie` | NVMe PCIe Storage Controller (`0x1B36:0x0010`) | Storage | `nvme` (`nvme.c`) | `PARTIAL` | `unit_tests_nvme` host suite + QEMU q35 `-device nvme` (1 namespace probed, sector 0 RO read, digest invariant); static H05 defaults retain `UNSUPPORTED` until runtime probe | Polled single I/O queue; MSI-X deferred; DMA write/flush host-mock only |
| `wifi-generic` | Generic 802.11 Wi-Fi Adapter (`0x8086:0x2723`) | Network | None | `UNSUPPORTED` | `hw_net_path_connect` refuses with `-ENOTSUP` | No firmware loader or 802.11 stack |
| `baremetal-laptop-x64` | Physical x86_64 UEFI Reference Laptop | Platform | None | `UNVERIFIED` | Not run | Pending H02/H03/H12 live-USB & physical hardware gate |

## Diagnostic & Safety Guarantees (H06-H10)

1. **Display & Input (H06)**: Probes verify resolution, pitch, 24/32-bpp format, MMIO presence, connection state, and queue overflow without altering desktop settings.
2. **Single-Path Networking (H07)**: `hw_net_path` allows at most one active NIC or Wi-Fi connection at any time (`-EBUSY` on concurrent connect), refuses unsupported adapters (`-ENOTSUP`), handles link drops (`-ENETDOWN`), and never logs raw passphrases.
3. **Storage Safety (H08)**: `hw_storage_guard` performs read-only sector 0 identification (`MBR`/`GPT`/`RAW`) with zero writes, and blocks destructive writes (`-EPERM` / `-EROFS` / `-EACCES`) unless an explicit owner-approved, size-matched, LBA-bounded disposable test plan is active.
4. **Power & Crash Recovery (H09)**: `hw_power` executes registered critical flush hooks before persisting a checksummed `CLEAN` marker and invoking ACPI/8042 backends; critical flush failures abort unsafe shutdown (`force == false`), and interrupted sessions are detected on the next boot.
5. **Secret-Redacted Diagnostics (H10)**: `hw_diag_log` automatically redacts credential patterns (`password`, `passwd`, `passphrase`, `psk`, `secret`, `token`, `api_key`, `apikey`, `auth`, `bearer`, `private_key`, `credential`, `cookie`, `key`) into `[REDACTED]`, rejects unsafe export paths (`..`, `/dev/`, `/boot/`, `/efi/`, `/etc/`), and outputs SHA-256 checksummed diagnostic bundles.
