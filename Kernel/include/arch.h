#pragma once
#include <stdint.h>
#include <stdbool.h>

/* isr_common'in yigina ittigi sirayla birebir ayni */
struct regs {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;   /* CPU tarafindan itilir */
};

typedef void (*irq_handler_t)(struct regs *r);

void gdt_init(void);
void gdt_init_ap(int cpu_id);
void gdt_set_kernel_stack(uint64_t rsp0);
void idt_init(void);
void idt_load(void);
void irq_register(uint8_t irq, irq_handler_t handler);

/* ---- CPU bilgisi ---- */
struct cpu_info {
    char     vendor[13];
    char     brand[49];
    uint32_t family, model, stepping;
    uint32_t feat_ecx, feat_edx, ext_ecx, ext_edx;
    uint64_t tsc_mhz;
};
void cpu_init(void);
void cpu_init_ap(void);
void cpu_setup_ap_syscalls(int cpu_id);
const struct cpu_info *cpu_get_info(void);
void cpu_print_info(void);
bool cpu_has_nx(void);
bool cpu_has_rdrand(void);
uint64_t cpu_random64(void);
uint64_t rdtsc(void);
