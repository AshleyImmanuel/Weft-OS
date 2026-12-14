# Phase C01 — Scheduler Switch Atomicity, Thread ABI/Reaping, and Boot Interrupt Liveness

14 December 2026. Branch `phase/c01-sched-irq-liveness` from `ac3808f` (`main`). Resolves [SC01](../../audit/FINDINGS.md#sc01--confirmed-defect--high), [SC02](../../audit/FINDINGS.md#sc02--confirmed-defect--high), [SC03](../../audit/FINDINGS.md#sc03--confirmed-defect--high), and [BT02](../../audit/FINDINGS.md#bt02--confirmed-defect--high) per [ADR-0135](../adr/ADR-0135-BOOT-PAGE-TABLE-HANDOFF.md).

## Changes

- **Context-switch atomicity and lock protection (`sched.c`, `thread.c`):**
  - Updated `sched_yield()` in [sched.c](../../kernel/sched/sched.c) to switch the target address space (`switch_thread_aspace` / `switch_kernel_aspace`) before committing `current_thread` or `TSS.RSP0`, keeping `IF=0` across `thread_switch_asm(&curr->rsp, next->rsp)` via `spinlock_release(&sched_lock)` and restoring saved `flags` (`cpu_interrupts_restore`) only after returning onto the resumed thread's stack. If address-space switching fails, `sched_yield()` recovers cleanly without publishing a mismatched thread/root pair.
  - Protected `sched_on_timer_tick()` with `spinlock_irqsave(&sched_lock)` around `runtime_ticks`, `preemption_enabled`, `time_slice_remaining`, and `ready_count` before deciding whether to call `sched_yield()`.
  - Propagated `switch_enable_irq` alongside `irq_resched_switch` in `sched_consume_irq_resched_switch()` so newly dispatched threads entering `thread_trampoline()` in [thread.c](../../kernel/sched/thread.c) re-enable interrupts safely after either voluntary or IRQ-deferred switches.
- **Queue membership, exit detachment, and deferred stack reclamation (`thread.h`, `thread.c`, `sched.h`, `sched.c`, `process.c`):**
  - Added explicit `in_ready_queue` and `in_reap_queue` flags to `thread_t` in [thread.h](../../kernel/include/zefite/sched/thread.h); `sched_add_thread()` rejects duplicate, terminated, running, or queued-for-reap threads; `sched_yield()` skips any dequeued entry whose state is not `THREAD_STATE_READY`.
  - Added `sched_reclaim_thread()` and `sched_reap_terminated()` in [sched.h](../../kernel/include/zefite/sched/sched.h) and [sched.c](../../kernel/sched/sched.c) so non-current terminated threads destroy immediately while a self-reclaiming active thread defers destruction until after the next switch off its stack.
  - Updated `thread_exit()` in [thread.c](../../kernel/sched/thread.c) and `process_exit()`, `process_destroy()`, and `process_free_resources()` in [process.c](../../kernel/sched/process.c) to detach exiting/destroyed threads from the ready queue, clear `t->process`, and reclaim all attached thread objects and kernel stacks (`process_reclaim_all_threads`).
- **Minimum stack size and Microsoft x64 ABI initial frame (`thread.h`, `thread.c`):**
  - Added `THREAD_MIN_STACK_SIZE` (`4096` bytes) in [thread.h](../../kernel/include/zefite/sched/thread.h) and rejected nonzero stack requests smaller than `THREAD_MIN_STACK_SIZE` in `thread_create()`.
  - Updated `thread_context_t` and `thread_create()` to reserve a 32-byte Microsoft x64 shadow/home area and 8-byte dummy return slot above `thread_trampoline` so entry `RSP` satisfies `(RSP % 16) == 8` with valid shadow space inside the stack buffer. Kernel C remains compiled with `-mgeneral-regs-only` (`SSE_EFI=0`, `SSE_KERNEL=0`); unmapped per-thread stack guard pages and Ring 3 extended-state saving remain deferred to the VM08/Ring 3 isolation phase.
- **Safe interrupt enablement and observer gate (`kernel_main.c`, `observe_boot.py`):**
  - Updated `kernel_main()` in [kernel_main.c](../../kernel/kernel_main.c) to call `cpu_interrupts_enable()` after all boot subsystems and IRQ handlers initialize, verify `cpu_interrupts_enabled()` and PIT tick advancement across `hlt()` before logging `[IRQ] Interrupts enabled (PIT tick verified)` and `[ZEFITE_KERNEL_BOOT_OK]`, and reap deferred terminated threads in the idle loop.
  - Updated [observe_boot.py](../../audit/observe_boot.py) to fail if `if_enabled` is false or hardware `CR3` diverges from `Kernel root active:`.

## Verification

| Check | Result |
|---|---|
| Freestanding C17 syntax & warning gate | PASS, exit `0`. `gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror` passed cleanly on `thread.c`, `sched.c`, `process.c`, and `kernel_main.c`. |
| Focused scheduler & process unit suites | PASS, exit `0`. `unit_tests_thread` (`6/6`), `unit_tests_sched` (`7/7`), `unit_tests_preempt` (`4/4`), and `unit_tests_process` (`10/10`) passed, covering `THREAD_MIN_STACK_SIZE`, `(RSP % 16) == 8` + 32-byte shadow space, duplicate/terminated enqueue rejection, deferred current-thread reclaim, and `process_exit`/`process_destroy` thread reaping. |
| Full host build & CTest (`build`) | PASS, exit `0`. All `138/138` registered CTest targets passed in `27.28` s with zero warnings. |
| Clean production build (`build/c01-clean`, `-DZEFITE_BUILD_TESTS=OFF`) & SSE scan | PASS, exit `0`. `181/181` targets built cleanly; `BOOTX64.EFI` and `zefite_kernel.bin` matched `build/` byte-for-byte by SHA-256; `objdump -d` recorded `0` SSE/XMM instructions in both binaries. |
| Deterministic USB image (`scripts/build_usb_image.ps1`) | PASS, exit `0`. Two deterministic builds produced identical SHA-256 `CEBF0068CEC4EC6419C19DAECFC852026A6E7FF17BD27624680775337B2BF2C8`. |
| Headless & VGA QEMU USB boots (`scripts/test_qemu_usb.ps1`) | PASS, exit `0`. Headless (`qemu-usb-4c9b57b9-4ff1-4cde-ba7d-8039559ae8d1`) and `-Graphics` (`qemu-usb-e508a9f3-90f0-42d4-afe5-a9e64c9f57a4`) both passed `/etc/version` and disk digest checks, with `-Graphics` initializing a 32-bpp VGA framebuffer. |
| Hardware CR3 & BT02 interrupt probe (`audit/observe_boot.py`) | PASS, exit `0`. `serial_kernel_root` = `0x4000`; both QMP samples reported `cr3` = `0x4000`, `if_enabled` = `true`, `halted` = `1`. |
| Instrumented QEMU preemption & switch probe (`build/c01-probe`) | PASS, exit `0`. Two `4 KiB`-stack worker threads ran `4+` PIT-preempted switch/resume rounds via `thread_switch_asm` + `irq_common_stub`, verifying stack alignment, `IF=1`, `TSS.RSP0`, `CR3`, resume to `kernel_main`, and thread reaping (`[C01_QEMU_SWITCH_PASS]`). |

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01, QEMU 11.1.93 (`v11.2.0-rc3-12135-g148a6f05c2`).

```powershell
gcc -ffreestanding -std=c17 -mgeneral-regs-only -mno-red-zone -fno-stack-protector -Wall -Wextra -Werror -Ikernel/include -fsyntax-only kernel/sched/thread.c kernel/sched/sched.c kernel/sched/process.c kernel/kernel_main.c
cmake --build build -j 8
ctest --test-dir build -j 4 --output-on-failure
./build/unit_tests_thread.exe; ./build/unit_tests_sched.exe; ./build/unit_tests_preempt.exe; ./build/unit_tests_process.exe
cmake -S . -B build/c01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF -DCMAKE_C_COMPILER=gcc -DCMAKE_ASM_NASM_COMPILER=nasm
cmake --build build/c01-clean -j 8
pwsh -NoProfile -File scripts/build_usb_image.ps1 -EfiPath build/c01-clean/BOOTX64.EFI -KernelPath build/c01-clean/zefite_kernel.bin -MkUsbPath build/c01-clean/mkzefite_usb.exe -SkipBuild
$env:PATH = "$PWD\build\qemu-runner;" + $env:PATH
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/c01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 30
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -Graphics -OvmfCode build/qemu-firmware/edk2-x86_64-code.fd -OvmfVars build/qemu-firmware/edk2-i386-vars.fd -MkUsbPath build/c01-clean/mkzefite_usb.exe -SkipBuild -TimeoutSeconds 30
python audit/observe_boot.py build/qemu-runner/qemu-system-x86_64.exe build/qemu-firmware/edk2-x86_64-code.fd build/qemu-firmware/edk2-i386-vars.fd build/zefite_live_usb.img build/c01-observe
```

## Footprint

| Artifact | Before bytes (`ac3808f`) | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 636,416 | 638,464 | `106830150144B8E83144947C5C79D4088DC88E58A39145DD8CA037DC73B47036` |
| `zefite_kernel.bin` | 13,599,072 | 13,603,168 | `EA3BD2ED9991104FE49F7449AE528F0573EAE991FC6520F8ADDCFA645D95B90F` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `CEBF0068CEC4EC6419C19DAECFC852026A6E7FF17BD27624680775337B2BF2C8` |

Before writing this report, tracked working-tree files (`git ls-files`) totaled `6,209,770` logical bytes and `build/c01-clean` totaled `17,461,203` logical bytes.
