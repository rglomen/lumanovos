/* LumanovOS 2D Vektor & Tipografi Kutuphanesi
 *  - Tamamen tamsayi (sabit noktali) aritmetik: hem Kernel (-mgeneral-regs-only)
 *    hem kullanici uygulamalarinda calisir.
 *  - 16x alt-piksel kenar yumusatmali yuvarlak dikdortgenler, daireler ve Xiaolin Wu dogrulari
 *  - LUMF v1 8-bit alfa yumusatmali orantili yazi tipleri + 64x64 RGBA32 yuksek cozunurluklu simgeler */
#include "gfx.h"
#include <stddef.h>

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int   memcmp(const void *a, const void *b, size_t n);

static const uint8_t *font;

/* ---- LUMF v1 Yuksek Cozunurluklu Yazi Tipi ve Simge Paketi ---- */
struct luf_hdr {
    char     magic[4];
    uint16_t ver, nstrikes, nicons, icon_dim;
    uint32_t strikes_off, icons_off;
} __attribute__((packed));

struct luf_strike_hdr {
    uint16_t px_size, line_h, ascent, nglyphs;
    uint32_t glyphs_off, bitmap_off;
} __attribute__((packed));

struct luf_glyph {
    uint32_t cp;
    int8_t   xoff, yoff;
    uint8_t  w, h;
    int16_t  adv;
    uint16_t pad;
    uint32_t doff;
} __attribute__((packed));

static const uint8_t *luf_base;
static uint32_t luf_len;
static const struct luf_strike_hdr *luf_strikes;
static int luf_nstrikes;
static const uint32_t *luf_icons;
static int luf_nicons, luf_icon_dim;

/* ------------------------------------------------------------ dikdortgenler */
rect_t rect_make(int x, int y, int w, int h) { rect_t r = {x, y, w, h}; return r; }
bool rect_empty(rect_t r) { return r.w <= 0 || r.h <= 0; }
bool rect_contains(rect_t r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

rect_t rect_intersect(rect_t a, rect_t b) {
    int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
    int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

rect_t rect_union(rect_t a, rect_t b) {
    if (rect_empty(a)) return b;
    if (rect_empty(b)) return a;
    int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
    int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

/* ------------------------------------------------------------ tuval */
void gfx_canvas(canvas_t *c, uint32_t *px, int w, int h, int pitch) {
    c->px = px; c->w = w; c->h = h; c->pitch = pitch;
    c->clip = rect_make(0, 0, w, h);
}

void gfx_clip(canvas_t *c, rect_t r) { c->clip = rect_intersect(r, rect_make(0, 0, c->w, c->h)); }
void gfx_unclip(canvas_t *c) { c->clip = rect_make(0, 0, c->w, c->h); }

uint32_t gfx_mix(uint32_t a, uint32_t b, int alpha) {
    if (alpha <= 0) return a;
    if (alpha >= 255) return b;
    uint32_t ia = 255 - (uint32_t)alpha;
    uint32_t rb = ((a & 0xFF00FFu) * ia + (b & 0xFF00FFu) * (uint32_t)alpha) >> 8;
    uint32_t g  = ((a & 0x00FF00u) * ia + (b & 0x00FF00u) * (uint32_t)alpha) >> 8;
    return (rb & 0xFF00FFu) | (g & 0x00FF00u);
}

static inline void blend_px(canvas_t *c, int x, int y, uint32_t col, int alpha) {
    if (alpha <= 0 || !rect_contains(c->clip, x, y)) return;
    uint32_t *p = c->px + (int64_t)y * c->pitch + x;
    *p = alpha >= 255 ? col : gfx_mix(*p, col, alpha);
}

static inline void hfill(uint32_t *p, int n, uint32_t col) {
    uint64_t cnt = (uint64_t)n;
    __asm__ volatile("rep stosl" : "+D"(p), "+c"(cnt) : "a"(col) : "memory");
}

/* yatay cizgi parcasi, kirpilmis */
static void span(canvas_t *c, int x0, int x1, int y, uint32_t col, int alpha) {
    if (alpha <= 0 || y < c->clip.y || y >= c->clip.y + c->clip.h) return;
    if (x0 < c->clip.x) x0 = c->clip.x;
    if (x1 > c->clip.x + c->clip.w) x1 = c->clip.x + c->clip.w;
    if (x1 <= x0) return;
    uint32_t *p = c->px + (int64_t)y * c->pitch + x0;
    if (alpha >= 255) { hfill(p, x1 - x0, col); return; }
    for (int x = x0; x < x1; x++, p++) *p = gfx_mix(*p, col, alpha);
}

void gfx_fill(canvas_t *c, int x, int y, int w, int h, uint32_t col) {
    rect_t r = rect_intersect(rect_make(x, y, w, h), c->clip);
    if (rect_empty(r)) return;
    for (int yy = r.y; yy < r.y + r.h; yy++) hfill(c->px + (int64_t)yy * c->pitch + r.x, r.w, col);
}

void gfx_blend(canvas_t *c, int x, int y, int w, int h, uint32_t col, int alpha) {
    rect_t r = rect_intersect(rect_make(x, y, w, h), c->clip);
    for (int yy = r.y; yy < r.y + r.h; yy++) span(c, r.x, r.x + r.w, yy, col, alpha);
}

static uint32_t isqrt32(uint32_t v) {
    if (!v) return 0;
    uint32_t r = 0, b = 1u << 30;
    while (b > v) b >>= 2;
    while (b) {
        if (v >= r + b) { v -= r + b; r = (r >> 1) + b; }
        else r >>= 1;
        b >>= 2;
    }
    return r;
}

/* 16x alt-piksel hassasiyetinde kenar yumusatmali yuvarlak dikdortgen */
static void round_impl(canvas_t *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bot,
                       int alpha, bool grad) {
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    int y0 = y > c->clip.y ? y : c->clip.y;
    int y1 = y + h < c->clip.y + c->clip.h ? y + h : c->clip.y + c->clip.h;
    int r16 = r * 16;
    uint32_t r16_sq = (uint32_t)(r16 * r16);

    for (int yy = y0; yy < y1; yy++) {
        int row = yy - y;
        uint32_t col = grad ? gfx_mix(top, bot, h > 1 ? row * 255 / (h - 1) : 0) : top;
        if (r <= 1 || (row >= r && row < h - r)) {
            span(c, x, x + w, yy, col, alpha);
            continue;
        }
        /* Satir merkezinin kose merkezine dikey uzakligi (1/16 piksel biriminde) */
        int dy16 = row < r ? (r16 - (row * 16 + 8)) : ((row - (h - r)) * 16 + 8);
        uint32_t dy2 = (uint32_t)(dy16 * dy16);
        int dx16 = dy2 < r16_sq ? (int)isqrt32(r16_sq - dy2) : 0;
        int inset16 = r16 - dx16;                   /* 0 .. r*16 */
        int in_px = inset16 >> 4;
        int frac = inset16 & 15;                    /* 0 = tam dolu, 15 = neredeyse disarida */

        int solid_l = x + in_px + (frac ? 1 : 0);
        int solid_r = x + w - in_px - (frac ? 1 : 0);
        if (solid_r > solid_l) span(c, solid_l, solid_r, yy, col, alpha);
        if (frac) {
            int edge_a = alpha * (16 - frac) / 16;
            int lx = x + in_px, rx = x + w - 1 - in_px;
            blend_px(c, lx, yy, col, edge_a);
            if (rx != lx) blend_px(c, rx, yy, col, edge_a);
        }
    }
}

void gfx_round(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col) {
    round_impl(c, x, y, w, h, r, col, col, 255, false);
}
void gfx_round_blend(canvas_t *c, int x, int y, int w, int h, int r, uint32_t col, int alpha) {
    round_impl(c, x, y, w, h, r, col, col, alpha, false);
}
void gfx_round_gradient(canvas_t *c, int x, int y, int w, int h, int r, uint32_t top, uint32_t bot) {
    round_impl(c, x, y, w, h, r, top, bot, 255, true);
}

void gfx_vgradient(canvas_t *c, int x, int y, int w, int h, uint32_t top, uint32_t bot) {
    round_impl(c, x, y, w, h, 0, top, bot, 255, true);
}

void gfx_frame(canvas_t *c, int x, int y, int w, int h, uint32_t col) {
    gfx_fill(c, x, y, w, 1, col);
    gfx_fill(c, x, y + h - 1, w, 1, col);
    gfx_fill(c, x, y, 1, h, col);
    gfx_fill(c, x + w - 1, y, 1, h, col);
}

/* 16x alt-piksel kenar yumusatmali daire (ici rep stosl ile hizli, dis cemberi yumusak) */
void gfx_circle(canvas_t *c, int cx, int cy, int r, uint32_t col) {
    if (r <= 0) { blend_px(c, cx, cy, col, 255); return; }
    int r16 = r * 16 + 8;
    int r_in = r > 1 ? (r - 1) * (r - 1) : 0;
    int r_out = (r + 1) * (r + 1);
    for (int dy = -r - 1; dy <= r + 1; dy++) {
        int yy = cy + dy;
        if (yy < c->clip.y || yy >= c->clip.y + c->clip.h) continue;
        int dy2 = dy * dy;
        if (dy2 > r_out) continue;
        int inner_dx = dy2 < r_in ? (int)isqrt32((uint32_t)(r_in - dy2)) : -1;
        int outer_dx = (int)isqrt32((uint32_t)(r_out - dy2));
        if (inner_dx >= 0) span(c, cx - inner_dx, cx + inner_dx + 1, yy, col, 255);
        int start_dx = inner_dx >= 0 ? inner_dx + 1 : 0;
        for (int dx = start_dx; dx <= outer_dx; dx++) {
            uint32_t dist16 = isqrt32((uint32_t)(dx * dx + dy2) * 256u);
            int diff = r16 - (int)dist16;
            if (diff > 0) {
                int a = diff >= 16 ? 255 : diff * 255 / 16;
                blend_px(c, cx - dx, yy, col, a);
                if (dx > 0) blend_px(c, cx + dx, yy, col, a);
            }
        }
    }
}

/* Xiaolin Wu tamsayi kenar yumusatmali dogru cizimi */
void gfx_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t col) {
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if (adx == 0 && ady == 0) { blend_px(c, x0, y0, col, 255); return; }
    if (ady == 0) { span(c, x0 < x1 ? x0 : x1, (x0 < x1 ? x1 : x0) + 1, y0, col, 255); return; }
    if (adx == 0) {
        int ya = y0 < y1 ? y0 : y1, yb = y0 < y1 ? y1 : y0;
        gfx_fill(c, x0, ya, 1, yb - ya + 1, col);
        return;
    }

    bool steep = ady > adx;
    if (steep) {
        int t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
    }
    if (x0 > x1) {
        int t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    dx = x1 - x0;
    dy = y1 - y0;
    int32_t grad = ((int32_t)dy << 16) / dx;
    int32_t intery = (int32_t)y0 << 16;

    for (int x = x0; x <= x1; x++) {
        int ip = (int)(intery >> 16);
        int frac = (int)((intery >> 8) & 0xFF);
        if (steep) {
            blend_px(c, ip, x, col, 255 - frac);
            if (frac) blend_px(c, ip + 1, x, col, frac);
        } else {
            blend_px(c, x, ip, col, 255 - frac);
            if (frac) blend_px(c, x, ip + 1, col, frac);
        }
        intery += grad;
    }
}

void gfx_blit(canvas_t *c, int x, int y, const uint32_t *src, int w, int h, int pitch) {
    rect_t r = rect_intersect(rect_make(x, y, w, h), c->clip);
    if (rect_empty(r)) return;
    for (int yy = r.y; yy < r.y + r.h; yy++)
        memcpy(c->px + (int64_t)yy * c->pitch + r.x, src + (int64_t)(yy - y) * pitch + (r.x - x),
               (size_t)r.w * 4);
}

/* onceden carpilmis (premultiplied) ARGB kaynagi alfa ile karistir */
void gfx_blit_alpha(canvas_t *c, int x, int y, const uint32_t *src, int w, int h, int pitch) {
    rect_t r = rect_intersect(rect_make(x, y, w, h), c->clip);
    if (rect_empty(r)) return;
    for (int yy = r.y; yy < r.y + r.h; yy++) {
        const uint32_t *s = src + (int64_t)(yy - y) * pitch + (r.x - x);
        uint32_t *d = c->px + (int64_t)yy * c->pitch + r.x;
        for (int xx = 0; xx < r.w; xx++) {
            uint32_t sp = s[xx], a = sp >> 24;
            if (a == 255) { d[xx] = sp & 0xFFFFFF; continue; }
            if (a == 0) continue;
            uint32_t dp = d[xx], ia = 255 - a;
            uint32_t rb = ((dp & 0xFF00FF) * ia >> 8) & 0xFF00FF, g = ((dp & 0x00FF00) * ia >> 8) & 0x00FF00;
            uint32_t sr = (sp >> 16) & 0xFF, sg = (sp >> 8) & 0xFF, sb = sp & 0xFF;
            uint32_t nr = sr + ((rb >> 16) & 0xFF), ng = sg + (g >> 8), nb = sb + (rb & 0xFF);
            if (nr > 255) nr = 255;
            if (ng > 255) ng = 255;
            if (nb > 255) nb = 255;
            d[xx] = nr << 16 | ng << 8 | nb;
        }
    }
}

/* ------------------------------------------------------------ yazi ve paket yukleyici */
void gfx_set_font(const uint8_t *f) { font = f; }

void gfx_load_pack(const void *data, uint32_t size) {
    if (!data || size < sizeof(struct luf_hdr)) return;
    const struct luf_hdr *h = (const struct luf_hdr *)data;
    if (memcmp(h->magic, "LUMF", 4) != 0 || h->ver != 1 || h->nstrikes < 1) return;
    if (h->strikes_off + (uint32_t)h->nstrikes * sizeof(struct luf_strike_hdr) > size) return;
    luf_base = (const uint8_t *)data;
    luf_len = size;
    luf_strikes = (const struct luf_strike_hdr *)(luf_base + h->strikes_off);
    luf_nstrikes = h->nstrikes;
    if (h->nicons > 0 && h->icon_dim > 0 &&
        h->icons_off + (uint32_t)h->nicons * h->icon_dim * h->icon_dim * 4u <= size) {
        luf_icons = (const uint32_t *)(luf_base + h->icons_off);
        luf_nicons = h->nicons;
        luf_icon_dim = h->icon_dim;
    }
}

static const struct luf_glyph *luf_find_glyph(const struct luf_strike_hdr *st, uint32_t cp) {
    if (!luf_base || st->glyphs_off + (uint32_t)st->nglyphs * sizeof(struct luf_glyph) > luf_len) return 0;
    const struct luf_glyph *arr = (const struct luf_glyph *)(luf_base + st->glyphs_off);
    int lo = 0, hi = (int)st->nglyphs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t mcp = arr[mid].cp;
        if (mcp == cp) return &arr[mid];
        if (mcp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    if (cp != '?') return luf_find_glyph(st, '?');
    return 0;
}

static void luf_draw_glyph(canvas_t *c, const struct luf_strike_hdr *st, const struct luf_glyph *g,
                           int x, int y, uint32_t col) {
    if (!g || g->w == 0 || g->h == 0) return;
    if (st->bitmap_off + g->doff + (uint32_t)g->w * g->h > luf_len) return;
    int gx = x + g->xoff, gy = y + g->yoff;
    int x0 = gx > c->clip.x ? gx : c->clip.x;
    int y0 = gy > c->clip.y ? gy : c->clip.y;
    int x1 = gx + g->w < c->clip.x + c->clip.w ? gx + g->w : c->clip.x + c->clip.w;
    int y1 = gy + g->h < c->clip.y + c->clip.h ? gy + g->h : c->clip.y + c->clip.h;
    if (x1 <= x0 || y1 <= y0) return;

    const uint8_t *bmp = luf_base + st->bitmap_off + g->doff;
    for (int yy = y0; yy < y1; yy++) {
        const uint8_t *src = bmp + (yy - gy) * g->w + (x0 - gx);
        uint32_t *dst = c->px + (int64_t)yy * c->pitch + x0;
        for (int xx = x0; xx < x1; xx++, src++, dst++) {
            uint8_t a = *src;
            if (a == 255) *dst = col;
            else if (a > 0) *dst = gfx_mix(*dst, col, a);
        }
    }
}

static int strike_for_scale(int sc) {
    if (sc <= 1) return 0;
    if (sc == 2) return luf_nstrikes > 2 ? 2 : 0;
    if (sc <= 4) return luf_nstrikes > 3 ? 3 : (luf_nstrikes > 2 ? 2 : 0);
    return luf_nstrikes > 4 ? 4 : 0;
}

static void copy_glyph(uint8_t *f, int dst, int src, int shift) {
    for (int r = 0; r < 16; r++) {
        int s = r - shift;
        f[dst * 16 + r] = (s >= 0 && s < 16) ? f[src * 16 + s] : 0;
    }
}

/* CP437'de olmayan Turkce harfleri (erken acilis konsolu icin) yama */
void gfx_patch_turkish(uint8_t *f) {
    copy_glyph(f, 1, 'g', 0);
    f[1 * 16 + 1] = 0x44; f[1 * 16 + 2] = 0x38;
    copy_glyph(f, 2, 'G', 1);
    f[2 * 16 + 0] = 0x44; f[2 * 16 + 1] = 0x38;
    copy_glyph(f, 3, 'i', 0);
    for (int r = 0; r < 5; r++) f[3 * 16 + r] = 0;
    copy_glyph(f, 4, 'I', 1);
    f[4 * 16 + 0] = 0; f[4 * 16 + 1] = 0x18;
    for (int r = 0; r < 16; r++) f[8 * 16 + r] = (r == 12 || r == 13) ? 0x92 : 0;
    for (int r = 0; r < 16; r++) {
        uint8_t ced_lo = r > 0 ? (uint8_t)(f[0x87 * 16 + r - 1] & ~f['c' * 16 + r - 1]) : 0;
        f[5 * 16 + r] = f['s' * 16 + r] | ced_lo;
        f[6 * 16 + r] = f['S' * 16 + r] | (f[0x80 * 16 + r] & ~f['C' * 16 + r]);
    }
}

uint32_t utf8_next(const char **sp) {
    const unsigned char *s = (const unsigned char *)*sp;
    uint32_t c = *s;
    int n = 0;
    if (c < 0x80) n = 0;
    else if ((c & 0xE0) == 0xC0) { c &= 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; n = 3; }
    else { *sp += 1; return '?'; }
    s++;
    for (int i = 0; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *sp = (const char *)s + i; return '?'; }
        c = (c << 6) | (s[i] & 0x3F);
    }
    *sp = (const char *)s + n;
    return c;
}

int utf8_encode(uint32_t cp, char *o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F)); return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int utf8_len(const char *s) {
    int n = 0;
    while (*s) { utf8_next(&s); n++; }
    return n;
}

static int glyph_index(uint32_t cp) {
    if (cp >= 32 && cp < 127) return (int)cp;
    switch (cp) {
    case 0x11F: return 1;  case 0x11E: return 2;  case 0x131: return 3;
    case 0x130: return 4;  case 0x15F: return 5;  case 0x15E: return 6;
    case 0xC7: return 0x80; case 0xFC: return 0x81; case 0xE9: return 0x82;
    case 0xE2: return 0x83; case 0xE4: return 0x84; case 0xE0: return 0x85;
    case 0xE7: return 0x87; case 0xEA: return 0x88; case 0xEE: return 0x8C;
    case 0xC4: return 0x8E; case 0xC9: return 0x90; case 0xF4: return 0x93;
    case 0xF6: return 0x94; case 0xFB: return 0x96; case 0xD6: return 0x99;
    case 0xDC: return 0x9A; case 0xE1: return 0xA0; case 0xED: return 0xA1;
    case 0xF3: return 0xA2; case 0xFA: return 0xA3; case 0xF1: return 0xA4;
    case 0xB0: return 0xF8; case 0xB7: return 0xFA; case 0xF7: return 0xF6;
    case 0xD7: return 'x';  case 0x2022: return 7;  case 0x2212: return '-';
    case 0x2014: return '-'; case 0x2026: return 8; case 0x2190: return 0x1B; case 0x2192: return 0x1A;
    case 0x2191: return 0x18; case 0x2193: return 0x19; case 0x25B6: return 0x10;
    case 0x25C0: return 0x11; case 0x2588: return 0xDB; case 0x2039: return '<';
    case 0x203A: return '>'; case 0xB1: return 0xF1;
    default: return '?';
    }
}

/* Terminal, Not Defteri ve acilis konsolu icin 8x16 monospace hucre cizimi */
void gfx_glyph(canvas_t *c, int x, int y, uint32_t cp, uint32_t col) {
    if (luf_nstrikes >= 6) {
        const struct luf_strike_hdr *st = &luf_strikes[5];
        const struct luf_glyph *g = luf_find_glyph(st, cp);
        if (g) { luf_draw_glyph(c, st, g, x, y, col); return; }
    }
    if (!font) return;
    if (x >= c->clip.x + c->clip.w || y >= c->clip.y + c->clip.h || x + 8 <= c->clip.x || y + 16 <= c->clip.y)
        return;
    const uint8_t *g = font + glyph_index(cp) * 16;
    for (int r = 0; r < 16; r++) {
        int yy = y + r;
        if (yy < c->clip.y || yy >= c->clip.y + c->clip.h || !g[r]) continue;
        uint32_t *row = c->px + (int64_t)yy * c->pitch;
        for (int b = 0; b < 8; b++) {
            int xx = x + b;
            if ((g[r] & (0x80 >> b)) && xx >= c->clip.x && xx < c->clip.x + c->clip.w) row[xx] = col;
        }
    }
}

static int luf_draw_str(canvas_t *c, int strike_idx, int x, int y, const char *s, uint32_t col) {
    const struct luf_strike_hdr *st = &luf_strikes[strike_idx];
    int x0 = x;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const struct luf_glyph *g = luf_find_glyph(st, cp);
        if (g) {
            if (c) luf_draw_glyph(c, st, g, x, y, col);
            x += g->adv;
        } else {
            x += FONT_W;
        }
    }
    return x - x0;
}

/* ---- yazi tipi secimi (tarayici): FONT_* -> paketteki boyut, yoksa en yakin UI yazisi */
static int font_strike(int f) {
    static const int fallback[] = {0, 1, 0, 1, 2, 5, 0, 0};       /* FONT_WEB .. FONT_BIG -> eski paket */
    if (f == 8) return luf_nstrikes > 2 ? 2 : 0;                   /* FONT_H2: UI baslik boyutu */
    int idx = 6 + f;
    if (f < 0 || f > 7) return 0;
    if (luf_nstrikes > idx) return idx;
    int fb = fallback[f];
    return luf_nstrikes > fb ? fb : 0;
}

int gfx_font_text(canvas_t *c, int x, int y, const char *s, uint32_t col, int font) {
    if (!s) return 0;
    if (luf_nstrikes < 1) { int x0 = x; while (*s) { if (c) gfx_glyph(c, x, y, utf8_next(&s), col); else utf8_next(&s); x += FONT_W; } return x - x0; }
    return luf_draw_str(c, font_strike(font), x, y, s, col);
}

int gfx_font_text_n(canvas_t *c, int x, int y, const char *s, int n, uint32_t col, int font) {
    char tmp[512];
    if (n < 0) n = 0;
    if (n > (int)sizeof tmp - 1) n = (int)sizeof tmp - 1;
    memcpy(tmp, s, (size_t)n);
    tmp[n] = 0;
    return gfx_font_text(c, x, y, tmp, col, font);
}

int gfx_font_width(const char *s, int font) { return gfx_font_text(0, 0, 0, s, 0, font); }

int gfx_font_char_width(uint32_t cp, int font) {
    if (luf_nstrikes < 1) return FONT_W;
    const struct luf_strike_hdr *st = &luf_strikes[font_strike(font)];
    const struct luf_glyph *g = luf_find_glyph(st, cp);
    return g ? g->adv : FONT_W;
}

int gfx_font_height(int font) {
    if (luf_nstrikes < 1) return FONT_H;
    return luf_strikes[font_strike(font)].line_h;
}

int gfx_font_ascent(int font) {
    if (luf_nstrikes < 1) return 12;
    return luf_strikes[font_strike(font)].ascent;
}

int gfx_text(canvas_t *c, int x, int y, const char *s, uint32_t col) {
    if (!s) return 0;
    if (luf_nstrikes >= 1) return luf_draw_str(c, 0, x, y, s, col);
    int x0 = x;
    while (*s) { gfx_glyph(c, x, y, utf8_next(&s), col); x += FONT_W; }
    return x - x0;
}

int gfx_text_bold(canvas_t *c, int x, int y, const char *s, uint32_t col) {
    if (!s) return 0;
    if (luf_nstrikes >= 2) return luf_draw_str(c, 1, x, y, s, col);
    gfx_text(c, x + 1, y, s, col);
    return gfx_text(c, x, y, s, col) + 1;
}

int gfx_text_scaled(canvas_t *c, int x, int y, const char *s, uint32_t col, int sc) {
    if (!s) return 0;
    if (sc <= 1) return gfx_text(c, x, y, s, col);
    if (luf_nstrikes >= 3) {
        int si = strike_for_scale(sc);
        int box_h = sc * FONT_H;
        int dy = (box_h - (int)luf_strikes[si].line_h) / 2;
        return luf_draw_str(c, si, x, y + dy, s, col);
    }
    int x0 = x;
    while (*s && font) {
        const uint8_t *g = font + glyph_index(utf8_next(&s)) * 16;
        for (int r = 0; r < 16; r++)
            for (int b = 0; b < 8; b++)
                if (g[r] & (0x80 >> b)) gfx_fill(c, x + b * sc, y + r * sc, sc, sc, col);
        x += FONT_W * sc;
    }
    return x - x0;
}

int gfx_text_width(const char *s) {
    if (!s) return 0;
    if (luf_nstrikes >= 1) return luf_draw_str(0, 0, 0, 0, s, 0);
    return utf8_len(s) * FONT_W;
}

int gfx_text_width_bold(const char *s) {
    if (!s) return 0;
    if (luf_nstrikes >= 2) return luf_draw_str(0, 1, 0, 0, s, 0);
    return utf8_len(s) * FONT_W + 1;
}

int gfx_text_width_scaled(const char *s, int sc) {
    if (!s) return 0;
    if (sc <= 1) return gfx_text_width(s);
    if (luf_nstrikes >= 3) return luf_draw_str(0, strike_for_scale(sc), 0, 0, s, 0);
    return utf8_len(s) * FONT_W * sc;
}

/* ------------------------------------------------------------ duvar kagitlari */
int gfx_isin(int deg) {
    deg %= 360;
    if (deg < 0) deg += 360;
    int s = 1;
    if (deg >= 180) { deg -= 180; s = -1; }
    return s * 4000 * deg * (180 - deg) / (40500 - deg * (180 - deg));
}

const char *gfx_wallpaper_name(int style) {
    static const char *names[] = {"Gün Batımı", "Okyanus", "Orman", "Gece", "Kuzey Işıkları", "Gece Yarısı"};
    return names[(unsigned)style % 6];
}

void gfx_wallpaper(canvas_t *c, int style) {
    static const uint32_t pal[6][3] = {
        {RGB(16, 24, 64), RGB(84, 52, 138), RGB(232, 128, 104)},
        {RGB(4, 30, 66), RGB(0, 96, 140), RGB(40, 190, 180)},
        {RGB(14, 40, 34), RGB(40, 100, 66), RGB(196, 206, 130)},
        {RGB(2, 2, 14), RGB(18, 16, 48), RGB(52, 36, 92)},
        {RGB(6, 18, 38), RGB(14, 118, 108), RGB(98, 56, 168)},
        {RGB(12, 16, 30), RGB(34, 48, 82), RGB(96, 118, 158)},
    };
    static const struct { int base, amp, cyc, phase, alpha; uint32_t col; } waves[6][3] = {
        {{52, 6, 15, 0, 26, RGB(255, 255, 255)}, {64, 4, 21, 120, 34, RGB(255, 200, 220)}, {78, 4, 27, 240, 44, RGB(40, 20, 70)}},
        {{50, 5, 18, 40, 30, RGB(255, 255, 255)}, {62, 4, 24, 200, 40, RGB(150, 230, 255)}, {76, 3, 30, 90, 50, RGB(0, 50, 90)}},
        {{46, 8, 9, 0, 60, RGB(20, 60, 40)}, {60, 7, 13, 150, 80, RGB(16, 48, 30)}, {75, 6, 17, 300, 110, RGB(10, 30, 20)}},
        {{70, 3, 10, 0, 90, RGB(10, 8, 30)}, {78, 4, 14, 100, 120, RGB(6, 4, 20)}, {86, 3, 20, 220, 160, RGB(2, 2, 10)}},
        {{38, 10, 14, 30, 42, RGB(72, 245, 190)}, {56, 8, 19, 170, 48, RGB(120, 190, 255)}, {74, 5, 25, 290, 85, RGB(14, 18, 42)}},
        {{54, 5, 12, 60, 38, RGB(180, 205, 245)}, {68, 4, 18, 190, 55, RGB(28, 38, 66)}, {80, 3, 26, 310, 95, RGB(12, 16, 30)}},
    };
    style = (int)((unsigned)style % 6);
    int w = c->w, h = c->h;
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        uint32_t col = y < h / 2 ? gfx_mix(pal[style][0], pal[style][1], y * 255 / (h / 2 ? h / 2 : 1))
                                 : gfx_mix(pal[style][1], pal[style][2], (y - h / 2) * 255 / (h - h / 2 ? h - h / 2 : 1));
        hfill(c->px + (int64_t)y * c->pitch, w, col);
    }
    if (style == 3 || style == 4) {
        uint32_t seed = style == 3 ? 12345u : 67891u;
        for (int i = 0; i < w * h / 2000; i++) {
            seed = seed * 1103515245u + 12345u;
            int x = (int)((seed >> 8) % (uint32_t)w);
            seed = seed * 1103515245u + 12345u;
            int y = (int)((seed >> 8) % (uint32_t)(h * 2 / 3));
            int b = 130 + (int)((seed >> 4) % 126);
            gfx_fill(c, x, y, w > 400 && b > 242 ? 2 : 1, w > 400 && b > 242 ? 2 : 1, RGB(b, b, b));
        }
        if (style == 3) {
            int r = h / 14;
            gfx_circle(c, w * 4 / 5, h / 5, r + r / 3, RGB(40, 40, 70));
            gfx_circle(c, w * 4 / 5, h / 5, r, RGB(240, 236, 210));
        }
    }
    int wy[3][2560];
    int lim = w < 2560 ? w : 2560;
    int min_y = h;
    for (int k = 0; k < 3; k++) {
        for (int x = 0; x < lim; x++) {
            int v = h * waves[style][k].base / 100 +
                    h * waves[style][k].amp * gfx_isin(x * 360 * waves[style][k].cyc / 10 / w + waves[style][k].phase) / 100000;
            if (v < 0) v = 0;
            if (v > h) v = h;
            wy[k][x] = v;
            if (v < min_y) min_y = v;
        }
    }
    for (int y = min_y; y < h; y++) {
        uint32_t *row = c->px + (int64_t)y * c->pitch;
        for (int x = 0; x < lim; x++) {
            uint32_t p = row[x];
            if (y >= wy[0][x]) p = gfx_mix(p, waves[style][0].col, waves[style][0].alpha);
            if (y >= wy[1][x]) p = gfx_mix(p, waves[style][1].col, waves[style][1].alpha);
            if (y >= wy[2][x]) p = gfx_mix(p, waves[style][2].col, waves[style][2].alpha);
            row[x] = p;
        }
    }
}

