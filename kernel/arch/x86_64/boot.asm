; Zefite OS - Production x86-64 Kernel Boot Entry
[bits 64]
default rel

global _start
global zefite_efi_start
extern kernel_main
extern __kernel_start
extern __kernel_end

section .text.boot
_start:
    cli
    lea rdx, [rel __kernel_start]
    lea r8, [rel __kernel_end]

; EFI already supplies the validated loaded-image range in RDX and R8.
zefite_efi_start:
    cli
    ; Clear Direction Flag (standard x86-64 ABI invariant)
    cld

    ; Establish 16-byte aligned stack frame
    lea rsp, [rel stack_top]
    and rsp, -16

    ; Microsoft x64 requires shadow space and a 16-byte aligned pre-call RSP.
    sub rsp, 32

    ; Call kernel main entry point
    call kernel_main

    add rsp, 32

.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
stack_bottom:
    resb 16384 ; 16 KiB early kernel stack
stack_top:
