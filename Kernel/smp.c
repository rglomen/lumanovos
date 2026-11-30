/* =============================================================================
 *  Cok Cekirdek (SMP) ve Yerel APIC (LAPIC) Yonetimi
 *  - ACPI MADT tablosundan mantiksal cekirdeklerin Local APIC kimliklerini okur
 *  - Her cekirdege ozel TSS, idle gorevi ve 250 Hz Yerel APIC zamanlayicisi kurar
 *  - INIT-SIPI-SIPI protokolu ile AP cekirdeklerini 0x8000 trambolininden uyandirir
 *  - Reschedule (241) ve TLB Shootdown (242) IPI kesmelerini isler
 * ============================================================================= */
#include "smp.h"
#include "arch.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

/* LAPIC yazmac ofsetleri */
#define LAPIC_ID        0x020
#define LAPIC_TPR       0x080
#define LAPIC_EOI       0x0B0
#define LAPIC_DFR       0x0E0
#define LAPIC_SVR       0x0F0
#define LAPIC_ESR       0x280
#define LAPIC_ICR_LO    0x300
#define LAPIC_ICR_HI    0x310
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_LVT_LINT0 0x350
#define LAPIC_LVT_LINT1 0x360
#define LAPIC_LVT_ERR   0x370
#define LAPIC_TICR      0x380
#define LAPIC_TCCR      0x390
#define LAPIC_TDCR      0x3E0

extern const uint8_t ap_trampoline_start[];
extern const uint8_t ap_trampoline_end[];

struct cpu_local cpus[MAX_CPUS];
static volatile uint8_t *lapic_mmio;
static uint32_t lapic_ticks_per_irq;
static volatile uint32_t online_count = 1;

/* Kooperatif cekirdek kilidi (BKL) */
static spinlock_t bkl_spin;
static volatile int bkl_owner = -1;
static volatile int bkl_depth = 0;

void kernel_lock(void) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    int me = smp_cpu_id();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == me) {
        bkl_depth++;
    } else {
        spin_lock(&bkl_spin);
        __atomic_store_n(&bkl_owner, me, __ATOMIC_RELAXED);
        bkl_depth = 1;
    }
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void kernel_unlock(void) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    int me = smp_cpu_id();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == me) {
        if (--bkl_depth <= 0) {
            bkl_depth = 0;
            __atomic_store_n(&bkl_owner, -1, __ATOMIC_RELAXED);
            spin_unlock(&bkl_spin);
        }
    }
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

int kernel_unlock_all(void) {
    int me = smp_cpu_id();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) != me) return 0;
    int d = bkl_depth;
    bkl_depth = 0;
    __atomic_store_n(&bkl_owner, -1, __ATOMIC_RELAXED);
    spin_unlock(&bkl_spin);
    return d;
}

void kernel_relock(int depth) {
    if (depth <= 0) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    int me = smp_cpu_id();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == me) {
        bkl_depth += depth;
    } else {
        spin_lock(&bkl_spin);
        __atomic_store_n(&bkl_owner, me, __ATOMIC_RELAXED);
        bkl_depth = depth;
    }
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

static inline uint32_t lapic_read(uint32_t reg) {
    return *(volatile uint32_t *)(lapic_mmio + reg);
}

static inline void lapic_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t *)(lapic_mmio + reg) = val;
    (void)*(volatile uint32_t *)(lapic_mmio + LAPIC_ID);
}

void lapic_eoi(void) {
    if (lapic_mmio) *(volatile uint32_t *)(lapic_mmio + LAPIC_EOI) = 0;
}

static void lapic_enable_msr(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1Bu));
    lo |= (1u << 11);           /* IA32_APIC_BASE Global Enable */
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0x1Bu));
}

static void lapic_wait_icr(void) {
    for (int i = 0; i < 100000; i++) {
        if (!(lapic_read(LAPIC_ICR_LO) & (1u << 12))) return;
        __asm__ volatile("pause");
    }
}

