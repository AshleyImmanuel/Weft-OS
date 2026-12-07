# Phase Report — H16: PCIe NVMe Block Storage Driver

- Title: Clean-Room PCIe NVMe Queue Block Driver (`nvme`)
- Date: 2026-12-07
- Branch: `main` (base `295c2c1`)
- Status: PASS (host suite `151/151`; QEMU OVMF boot on i440FX without NVMe and q35 with `-device nvme`)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64-ucrt-posix-seh), CMake 4.4.2, Ninja 1.13.2, QEMU (`build/qemu-runner`), OVMF `edk2-x86_64-code.fd` / `edk2-i386-vars.fd` (`build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an original clean-room PCIe NVMe block driver (`nvme.h` / `nvme.c`) built on `pci.c` (`pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_NVME, PCI_PROGIF_NVME, 0)`), registered with the `device_t` block layer and `live_policy` write guard.

- `nvme_init()` discovers BAR0 MMIO via PCI, enables MMIO decoding and bus mastering, and returns `-ENODEV` when no NVMe controller is present.
- `nvme_init_with_ops()` validates `CAP` (`MPSMIN == 0`, `CSS` NVM, `DSTRD <= 8`, `MQES >= 1`), masks interrupts via `INTMS`, disables any pre-enabled controller (`CC.EN=0`, `CSTS.RDY==0`), allocates 4 KiB-aligned Admin SQ/CQ, I/O SQ/CQ #1, and DMA bounce page, enables `CC.EN=1`, runs Identify Controller (`CNS=1`), creates I/O CQ/SQ #1, and probes active namespaces (`CNS=0`) registering `nvme0n<nsid>` block devices.
- Block `read`/`write`/`flush` issue NVM `READ` (`0x02`) / `WRITE` (`0x01`) / `FLUSH` (`0x00`), enforce sector alignment and non-wrapping `total_bytes - offset` bounds, and refuse writes when `DEV_FLAG_READONLY` or `live_policy_check_device_write` denies.
- `unit_tests_nvme` covers invalid args, pre-enabled reset + non-zero `DSTRD`, 512B and 4096B sector sizes, SQ/CQ ring wraparound and CQE phase-tag inversion across 48 I/O commands, multi-chunk transfers, EOF/wrapping bounds, RO guard, capability rejections, and controller/CQ error paths.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/nvme.h`
  - `kernel/drivers/nvme.c`
  - `tests/unit/drivers/test_nvme.c`
  - `docs/research/RESEARCH_NOTE_NVME_DRIVER.md`
  - `docs/phase-reports/PHASE_REPORT_H16_NVME.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/nvme.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_nvme`)
  - `kernel/kernel_main.c` (calls `nvme_init()` after `ahci_init()`, promotes `nvme-pcie` matrix entry to `PARTIAL` when namespaces are probed)
  - `docs/known-issues.md` (updated storage controller status with NVMe scope and limits)
  - `docs/testing/HARDWARE_MATRIX.md` (updated `nvme-pcie` entry from `UNSUPPORTED` to `PARTIAL`)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` | 0 | PASS |
| `cmake --build build -j 4` | 0 | PASS (0 compiler warnings) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`151/151`, includes `unit_tests_nvme`) |
| `scripts/build_usb_image.ps1` | 0 | PASS (determinism check, SHA-256 `CAE1A2ACE50DFAC40FD7019B72B11CA5B60093A870CCA3671FC82B7166B65602`) |
| `scripts/test_qemu_usb.ps1 -Graphics -SkipBuild` (i440FX, no NVMe) | 0 | PASS; serial: `[NVME] No NVMe controller present (-19)`; RO disk digest matched |
| Disposable QEMU q35 boot with `-device nvme,drive=nvme0,serial=ZEFITE-NVME-01` | 0 | PASS; serial: `[PCI] 0:2.0 vendor=0x1b36 device=0x10 class=1.8.2 irq=11`, `[NVME] Controller initialized (1 namespace(s))`, `[HW] Matrix initialized (12 entries: 7 tested, 3 partial, 1 unsupported); probe rc=0 (scanned=7)`; `nvme.img` SHA-256 unchanged |

Not run: DMA write and flush against QEMU or physical NVMe hardware (host mock only). No physical NVMe controller was tested.

## Design Sources

Written independently from the NVM Express Base Specification 1.4/2.0 and NVM Command Set Specification. Recorded in [RESEARCH_NOTE_NVME_DRIVER.md](../research/RESEARCH_NOTE_NVME_DRIVER.md). No kernel source was copied or ported.

## Known Limitations

- Polled single Admin SQ/CQ and single I/O SQ/CQ #1 with 4 KiB DMA bounce page (no interrupts/MSI-X, multi-queue, or multi-page PRP lists).
- Controller BAR0 MMIO and DMA frames use physical identity mapping consistent with `ahci.c` and the kernel heap.
- Static `hw_matrix_load_defaults` keeps `nvme-pcie` as `UNSUPPORTED` so existing H05 matrix unit tests remain invariant; runtime `init_hardware_platform()` updates it to `PARTIAL` when namespaces are detected.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
