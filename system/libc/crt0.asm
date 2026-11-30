; Kullanici programlarinin giris noktasi. Kernel: rdi = argc, rsi = argv
[bits 64]
section .text.start progbits alloc exec nowrite align=16
global _start
extern __libc_start

_start:
    xor ebp, ebp
    and rsp, -16
    call __libc_start
.hang:
    jmp .hang
