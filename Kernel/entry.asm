; LumanovOS kernel giris noktasi (64-bit). Stage 2 buraya RDI = boot_info ile atlar.
[bits 64]
section .text.entry
global _start
extern kmain
extern __bss_start
extern __bss_end

_start:
    cli
    cld
    mov r12, rdi                ; boot_info'yu sakla

    ; .bss'yi sifirla (duz binary'de .bss diskte yoktur)
    lea rdi, [rel __bss_start]
    lea rcx, [rel __bss_end]
    sub rcx, rdi
    xor eax, eax
    rep stosb

    lea rsp, [rel stack_top]
    xor rbp, rbp
    mov rdi, r12
    call kmain
.hang:
    cli
    hlt
    jmp .hang

section .bss
align 16
stack_bottom:
    resb 32768
stack_top:
