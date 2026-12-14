# Phase Report: UA01 - Fault-Safe `copy_from_user`/`copy_to_user` and User `#PF` Containment

- **Phase ID:** `UA01` (Critical)
- **Branch:** `phase/d01-ua01-uaccess-fault`
- **Coverage Items Addressed:** `audit/COVERAGE.tsv` items 128-131, 133-139; `audit/FINDINGS.md` finding `UA01`
- **Status:** PASS (verified host CTest 139/139, clean production build, UEFI live USB QEMU headless + VGA boot, `observe_boot.py`, and bare-metal QEMU `#PF` / Ring 3 probe)

## 1. Objective & Design Summary

Harden kernel-to-user memory access primitives (`validate_user_ptr`, `validate_user_string`, `copy_from_user`, `copy_to_user`, `copy_string_from_user`, `get_user_u32/u64`, `put_user_u32/u64`) and CPU exception dispatch (`exception_handler`) so:
1. Pointer validation checks effective per-page PTE permissions (`VMM_FLAG_PRESENT`, `VMM_FLAG_USER`, `VMM_FLAG_WRITABLE` for writes, `!VMM_FLAG_NO_EXEC` for exec) across every page spanned by a buffer in active user address spaces (`uaccess_validate_range_in_aspace`), closing `syscall.c`'s previous silent pass on unmapped pages (`check_user_write_mapping`) and eliminating two-step string TOCTOU races (`sys_open_handler`, `sys_mount_handler`, `sys_umount_handler`).
2. User memory reads/writes and string scans run inside hardware fault-safe assembly helpers (`uaccess_copy_faultsafe`, `uaccess_strn_chunk_faultsafe` in `kernel/arch/x86_64/uaccess_asm.asm`) guarded by per-thread fixup RIP slots (`thread_t.uaccess_fault_rip`). A concurrent unmap or protection fault during kernel `uaccess` redirects `frame->rip` cleanly in `uaccess_try_recover_fault` (guarded to canonical user CR2 + active `uaccess` window) and returns `-EFAULT` instead of panicking.
3. Boot initialization (`kernel/kernel_main.c` `init_memory`) registers `uaccess_page_fault_handler` via `page_fault_register_handler`.
4. Unhandled Ring 3 / user exceptions (`(frame->cs & 0x3) == 0x3` or `PF_ERR_USER`) contain the fault via `exception_contain_user_fault` and terminate only the offending process (`exception_user_abort_stub` -> `exception_user_abort_exit`, exit code `-(128 + vec)`) with interrupts re-enabled (`IF=1`), while Ring 0 kernel traps continue invoking `kpanic_with_frame`.

## 2. Changed & Added Files

- `CMakeLists.txt`: Added `kernel/arch/x86_64/uaccess_asm.asm` to `ZEFITE_ARCH_ASM_SOURCES`.
- `kernel/arch/x86_64/uaccess_asm.asm`: Added dual-ABI (`win64` / `elf64`) `uaccess_copy_faultsafe` and `uaccess_strn_chunk_faultsafe` with fixup recovery labels and volatile-only register usage.
- `kernel/include/zefite/sched/thread.h`: Added `uint64_t uaccess_fault_rip` per-thread fault recovery slot to `thread_t`.
- `kernel/include/zefite/arch/x86_64/idt.h`: Declared `exception_user_abort_exit`, `exception_get_contained_user_faults`, and host test hook `exception_set_mock_cr2`.
- `kernel/arch/x86_64/interrupts.asm`: Added `exception_user_abort_stub` trampoline (`CPL=0`, `IF=1`, aligned call to `exception_user_abort_exit`).
- `kernel/arch/x86_64/exceptions.c`: Updated `exception_handler` to dispatch `#PF`, distinguish Ring 3 / `PF_ERR_USER` faults via `exception_contain_user_fault` (terminating only the offending process), and preserve `kpanic_with_frame` for unhandled Ring 0 faults.
- `kernel/include/zefite/syscall/uaccess.h` & `kernel/syscall/uaccess.c`: Added `uaccess_validate_range_in_aspace`, page-by-page string copy/validation without double-read TOCTOU, fixup slot management (`uaccess_get_fault_fixup_slot`, `uaccess_try_recover_fault`, `uaccess_page_fault_handler`), and host test strict-paging / mid-copy fault simulation hooks.
- `kernel/syscall/syscall.c`: Replaced `check_user_write_mapping`'s unmapped-page skip with `uaccess_validate_range_in_aspace(..., UACCESS_WRITE)` and switched `sys_open_handler`, `sys_mount_handler`, `sys_umount_handler` to single-pass `copy_string_from_user`.
- `kernel/kernel_main.c`: Registered `uaccess_page_fault_handler` via `page_fault_register_handler` in `init_memory`.
- `tests/unit/syscall/CMakeLists.txt` & `tests/unit/syscall/test_uaccess_fault.c`: Added `unit_tests_uaccess_fault` covering multi-page RW/RO/unmapped/supervisor permissions, bounded page-tail strings, mid-copy fault recovery, kernel NULL-deref non-swallowing guard, and Ring 3 vs Ring 0 exception containment.

