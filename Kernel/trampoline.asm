; LumanovOS - AP (Application Processor) 16 -> 32 -> 64-bit baslatma trambolini
; Fiziksel 0x8000 adresine kopyalanir (SIPI vector = 0x08 -> CS:IP = 0x0800:0x0000).
; Parametre blogu 0x8F00 adresindedir:
;   [0x8F00] u64 kernel_cr3
;   [0x8F08] u64 ap_stack_top
;   [0x8F10] u64 ap_main_addr
;   [0x8F18] u32 cpu_id
;   [0x8F1C] u32 efer_extra (NXE vb.)
;   [0x8F20] u32 ap_started

%define TRAMP_BASE 0x8000
%define TRAMP_OFF(lbl) (TRAMP_BASE + ((lbl) - ap_trampoline_start))

section .rodata
align 16
global ap_trampoline_start
global ap_trampoline_end

[bits 16]
ap_trampoline_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x8EF0

    lgdt [TRAMP_OFF(ap_gdtr)]

    mov eax, cr0
    or eax, 1                   ; Protected Mode (PE=1)
    mov cr0, eax

    jmp dword 0x08:TRAMP_OFF(ap_pm32)

[bits 32]
align 8
ap_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax

    mov eax, cr4
    or eax, (1 << 5)            ; PAE=1
    mov cr4, eax

    mov eax, [0x8F00]           ; kernel_pml4 fiziksel adresi
    mov cr3, eax

    mov ecx, 0xC0000080         ; IA32_EFER
    rdmsr
    or eax, (1 << 8)            ; LME=1
    or eax, [0x8F1C]            ; NXE (destekleniyorsa)
    wrmsr

    mov eax, cr0
    or eax, (1 << 31) | (1 << 16) ; PG=1, WP=1
    mov cr0, eax

    jmp 0x18:TRAMP_OFF(ap_lm64)

[bits 64]
align 8
ap_lm64:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, [0x8F08]
    xor rbp, rbp
    mov edi, [0x8F18]           ; cpu_id
    mov rax, [0x8F10]           ; ap_main
    call rax
.hang:
    cli
    hlt
    jmp .hang

align 8
ap_gdt:
    dq 0x0000000000000000       ; 0x00 null
    dq 0x00CF9A000000FFFF       ; 0x08 32-bit kod
    dq 0x00CF92000000FFFF       ; 0x10 veri
    dq 0x00AF9A000000FFFF       ; 0x18 64-bit kod
ap_gdtr:
    dw (4 * 8 - 1)
    dd TRAMP_OFF(ap_gdt)

ap_trampoline_end:
