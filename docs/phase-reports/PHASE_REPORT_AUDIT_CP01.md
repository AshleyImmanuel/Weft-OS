# CP01 — Capability Lifetime Reference Counting and Revocation Release

14 December 2026. Baseline `f860097` on `main`. This micro-phase resolves [CP01](../../audit/FINDINGS.md#cp01--confirmed-defect--critical).

## Changes

- **Per-object retain/release lifecycle across capability types:**
  - Added per-endpoint `ref_count`, `channel_endpoint_ref`, and `channel_endpoint_get_ref_count` in [ipc.h](../../kernel/include/zefite/syscall/ipc.h) and [channel.c](../../kernel/syscall/channel.c); updated `channel_endpoint_close` to decrement `ref_count` and tear down/disconnect only when `ref_count` reaches zero, draining any unread `attached_caps` from inbound queues outside `chan->lock`.
  - Added `vfs_file_ref` and `vfs_file_get_ref_count` in [vfs.h](../../kernel/include/zefite/fs/vfs.h) and [vfs.c](../../kernel/fs/vfs.c) over the existing `vfs_file_t.refcount`.
  - Added `ref_count`, `socket_ref`, and `socket_get_ref_count` in [socket.h](../../kernel/include/zefite/net/socket.h) and [socket.c](../../kernel/net/socket.c); updated `socket_close` to decrement `ref_count` and deactivate/free transport endpoints only on final release.
- **Handle table clone, retained lookup, and revocation release:**
  - Added `capability_retain`, `capability_release`, and `handle_lookup_retain` in [capability.h](../../kernel/include/zefite/syscall/capability.h) and [capability.c](../../kernel/syscall/capability.c).
  - Updated `handle_table_clone` to retain each cloned transferable capability (rolling back via `handle_table_destroy` on failure) and updated `handle_revoke` to save and release the underlying capability reference when all rights are stripped.
- **IPC queueing, transient syscall owners, and dual-owner launch paths:**
  - Updated `channel_send` and `channel_recv` in [channel.c](../../kernel/syscall/channel.c) to retain attached capabilities on send (`handle_lookup_retain`, releasing on `-EBADF`/`-EPERM`/`-EPIPE`/`-EAGAIN`), pop entries before releasing `chan->lock`, and release queued entries if `receiver_proc` is absent or `handle_allocate` fails.
  - Migrated transient `handle_lookup` object uses in [syscall.c](../../kernel/syscall/syscall.c) (`sys_write_handler`, `sys_read_handler`, `sys_channel_send_handler`, `sys_channel_recv_handler`, `sys_sendto_handler`, `sys_recvfrom_handler`) to `handle_lookup_retain` + `capability_release`.
  - Retained duplicated endpoint handles in `service_launch_locked` ([service.c](../../kernel/sched/service.c)) and `app_launcher_launch` ([app_launch.c](../../kernel/video/app_launch.c)).

## Verification

| Check | Result |
|---|---|
| Focused capability lifecycle tests (`unit_tests_capability`) | PASS. All 10 sub-tests passed, including `test_capability_retain_release_and_revoke_lifetime` verifying balanced retain/close counts across lookup, clone, partial revoke, final revoke, and destroy for `CAP_TYPE_CHANNEL`, `CAP_TYPE_FILE`, and `CAP_TYPE_SOCKET`. |
| Focused IPC channel & socket lifetime tests (`unit_tests_ipc_channel`) | PASS. All 8 sub-tests passed, including `test_channel_endpoint_clone_transfer_and_revoke_lifetime` verifying clone, queued IPC transfer, full revocation while queued, unread queue drain on close, and socket clone/revoke teardown. |
| Focused adversarial & integration tests (`unit_tests_security_adversarial`, `unit_tests_socket`, `unit_tests_vfs`, `unit_tests_service_supervisor`, `unit_tests_app_launch`) | PASS. All sub-tests passed (`9/9`, `9/9`, `9/9`, `10/10`, `10/10`), including `test_capability_clone_and_revoke_isolation`. |
| Full host build & CTest | PASS. `build` built with zero compiler warnings; `138/138` registered CTest targets passed in `9.25` s. |
| Freestanding C17 syntax & warning gate | PASS. `gcc -ffreestanding -std=c17 -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed on all 7 modified kernel C files. |
| Clean production build (`build/cp01-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `3A39534BDAF642CADDD9C5FB6197C099E41F46D9B1273341F513673CB6ABD0E`. Both headless (`qemu-usb-074e43b9-472d-46cb-9bd5-4b4573906b82`) and `-Graphics` (`qemu-usb-74cc7105-0811-44b0-9cd6-731fc4a4c0e6`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
.\build\unit_tests_capability.exe; .\build\unit_tests_ipc_channel.exe; .\build\unit_tests_security_adversarial.exe
cmake -S . -B build/cp01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/cp01-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/cp01-clean/BOOTX64.EFI -KernelPath build/cp01-clean/zefite_kernel.bin -MkUsbPath build/cp01-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/cp01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/cp01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 614,400 | 617,472 | `94A4A13805EE1EC0E21075B739575B7AD0D9C4DB5AFCC620BEC14A9A50B6E79F` |
| `zefite_kernel.bin` | 13,579,000 | 13,583,096 | `78A85D030D9D2051B7F2BD0E7AB6E9F9830C29DBC48132B7B895BD69A860FD62` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `3A39534BDAF642CADDD9C5FB6197C099E41F46D9B1273341F513673CB6ABD0E` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,040,106` logical bytes (`kernel/` + `tests/`: `3,849,986` bytes) and `build/cp01-clean` totaled `17,364,828` logical bytes.
