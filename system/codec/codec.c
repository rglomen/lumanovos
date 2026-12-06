/* =============================================================================
 *  LumanovOS Coklu Ortam Codec Kutuphanesi
 *  PNG, Baseline JPEG, ICO, QOI, BMP, TGA, PPM/PGM + WAV, MP4, AVI ve LMV1
 * ============================================================================= */
#include "codec.h"
#include "lum.h"
#include "gfx.h"

#define MAX_IMG_PIX (2048 * 2048)

/* saydam piksellerin zemini: varsayilan dama tahtasi (resim goruntuleyici), tarayici duz renk ister */
static bool matte_on;
static uint32_t matte_col;
void codec_set_matte(bool solid, uint32_t rgb) { matte_on = solid; matte_col = rgb; }
static bool keep_alpha;                 /* PNG: saydamligi ust bayta yaz (simgeler: 0xAARRGGBB) */
void codec_set_keep_alpha(bool on) { keep_alpha = on; }
void codec_matte_get(bool *on, uint32_t *col) { *on = matte_on; *col = matte_col; }
uint32_t *decode_webp(const uint8_t *d, size_t n, struct image_info *inf);
uint32_t *decode_gif(const uint8_t *d, size_t n, struct image_info *inf);

static inline uint16_t rd16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint16_t rd16be(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline uint32_t rd32le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint32_t rd32be(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline uint8_t clamp_u8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

/* ============================================================================
 *  1. RFC 1951 DEFLATE / ZLIB acici (PNG icin)
 * ============================================================================ */
struct bitbuf {
    const uint8_t *src;
    size_t size, pos;
    uint32_t bitbuf;
    int bitcnt;
};

static uint32_t bb_bits(struct bitbuf *b, int n) {
    while (b->bitcnt < n) {
        uint8_t v = b->pos < b->size ? b->src[b->pos++] : 0;
        b->bitbuf |= (uint32_t)v << b->bitcnt;
        b->bitcnt += 8;
    }
    uint32_t r = b->bitbuf & ((1u << n) - 1u);
    b->bitbuf >>= n;
    b->bitcnt -= n;
    return r;
}

struct huff {
    uint16_t counts[16];
    uint16_t symbols[288];
};

static bool huff_build(struct huff *h, const uint8_t *lengths, int num) {
    memset(h->counts, 0, sizeof h->counts);
    for (int i = 0; i < num; i++) {
        if (lengths[i] > 15) return false;
        if (lengths[i]) h->counts[lengths[i]]++;
    }
    uint16_t offs[16];
    offs[0] = 0;
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (uint16_t)(offs[len] + h->counts[len]);
    for (int i = 0; i < num; i++)
        if (lengths[i]) h->symbols[offs[lengths[i]]++] = (uint16_t)i;
    return true;
}

static int huff_decode(struct bitbuf *b, const struct huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)bb_bits(b, 1);
        int cnt = h->counts[len];
        if (code - cnt < first) return h->symbols[index + (code - first)];
        index += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static uint8_t *zlib_decompress(const uint8_t *src, size_t src_len, size_t expected_max, size_t *out_len) {
    if (src_len < 6) return 0;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8 || ((cmf * 256 + flg) % 31) != 0) return 0;
    size_t start = (flg & 0x20) ? 6 : 2;
    if (start >= src_len) return 0;

    size_t cap = expected_max ? expected_max : 65536;
    uint8_t *out = malloc(cap);
    if (!out) return 0;
    size_t opos = 0;

    struct bitbuf bb = {src + start, src_len - start, 0, 0, 0};
    static const uint16_t lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const uint8_t  lext[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t  dext[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static const uint8_t  clorder[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    uint32_t bfinal = 0;
    while (!bfinal) {
        bfinal = bb_bits(&bb, 1);
        uint32_t btype = bb_bits(&bb, 2);
        if (btype == 0) {
            bb.bitbuf = 0; bb.bitcnt = 0;
            if (bb.pos + 4 > bb.size) { free(out); return 0; }
            uint16_t len = rd16le(bb.src + bb.pos);
            uint16_t nlen = rd16le(bb.src + bb.pos + 2);
            bb.pos += 4;
            if ((uint16_t)~len != nlen || bb.pos + len > bb.size) { free(out); return 0; }
            if (opos + len > cap) {
                while (opos + len > cap) cap *= 2;
                uint8_t *no = realloc(out, cap);
                if (!no) { free(out); return 0; }
                out = no;
            }
            memcpy(out + opos, bb.src + bb.pos, len);
            bb.pos += len;
            opos += len;
        } else if (btype == 1 || btype == 2) {
            struct huff lit_h, dist_h;
            uint8_t lengths[320];
            if (btype == 1) {
                for (int i = 0; i < 144; i++) lengths[i] = 8;
                for (int i = 144; i < 256; i++) lengths[i] = 9;
                for (int i = 256; i < 280; i++) lengths[i] = 7;
                for (int i = 280; i < 288; i++) lengths[i] = 8;
                huff_build(&lit_h, lengths, 288);
                for (int i = 0; i < 30; i++) lengths[i] = 5;
                huff_build(&dist_h, lengths, 30);
            } else {
                int hlit = (int)bb_bits(&bb, 5) + 257;
                int hdist = (int)bb_bits(&bb, 5) + 1;
                int hclen = (int)bb_bits(&bb, 4) + 4;
                uint8_t clen[19];
                memset(clen, 0, sizeof clen);
                for (int i = 0; i < hclen; i++) clen[clorder[i]] = (uint8_t)bb_bits(&bb, 3);
                struct huff cl_h;
                if (!huff_build(&cl_h, clen, 19)) { free(out); return 0; }
                memset(lengths, 0, sizeof lengths);
                int idx = 0, tot = hlit + hdist;
                while (idx < tot) {
                    int sym = huff_decode(&bb, &cl_h);
                    if (sym < 0) { free(out); return 0; }
                    if (sym < 16) lengths[idx++] = (uint8_t)sym;
                    else if (sym == 16) {
                        if (idx == 0) { free(out); return 0; }
                        int rep = (int)bb_bits(&bb, 2) + 3;
                        uint8_t prev = lengths[idx - 1];
                        while (rep-- && idx < tot) lengths[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = (int)bb_bits(&bb, 3) + 3;
                        while (rep-- && idx < tot) lengths[idx++] = 0;
                    } else {
                        int rep = (int)bb_bits(&bb, 7) + 11;
                        while (rep-- && idx < tot) lengths[idx++] = 0;
                    }
                }
                if (!huff_build(&lit_h, lengths, hlit) || !huff_build(&dist_h, lengths + hlit, hdist)) {
                    free(out);
                    return 0;
                }
            }

            for (;;) {
                int sym = huff_decode(&bb, &lit_h);
                if (sym < 0) { free(out); return 0; }
                if (sym < 256) {
                    if (opos >= cap) {
                        cap *= 2;
                        uint8_t *no = realloc(out, cap);
                        if (!no) { free(out); return 0; }
                        out = no;
                    }
                    out[opos++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    sym -= 257;
                    if (sym >= 29) { free(out); return 0; }
                    int length = lbase[sym] + (int)bb_bits(&bb, lext[sym]);
                    int dsym = huff_decode(&bb, &dist_h);
                    if (dsym < 0 || dsym >= 30) { free(out); return 0; }
                    size_t dist = dbase[dsym] + bb_bits(&bb, dext[dsym]);
                    if (dist > opos) { free(out); return 0; }
                    if (opos + (size_t)length > cap) {
                        while (opos + (size_t)length > cap) cap *= 2;
                        uint8_t *no = realloc(out, cap);
                        if (!no) { free(out); return 0; }
                        out = no;
                    }
                    for (int i = 0; i < length; i++) {
                        out[opos] = out[opos - dist];
                        opos++;
                    }
                }
            }
        } else {
            free(out);
            return 0;
        }
    }
    *out_len = opos;
    return out;
}

static inline uint8_t paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc) return (uint8_t)b;
    return (uint8_t)c;
}

static uint32_t *decode_png(const uint8_t *d, size_t sz, struct image_info *inf) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (sz < 33 || memcmp(d, sig, 8) != 0) return 0;

    int w = 0, h = 0, bit_depth = 0, col_type = 0, interlace = 0;
    uint32_t pal[256];
    uint8_t pal_a[256];
    memset(pal, 0, sizeof pal);
    memset(pal_a, 255, sizeof pal_a);

    uint8_t *zbuf = 0;
    size_t zlen = 0, zcap = 0;

    size_t pos = 8;
    while (pos + 12 <= sz) {
        uint32_t clen = rd32be(d + pos);
        const uint8_t *ctype = d + pos + 4;
        const uint8_t *cdata = d + pos + 8;
        if (pos + 12 + clen > sz) break;

        if (!memcmp(ctype, "IHDR", 4) && clen >= 13) {
            w = (int)rd32be(cdata);
            h = (int)rd32be(cdata + 4);
            bit_depth = cdata[8];
            col_type = cdata[9];
            interlace = cdata[12];
        } else if (!memcmp(ctype, "PLTE", 4)) {
            int n = (int)(clen / 3);
            if (n > 256) n = 256;
            for (int i = 0; i < n; i++) pal[i] = RGB(cdata[i * 3], cdata[i * 3 + 1], cdata[i * 3 + 2]);
        } else if (!memcmp(ctype, "tRNS", 4) && col_type == 3) {
            int n = (int)clen;
            if (n > 256) n = 256;
            for (int i = 0; i < n; i++) pal_a[i] = cdata[i];
        } else if (!memcmp(ctype, "IDAT", 4) && clen > 0) {
            if (zlen + clen > zcap) {
                zcap = (zcap ? zcap * 2 : 32768);
                if (zcap < zlen + clen) zcap = zlen + clen + 16384;
                uint8_t *nz = realloc(zbuf, zcap);
                if (!nz) { free(zbuf); return 0; }
                zbuf = nz;
            }
            memcpy(zbuf + zlen, cdata, clen);
            zlen += clen;
        } else if (!memcmp(ctype, "IEND", 4)) {
            break;
        }
        pos += 12 + clen;
    }

    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX || (bit_depth != 8 && !(bit_depth == 16 && col_type != 3)) || interlace != 0 || !zbuf) {
        free(zbuf);
        return 0;
    }
    int bpp = col_type == 0 ? 1 : col_type == 2 ? 3 : col_type == 3 ? 1 : col_type == 4 ? 2 : col_type == 6 ? 4 : 0;
    if (!bpp) { free(zbuf); return 0; }
    int wide = bit_depth == 16;                 /* 16 bit/kanal: suzgec 2 kat bayt uzerinde, ust bayt kullanilir */
    int nch = bpp;
    if (wide) bpp *= 2;

    size_t stride = (size_t)w * bpp;
    size_t need = (stride + 1) * (size_t)h;
    size_t raw_len = 0;
    uint8_t *raw = zlib_decompress(zbuf, zlen, need + 64, &raw_len);
    free(zbuf);
    if (!raw || raw_len < need) { free(raw); return 0; }

    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) { free(raw); return 0; }

    uint8_t *prev = calloc(1, stride), *cur = malloc(stride), *c8 = wide ? malloc((size_t)w * nch) : 0;
    if (!prev || !cur || (wide && !c8)) { free(prev); free(cur); free(c8); free(px); free(raw); return 0; }

    for (int y = 0; y < h; y++) {
        const uint8_t *src = raw + (size_t)y * (stride + 1);
        uint8_t flt = src[0];
        const uint8_t *s = src + 1;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= (size_t)bpp ? cur[i - bpp] : 0;
            int b = prev[i];
            int c = i >= (size_t)bpp ? prev[i - bpp] : 0;
            switch (flt) {
            case 0: cur[i] = s[i]; break;
            case 1: cur[i] = (uint8_t)(s[i] + a); break;
            case 2: cur[i] = (uint8_t)(s[i] + b); break;
            case 3: cur[i] = (uint8_t)(s[i] + ((a + b) >> 1)); break;
            case 4: cur[i] = (uint8_t)(s[i] + paeth(a, b, c)); break;
            default: cur[i] = s[i]; break;
            }
        }
        const uint8_t *pr = cur;
        if (wide) { for (size_t i = 0; i < (size_t)w * nch; i++) c8[i] = cur[i * 2]; pr = c8; }
        uint32_t *dst = px + (size_t)y * w;
        const uint32_t checker_a = RGB(238, 238, 242), checker_b = RGB(210, 210, 216);
        for (int x = 0; x < w; x++) {
            uint32_t bg = matte_on ? matte_col : ((x >> 3) ^ (y >> 3)) & 1 ? checker_b : checker_a;
            if (keep_alpha) {
                uint32_t a = 255, c;
                if (col_type == 2) c = RGB(pr[x * 3], pr[x * 3 + 1], pr[x * 3 + 2]);
                else if (col_type == 6) { c = RGB(pr[x * 4], pr[x * 4 + 1], pr[x * 4 + 2]); a = pr[x * 4 + 3]; }
                else if (col_type == 3) { c = pal[pr[x]]; a = pal_a[pr[x]]; }
                else if (col_type == 0) c = RGB(pr[x], pr[x], pr[x]);
                else { c = RGB(pr[x * 2], pr[x * 2], pr[x * 2]); a = pr[x * 2 + 1]; }
                dst[x] = (c & 0xFFFFFFu) | a << 24;
                continue;
            }
            if (col_type == 2) {
                dst[x] = RGB(pr[x * 3], pr[x * 3 + 1], pr[x * 3 + 2]);
            } else if (col_type == 6) {
                uint32_t fg = RGB(pr[x * 4], pr[x * 4 + 1], pr[x * 4 + 2]);
                uint8_t alpha = pr[x * 4 + 3];
                dst[x] = alpha == 255 ? fg : gfx_mix(bg, fg, alpha);
            } else if (col_type == 3) {
                uint8_t idx = pr[x];
                dst[x] = pal_a[idx] == 255 ? pal[idx] : gfx_mix(bg, pal[idx], pal_a[idx]);
            } else if (col_type == 0) {
                uint8_t g = pr[x];
                dst[x] = RGB(g, g, g);
            } else {
                uint8_t g = pr[x * 2], al = pr[x * 2 + 1];
                dst[x] = gfx_mix(bg, RGB(g, g, g), al);
            }
        }
        memcpy(prev, cur, stride);
    }

    free(prev); free(cur); free(c8); free(raw);
    if (inf) {
        inf->format = IMG_PNG; inf->width = w; inf->height = h;
        inf->channels = bpp; inf->format_name = "PNG";
    }
    return px;
}

/* ============================================================================
 *  2. Baseline JPEG (ITU-T T.81 / JFIF) cozucu
 *     SOI, DQT, SOF0/SOF1, DHT, DRI, SOS, MSB-first Huffman, 8x8 IDCT, YCbCr
 * ============================================================================ */
struct jhuff {
    int32_t maxcode[18];
    int32_t valptr[18];
    uint8_t vals[256];
    bool    valid;
};

struct jscan {
    const uint8_t *d;
    size_t sz, pos;
    uint32_t bb;
    int bc;
    bool hit_marker;
};

static const uint8_t jzigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

static void jhuff_build(struct jhuff *h, const uint8_t *bits16, const uint8_t *vals, int total) {
    memset(h, 0, sizeof *h);
    memcpy(h->vals, vals, (size_t)total);
    int code = 0, k = 0;
    for (int i = 1; i <= 16; i++) {
        int nb = bits16[i - 1];
        if (nb == 0) {
            h->maxcode[i] = -1;
        } else {
            h->valptr[i] = k - code;
            k += nb;
            code += nb;
            h->maxcode[i] = code - 1;
        }
        code <<= 1;
    }
    h->valid = true;
}

static int jbit_next(struct jscan *s) {
    if (s->bc == 0) {
        if (s->hit_marker || s->pos >= s->sz) return 0;
        uint8_t b = s->d[s->pos++];
        if (b == 0xFF) {
            while (s->pos < s->sz && s->d[s->pos] == 0xFF) s->pos++;
            if (s->pos >= s->sz) { s->hit_marker = true; return 0; }
            uint8_t m = s->d[s->pos++];
            if (m != 0x00) {
                /* RST0..RST7 veya baska isaretci: geri sar ve 0 doldur */
                s->pos -= 2;
                s->hit_marker = true;
                return 0;
            }
        }
        s->bb = b;
        s->bc = 8;
    }
    s->bc--;
    return (int)((s->bb >> s->bc) & 1u);
}

static int jbits_get(struct jscan *s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | jbit_next(s);
    return v;
}

static int jhuff_dec(struct jscan *s, const struct jhuff *h) {
    if (!h->valid) return -1;
    int code = 0;
    for (int len = 1; len <= 16; len++) {
        code = (code << 1) | jbit_next(s);
        if (code <= h->maxcode[len]) {
            int idx = code + h->valptr[len];
            return (idx >= 0 && idx < 256) ? h->vals[idx] : -1;
        }
    }
    return -1;
}

static inline int jextend(int v, int bits) {
    return v < (1 << (bits - 1)) ? v - ((1 << bits) - 1) : v;
}

/* Loeffler/2B ayrilabilir sabit noktali 8x8 ters ayrik kosinus donusumu (IDCT) */
static void jidct_8x8(const int32_t in[64], uint8_t out[64]) {
    /* cos((2*x + 1) * u * pi / 16) * (u==0 ? 1/sqrt(2) : 1) * 4096 */
    static const int16_t C[8][8] = {
        {2896, 2896, 2896, 2896, 2896, 2896, 2896, 2896},
        {4017, 3406, 2276,  799, -799,-2276,-3406,-4017},
        {3784, 1567,-1567,-3784,-3784,-1567, 1567, 3784},
        {3406, -799,-4017,-2276, 2276, 4017,  799,-3406},
        {2896,-2896,-2896, 2896, 2896,-2896,-2896, 2896},
        {2276,-4017,  799, 3406,-3406, -799, 4017,-2276},
        {1567,-3784, 3784,-1567,-1567, 3784,-3784, 1567},
        { 799,-2276, 3406,-4017, 4017,-3406, 2276, -799},
    };
    int32_t tmp[64];
    for (int y = 0; y < 8; y++) {
        const int32_t *row = in + y * 8;
        bool ac0 = !(row[1] | row[2] | row[3] | row[4] | row[5] | row[6] | row[7]);
        if (ac0) {
            int32_t dc = row[0] * 2896;
            for (int x = 0; x < 8; x++) tmp[y * 8 + x] = dc >> 9;
            continue;
        }
        for (int x = 0; x < 8; x++) {
            int32_t s = 0;
            for (int u = 0; u < 8; u++) s += row[u] * C[u][x];
            tmp[y * 8 + x] = (s + 256) >> 9;
        }
    }
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) {
            int32_t s = 0;
            for (int v = 0; v < 8; v++) s += tmp[v * 8 + x] * C[v][y];
            /* Toplam olcek: (4096/512) * 4096 * (1/4) = 131072 (>> 17) */
            int val = ((s + 65536) >> 17) + 128;
            out[y * 8 + x] = clamp_u8(val);
        }
    }
}

/* MJPEG karelerinde DHT eksikse standart Annex K tablolari yuklenir */
static void jpeg_load_default_huff(struct jhuff ht[2][4]) {
    static const uint8_t dc0_b[16] = {0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
    static const uint8_t dc0_v[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
    static const uint8_t dc1_b[16] = {0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
    static const uint8_t dc1_v[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
    static const uint8_t ac0_b[16] = {0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
    static const uint8_t ac0_v[162] = {
        0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
        0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
        0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
        0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
        0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
        0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
        0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
        0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
        0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
        0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
        0xf9,0xfa
    };
    static const uint8_t ac1_b[16] = {0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
    static const uint8_t ac1_v[162] = {
        0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
        0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
        0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
        0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
        0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
        0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
        0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
        0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
        0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
        0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
        0xf9,0xfa
    };
    if (!ht[0][0].valid) jhuff_build(&ht[0][0], dc0_b, dc0_v, 12);
    if (!ht[0][1].valid) jhuff_build(&ht[0][1], dc1_b, dc1_v, 12);
    if (!ht[1][0].valid) jhuff_build(&ht[1][0], ac0_b, ac0_v, 162);
    if (!ht[1][1].valid) jhuff_build(&ht[1][1], ac1_b, ac1_v, 162);
}

/* Bir MCU'nun (Y/Cb/Cr bloklari IDCT sonrasi) RGB'ye cevrilip resme yazilmasi */
static void jpeg_emit_mcu(uint32_t *px, int w, int h, int mx, int my, int hmax, int vmax, int ncomp,
                          const int hs[3], const int vs[3], uint8_t plane[3][4][64]) {
    int mcu_w = hmax * 8, mcu_h = vmax * 8;
    for (int py = 0; py < mcu_h; py++) {
        int gy = my * mcu_h + py;
        if (gy >= h) break;
        uint32_t *dst = px + (size_t)gy * w;
        for (int pxx = 0; pxx < mcu_w; pxx++) {
            int gx = mx * mcu_w + pxx;
            if (gx >= w) break;
            int y_cx = (pxx * hs[0]) / hmax, y_cy = (py * vs[0]) / vmax;
            int Y = plane[0][(y_cy >> 3) * hs[0] + (y_cx >> 3)][(y_cy & 7) * 8 + (y_cx & 7)];
            if (ncomp == 1) { dst[gx] = RGB(Y, Y, Y); continue; }
            int cb_x = (pxx * hs[1]) / hmax, cb_y = (py * vs[1]) / vmax;
            int cr_x = (pxx * hs[2]) / hmax, cr_y = (py * vs[2]) / vmax;
            int Cb = (int)plane[1][(cb_y >> 3) * hs[1] + (cb_x >> 3)][(cb_y & 7) * 8 + (cb_x & 7)] - 128;
            int Cr = (int)plane[2][(cr_y >> 3) * hs[2] + (cr_x >> 3)][(cr_y & 7) * 8 + (cr_x & 7)] - 128;
            int r = clamp_u8(Y + ((91881 * Cr + 32768) >> 16));
            int g = clamp_u8(Y - ((22554 * Cb + 46802 * Cr + 32768) >> 16));
            int b = clamp_u8(Y + ((116130 * Cb + 32768) >> 16));
            dst[gx] = RGB(r, g, b);
        }
    }
}

/* ---------------------------------------------------------------------------
 *  Progresif JPEG (SOF2): katsayilar birden cok taramada gelir.
 *  DC ilk/iyilestirme, AC ilk/iyilestirme (spektral secim + ardisik yaklasim,
 *  EOBRUN). Tum taramalar bitince katsayilar nicemden cozulup IDCT'den gecer.
 * --------------------------------------------------------------------------- */
struct jprog_comp { int id, hs, vs, tq, td, ta, bw, bh, cw, ch, dcpred; int16_t *coef; };

static void jprog_block(struct jscan *sc, struct jhuff ht[2][4], struct jprog_comp *c, int16_t *blk,
                        int ss, int se, int ah, int al, int *eobrun) {
    if (ss == 0) {                                          /* DC taramasi */
        if (ah == 0) {
            int t = jhuff_dec(sc, &ht[0][c->td]);
            if (t < 0) t = 0;
            int diff = t ? jextend(jbits_get(sc, t), t) : 0;
            c->dcpred += diff;
            blk[0] = (int16_t)(c->dcpred * (1 << al));
        } else if (jbit_next(sc)) blk[0] = (int16_t)(blk[0] | (1 << al));
        return;
    }
    if (ah == 0) {                                          /* AC ilk gecis */
        if (*eobrun > 0) { (*eobrun)--; return; }
        for (int k = ss; k <= se; k++) {
            int rs = jhuff_dec(sc, &ht[1][c->ta]);
            if (rs < 0) return;
            int r = rs >> 4, s = rs & 15;
            if (s == 0) {
                if (r < 15) {
                    *eobrun = (1 << r) - 1;
                    if (r) *eobrun += jbits_get(sc, r);
                    break;
                }
                k += 15;
                continue;
            }
            k += r;
            if (k > 63) break;
            blk[k] = (int16_t)(jextend(jbits_get(sc, s), s) * (1 << al));
        }
        return;
    }
    /* AC iyilestirme */
    int p1 = 1 << al, m1 = -1 * (1 << al);
    int k = ss;
    if (*eobrun <= 0) {
        for (; k <= se; k++) {
            int rs = jhuff_dec(sc, &ht[1][c->ta]);
            if (rs < 0) return;
            int r = rs >> 4, s = rs & 15, val = 0;
            if (s) val = jbit_next(sc) ? p1 : m1;
            else if (r != 15) {
                *eobrun = 1 << r;
                if (r) *eobrun += jbits_get(sc, r);
                break;
            }
            while (k <= se) {
                int16_t *cf = &blk[k];
                if (*cf) {
                    if (jbit_next(sc) && (*cf & p1) == 0) *cf = (int16_t)(*cf >= 0 ? *cf + p1 : *cf + m1);
                } else {
                    if (r == 0) break;
                    r--;
                }
                k++;
            }
            if (val && k <= 63) blk[k] = (int16_t)val;
        }
    }
    if (*eobrun > 0) {
        for (; k <= se; k++) {
            int16_t *cf = &blk[k];
            if (*cf && jbit_next(sc) && (*cf & p1) == 0) *cf = (int16_t)(*cf >= 0 ? *cf + p1 : *cf + m1);
        }
        (*eobrun)--;
    }
}

static uint32_t *decode_jpeg_prog(const uint8_t *d, size_t sz, struct image_info *inf) {
    uint16_t qt[4][64];
    memset(qt, 0, sizeof qt);
    struct jhuff (*ht)[4] = calloc(2, sizeof(*ht));
    if (!ht) return 0;
    struct jprog_comp comp[3];
    memset(comp, 0, sizeof comp);
    int w = 0, h = 0, ncomp = 0, ri = 0, hmax = 1, vmax = 1, mcus_x = 0, mcus_y = 0;
    uint32_t *px = 0;
    bool ok = false;

    size_t p = 2;
    while (p + 4 <= sz) {
        if (d[p] != 0xFF) { p++; continue; }
        while (p < sz && d[p] == 0xFF) p++;
        if (p >= sz) break;
        uint8_t m = d[p++];
        if (m == 0xD8 || m == 0x00 || (m >= 0xD0 && m <= 0xD7)) continue;
        if (m == 0xD9) break;
        if (p + 2 > sz) break;
        uint16_t mlen = rd16be(d + p);
        if (mlen < 2 || p + mlen > sz) break;
        const uint8_t *seg = d + p + 2;
        size_t slen = mlen - 2;
        if (m == 0xDB) {
            size_t sp = 0;
            while (sp + 65 <= slen) {
                uint8_t pq = seg[sp] >> 4, tq = seg[sp] & 0x0F;
                sp++;
                if (tq >= 4) break;
                if (pq == 0) for (int i = 0; i < 64; i++) qt[tq][i] = seg[sp++];
                else {
                    if (sp + 128 > slen) break;
                    for (int i = 0; i < 64; i++, sp += 2) qt[tq][i] = rd16be(seg + sp);
                }
            }
        } else if (m == 0xC2) {
            if (slen < 9 || seg[0] != 8 || px) goto out;
            h = rd16be(seg + 1);
            w = rd16be(seg + 3);
            ncomp = seg[5];
            if ((ncomp != 1 && ncomp != 3) || slen < (size_t)(6 + ncomp * 3)) goto out;
            if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX) goto out;
            for (int i = 0; i < ncomp; i++) {
                comp[i].id = seg[6 + i * 3];
                comp[i].hs = seg[7 + i * 3] >> 4;
                comp[i].vs = seg[7 + i * 3] & 15;
                comp[i].tq = seg[8 + i * 3] & 3;
                if (comp[i].hs < 1 || comp[i].hs > 2 || comp[i].vs < 1 || comp[i].vs > 2) goto out;
                if (comp[i].hs > hmax) hmax = comp[i].hs;
                if (comp[i].vs > vmax) vmax = comp[i].vs;
            }
            if (ncomp == 1) hmax = vmax = comp[0].hs = comp[0].vs = 1;
            mcus_x = (w + hmax * 8 - 1) / (hmax * 8);
            mcus_y = (h + vmax * 8 - 1) / (vmax * 8);
            for (int i = 0; i < ncomp; i++) {
                comp[i].bw = mcus_x * comp[i].hs;
                comp[i].bh = mcus_y * comp[i].vs;
                comp[i].cw = ((w * comp[i].hs + hmax - 1) / hmax + 7) / 8;     /* bilesenin gercek blok sayisi */
                comp[i].ch = ((h * comp[i].vs + vmax - 1) / vmax + 7) / 8;
                comp[i].coef = calloc((size_t)comp[i].bw * comp[i].bh, 64 * sizeof(int16_t));
                if (!comp[i].coef) goto out;
            }
            px = malloc((size_t)w * h * 4);
            if (!px) goto out;
        } else if (m == 0xC4) {
            size_t sp = 0;
            while (sp + 17 <= slen) {
                uint8_t tc = (seg[sp] >> 4) & 1, th = seg[sp] & 3;
                sp++;
                int tot = 0;
                for (int i = 0; i < 16; i++) tot += seg[sp + i];
                if (tot > 256 || sp + 16 + (size_t)tot > slen) break;
                jhuff_build(&ht[tc][th], seg + sp, seg + sp + 16, tot);
                sp += 16 + (size_t)tot;
            }
        } else if (m == 0xDD && slen >= 2) {
            ri = rd16be(seg);
        } else if (m == 0xDA) {
            if (!px || slen < 1) goto out;
            int ns = seg[0];
            if (ns < 1 || ns > ncomp || slen < (size_t)(1 + ns * 2 + 3)) goto out;
            struct jprog_comp *sc_c[3];
            for (int i = 0; i < ns; i++) {
                sc_c[i] = 0;
                for (int c = 0; c < ncomp; c++)
                    if (comp[c].id == seg[1 + i * 2]) {
                        sc_c[i] = &comp[c];
                        comp[c].td = (seg[2 + i * 2] >> 4) & 3;
                        comp[c].ta = seg[2 + i * 2] & 3;
                    }
                if (!sc_c[i]) goto out;
            }
            int ss = seg[1 + ns * 2], se = seg[2 + ns * 2], ah = seg[3 + ns * 2] >> 4, al = seg[3 + ns * 2] & 15;
            if (se > 63 || ss > se) goto out;
            struct jscan sc = {d, sz, p + mlen, 0, 0, false};
            int eobrun = 0, n = 0;
            for (int c = 0; c < ncomp; c++) comp[c].dcpred = 0;
            int units_x = ns == 1 ? sc_c[0]->cw : mcus_x, units_y = ns == 1 ? sc_c[0]->ch : mcus_y;
            for (int uy = 0; uy < units_y; uy++)
                for (int ux = 0; ux < units_x; ux++, n++) {
                    if (ri && n && n % ri == 0) {               /* RSTn */
                        sc.bc = 0;
                        sc.hit_marker = false;
                        if (sc.pos + 2 <= sz && d[sc.pos] == 0xFF && (d[sc.pos + 1] & 0xF8) == 0xD0) sc.pos += 2;
                        for (int c = 0; c < ncomp; c++) comp[c].dcpred = 0;
                        eobrun = 0;
                    }
                    if (ns == 1) {
                        struct jprog_comp *c = sc_c[0];
                        jprog_block(&sc, ht, c, c->coef + ((size_t)uy * c->bw + ux) * 64, ss, se, ah, al, &eobrun);
                    } else
                        for (int i = 0; i < ns; i++) {
                            struct jprog_comp *c = sc_c[i];
                            for (int by = 0; by < c->vs; by++)
                                for (int bx = 0; bx < c->hs; bx++) {
                                    size_t bi = (size_t)(uy * c->vs + by) * c->bw + (size_t)(ux * c->hs + bx);
                                    jprog_block(&sc, ht, c, c->coef + bi * 64, ss, se, ah, al, &eobrun);
                                }
                        }
                }
            /* tarama sonu: bir sonraki isaretciye ilerle */
            p = sc.pos;
            continue;
        }
        p += mlen;
    }
    if (!px) goto out;

    {
        uint8_t plane[3][4][64];
        int32_t cf[64];
        int hsv[3] = {1, 1, 1}, vsv[3] = {1, 1, 1};
        for (int c = 0; c < ncomp; c++) { hsv[c] = comp[c].hs; vsv[c] = comp[c].vs; }
        for (int my = 0; my < mcus_y; my++)
            for (int mx = 0; mx < mcus_x; mx++) {
                for (int c = 0; c < ncomp; c++)
                    for (int by = 0; by < comp[c].vs; by++)
                        for (int bx = 0; bx < comp[c].hs; bx++) {
                            const int16_t *blk = comp[c].coef + ((size_t)(my * comp[c].vs + by) * comp[c].bw + (size_t)(mx * comp[c].hs + bx)) * 64;
                            for (int k = 0; k < 64; k++) cf[jzigzag[k]] = blk[k] * (int32_t)qt[comp[c].tq][k];
                            jidct_8x8(cf, plane[c][by * comp[c].hs + bx]);
                        }
                jpeg_emit_mcu(px, w, h, mx, my, hmax, vmax, ncomp, hsv, vsv, plane);
            }
    }
    ok = true;
    if (inf) {
        inf->format = IMG_JPEG; inf->width = w; inf->height = h;
        inf->channels = ncomp; inf->format_name = "JPEG (progresif)";
    }
out:
    for (int c = 0; c < 3; c++) free(comp[c].coef);
    free(ht);
    if (!ok) { free(px); return 0; }
    return px;
}

static uint32_t *decode_jpeg(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 16 || d[0] != 0xFF || d[1] != 0xD8) return 0;

    uint16_t qt[4][64];
    memset(qt, 0, sizeof qt);
    struct jhuff (*ht)[4] = calloc(2, sizeof(*ht));
    if (!ht) return 0;

    int w = 0, h = 0, ncomp = 0, rst_interval = 0;
    struct { uint8_t id, hs, vs, tq, td, ta; } comp[3];
    memset(comp, 0, sizeof comp);
    int hmax = 1, vmax = 1;
    size_t scan_pos = 0;

    size_t p = 2;
    while (p + 2 <= sz) {
        if (d[p] != 0xFF) { p++; continue; }
        while (p < sz && d[p] == 0xFF) p++;
        if (p >= sz) break;
        uint8_t m = d[p++];
        if (m == 0xD8 || m == 0x00 || (m >= 0xD0 && m <= 0xD7)) continue;
        if (m == 0xD9) break;
        if (p + 2 > sz) break;
        uint16_t mlen = rd16be(d + p);
        if (mlen < 2 || p + mlen > sz) break;
        const uint8_t *seg = d + p + 2;
        size_t slen = mlen - 2;

        if (m == 0xDB) {                            /* DQT */
            size_t sp = 0;
            while (sp + 65 <= slen) {
                uint8_t pq = seg[sp] >> 4, tq = seg[sp] & 0x0F;
                sp++;
                if (tq >= 4) break;
                if (pq == 0) {
                    for (int i = 0; i < 64; i++) qt[tq][i] = seg[sp++];
                } else {
                    if (sp + 128 > slen) break;
                    for (int i = 0; i < 64; i++, sp += 2) qt[tq][i] = rd16be(seg + sp);
                }
            }
        } else if (m == 0xC0 || m == 0xC1) {        /* SOF0 / SOF1 (Baseline / Extended) */
            if (slen < 9 || seg[0] != 8) { free(ht); return 0; }
            h = rd16be(seg + 1);
            w = rd16be(seg + 3);
            ncomp = seg[5];
            if ((ncomp != 1 && ncomp != 3) || slen < (size_t)(6 + ncomp * 3)) { free(ht); return 0; }
            hmax = 1; vmax = 1;
            for (int i = 0; i < ncomp; i++) {
                comp[i].id = seg[6 + i * 3];
                comp[i].hs = seg[6 + i * 3 + 1] >> 4;
                comp[i].vs = seg[6 + i * 3 + 1] & 0x0F;
                comp[i].tq = seg[6 + i * 3 + 2] & 3;
                if (comp[i].hs < 1 || comp[i].hs > 2 || comp[i].vs < 1 || comp[i].vs > 2) { free(ht); return 0; }
                if (comp[i].hs > hmax) hmax = comp[i].hs;
                if (comp[i].vs > vmax) vmax = comp[i].vs;
            }
        } else if (m == 0xC2) {                     /* SOF2: progresif */
            free(ht);
            return decode_jpeg_prog(d, sz, inf);
        } else if (m == 0xC4) {                     /* DHT */
            size_t sp = 0;
            while (sp + 17 <= slen) {
                uint8_t tc = (seg[sp] >> 4) & 1, th = seg[sp] & 3;
                sp++;
                int tot = 0;
                for (int i = 0; i < 16; i++) tot += seg[sp + i];
                if (tot > 256 || sp + 16 + (size_t)tot > slen) break;
                jhuff_build(&ht[tc][th], seg + sp, seg + sp + 16, tot);
                sp += 16 + (size_t)tot;
            }
        } else if (m == 0xDD && slen >= 2) {        /* DRI */
            rst_interval = rd16be(seg);
        } else if (m == 0xDA) {                     /* SOS */
            if (slen < 4) break;
            int ns = seg[0];
            if (ns != ncomp || slen < (size_t)(1 + ns * 2 + 3)) break;
            for (int i = 0; i < ns; i++) {
                uint8_t cid = seg[1 + i * 2], tdta = seg[2 + i * 2];
                for (int c = 0; c < ncomp; c++) {
                    if (comp[c].id == cid) {
                        comp[c].td = (tdta >> 4) & 3;
                        comp[c].ta = tdta & 3;
                    }
                }
            }
            scan_pos = p + mlen;
            break;
        }
        p += mlen;
    }

    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX || !scan_pos) {
        free(ht);
        return 0;
    }
    jpeg_load_default_huff(ht);

    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) { free(ht); return 0; }

    struct jscan sc = {d, sz, scan_pos, 0, 0, false};
    int dc_pred[3] = {0, 0, 0};
    int mcu_w = hmax * 8, mcu_h = vmax * 8;
    int mcus_x = (w + mcu_w - 1) / mcu_w;
    int mcus_y = (h + mcu_h - 1) / mcu_h;
    int mcu_idx = 0;

    uint8_t plane[3][4][64];
    int32_t coef[64];
    int hsv[3], vsv[3];
    for (int c = 0; c < 3; c++) { hsv[c] = comp[c].hs ? comp[c].hs : 1; vsv[c] = comp[c].vs ? comp[c].vs : 1; }

    for (int my = 0; my < mcus_y; my++) {
        for (int mx = 0; mx < mcus_x; mx++, mcu_idx++) {
            if (rst_interval > 0 && mcu_idx > 0 && (mcu_idx % rst_interval) == 0) {
                sc.bc = 0;
                sc.hit_marker = false;
                if (sc.pos + 2 <= sc.sz && sc.d[sc.pos] == 0xFF && (sc.d[sc.pos + 1] & 0xF8) == 0xD0)
                    sc.pos += 2;
                dc_pred[0] = dc_pred[1] = dc_pred[2] = 0;
            }

            for (int c = 0; c < ncomp; c++) {
                int nb = comp[c].hs * comp[c].vs;
                for (int b = 0; b < nb; b++) {
                    memset(coef, 0, sizeof coef);
                    int ssss = jhuff_dec(&sc, &ht[0][comp[c].td]);
                    if (ssss < 0) ssss = 0;
                    int diff = ssss ? jextend(jbits_get(&sc, ssss), ssss) : 0;
                    dc_pred[c] += diff;
                    coef[0] = dc_pred[c] * (int32_t)qt[comp[c].tq][0];

                    int k = 1;
                    while (k < 64) {
                        int rs = jhuff_dec(&sc, &ht[1][comp[c].ta]);
                        if (rs <= 0) break;         /* 0x00 = EOB */
                        int rrrr = rs >> 4, s = rs & 15;
                        if (s == 0) {
                            if (rrrr == 15) { k += 16; continue; }
                            break;
                        }
                        k += rrrr;
                        if (k >= 64) break;
                        int ac = jextend(jbits_get(&sc, s), s);
                        coef[jzigzag[k]] = ac * (int32_t)qt[comp[c].tq][k];
                        k++;
                    }
                    jidct_8x8(coef, plane[c][b]);
                }
            }

            jpeg_emit_mcu(px, w, h, mx, my, hmax, vmax, ncomp, hsv, vsv, plane);
        }
    }

    free(ht);
    if (inf) {
        inf->format = IMG_JPEG; inf->width = w; inf->height = h;
        inf->channels = ncomp; inf->format_name = "JPEG";
    }
    return px;
}

/* ============================================================================
 *  3. Windows Icon / Cursor (.ico / .cur) cozucu
 *     Gomulu PNG ya da basliksiz BITMAPINFOHEADER (XOR + AND alfa maskesi)
 * ============================================================================ */
static uint32_t *decode_ico(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 22 || rd16le(d) != 0) return 0;
    uint16_t itype = rd16le(d + 2), count = rd16le(d + 4);
    if ((itype != 1 && itype != 2) || count == 0 || count > 64) return 0;
    if (6 + (size_t)count * 16 > sz) return 0;

    int best = -1, best_score = -1;
    for (int i = 0; i < count; i++) {
        const uint8_t *e = d + 6 + (size_t)i * 16;
        int ew = e[0] ? e[0] : 256;
        int eh = e[1] ? e[1] : 256;
        int ebpp = rd16le(e + 6);
        uint32_t esz = rd32le(e + 8), eoff = rd32le(e + 12);
        if (esz < 40 || (size_t)eoff + esz > sz) continue;
        int score = ew * eh * 64 + (ebpp ? ebpp : 32);
        if (score > best_score) { best_score = score; best = i; }
    }
    if (best < 0) return 0;

    const uint8_t *ent = d + 6 + (size_t)best * 16;
    uint32_t esz = rd32le(ent + 8), eoff = rd32le(ent + 12);
    const uint8_t *p = d + eoff;

    /* Gomulu PNG simgesi mi? */
    if (esz >= 33 && p[0] == 137 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') {
        uint32_t *px = decode_png(p, esz, inf);
        if (px && inf) { inf->format = IMG_ICO; inf->format_name = "ICO (PNG)"; }
        return px;
    }

    uint32_t hsz = rd32le(p);
    if (hsz < 40 || hsz > esz - 4) return 0;
    int32_t w = (int32_t)rd32le(p + 4);
    int32_t h2 = (int32_t)rd32le(p + 8);
    uint16_t bpp = rd16le(p + 14);
    uint32_t comp = rd32le(p + 16);
    uint32_t clr_used = rd32le(p + 32);
    int h = (h2 < 0 ? -h2 : h2) / 2;
    if (w <= 0 || h <= 0 || w > 512 || h > 512 || comp != 0) return 0;
    if (bpp != 32 && bpp != 24 && bpp != 8 && bpp != 4 && bpp != 1) return 0;

    uint32_t ncolors = bpp <= 8 ? (clr_used ? clr_used : (1u << bpp)) : 0;
    size_t pal_off = hsz;
    size_t xor_off = pal_off + (size_t)ncolors * 4;
    size_t xor_stride = ((((size_t)w * bpp) + 31) / 32) * 4;
    size_t and_off = xor_off + xor_stride * (size_t)h;
    size_t and_stride = (((size_t)w + 31) / 32) * 4;
    if (xor_off + xor_stride * (size_t)h > esz) return 0;
    bool has_and = (and_off + and_stride * (size_t)h <= esz);

    uint32_t pal[256];
    memset(pal, 0, sizeof pal);
    for (uint32_t i = 0; i < ncolors && i < 256; i++) {
        const uint8_t *c = p + pal_off + (size_t)i * 4;
        pal[i] = RGB(c[2], c[1], c[0]);
    }

    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    const uint32_t checker_a = RGB(238, 238, 242), checker_b = RGB(210, 210, 216);

    for (int y = 0; y < h; y++) {
        int sy = h - 1 - y;
        const uint8_t *xr = p + xor_off + (size_t)sy * xor_stride;
        const uint8_t *ar = has_and ? (p + and_off + (size_t)sy * and_stride) : 0;
        uint32_t *dst = px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            uint32_t fg = 0;
            uint8_t alpha = 255;
            if (bpp == 32) {
                fg = RGB(xr[x * 4 + 2], xr[x * 4 + 1], xr[x * 4]);
                alpha = xr[x * 4 + 3];
            } else if (bpp == 24) {
                fg = RGB(xr[x * 3 + 2], xr[x * 3 + 1], xr[x * 3]);
            } else if (bpp == 8) {
                fg = pal[xr[x]];
            } else if (bpp == 4) {
                uint8_t nib = (x & 1) ? (xr[x >> 1] & 0x0F) : (xr[x >> 1] >> 4);
                fg = pal[nib];
            } else {
                uint8_t bit = (xr[x >> 3] >> (7 - (x & 7))) & 1;
                fg = pal[bit];
            }
            if (bpp < 32 && ar && ((ar[x >> 3] >> (7 - (x & 7))) & 1)) alpha = 0;
            uint32_t bg = matte_on ? matte_col : ((x >> 3) ^ (y >> 3)) & 1 ? checker_b : checker_a;
            dst[x] = alpha == 255 ? fg : gfx_mix(bg, fg, alpha);
        }
    }

    if (inf) {
        inf->format = IMG_ICO; inf->width = w; inf->height = h;
        inf->channels = 4; inf->format_name = "ICO";
    }
    return px;
}

