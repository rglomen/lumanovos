/* 64-bit GDT + Cekirdek Basina (Per-CPU) TSS.
 * Her mantiksal CPU kendi TSS girdisine (0x28 + cpu_id * 16) ve kendi #DF yiginina
 * sahiptir; boylece cok cekirdekte ayni anda birden fazla surec Ring 3 <-> Ring 0
 * gecisi yapabilir ve `str` yazmacindan aktif CPU kimligi okunabilir. */
#include "arch.h"
#include "smp.h"
#include <stdint.h>

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct tss {
    uint32_t reserved0;
    uint64_t rsp0, rsp1, rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

static uint64_t gdt[5 + MAX_CPUS * 2];
static struct tss tss[MAX_CPUS];
static struct gdt_ptr gp;
static uint8_t df_stack[MAX_CPUS][8192] __attribute__((aligned(16)));

extern void gdt_flush(struct gdt_ptr *p);

static void setup_tss_desc(int cpu_id) {
    tss[cpu_id].iomap_base = sizeof(struct tss);
    tss[cpu_id].ist[0] = (uint64_t)df_stack[cpu_id] + sizeof(df_stack[cpu_id]);
    uint64_t base = (uint64_t)&tss[cpu_id], limit = sizeof(struct tss) - 1;
    int idx = 5 + cpu_id * 2;
    /* 0x89 = musait 64-bit TSS (ltr sonrasi CPU bunu 0x8B mesgul yapar) */
    gdt[idx]     = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
                   (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[idx + 1] = base >> 32;
}

void gdt_init(void) {
    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFFULL;     /* 0x08 kernel kod  (ring 0) */
    gdt[2] = 0x00CF92000000FFFFULL;     /* 0x10 kernel veri (ring 0) */
    gdt[3] = 0x00CFF2000000FFFFULL;     /* 0x18 kullanici veri (ring 3) */
    gdt[4] = 0x00AFFA000000FFFFULL;     /* 0x20 kullanici kod  (ring 3) */

    for (int i = 0; i < MAX_CPUS; i++) setup_tss_desc(i);

    gp.limit = sizeof(gdt) - 1;
    gp.base  = (uint64_t)gdt;
    gdt_flush(&gp);
    __asm__ volatile("ltr %0" :: "r"((uint16_t)0x28));
}

void gdt_init_ap(int cpu_id) {
    setup_tss_desc(cpu_id);
    gdt_flush(&gp);
    uint16_t sel = (uint16_t)(0x28 + cpu_id * 16);
    __asm__ volatile("ltr %0" :: "r"(sel));
}

void gdt_set_kernel_stack(uint64_t rsp0) {
    int id = smp_cpu_id();
    tss[id].rsp0 = rsp0;
    cpus[id].syscall_kstack = rsp0;
}
