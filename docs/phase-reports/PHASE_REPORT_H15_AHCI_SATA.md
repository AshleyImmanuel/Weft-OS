# Phase Report — H15: AHCI SATA HBA DMA Storage Driver

- Title: Clean-Room AHCI 1.x SATA HBA Driver (`ahci`)
- Date: 2026-12-07
- Branch: `main` (base `d356ab6`)
- Status: PASS (host suite `150/150`; QEMU OVMF boot on i440FX and q35 with an AHCI disk)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64-ucrt-posix-seh), CMake, Ninja, QEMU 11.1.93 (`v11.2.0-rc3-12135-g148a6f05c2`, `build/qemu-runner`), OVMF `edk2-x86_64-code.fd` / `edk2-i386-vars.fd` (`build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an original AHCI SATA HBA block driver (`ahci.h` / `ahci.c`) built on the PCI enumerator (`pci_find_by_class(PCI_CLASS_STORAGE, PCI_SUBCLASS_SATA, PCI_PROGIF_AHCI, 0)`) and registered with the unified `device_t` block layer and the `live_policy` write guard.

- `ahci_init()` discovers the AHCI BAR5 MMIO window via PCI, enables MMIO decoding and bus mastering, and returns `-ENODEV` on machines without an AHCI HBA (e.g. QEMU i440FX).
- `ahci_init_with_ops()` enables `GHC.AE`, scans implemented ports with a present, active link (`PxSSTS DET==3 && IPM==1`), sets up the Command List / Received FIS / Command Table and a DMA bounce page, enables FIS receive, requires an ATA signature (`PxSIG == 0x00000101`), runs `IDENTIFY DEVICE (0xEC)` and registers `ahciN` block devices.
- Block `read`/`write`/`flush` issue 48-bit `READ DMA EXT` / `WRITE DMA EXT` / `FLUSH CACHE EXT` (`0x25`/`0x35`/`0xEA`), require sector alignment, and refuse writes on `DEV_FLAG_READONLY` or `live_policy_check_device_write` denial.
- `unit_tests_ahci` covers invalid arguments, IDENTIFY parsing, DMA read/write/flush, multi-command transfers, end-of-disk and wrapping-offset bounds, alignment refusal, read-only guard, and probe failure paths.

## Review Fixes Applied Before Commit

The first draft of this phase was reviewed and tested against an emulated AHCI controller before commit. Changes:

1. Port signature read before FIS receive was enabled. On QEMU q35 the firmware hands ports over with `PxCMD=0x6` (FRE clear) and `PxSIG=0xFFFFFFFF`, so the draft rejected the attached disk with `-ENOTSUP` and registered 0 drives. The probe now programs CLB/FB, sets `PxCMD.FRE`, waits for a valid signature, then checks for ATA before setting `PxCMD.ST`. The host mock now models this firmware state, and the old ordering fails the test (`ahci_get_drive_count() == 1U` assertion).
2. Read/write bounds used `offset + count`, which can wrap. A write at offset `2^64 - 512` passed the check and wrote outside the mock disk (the old code segfaults under the new test). Bounds now compare `count` against `total_bytes - offset`.
3. Only `*_EXT` commands are issued, so drives without the 48-bit feature set (IDENTIFY word 83 bit 10) are now skipped instead of failing every transfer. Drives reporting 0 sectors are skipped.
4. Without `CAP.S64A`, DMA pages above 4 GiB are refused instead of being programmed with truncated upper bits.
5. A probe that fails after the port engines were pointed at driver pages now stops the port. Those pages are kept, not freed, because a stop that timed out may leave the HBA writing the Received FIS area.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/ahci.h`
  - `kernel/drivers/ahci.c`
  - `tests/unit/drivers/test_ahci.c`
  - `docs/phase-reports/PHASE_REPORT_H15_AHCI_SATA.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/ahci.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_ahci`)
  - `kernel/kernel_main.c` (calls `ahci_init()` after `ata_subsystem_init()`)
  - `docs/known-issues.md` (storage controller status and AHCI limits)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` | 0 | PASS |
| `cmake --build build -j 4` | 0 | PASS (0 compiler warnings) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`150/150`, includes `unit_tests_ahci`) |
| Mutation: revert bounds fix, run `unit_tests_ahci` | non-zero | FAIL as expected (SegFault), fix restored |
| Mutation: revert signature ordering fix, run `unit_tests_ahci` | non-zero | FAIL as expected (assertion at `test_ahci.c:173`), fix restored |
| `scripts/build_usb_image.ps1` | 0 | PASS (determinism check, image SHA-256 `52689109C767C3EC8178BB3E9A4C3FB938B0E1554B843EADBB47A412B7CBB3CC`) |
| `scripts/test_qemu_usb.ps1 -Graphics -SkipBuild -OvmfCode ... -OvmfVars ...` (i440FX) | 0 | PASS; serial: `[AHCI] No AHCI SATA controller present (-19)`; read-only disk digest matched |
| Ad-hoc q35 boot with AHCI disk (command below) | 0 | PASS; serial: `[AHCI] SATA controller initialized (1 drive(s))`, live root mounted, framebuffer initialized; SATA image digest unchanged |
| Ad-hoc q35 boot with temporary read-back probe (not committed) | 0 | PASS; `model='ZEFITE-Q35-SATA' sectors=16384 rc=0 n=1024 marker='ZEFITE-Q35-AHCI-MARKER'` read from byte offset 1024 of the disk image |

QEMU must be on `PATH` for `test_qemu_usb.ps1`; with the repository-local runner:

```powershell
$env:Path = (Resolve-Path build/qemu-runner).Path + ';' + $env:Path
$fw = (Resolve-Path build/qemu-firmware).Path
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\test_qemu_usb.ps1 -Graphics -TimeoutSeconds 60 -SkipBuild `
  -OvmfCode "$fw\edk2-x86_64-code.fd" -OvmfVars "$fw\edk2-i386-vars.fd"
```

The q35 check is not scripted in the repository. It ran from a disposable directory containing copies of the OVMF vars and live USB image and a new 8 MiB zero-filled `sata.img`:

```text
qemu-system-x86_64 -machine q35 -nodefaults -nic none -no-reboot -display none -m 256M
  -drive if=pflash,unit=0,format=raw,readonly=on,file=<edk2-x86_64-code.fd>
  -drive if=pflash,unit=1,format=raw,file=vars.fd
  -device qemu-xhci,id=xhci
  -drive if=none,id=live,format=raw,readonly=on,file=live.img
  -device usb-storage,bus=xhci.0,drive=live,bootindex=1
  -drive if=none,id=sata,format=raw,file=sata.img
  -device ide-hd,drive=sata,bus=ide.0,model=ZEFITE-Q35-SATA
  -device VGA -serial file:serial.log
```

Not run: DMA write and flush against emulated or physical hardware (host mock only). No physical AHCI controller was tested.

## Design Sources

Written from the Serial ATA AHCI 1.3.1 specification (register layout, command list / FIS / PRDT structures, port start/stop and FIS receive sequencing) and the ATA/ATAPI Command Set (ACS) command opcodes and IDENTIFY DEVICE words 27-46, 60-61, 83 and 100-103. No kernel source was copied or ported.

## Known Limitations

- Polling, single command slot (`slot 0`), 4 KiB bounce buffer per drive; no interrupts, NCQ, hot-plug, port multipliers or ATAPI.
- DMA pages and BAR5 MMIO are accessed through the physical identity mapping, the same assumption the kernel heap makes today.
- Pages for a port whose probe fails after setup are not reclaimed.

## Follow-ups (not in this phase)

- `device_write()` and `device_read()` in `kernel/drivers/device.c` check `offset + count > max_bytes`, which can wrap for very large `count`. The AHCI driver has its own non-wrapping check, so it is not exposed, but other block drivers may be.
- Add a q35 + AHCI mode to `scripts/test_qemu_usb.ps1` so the hardware path is covered by a repeatable script.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
