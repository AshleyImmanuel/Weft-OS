# EX01 — Transactional Experimental Demand Paging, Zeroing, Pinning, and Backing

14 December 2026. Baseline `02e7170` on `main`. This micro-phase resolves [EX01](../../audit/FINDINGS.md#ex01--confirmed-defect--high).

## Changes

- **Backing, pinning, non-mutating eviction preview, and reload recording:**
  - Added `page_backing_ops_t` (`write_page`, `read_page`, `ctx`), `PAGE_BACKING_NOT_FOUND`, and `REPLACEMENT_ENTRY_PINNED` in [replacement.h](../../kernel/include/zefite/mm/replacement.h), plus `adaptive_policy_set_backing`, `adaptive_policy_set_pinned`, `adaptive_policy_is_pinned`, `adaptive_policy_contains`, `adaptive_policy_preview_eviction`, and `adaptive_policy_record_reload` in [replacement.c](../../kernel/mm/replacement.c).
  - Added `pinned`, `backing`, and symmetric `opt_package_set_backing`, `opt_package_set_pinned`, `opt_package_is_pinned`, `opt_package_contains`, `opt_package_preview_eviction`, and `opt_package_record_reload_rip` in [opt_package.h](../../kernel/include/zefite/mm/opt_package.h) and [opt_package.c](../../kernel/mm/opt_package.c), ensuring victim selection skips pinned entries and returns `-2` if all resident entries are pinned.
- **Transactional demand-paging engine (`vmm_demand_page_tx`):**
  - Added `VMM_ERR_BUSY`, `VMM_ERR_NO_BACKING`, `VMM_ERR_IO`, and `VMM_ERR_POLICY` status codes in [vmm.h](../../kernel/include/zefite/mm/vmm.h).
  - Unified `vmm_demand_page_adaptive` and `vmm_demand_page_opt_rip` (and `vmm_demand_page_opt`) over `vmm_demand_page_tx` in [vmm.c](../../kernel/mm/vmm.c):
    - Verifies hardware `pml4` residency (`vmm_virt_to_phys`) independently of policy membership so stale policy hits perform allocation/mapping and count as faults rather than false hits.
    - Zero-fills every freshly allocated physical frame before mapping, and invokes `backing.read_page` when registered (treating `PAGE_BACKING_NOT_FOUND` as fresh anonymous zero memory and failing with `VMM_ERR_IO` on negative error).
    - Checks victim pinning (`VMM_ERR_BUSY`) and dirty/non-zero backing requirement (`VMM_ERR_NO_BACKING`) before allocation, and commits `vmm_map_page` + dirty victim writeback (`VMM_ERR_IO` with rollback on write failure) before mutating policy state or unmapping/freeing any victim frame.
  - Updated [ADR-0030](../../docs/adr/ADR-0030-ADAPTIVE-DEMAND-PAGING-AND-PRMS-EVICTION-INTEGRATION.md) and [ADR-0031](../../docs/adr/ADR-0031-ONLINE-BELADY-OPT-PACKAGE-AND-LOOKAHEAD-ENGINE.md). `page_fault_dispatch()` remains decoupled from experimental demand-paging policies until user-fault integration is explicitly authorized.
- **Regression tests:**
  - Added zeroing, stale-residency fault accounting, cold/page-table OOM rollback, pinning, unbacked dirty refusal, write-error rollback, and backing writeback/reload tests in [test_adaptive_demand_paging.c](../../tests/unit/mm/test_adaptive_demand_paging.c) and [test_opt_package.c](../../tests/unit/mm/test_opt_package.c).

## Verification

| Check | Result |
|---|---|
| Focused adaptive demand-paging tests (`unit_tests_adaptive_demand_paging`) | PASS. All 9 sub-tests passed, including `test_adaptive_zeroing_and_residency_on_stale_hit`, `test_adaptive_oom_and_map_failure_rollback`, and `test_adaptive_backing_pinning_and_dirty_preservation`. |
| Focused online OPT demand-paging tests (`unit_tests_opt_package`) | PASS. All 11 sub-tests passed, including `test_opt_zeroing_stale_hit_and_oom_rollback` and `test_opt_backing_and_pinning`. |
| Adjacent MM unit suites (`unit_tests_vmm`, `unit_tests_replacement`, `unit_tests_page_fault`) | PASS. All sub-tests passed (`7/7`, `6/6`, `6/6`). |
| Full host build & CTest | PASS. `build` built cleanly with zero compiler warnings; `138/138` registered CTest targets passed in `31.95` s. |
| Freestanding C17 syntax & warning gate | PASS. `gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed on `vmm.c`, `replacement.c`, and `opt_package.c`. |
| Clean production build (`build/ex01-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `F3D14685E0EE400DA96E492BF4DC9542BE8123B54643C8849E19DAF23ACF7498`. Both headless (`qemu-usb-fd9e5c2e-ba9e-4c67-99b7-ba24bae439a7`) and `-Graphics` (`qemu-usb-a4d30db3-017c-4399-894e-7a12bf6d9d48`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_adaptive_demand_paging.exe; .\build\unit_tests_opt_package.exe; .\build\unit_tests_vmm.exe; .\build\unit_tests_replacement.exe; .\build\unit_tests_page_fault.exe
gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror -Ikernel/include -fsyntax-only kernel/mm/vmm.c kernel/mm/replacement.c kernel/mm/opt_package.c
cmake -S . -B build/ex01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/ex01-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/ex01-clean/BOOTX64.EFI -KernelPath build/ex01-clean/zefite_kernel.bin -MkUsbPath build/ex01-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ex01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ex01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 619,008 | 625,664 | `E70101C0109765D2F72FCAE9AE81A7EC671E885408EC390591CA5DDE2AADE854` |
| `zefite_kernel.bin` | 13,583,096 | 13,591,288 | `3698CFE06829A8D24FC24CBFF2C520895C27F7D530FE61D3E543FCAC0643DBDE` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `F3D14685E0EE400DA96E492BF4DC9542BE8123B54643C8849E19DAF23ACF7498` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,109,439` logical bytes (`kernel/` + `tests/`: `3,902,984` bytes) and `build/ex01-clean` totaled `17,407,417` logical bytes.
