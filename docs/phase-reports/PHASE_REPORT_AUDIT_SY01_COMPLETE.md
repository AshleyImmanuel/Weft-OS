# Phase Report: SY01 Completion - Per-CPU `swapgs` Syscall Scratch and Ring 3 `SYSCALL`/`SYSRETQ` Verification

- **Phase ID:** `SY01` (Completion of residual caveats in [PHASE_REPORT_AUDIT_SY01_SY02.md](PHASE_REPORT_AUDIT_SY01_SY02.md) and `audit/COVERAGE.tsv` items 140-150, 157)
- **Branch:** `phase/d02-sy01-gs-ring3` (merged cleanly to `main`)
- **Status:** PASS (verified host CTest `139/139`, clean `-DZEFITE_BUILD_TESTS=OFF` build, live USB QEMU headless + VGA boot, `observe_boot.py`, `objdump` disassembly, and live bare-metal Ring 3 `SYSCALL`/`SYSRETQ` QEMU probe)

## 1. Objective & Design Summary

Close the two remaining `SY01` caveats:
1. Replace the shared `.data` global `user_rsp_scratch` in `kernel/arch/x86_64/syscall_entry.asm` with per-CPU GS-relative storage (`struct zefite_cpu_local { kernel_rsp0, user_rsp_scratch }` at offsets `0` and `8`).
2. Prove genuine hardware Ring 3 (`CPL=3`) `SYSCALL` -> `o64 sysret` round-trip execution under QEMU/OVMF, including scratch-register zeroing, callee-saved register preservation, Ring 3 selector and RFLAGS sanitation, user-pointer `-EFAULT` handling, and scheduler context-switch `GS_BASE`/`RSP0` safety.

## 2. Changes

- `kernel/include/zefite/arch/x86_64/tss.h` & `kernel/arch/x86_64/tss.c`: Added `struct zefite_cpu_local` and `tss_get_cpu_local()`; kept `kernel_rsp0` synchronized with `default_tss.rsp0` and `zefite_active_kernel_rsp0` in `tss_init` and `tss_set_rsp0`.
- `kernel/arch/x86_64/boundary.c`: Configured `MSR_IA32_GS_BASE = 0ULL` and `MSR_IA32_KERNEL_GS_BASE = (uint64_t)tss_get_cpu_local()` inside `boundary_init`.
- `kernel/arch/x86_64/syscall_entry.asm`: Removed global `user_rsp_scratch` from `.data`; `syscall_entry_stub` now enters with `IF=0` (`IA32_FMASK`), executes `swapgs`, stores user `RSP` at `[gs:8]`, loads `[gs:0]` (`kernel_rsp0`), pushes `[gs:8]`, zeroes `[gs:8]`, and immediately restores user `GS_BASE` via `swapgs` before invoking C (`syscall_dispatch_entry`) so blocking/yielding syscalls never desynchronize `GS_BASE` across threads.
- `tests/unit/syscall/CMakeLists.txt` & `tests/unit/syscall/test_syscall_dispatch.c`: Linked `kernel/arch/x86_64/tss.c` into `unit_tests_syscall_dispatch` and added `test_cpu_local_swapgs_layout_and_rsp0_sync` verifying offsets `0`/`8` and `tss_set_rsp0` synchronization.
- `docs/architecture/SYSCALL_ABI.md`: Documented the per-CPU `swapgs` scratch and immediate-restore contract in section `5.5`.

## 3. Verification Evidence & Measurements

| Check | Command | Result | Key Metrics / Output |
| :--- | :--- | :--- | :--- |
| Freestanding C17 `-Werror` Gate | `gcc -std=c17 -ffreestanding -mgeneral-regs-only ... -Werror -c kernel/arch/x86_64/tss.c kernel/arch/x86_64/boundary.c` | PASS | 0 warnings, exit 0 |
| Full CMake + Ninja Build | `cmake --build build -j 4` | PASS | `2855/2855` targets built |
| Host Test Suite (`ctest`) | `ctest --test-dir build -j 4 --output-on-failure` | PASS | `139/139` passed (`26.17 sec`); `unit_tests_syscall_dispatch.exe` passed 6/6 including `test_cpu_local_swapgs_layout_and_rsp0_sync` |
| Production Clean Build & Disassembly | `cmake -S . -B build/sy01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF && cmake --build build/sy01-clean -j 4` | PASS | `182/182` built; `SSE_REGS=0`; `objdump` verified `swapgs`, `[gs:0x8]`/`[gs:0x0]`, second `swapgs` before `call`, `and rsp,-16`, `sub rsp,32`, `cld`, `sysretq` |
| Artifact Determinism | `Get-FileHash build/{,sy01-clean/}zefite_kernel.bin build/{,sy01-clean/}BOOTX64.EFI` | PASS | `zefite_kernel.bin` (`13603264` bytes): `7517BB514257198A1ED209FAF16518D0CB77DA24B2ED3A074B3B2D2E02A27F27`; `BOOTX64.EFI` (`640512` bytes): `8BD96C7BADA2D9E2C02C3C4EA0D5800445391EC3A1C0EFFCD37859C0536C297F` |
| Deterministic USB + QEMU Boots + `observe_boot.py` | `scripts/build_usb_image.ps1`, `scripts/test_qemu_usb.ps1` (headless + `-Graphics`), `audit/observe_boot.py` | PASS | USB SHA-256 `172209A88E6E1161895DF92146E3D5C4D32A2B28CA0AF6AAE1D5D0D608DA637A`; headless + 32-bpp VGA OK; `cr3="0x4000"`, `if_enabled=true`, `[BOUNDARY] ... KERNEL_GS_BASE`, `[ZEFITE_KERNEL_BOOT_OK]` |
| Bare-Metal Ring 3 `SYSCALL`/`SYSRETQ` QEMU Probe | `build/sy01-probe/esp/EFI/BOOT/BOOTX64.EFI` (`ring3_payload.asm` in CPL 3 under OVMF/QEMU) | PASS | Verified `SYS_version` (`0x00010000`), `rdx/rsi/rdi/r8/r9/r10` zeroed, `rbx/rbp/r12-r15` preserved, `CS=0x2B`, `SS=0x23`, `RSP=0x60002F00`, `RFLAGS` (`IF=1`, `TF=0`, `DF=0`, `IOPL=0`), `SYS_getpid`, `SYS_write` -> serial `SY01_RING3_WRITE`, kernel-ptr `SYS_write` -> `-EFAULT`, `SYS_yield` round-trip with `GS_BASE=0`, `SYS_exit(42)`, `[SY01_QEMU_PROBE_PASS]` |

## 4. Boundary Statement

- `SY01` changes and live Ring 3 `SYSCALL`/`SYSRETQ` hardware proof are complete and merged cleanly into `main`. Stopped at the `SY01` phase boundary awaiting owner authorization for the next audit phase (`AR01` / `TE01` / `VM08`).
