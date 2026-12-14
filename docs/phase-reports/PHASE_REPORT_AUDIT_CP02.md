# CP02 — Atomic IPC Handle Reservation, Send Flags, and Wait Semantics

14 December 2026. Baseline `4645559` on `main`. This micro-phase resolves [CP02](../../audit/FINDINGS.md#cp02--confirmed-defect--high).

## Changes

- **Atomic receiver handle reservation (`handle_reserve` / `handle_commit_reserved` / `handle_unreserve`):**
  - Added `reserved[CAP_MAX_HANDLES]` slot reservation tracking to `handle_table_t` in [capability.h](../../kernel/include/zefite/syscall/capability.h) and [capability.c](../../kernel/syscall/capability.c), ensuring `handle_allocate` and `handle_allocate_exact` skip reserved slots and `handle_reserve` fails with `-ENFILE` without partial mutation when insufficient slots exist.
- **Queue-preserving `channel_recv`, validated `channel_send` flags, and idle wait semantics:**
  - Updated `channel_recv` in [channel.c](../../kernel/syscall/channel.c) to reserve all required receiver handle slots before popping the head queue entry, returning `-ENFILE` if capacity is exhausted so FIFO queue order, attached capability refcounts, and the receiver handle table remain intact for retry.
  - Updated `channel_recv` waiting to use `timer_compute_sleep_deadline` and yield (`sched_yield()`) only when runnable peers exist (`hlt()` when interrupts are enabled, `pause()` otherwise).
  - Defined `IPC_FLAG_VALID_MASK` in [ipc.h](../../kernel/include/zefite/syscall/ipc.h) and updated `channel_send` in [channel.c](../../kernel/syscall/channel.c) to reject unsupported flags with `-EINVAL`.
  - Updated `sys_channel_recv_handler` in [syscall.c](../../kernel/syscall/syscall.c) to check mapped user writeability before receiving and close received handles if `copy_to_user` fails.
  - Documented the IPC transfer, flag, and wait contract in [ADR-0007](../../docs/adr/ADR-0007-INTER-PROCESS-COMMUNICATION-AND-CHANNELS.md).

## Verification

| Check | Result |
|---|---|
| Focused capability reservation tests (`unit_tests_capability`) | PASS. All 11 sub-tests passed, including `test_handle_batch_reservation_and_commit`. |
| Focused IPC queue/flag/exhaustion tests (`unit_tests_ipc_channel`) | PASS. All 9 sub-tests passed, including `test_channel_recv_exhausted_table_preserves_queue_and_flags` (verifying `-ENFILE` queue/refcount/table preservation, retry after freeing capacity, FIFO order, and `-EINVAL` on unsupported send flags). |
| Focused adversarial & window IPC tests (`unit_tests_security_adversarial`, `unit_tests_winproto`, `unit_tests_app_launch`) | PASS. All sub-tests passed (`9/9`, `10/10`, `10/10`). |
| Full host build & CTest | PASS. `build` (`2298` Ninja targets) built with zero compiler warnings; `138/138` registered CTest targets passed in `16.95` s. |
| Freestanding C17 syntax & warning gate | PASS. `gcc -ffreestanding -std=c17 -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed on `capability.c`, `channel.c`, and `syscall.c`. |
| Clean production build (`build/cp02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `3A56E3B213A550D99218BC768A44A82EDF8DDF970CE051A344C7E9F587443E29`. Both headless (`qemu-usb-aaf17c43-2d62-44ca-b5d2-4b48ce8de056`) and `-Graphics` (`qemu-usb-fe20c412-de9e-445c-906d-c60f058532d0`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_capability.exe; .\build\unit_tests_ipc_channel.exe; .\build\unit_tests_security_adversarial.exe
cmake -S . -B build/cp02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/cp02-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/cp02-clean/BOOTX64.EFI -KernelPath build/cp02-clean/zefite_kernel.bin -MkUsbPath build/cp02-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/cp02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/cp02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 617,472 | 619,008 | `3DB6C28FED4BEFAD5D876C36DE39DAC02236A7E04AEFE50E4B6CC9B9B81D9CFA` |
| `zefite_kernel.bin` | 13,583,096 | 13,583,096 | `249F103EBA9A7ABA6C72C0C788F196605CEDE0E0C48EFBB3724BBE58DDDDA506` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `3A56E3B213A550D99218BC768A44A82EDF8DDF970CE051A344C7E9F587443E29` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,059,549` logical bytes (`kernel/` + `tests/`: `3,860,779` bytes) and `build/cp02-clean` totaled `17,370,148` logical bytes.
