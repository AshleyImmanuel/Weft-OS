; Zefite OS - Ring 3 syscall/sysretq round-trip boot self-test (TE01).
; Built only when ZEFITE_RING3_SELFTEST is defined; the production image
; never transitions to Ring 3 (ADR-0137).

[bits 64]

global ring3_selftest_enter
global ring3_selftest_finish
global ring3_selftest_user_start
global ring3_selftest_user_end

section .text

; void ring3_selftest_enter(uint64_t user_rip /* rcx */,
;                           uint64_t user_rsp /* rdx */,
;                           uint64_t kernel_stack_top /* r8 */)  (MS x64 ABI)
;
; Saves the boot thread's kernel RSP with the callee-saved set the C caller
; expects preserved, switches to the dedicated selftest kernel stack (TSS RSP0
; and the per-CPU syscall stack were already re-pointed by the C caller), and
; IRETQs to Ring 3 with interrupts enabled in user RFLAGS (0x202); an IRQ
; landing in Ring 3 pushes onto the dedicated stack, not the boot frame. The
; only way back is the exit syscall handler calling ring3_selftest_finish.
ring3_selftest_enter:
    push rbp
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov [rel ring3_selftest_saved_rsp], rsp

    mov rsp, r8
    push 0x23                           ; user SS (USER_DS | RPL3)
    push rdx                            ; user RSP
    push 0x202                          ; RFLAGS: IF=0, reserved bit 1 set
    push 0x2B                           ; user CS (USER_CS64 | RPL3)
    push rcx                            ; user RIP
    iretq

; void ring3_selftest_finish(void) — never returns to its caller.
; Restores the RSP saved at enter and pops the same callee-saved set, so
; control resumes inside ring3_selftest_run as if enter had returned.
ring3_selftest_finish:
    mov rsp, [rel ring3_selftest_saved_rsp]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    pop rbp
    ret

; Ring 3 payload. Position-independent and memory-free: two syscalls through
; the production entry stub. The ping argument must return bitwise inverted
; (proves arguments reach the kernel and the return value reaches Ring 3);
; the exit syscall carries a sentinel (0 success, nonzero failure). Syscall
; numbers are fixed by _Static_assert in ring3_selftest.c.
ring3_selftest_user_start:
    mov rax, 90                         ; SYS_selftest_ping
    mov rdi, 0x5A5AC123                 ; ping argument
    syscall
    mov rdx, 0xFFFFFFFFA5A53EDC         ; expected: ~0x5A5AC123
    cmp rax, rdx
    jne .user_fail
    mov rax, 91                         ; SYS_selftest_exit
    xor edi, edi                        ; success sentinel
    syscall
.user_fail:
    mov rax, 91
    mov edi, 1                          ; failure sentinel
    syscall
ring3_selftest_user_end:

section .data
align 8
ring3_selftest_saved_rsp: dq 0
