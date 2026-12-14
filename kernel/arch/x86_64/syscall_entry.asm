; Zefite OS - x86-64 Low-Level Fast System Call Entry Trampoline
[bits 64]
default rel

extern syscall_dispatch_entry
extern syscall_invalid_return_abort
global syscall_entry_stub

section .text
syscall_entry_stub:
    ; On entry from hardware SYSCALL instruction (IF=0 per IA32_FMASK):
    ; - RCX contains user RIP
    ; - R11 contains user RFLAGS
    ; - CS and SS set to kernel selectors by STAR MSR; IF masked by IA32_FMASK
    ; - RSP still points to user stack

    ; 1. Swap GS to access per-CPU kernel_rsp0 ([gs:0]) and user_rsp_scratch ([gs:8]),
    ;    push user RSP onto the active kernel stack, clear scratch, and restore GS
    ;    before invoking C so blocking syscalls / context switches never leak GS.base.
    swapgs
    mov [gs:8], rsp
    mov rsp, [gs:0]
    test rsp, rsp
    jz .no_kernel_stack_swapgs

    push qword [gs:8]                 ; user rsp
    mov qword [gs:8], 0
    swapgs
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

    ; 3. Invoke C syscall dispatcher with 16-byte pre-call RSP alignment and DF=0
    ; Save exact struct syscall_regs * pointer in callee-saved RBX across call
    mov rbx, rsp
    and rsp, -16
    sub rsp, 32                       ; 32-byte Microsoft x64 shadow space
    mov rcx, rbx                      ; Arg 0 (MS x64 ABI)
    mov rdi, rbx                      ; Arg 0 (System V AMD64 ABI)
    cld
    call syscall_dispatch_entry
    mov rsp, rbx

    ; 4. Restore preserved registers and extract return value
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11                           ; user rflags
    add rsp, 24                       ; skip r10 (arg 3), r9 (arg 5), r8 (arg 4)
    pop rbp
    add rsp, 24                       ; skip rdi (arg 0), rsi (arg 1), rdx (arg 2)
    pop rcx                           ; user rip
    pop rbx
    pop rax                           ; rax (return code from dispatch)

    ; 5. Validate Ring 3 return target BEFORE restoring user RSP
    ; Reject guard/NULL, non-canonical hole, or kernel addresses in RCX (RIP) or [RSP] (user RSP).
    mov rdx, 0x00007FFFFFFFFFFF
    cmp rcx, 0x1000
    jb .invalid_user_return
    cmp rcx, rdx
    ja .invalid_user_return

    mov rsi, [rsp]
    cmp rsi, 0x1000
    jb .invalid_user_return
    cmp rsi, rdx
    ja .invalid_user_return

    ; Sanitize returned RFLAGS: clear TF/IOPL/NT/VM/AC and enforce IF + reserved bit 1
    mov rdx, 0xFFFFFFFFFFF98EFF
    and r11, rdx
    or r11, 0x202

    pop rsp                           ; restore validated user stack pointer

    ; 6. Register sanitation: clear scratch registers to prevent kernel information leaks
    xor rdx, rdx
    xor rsi, rsi
    xor rdi, rdi
    xor r8, r8
    xor r9, r9
    xor r10, r10

    ; 7. Return to Ring 3 user mode via 64-bit SYSRETQ
    o64 sysret

.invalid_user_return:
    ; Keep RSP on the kernel stack while reporting invalid SYSRET target
    mov rsi, [rsp]                    ; 2nd arg (System V RSI)
    mov rdx, rsi                      ; 2nd arg (MS x64 RDX)
    mov rdi, rcx                      ; 1st arg (System V RDI; MS x64 RCX already holds RCX)
    and rsp, -16
    sub rsp, 32
    cld
    call syscall_invalid_return_abort

.no_kernel_stack_swapgs:
    mov qword [gs:8], 0
    swapgs
.halt_forever:
    cli
    hlt
    jmp .halt_forever