void smp_send_resched_all(void) {
    if (!lapic_mmio || online_count <= 1) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    lapic_wait_icr();
    lapic_write(LAPIC_ICR_HI, 0);
    /* Shorthand = 3 (All Excluding Self), Fixed vector VEC_IPI_RESCHED */
    lapic_write(LAPIC_ICR_LO, (3u << 18) | VEC_IPI_RESCHED);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void smp_tlb_shootdown(void) {
    if (!lapic_mmio || online_count <= 1) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    lapic_wait_icr();
    lapic_write(LAPIC_ICR_HI, 0);
    lapic_write(LAPIC_ICR_LO, (3u << 18) | VEC_IPI_TLB);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void smp_early_init(void) {
    for (int i = 0; i < MAX_CPUS; i++) {
        cpus[i].id = i;
        cpus[i].slice_left = 5;
    }
    cpus[0].online = true;
}

uint32_t smp_online_cpus(void) {
    return __atomic_load_n(&online_count, __ATOMIC_RELAXED);
}

static void ap_main(int cpu_id) {
    cpu_init_ap();
    gdt_init_ap(cpu_id);
    cpu_setup_ap_syscalls(cpu_id);
    idt_load();

    lapic_enable_msr();
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_DFR, 0xFFFFFFFFu);
    lapic_write(LAPIC_SVR, 0x100u | VEC_LAPIC_SPUR);
    lapic_write(LAPIC_LVT_LINT0, 0x10000u);     /* AP'lerde 8259 ExtINT maskeli */
    lapic_write(LAPIC_LVT_LINT1, 0x10000u);
    lapic_write(LAPIC_LVT_ERR, 0x10000u);
    lapic_write(LAPIC_ESR, 0);
    lapic_write(LAPIC_ESR, 0);

    if (lapic_ticks_per_irq > 0) {
        lapic_write(LAPIC_TDCR, 0x03);          /* /16 bolucu */
        lapic_write(LAPIC_LVT_TIMER, 0x20000u | VEC_LAPIC_TIMER);   /* periyodik */
        lapic_write(LAPIC_TICR, lapic_ticks_per_irq);
    }

    cpus[cpu_id].online = true;
    __atomic_fetch_add(&online_count, 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n((volatile uint32_t *)0x8F20, 1u, __ATOMIC_SEQ_CST);

    for (;;) {
        if (this_cpu()->need_resched) schedule();
        __asm__ volatile("sti; hlt");
    }
}

static void delay_ticks(uint64_t dt) {
    uint64_t t0 = pit_ticks();
    while (pit_ticks() - t0 < dt) __asm__ volatile("pause");
}

void smp_init(void) {
    if (!(cpu_get_info()->feat_edx & (1u << 9))) return;

    uint64_t phys = acpi_lapic_addr();
    if (!phys) {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1Bu));
        phys = (((uint64_t)hi << 32) | lo) & 0xFFFFF000ULL;
    }
    if (!phys || phys >= 0x100000000ULL) return;

    vmm_set_uc(phys, 0x200000);
    lapic_mmio = (volatile uint8_t *)phys;

    lapic_enable_msr();
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_DFR, 0xFFFFFFFFu);
    lapic_write(LAPIC_SVR, 0x100u | VEC_LAPIC_SPUR);
    /* BSP'de LINT0 (8259 Virtual Wire ExtINT) acik kalir */
    lapic_write(LAPIC_LVT_TIMER, 0x10000u);

    uint8_t bsp_apic = (uint8_t)(lapic_read(LAPIC_ID) >> 24);
    cpus[0].lapic_id = bsp_apic;

    /* Yerel APIC zamanlayicisini PIT uzerinden 20 ms'de kalibre et (250 Hz hedef) */
    if (pit_hz() > 0) {
        lapic_write(LAPIC_TDCR, 0x03);
        lapic_write(LAPIC_LVT_TIMER, 0x10000u);
        uint64_t t0 = pit_ticks();
        while (pit_ticks() == t0) __asm__ volatile("pause");
        t0 = pit_ticks();
        lapic_write(LAPIC_TICR, 0xFFFFFFFFu);
        uint64_t cal_ticks = 5;                 /* 5 tick @ 250 Hz = 20 ms */
        while (pit_ticks() - t0 < cal_ticks) __asm__ volatile("pause");
        uint32_t elapsed = 0xFFFFFFFFu - lapic_read(LAPIC_TCCR);
        lapic_write(LAPIC_TICR, 0);
        lapic_ticks_per_irq = elapsed / (uint32_t)cal_ticks;
        if (lapic_ticks_per_irq < 1000) lapic_ticks_per_irq = 100000;
    }

    uint8_t ids[32];
    int n_ids = acpi_lapic_ids(ids, 32);
    if (n_ids <= 1) return;

    /* 0x8000 adresine AP baslatma trambolinini kopyala */
    size_t tsz = (size_t)(ap_trampoline_end - ap_trampoline_start);
    if (tsz > 0xE00) return;
    memcpy((void *)0x8000, ap_trampoline_start, tsz);

    *(volatile uint64_t *)0x8F00 = vmm_kernel_cr3();
    *(volatile uint64_t *)0x8F10 = (uint64_t)ap_main;
    *(volatile uint32_t *)0x8F1C = cpu_has_nx() ? (1u << 11) : 0u;

    int next_cpu = 1;
    for (int i = 0; i < n_ids && next_cpu < MAX_CPUS; i++) {
        if (ids[i] == bsp_apic) continue;

        uint64_t idle_sp = sched_init_ap(next_cpu);
        if (!idle_sp) break;

        cpus[next_cpu].lapic_id = ids[i];
        *(volatile uint64_t *)0x8F08 = idle_sp;
        *(volatile uint32_t *)0x8F18 = (uint32_t)next_cpu;
        __atomic_store_n((volatile uint32_t *)0x8F20, 0u, __ATOMIC_SEQ_CST);

        /* INIT IPI (Assert + Deassert) */
        lapic_write(LAPIC_ESR, 0);
        lapic_write(LAPIC_ICR_HI, (uint32_t)ids[i] << 24);
        lapic_write(LAPIC_ICR_LO, 0x0000C500u);
        lapic_wait_icr();
        lapic_write(LAPIC_ICR_HI, (uint32_t)ids[i] << 24);
        lapic_write(LAPIC_ICR_LO, 0x00008500u);
        lapic_wait_icr();

        delay_ticks(3);                         /* ~12 ms INIT beklemesi */

        /* SIPI #1 -> 0x8000 (vector 0x08) */
        for (int attempt = 0; attempt < 2; attempt++) {
            lapic_write(LAPIC_ESR, 0);
            lapic_write(LAPIC_ICR_HI, (uint32_t)ids[i] << 24);
            lapic_write(LAPIC_ICR_LO, 0x00004608u);
            lapic_wait_icr();

            uint64_t wait_t = attempt == 0 ? 2 : 12;
            uint64_t start = pit_ticks();
            while (pit_ticks() - start < wait_t) {
                if (__atomic_load_n((volatile uint32_t *)0x8F20, __ATOMIC_SEQ_CST))
                    break;
                __asm__ volatile("pause");
            }
            if (__atomic_load_n((volatile uint32_t *)0x8F20, __ATOMIC_SEQ_CST))
                break;
        }

        if (__atomic_load_n((volatile uint32_t *)0x8F20, __ATOMIC_SEQ_CST))
            next_cpu++;
    }
}

void smp_handle_ipi(struct regs *r) {
    if (r->int_no == VEC_LAPIC_SPUR) return;
    lapic_eoi();
    if (r->int_no == VEC_LAPIC_TIMER) {
        struct cpu_local *cpu = this_cpu();
        cpu->total_ticks++;
        if (cpu->cur) __atomic_fetch_add(&cpu->cur->ticks, 1, __ATOMIC_RELAXED);
        if (--cpu->slice_left <= 0) cpu->need_resched = true;
        sched_irq_exit(r);
    } else if (r->int_no == VEC_IPI_RESCHED) {
        this_cpu()->need_resched = true;
        sched_irq_exit(r);
    } else if (r->int_no == VEC_IPI_TLB) {
        uint64_t cr3;
        __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) :: "memory");
    }
}