/* ------------------------------------------------------------ cift dogrusal RGBA32 simge cizici */
static void blit_argb(canvas_t *c, int dx, int dy, int s, const uint32_t *src, int dim);
static bool blit_rgba_icon(canvas_t *c, int dx, int dy, int s, int idx) {
    if (!luf_icons || idx < 0 || idx >= luf_nicons || s <= 0) return false;
    blit_argb(c, dx, dy, s, luf_icons + (size_t)idx * luf_icon_dim * luf_icon_dim, luf_icon_dim);
    return true;
}

/* kare ARGB resim (kurulu uygulamalarin PNG simgeleri) */
void gfx_icon_image(canvas_t *c, int x, int y, int s, const uint32_t *px, int w, int h) {
    if (px && w > 0 && w == h) blit_argb(c, x, y, s, px, w);
}

static void blit_argb(canvas_t *c, int dx, int dy, int s, const uint32_t *src, int dim) {
    if (s <= 0 || dim <= 0) return;

    rect_t cl = rect_intersect(rect_make(dx, dy, s, s), c->clip);
    if (rect_empty(cl)) return;

    int step = ((dim - 1) << 8) / (s > 1 ? s - 1 : 1);
    for (int yy = cl.y; yy < cl.y + cl.h; yy++) {
        int syf = (yy - dy) * step;
        int sy0 = syf >> 8, fy = syf & 255;
        int sy1 = sy0 + 1 < dim ? sy0 + 1 : sy0;
        const uint32_t *r0 = src + sy0 * dim;
        const uint32_t *r1 = src + sy1 * dim;
        uint32_t *dst = c->px + (int64_t)yy * c->pitch + cl.x;
        int sxf = (cl.x - dx) * step;
        for (int xx = cl.x; xx < cl.x + cl.w; xx++, sxf += step, dst++) {
            int sx0 = sxf >> 8, fx = sxf & 255;
            int sx1 = sx0 + 1 < dim ? sx0 + 1 : sx0;
            uint32_t p00 = r0[sx0], p10 = r0[sx1], p01 = r1[sx0], p11 = r1[sx1];
            int a0 = (int)((p00 >> 24) * (uint32_t)(255 - fx) + (p10 >> 24) * (uint32_t)fx) >> 8;
            int a1 = (int)((p01 >> 24) * (uint32_t)(255 - fx) + (p11 >> 24) * (uint32_t)fx) >> 8;
            int a  = (a0 * (255 - fy) + a1 * fy) >> 8;
            if (a <= 0) continue;
            uint32_t top = fx ? gfx_mix(p00 & 0xFFFFFFu, p10 & 0xFFFFFFu, fx) : (p00 & 0xFFFFFFu);
            uint32_t bot = fx ? gfx_mix(p01 & 0xFFFFFFu, p11 & 0xFFFFFFu, fx) : (p01 & 0xFFFFFFu);
            uint32_t rgb = fy ? gfx_mix(top, bot, fy) : top;
            *dst = a >= 255 ? rgb : gfx_mix(*dst, rgb, a);
        }
    }
}

