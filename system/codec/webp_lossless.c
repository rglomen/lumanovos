/* =============================================================================
 *  WebP kayipsiz (VP8L) cozucu
 *    LSB-once bit okuyucu, kanonik onek (Huffman) kodlari (basit + normal),
 *    renk onbellegi, meta onek kodlari (entropi goruntusu), LZ77 geri basvuru
 *    (120 girdilik uzaklik haritasi), donusumler: kestirim (14 kip), renk,
 *    yesil cikarma, renk dizini (paket genislikli palet).
 *  Ayrica ALPH parcasinin sikistirilmis bicimi (yontem 1) buradan cozulur.
 * ============================================================================= */
#include "codec.h"
#include "lum.h"
#include "gfx.h"

#define MAX_LL_PIX (4096 * 4096)

void codec_matte_get(bool *on, uint32_t *col);

/* ------------------------------------------------------------ bit okuyucu */
struct br { const uint8_t *p; size_t n, pos; uint64_t val; int nb; int eos; };

static void br_init(struct br *b, const uint8_t *p, size_t n) { b->p = p; b->n = n; b->pos = 0; b->val = 0; b->nb = 0; b->eos = 0; }

static inline uint32_t br_read(struct br *b, int bits) {
    if (bits == 0) return 0;
    while (b->nb < bits) {
        uint64_t byte = 0;
        if (b->pos < b->n) byte = b->p[b->pos++];
        else b->eos++;
        b->val |= byte << b->nb;
        b->nb += 8;
    }
    uint32_t r = (uint32_t)(b->val & ((1ull << bits) - 1));
    b->val >>= bits;
    b->nb -= bits;
    return r;
}

static inline int br_bit(struct br *b) { return (int)br_read(b, 1); }

/* ------------------------------------------------------------ onek kodlari */
#define MAXBITS 15
struct huff {
    uint16_t count[MAXBITS + 1];
    uint16_t *sym;
    int single;          /* >=0: tek sembol, 0 bit okunur */
    uint16_t fast[256];  /* 8 bitlik hizli tablo: (uzunluk<<12)|sembol, 0=yavas yol */
};

static int huff_build(struct huff *h, const uint8_t *len, int n) {
    int offs[MAXBITS + 2];
    memset(h->count, 0, sizeof(h->count));
    memset(h->fast, 0, sizeof(h->fast));
    h->single = -1;
    int nz = 0, last = 0;
    for (int i = 0; i < n; i++) { h->count[len[i]]++; if (len[i]) { nz++; last = i; } }
    if (nz == 0) return 0;
    if (nz == 1) { h->single = last; return 1; }
    int left = 1;
    for (int l = 1; l <= MAXBITS; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return 0; }
    if (left != 0) return 0; /* tamamlanmamis kod */
    offs[1] = 0;
    for (int l = 1; l <= MAXBITS; l++) offs[l + 1] = offs[l] + h->count[l];
    for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
    /* hizli tablo: kodlar MSB-once yazilir, bit akisi LSB-once -> ters cevir */
    int code = 0, idx = 0;
    for (int l = 1; l <= 8; l++) {
        for (int k = 0; k < h->count[l]; k++, code++, idx++) {
            int rev = 0;
            for (int b = 0; b < l; b++) if (code >> b & 1) rev |= 1 << (l - 1 - b);
            for (int f = rev; f < 256; f += 1 << l) h->fast[f] = (uint16_t)(l << 12 | h->sym[idx]);
        }
        code <<= 1;
    }
    h->count[0] = 0;
    return 1;
}

static inline int huff_read(struct br *b, const struct huff *h) {
    if (h->single >= 0) return h->single;
    if (b->nb < 8) {
        while (b->nb <= 56) {
            uint64_t byte = 0;
            if (b->pos < b->n) byte = b->p[b->pos++];
            else b->eos++;
            b->val |= byte << b->nb;
            b->nb += 8;
        }
    }
    uint16_t f = h->fast[b->val & 255];
    if (f) { int l = f >> 12; b->val >>= l; b->nb -= l; return f & 0xFFF; }
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= MAXBITS; l++) {
        code |= br_bit(b);
        int count = h->count[l];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return 0;
}

