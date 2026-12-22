# Phase Report: Intel e1000 (82540EM) PCI Network Driver (H19)

Date: 2026-12-22
Branch: `phase/h19-e1000-mmio`
Scope: Unpark the H19 Intel 82540EM (`0x8086:0x100E`) PCI Ethernet driver from `025cac5`, migrate BAR0 access to `vmm_map_mmio` and DMA ring/buffer management to `dma_io.h`, harden reset/bus-fault/allocation-failure paths, wire into `ZEFITE_COMPONENT_NET`, and expand host unit tests.

## Objective

The parked H19 WIP commit (`025cac5`) halted in QEMU when dereferencing raw physical BAR0 MMIO addresses before Phase B introduced `vmm_map_mmio`. This phase completes H19 with proper virtual MMIO mapping, direct-map DMA physical address translation, bounded soft-reset completion polling, out-of-range `RDH` guarding, leak-free allocation-failure cleanup, and ADR-0137 `ZEFITE_COMPONENT_NET` gating.

## Changes

- `kernel/include/zefite/drivers/e1000_pci.h`:
  - Added `E1000_RESET_POLLS` (`10000U`) for bounded `CTRL.RST` self-clear polling.
- `kernel/drivers/net/e1000_pci.c`:
  - Replaced raw physical BAR0 pointer dereference with `vmm_map_mmio(pdev->bars[0].base, (size_t)pdev->bars[0].size, &mmio_virt)` and reused `driver_mmio_read32`/`driver_mmio_write32` from `zefite/drivers/dma_io.h` (matching `ahci.c` and `nvme.c`).
  - Replaced custom `e1k_alloc_pages` and raw pointer casts with `driver_dma_alloc_pages`, `driver_dma_free_pages`, `driver_dma_phys`, and `driver_io_barrier` from `dma_io.h`.
  - Added `e1k_free_rings` and called it on every partial-allocation or registration failure path in `e1000_pci_probe_controller`.
  - Added bounded `CTRL.RST` self-clear polling returning `-ETIMEDOUT` if reset does not clear, followed by post-reset `IMC`/`ICR` re-masking before `CTRL.SLU`.
  - Added `hw_head_raw >= E1000_NUM_RX_DESC` guard in `e1000_pci_poll_rx` returning `-EIO` on invalid/bus-fault `RDH` reads.
  - Added compile-time `_Static_assert` checks for `NET_PKT_BUFFER_SIZE <= E1000_BUFFER_SIZE` and 128-byte ring length alignment.
- `kernel/kernel_main.c`:
  - Included `zefite/drivers/e1000_pci.h`, probed `e1000_pci_init()` after `virtio_net_pci_init()` and before software `virtio_net` fallback, and called `e1000_pci_poll_all()` in the idle loop, all guarded under `#if ZEFITE_COMPONENT_NET`.
- `CMakeLists.txt`:
  - Added `kernel/drivers/net/e1000_pci.c` to `ZEFITE_DRIVERS_SOURCES` and `ZEFITE_KERNEL_FULL_CORE` (automatically excluded by `kernel/CMakeLists.txt` when `ZEFITE_COMPONENT_NET=OFF`).
- `tests/unit/drivers/CMakeLists.txt` and `tests/unit/drivers/test_e1000_pci.c`:
  - Registered `unit_tests_e1000_pci` with `-Wall -Wextra`.
  - Simulated `CTRL.RST` self-clear in the mock and added `test_reset_timeout_and_invalid_rdh` and `test_ring_alloc_failure_no_leak` (asserting exact free-byte restoration on partial `-ENOMEM`).
- `docs/research/RESEARCH_NOTE_E1000_PCI.md`:
  - Updated the design decision note to reflect `vmm_map_mmio`, `dma_io.h`, reset polling, `RDH` guarding, and `ZEFITE_COMPONENT_NET` gating.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_e1000_pci && ctest --test-dir build/b02 -R unit_tests_e1000_pci --output-on-failure` | 0 | PASS (1/1, 0.09 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (148/148, 36.64 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,046,560 B SHA-256 `11EA8EB1D14FF438667FA24648158316D9913C7C5F4EAD8A6628CD299EA6621F`; `BOOTX64.EFI` 685,056 B SHA-256 `0ED203070A2ECCDBFF7DF364ACB719CE76AFD289634544534370E8EA6301B2EF`; zero warnings) |
| `cmake --build build/kexcl --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 13,850,944 B; zero warnings) |
| `cmake -B build/knonet -G Ninja ... -DZEFITE_BUILD_TESTS=OFF -DZEFITE_COMPONENT_NET=OFF && cmake --build build/knonet --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 2,214,624 B, exact match to ADR-0137 Stage 1 `NET=OFF` size; zero `e1000` symbols) |
| `objdump -dr` / `nm` inspection of `e1000_pci.c.obj`, `build/kdef/zefite_kernel.exe`, and `build/knonet/zefite_kernel.exe` | 0 | PASS (zero XMM/YMM instructions; relocations to `vmm_map_mmio`, `pmm_alloc_frames`, `pmm_free_frames`, and `__stack_chk_fail` confirmed; `e1000_pci_init` and `e1000_pci_poll_all` linked in `kdef` and absent in `knonet`) |
| QEMU `-device e1000` live-USB boot probe | 0 | PASS in GitHub Actions `live-usb-and-e2e.yml` run `51136507193` (PR #7) and `main` run `51137111501` (`[PASS] The kernel mapped BAR0 and initialized the emulated Intel e1000 PCI NIC.` + `[PASS] Production boot acquired DHCP lease 10.0.2.15 gw=10.0.2.2 over e1000.`); local run remains `BLOCKED` (`qemu-system-x86_64` absent) |

## Post-Merge QEMU Fix (CI Evidence)

- Initial CI QEMU `-nic user,model=e1000` probe (`51123699820`) caught a Double Fault right after `[NET] Loopback device (lo0) initialized`: `e1000_pci_probe_controller` allocated `e1000_pci_nic_t probe` on the kernel stack (`sub $0x309c0, %rsp`, 199,104 B).
- Fixed in `9048b23` (`391ae51` on PR #6) by probing directly inside the static BSS slot `g_e1000_pci.nics[g_e1000_pci.nic_count]`, reducing the stack frame to `0xd8` B (216 B). Subsequent CI QEMU runs `51136507193` and `main` `51137111501` passed both BAR0 initialization and production auto-DHCP over `e1000`.

## Limits

- Bare-metal QEMU runtime verification is verified in CI (`51136507193`, `51137111501`); local QEMU execution remains `BLOCKED` (`qemu-system-x86_64` absent on this host).
- Polled operation only (no MSI/MSI-X, no TX/RX checksum offload, no jumbo frames, legacy 16-byte descriptors only).
- Single-active-NIC probe ordering (`virtio-net-pci` -> `e1000-pci` -> software `virtio_net`) means QEMU invocations attaching `virtio-net-pci` keep their existing behavior unchanged.
- `net_wire_selftest.c` still targets `virtio_net_pci_get_nic(0U)` specifically; extending wire self-testing to e1000 is left for a follow-up phase.

## Next Step

Run a Tier 3 QEMU `-nic user,model=e1000` boot probe (confirming `[E1000] PCI NIC initialized` and no `#PF` fault) before promoting runtime status, or authorize the next single micro-phase (e.g., auto-DHCP on boot, TCP wire self-test, or ADR-0138 P1-P4 / ADR-0137 Stage 2).
