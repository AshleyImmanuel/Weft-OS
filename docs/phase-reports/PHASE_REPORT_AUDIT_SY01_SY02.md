# SY01 + SY02 — Syscall Entry Stack/SYSRET Hardening and Waitpid/Mmap/W^X Policy

14 December 2026. Baseline `b706c6c` on `main`. This micro-phase resolves [SY01](../../audit/FINDINGS.md#sy01--confirmed-defect--high) and [SY02](../../audit/FINDINGS.md#sy02--confirmed-defect--high).

## Changes

- **SY01 (per-thread kernel entry stack, ABI-aligned C dispatch, and validated SYSRET):**
  - Added `kernel_stack_top` to `thread_t` in [thread.h](../../kernel/include/zefite/sched/thread.h) / [thread.c](../../kernel/sched/thread.c) and `sched_set_rsp0_hook` in [sched.h](../../kernel/include/zefite/sched/sched.h) / [sched.c](../../kernel/sched/sched.c), wired in [kernel_main.c](../../kernel/kernel_main.c) (`sched_set_rsp0_hook(tss_set_rsp0, tss_get_rsp0())`) so scheduler switches update both `TSS.RSP0` and `zefite_active_kernel_rsp0`.
  - Updated `syscall_entry_stub` in [syscall_entry.asm](../../kernel/arch/x86_64/syscall_entry.asm) to fail closed on zero `zefite_active_kernel_rsp0`, clear `user_rsp_scratch` immediately after pushing it, establish 16-byte pre-call `RSP` alignment (`and rsp, -16`, `sub rsp, 32`, `cld`) across `syscall_dispatch_entry`, validate lower-half Ring 3 `RCX` and `[RSP]` (`[0x1000, 0x00007FFFFFFFFFFF]`, routing invalid targets to `syscall_invalid_return_abort`), and sanitize `R11` (`TF`/`IOPL`/`NT`/`VM`/`AC` cleared, `IF` and reserved bit 1 enforced) before `pop rsp` and `o64 sysret`.
  - Added `syscall_validate_sysret_frame` and `syscall_invalid_return_abort` in [syscall.h](../../kernel/include/zefite/syscall/syscall.h) and [syscall.c](../../kernel/syscall/syscall.c).

- **SY02 (waitpid observation-before-reap, per-process mmap region search, strict W^X, and idle sleep):**
  - Added non-consuming `process_wait_peek` in [process.h](../../kernel/include/zefite/sched/process.h) / [process.c](../../kernel/sched/process.c) and `check_user_write_mapping` in [syscall.c](../../kernel/syscall/syscall.c) so `sys_waitpid_handler` validates alignment/range/mapped write access and copies status before calling `process_wait` to reap the zombie.
  - Added per-process `mmap_next_addr` (`process_t`), `aspace_get_page_flags`, and `aspace_find_free_region` (`[0x40000000, 0x0000700000000000)`) in [aspace.h](../../kernel/include/zefite/mm/aspace.h) / [aspace.c](../../kernel/mm/aspace.c), replacing the process-global `next_user_mmap_addr` in [syscall.c](../../kernel/syscall/syscall.c).
  - Added `SYS_PROT_*` constants and `syscall_prot_to_vmm_flags` in [syscall.h](../../kernel/include/zefite/syscall/syscall.h) / [syscall.c](../../kernel/syscall/syscall.c), shared by `sys_mmap_handler` and `sys_mprotect_handler`, rejecting unknown flag bits and simultaneous `SYS_PROT_WRITE | SYS_PROT_EXEC` with `-EINVAL`.
  - Updated `sys_sleep_handler` to use `timer_compute_sleep_deadline` and `hlt()`/`pause()` when no peer threads are ready.
  - Documented the SY01/SY02 contract in [SYSCALL_ABI.md](../../docs/architecture/SYSCALL_ABI.md) (§5.5).

## Verification

| Check | Result |
|---|---|
| Focused scheduler RSP0 tests (`unit_tests_sched`) | PASS. All 6 sub-tests passed, including `test_sched_rsp0_hook_updates_on_switch` verifying per-thread `kernel_stack_top` and fallback RSP0 updates across context switches. |
| Focused syscall dispatch & SYSRET tests (`unit_tests_syscall_dispatch`) | PASS. All 5 sub-tests passed, including `test_assembly_frame_layout` and `test_sysret_frame_validation`. |
| Focused adversarial syscall policy tests (`unit_tests_security_adversarial`) | PASS. All 7 sub-tests passed, including `test_waitpid_failed_status_preserves_reap` and `test_mmap_process_isolation_and_wx_policy`. |
| Full host build & CTest | PASS. `build` rebuilt cleanly with zero warnings; `138/138` registered CTest targets passed in `23.73` s. |
| Clean production build (`build/sy01-02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Disassembly inspection (`objdump -d`) | PASS. Verified `syscall_entry_stub` alignment (`and $0xfffffffffffffff0,%rsp`, `sub $0x20,%rsp`, `cld`), lower-half bounds checks on `RCX` and `[RSP]`, `R11` sanitization, scratch register clearing, and `sysretq`. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `41EB4A8893E9C6C96F01E7682866AE15967D453AFBB943871A876A1B7AB28A37`. Both headless (`qemu-usb-dcb0844c-fe56-4069-83b9-39de89ce9322`) and `-Graphics` (`qemu-usb-59b639bd-409d-49db-9dfd-b3b4a04888ca`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_security_adversarial.exe; .\build\unit_tests_syscall_dispatch.exe; .\build\unit_tests_sched.exe
cmake -S . -B build/sy01-02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/sy01-02-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/sy01-02-clean/BOOTX64.EFI -KernelPath build/sy01-02-clean/zefite_kernel.bin -MkUsbPath build/sy01-02-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/sy01-02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/sy01-02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 611,328 | 613,376 | `DEB4F31968A6F25B48FB17DA66262DA9E0410DC76D126932950E026A25C01DF2` |
| `zefite_kernel.bin` | 13,574,900 | 13,579,000 | `B381C7693D7695D18B158DEE241A6E17D54A1B12F63D3B1DD7D0BAD9750FF103` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `41EB4A8893E9C6C96F01E7682866AE15967D453AFBB943871A876A1B7AB28A37` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `5,993,380` logical bytes (`kernel/` + `tests/`: `3,819,601` bytes) and `build/sy01-02-clean` totaled `17,344,482` logical bytes.
