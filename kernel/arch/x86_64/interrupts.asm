; Zefite OS - x86-64 CPU Exception and Interrupt Stubs
[bits 64]
default rel

extern exception_handler
extern irq_dispatch
global load_idt

%macro IRQ_STUB 2
global irq%1
irq%1:
    push qword 0        ; Dummy error code
    push qword %2       ; Interrupt vector
    jmp irq_common_stub
%endmacro

; Hardware IRQs 0-15 mapped to vectors 32-47
IRQ_STUB 0, 32
IRQ_STUB 1, 33
IRQ_STUB 2, 34
IRQ_STUB 3, 35
IRQ_STUB 4, 36
IRQ_STUB 5, 37
IRQ_STUB 6, 38
IRQ_STUB 7, 39
IRQ_STUB 8, 40
IRQ_STUB 9, 41
IRQ_STUB 10, 42
IRQ_STUB 11, 43
IRQ_STUB 12, 44
IRQ_STUB 13, 45
IRQ_STUB 14, 46
IRQ_STUB 15, 47

%macro ISR_NOERRCODE 1
global isr%1
isr%1:
    push qword 0        ; Dummy error code
    push qword %1       ; Interrupt number
    jmp isr_common_stub
%endmacro

%macro ISR_ERRCODE 1
global isr%1
isr%1:
    push qword %1       ; Interrupt number (error code already on stack)
    jmp isr_common_stub
%endmacro

; 0: Divide by Zero
ISR_NOERRCODE 0
; 1: Debug
ISR_NOERRCODE 1
; 2: Non-Maskable Interrupt
ISR_NOERRCODE 2
; 3: Breakpoint
ISR_NOERRCODE 3
; 4: Overflow
ISR_NOERRCODE 4
; 5: Bound Range Exceeded
ISR_NOERRCODE 5
; 6: Invalid Opcode
ISR_NOERRCODE 6
; 7: Device Not Available
ISR_NOERRCODE 7
; 8: Double Fault (pushes error code)
ISR_ERRCODE   8
; 9: Coprocessor Segment Overrun
ISR_NOERRCODE 9
; 10: Invalid TSS (pushes error code)
ISR_ERRCODE   10
; 11: Segment Not Present (pushes error code)
ISR_ERRCODE   11
; 12: Stack-Segment Fault (pushes error code)
ISR_ERRCODE   12
; 13: General Protection Fault (pushes error code)
ISR_ERRCODE   13
; 14: Page Fault (pushes error code)
ISR_ERRCODE   14
; 15: Reserved
ISR_NOERRCODE 15
; 16: x87 FPU Floating-Point Error
ISR_NOERRCODE 16
; 17: Alignment Check (pushes error code)
ISR_ERRCODE   17
; 18: Machine Check
ISR_NOERRCODE 18
; 19: SIMD Floating-Point Exception
ISR_NOERRCODE 19
; 20: Virtualization Exception
ISR_NOERRCODE 20
; 21: Control Protection Exception (pushes error code)
ISR_ERRCODE   21
; 22-27: Reserved
ISR_NOERRCODE 22
ISR_NOERRCODE 23
ISR_NOERRCODE 24
ISR_NOERRCODE 25
ISR_NOERRCODE 26
ISR_NOERRCODE 27
; 28: Hypervisor Injection Exception
ISR_NOERRCODE 28
; 29: VMM Communication Exception (pushes error code)
ISR_ERRCODE   29
; 30: Security Exception (pushes error code)
ISR_ERRCODE   30
; 31: Reserved
ISR_NOERRCODE 31

section .text

; Common x86-64 interrupt/exception entry/exit sequence:
; - Saves all 15 GPRs matching struct interrupt_frame.
; - Passes &frame in RCX (Microsoft x64) and RDI (System V AMD64).
; - Guarantees 16-byte pre-call RSP alignment, 32-byte Microsoft x64 shadow space,
;   and DF=0 (CLD) before calling C; kernel C compiles with -mgeneral-regs-only.
; - Restores the exact frame pointer from callee-saved RBX before popping GPRs.
%macro COMMON_STUB 1
    push rax
    push rbx
    push rcx
    push rdx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rcx, rsp
    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    sub rsp, 32
    cld
    call %1
    mov rsp, rbx

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rdx
    pop rcx
    pop rbx
    pop rax

    ; Drop interrupt number and error code
    add rsp, 16
    iretq
%endmacro

isr_common_stub:
    COMMON_STUB exception_handler

irq_common_stub:
    COMMON_STUB irq_dispatch

extern exception_user_abort_exit
global exception_user_abort_stub
exception_user_abort_stub:
    ; Entered via iretq from Ring 3 fault containment (CPL=0, IF=1).
    ; RDI/RCX already carry the negative exit code installed in frame.
    and rsp, -16
    sub rsp, 32
    cld
    call exception_user_abort_exit
.abort_spin:
    hlt
    jmp .abort_spin

load_idt:
    lidt [rcx]
    ret