static const uint8_t cl_order[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

static int read_code(struct br *b, struct huff *h, int alpha) {
    uint8_t *len = calloc(alpha, 1);
    if (!len) return 0;
    int ok = 0;
    if (br_bit(b)) {
        int ns = br_bit(b) + 1;
        int first8 = br_bit(b);
        int s0 = br_read(b, first8 ? 8 : 1);
        if (s0 < alpha) len[s0] = 1;
        if (ns == 2) { int s1 = br_read(b, 8); if (s1 < alpha) len[s1] = 1; }
        ok = huff_build(h, len, alpha);
    } else {
        uint8_t cll[19] = { 0 };
        uint16_t csym[19];
        struct huff ch;
        ch.sym = csym;
        int nc = 4 + br_read(b, 4);
        if (nc > 19) goto out;
        for (int i = 0; i < nc; i++) cll[cl_order[i]] = (uint8_t)br_read(b, 3);
        if (!huff_build(&ch, cll, 19)) goto out;
        int max_sym = alpha;
        if (br_bit(b)) {
            int nbits = 2 + 2 * br_read(b, 3);
            max_sym = 2 + br_read(b, nbits);
            if (max_sym > alpha) goto out;
        }
        int prev = 8, s = 0;
        while (s < alpha) {
            if (max_sym-- == 0) break;
            int c = huff_read(b, &ch);
            if (c < 16) { len[s++] = (uint8_t)c; if (c) prev = c; }
            else {
                int rep, val = 0;
                if (c == 16) { rep = 3 + br_read(b, 2); val = prev; }
                else if (c == 17) rep = 3 + br_read(b, 3);
                else rep = 11 + br_read(b, 7);
                if (s + rep > alpha) goto out;
                while (rep--) len[s++] = (uint8_t)val;
            }
        }
        ok = huff_build(h, len, alpha);
    }
out:
    free(len);
    return ok && b->eos < 8;
}

/* ------------------------------------------------------------ goruntu akisi */
#define NCODES 5
struct group { struct huff h[NCODES]; };

static const uint8_t dist_map[120] = {
    0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a, 0x26, 0x2a, 0x38, 0x05, 0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a,
    0x25, 0x2b, 0x48, 0x04, 0x47, 0x49, 0x14, 0x1c, 0x35, 0x3b, 0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45, 0x4b, 0x34, 0x3c, 0x03,
    0x57, 0x59, 0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d, 0x44, 0x4c, 0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02, 0x67, 0x69, 0x12, 0x1e,
    0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b, 0x32, 0x3e, 0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f,
    0x64, 0x6c, 0x42, 0x4e, 0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b, 0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e, 0x00, 0x74, 0x7c, 0x41,
    0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d, 0x51, 0x5f, 0x40, 0x72, 0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70,
};

static inline int prefix_value(struct br *b, int prefix) {
    if (prefix < 4) return prefix + 1;
    int extra = (prefix - 2) >> 1;
    int offset = (2 + (prefix & 1)) << extra;
    return offset + (int)br_read(b, extra) + 1;
}

static uint32_t *decode_stream(struct br *b, int xs, int ys, int level0);

static void free_groups(struct group *g, int ng) {
    if (!g) return;
    for (int i = 0; i < ng; i++) for (int k = 0; k < NCODES; k++) free(g[i].h[k].sym);
    free(g);
}

static uint32_t *decode_stream(struct br *b, int xs, int ys, int level0) {
    if (xs <= 0 || ys <= 0 || (int64_t)xs * ys > MAX_LL_PIX) return 0;
    int cache_bits = 0;
    if (br_bit(b)) { cache_bits = br_read(b, 4); if (cache_bits < 1 || cache_bits > 11) return 0; }
    int meta_bits = 0, mw = 0, ng = 1;
    uint32_t *meta = 0;
    if (level0 && br_bit(b)) {
        meta_bits = br_read(b, 3) + 2;
        mw = (xs + (1 << meta_bits) - 1) >> meta_bits;
        int mh = (ys + (1 << meta_bits) - 1) >> meta_bits;
        meta = decode_stream(b, mw, mh, 0);
        if (!meta) return 0;
        ng = 0;
        for (int i = 0; i < mw * mh; i++) { int gi = (meta[i] >> 8) & 0xFFFF; if (gi + 1 > ng) ng = gi + 1; }
        if (ng > 4096) { free(meta); return 0; }
    }
    int cache_size = cache_bits ? 1 << cache_bits : 0;
    int alpha[NCODES] = { 256 + 24 + cache_size, 256, 256, 256, 40 };
    struct group *g = calloc(ng, sizeof(struct group));
    uint32_t *cache = cache_size ? calloc(cache_size, 4) : 0;
    uint32_t *px = malloc((size_t)xs * ys * 4);
    if (!g || !px || (cache_size && !cache)) goto fail;
    for (int i = 0; i < ng; i++)
        for (int k = 0; k < NCODES; k++) {
            g[i].h[k].sym = malloc(alpha[k] * 2);
            if (!g[i].h[k].sym || !read_code(b, &g[i].h[k], alpha[k])) goto fail;
        }

    int total = xs * ys, pos = 0, x = 0, y = 0;
    int cshift = 32 - cache_bits;
    struct group *cur = g;
    int mmask = meta ? (1 << meta_bits) - 1 : -1;
    while (pos < total) {
        if (meta && (x & mmask) == 0) cur = &g[(meta[(y >> meta_bits) * mw + (x >> meta_bits)] >> 8) & 0xFFFF];
        int s = huff_read(b, &cur->h[0]);
        if (s < 256) {
            int r = huff_read(b, &cur->h[1]);
            int bl = huff_read(b, &cur->h[2]);
            int a = huff_read(b, &cur->h[3]);
            uint32_t c = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)s << 8 | (uint32_t)bl;
            px[pos++] = c;
            if (cache) cache[(0x1e35a7bdu * c) >> cshift] = c;
            if (++x >= xs) { x = 0; y++; }
        } else if (s < 256 + 24) {
            int len = prefix_value(b, s - 256);
            int ds = huff_read(b, &cur->h[4]);
            int dc = prefix_value(b, ds);
            int dist;
            if (dc > 120) dist = dc - 120;
            else {
                int m = dist_map[dc - 1];
                dist = (m >> 4) * xs + (8 - (m & 15));
                if (dist < 1) dist = 1;
            }
            if (dist > pos || len > total - pos) goto fail;
            for (int i = 0; i < len; i++) {
                uint32_t c = px[pos - dist];
                px[pos++] = c;
                if (cache) cache[(0x1e35a7bdu * c) >> cshift] = c;
                if (++x >= xs) { x = 0; y++; }
                if (meta && (x & mmask) == 0 && i + 1 < len) cur = &g[(meta[(y >> meta_bits) * mw + (x >> meta_bits)] >> 8) & 0xFFFF];
            }
            if (meta && pos < total) cur = &g[(meta[(y >> meta_bits) * mw + (x >> meta_bits)] >> 8) & 0xFFFF];
        } else {
            int ci = s - 280;
            if (!cache || ci >= cache_size) goto fail;
            uint32_t c = cache[ci];
            px[pos++] = c;
            if (++x >= xs) { x = 0; y++; }
        }
        if (b->eos > 8) goto fail;
    }
    free_groups(g, ng); free(cache); free(meta);
    return px;
fail:
    free_groups(g, ng); free(cache); free(meta); free(px);
    return 0;
}

