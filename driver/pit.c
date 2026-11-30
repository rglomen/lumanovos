/* 8253/8254 PIT: sabit frekansli zamanlayici kesmesi (IRQ0).
 * Bu "kalp atisi" ileride gorev zamanlayicisini (scheduler) surecek. */
#include "drivers.h"
#include "arch.h"
#include "io.h"
#include "task.h"

#define PIT_BASE_HZ 1193182

static volatile uint64_t ticks;
static uint32_t hz;

void pit_tick_early(void) {
    __atomic_fetch_add(&ticks, 1, __ATOMIC_RELAXED);
}

static void pit_irq(struct regs *r) {
    (void)r;
    if (!(ticks % 5)) ps2_drain();      /* takili kalan klavye/fare baytini topla */
    sched_tick();
}

void pit_init(uint32_t freq) {
    hz = freq;
    uint32_t div = PIT_BASE_HZ / freq;
    outb(0x43, 0x36);                   /* kanal 0, lo/hi, mod 3 */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
    irq_register(0, pit_irq);
    pic_unmask(0);
}

uint64_t pit_ticks(void) { return ticks; }
uint32_t pit_hz(void)    { return hz; }

/* zamanlayici baslamadan once kullanilir (sonrasi icin task_sleep_ms) */
void pit_sleep_ms(uint64_t ms) {
    uint64_t target = ticks + (ms * hz + 999) / 1000;
    while (ticks < target) __asm__ volatile("sti; hlt");
}