/* ============================================================================
 *  4. QOI, BMP, PPM/PGM ve TGA cozuculer
 * ============================================================================ */
static uint32_t *decode_qoi(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 22 || memcmp(d, "qoif", 4) != 0) return 0;
    int w = (int)rd32be(d + 4), h = (int)rd32be(d + 8);
    uint8_t ch = d[12];
    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX || (ch != 3 && ch != 4)) return 0;

    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;

    uint8_t index[64][4];
    memset(index, 0, sizeof index);
    uint8_t r = 0, g = 0, b = 0, a = 255;
    size_t p = 14, end = sz - 8;
    int run = 0, total = w * h;

    for (int i = 0; i < total; i++) {
        if (run > 0) {
            run--;
        } else if (p < end) {
            uint8_t b1 = d[p++];
            if (b1 == 0xFE && p + 3 <= end) {
                r = d[p++]; g = d[p++]; b = d[p++];
            } else if (b1 == 0xFF && p + 4 <= end) {
                r = d[p++]; g = d[p++]; b = d[p++]; a = d[p++];
            } else if ((b1 & 0xC0) == 0x00) {
                r = index[b1][0]; g = index[b1][1]; b = index[b1][2]; a = index[b1][3];
            } else if ((b1 & 0xC0) == 0x40) {
                r = (uint8_t)(r + ((b1 >> 4) & 3) - 2);
                g = (uint8_t)(g + ((b1 >> 2) & 3) - 2);
                b = (uint8_t)(b + (b1 & 3) - 2);
            } else if ((b1 & 0xC0) == 0x80 && p < end) {
                uint8_t b2 = d[p++];
                int vg = (b1 & 0x3F) - 32;
                r = (uint8_t)(r + vg - 8 + ((b2 >> 4) & 0x0F));
                g = (uint8_t)(g + vg);
                b = (uint8_t)(b + vg - 8 + (b2 & 0x0F));
            } else if ((b1 & 0xC0) == 0xC0) {
                run = (b1 & 0x3F);
            }
            int hidx = (r * 3 + g * 5 + b * 7 + a * 11) & 63;
            index[hidx][0] = r; index[hidx][1] = g; index[hidx][2] = b; index[hidx][3] = a;
        }
        uint32_t fg = RGB(r, g, b);
        px[i] = a == 255 ? fg : gfx_mix(RGB(230, 230, 235), fg, a);
    }
    if (inf) {
        inf->format = IMG_QOI; inf->width = w; inf->height = h;
        inf->channels = ch; inf->format_name = "QOI";
    }
    return px;
}

