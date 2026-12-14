; Zefite OS - x86-64 Fault-Safe User-Memory Copy and String Primitives
[bits 64]
default rel

global uaccess_copy_faultsafe
global uaccess_strn_chunk_faultsafe

section .text

; Normalize arguments into Win64 register layout:
;   rcx = arg1, rdx = arg2, r8 = arg3, r9 = arg4
%macro NORMALIZE_ARGS4 0
%ifidn __OUTPUT_FORMAT__, win64
    ; Already in rcx, rdx, r8, r9
%else
    mov r9, rcx
    mov r8, rdx
    mov rdx, rsi
    mov rcx, rdi
%endif
%endmacro

; int uaccess_copy_faultsafe(void *dst, const void *src, size_t n, volatile uint64_t *fixup_slot)
; Returns:
;   0  on full copy success
;  -1  if a hardware #PF fault occurred during memory access
uaccess_copy_faultsafe:
    NORMALIZE_ARGS4

    test r8, r8
    jz .copy_ok

    lea rax, [rel .copy_fault]
    mov [r9], rax

.copy_qword_loop:
    cmp r8, 8
    jb .copy_byte_loop
    mov rax, [rdx]
    mov [rcx], rax
    add rdx, 8
    add rcx, 8
    sub r8, 8
    jmp .copy_qword_loop

.copy_byte_loop:
    test r8, r8
    jz .copy_done
    mov al, [rdx]
    mov [rcx], al
    inc rdx
    inc rcx
    dec r8
    jmp .copy_byte_loop

.copy_done:
    mov qword [r9], 0
.copy_ok:
    xor eax, eax
    ret

.copy_fault:
    mov qword [r9], 0
    mov eax, -1
    ret

; int uaccess_strn_chunk_faultsafe(char *dst_or_null, const char *src, size_t *len_inout, volatile uint64_t *fixup_slot)
; On input: *len_inout = chunk length to scan.
; Returns:
;   0  NUL terminator found within chunk (*len_inout updated to bytes before NUL)
;   1  chunk scanned/copied without encountering NUL
;  -1  hardware #PF fault occurred during access
uaccess_strn_chunk_faultsafe:
    NORMALIZE_ARGS4

    mov r10, [r8]
    xor r11d, r11d
    test r10, r10
    jz .str_no_nul

    lea rax, [rel .str_fault]
    mov [r9], rax

.str_loop:
    mov al, [rdx + r11]
    test rcx, rcx
    jz .str_skip_store
    mov [rcx + r11], al
.str_skip_store:
    test al, al
    jz .str_found_nul
    inc r11
    cmp r11, r10
    jb .str_loop

    mov qword [r9], 0
.str_no_nul:
    mov eax, 1
    ret

.str_found_nul:
    mov qword [r9], 0
    mov [r8], r11
    xor eax, eax
    ret

.str_fault:
    mov qword [r9], 0
    mov eax, -1
    ret
