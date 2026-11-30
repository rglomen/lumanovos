/* COM1 seri port: kernel loglarini terminale gonderir, gelen karakterleri
 * kabuga iletir (QEMU'da -serial stdio ile Mac terminalinden yazabilirsin) */
#include "drivers.h"
#include "arch.h"
#include "io.h"

#define COM1 0x3F8

static bool present;

void serial_init(void) {
    outb(COM1 + 1, 0x00);   /* kesmeler kapali */
    outb(COM1 + 3, 0x80);   /* DLAB ac */
    outb(COM1 + 0, 0x03);   /* 38400 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);   /* 8N1 */
    outb(COM1 + 2, 0xC7);   /* FIFO */
    outb(COM1 + 4, 0x1E);   /* loopback testi */
    outb(COM1 + 0, 0xAE);
    if (inb(COM1 + 0) != 0xAE) { present = false; return; }
    outb(COM1 + 4, 0x0B);   /* normal mod, OUT2 (IRQ icin) */
    present = true;
}

void serial_putc(char c) {
    if (!present) return;
    while (!(inb(COM1 + 5) & 0x20)) {}
    outb(COM1, (uint8_t)c);
}

static void serial_irq(struct regs *r) {
    (void)r;
    while (inb(COM1 + 5) & 1) {
        char c = (char)inb(COM1);
        if (c == '\r') c = '\n';
        if (c == 0x7F) c = '\b';
        input_push(c);
    }
}

void serial_enable_irq(void) {
    if (!present) return;
    irq_register(4, serial_irq);
    outb(COM1 + 1, 0x01);   /* "veri geldi" kesmesi */
    pic_unmask(4);
}