static uint32_t *decode_bmp(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 54 || d[0] != 'B' || d[1] != 'M') return 0;
    uint32_t off = rd32le(d + 10);
    int32_t w = (int32_t)rd32le(d + 18), h = (int32_t)rd32le(d + 22);
    uint16_t bpp = rd16le(d + 28);
    uint32_t comp = rd32le(d + 30);
    bool top_down = h < 0;
    if (top_down) h = -h;
    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX || (bpp != 24 && bpp != 32) || comp != 0) return 0;
    size_t row_bytes = (((size_t)w * (bpp / 8)) + 3) & ~(size_t)3;
    if (off + row_bytes * (size_t)h > sz) return 0;

    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    for (int y = 0; y < h; y++) {
        int sy = top_down ? y : (h - 1 - y);
        const uint8_t *r = d + off + (size_t)sy * row_bytes;
        uint32_t *dst = px + (size_t)y * w;
        if (bpp == 24) {
            for (int x = 0; x < w; x++, r += 3) dst[x] = RGB(r[2], r[1], r[0]);
        } else {
            for (int x = 0; x < w; x++, r += 4) dst[x] = RGB(r[2], r[1], r[0]);
        }
    }
    if (inf) {
        inf->format = IMG_BMP; inf->width = w; inf->height = h;
        inf->channels = bpp / 8; inf->format_name = "BMP";
    }
    return px;
}

static uint32_t *decode_ppm(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 10 || d[0] != 'P' || (d[1] != '6' && d[1] != '5')) return 0;
    bool gray = d[1] == '5';
    size_t p = 2;
    int vals[3] = {0}, nv = 0;
    while (p < sz && nv < 3) {
        while (p < sz && (d[p] == ' ' || d[p] == '\n' || d[p] == '\r' || d[p] == '\t')) p++;
        if (p < sz && d[p] == '#') { while (p < sz && d[p] != '\n') p++; continue; }
        if (p >= sz || d[p] < '0' || d[p] > '9') return 0;
        int v = 0;
        while (p < sz && d[p] >= '0' && d[p] <= '9') v = v * 10 + (d[p++] - '0');
        vals[nv++] = v;
    }
    if (nv < 3 || p >= sz) return 0;
    p++;
    int w = vals[0], h = vals[1], ch = gray ? 1 : 3;
    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX || p + (size_t)w * h * ch > sz) return 0;
    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    const uint8_t *s = d + p;
    if (gray) {
        for (int i = 0; i < w * h; i++) { uint8_t g = *s++; px[i] = RGB(g, g, g); }
    } else {
        for (int i = 0; i < w * h; i++, s += 3) px[i] = RGB(s[0], s[1], s[2]);
    }
    if (inf) {
        inf->format = IMG_PPM; inf->width = w; inf->height = h;
        inf->channels = ch; inf->format_name = gray ? "PGM" : "PPM";
    }
    return px;
}

static uint32_t *decode_tga(const uint8_t *d, size_t sz, struct image_info *inf) {
    if (sz < 18) return 0;
    uint8_t id_len = d[0], cmap = d[1], itype = d[2], bpp = d[16], desc = d[17];
    if (cmap != 0 || (itype != 2 && itype != 10) || (bpp != 24 && bpp != 32)) return 0;
    int w = rd16le(d + 12), h = rd16le(d + 14);
    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_IMG_PIX) return 0;
    size_t p = 18 + id_len;
    if (p >= sz) return 0;
    int ch = bpp / 8;
    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    bool top_down = (desc & 0x20) != 0;
    int total = w * h, i = 0;

    if (itype == 2) {
        if (p + (size_t)total * ch > sz) { free(px); return 0; }
        for (int y = 0; y < h; y++) {
            int dy = top_down ? y : (h - 1 - y);
            uint32_t *row = px + (size_t)dy * w;
            for (int x = 0; x < w; x++, p += ch) row[x] = RGB(d[p + 2], d[p + 1], d[p]);
        }
    } else {
        while (i < total && p < sz) {
            uint8_t hdr = d[p++];
            int cnt = (hdr & 0x7F) + 1;
            if (hdr & 0x80) {
                if (p + ch > sz) break;
                uint32_t col = RGB(d[p + 2], d[p + 1], d[p]);
                p += ch;
                while (cnt-- && i < total) {
                    int y = i / w, x = i % w;
                    px[(size_t)(top_down ? y : (h - 1 - y)) * w + x] = col;
                    i++;
                }
            } else {
                while (cnt-- && i < total && p + ch <= sz) {
                    int y = i / w, x = i % w;
                    px[(size_t)(top_down ? y : (h - 1 - y)) * w + x] = RGB(d[p + 2], d[p + 1], d[p]);
                    p += ch;
                    i++;
                }
            }
        }
    }
    if (inf) {
        inf->format = IMG_TGA; inf->width = w; inf->height = h;
        inf->channels = ch; inf->format_name = "TGA";
    }
    return px;
}

uint32_t *codec_decode_image(const uint8_t *data, size_t size, struct image_info *info) {
    struct image_info dummy;
    if (!info) info = &dummy;
    memset(info, 0, sizeof *info);
    if (!data || size < 8) return 0;

    uint32_t *px = 0;
    if (size >= 8 && data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
        px = decode_png(data, size, info);
    else if (size >= 16 && data[0] == 0xFF && data[1] == 0xD8)
        px = decode_jpeg(data, size, info);
    else if (size >= 22 && data[0] == 0 && data[1] == 0 && (data[2] == 1 || data[2] == 2) && data[3] == 0)
        px = decode_ico(data, size, info);
    else if (size >= 14 && !memcmp(data, "qoif", 4))
        px = decode_qoi(data, size, info);
    else if (data[0] == 'B' && data[1] == 'M')
        px = decode_bmp(data, size, info);
    else if (data[0] == 'P' && (data[1] == '6' || data[1] == '5'))
        px = decode_ppm(data, size, info);
    else if (size >= 20 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4))
        return decode_webp(data, size, info);
    else if (size >= 13 && !memcmp(data, "GIF8", 4))
        return decode_gif(data, size, info);
    if (!px) px = decode_tga(data, size, info);
    return px;
}

