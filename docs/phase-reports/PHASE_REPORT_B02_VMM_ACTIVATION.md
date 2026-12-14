# Phase B02 — Kernel-Owned Page-Table Activation, MM Hardening, and Driver DMA Separation

14 December 2026. Branch `phase/b02-vmm-activation` from `3d3cae3` (`EX02`). Implements [ADR-0135](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md) (with accepted NX-enablement and huge-page amendments) and resolves [PM01](../../audit/FINDINGS.md#pm01--confirmed-defect--high), [PM03](../../audit/FINDINGS.md#pm03--performance-concern--medium), [VM01](../../audit/FINDINGS.md#vm01--confirmed-defect--critical), [VM02](../../audit/FINDINGS.md#vm02--confirmed-defect--high), [VM04](../../audit/FINDINGS.md#vm04--potential-defect--high), [VM05](../../audit/FINDINGS.md#vm05--confirmed-defect--high), [VM06](../../audit/FINDINGS.md#vm06--confirmed-defect--medium), [VM07](../../audit/FINDINGS.md#vm07--confirmed-defect--medium), [HP01](../../audit/FINDINGS.md#hp01--confirmed-defect--high), [HP02](../../audit/FINDINGS.md#hp02--confirmed-defect--high), and [BT01](../../audit/FINDINGS.md#bt01--confirmed-defect--high). [BT02](../../audit/FINDINGS.md#bt02--confirmed-defect--high) (enabling maskable interrupts at the halt loop) remains deferred to the Phase C IRQ/scheduler contract per ADR-0135.

## Changes

- **PMM reservations, validated release, and cursor scan (`pmm.h`, `pmm.c`):**
  - Tracked allocator bitmap backing and page `0` in an explicit reservation list in [pmm.c](../../kernel/mm/pmm.c); `pmm_free_frame` and `pmm_free_frames` validate range, alignment, reservation state, and allocation state before mutation, returning `PMM_FREE_OK` / `PMM_FREE_ERR_*` status codes in [pmm.h](../../kernel/include/zefite/mm/pmm.h).
  - Resumed single-frame and contiguous scans from `last_search_idx` with wrap-around, extending the wrapped second pass by `count - 1` so contiguous runs straddling the cursor are preserved; added `pmm_alloc_frame_below`, `pmm_get_bitmap_base`, and `pmm_get_bitmap_bytes`.
- **Private kernel root construction, verification, and activation (`vmm.h`, `vmm.c`, `kernel_main.c`, `kernel/CMakeLists.txt`):**
  - Built the kernel root privately on firmware tables with `vmm_detect_cpu_features()` (CPUID `0x80000008` physical width, `0x80000001` NX bit + `IA32_EFER.NXE`), PE32+ W^X section mappings, page-aligned loader snapshot, PMM bitmap, GOP framebuffer (`VMM_FLAG_CACHE_DISABLE`), legacy VGA `0xB8000`, phase-1 direct map for bootstrap RAM, null-page-only guard check, CR3 switch + readback, and chunked phase-2 direct-map extension in [vmm.c](../../kernel/mm/vmm.c).
  - Unified 4 KiB level-aware page walks, rejected `VMM_FLAG_HUGE` at mapping/permission entry points, validated range rounding/physical-width bounds with `vmm_align_span`, added `vmm_unmap_page_ex` and `vmm_map_mmio`, and disabled PE `.reloc` / stripped DWARF debug spans while preserving `.bss` in `zefite_kernel.bin` in [kernel/CMakeLists.txt](../../kernel/CMakeLists.txt).
  - Updated `init_memory()` in [kernel_main.c](../../kernel/kernel_main.c) to construct `struct vmm_handoff`, propagate `vmm_init` failures, access the kernel heap through `vmm_phys_to_virt`, and emit `[ZEFITE_KERNEL_BOOT_OK]` only after memory and task setup succeed.
- **Address-space unmap/permission atomicity and heap bounds (`aspace.c`, `heap.c`):**
  - Updated `aspace_unmap()` in [aspace.c](../../kernel/mm/aspace.c) to unmap translations before freeing frames and account `mapped_pages` by actual removals, and added full-range preflight in `aspace_set_permissions()`.
  - Registered overlap-checked heap arenas in [heap.c](../../kernel/mm/heap.c), maintained address-ordered block insertion on `kmalloc_expand()`, proved live list membership before `kfree`/`krealloc`, cleared absorbed block magic on coalesce, and overflow-checked size rounding/splitting.
- **Driver DMA and MMIO virtual/physical separation (`dma_io.h`, `virtio_blk.c`, `virtio_net_pci.c`, `ahci.c`, `nvme.c`):**
  - Updated `driver_dma_alloc_pages` / `driver_dma_free_pages` and added `driver_dma_phys` in [dma_io.h](../../kernel/include/zefite/drivers/dma_io.h) so CPU accesses use direct-map virtual pointers while hardware rings/descriptors/PRDT/PRP1/PFN receive physical addresses in [virtio_blk.c](../../kernel/drivers/virtio_blk.c), [virtio_net_pci.c](../../kernel/drivers/net/virtio_net_pci.c), [ahci.c](../../kernel/drivers/ahci.c), and [nvme.c](../../kernel/drivers/nvme.c). Mapped PCI MMIO BARs uncached via `vmm_map_mmio` in `ahci_init` and `nvme_init`.
- **Boot observer and unit tests (`observe_boot.py`, `tests/unit/mm/*`):**
  - Updated [observe_boot.py](../../audit/observe_boot.py) to match `Kernel root active:` and report `if_enabled` without failing on deferred BT02.
  - Added regression coverage in [test_vmm.c](../../tests/unit/mm/test_vmm.c), [test_pmm.c](../../tests/unit/mm/test_pmm.c), [test_heap.c](../../tests/unit/mm/test_heap.c), and [test_aspace.c](../../tests/unit/mm/test_aspace.c).

## Verification

| Check | Result |
|---|---|
| Freestanding C17 syntax & warning gate | PASS, exit `0`. `gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed cleanly on all 9 modified kernel C files. |
| Full host build & CTest (`build`) | PASS, exit `0`. All `2624` incremental targets built cleanly; `138/138` registered CTest targets passed in `28.20` s (`unit_tests_pmm`, `unit_tests_vmm`, `unit_tests_heap`, `unit_tests_aspace`, `unit_tests_ahci`, `unit_tests_nvme`, `unit_tests_virtio_blk`, `unit_tests_virtio_net_pci`, and all remaining suites). |
| Clean production build (`build/b02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS, exit `0`. `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image (`scripts/build_usb_image.ps1`) | PASS, exit `0`. Two deterministic builds produced identical SHA-256 `7F0A932164E621ADDADA9E2B65C85E4381257DE42066FA037A3E395023F24C41`. |
| Headless & VGA QEMU USB boots (`scripts/test_qemu_usb.ps1`) | PASS, exit `0`. Headless (`qemu-usb-7fa8dd61-0716-4e62-8b25-1597691da836`) initialized `[VIRTIO-BLK] Initialized (1 drive(s))`, activated `[VMM] Kernel root active: 0x0000000000004000`, read `0.1.0-live` from `/etc/version` with matching internal disk digest, and emitted `[ZEFITE_KERNEL_BOOT_OK]`. `-Graphics` (`qemu-usb-0f7fe665-d5f5-40fb-9fb1-cab2811a773a`) additionally initialized the 32-bpp VGA framebuffer. |
| Hardware CR3 probe (`audit/observe_boot.py`) | PASS, exit `0`. `serial_kernel_root` = `0x4000`; both QMP samples reported `cr3` = `0x4000`, `halted` = `1`, `if_enabled` = `false`. |

AHCI and NVMe live PCI MMIO probe paths were verified by freestanding compilation and host unit suites; QEMU smoke boots exercised VirtIO-Blk, VirtIO-Net, and VGA hardware. Physical hardware and raw-loader boots were not run.

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01, QEMU 11.1.93 (`v11.2.0-rc3-12135-g148a6f05c2`).

```powershell
gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror -Ikernel/include -fsyntax-only kernel/mm/pmm.c kernel/mm/vmm.c kernel/mm/aspace.c kernel/mm/heap.c kernel/kernel_main.c kernel/drivers/virtio_blk.c kernel/drivers/net/virtio_net_pci.c kernel/drivers/ahci.c kernel/drivers/nvme.c
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
cmake -S . -B build/b02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/b02-clean -j 8
pwsh -NoProfile -File scripts/build_usb_image.ps1 -EfiPath build/b02-clean/BOOTX64.EFI -KernelPath build/b02-clean/zefite_kernel.bin -MkUsbPath build/b02-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/b02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 30
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/b02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 30
python audit/observe_boot.py build/qemu-runner/qemu-system-x86_64.exe build/qemu-firmware/edk2-x86_64-code.fd build/qemu-firmware/edk2-i386-vars.fd build/zefite_live_usb.img build/b02-observe-final
```

## Footprint

| Artifact | Before bytes (`3d3cae3`) | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 626,688 | 636,416 | `304AF44010AD335D86882CE5E040185AF32402ED679904275BFD6A0D26D7D61B` |
| `zefite_kernel.bin` | 13,595,384 | 13,599,072 | `45C9F2B665CDD017917531DB9F31F8D9D9E452F551A21A38A752DC62D96221B8` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `7F0A932164E621ADDADA9E2B65C85E4381257DE42066FA037A3E395023F24C41` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,190,063` logical bytes and `build/b02-clean` totaled `17,466,046` logical bytes.