## 3. Verification Evidence & Measurements

| Check | Command | Result | Key Metrics / Output |
| :--- | :--- | :--- | :--- |
| Full CMake + Ninja Build | `cmake --build build -j 4` | PASS | `2450/2450` targets built cleanly |
| Freestanding C17 `-Werror` Gate | `gcc -std=c17 -ffreestanding -mgeneral-regs-only ... -Werror -c kernel/syscall/uaccess.c kernel/syscall/syscall.c kernel/arch/x86_64/exceptions.c kernel/kernel_main.c` | PASS | 0 warnings, exit 0 |
| Host Test Suite (`ctest`) | `ctest --test-dir build -j 4 --output-on-failure` | PASS | `139/139` passed (`17.72 sec`), including `unit_tests_uaccess_fault` |
| Production Clean Build | `cmake -S . -B build/ua01-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF && cmake --build build/ua01-clean -j 4` | PASS | `182/182` targets built; `SSE_REGS=0` via `objdump -d` |
| Artifact Determinism | `Get-FileHash build/{,ua01-clean/}zefite_kernel.bin build/{,ua01-clean/}BOOTX64.EFI` | PASS | `zefite_kernel.bin` (`13603232` bytes): `5F85370F3D5CA638E91CB88710AD8C43217414443F14707C936E12094EE3153A`; `BOOTX64.EFI` (`640512` bytes): `F57036A14C0E2720CA326577D90B52A90178B0353E2983C1406868C153890326` |
| Deterministic Live USB Image | `pwsh -ExecutionPolicy Bypass -File scripts/build_usb_image.ps1` | PASS | `67108864` bytes; dual-build SHA-256 `DE058ED0786D8B6994792F34CCC4A8E8A73C2D7FA47BED72C801CC31060E3085` |
| QEMU Live USB Headless & VGA | `pwsh -ExecutionPolicy Bypass -File scripts/test_qemu_usb.ps1` & `-Graphics` (OVMF + QEMU 11.1.93) | PASS | Headless RO root digest check + `-Graphics` 32-bpp VGA check passed |
| Telemetry Boot Check | `python audit/observe_boot.py ... build/ua01-observe` | PASS | `cr3: "0x4000"`, `if_enabled: true`, `halted: 1`; serial logs `[FAULT] Registered recoverable uaccess page-fault handler`, `[IRQ] Interrupts enabled (PIT tick verified)`, `[ZEFITE_KERNEL_BOOT_OK]` |
| Bare-Metal QEMU `#PF` & Ring 3 Probe | Standalone `build/ua01-probe/esp/EFI/BOOT/BOOTX64.EFI` under OVMF/QEMU | PASS | `[UA01_PROBE_COPY_PF_OK]` (`handled_faults=3, unhandled_faults=0`), `[EXC] Contained user fault: Page Fault vec=14 err=0x4 rip=0x6000000A cr2=0x6000F000 pid=3`, `[UA01_PROBE_RING3_PF_OK]`, `[UA01_QEMU_PROBE_PASS]` |

## 4. Boundary & Open Scope

- Changes are strictly confined to `UA01` (`uaccess`, `exceptions`, `fault` registration, and `syscall.c` validation callers).
- Future audit phases (`SY01`, `SC04`, `VM08`, etc.) remain out of scope; work stops at the `UA01` boundary awaiting owner authorization.
