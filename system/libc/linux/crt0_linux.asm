; LumanovOS kullanici programlarinin Linux giris noktasi.
; Linux cekirdegi yigini soyle birakir: [rsp] = argc, [rsp+8..] = argv, NULL, envp..., NULL
[bits 64]
section .text.start progbits alloc exec nowrite align=16
global _start
extern __libc_start_linux

_start:
    xor ebp, ebp
    mov rdi, [rsp]              ; argc
    lea rsi, [rsp + 8]          ; argv
    lea rdx, [rsi + rdi * 8 + 8]; envp
    and rsp, -16
    call __libc_start_linux
.hang:
    jmp .hang
