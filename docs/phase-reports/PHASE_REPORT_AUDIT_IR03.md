# IR03 — x86-64 interrupt stub ABI alignment and compiler policy

13 December 2026. Baseline `d955eda` on `main`. This micro-phase resolves [IR03](../../audit/FINDINGS.md#ir03--confirmed-defect--high) for `isr_common_stub`, `irq_common_stub`, and freestanding kernel/EFI C register usage.

## Change

- Replaced duplicated `isr_common_stub` and `irq_common_stub` bodies in `kernel/arch/x86_64/interrupts.asm` with a shared `COMMON_STUB` macro that saves the 15 general-purpose registers (`struct interrupt_frame`, 176 bytes), passes `&frame` in `RCX` (Microsoft x64) and `RDI` (System V AMD64), saves the frame top in callee-saved `RBX`, aligns `RSP` (`and rsp, -16`), reserves 32-byte Microsoft x64 shadow space (`sub rsp, 32`), clears the Direction Flag (`cld`) before calling C, and restores `mov rsp, rbx` before popping GPRs and `iretq`.
- Added `-mgeneral-regs-only` to `KERNEL_C_FLAGS` in `CMakeLists.txt` so all freestanding kernel and EFI C translation units emit GPR-only instructions; explicit extended-state save/restore (`FXSAVE`/`XSAVE`) belongs to the user-space Ring 3 context-switch boundary (`ADR-0001`).

## Verification

| Check | Result |
|---|---|
| Emitted assembly & SSE scan | PASS. `objdump -d` on `interrupts.asm.obj` verified `and $0xfffffffffffffff0,%rsp`, `sub $0x20,%rsp`, `cld`, `call`, and `mov %rbx,%rsp` in both `isr_common_stub` and `irq_common_stub`. Disassembly scans of `BOOTX64.EFI` and `zefite_kernel.exe` found zero `xmm`/`ymm`/`zmm`/`movaps`/`movups`/`movdqa`/`movdqu`/`fxsave`/`xsave` instructions (`Count: 0`). |
| Frame layout test | PASS. `test_interrupt_frame_abi_layout` in `unit_tests_idt` verified `sizeof(struct interrupt_frame) == 176` (16-byte aligned) and exact offsets matching `COMMON_STUB`. |
| Instrumented QEMU IRQ & `#PF` probe | PASS. A standalone QEMU/OVMF probe (`PROBE.EFI`) linked against the `build/ir03-clean` objects reported `[IR03_PROBE] aligned=1 misaligned=1 pf=1` and `[IR03_QEMU_PROBE_PASS]`: aligned and 8-byte-misaligned `int $0x20` calls with `DF=1` and 13 sentinel GPRs entered C with `DF=0` and `(uintptr_t)frame % 16 == 0` and restored `DF=1` and all sentinel GPRs across `iretq`; a hardware `#PF` entered `page_fault_dispatch` with `DF=0`, 16-byte aligned frame, and resumed cleanly. |
| Host build & CTest | PASS. All `138` registered CTest targets passed in `8.67` s with zero compiler warnings. |
| Production build & boot | PASS. Incremental and clean (`build/ir03-clean`, `-DZEFITE_BUILD_TESTS=OFF`) `BOOTX64.EFI` and `zefite_kernel.bin` matched by SHA-256. Two deterministic USB builds matched (`E19D53ED1110EF711633ADA2656B97307CE2FD392086E3B2546F5509CD3993F6`). Headless and VGA QEMU guests read `/etc/version` from the read-only live root and preserved the disposable disk digest; VGA initialized a 32-bpp framebuffer. |

`syscall_entry.asm` (`SY01`), PIC EOI ordering (`IR01`), timer callback lifetime (`IR02`), and Ring 3 extended-state switching (`IR04`) remain separate open findings. [Toolchain ADR](../adr/ADR-0001-BOOT-AND-TOOLCHAIN.md) · [IDT tests](../../tests/unit/arch/test_idt.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake -S . -B build/ir03-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/ir03-clean --target zefite_efi zefite_kernel mkzefite_usb -j 8
objdump -d build/ir03-clean/kernel/CMakeFiles/zefite_kernel_objects.dir/arch/x86_64/interrupts.asm.obj
cmake --build build/verify-commit -j 8
ctest --test-dir build/verify-commit -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild -EfiPath build/ir03-clean/BOOTX64.EFI -KernelPath build/ir03-clean/zefite_kernel.bin -MkUsbPath build/ir03-clean/mkzefite_usb.exe
$env:Path = (Resolve-Path 'build/qemu-runner').Path + ';' + $env:Path
$code = (Resolve-Path 'build/qemu-firmware/edk2-x86_64-code.fd').Path
$vars = (Resolve-Path 'build/qemu-firmware/edk2-i386-vars.fd').Path
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -MkUsbPath build/ir03-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -MkUsbPath build/ir03-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Before bytes | After bytes | SHA-256 |
|---|---:|---:|---|
| `BOOTX64.EFI` | 610,304 | 609,792 | `A28D90187AE3EEE9528F334D171623ABEDE772C83FB8507AAB5598E93B51F7FA` |
| `zefite_kernel.bin` | 13,574,940 | 13,574,900 | `445FDB93176C1FB4BA4CD1DE878BE08E707C1DB71148843E131ED04F96234616` |
| `zefite_live_usb.img` | 67,108,864 | 67,108,864 | `E19D53ED1110EF711633ADA2656B97307CE2FD392086E3B2546F5509CD3993F6` |

Before adding this report, tracked working-tree files totaled `5,940,792` logical bytes (`git ls-files`) and `build/ir03-clean` totaled `17,156,142` logical bytes.
