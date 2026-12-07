# Phase Report — H17: Legacy/Transitional VirtIO-Blk PCI Block Driver

- Title: Clean-Room VirtIO-Blk PCI Storage Driver (`virtio_blk`)
- Date: 2026-12-07
- Branch: `main` (base `7aeeee2`)
- Status: PASS (host suite `152/152`; QEMU OVMF i440FX smoke boot with `-device virtio-blk-pci,drive=internal`)
- Environment and tool versions: Windows PowerShell 5.1, `gcc.exe` 16.2.0 (MinGW-W64 x86_64-ucrt-posix-seh), CMake 4.4.2, Ninja 1.13.2, QEMU (`build/qemu-runner`), OVMF `edk2-x86_64-code.fd` / `edk2-i386-vars.fd` (`build/qemu-firmware`)

## Objective and Acceptance Criteria

Implement an original clean-room Legacy/Transitional VirtIO-Blk PCI block driver (`virtio_blk.h` / `virtio_blk.c`) built on `pci.c` (`0x1AF4:0x1001`, BAR0 I/O), registered with the `device_t` block layer (`vda`, `vdb`, ...), `hw_storage_guard` (`vda`/`vdb` internal-disk classification), and `live_policy` write guard.

- `virtio_blk_init()` enumerates all `0x1AF4:0x1001` PCI functions with valid I/O BAR0, enables PCI I/O decoding and bus mastering, and returns `-ENODEV` when absent.
- `virtio_blk_init_with_ops()` executes VirtIO status reset, `ACK`/`DRIVER`, feature negotiation (`VIRTIO_BLK_F_RO`, `VIRTIO_BLK_F_BLK_SIZE`, `VIRTIO_BLK_F_FLUSH`), reads 64-bit sector capacity and `QUEUE_NUM`, allocates 4 KiB-aligned split virtqueue pages (`desc`/`avail` + 4 KiB-aligned `used`) and request/DMA pages, programs `QUEUE_PFN`, sets `DRIVER_OK`, and registers `vda`+ block devices.
- Block `read`/`write`/`flush` submit 2- or 3-descriptor chains and poll `used->idx`, enforce 512-byte sector alignment and non-wrapping `total_bytes - offset` bounds, respect hardware `VIRTIO_BLK_F_RO` (`DEV_FLAG_READONLY`), and refuse writes under `live_policy_check_device_write`.
- `unit_tests_virtio_blk` covers invalid args, pre-flight reset + `RO`/`BLK_SIZE`/`FLUSH` negotiation, multi-chunk transfers across the 4 KiB bounce page, EOF/wrapping bounds, `live_policy` guard, zero-capacity and non-power-of-two queue rejections, and `IOERR`/`UNSUPP` status responses.

## Review Note (Host Test Low-Address Arena)

Legacy VirtIO `QUEUE_PFN` is a 32-bit physical page frame number (`phys >> 12`, max 16 TiB). Under `ZEFITE_HOST_TEST` on 64-bit Windows, static `.bss` buffers load near `0x7FF6...` (`> 16 TiB`), triggering the `vring_pfn > 0xFFFFFFFFULL` guard and truncating 32-bit `QUEUE_PFN`. `test_virtio_blk.c` allocates its host heap pool below 16 TiB via `VirtualAlloc` (or `mmap` on POSIX) so both the 32-bit PFN guard and mock `queue_pfn << 12` decoding run unchanged without weakening the driver check.

## Files Changed

- Added:
  - `kernel/include/zefite/drivers/virtio_blk.h`
  - `kernel/drivers/virtio_blk.c`
  - `tests/unit/drivers/test_virtio_blk.c`
  - `docs/research/RESEARCH_NOTE_VIRTIO_BLK.md`
  - `docs/phase-reports/PHASE_REPORT_H17_VIRTIO_BLK.md`
- Modified:
  - `CMakeLists.txt` (added `kernel/drivers/virtio_blk.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`)
  - `tests/unit/drivers/CMakeLists.txt` (registered `unit_tests_virtio_blk`)
  - `kernel/kernel_main.c` (calls `virtio_blk_init()` after `nvme_init()`)
  - `kernel/hw/hw_storage_guard.c` (recognizes `vda`/`vdb` as internal disks)
  - `docs/known-issues.md` (updated storage controller status with VirtIO-Blk scope and limits)
  - `docs/testing/HARDWARE_MATRIX.md` (added `qemu-virtio-blk` row as `PARTIAL`)

## Verification Evidence

| Check | Exit | Result |
|---|---:|---|
| `cmake -S . -B build -G Ninja` | 0 | PASS |
| `cmake --build build -j 4` | 0 | PASS (0 compiler warnings) |
| `ctest --test-dir build -j 4 --output-on-failure` | 0 | PASS (`152/152`, includes `unit_tests_virtio_blk`) |
| `scripts/build_usb_image.ps1` | 0 | PASS (determinism check, SHA-256 `DCA1CB3ABE182B5DC934EF95C316CD44022CA25288751FD92BE17EECBA451C4D`) |
| `scripts/test_qemu_usb.ps1 -Graphics -SkipBuild` (i440FX with `-device virtio-blk-pci,drive=internal`) | 0 | PASS; serial: `[PCI] 0:3.0 vendor=0x1af4 device=0x1001 class=1.0.0 irq=11`, `[VIRTIO-BLK] Initialized (1 drive(s))`, `[HW] Matrix initialized ... probe rc=0 (scanned=7)`; `internal.img` SHA-256 unchanged |

Not run: VirtIO-Blk DMA write and flush against QEMU/KVM or physical hardware (host mock only). Modern-only VirtIO 1.0 (`0x1042`) PCI capability transport is not implemented.

## Design Sources

Written independently from the OASIS Virtual I/O Device (VIRTIO) Specification v1.2 (Sections 2.1, 2.6, 4.1.5, 5.2). Recorded in [RESEARCH_NOTE_VIRTIO_BLK.md](../research/RESEARCH_NOTE_VIRTIO_BLK.md). No kernel source was copied or ported.

## Known Limitations

- Polled single split virtqueue with 4 KiB DMA bounce page; no MSI-X/INTx interrupt handler, multi-queue, or indirect descriptors.
- Legacy BAR0 I/O transport (`0x1AF4:0x1001`) only; modern-only `0x1042` MMIO PCI capabilities remain deferred.

## Stop Confirmation

Stopped at module boundary after verification and reporting: YES.
