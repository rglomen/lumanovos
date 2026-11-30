/* PS/2 fare (IRQ12). IntelliMouse kipi acilabilirse 4 baytlik paket (tekerlek),
 * yoksa klasik 3 baytlik paket. Olaylar pencere yoneticisine gider. */
#include "drivers.h"
#include "arch.h"
#include "io.h"
#include "wm.h"

static uint8_t pkt[4];
static int idx, pkt_len = 3;

static void wait_in(void)  { for (int i = 0; i < 100000 && (inb(0x64) & 2); i++) {} }
static void wait_out(void) { for (int i = 0; i < 100000 && !(inb(0x64) & 1); i++) {} }

static uint8_t mouse_cmd(uint8_t v) {
    wait_in(); outb(0x64, 0xD4);
    wait_in(); outb(0x60, v);
    wait_out();
    return inb(0x60);                   /* ACK (0xFA) */
}

/* fare baytini isle (ps2_drain cagirir) */
void mouse_byte(uint8_t b) {
    /* paket basi: bit 3 hep 1, tasma bitleri 0 olmali (gec gelen ACK 0xFA'yi atlar) */
    if (idx == 0 && (!(b & 0x08) || (b & 0xC0))) return;
    pkt[idx++] = b;
    if (idx < pkt_len) return;
    idx = 0;
    int dx = (int)pkt[1] - ((pkt[0] << 4) & 0x100);
    int dy = (int)pkt[2] - ((pkt[0] << 3) & 0x100);
    int dz = 0;
    if (pkt_len == 4) {
        dz = pkt[3] & 0x0F;
        if (dz & 0x08) dz -= 16;        /* 4 bit isaretli */
    }
    wm_mouse_event(dx, -dy, pkt[0] & 7, dz);
}

static void mouse_irq(struct regs *r) {
    (void)r;
    ps2_drain();
}

void mouse_init(void) {
    if (!ps2_present()) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f));
    wait_in(); outb(0x64, 0xA8);            /* yardimci (fare) portunu ac */
    wait_in(); outb(0x64, 0x20);            /* denetleyici yapilandirmasini oku */
    wait_out();
    uint8_t cfg = (inb(0x60) | 0x02) & ~0x20;   /* IRQ12 acik, fare saati acik */
    wait_in(); outb(0x64, 0x60);
    wait_in(); outb(0x60, cfg);
    mouse_cmd(0xF6);                        /* varsayilanlar */

    /* IntelliMouse sihirli dizisi: ornekleme hizi 200, 100, 80 -> kimlik 3 */
    static const uint8_t rates[3] = {200, 100, 80};
    for (int i = 0; i < 3; i++) { mouse_cmd(0xF3); mouse_cmd(rates[i]); }
    mouse_cmd(0xF2);                        /* kimlik al */
    wait_out();
    if (inb(0x60) == 3) pkt_len = 4;

    mouse_cmd(0xF4);                        /* veri gondermeyi baslat */
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);
    irq_register(12, mouse_irq);
    pic_unmask(12);
    if (f & 0x200) __asm__ volatile("sti");
}
