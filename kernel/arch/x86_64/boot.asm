; Zefite OS - Production x86-64 Kernel Boot Entry
[bits 64]
default rel

global _start
extern kernel_main
extern __kernel_start
extern __kernel_end

section .text.boot
_start:
    cli
    ; Clear Direction Flag (standard x86-64 ABI invariant)
    cld

    ; Establish 16-byte aligned stack frame
    mov rsp, stack_top
    and rsp, -16

    ; RIP-relative bounds follow the loaded PE, including when its preferred base is occupied.
    ; RCX retains the boot info pointer for the Microsoft x64 kernel entry.
    lea rdx, [rel __kernel_start]
    lea r8, [rel __kernel_end]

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
