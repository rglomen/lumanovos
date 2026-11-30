#pragma once
#include <stdint.h>
#include <stdbool.h>

#define MAX_CPUS 16

#define VEC_LAPIC_TIMER   240
#define VEC_IPI_RESCHED   241
#define VEC_IPI_TLB       242
#define VEC_LAPIC_SPUR    255

struct task;
struct regs;

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

static inline void spin_lock(spinlock_t *lk) {
    while (__atomic_exchange_n(&lk->locked, 1u, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lk->locked, __ATOMIC_RELAXED))
            __asm__ volatile("pause");
    }
}

static inline void spin_unlock(spinlock_t *lk) {
    __atomic_store_n(&lk->locked, 0u, __ATOMIC_RELEASE);
}

static inline uint64_t spin_lock_irqsave(spinlock_t *lk) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    spin_lock(lk);
    return f;
}

static inline void spin_unlock_irqrestore(spinlock_t *lk, uint64_t f) {
    spin_unlock(lk);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

/* Her cekirdegin kendi TSS secicisi 0x28 + cpu_id * 16 olarak yuklenir;
 * Ring 0'da `str` komutu 1 saat vurusunda VM-exit olmadan cekirdek kimligini verir. */
static inline int smp_cpu_id(void) {
    uint16_t tr;
    __asm__ volatile("str %0" : "=r"(tr));
    if (tr < 0x28) return 0;
    int id = (int)((tr - 0x28u) >> 4);
    return (id >= 0 && id < MAX_CPUS) ? id : 0;
}

struct cpu_local {
    uint64_t      syscall_user_rsp; /* [gs:0] linux_syscall_entry kullanici RSP */
    uint64_t      syscall_kstack;   /* [gs:8] aktif gorevin kernel yigin tepesi */
    int           id;
    uint8_t       lapic_id;
    volatile bool online;
    volatile bool need_resched;
    int           slice_left;
    struct task  *cur;
    struct task  *prev_task;
    struct task  *idle;
    volatile uint64_t total_ticks;
};

extern struct cpu_local cpus[MAX_CPUS];

static inline struct cpu_local *this_cpu(void) {
    return &cpus[smp_cpu_id()];
}

void     smp_early_init(void);
void     smp_init(void);
uint32_t smp_online_cpus(void);
void     lapic_eoi(void);
void     smp_send_resched_all(void);
void     smp_tlb_shootdown(void);
void     smp_handle_ipi(struct regs *r);

/* Cekirdek ici alt sistem kilidi (kooperatif cok cekirdek senkronizasyonu) */
void kernel_lock(void);
void kernel_unlock(void);
int  kernel_unlock_all(void);
void kernel_relock(int depth);
