# Phase Report: Modern VirtIO 1.2 PCI MMIO Transport for Blk & Net (H22)

Date: 2026-12-27
Branch: `phase/h22-virtio-modern-transport` (based on `main` `ad007e6`)
Scope: Add shared VirtIO 1.2 modern PCI MMIO transport helpers to `virtio_modern.{h,c}` and wire modern non-transitional device support (`0x1042` block, `0x1041` net) into `virtio_blk.{h,c}` and `virtio_net_pci.{h,c}` alongside unchanged legacy `0x1001`/`0x1000` transports.

## Objective

H20 added bounded PCI capability list walking and VirtIO 1.2 capability parsing without bringing up modern queues. H22 completes the clean-room VirtIO 1.2 MMIO transport layer so non-transitional `virtio-blk-pci` (`0x1042`) and `virtio-net-pci` (`0x1041`) devices initialize and run polled split virtqueues over MMIO.

## Changes

- `kernel/include/zefite/drivers/virtio_modern.h` and `kernel/drivers/virtio_modern.c`:
  - Added VirtIO 1.2 Common Configuration register offsets (`0x00`..`0x38`), `VIRTIO_F_VERSION_1_HI`, `VIRTIO_COMMON_NO_VECTOR`, and injectable `virtio_modern_io_ops_t` / `virtio_modern_dev_t`.
  - Implemented `virtio_modern_map_pci_caps`, `virtio_modern_reset`, `virtio_modern_negotiate_features` (requires `VIRTIO_F_VERSION_1` and `FEATURES_OK` readback), `virtio_modern_calc_ring_layout` (Section 2.7 alignment), `virtio_modern_query_queue_size` (power-of-two validation + cap clamping), `virtio_modern_enable_queue` (alignment checks, 64-bit ring addresses, `msix_vec = 0xFFFF`, `queue_enable` readback, bounded notify offset), `virtio_modern_notify_queue`, `virtio_modern_set_driver_ok`, and `virtio_modern_set_failed`.
- `kernel/include/zefite/drivers/virtio_blk.h` and `kernel/drivers/virtio_blk.c`:
  - Added modern device config offsets, `virtio_modern_dev_t` state, `virtio_blk_modern_init_with_dev`, and `0x1042` probing in `virtio_blk_init()` after legacy `0x1001` devices (queue size capped at 64 entries to fit one 4 KiB page).
  - Updated `virtio_blk_submit()` to ring the modern MMIO doorbell when `is_modern` is set.
- `kernel/include/zefite/drivers/virtio_net_pci.h` and `kernel/drivers/net/virtio_net_pci.c`:
  - Added modern device config offsets, `VIRTIO_NET_PCI_HDR_LEN_LEGACY` (`10`) / `VIRTIO_NET_PCI_HDR_LEN_MODERN` (`12`) with `_Static_assert` against `VIRTIO_NET_PCI_SLOT_BYTES`, `vnp_free_queue`, `vnp_modern_setup_queue`, `virtio_net_pci_modern_init_with_dev`, and `0x1041` probing in `virtio_net_pci_init()` after legacy `0x1000` devices.
  - Updated TX/RX paths to use per-NIC `hdr_len` (zeroing 12 bytes including `num_buffers` on modern TX and stripping 12 bytes on modern RX) and modern MMIO doorbell notifications.
- `kernel/include/zefite/drivers/virtio_net.h`:
  - Aligned `VIRTIO_STATUS_*` macro tokens (`0x01U`..`0x80U`) with `virtio_modern.h` to eliminate macro redefinition warnings in `kernel_main.c`.
- `tests/unit/drivers/CMakeLists.txt`, `test_virtio_modern.c`, `test_virtio_blk.c`, `test_virtio_net_pci.c`:
  - Linked `virtio_modern.c` into `unit_tests_virtio_blk` and `unit_tests_virtio_net_pci`.
  - Added tests for transport reset/features/alignment/queue clamping/notify bounds, `VIRTIO_F_VERSION_1` and `FEATURES_OK` rejection, unaligned ring rejection, modern block read/write/flush/`-EROFS`/`-EIO`/truncated `device_cfg`, and modern net 12-byte header TX/RX/error paths.
- `docs/research/RESEARCH_NOTE_VIRTIO_MODERN_PCI.md` and `docs/known-issues.md`:
  - Updated OASIS VirtIO 1.2 citations and items 6-7.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 -j8 && ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (153/153, 32.48 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` (after `virtio_net.h` token alignment) | 0 | PASS (zero warnings; `zefite_kernel.bin` 14,070,848 B SHA-256 `2a0cbdc768159a90b3ab863b829dc4dec79f4619b5ad390a544f3755aba33136`; `BOOTX64.EFI` 708,096 B SHA-256 `a28b597543bb90b71dba8473f958a57a1607a040c3eee0b38aba1d35d9d2355b`) |
| `cmake --build build/b02 --target unit_tests_virtio_net unit_tests_virtio_modern unit_tests_virtio_blk unit_tests_virtio_net_pci -j8 && ctest --test-dir build/b02 -R "^unit_tests_virtio_" --output-on-failure` | 0 | PASS (4/4, 0.33 s, zero warnings) |
| Live QEMU `disable-legacy=on` boot check | N/A | NOT RUN in H22 (`qemu-system-x86_64` absent locally; added to CI in H23) |
| GitHub Actions CI (PR #11) | 0 | PASS (all 14/14 checks green, merged to `main` as `19326b1`) |

## Debug iterations

- First `build/kdef` compile emitted 5 `-Wmacro-redefined` warnings in `kernel_main.c` from `virtio_net.h` (`1`/`2`/`4`/`8`/`128`) vs `virtio_modern.h` (`0x01U`..`0x80U`). Aligned `virtio_net.h` status macros to `0x01U`..`0x80U`, rebuilt cleanly with zero warnings, and re-ran all 4 VirtIO unit test targets.

## Limits

- Polled split virtqueues only (no MSI/MSI-X, no packed virtqueues, no `MRG_RXBUF` or checksum offload).
- Live QEMU `disable-legacy=on` runtime testing for `0x1041`/`0x1042` is NOT RUN on this host; add CI coverage in a follow-up phase or run on a QEMU-equipped host.
- Committed on `phase/h22-virtio-modern-transport`.

## Files changed

- Modified: `kernel/include/zefite/drivers/virtio_modern.h`, `kernel/drivers/virtio_modern.c`, `kernel/include/zefite/drivers/virtio_blk.h`, `kernel/drivers/virtio_blk.c`, `kernel/include/zefite/drivers/virtio_net_pci.h`, `kernel/drivers/net/virtio_net_pci.c`, `kernel/include/zefite/drivers/virtio_net.h`, `tests/unit/drivers/CMakeLists.txt`, `tests/unit/drivers/test_virtio_modern.c`, `tests/unit/drivers/test_virtio_blk.c`, `tests/unit/drivers/test_virtio_net_pci.c`, `docs/research/RESEARCH_NOTE_VIRTIO_MODERN_PCI.md`, `docs/known-issues.md`
- Added: `docs/phase-reports/PHASE_REPORT_H22_VIRTIO_MODERN_TRANSPORT.md`