/* ------------------------------------------------------------ donusumler */
static inline uint32_t avg2(uint32_t a, uint32_t b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }

static inline int iabs(int v) { return v < 0 ? -v : v; }
static inline int clampb(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static inline uint32_t addpx(uint32_t a, uint32_t b) {
    return (((a & 0xFF00FF00u) + (b & 0xFF00FF00u)) & 0xFF00FF00u) | (((a & 0x00FF00FFu) + (b & 0x00FF00FFu)) & 0x00FF00FFu);
}

static uint32_t select_px(uint32_t L, uint32_t T, uint32_t TL) {
    int pl = 0, pt = 0;
    for (int s = 0; s < 32; s += 8) {
        int l = L >> s & 255, t = T >> s & 255, tl = TL >> s & 255;
        pl += iabs(t - tl);  /* |p - L|, p = L + T - TL */
        pt += iabs(l - tl);  /* |p - T| */
    }
    return pl < pt ? L : T;
}

static uint32_t clamp_full(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) r |= (uint32_t)clampb((int)(a >> s & 255) + (int)(b >> s & 255) - (int)(c >> s & 255)) << s;
    return r;
}

static uint32_t clamp_half(uint32_t a, uint32_t b) {
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) { int x = a >> s & 255, y = b >> s & 255; r |= (uint32_t)clampb(x + (x - y) / 2) << s; }
    return r;
}

