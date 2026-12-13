# IR01 + IR02 — Post-EOI IRQ rescheduling and timer lifetime safety

13 December 2026. Baseline `12a7b53` on `main`. This micro-phase resolves [IR01](../../audit/FINDINGS.md#ir01--confirmed-defect--high) and [IR02](../../audit/FINDINGS.md#ir02--confirmed-defect--high).

## Changes

- **IR01 (post-EOI IRQ reschedule deferral):**
  - Added dispatch depth tracking and deferred reschedule hooks (`irq_in_dispatch`, `irq_request_reschedule`, `irq_is_resched_pending`, `irq_set_resched_hook`) in [irq.h](../../kernel/include/zefite/core/irq.h) and [irq.c](../../kernel/core/irq.c). `irq_dispatch` increments depth around `handler(frame)`, sends controller EOI (`ctrl->send_eoi(irq)`) before any thread switch, and invokes the pending reschedule hook only after the outermost dispatch completes EOI.
  - Updated [sched.h](../../kernel/include/zefite/sched/sched.h) and [sched.c](../../kernel/sched/sched.c) so `sched_init` registers `sched_on_irq_exit`, `sched_yield` defers switches via `irq_request_reschedule` while `irq_in_dispatch()` is true (preserving immediate direct `sched_on_timer_tick` switches outside interrupt context), and [thread.c](../../kernel/sched/thread.c) (`thread_trampoline`) enables interrupts when entering a newly scheduled thread from an IRQ-deferred switch (`sched_consume_irq_resched_switch`).
  - Linked `kernel/core/irq.c` alongside `kernel/sched/sched.c` in [tests/unit/sched/CMakeLists.txt](../../tests/unit/sched/CMakeLists.txt), [tests/integration/CMakeLists.txt](../../tests/integration/CMakeLists.txt), and [tests/stress/CMakeLists.txt](../../tests/stress/CMakeLists.txt).

- **IR02 (timer callback lifetime, list-walk safety, and arithmetic bounds):**
  - Added per-event `dispatch_seq` tracking and overflow-checked helpers (`timer_ms_to_ticks`, `timer_ticks_to_uptime_ms`, `timer_compute_sleep_deadline`) in [timer.h](../../kernel/include/zefite/core/timer.h) and [timer.c](../../kernel/core/timer.c).
  - Updated `timer_on_tick` to unlink expired one-shots (`unlink_event_locked`) before dropping `timer_lock` for callbacks and re-scan from `event_list_head` on lock re-entry, guarding periodic deadlines against `UINT64_MAX` wraparound so callback self-cancellation, peer cancellation, and self-re-registration cannot corrupt traversal or double-fire in the same tick.
  - Updated `timer_register_event` to reject duplicate nodes already present in `event_list_head` and reject millisecond-to-tick or `monotonic_ticks + delay_ticks` overflow; updated `timer_get_uptime_ms` to decompose ticks without intermediate multiplication overflow (saturating at `UINT64_MAX`); updated `timer_sleep_ms` to saturate deadlines and use `hlt()` when interrupts are enabled (`pause()` otherwise).

## Verification

| Check | Result |
|---|---|
| Focused IRQ tests (`unit_tests_irq`) | PASS. All 5 sub-tests passed, including `test_irq_deferred_reschedule_after_eoi` (`H -> E -> R` ordering and nested dispatch deferral until outermost EOI). |
| Focused timer tests (`unit_tests_timer`) | PASS. All 9 sub-tests passed, including `test_timer_duplicate_and_oneshot_unlink`, `test_timer_callback_self_and_peer_cancel`, `test_timer_callback_self_reregister`, and `test_timer_overflow_guards`. |
| Focused preempt tests (`unit_tests_preempt`) | PASS. All 4 sub-tests passed, including `test_preemption_deferred_until_after_eoi` verifying `handler -> EOI (still active thread) -> post-EOI switch` across 15 repeated IRQ ticks rotating 3 threads. |
| Full host build & CTest | PASS. `build/verify-commit` (`819` Ninja targets) built with zero compiler warnings; `138/138` registered CTest targets passed in `13.97` s. |
| Clean production build (`build/ir01-02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) | PASS. `181/181` build targets succeeded with zero warnings; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/verify-commit` byte-for-byte by SHA-256. |
| Deterministic USB image & QEMU boots | PASS. Two `build_usb_image.ps1` runs produced identical SHA-256 `E910AD18A1D257DD498D2BC68F6DCDAE938BDD7974F4B861B9AE7EC774BB1879`. Both headless (`qemu-usb-cc5b48b8-b547-4958-9203-81cd660c1f72`) and `-Graphics` (`qemu-usb-cfea9983-10a1-410c-8287-fbeb24665d27`) QEMU smoke runs read `/etc/version` from the read-only live root with matching disposable disk digest; `-Graphics` initialized a 32-bpp VGA framebuffer. |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake --build build/verify-commit -j 8
ctest --test-dir build/verify-commit -j 4 --output-on-failure
ctest --test-dir build/verify-commit -R "unit_tests_(irq|timer|preempt)" -V --output-on-failure
cmake -S . -B build/ir01-02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/ir01-02-clean -j 8
./scripts/build_usb_image.ps1 -EfiPath build/ir01-02-clean/BOOTX64.EFI -KernelPath build/ir01-02-clean/zefite_kernel.bin -MkUsbPath build/ir01-02-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
./scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ir01-02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
./scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/ir01-02-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 25
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 609,792 | 611,328 | `1381B19E43B576F4DEC52ED4E1FB9F84C6F70530C751843CA857E87750BBF1E8` |
| `zefite_kernel.bin` | 13,574,900 | 13,574,900 | `8DE80C6715276EE73EB54192D148C5D8D41AC802E335D3803B279FDF22324E82` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `E910AD18A1D257DD498D2BC68F6DCDAE938BDD7974F4B861B9AE7EC774BB1879` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `5,967,813` logical bytes (`kernel/` + `tests/`: `3,801,357` bytes) and `build/ir01-02-clean` totaled `17,336,174` logical bytes.