void gfx_icon_folder(canvas_t *c, int x, int y, int s) {
    if (blit_rgba_icon(c, x, y, s, 12)) return;
    int tab = s * 2 / 5;
    gfx_round(c, x + s / 16, y + s / 6, tab, s / 4, s / 16 + 1, RGB(108, 176, 232));
    gfx_round_gradient(c, x + s / 16, y + s / 4, s - s / 8, s - s / 3, s / 12 + 1,
                       RGB(120, 190, 245), RGB(64, 150, 225));
}

void gfx_icon_file(canvas_t *c, int x, int y, int s) {
    if (blit_rgba_icon(c, x, y, s, 13)) return;
    int w = s * 3 / 4, x0 = x + (s - w) / 2;
    gfx_round(c, x0, y + 2, w, s - 4, 3, RGB(245, 246, 250));
}

void gfx_icon(canvas_t *c, int x, int y, int s, int kind) {
    if (kind >= 0 && (kind < 12 || kind == ICON_FIREFOX) && blit_rgba_icon(c, x, y, s, kind)) return;
    if (kind == ICON_APPS) {                        /* uygulama cekmecesi: 3x3 renkli kareler */
        gfx_round_gradient(c, x, y, s, s, s / 5, RGB(72, 72, 84), RGB(36, 36, 44));
        static const uint32_t col[9] = {RGB(255, 95, 87), RGB(255, 189, 46), RGB(40, 200, 64), RGB(10, 132, 255),
                                        RGB(175, 82, 222), RGB(255, 55, 95), RGB(100, 210, 255), RGB(255, 159, 10),
                                        RGB(48, 209, 88)};
        int pad = s * 2 / 9, cell = (s - 2 * pad) / 3, gap = cell / 5, q = cell - gap;
        for (int i = 0; i < 9; i++)
            gfx_round(c, x + pad + (i % 3) * cell + gap / 2, y + pad + (i / 3) * cell + gap / 2, q, q, q / 4 + 1, col[i]);
        return;
    }
    int r = s / 5;
    gfx_round_gradient(c, x, y, s, s, r, RGB(90, 160, 240), RGB(30, 95, 210));
}
