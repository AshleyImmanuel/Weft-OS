; Zefite OS - x86-64 Low-Level Fast System Call Entry Trampoline
[bits 64]
default rel

extern syscall_dispatch_entry
extern zefite_active_kernel_rsp0
global syscall_entry_stub

section .data
align 16
user_rsp_scratch: dq 0

section .text
syscall_entry_stub:
    ; On entry from hardware SYSCALL instruction:
    ; - RCX contains user RIP
    ; - R11 contains user RFLAGS
    ; - CS and SS set to kernel selectors by STAR MSR
    ; - RSP still points to user stack

    ; 1. Switch to active kernel stack
    mov [rel user_rsp_scratch], rsp
    mov rsp, [rel zefite_active_kernel_rsp0]

    ; 2. Push user context frame matching struct syscall_regs (16 quadwords = 128 bytes)
    push qword [rel user_rsp_scratch] ; rsp
    push rax                          ; rax (syscall number)
    push rbx                          ; rbx
    push rcx                          ; rcx (user rip)
    push rdx                          ; rdx (arg 2)
    push rsi                          ; rsi (arg 1)
    push rdi                          ; rdi (arg 0)
    push rbp                          ; rbp
    push r8                           ; r8  (arg 4)
    push r9                           ; r9  (arg 5)
    push r10                          ; r10 (arg 3)
    push r11                          ; r11 (user rflags)
    push r12                          ; r12
    push r13                          ; r13
    push r14                          ; r14
    push r15                          ; r15

    ; 3. Invoke C syscall dispatcher
    ; Pass pointer to struct syscall_regs in RCX (MS x64 ABI) and RDI (System V AMD64 ABI)
    mov rcx, rsp
    mov rdi, rsp
    sub rsp, 40                       ; 32-byte shadow space + 8-byte stack alignment
    call syscall_dispatch_entry
    add rsp, 40

    ; 4. Restore preserved registers and extract return value
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11                           ; user rflags
    add rsp, 8                        ; skip r10 (arg 3)
    add rsp, 8                        ; skip r9  (arg 5)
    add rsp, 8                        ; skip r8  (arg 4)
    pop rbp
    add rsp, 8                        ; skip rdi (arg 0)
    add rsp, 8                        ; skip rsi (arg 1)
    add rsp, 8                        ; skip rdx (arg 2)
    pop rcx                           ; user rip
    pop rbx
    pop rax                           ; rax (return code from dispatch)
    pop rsp                           ; restore user stack pointer

    ; 5. Register sanitation: clear scratch registers to prevent kernel information leaks
    xor rdx, rdx
    xor rsi, rsi
    xor rdi, rdi
    xor r8, r8
    xor r9, r9
    xor r10, r10

    ; 6. Return to Ring 3 user mode via 64-bit SYSRETQ
    o64 sysret