static void inv_predict(uint32_t *px, int w, int h, const uint32_t *sub, int bits) {
    int sw = (w + (1 << bits) - 1) >> bits;
    px[0] = addpx(px[0], 0xFF000000u);
    for (int x = 1; x < w; x++) px[x] = addpx(px[x], px[x - 1]);
    for (int y = 1; y < h; y++) {
        uint32_t *row = px + (size_t)y * w, *up = row - w;
        row[0] = addpx(row[0], up[0]);
        for (int x = 1; x < w; x++) {
            int mode = (sub[(y >> bits) * sw + (x >> bits)] >> 8) & 15;
            uint32_t L = row[x - 1], T = up[x], TL = up[x - 1], TR = up[x + 1]; /* x=w-1: TR = satirin ilk pikseli */
            uint32_t p;
            switch (mode) {
            case 0: p = 0xFF000000u; break;
            case 1: p = L; break;
            case 2: p = T; break;
            case 3: p = TR; break;
            case 4: p = TL; break;
            case 5: p = avg2(avg2(L, TR), T); break;
            case 6: p = avg2(L, TL); break;
            case 7: p = avg2(L, T); break;
            case 8: p = avg2(TL, T); break;
            case 9: p = avg2(T, TR); break;
            case 10: p = avg2(avg2(L, TL), avg2(T, TR)); break;
            case 11: p = select_px(L, T, TL); break;
            case 12: p = clamp_full(L, T, TL); break;
            case 13: p = clamp_half(avg2(L, T), TL); break;
            default: p = 0; break;
            }
            row[x] = addpx(row[x], p);
        }
    }
}

static inline int ctd(int8_t t, int8_t c) { return ((int)t * (int)c) >> 5; }

static void inv_color(uint32_t *px, int w, int h, const uint32_t *sub, int bits) {
    int sw = (w + (1 << bits) - 1) >> bits;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t e = sub[(y >> bits) * sw + (x >> bits)];
            int8_t g2r = (int8_t)(e & 255), g2b = (int8_t)(e >> 8 & 255), r2b = (int8_t)(e >> 16 & 255);
            uint32_t c = px[(size_t)y * w + x];
            int g = (int8_t)(c >> 8 & 255);
            int r = (int)(c >> 16 & 255) + ctd(g2r, (int8_t)g);
            r &= 255;
            int bl = (int)(c & 255) + ctd(g2b, (int8_t)g) + ctd(r2b, (int8_t)r);
            bl &= 255;
            px[(size_t)y * w + x] = (c & 0xFF00FF00u) | (uint32_t)r << 16 | (uint32_t)bl;
        }
}

static void inv_subgreen(uint32_t *px, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint32_t c = px[i], g = c >> 8 & 255;
        px[i] = (c & 0xFF00FF00u) | ((((c >> 16) + g) & 255) << 16) | (((c & 255) + g) & 255);
    }
}

/* paketli (pw genislikli) diziden w genislikli palet goruntusu */
static uint32_t *inv_index(const uint32_t *src, int w, int h, int pw, int wbits, const uint32_t *pal, int npal) {
    uint32_t *out = malloc((size_t)w * h * 4);
    if (!out) return 0;
    int bpp = 8 >> wbits, mask = (1 << bpp) - 1, ppb = 1 << wbits;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int g = src[(size_t)y * pw + (x >> wbits)] >> 8 & 255;
            int idx = wbits ? (g >> (bpp * (x & (ppb - 1)))) & mask : g;
            out[(size_t)y * w + x] = idx < npal ? pal[idx] : 0;
        }
    return out;
}

struct xform { int type, bits, w; uint32_t *data; int n; };

