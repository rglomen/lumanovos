; LumanovOS - gorev degistirme (context switch)
[bits 64]
section .text
extern task_exit
extern sched_post_switch

; void context_switch(uint64_t *old_rsp, uint64_t new_rsp)
; Callee-saved registerlar + RFLAGS eski gorevin yiginina itilir,
; yeni gorevin yigini yuklenir ve onunkiler geri alinir.
global context_switch
context_switch:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    pushfq
    mov [rdi], rsp
    mov rsp, rsi
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; Yeni kernel gorevinin ilk calistigi yer: r12 = fonksiyon, r13 = arguman
global task_enter_kernel
task_enter_kernel:
    mov edi, 1                  ; to_kernel_thread = true
    call sched_post_switch
    sti                         ; zamanlayici tikleri cekirdek gorevinde de islesin
    mov rdi, r13
    call r12
    mov edi, eax
    call task_exit
.hang:
    hlt
    jmp .hang

; Yeni kullanici surecinin ilk calistigi yer: yiginda hazir iretq cercevesi var.
; r12 = argc, r13 = argv (kullanici adresi)
global task_enter_user
task_enter_user:
    xor edi, edi                ; to_kernel_thread = false
    call sched_post_switch
    mov rdi, r12
    mov rsi, r13
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq                   ; ring 3'e gec

; fork/clone ile olusan cocuk surecin ilk calistigi yer (yiginda struct regs var)
global task_enter_fork
task_enter_fork:
    xor edi, edi                ; to_kernel_thread = false
    call sched_post_switch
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
