; LumanovOS - kesme giris noktalari ve GDT yukleme
[bits 64]
section .text
extern isr_handler

; void gdt_flush(struct gdt_ptr *p)
global gdt_flush
gdt_flush:
    lgdt [rdi]
    mov ax, 0x10                ; kernel veri segmenti
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    pop rdi                     ; donus adresi
    mov rax, 0x08               ; kernel kod segmenti
    push rax
    push rdi
    retfq                       ; CS'yi yeniden yukle

; 0-31: CPU istisnalari, 32-47: donanim IRQ'lari
; Bazi istisnalarda CPU kendisi hata kodu iter; digerlerinde 0 iteriz.
%assign i 0
%rep 48
isr_stub_%+i:
%if !(i == 8 || i == 10 || i == 11 || i == 12 || i == 13 || i == 14 || i == 17 || i == 21 || i == 29 || i == 30)
    push qword 0
%endif
    push qword i
    jmp isr_common
%assign i i+1
%endrep

; int 0x80: sistem cagrisi (DPL 3)
global isr_stub_128
isr_stub_128:
    push qword 0
    push qword 0x80
    jmp isr_common

; Yerel APIC zamanlayici ve SMP IPI kesmeleri
global isr_stub_240
isr_stub_240:
    push qword 0
    push qword 240
    jmp isr_common

global isr_stub_241
isr_stub_241:
    push qword 0
    push qword 241
    jmp isr_common

global isr_stub_242
isr_stub_242:
    push qword 0
    push qword 242
    jmp isr_common

global isr_stub_255
isr_stub_255:
    push qword 0
    push qword 255
    jmp isr_common

; Linux x86_64 `syscall` komutu giris noktasi (RCX = kullanici RIP, R11 = RFLAGS)
global linux_syscall_entry
linux_syscall_entry:
    swapgs
    mov [gs:0], rsp             ; kullanici RSP'yi gecici kaydet
    mov rsp, [gs:8]             ; cekirdek yiginina gec (current->kstack_top)
    push qword 0x1B             ; ss  = kullanici veri | RPL 3
    push qword [gs:0]           ; rsp = kullanici RSP
    swapgs                      ; GS yazmacini hemen geri yukle
    push r11                    ; rflags
    push qword 0x23             ; cs  = kullanici kod | RPL 3
    push rcx                    ; rip
    push qword 0                ; err_code
    push qword 0x81             ; int_no = 0x81 (Linux syscall)
    jmp isr_common

isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp                ; struct regs *
    cld
    call isr_handler
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16                 ; int_no + err_code
    iretq

section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 48
    dq isr_stub_%+i
%assign i i+1
%endrep
