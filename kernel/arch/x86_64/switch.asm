bits 64
default rel

global thread_switch_asm

section .text
; Function signature: void thread_switch_asm(uint64_t **old_rsp, uint64_t *new_rsp)
; MinGW x64 calling convention:
;   rcx = old_rsp (pointer to old thread's rsp storage)
;   rdx = new_rsp (target stack pointer of new thread)
;
; Callee-saved registers saved on stack:
;   rbp, rbx, r12, r13, r14, r15, rdi, rsi
thread_switch_asm:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    push rdi
    push rsi

    ; Save old stack pointer
    mov [rcx], rsp

    ; Switch to new stack pointer
    mov rsp, rdx

    ; Restore registers from new stack
    pop rsi
    pop rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp

    ret
