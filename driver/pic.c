/* 8259 PIC: donanim kesmelerini (IRQ 0-15) IDT vektor 32-47'ye tasir.
 * (Ileride APIC/IOAPIC'e gecilecek - cok cekirdek destegi icin) */
#include "drivers.h"
#include "io.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

void pic_init(void) {
    outb(PIC1_CMD, 0x11);  io_wait();   /* ICW1: init + ICW4 */
    outb(PIC2_CMD, 0x11);  io_wait();
    outb(PIC1_DATA, 0x20); io_wait();   /* ICW2: master -> 32 */
    outb(PIC2_DATA, 0x28); io_wait();   /*       slave  -> 40 */
    outb(PIC1_DATA, 0x04); io_wait();   /* ICW3: slave IRQ2'de */
    outb(PIC2_DATA, 0x02); io_wait();
    outb(PIC1_DATA, 0x01); io_wait();   /* ICW4: 8086 modu */
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFF);              /* simdilik hepsi maskeli */
    outb(PIC2_DATA, 0xFF);
}

void pic_eoi(uint8_t irq) {
    if (irq >= 8) outb(PIC2_CMD, 0x20);
    outb(PIC1_CMD, 0x20);
}

void pic_mask(uint8_t irq) {
    uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
    outb(port, inb(port) | (1 << (irq & 7)));
}

void pic_unmask(uint8_t irq) {
    uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
    outb(port, inb(port) & ~(1 << (irq & 7)));
    if (irq >= 8) pic_unmask(2);        /* kaskad hatti */
}

/* IRQ7/IRQ15 sahte (spurious) olabilir: ISR bitine bak */
bool pic_is_spurious(uint8_t irq) {
    if (irq == 7) {
        outb(PIC1_CMD, 0x0B);
        return !(inb(PIC1_CMD) & 0x80);
    }
    if (irq == 15) {
        outb(PIC2_CMD, 0x0B);
        if (!(inb(PIC2_CMD) & 0x80)) { outb(PIC1_CMD, 0x20); return true; }
    }
    return false;
}
