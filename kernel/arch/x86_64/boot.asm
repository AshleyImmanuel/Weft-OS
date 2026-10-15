; Zefite OS - Minimal x86-64 Kernel Boot Entry
[bits 64]
default rel

global _start
extern kernel_main

section .text.boot
_start:
    ; Establish 16-byte aligned stack frame
    mov rsp, stack_top
    and rsp, -16

    ; Pass boot info pointer (RCX in Microsoft x64, RDI in System V)
    ; RCX is set by loader; pass to RDI as well for cross-ABI compatibility
    mov rdi, rcx

    ; Call main kernel entry point
    call kernel_main

.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
stack_bottom:
    resb 16384 ; 16 KiB early kernel stack
stack_top:
