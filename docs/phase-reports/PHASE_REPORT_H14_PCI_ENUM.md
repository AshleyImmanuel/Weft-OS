# Phase Report — H14: PCI Configuration Space and Bus Enumerator

- Title: Clean-Room PCI Type-1 Configuration Space & Bus Enumerator (`pci`)
- Date: 2026-12-06
- Branch: `main` / `experimental/research-baseline`
- Status: PASS (Host suite `149/149` and QEMU OVMF `-Graphics` live USB boot verified)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64), CMake, Ninja, QEMU + OVMF (`build/qemu-runner`, `build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an original x86-64 PCI Type-1 configuration space (`0xCF8`/`0xCFC`) bus enumerator (`pci.h` / `pci.c`) with multi-function discovery, 32-bit/64-bit MMIO and I/O BAR sizing, device lookup (`pci_find_by_id`, `pci_find_by_class`), command register enable helpers (`pci_enable_io`, `pci_enable_mmio`, `pci_enable_bus_master`), and wire `pci_init()` into `kernel_main.c`.

- `pci_init_with_ops()` and `pci_init()` scan buses `0..255`, devices `0..31`, and functions `0..7` (checking `header_type & 0x80` for multi-function devices).
- `pci_probe_bars()` masks `IO`/`MEM` decode during BAR sizing, decodes 32-bit I/O, 32-bit MMIO, and 64-bit MMIO BARs, restores original BAR and command values, and skips host/non-type-0 bridges.
- `unit_tests_pci` passes invalid-argument, multi-function, 32-bit I/O + 64-bit MMIO BAR sizing, restoration, lookup, and bus-master enable checks.
- Full CTest (`149/149`) passes with zero warnings under `-Wall -Wextra`, and QEMU OVMF boot enumerates all 7 virtual PCI functions on the emulated machine.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/pci.h`
  - `kernel/drivers/pci.c`
  - `tests/unit/drivers/test_pci.c`
  - `docs/phase-reports/PHASE_REPORT_H14_PCI_ENUM.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/pci.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_pci`)
  - `kernel/kernel_main.c` (invoked `pci_init()` and logged discovered PCI devices)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake --build build -j 4` | 0 | PASS (`zefite_kernel.bin`: `12,526,400` B; `BOOTX64.EFI`: `625,664` B; zero warnings) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`149/149` tests in `39.82` s, including `unit_tests_pci`) |
| `scripts/build_usb_image.ps1` | 0 | PASS (`67,108,864` B, two-build SHA-256 `6d7e03012f216719cff32724e0395d9167e633d66ac9299de3112aa6b37802f4`) |
| `scripts/test_qemu_usb.ps1 -Graphics` | 0 | PASS (`[PCI] Enumerated 7 PCI function(s)`: `8086:1237`, `8086:7000`, `8086:7010`, `8086:7113`, `1b36:000d` xHCI, `1af4:1001` VirtIO-Blk, `1234:1111` VGA; RO disk digest matched) |

## Known Limitations

- Scans Type-1 PCI buses `0..255` via `0xCF8`/`0xCFC`; PCIe ECAM / MMCONFIG and device-specific AHCI/NVMe/xHCI MMIO drivers remain for subsequent modules.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
