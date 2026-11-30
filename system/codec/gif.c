/* GIF87a/89a cozucu: ilk kare, LZW, yerel/genel palet, gecme (interlace),
 * saydam renk (zemin rengiyle karistirilir). */
#include "codec.h"
#include "lum.h"
#include "gfx.h"

void codec_matte_get(bool *on, uint32_t *col);

uint32_t *decode_gif(const uint8_t *d, size_t n, struct image_info *inf) {
    if (n < 13 || memcmp(d, "GIF8", 4)) return 0;
    int W = d[6] | d[7] << 8, H = d[8] | d[9] << 8;
    if (W <= 0 || H <= 0 || (int64_t)W * H > 2048 * 2048) return 0;
    uint32_t gpal[256], lpal[256];
    int gsize = 0;
    size_t p = 13;
    if (d[10] & 0x80) {
        gsize = 2 << (d[10] & 7);
        if (p + (size_t)gsize * 3 > n) return 0;
        for (int i = 0; i < gsize; i++) gpal[i] = RGB(d[p + i * 3], d[p + i * 3 + 1], d[p + i * 3 + 2]);
        p += (size_t)gsize * 3;
    }
    bool on;
    uint32_t matte;
    codec_matte_get(&on, &matte);
    if (!on) matte = RGB(255, 255, 255);
    int transparent = -1;
    uint32_t *px = malloc((size_t)W * H * 4);
    if (!px) return 0;
    for (size_t i = 0; i < (size_t)W * H; i++) px[i] = matte;
    while (p < n) {
        uint8_t t = d[p++];
        if (t == 0x3B) break;                                   /* son */
        if (t == 0x21) {                                        /* uzanti */
            if (p >= n) break;
            uint8_t lab = d[p++];
            if (lab == 0xF9 && p + 5 < n && d[p] >= 4 && (d[p + 1] & 1)) transparent = d[p + 4];
            while (p < n && d[p]) p += d[p] + 1;
            p++;
            continue;
        }
        if (t != 0x2C || p + 9 > n) break;
        int fx = d[p] | d[p + 1] << 8, fy = d[p + 2] | d[p + 3] << 8, fw = d[p + 4] | d[p + 5] << 8, fh = d[p + 6] | d[p + 7] << 8;
        uint8_t fl = d[p + 8];
        p += 9;
        uint32_t *pal = gpal;
        int psize = gsize;
        if (fl & 0x80) {
            psize = 2 << (fl & 7);
            if (p + (size_t)psize * 3 > n) break;
            for (int i = 0; i < psize; i++) lpal[i] = RGB(d[p + i * 3], d[p + i * 3 + 1], d[p + i * 3 + 2]);
            pal = lpal;
            p += (size_t)psize * 3;
        }
        bool interlace = fl & 0x40;
        if (p >= n) break;
        int minc = d[p++];
        if (minc < 2 || minc > 8) break;
        /* alt bloklari birlestir */
        size_t q = p, total = 0;
        while (q < n && d[q]) { total += d[q]; q += d[q] + 1; }
        uint8_t *data = malloc(total + 4);
        if (!data) break;
        size_t o = 0;
        for (q = p; q < n && d[q];) { size_t k = d[q]; if (q + 1 + k > n) k = n - q - 1; memcpy(data + o, d + q + 1, k); o += k; q += d[q] + 1; }
        p = q + 1;
        /* LZW */
        static uint16_t prefix[4096];
        static uint8_t suffix[4096], stack[4097];
        int clear = 1 << minc, eoi = clear + 1, next = eoi + 1, csize = minc + 1, old = -1;
        uint8_t first = 0;
        uint32_t bits = 0;
        int nb = 0;
        size_t bp = 0;
        int x = 0, y = 0, pass = 0;
        static const int istart[4] = {0, 4, 2, 1}, istep[4] = {8, 8, 4, 2};
        long count = 0, maxc = (long)fw * fh;
        for (int i = 0; i < clear; i++) { prefix[i] = 0xFFFF; suffix[i] = (uint8_t)i; }
        while (count < maxc) {
            while (nb < csize && bp < o) { bits |= (uint32_t)data[bp++] << nb; nb += 8; }
            if (nb < csize) break;
            int code = (int)(bits & ((1u << csize) - 1));
            bits >>= csize;
            nb -= csize;
            if (code == clear) { next = eoi + 1; csize = minc + 1; old = -1; continue; }
            if (code == eoi) break;
            int sp = 0, c = code;
            if (old < 0) {
                if (code >= clear) break;
                stack[sp++] = (uint8_t)code;
                first = (uint8_t)code;
            } else {
                if (code >= next) { stack[sp++] = first; c = old; }
                while (c >= clear && sp < 4096) { stack[sp++] = suffix[c]; c = prefix[c]; }
                stack[sp++] = (uint8_t)c;
                first = (uint8_t)c;
                if (next < 4096) { prefix[next] = (uint16_t)old; suffix[next] = first; next++; if (next == (1 << csize) && csize < 12) csize++; }
            }
            old = code;
            while (sp > 0 && count < maxc) {
                int idx = stack[--sp];
                int gx = fx + x, gy = fy + y;
                if (gx < W && gy < H && idx < psize && idx != transparent) px[gy * W + gx] = pal[idx];
                count++;
                if (++x >= fw) {
                    x = 0;
                    if (interlace) {
                        y += istep[pass];
                        while (y >= fh && pass < 3) { pass++; y = istart[pass]; }
                    } else y++;
                }
            }
        }
        free(data);
        break;                                                  /* yalnizca ilk kare */
    }
    if (inf) { inf->format = IMG_GIF; inf->width = W; inf->height = H; inf->channels = 3; inf->format_name = "GIF"; }
    return px;
}
