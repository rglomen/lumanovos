#pragma once
#include <stdint.h>
#include <stdbool.h>

/* ---- VGA metin modu (80x25) ---- */
enum vga_color {
    VGA_BLACK = 0, VGA_BLUE, VGA_GREEN, VGA_CYAN, VGA_RED, VGA_MAGENTA, VGA_BROWN,
    VGA_LIGHT_GREY, VGA_DARK_GREY, VGA_LIGHT_BLUE, VGA_LIGHT_GREEN, VGA_LIGHT_CYAN,
    VGA_LIGHT_RED, VGA_LIGHT_MAGENTA, VGA_YELLOW, VGA_WHITE,
};
void vga_init(void);
void vga_clear(void);
void vga_putc(char c);
void vga_set_color(enum vga_color fg, enum vga_color bg);
bool vga_is_graphic(void);            /* acilis kayitlari framebuffer'a mi ciziliyor */
void vga_release(void);               /* masaustu ekrani devraldi: cizmeyi birak */
void vga_reclaim(uint8_t *addr, int w, int h, int pitch, int bpp);   /* konsolu geri al */

/* ---- Seri port (COM1) ---- */
void serial_init(void);
void serial_enable_irq(void);
void serial_putc(char c);

/* ---- 8259 PIC ---- */
void pic_init(void);
void pic_eoi(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_unmask(uint8_t irq);
bool pic_is_spurious(uint8_t irq);

/* ---- 8253 PIT zamanlayici ---- */
void     pit_init(uint32_t hz);
void     pit_tick_early(void);
uint64_t pit_ticks(void);
uint32_t pit_hz(void);
void     pit_sleep_ms(uint64_t ms);

/* ---- Klavye + ortak giris tamponu ---- */
void keyboard_init(void);
bool ps2_present(void);
void ps2_drain(void);                 /* i8042 tamponunu bosalt (kesme + bekci) */
void mouse_byte(uint8_t b);
void keyboard_set_layout(int us);
void keyboard_set_repeat(int delay_ms, int rate_cps);
void usb_hid_set_repeat(int delay_ms, int rate_cps);
void keyboard_scancode(uint8_t sc);   /* set 1 kodu (USB klavye de kullanir) */
void input_push(char c);
char input_getchar(void);             /* bloklar */
bool input_try_getchar(char *c);      /* bloklamaz */
void *input_chan(void);               /* bekleme kanali */

/* ---- PCI ---- */
struct pci_dev {
    int bus, dev, fn;
    uint16_t vendor, device;
    uint8_t cls, sub, prog_if;
};
uint32_t pci_read(int bus, int dev, int fn, int off);
void     pci_write(int bus, int dev, int fn, int off, uint32_t v);
bool     pci_find(int vendor, int device, int cls, int sub, int n, struct pci_dev *out);
int      pci_count(void);
const struct pci_dev *pci_get(int idx);
uint32_t pci_bar(struct pci_dev *d, int i);
void     pci_enable_bus_master(struct pci_dev *d);

/* ---- Grafik: VESA (BIOS, stage2 ayarlar) ya da Bochs/QEMU BGA ---- */
struct framebuffer { uint8_t *addr; int width, height, pitch, bpp; bool ok; const char *driver; };
bool fb_detect(void);
bool fb_set_mode(int w, int h, struct framebuffer *out);
bool fb_can_switch(void);
int  fb_modes(int16_t (*out)[2], int max);
/* 32-bit kaynaktan ekrana kopya (24 bpp ekranlarda donusturur) */
void fb_present(struct framebuffer *fb, const uint32_t *src, int src_pitch, int x, int y, int w, int h);

/* ---- ACPI guc yonetimi, MADT (APIC) ve batarya ---- */
void acpi_init(void);
bool acpi_available(void);
uint32_t acpi_cpu_count(void);
bool acpi_lapic_ok(void);
uint64_t acpi_lapic_addr(void);
int  acpi_lapic_ids(uint8_t *out, int max);
void acpi_battery_info(uint32_t *present, uint32_t *percent, uint32_t *charging);
__attribute__((noreturn)) void acpi_poweroff(void);
__attribute__((noreturn)) void acpi_reboot(void);

/* ---- PS/2 fare ---- */
void mouse_init(void);

/* ---- CMOS gercek zaman saati ---- */
void     rtc_init(void);
uint64_t time_now(void);              /* unix zamani (UTC) */
uint64_t time_boot(void);
void     time_set(uint64_t unix);
int32_t  time_tz(void);               /* yerel saat farki (saniye) */
void     time_set_tz(int32_t s);
