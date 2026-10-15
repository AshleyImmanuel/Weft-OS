; Zefite OS - Production x86-64 Kernel Boot Entry
[bits 64]
default rel

global _start
extern kernel_main

section .text.boot
_start:
    ; Clear Direction Flag (standard x86-64 ABI invariant)
    cld

    ; Establish 16-byte aligned stack frame
    mov rsp, stack_top
    and rsp, -16

    ; Pass boot info pointer (RCX in Microsoft x64, RDI in System V)
    mov rdi, rcx

    ; Allocate 32-byte shadow space + 8-byte alignment for Microsoft x64 ABI
    sub rsp, 40

    ; Call kernel main entry point
    call kernel_main

    add rsp, 40

.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
stack_bottom:
    resb 16384 ; 16 KiB early kernel stack
stack_top:
