/* Metin konsolu.
 *  - VGA metin modu: 0xB8000, 80x25, her hucre = karakter + renk
 *  - Grafik mod (stage2 VESA modunu actiysa): ayni hucreler BIOS fontuyla
 *    dogrudan framebuffer'a cizilir; masaustu acilinca ekran birakilir. */
#include "boot.h"
#include "drivers.h"
#include "io.h"
#include <stddef.h>

#define VGA_W 80
#define VGA_H 25
#define FB_COLS_MAX 160
#define FB_ROWS_MAX 64

static volatile uint16_t *const vga = (volatile uint16_t *)0xB8000;
static int row, col;
static uint8_t color = (VGA_BLACK << 4) | VGA_LIGHT_GREY;

/* grafik konsol */
static bool fbcon, released;
static uint8_t *fbmem;
static int fpitch, fbpp, cols = VGA_W, rows = VGA_H;
static const uint8_t *font;
static uint16_t cells[FB_ROWS_MAX][FB_COLS_MAX];

static const uint32_t palette[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xC8C8C8,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static inline uint16_t cell(char c) { return (uint16_t)(uint8_t)c | ((uint16_t)color << 8); }

static void fb_px(int x, int y, uint32_t c) {
    uint8_t *p = fbmem + (size_t)y * fpitch + (size_t)x * (fbpp / 8);
    if (fbpp == 32) *(volatile uint32_t *)p = c;
    else { p[0] = (uint8_t)c; p[1] = (uint8_t)(c >> 8); p[2] = (uint8_t)(c >> 16); }
}

static void draw_cell(int r, int c) {
    if (released) return;
    uint16_t v = cells[r][c];
    const uint8_t *g = font + (v & 0xFF) * 16;
    uint32_t fg = palette[(v >> 8) & 15], bg = palette[(v >> 12) & 15];
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 8; x++)
            fb_px(c * 8 + x, r * 16 + y, (g[y] & (0x80 >> x)) ? fg : bg);
}

static void put_cell(int r, int c, uint16_t v) {
    if (fbcon) { cells[r][c] = v; draw_cell(r, c); }
    else vga[r * VGA_W + c] = v;
}

static void update_cursor(void) {
    if (fbcon) return;
    uint16_t pos = (uint16_t)(row * VGA_W + col);
    outb(0x3D4, 0x0F); outb(0x3D5, pos & 0xFF);
    outb(0x3D4, 0x0E); outb(0x3D5, (pos >> 8) & 0xFF);
}

static void scroll(void) {
    if (fbcon) {
        for (int r = 0; r < rows - 1; r++)
            for (int c = 0; c < cols; c++)
                if (cells[r][c] != cells[r + 1][c]) { cells[r][c] = cells[r + 1][c]; draw_cell(r, c); }
        for (int c = 0; c < cols; c++) put_cell(rows - 1, c, cell(' '));
    } else {
        for (int i = 0; i < (VGA_H - 1) * VGA_W; i++) vga[i] = vga[i + VGA_W];
        for (int i = (VGA_H - 1) * VGA_W; i < VGA_H * VGA_W; i++) vga[i] = cell(' ');
    }
    row = rows - 1;
}

void vga_set_color(enum vga_color fg, enum vga_color bg) {
    color = (uint8_t)((bg << 4) | (fg & 0x0F));
}

void vga_clear(void) {
    if (fbcon && !released) {
        for (int y = 0; y < rows * 16; y++)
            for (int x = 0; x < cols * 8; x++) fb_px(x, y, 0);
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++) cells[r][c] = cell(' ');
    } else if (!fbcon) {
        for (int i = 0; i < VGA_W * VGA_H; i++) vga[i] = cell(' ');
    }
    row = col = 0;
    update_cursor();
}

void vga_init(void) {
    struct boot_info *bi = g_boot_info;
    if (bi && bi->fb_addr && bi->font_addr && (bi->fb_bpp == 32 || bi->fb_bpp == 24)) {
        fbcon = true;
        fbmem = (uint8_t *)bi->fb_addr;
        fpitch = (int)bi->fb_pitch;
        fbpp = (int)bi->fb_bpp;
        font = (const uint8_t *)bi->font_addr;
        cols = (int)bi->fb_width / 8;
        rows = (int)bi->fb_height / 16;
        if (cols > FB_COLS_MAX) cols = FB_COLS_MAX;
        if (rows > FB_ROWS_MAX) rows = FB_ROWS_MAX;
    } else {
        /* imleci goster (satir 13-14 arasi alt cizgi) */
        outb(0x3D4, 0x0A); outb(0x3D5, (inb(0x3D5) & 0xC0) | 13);
        outb(0x3D4, 0x0B); outb(0x3D5, (inb(0x3D5) & 0xE0) | 14);
    }
    vga_clear();
}

bool vga_is_graphic(void) { return fbcon; }
void vga_release(void) { released = true; }

/* pencere sunucusu kapandi: ekran (belki yeni cozunurlukte) konsola doner */
void vga_reclaim(uint8_t *addr, int w, int h, int pitch, int bpp) {
    if (!addr) return;
    fbcon = true;
    fbmem = addr;
    fpitch = pitch;
    fbpp = bpp;
    if (!font) font = (const uint8_t *)g_boot_info->font_addr;
    cols = w / 8 > FB_COLS_MAX ? FB_COLS_MAX : w / 8;
    rows = h / 16 > FB_ROWS_MAX ? FB_ROWS_MAX : h / 16;
    released = false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) fb_px(x, y, 0);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) cells[r][c] = cell(' ');
    row = col = 0;
}

void vga_putc(char c) {
    if (fbcon && released) return;
    switch (c) {
    case '\n': col = 0; row++; break;
    case '\r': col = 0; break;
    case '\t': col = (col + 8) & ~7; break;
    case '\b':
        if (col > 0) { col--; put_cell(row, col, cell(' ')); }
        break;
    default:
        put_cell(row, col, cell(c));
        col++;
    }
    if (col >= cols) { col = 0; row++; }
    if (row >= rows) scroll();
    update_cursor();
}
