# EX02 — Per-Address-Space Fault Telemetry, Real Clock Sampling, and Lock-Preserving Policy Resets

14 December 2026. Baseline `68ae05f` on `main`. This micro-phase resolves [EX02](../../audit/FINDINGS.md#ex02--confirmed-defect--medium).

## Changes

- **Lock-preserving replacement policy resets (`replacement.c`):**
  - Updated `fifo_policy_reset`, `lru_policy_reset`, `clock_policy_reset`, and `adaptive_policy_reset` in [replacement.c](../../kernel/mm/replacement.c) to zero only resettable entry/counter/stat fields while holding `state->lock` (and call `pattern_tracker_reset(&state->tracker)` in `adaptive_policy_reset`) instead of zeroing or reinitializing `state->lock` mid-hold.
- **Per-address-space fault telemetry & pattern isolation (`fault.h`, `fault.c`, `aspace.h`, `aspace.c`):**
  - Added `fault_telemetry_t` and explicit `fault_event_samples` sample-population counter in [fault.h](../../kernel/include/zefite/mm/fault.h), documenting that telemetry observes page-fault events rather than full CPU memory-reference traces.
  - Embedded `fault_telemetry_t fault_telemetry` in `aspace_t` in [aspace.h](../../kernel/include/zefite/mm/aspace.h) and initialized it in `aspace_init_subsystem()` and `aspace_create()` in [aspace.c](../../kernel/mm/aspace.c).
  - Updated [fault.c](../../kernel/mm/fault.c) so `page_fault_dispatch` delegates to `page_fault_dispatch_for(aspace_get_current(), ...)`, keeping per-address-space fault counts and `pattern_tracker_t` state isolated across address spaces while maintaining system-wide totals for `page_fault_get_stats()`. Added `page_fault_telemetry_init`, `page_fault_telemetry_reset`, `page_fault_dispatch_for`, `page_fault_get_aspace_stats`, `page_fault_reset_aspace_stats`, and `page_fault_get_aspace_tracker`.
- **Real monotonic clock hook (`fault.h`, `fault.c`, `kernel_main.c`, `ADR-0029`):**
  - Added `page_fault_set_clock_hook(page_fault_clock_fn)` in [fault.h](../../kernel/include/zefite/mm/fault.h) and [fault.c](../../kernel/mm/fault.c), removing the synthetic `+= 10` tick counter (`0` is recorded when no clock hook is registered).
  - Wired `page_fault_set_clock_hook(timer_get_uptime_ms)` right after `timer_init` in [kernel_main.c](../../kernel/kernel_main.c).
  - Documented sample population, per-address-space isolation, clock semantics, and lock-preserving reset invariants in [ADR-0029](../../docs/adr/ADR-0029-PATTERN-RECOGNIZING-MEMORY-MANAGEMENT-AND-ADAPTIVE-PAGING.md).
- **Regression tests:**
  - Added `test_per_aspace_fault_isolation_and_real_clock` in [test_page_fault.c](../../tests/unit/mm/test_page_fault.c) covering unwired-clock `0` mean interval, controlled monotonic clock elapsed-ms Welford mean intervals, cross-`aspace` pattern/stat isolation, active `aspace_switch` routing, and isolated reset.
  - Added multi-threaded `test_policy_reset_preserves_lock_and_mutual_exclusion` in [test_replacement.c](../../tests/unit/mm/test_replacement.c) exercising concurrent `reference`/`get_stats`/`reset` across FIFO, LRU, CLOCK, and Adaptive policies.

## Verification

| Check | Result |
|---|---|
| Focused fault isolation & real clock tests (`unit_tests_page_fault`) | PASS. All 7 sub-tests passed, including `test_per_aspace_fault_isolation_and_real_clock`. |
| Focused concurrent policy reset tests (`unit_tests_replacement`) | PASS. All 7 sub-tests passed, including `test_policy_reset_preserves_lock_and_mutual_exclusion`. |
| Adjacent MM unit suites (`unit_tests_adaptive_demand_paging`, `unit_tests_memory_deadlock_and_concurrency`, `unit_tests_aspace`, `unit_tests_pressure`) | PASS. All sub-tests passed (`9/9`, `5/5`, `7/7`, `10/10`). |
| Full host build & CTest | PASS. `build` (`2283` Ninja targets) built cleanly with zero compiler warnings; `138/138` registered CTest targets passed in `24.24` s. |
| Freestanding C17 syntax & warning gate | PASS. `gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed on `fault.c`, `aspace.c`, `replacement.c`, and `kernel_main.c`. |
| Clean production build (`build/ex02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `30B30D5BBB1B12D761502D27F50CAF09D82904460BDB6EA73C3F53D7AEEDB998`. Both headless (`qemu-usb-d3047e0c-9683-431a-94c0-a8b04c86013b`) and `-Graphics` (`qemu-usb-4f0f36fc-150d-4fab-97c0-f1d953d08904`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_page_fault.exe; .\build\unit_tests_replacement.exe; .\build\unit_tests_adaptive_demand_paging.exe; .\build\unit_tests_memory_deadlock_and_concurrency.exe; .\build\unit_tests_aspace.exe; .\build\unit_tests_pressure.exe
gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror -Ikernel/include -fsyntax-only kernel/mm/fault.c kernel/mm/aspace.c kernel/mm/replacement.c kernel/kernel_main.c
cmake -S . -B build/ex02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/ex02-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/ex02-clean/BOOTX64.EFI -KernelPath build/ex02-clean/zefite_kernel.bin -MkUsbPath build/ex02-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ex02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ex02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 625,664 | 626,688 | `0F1EA21A8D0F3C113D4158399FD2B2AB2999A7CCB9424635FB1DA7D8874D0460` |
| `zefite_kernel.bin` | 13,591,288 | 13,595,384 | `0EE5D136FDB474A2E82B73BD28CBFBB3B553D8B895DCEB467B26E1B6B814430E` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `30B30D5BBB1B12D761502D27F50CAF09D82904460BDB6EA73C3F53D7AEEDB998` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,131,630` logical bytes (`kernel/` + `tests/`: `3,916,367` bytes) and `build/ex02-clean` totaled `17,417,500` logical bytes.
