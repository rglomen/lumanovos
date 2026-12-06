/* LumanovOS 2D grafik kutuphanesi - hem kernel (compositor) hem uygulamalar kullanir
 *  - Alt-piksel kenar yumusatmali (anti-aliased) yuvarlak dikdortgen, daire ve Xiaolin Wu dogru cizimi
 *  - 8-bit (256 seviye) alfa yumusatmali orantili TrueType yazi tipi paketi (/etc/sistem.luf)
 *  - 4x supersampled 64x64 RGBA32 masaustu ve uygulama simgeleri (cift dogrusal olceklemeli) */
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct { int x, y, w, h; } rect_t;
typedef struct { uint32_t *px; int w, h, pitch; rect_t clip; } canvas_t;

#define RGB(r, g, b) ((uint32_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
#define FONT_W 8
#define FONT_H 16

enum { ICON_TERMINAL, ICON_FILES, ICON_NOTES, ICON_MONITOR, ICON_CALC, ICON_ABOUT, ICON_SETTINGS, ICON_TRASH, ICON_DISK, ICON_PHOTOS, ICON_VIDEO, ICON_BROWSER, ICON_FIREFOX = 14, ICON_APPS = 15 };

rect_t rect_make(int x, int y, int w, int h);
rect_t rect_intersect(rect_t a, rect_t b);
rect_t rect_union(rect_t a, rect_t b);
bool   rect_empty(rect_t r);
bool   rect_contains(rect_t r, int x, int y);

void     gfx_canvas(canvas_t *c, uint32_t *px, int w, int h, int pitch);
void     gfx_clip(canvas_t *c, rect_t r);
void     gfx_unclip(canvas_t *c);
uint32_t gfx_mix(uint32_t under, uint32_t over, int alpha);   /* alpha 0..255 */
void     gfx_fill(canvas_t *c, int x, int y, int w, int h, uint32_t col);
void     gfx_blend(canvas_t *c, int x, int y, int w, int h, uint32_t col, int alpha);
void     gfx_round(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col);
void     gfx_round_blend(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col, int alpha);
void     gfx_round_gradient(canvas_t *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bot);
void     gfx_frame(canvas_t *c, int x, int y, int w, int h, uint32_t col);
void     gfx_vgradient(canvas_t *c, int x, int y, int w, int h, uint32_t top, uint32_t bot);
void     gfx_circle(canvas_t *c, int cx, int cy, int r, uint32_t col);
void     gfx_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t col);
void     gfx_blit(canvas_t *c, int x, int y, const uint32_t *src, int w, int h, int pitch);
void     gfx_blit_alpha(canvas_t *c, int x, int y, const uint32_t *src, int w, int h, int pitch); /* premultiplied ARGB */

/* Yazi: 8x16 yedek konsol fontu + 8-bit yumusatmali LUMF vektor yazi tipi paketi */
void     gfx_set_font(const uint8_t *font);
void     gfx_load_pack(const void *luf_data, uint32_t luf_size);
void     gfx_patch_turkish(uint8_t *font);
uint32_t utf8_next(const char **s);
int      utf8_encode(uint32_t cp, char *out);
int      utf8_len(const char *s);
void     gfx_glyph(canvas_t *c, int x, int y, uint32_t cp, uint32_t col);
int      gfx_text(canvas_t *c, int x, int y, const char *s, uint32_t col);
int      gfx_text_bold(canvas_t *c, int x, int y, const char *s, uint32_t col);
int      gfx_text_scaled(canvas_t *c, int x, int y, const char *s, uint32_t col, int scale);
int      gfx_text_width(const char *s);
int      gfx_text_width_bold(const char *s);
int      gfx_text_width_scaled(const char *s, int scale);
/* Web yazi tipleri (tarayici). c = 0 ise yalnizca genislik olcer. */
enum { FONT_WEB, FONT_WEB_BOLD, FONT_WEB_ITALIC, FONT_H3, FONT_H1, FONT_MONO, FONT_SMALL, FONT_BIG, FONT_H2 };
int      gfx_font_text(canvas_t *c, int x, int y, const char *s, uint32_t col, int font);
int      gfx_font_text_n(canvas_t *c, int x, int y, const char *s, int n, uint32_t col, int font);
int      gfx_font_width(const char *s, int font);
int      gfx_font_char_width(uint32_t cp, int font);
int      gfx_font_height(int font);
int      gfx_font_ascent(int font);

/* Duvar kagitlari (0..WALLPAPER_COUNT-1) - her boyutta cizilebilir */
void        gfx_wallpaper(canvas_t *c, int style);
const char *gfx_wallpaper_name(int style);
int         gfx_isin(int deg);      /* sin * 1000 */

/* Simgeler */
void gfx_icon(canvas_t *c, int x, int y, int size, int kind);
void gfx_icon_image(canvas_t *c, int x, int y, int size, const uint32_t *argb, int w, int h);   /* 0xAARRGGBB */
void gfx_icon_folder(canvas_t *c, int x, int y, int size);
void gfx_icon_file(canvas_t *c, int x, int y, int size);