uint32_t *codec_load_image(const char *path, struct image_info *info, uint64_t *file_bytes) {
    struct lum_stat st;
    if (stat(path, &st) < 0 || st.size == 0 || st.size > 16 * 1024 * 1024) return 0;
    if (file_bytes) *file_bytes = st.size;
    uint8_t *buf = malloc((size_t)st.size);
    if (!buf) return 0;
    int fd = open(path, O_RDONLY);
    long got = 0;
    while (fd >= 0 && got < (long)st.size) {
        long r = read(fd, buf + got, (size_t)st.size - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    if (fd >= 0) close(fd);
    uint32_t *px = got == (long)st.size ? codec_decode_image(buf, (size_t)got, info) : 0;
    free(buf);
    return px;
}

void codec_blit_bilinear(uint32_t *dst, int dst_pitch, int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                         int dx, int dy, int dw, int dh, const uint32_t *src, int sw, int sh) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    int x0 = dx > clip_x0 ? dx : clip_x0, x1 = dx + dw < clip_x1 ? dx + dw : clip_x1;
    int y0 = dy > clip_y0 ? dy : clip_y0, y1 = dy + dh < clip_y1 ? dy + dh : clip_y1;
    if (x1 <= x0 || y1 <= y0) return;

    int step_x = ((sw > 1 ? sw - 1 : 0) << 8) / (dw > 1 ? dw - 1 : 1);
    int step_y = ((sh > 1 ? sh - 1 : 0) << 8) / (dh > 1 ? dh - 1 : 1);

    for (int y = y0; y < y1; y++) {
        int syf = (y - dy) * step_y;
        int sy0 = syf >> 8, fy = syf & 255;
        int sy1 = sy0 + 1 < sh ? sy0 + 1 : sy0;
        const uint32_t *r0 = src + (size_t)sy0 * sw;
        const uint32_t *r1 = src + (size_t)sy1 * sw;
        uint32_t *out = dst + (size_t)y * dst_pitch;
        int sxf = (x0 - dx) * step_x;
        for (int x = x0; x < x1; x++, sxf += step_x) {
            int sx0 = sxf >> 8, fx = sxf & 255;
            int sx1 = sx0 + 1 < sw ? sx0 + 1 : sx0;
            uint32_t top = fx ? gfx_mix(r0[sx0], r0[sx1], fx) : r0[sx0];
            uint32_t bot = fx ? gfx_mix(r1[sx0], r1[sx1], fx) : r1[sx0];
            out[x] = fy ? gfx_mix(top, bot, fy) : top;
        }
    }
}

/* ============================================================================
 *  5. WAV (RIFF WAVE PCM) Ses Cozucu
 * ============================================================================ */
bool codec_decode_wav(const uint8_t *d, size_t sz, audio_t *out) {
    memset(out, 0, sizeof *out);
    if (!d || sz < 44 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) return false;

    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t *pcm_src = 0;
    uint32_t pcm_len = 0;

    size_t pos = 12;
    while (pos + 8 <= sz) {
        const uint8_t *id = d + pos;
        uint32_t clen = rd32le(d + pos + 4);
        if (pos + 8 + clen > sz) clen = (uint32_t)(sz - pos - 8);
        if (!memcmp(id, "fmt ", 4) && clen >= 16) {
            fmt  = rd16le(d + pos + 8);
            ch   = rd16le(d + pos + 10);
            rate = rd32le(d + pos + 12);
            bits = rd16le(d + pos + 22);
        } else if (!memcmp(id, "data", 4) && clen > 0) {
            pcm_src = d + pos + 8;
            pcm_len = clen;
            break;
        }
        pos += 8 + ((clen + 1u) & ~1u);
    }

    if (fmt != 1 || (ch != 1 && ch != 2) || rate < 4000 || rate > 96000 || !pcm_src || !pcm_len) return false;
    if (bits == 8 || bits == 16) {
        out->pcm = malloc(pcm_len);
        if (!out->pcm) return false;
        memcpy(out->pcm, pcm_src, pcm_len);
        out->bytes = pcm_len;
        out->bits = bits;
    } else if (bits == 24 || bits == 32) {
        uint32_t bpf = (uint32_t)(bits / 8);
        uint32_t nsamp = pcm_len / bpf;
        int16_t *dst16 = malloc((size_t)nsamp * 2);
        if (!dst16) return false;
        for (uint32_t i = 0; i < nsamp; i++) {
            const uint8_t *s = pcm_src + (size_t)i * bpf;
            dst16[i] = (int16_t)rd16le(s + (bpf - 2));
        }
        out->pcm = (uint8_t *)dst16;
        out->bytes = nsamp * 2;
        out->bits = 16;
    } else {
        return false;
    }
    out->rate = rate;
    out->channels = ch;
    out->owns_pcm = true;
    uint32_t frame_sz = (uint32_t)(ch * (out->bits / 8));
    out->duration_ms = (int)((uint64_t)(out->bytes / frame_sz) * 1000 / rate);
    return true;
}

bool codec_load_wav(const char *path, audio_t *out, uint64_t *file_bytes) {
    memset(out, 0, sizeof *out);
    struct lum_stat st;
    if (stat(path, &st) < 0 || st.size < 44 || st.size > 24 * 1024 * 1024) return false;
    if (file_bytes) *file_bytes = st.size;
    uint8_t *buf = malloc((size_t)st.size);
    if (!buf) return false;
    int fd = open(path, O_RDONLY);
    long got = 0;
    while (fd >= 0 && got < (long)st.size) {
        long r = read(fd, buf + got, (size_t)st.size - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    if (fd >= 0) close(fd);
    bool ok = got == (long)st.size && codec_decode_wav(buf, (size_t)got, out);
    free(buf);
    return ok;
}

void codec_audio_close(audio_t *a) {
    if (a->owns_pcm && a->pcm) free(a->pcm);
    memset(a, 0, sizeof *a);
}

/* ============================================================================
 *  6. Video Cozuculer: LMV1, RIFF AVI (DIB + MJPEG + Ses) ve ISO BMFF MP4
 * ============================================================================ */
static void decode_qoi_stream(const uint8_t *d, size_t max_len, uint32_t *out_px, int count) {
    uint8_t index[64][3];
    memset(index, 0, sizeof index);
    uint8_t r = 0, g = 0, b = 0;
    size_t p = 0;
    int run = 0;
    for (int i = 0; i < count; i++) {
        if (run > 0) {
            run--;
        } else if (p < max_len) {
            uint8_t b1 = d[p++];
            if (b1 == 0xFE && p + 3 <= max_len) {
                r = d[p++]; g = d[p++]; b = d[p++];
            } else if ((b1 & 0xC0) == 0x00) {
                r = index[b1][0]; g = index[b1][1]; b = index[b1][2];
            } else if ((b1 & 0xC0) == 0x40) {
                r = (uint8_t)(r + ((b1 >> 4) & 3) - 2);
                g = (uint8_t)(g + ((b1 >> 2) & 3) - 2);
                b = (uint8_t)(b + (b1 & 3) - 2);
            } else if ((b1 & 0xC0) == 0x80 && p < max_len) {
                uint8_t b2 = d[p++];
                int vg = (b1 & 0x3F) - 32;
                r = (uint8_t)(r + vg - 8 + ((b2 >> 4) & 0x0F));
                g = (uint8_t)(g + vg);
                b = (uint8_t)(b + vg - 8 + (b2 & 0x0F));
            } else if ((b1 & 0xC0) == 0xC0) {
                run = (b1 & 0x3F);
            }
            int hidx = (r * 3 + g * 5 + b * 7 + 255 * 11) & 63;
            index[hidx][0] = r; index[hidx][1] = g; index[hidx][2] = b;
        }
        out_px[i] = RGB(r, g, b);
    }
}

static void decode_lmv_frame(video_t *v, int idx) {
    if (idx < 0 || idx >= v->total_frames) return;
    size_t off = v->offsets[idx];
    size_t end = (idx + 1 < v->total_frames) ? v->offsets[idx + 1] : v->raw_size;
    if (off >= v->raw_size || end > v->raw_size || end <= off) return;
    const uint8_t *d = v->raw + off;
    size_t len = end - off;

    if (v->ftypes[idx] == 0) {
        decode_qoi_stream(d, len, v->canvas, v->width * v->height);
        return;
    }

    int bw = (v->width + 7) / 8, bh = (v->height + 7) / 8;
    int total_blk = bw * bh, bi = 0;
    size_t p = 0;
    while (bi < total_blk && p < len) {
        uint8_t cmd = d[p++];
        if (cmd < 0x80) {
            bi += (cmd + 1);
        } else if (cmd == 0x80 && p + 3 <= len) {
            uint32_t col = RGB(d[p], d[p + 1], d[p + 2]);
            p += 3;
            int bx = (bi % bw) * 8, by = (bi / bw) * 8;
            for (int dy = 0; dy < 8 && by + dy < v->height; dy++) {
                uint32_t *row = v->canvas + (size_t)(by + dy) * v->width + bx;
                for (int dx = 0; dx < 8 && bx + dx < v->width; dx++) row[dx] = col;
            }
            bi++;
        } else if (cmd == 0x81 && p + 2 <= len) {
            uint16_t clen = rd16le(d + p);
            p += 2;
            if (p + clen > len) break;
            uint32_t blk[64];
            decode_qoi_stream(d + p, clen, blk, 64);
            p += clen;
            int bx = (bi % bw) * 8, by = (bi / bw) * 8;
            for (int dy = 0; dy < 8 && by + dy < v->height; dy++) {
                uint32_t *row = v->canvas + (size_t)(by + dy) * v->width + bx;
                for (int dx = 0; dx < 8 && bx + dx < v->width; dx++) row[dx] = blk[dy * 8 + dx];
            }
            bi++;
        } else {
            break;
        }
    }
}

static bool open_lmv1(video_t *v, const uint8_t *d, size_t sz) {
    if (sz < 24 || memcmp(d, "LMV1", 4) != 0) return false;
    int w = rd16le(d + 4), h = rd16le(d + 6), fps = rd16le(d + 8), kint = rd16le(d + 10);
    int n = (int)rd32le(d + 12);
    if (w <= 0 || h <= 0 || w > 1280 || h > 720 || n <= 0 || n > 36000) return false;
    if (16 + (size_t)n * 5 > sz) return false;

    v->offsets = malloc((size_t)n * sizeof(uint32_t));
    v->ftypes = malloc((size_t)n);
    v->canvas = calloc((size_t)w * h, 4);
    if (!v->offsets || !v->ftypes || !v->canvas) {
        free(v->offsets); free(v->ftypes); free(v->canvas);
        return false;
    }
    for (int i = 0; i < n; i++) {
        v->offsets[i] = rd32le(d + 16 + (size_t)i * 5);
        v->ftypes[i] = d[16 + (size_t)i * 5 + 4];
    }
    v->kind = VID_LMV1;
    v->width = w; v->height = h;
    v->fps = fps > 0 ? fps : 24;
    v->key_interval = kint > 0 ? kint : 16;
    v->total_frames = n;
    v->cur_frame = 0;
    v->codec_name = "LMV1 (I/P Makroblok)";
    return true;
}

static bool open_avi(video_t *v, const uint8_t *d, size_t sz) {
    if (sz < 64 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "AVI ", 4) != 0) return false;
    int w = 0, h = 0, fps = 24, bpp = 24, subfmt = 0;
    uint32_t *offs = malloc(4096 * sizeof(uint32_t));
    uint32_t *szs  = malloc(4096 * sizeof(uint32_t));
    if (!offs || !szs) { free(offs); free(szs); return false; }
    int nframes = 0;
    int cur_stream = 0; /* 1=vids, 2=auds */
    uint32_t arate = 0, abytes = 0, acap = 0;
    int ach = 0, abits = 0;
    uint8_t *apcm = 0;

    size_t pos = 12;
    while (pos + 8 <= sz) {
        const uint8_t *id = d + pos;
        uint32_t clen = rd32le(d + pos + 4);
        if (!memcmp(id, "LIST", 4) && pos + 12 <= sz) {
            pos += 12;
            continue;
        }
        if (!memcmp(id, "avih", 4) && clen >= 40 && pos + 8 + clen <= sz) {
            uint32_t usec = rd32le(d + pos + 8);
            if (usec > 0) fps = (int)(1000000u / usec);
            w = (int)rd32le(d + pos + 8 + 32);
            h = (int)rd32le(d + pos + 8 + 36);
        } else if (!memcmp(id, "strh", 4) && clen >= 8 && pos + 8 + clen <= sz) {
            if (!memcmp(d + pos + 8, "vids", 4)) cur_stream = 1;
            else if (!memcmp(d + pos + 8, "auds", 4)) cur_stream = 2;
        } else if (!memcmp(id, "strf", 4) && pos + 8 + clen <= sz) {
            if (cur_stream == 1 && clen >= 28) {
                int sw = (int)rd32le(d + pos + 8 + 4), sh = (int)rd32le(d + pos + 8 + 8);
                uint16_t sbpp = rd16le(d + pos + 8 + 14);
                const uint8_t *cc = d + pos + 8 + 16;
                if (sw > 0 && sh != 0) { w = sw; h = sh < 0 ? -sh : sh; }
                if (!memcmp(cc, "MJPG", 4) || !memcmp(cc, "mjpg", 4) || !memcmp(cc, "jpeg", 4)) subfmt = 1;
                else if (sbpp == 24 || sbpp == 32) bpp = sbpp;
            } else if (cur_stream == 2 && clen >= 16 && rd16le(d + pos + 8) == 1) {
                ach = rd16le(d + pos + 10);
                arate = rd32le(d + pos + 12);
                abits = rd16le(d + pos + 22);
            }
        } else if ((!memcmp(id, "00dc", 4) || !memcmp(id, "00db", 4)) && clen > 0 && pos + 8 + clen <= sz && nframes < 4096) {
            if (clen >= 4 && d[pos + 8] == 0xFF && d[pos + 9] == 0xD8) subfmt = 1;
            offs[nframes] = (uint32_t)(pos + 8);
            szs[nframes] = clen;
            nframes++;
        } else if ((!memcmp(id, "01wb", 4) || !memcmp(id, "00wb", 4)) && clen > 0 && pos + 8 + clen <= sz && arate > 0) {
            if (abytes + clen > acap) {
                uint32_t ncap = acap ? acap * 2 : 65536;
                if (ncap < abytes + clen) ncap = abytes + clen + 32768;
                uint8_t *np = realloc(apcm, ncap);
                if (np) { apcm = np; acap = ncap; }
            }
            if (apcm && abytes + clen <= acap) {
                memcpy(apcm + abytes, d + pos + 8, clen);
                abytes += clen;
            }
        }
        pos += 8 + ((clen + 1) & ~1u);
    }
    if (w <= 0 || h <= 0 || nframes == 0) { free(offs); free(szs); free(apcm); return false; }
    v->offsets = malloc((size_t)nframes * sizeof(uint32_t));
    v->sizes   = malloc((size_t)nframes * sizeof(uint32_t));
    v->ftypes  = calloc((size_t)nframes, 1);
    v->canvas  = calloc((size_t)w * h, 4);
    if (!v->offsets || !v->sizes || !v->ftypes || !v->canvas) {
        free(offs); free(szs); free(apcm);
        free(v->offsets); free(v->sizes); free(v->ftypes); free(v->canvas);
        return false;
    }
    memcpy(v->offsets, offs, (size_t)nframes * sizeof(uint32_t));
    memcpy(v->sizes, szs, (size_t)nframes * sizeof(uint32_t));
    free(offs); free(szs);
    v->kind = VID_AVI;
    v->subfmt = subfmt;
    v->width = w; v->height = h;
    v->fps = fps > 0 && fps <= 120 ? fps : 24;
    v->key_interval = bpp;
    v->total_frames = nframes;
    v->cur_frame = 0;
    v->codec_name = subfmt == 1 ? "RIFF AVI (MJPEG)" : "RIFF AVI (DIB)";
    if (apcm && abytes > 0 && (ach == 1 || ach == 2) && (abits == 8 || abits == 16)) {
        v->audio_pcm = apcm; v->audio_bytes = abytes;
        v->audio_rate = arate; v->audio_channels = ach; v->audio_bits = abits;
    } else {
        free(apcm);
    }
    return true;
}

/* ---------------- ISO BMFF (.mp4 / .mov) kapsayici cozucusu ---------------- */
struct mp4_track {
    int      kind;          /* 1 = vide, 2 = soun */
    uint32_t timescale;
    uint32_t sample_delta;
    int      width, height;
    int      subfmt;        /* 1 = MJPEG, 2 = PNG, 3 = RAW24 */
    uint32_t arate;
    int      ach, abits, abe;
    uint32_t fixed_sz, nsamples;
    const uint8_t *stsz_tbl;
    uint32_t nstsc;
    const uint8_t *stsc_tbl;
    uint32_t nchunks;
    const uint8_t *stco_tbl;
    bool     co64;
};

static void mp4_walk_stbl(const uint8_t *d, size_t start, size_t end, struct mp4_track *t) {
    size_t p = start;
    while (p + 8 <= end) {
        uint32_t bsz = rd32be(d + p);
        const uint8_t *bt = d + p + 4;
        if (bsz < 8 || p + bsz > end) break;
        const uint8_t *body = d + p + 8;
        size_t blen = bsz - 8;

        if (!memcmp(bt, "stsd", 4) && blen >= 16) {
            uint32_t esz = rd32be(body + 8);
            const uint8_t *efmt = body + 12;
            if (esz >= 16 && 8 + esz <= blen) {
                if (!memcmp(efmt, "jpeg", 4) || !memcmp(efmt, "mjpa", 4) || !memcmp(efmt, "MJPG", 4)) {
                    t->kind = 1; t->subfmt = 1;
                } else if (!memcmp(efmt, "png ", 4)) {
                    t->kind = 1; t->subfmt = 2;
                } else if (!memcmp(efmt, "raw ", 4) && esz >= 86) {
                    t->kind = 1; t->subfmt = 3;
                } else if (!memcmp(efmt, "sowt", 4) || !memcmp(efmt, "lpcm", 4)) {
                    t->kind = 2; t->abe = 0;
                } else if (!memcmp(efmt, "twos", 4)) {
                    t->kind = 2; t->abe = 1;
                }
                if (t->kind == 1 && esz >= 36) {
                    t->width  = rd16be(body + 8 + 32);
                    t->height = rd16be(body + 8 + 34);
                } else if (t->kind == 2 && esz >= 36) {
                    t->ach   = rd16be(body + 8 + 24);
                    t->abits = rd16be(body + 8 + 26);
                    t->arate = rd32be(body + 8 + 32) >> 16;
                }
            }
        } else if (!memcmp(bt, "stts", 4) && blen >= 16) {
            if (rd32be(body + 4) >= 1) t->sample_delta = rd32be(body + 12);
        } else if (!memcmp(bt, "stsz", 4) && blen >= 12) {
            t->fixed_sz = rd32be(body + 4);
            t->nsamples = rd32be(body + 8);
            if (t->fixed_sz == 0 && blen >= 12 + (size_t)t->nsamples * 4)
                t->stsz_tbl = body + 12;
        } else if (!memcmp(bt, "stsc", 4) && blen >= 8) {
            t->nstsc = rd32be(body + 4);
            if (blen >= 8 + (size_t)t->nstsc * 12) t->stsc_tbl = body + 8;
        } else if (!memcmp(bt, "stco", 4) && blen >= 8) {
            t->nchunks = rd32be(body + 4);
            if (blen >= 8 + (size_t)t->nchunks * 4) { t->stco_tbl = body + 8; t->co64 = false; }
        } else if (!memcmp(bt, "co64", 4) && blen >= 8) {
            t->nchunks = rd32be(body + 4);
            if (blen >= 8 + (size_t)t->nchunks * 8) { t->stco_tbl = body + 8; t->co64 = true; }
        }
        p += bsz;
    }
}

static void mp4_walk_trak(const uint8_t *d, size_t start, size_t end, struct mp4_track *t) {
    size_t p = start;
    while (p + 8 <= end) {
        uint32_t bsz = rd32be(d + p);
        const uint8_t *bt = d + p + 4;
        if (bsz < 8 || p + bsz > end) break;
        if (!memcmp(bt, "mdia", 4) || !memcmp(bt, "minf", 4)) {
            mp4_walk_trak(d, p + 8, p + bsz, t);
        } else if (!memcmp(bt, "mdhd", 4) && bsz >= 24) {
            uint8_t ver = d[p + 8];
            t->timescale = ver == 1 && bsz >= 32 ? rd32be(d + p + 28) : rd32be(d + p + 20);
        } else if (!memcmp(bt, "hdlr", 4) && bsz >= 20) {
            const uint8_t *ht = d + p + 16;
            if (!memcmp(ht, "vide", 4)) t->kind = 1;
            else if (!memcmp(ht, "soun", 4)) t->kind = 2;
        } else if (!memcmp(bt, "stbl", 4)) {
            mp4_walk_stbl(d, p + 8, p + bsz, t);
        }
        p += bsz;
    }
}

static bool mp4_expand_samples(const struct mp4_track *t, size_t file_sz, uint32_t **out_offs, uint32_t **out_szs, uint32_t *out_n) {
    if (!t->stco_tbl || !t->stsc_tbl || !t->nchunks || !t->nstsc || !t->nsamples || t->nsamples > 36000) return false;
    uint32_t *offs = malloc((size_t)t->nsamples * 4);
    uint32_t *szs  = malloc((size_t)t->nsamples * 4);
    if (!offs || !szs) { free(offs); free(szs); return false; }

    uint32_t sidx = 0, stsc_i = 0;
    for (uint32_t ch = 1; ch <= t->nchunks && sidx < t->nsamples; ch++) {
        while (stsc_i + 1 < t->nstsc && rd32be(t->stsc_tbl + (size_t)(stsc_i + 1) * 12) <= ch)
            stsc_i++;
        uint32_t spc = rd32be(t->stsc_tbl + (size_t)stsc_i * 12 + 4);
        uint64_t coff = t->co64 ? (((uint64_t)rd32be(t->stco_tbl + (size_t)(ch - 1) * 8) << 32) | rd32be(t->stco_tbl + (size_t)(ch - 1) * 8 + 4))
                                : (uint64_t)rd32be(t->stco_tbl + (size_t)(ch - 1) * 4);
        for (uint32_t k = 0; k < spc && sidx < t->nsamples; k++) {
            uint32_t ssz = t->fixed_sz ? t->fixed_sz : (t->stsz_tbl ? rd32be(t->stsz_tbl + (size_t)sidx * 4) : 0);
            if (!ssz || coff + ssz > file_sz) { free(offs); free(szs); return false; }
            offs[sidx] = (uint32_t)coff;
            szs[sidx]  = ssz;
            coff += ssz;
            sidx++;
        }
    }
    if (sidx == 0) { free(offs); free(szs); return false; }
    *out_offs = offs;
    *out_szs  = szs;
    *out_n    = sidx;
    return true;
}

static bool open_mp4(video_t *v, const uint8_t *d, size_t sz) {
    if (sz < 32) return false;
    if (memcmp(d + 4, "ftyp", 4) != 0 && memcmp(d + 4, "moov", 4) != 0 && memcmp(d + 4, "mdat", 4) != 0)
        return false;

    struct mp4_track vt, at;
    memset(&vt, 0, sizeof vt);
    memset(&at, 0, sizeof at);

    size_t pos = 0;
    while (pos + 8 <= sz) {
        uint64_t bsz = rd32be(d + pos);
        const uint8_t *bt = d + pos + 4;
        size_t hdr = 8;
        if (bsz == 1 && pos + 16 <= sz) {
            bsz = ((uint64_t)rd32be(d + pos + 8) << 32) | rd32be(d + pos + 12);
            hdr = 16;
        } else if (bsz == 0) {
            bsz = sz - pos;
        }
        if (bsz < hdr || pos + bsz > sz) break;

        if (!memcmp(bt, "moov", 4)) {
            size_t mp = pos + hdr, mend = pos + (size_t)bsz;
            while (mp + 8 <= mend) {
                uint32_t tsz = rd32be(d + mp);
                if (tsz < 8 || mp + tsz > mend) break;
                if (!memcmp(d + mp + 4, "trak", 4)) {
                    struct mp4_track tmp;
                    memset(&tmp, 0, sizeof tmp);
                    mp4_walk_trak(d, mp + 8, mp + tsz, &tmp);
                    if (tmp.kind == 1 && tmp.subfmt != 0 && !vt.kind) vt = tmp;
                    else if (tmp.kind == 2 && tmp.arate > 0 && !at.kind) at = tmp;
                }
                mp += tsz;
            }
        }
        pos += (size_t)bsz;
    }

    if (!vt.kind || vt.width <= 0 || vt.height <= 0 || (int64_t)vt.width * vt.height > MAX_IMG_PIX)
        return false;

    uint32_t nframes = 0;
    if (!mp4_expand_samples(&vt, sz, &v->offsets, &v->sizes, &nframes)) return false;

    v->ftypes = calloc(nframes, 1);
    v->canvas = calloc((size_t)vt.width * vt.height, 4);
    if (!v->ftypes || !v->canvas) {
        free(v->offsets); free(v->sizes); free(v->ftypes); free(v->canvas);
        return false;
    }

    int fps = (vt.timescale > 0 && vt.sample_delta > 0) ? (int)((vt.timescale + vt.sample_delta / 2) / vt.sample_delta) : 24;
    v->kind = VID_MP4;
    v->subfmt = vt.subfmt;
    v->width = vt.width;
    v->height = vt.height;
    v->fps = (fps > 0 && fps <= 120) ? fps : 24;
    v->key_interval = 1;
    v->total_frames = (int)nframes;
    v->cur_frame = 0;
    v->codec_name = vt.subfmt == 1 ? "MP4 (MJPEG)" : vt.subfmt == 2 ? "MP4 (PNG)" : "MP4 (RAW24)";

    /* Gomulu PCM ses izi varsa birlestir */
    if (at.kind == 2 && (at.ach == 1 || at.ach == 2) && (at.abits == 8 || at.abits == 16) && at.stco_tbl && at.stsc_tbl) {
        uint32_t bps = (uint32_t)(at.ach * (at.abits / 8));
        uint64_t total_b = (uint64_t)at.nsamples * (at.fixed_sz ? (at.fixed_sz > bps ? at.fixed_sz : bps) : bps);
        if (total_b > 0 && total_b <= 12 * 1024 * 1024) {
            uint8_t *apcm = malloc((size_t)total_b);
            if (apcm) {
                size_t wr = 0;
                uint32_t sidx = 0, stsc_i = 0;
                for (uint32_t ch = 1; ch <= at.nchunks && sidx < at.nsamples; ch++) {
                    while (stsc_i + 1 < at.nstsc && rd32be(at.stsc_tbl + (size_t)(stsc_i + 1) * 12) <= ch)
                        stsc_i++;
                    uint32_t spc = rd32be(at.stsc_tbl + (size_t)stsc_i * 12 + 4);
                    uint64_t coff = at.co64 ? (((uint64_t)rd32be(at.stco_tbl + (size_t)(ch - 1) * 8) << 32) | rd32be(at.stco_tbl + (size_t)(ch - 1) * 8 + 4))
                                            : (uint64_t)rd32be(at.stco_tbl + (size_t)(ch - 1) * 4);
                    uint32_t cbytes = spc * bps;
                    if (coff + cbytes <= sz && wr + cbytes <= total_b) {
                        memcpy(apcm + wr, d + coff, cbytes);
                        wr += cbytes;
                    }
                    sidx += spc;
                }
                if (at.abe && at.abits == 16) {
                    for (size_t i = 0; i + 1 < wr; i += 2) {
                        uint8_t t = apcm[i]; apcm[i] = apcm[i + 1]; apcm[i + 1] = t;
                    }
                }
                if (wr > 0) {
                    v->audio_pcm = apcm;
                    v->audio_bytes = (uint32_t)wr;
                    v->audio_rate = at.arate;
                    v->audio_channels = at.ach;
                    v->audio_bits = at.abits;
                } else {
                    free(apcm);
                }
            }
        }
    }
    return true;
}

bool codec_video_open_mem(video_t *v, const uint8_t *data, size_t size, bool take_ownership) {
    memset(v, 0, sizeof *v);
    v->raw = data;
    v->raw_size = size;
    v->owns_raw = take_ownership;
    if (open_lmv1(v, data, size) || open_avi(v, data, size) || open_mp4(v, data, size)) return true;
    if (take_ownership) free((void *)data);
    memset(v, 0, sizeof *v);
    return false;
}

bool codec_video_open_file(video_t *v, const char *path, uint64_t *file_bytes) {
    memset(v, 0, sizeof *v);
    struct lum_stat st;
    if (stat(path, &st) < 0 || st.size < 24 || st.size > 32 * 1024 * 1024) return false;
    if (file_bytes) *file_bytes = st.size;
    uint8_t *buf = malloc((size_t)st.size);
    if (!buf) return false;
    int fd = open(path, O_RDONLY);
    long got = 0;
    while (fd >= 0 && got < (long)st.size) {
        long r = read(fd, buf + got, (size_t)st.size - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    if (fd >= 0) close(fd);
    if (got != (long)st.size) { free(buf); return false; }
    return codec_video_open_mem(v, buf, (size_t)got, true);
}

static void decode_compressed_frame(video_t *v, int idx) {
    size_t off = v->offsets[idx];
    size_t fsz = v->sizes ? v->sizes[idx] : 0;
    if (!fsz || off + fsz > v->raw_size) return;
    if (v->subfmt == 3) {
        if (fsz < (size_t)v->width * v->height * 3) return;
        const uint8_t *s = v->raw + off;
        for (int i = 0; i < v->width * v->height; i++, s += 3)
            v->canvas[i] = RGB(s[0], s[1], s[2]);
        return;
    }
    struct image_info inf;
    uint32_t *px = v->subfmt == 1 ? decode_jpeg(v->raw + off, fsz, &inf) : decode_png(v->raw + off, fsz, &inf);
    if (!px) return;
    if (inf.width == v->width && inf.height == v->height) {
        memcpy(v->canvas, px, (size_t)v->width * v->height * 4);
    } else {
        codec_blit_bilinear(v->canvas, v->width, 0, 0, v->width, v->height,
                            0, 0, v->width, v->height, px, inf.width, inf.height);
    }
    free(px);
}

static void decode_avi_frame(video_t *v, int idx) {
    if (v->subfmt == 1) { decode_compressed_frame(v, idx); return; }
    int bpp = v->key_interval;
    size_t row_bytes = (((size_t)v->width * (bpp / 8)) + 3) & ~(size_t)3;
    size_t off = v->offsets[idx];
    if (off + row_bytes * (size_t)v->height > v->raw_size) return;
    for (int y = 0; y < v->height; y++) {
        const uint8_t *r = v->raw + off + (size_t)(v->height - 1 - y) * row_bytes;
        uint32_t *dst = v->canvas + (size_t)y * v->width;
        if (bpp == 24) {
            for (int x = 0; x < v->width; x++, r += 3) dst[x] = RGB(r[2], r[1], r[0]);
        } else {
            for (int x = 0; x < v->width; x++, r += 4) dst[x] = RGB(r[2], r[1], r[0]);
        }
    }
}

bool codec_video_next_frame(video_t *v) {
    if (!v->canvas || v->cur_frame >= v->total_frames) return false;
    if (v->kind == VID_LMV1) decode_lmv_frame(v, v->cur_frame);
    else if (v->kind == VID_AVI) decode_avi_frame(v, v->cur_frame);
    else if (v->kind == VID_MP4) decode_compressed_frame(v, v->cur_frame);
    v->cur_frame++;
    return true;
}

bool codec_video_seek(video_t *v, int frame_idx) {
    if (!v->canvas || v->total_frames <= 0) return false;
    if (frame_idx < 0) frame_idx = 0;
    if (frame_idx >= v->total_frames) frame_idx = v->total_frames - 1;
    if (v->kind == VID_AVI || v->kind == VID_MP4) {
        v->cur_frame = frame_idx;
        return codec_video_next_frame(v);
    }
    int kf = frame_idx;
    while (kf > 0 && v->ftypes[kf] != 0) kf--;
    for (int f = kf; f <= frame_idx; f++) decode_lmv_frame(v, f);
    v->cur_frame = frame_idx + 1;
    return true;
}

void codec_video_close(video_t *v) {
    if (v->owns_raw && v->raw) free((void *)v->raw);
    free(v->offsets);
    free(v->sizes);
    free(v->ftypes);
    free(v->canvas);
    free(v->audio_pcm);
    memset(v, 0, sizeof *v);
}
