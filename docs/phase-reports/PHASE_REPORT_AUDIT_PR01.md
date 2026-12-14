# PR01 — Process Publication, Retained Lookup, and Credential Defaults

14 December 2026. Baseline `8643c95` on `main`. This micro-phase resolves [PR01](../../audit/FINDINGS.md#pr01--confirmed-defect--high).

## Changes

- **Deferred PCB publication and atomic rollback:**
  - Added `ref_count` and `published` lifecycle fields to `process_t` in [process.h](../../kernel/include/zefite/sched/process.h) and refactored `process_create` in [process.c](../../kernel/sched/process.c) into `process_create_internal` so `handles`, credentials, and `aspace` are fully initialized in `PROCESS_STATE_EMBRYO` before PID allocation, parent linkage, and `process_table` publication (`PROCESS_STATE_READY`, `published = true`). Failed `aspace_create`, `handle_table_clone`, or PID exhaustion never exposes a partial PCB.
- **Retained lookup and safe destruction:**
  - Added `process_lookup_ref`, `process_ref`, `process_unref`, and `process_get_ref_count` in [process.h](../../kernel/include/zefite/sched/process.h) / [process.c](../../kernel/sched/process.c). `process_lookup` and `process_lookup_ref` filter out unpublished, embryo, and dead PCBs; `process_destroy` unpublishes and marks `PROCESS_STATE_DEAD`, clearing `current_process` / `curr_t->process` and freeing `handles`/`aspace`/`proc` (`process_free_resources`) only when `ref_count == 0`.
  - Updated `service_stop` in [service.c](../../kernel/sched/service.c) and `test_adversarial_supervisor_crash_storm` in [test_security_adversarial.c](../../tests/unit/syscall/test_security_adversarial.c) to retain/release looked-up processes via `process_lookup_ref` / `process_unref`.
- **Trusted kernel bootstrap and least-privilege defaults:**
  - Removed the `&kernel_process` fallback from `process_get_current` in [process.c](../../kernel/sched/process.c) so missing-current contexts return `NULL`.
  - Defaulted parentless `process_create(name, NULL, aspace)` to `UID_USER`/`GID_USER` (`1000/1000`) and added `process_create_kernel(name, aspace)` (`UID_ROOT`/`GID_ROOT`, parented to `kernel_process` with clean standard handles). Updated `service_launch_locked` in [service.c](../../kernel/sched/service.c) to use `process_create_kernel`.
  - Enforced `curr != NULL && curr->uid == UID_ROOT` (`-EPERM` otherwise) in `process_set_credentials` ([process.c](../../kernel/sched/process.c)), `sys_mount_handler`, `sys_umount_handler`, and `sys_service_ctrl_handler` (`SERVICE_CTRL_START`, `SERVICE_CTRL_STOP`, `SERVICE_CTRL_RESTART`) in [syscall.c](../../kernel/syscall/syscall.c), and required an active process/aspace in `sys_open_handler`, `sys_mmap_handler`, `sys_munmap_handler`, and `sys_mprotect_handler`.

## Verification

| Check | Result |
|---|---|
| Focused process lifecycle tests (`unit_tests_process`) | PASS. All 9 sub-tests passed, including `test_process_deferred_publication_and_failed_creation`, `test_process_retained_lookup_across_reap`, and `test_process_credential_defaults_and_current_isolation`. |
| Focused adversarial syscall tests (`unit_tests_security_adversarial`) | PASS. All 8 sub-tests passed, including `test_unprivileged_and_missing_current_isolation` (explicitly setting `kernel_process` before `test_adversarial_supervisor_crash_storm` and verifying `-EPERM`/`-ENOMEM` for missing-current and `UID_USER` callers). |
| Focused service & syscall ABI/dispatch tests (`unit_tests_service_supervisor`, `unit_tests_syscall_abi`, `unit_tests_syscall_dispatch`) | PASS. All sub-tests passed (`10/10`, `7/7`, `5/5`). |
| Full host build & CTest | PASS. `build` (`2246` Ninja targets) built with zero compiler warnings; `138/138` registered CTest targets passed in `19.09` s. |
| Clean production build (`build/pr01-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `61E526773BF66BDF2E3E8A19919FEED71A2626FE255165B92563250883A67683`. Both headless (`qemu-usb-424b2bf4-3556-4417-ac24-d3fe8f5eea44`) and `-Graphics` (`qemu-usb-b47d8a80-6f97-4110-8e9c-cad3d3d45b22`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_process.exe; .\build\unit_tests_security_adversarial.exe; .\build\unit_tests_service_supervisor.exe; .\build\unit_tests_syscall_abi.exe; .\build\unit_tests_syscall_dispatch.exe
cmake -S . -B build/pr01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/pr01-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/pr01-clean/BOOTX64.EFI -KernelPath build/pr01-clean/zefite_kernel.bin -MkUsbPath build/pr01-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/pr01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/pr01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 613,376 | 614,400 | `0D5D3EE5439EF4DBC115B45313ED11BB2400B1C045C1781C153BB049E6CB147C` |
| `zefite_kernel.bin` | 13,579,000 | 13,579,000 | `E585A65532F427F642E3182A14FF09C9D9694CB183539C92F7CD56665651F510` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `61E526773BF66BDF2E3E8A19919FEED71A2626FE255165B92563250883A67683` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,014,213` logical bytes (`kernel/` + `tests/`: `3,831,900` bytes) and `build/pr01-clean` totaled `17,348,832` logical bytes.