/* VP8L goruntu akisi (basliksiz): donusumler + ana goruntu, ARGB dondurur */
static uint32_t *decode_image(struct br *b, int w, int h) {
    struct xform xf[4];
    int nx = 0, seen = 0, xs = w;
    uint32_t *px = 0;
    while (br_bit(b)) {
        int t = br_read(b, 2);
        if (seen & (1 << t) || nx >= 4) goto fail;
        seen |= 1 << t;
        struct xform *f = &xf[nx++];
        f->type = t; f->w = xs; f->data = 0; f->bits = 0; f->n = 0;
        if (t == 0 || t == 1) {
            f->bits = br_read(b, 3) + 2;
            int bw = (xs + (1 << f->bits) - 1) >> f->bits, bh = (h + (1 << f->bits) - 1) >> f->bits;
            if (!(f->data = decode_stream(b, bw, bh, 0))) goto fail;
        } else if (t == 3) {
            int n = br_read(b, 8) + 1;
            uint32_t *pal = decode_stream(b, n, 1, 0);
            if (!pal) goto fail;
            for (int i = 1; i < n; i++) pal[i] = addpx(pal[i], pal[i - 1]);
            f->data = malloc(256 * 4);
            if (!f->data) { free(pal); goto fail; }
            memset(f->data, 0, 256 * 4);
            memcpy(f->data, pal, n * 4);
            free(pal);
            f->n = n;
            f->bits = n <= 2 ? 3 : n <= 4 ? 2 : n <= 16 ? 1 : 0;
            xs = (xs + (1 << f->bits) - 1) >> f->bits;
        }
    }
    px = decode_stream(b, xs, h, 1);
    if (!px) goto fail;
    for (int i = nx - 1; i >= 0; i--) {
        struct xform *f = &xf[i];
        if (f->type == 0) inv_predict(px, f->w, h, f->data, f->bits);
        else if (f->type == 1) inv_color(px, f->w, h, f->data, f->bits);
        else if (f->type == 2) inv_subgreen(px, (size_t)f->w * h);
        else {
            int pw = (f->w + (1 << f->bits) - 1) >> f->bits;
            uint32_t *o = inv_index(px, f->w, h, pw, f->bits, f->data, f->n);
            free(px);
            px = o;
            if (!px) goto fail;
        }
    }
    for (int i = 0; i < nx; i++) free(xf[i].data);
    return px;
fail:
    for (int i = 0; i < nx; i++) free(xf[i].data);
    free(px);
    return 0;
}

/* tam ARGB (saydamlik korunur); codec_webp_argb icin de kullanilir */
uint32_t *decode_webp_lossless_argb(const uint8_t *d, size_t n, int *w, int *h) {
    if (n < 5 || d[0] != 0x2F) return 0;
    struct br b;
    br_init(&b, d + 1, n - 1);
    int W = br_read(&b, 14) + 1, H = br_read(&b, 14) + 1;
    br_read(&b, 1);
    if (br_read(&b, 3) != 0) return 0;
    uint32_t *px = decode_image(&b, W, H);
    if (!px) return 0;
    *w = W; *h = H;
    return px;
}

uint32_t *decode_webp_lossless(const uint8_t *d, size_t n, int *w, int *h) {
    uint32_t *px = decode_webp_lossless_argb(d, n, w, h);
    if (!px) return 0;
    bool on;
    uint32_t mc;
    codec_matte_get(&on, &mc);
    if (!on) mc = RGB(255, 255, 255);
    size_t np = (size_t)*w * *h;
    for (size_t i = 0; i < np; i++) {
        uint32_t c = px[i], a = c >> 24;
        px[i] = a == 255 ? (c & 0xFFFFFF) : gfx_mix(mc, c & 0xFFFFFF, (int)a);
    }
    return px;
}

/* ALPH parcasi -> w*h alfa baytlari (yontem 0 ham, 1 VP8L) + suzgec geri alma */
uint8_t *webp_decode_alpha(const uint8_t *d, size_t n, int w, int h) {
    if (n < 1) return 0;
    int method = d[0] & 3, filter = (d[0] >> 2) & 3;
    size_t np = (size_t)w * h;
    uint8_t *a = malloc(np);
    if (!a) return 0;
    if (method == 0) {
        if (n - 1 < np) { free(a); return 0; }
        memcpy(a, d + 1, np);
    } else if (method == 1) {
        struct br b;
        br_init(&b, d + 1, n - 1);
        uint32_t *px = decode_image(&b, w, h);
        if (!px) { free(a); return 0; }
        for (size_t i = 0; i < np; i++) a[i] = (uint8_t)(px[i] >> 8);
        free(px);
    } else { free(a); return 0; }
    if (filter) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint8_t *p = a + (size_t)y * w + x;
                int pred;
                if (x == 0 && y == 0) pred = 0;
                else if (y == 0) pred = p[-1];
                else if (x == 0) pred = p[-w];
                else if (filter == 1) pred = p[-1];
                else if (filter == 2) pred = p[-w];
                else pred = clampb(p[-1] + p[-w] - p[-w - 1]);
                *p = (uint8_t)(*p + pred);
            }
    }
    return a;
}
