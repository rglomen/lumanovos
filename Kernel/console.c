/* Konsol: her ciktiyi hem ekrana (VGA) hem seri porta yazar */
#include "lib.h"
#include "drivers.h"

void kputc(char c) {
    vga_putc(c);
    if (c == '\n') serial_putc('\r');
    if (c == '\b') { serial_putc('\b'); serial_putc(' '); }
    serial_putc(c);
}

/* Kullanici yazilari: ESC[...harf dizileri VGA'da gizlenir, ESC[2J ekrani temizler */
void console_write(const char *s, size_t len) {
    static int esc;
    static char seq[16];
    static size_t sl;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        serial_putc(c == '\n' ? '\r' : c);
        if (c == '\n') serial_putc('\n');
        if (esc) {
            if (sl < sizeof seq - 1) seq[sl++] = c;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                seq[sl] = 0;
                if (!strcmp(seq, "[2J")) vga_clear();
                esc = 0;
            }
            continue;
        }
        if (c == 27) { esc = 1; sl = 0; continue; }
        if (c == '\b') serial_putc(' '), serial_putc('\b');
        vga_putc(c);
    }
}

void kputs(const char *s) {
    while (*s) kputc(*s++);
}

static void console_out(char c, void *ctx) { (void)ctx; kputc(c); }

void kvprintf(const char *fmt, va_list ap) {
    kvformat(console_out, 0, fmt, ap);
}

void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    kvformat(console_out, 0, fmt, ap);
    va_end(ap);
}

__attribute__((noreturn)) void panic(const char *fmt, ...) {
    __asm__ volatile("cli");
    vga_set_color(VGA_WHITE, VGA_RED);
    kputs("\n*** KERNEL PANIC *** ");
    va_list ap;
    va_start(ap, fmt);
    kvformat(console_out, 0, fmt, ap);
    va_end(ap);
    kputs("\nSistem durduruldu.\n");
    for (;;) __asm__ volatile("cli; hlt");
}
