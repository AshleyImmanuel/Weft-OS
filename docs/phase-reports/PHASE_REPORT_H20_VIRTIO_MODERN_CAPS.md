# Phase Report: PCI Capability Walker & VirtIO 1.0+ Modern Capability Parser (H20)

Date: 2026-12-22
Branch: `phase/h20-virtio-modern-caps` (based on `phase/r15-bootmgr-efi-var`)
Scope: Add bounded, cycle-safe PCI capability list traversal (`pci_find_cap`) and a read-only clean-room VirtIO 1.2 modern PCI capability parser (`virtio_modern_parse_caps`, `virtio_modern_notify_offset`) as the foundation for modern-only `0x1041` (net) and `0x1042` (blk) transports.

## Objective

Both `virtio_blk.c` (H17) and `virtio_net_pci.c` (H18) support only legacy BAR0 I/O transport (`0x1001`/`0x1000`), and `pci.c` lacked capability list walking. H20 adds safe PCI capability discovery and validated VirtIO 1.2 structure parsing without changing legacy driver behavior.

## Changes

- `kernel/include/zefite/drivers/pci.h` and `kernel/drivers/pci.c`:
  - Added `PCI_REG_CAP_PTR`, `PCI_STATUS_CAP_LIST`, `PCI_CAP_ID_VENDOR`, `PCI_CAP_LIST_MAX_STEPS` (`48`).
  - Added `pci_find_cap(pdev, cap_id, start_offset)`: checks `PCI_STATUS_CAP_LIST`, enforces DWORD-aligned pointers `>= 0x40`, stops on zero, self-loop, or `48`-step cap.
- `kernel/include/zefite/drivers/virtio_modern.h` and `kernel/drivers/virtio_modern.c`:
  - Defined OASIS VirtIO 1.2 modern IDs (`0x1041`, `0x1042`), capability types (`COMMON`, `NOTIFY`, `ISR`, `DEVICE`, `PCI_CFG`), and status bits.
  - Implemented `virtio_modern_parse_caps(pdev, out_caps)` validating `cap_len >= 16` (`>= 20` for `NOTIFY_CFG`), non-IO valid MMIO BARs, and overflow-safe `offset + length <= bar.size`; returns `-ENOENT` if `COMMON`, `NOTIFY`, or `ISR` is missing.
  - Implemented `virtio_modern_notify_offset(caps, queue_notify_off, out_bar_offset)` rejecting doorbells outside `notify.length` (`-ERANGE`).
- `CMakeLists.txt`: added `kernel/drivers/virtio_modern.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE`.
- `tests/unit/drivers/CMakeLists.txt` and `tests/unit/drivers/test_virtio_modern.c`: registered `unit_tests_virtio_modern` (`-Wall -Wextra`) covering multi-cap discovery, notify-doorbell math/bounds, self-looping cycle termination, `offset + length` overflow rejection, truncated `NOTIFY_CFG`, and NULL/missing-required errors.
- `docs/research/RESEARCH_NOTE_VIRTIO_MODERN_PCI.md`: recorded OASIS VirtIO 1.2 and PCI 3.0 spec citations.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_virtio_modern unit_tests_pci -j8 && ctest --test-dir build/b02 -R "^(unit_tests_virtio_modern\|unit_tests_pci)$" --output-on-failure` | 0 | PASS (`unit_tests_pci` 0.11 s, `unit_tests_virtio_modern` 0.08 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (151/151, 25.45 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,054,816 B SHA-256 `C2AAB1B1E0A191A595A1EEC988F2D4413918C9CF71B3A46E4AB1E971ED4C5138`; `BOOTX64.EFI` 693,760 B SHA-256 `80A10813503C3AD6A42E8AAF3D6A7730005234AD7AD427C6D88B879CA6465934`; zero warnings) |

## Limits

- Capability discovery and bounds validation only; modern VirtIO MMIO queue bring-up (`0x1041`/`0x1042`) is deferred to a follow-up phase.
- Not yet tested against live QEMU `disable-legacy=on` devices.

## Next Step

Push the branch stack (`H19 -> N13 -> AU01 -> CI02 -> NT05 -> R15 -> H20`) to verify CI QEMU gates, or authorize the next single micro-phase (e.g., modern VirtIO-Blk/Net MMIO transport, or owner sign-off on `ADR-0138` P1–P4 / `ADR-0137` Stage 2).
