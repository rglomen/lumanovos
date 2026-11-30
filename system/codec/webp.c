/* =============================================================================
 *  WebP cozucu: RIFF/WEBP kapsayicisi + VP8 (kayipli, anahtar kare) RFC 6386
 *    bool cozucu, cerceve basligi, segmentler, kuantalama, token olasiliklari,
 *    katsayi cozme, ters WHT + IDCT, 16x16 / 4x4 / kroma kestirimi,
 *    normal + basit dongu suzgeci, YUV 4:2:0 -> RGB (BT.601).
 *  VP8X genisletilmis bicim: VP8 parcasi bulunur; ALPH (ham) saydamlik matla
 *  karistirilir. VP8L (kayipsiz) webp_lossless.c'dedir.
 * ============================================================================= */
#include "codec.h"
#include "lum.h"
#include "gfx.h"
#include "vp8_tables.h"

#define MAX_WEBP_PIX (2048 * 2048)

uint32_t *decode_webp_lossless(const uint8_t *d, size_t n, int *w, int *h);
void codec_matte_get(bool *on, uint32_t *col);
uint8_t *webp_decode_alpha(const uint8_t *d, size_t n, int w, int h);

/* ------------------------------------------------------------ bool cozucu */
struct bd { const uint8_t *p, *e; uint32_t value; int range, bits; };

static void bd_init(struct bd *b, const uint8_t *p, size_t n) {
    b->p = p; b->e = p + n;
    b->value = 0;
    for (int i = 0; i < 2; i++) b->value = (b->value << 8) | (b->p < b->e ? *b->p++ : 0);
    b->range = 255;
    b->bits = 0;
}

static inline int bd_bool(struct bd *b, int prob) {
    uint32_t split = 1 + (((uint32_t)(b->range - 1) * (uint32_t)prob) >> 8);
    uint32_t big = split << 8;
    int r;
    if (b->value >= big) { r = 1; b->range -= (int)split; b->value -= big; }
    else { r = 0; b->range = (int)split; }
    while (b->range < 128) {
        b->value <<= 1;
        b->range <<= 1;
        if (++b->bits == 8) { b->bits = 0; b->value |= b->p < b->e ? *b->p++ : 0; }
    }
    return r;
}

static int bd_lit(struct bd *b, int n) { int v = 0; while (n--) v = (v << 1) | bd_bool(b, 128); return v; }
static int bd_signed(struct bd *b, int n) { int v = bd_lit(b, n); return bd_bool(b, 128) ? -v : v; }
static int bd_opt_signed(struct bd *b, int n) { return bd_bool(b, 128) ? bd_signed(b, n) : 0; }

/* ------------------------------------------------------------ sabitler */
enum { DC_PRED, V_PRED, H_PRED, TM_PRED, B_PRED };
enum { B_DC, B_TM, B_VE, B_HE, B_LD, B_RD, B_VR, B_VL, B_HD, B_HU };
static const int8_t kf_ymode_tree[8] = {-B_PRED, 2, 4, 6, -DC_PRED, -V_PRED, -H_PRED, -TM_PRED};
static const uint8_t kf_ymode_prob[4] = {145, 156, 163, 128};
static const int8_t uv_mode_tree[6] = {-DC_PRED, 2, -V_PRED, 4, -H_PRED, -TM_PRED};
static const uint8_t kf_uv_mode_prob[3] = {142, 114, 183};
static const int8_t bmode_tree[18] = {-B_DC, 2, -B_TM, 4, -B_VE, 6, 8, 12, -B_HE, 10, -B_RD, -B_VR, -B_LD, 14, -B_VL, 16, -B_HD, -B_HU};
static const uint8_t zigzag[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const uint8_t bands[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};
static const uint8_t pcat3[] = {173, 148, 140, 0}, pcat4[] = {176, 155, 140, 135, 0},
                     pcat5[] = {180, 157, 141, 134, 130, 0}, pcat6[] = {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0};

static int tree_read(struct bd *b, const int8_t *t, const uint8_t *p) {
    int i = 0;
    while ((i = t[i + bd_bool(b, p[i >> 1])]) > 0) {}
    return -i;
}

/* ------------------------------------------------------------ cozucu durumu */
struct vp8 {
    int w, h, mbw, mbh;
    uint8_t *y, *u, *v;                 /* kenarliklari olan duzlemler */
    int ys, uvs;                        /* satir adimi */
    uint8_t coef[4][8][3][11];
    int seg_on, seg_map_upd, seg_abs;
    int8_t seg_q[4], seg_lf[4];
    uint8_t seg_prob[3];
    int filter_type, lf_level, sharp, lf_delta_on;
    int8_t ref_delta[4], mode_delta[4];
    int skip_on, skip_prob;
    int dq[4][3][2];                    /* segment, [y1 y2 uv], [dc ac] */
    int nparts;
    struct bd parts[8];
    /* baglamlar */
    uint8_t *nz_top;                    /* MB basina 9 bit: 4 Y, 2 U, 2 V, Y2 */
    uint8_t *bmode_top;                 /* her 4x4 sutun icin ust alt-blok kipi */
};

static inline uint8_t clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }

/* ------------------------------------------------------------ ters donusumler */
static void iwht(const int16_t in[16], int16_t out[16]) {
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a1 = in[i] + in[12 + i], b1 = in[4 + i] + in[8 + i];
        int c1 = in[4 + i] - in[8 + i], d1 = in[i] - in[12 + i];
        t[i] = a1 + b1; t[4 + i] = c1 + d1; t[8 + i] = a1 - b1; t[12 + i] = d1 - c1;
    }
    for (int i = 0; i < 4; i++) {
        int a1 = t[4 * i] + t[4 * i + 3], b1 = t[4 * i + 1] + t[4 * i + 2];
        int c1 = t[4 * i + 1] - t[4 * i + 2], d1 = t[4 * i] - t[4 * i + 3];
        out[16 * 0 + 4 * i + 0] = (int16_t)((a1 + b1 + 3) >> 3);
        out[4 * i + 1] = (int16_t)((c1 + d1 + 3) >> 3);
        out[4 * i + 2] = (int16_t)((a1 - b1 + 3) >> 3);
        out[4 * i + 3] = (int16_t)((d1 - c1 + 3) >> 3);
    }
}

static void idct_add(const int16_t in[16], uint8_t *dst, int stride) {
    static const int c1k = 20091, s1k = 35468;
    int t[16];
    for (int i = 0; i < 4; i++) {
        int ip0 = in[i], ip4 = in[4 + i], ip8 = in[8 + i], ip12 = in[12 + i];
        int a1 = ip0 + ip8, b1 = ip0 - ip8;
        int c = ((ip4 * s1k) >> 16) - (ip12 + ((ip12 * c1k) >> 16));
        int d = (ip4 + ((ip4 * c1k) >> 16)) + ((ip12 * s1k) >> 16);
        t[i] = a1 + d; t[12 + i] = a1 - d; t[4 + i] = b1 + c; t[8 + i] = b1 - c;
    }
    for (int i = 0; i < 4; i++) {
        int *r = t + 4 * i;
        int a1 = r[0] + r[2], b1 = r[0] - r[2];
        int c = ((r[1] * s1k) >> 16) - (r[3] + ((r[3] * c1k) >> 16));
        int d = (r[1] + ((r[1] * c1k) >> 16)) + ((r[3] * s1k) >> 16);
        uint8_t *o = dst + i * stride;
        o[0] = clip8(o[0] + ((a1 + d + 4) >> 3));
        o[3] = clip8(o[3] + ((a1 - d + 4) >> 3));
        o[1] = clip8(o[1] + ((b1 + c + 4) >> 3));
        o[2] = clip8(o[2] + ((b1 - c + 4) >> 3));
    }
}

/* ------------------------------------------------------------ katsayilar */
/* donus: blokta sifir olmayan katsayi var mi */
static int read_coefs(struct bd *b, uint8_t prob[8][3][11], int ctx, int first, const int dq[2], int16_t out[16]) {
    int i = first;
    const uint8_t *p = prob[bands[i]][ctx];
    if (!bd_bool(b, p[0])) return 0;
    for (;;) {
        while (!bd_bool(b, p[1])) {                         /* DCT_0 */
            if (++i == 16) return 1;
            p = prob[bands[i]][0];
        }
        int v, nctx;
        if (!bd_bool(b, p[2])) { v = 1; nctx = 1; }
        else {
            if (!bd_bool(b, p[3])) {
                if (!bd_bool(b, p[4])) v = 2;
                else v = 3 + bd_bool(b, p[5]);
            } else if (!bd_bool(b, p[6])) {
                if (!bd_bool(b, p[7])) v = 5 + bd_bool(b, 159);
                else { v = 7 + 2 * bd_bool(b, 165); v += bd_bool(b, 145); }
            } else {
                const uint8_t *pc;
                int base;
                if (!bd_bool(b, p[8])) {
                    if (!bd_bool(b, p[9])) { pc = pcat3; base = 11; } else { pc = pcat4; base = 19; }
                } else {
                    if (!bd_bool(b, p[10])) { pc = pcat5; base = 35; } else { pc = pcat6; base = 67; }
                }
                int e = 0;
                while (*pc) e = (e << 1) | bd_bool(b, *pc++);
                v = base + e;
            }
            nctx = 2;
        }
        if (bd_bool(b, 128)) v = -v;
        out[zigzag[i]] = (int16_t)(v * dq[i > 0]);
        if (++i == 16) return 1;
        p = prob[bands[i]][nctx];
        if (!bd_bool(b, p[0])) return 1;                    /* EOB */
    }
}

/* ------------------------------------------------------------ kestirim */
#define AVG2(a, b) (((a) + (b) + 1) >> 1)
#define AVG3(a, b, c) (((a) + 2 * (b) + (c) + 2) >> 2)

/* top[-1] = sol ust, top[0..7] = ust + ust sag, left[0..3] */
static void pred4(uint8_t *dst, int s, int mode, const uint8_t *top, const uint8_t *left) {
    int X = top[-1], A = top[0], B = top[1], C = top[2], D = top[3], E = top[4], F = top[5], G = top[6], H = top[7];
    int I = left[0], J = left[1], K = left[2], L = left[3];
#define P(x, y) dst[(y) * s + (x)]
    switch (mode) {
    case B_DC: {
        int v = (A + B + C + D + I + J + K + L + 4) >> 3;
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) P(x, y) = (uint8_t)v;
        break;
    }
    case B_TM:
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) P(x, y) = clip8(left[y] + top[x] - X);
        break;
    case B_VE: {
        uint8_t v[4] = {(uint8_t)AVG3(X, A, B), (uint8_t)AVG3(A, B, C), (uint8_t)AVG3(B, C, D), (uint8_t)AVG3(C, D, E)};
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) P(x, y) = v[x];
        break;
    }
    case B_HE: {
        uint8_t v[4] = {(uint8_t)AVG3(X, I, J), (uint8_t)AVG3(I, J, K), (uint8_t)AVG3(J, K, L), (uint8_t)AVG3(K, L, L)};
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) P(x, y) = v[y];
        break;
    }
    case B_LD:
        P(0, 0) = AVG3(A, B, C);
        P(1, 0) = P(0, 1) = AVG3(B, C, D);
        P(2, 0) = P(1, 1) = P(0, 2) = AVG3(C, D, E);
        P(3, 0) = P(2, 1) = P(1, 2) = P(0, 3) = AVG3(D, E, F);
        P(3, 1) = P(2, 2) = P(1, 3) = AVG3(E, F, G);
        P(3, 2) = P(2, 3) = AVG3(F, G, H);
        P(3, 3) = AVG3(G, H, H);
        break;
    case B_RD:
        P(0, 3) = AVG3(J, K, L);
        P(1, 3) = P(0, 2) = AVG3(I, J, K);
        P(2, 3) = P(1, 2) = P(0, 1) = AVG3(X, I, J);
        P(3, 3) = P(2, 2) = P(1, 1) = P(0, 0) = AVG3(A, X, I);
        P(3, 2) = P(2, 1) = P(1, 0) = AVG3(B, A, X);
        P(3, 1) = P(2, 0) = AVG3(C, B, A);
        P(3, 0) = AVG3(D, C, B);
        break;
    case B_VR:
        P(0, 0) = P(1, 2) = AVG2(X, A);
        P(1, 0) = P(2, 2) = AVG2(A, B);
        P(2, 0) = P(3, 2) = AVG2(B, C);
        P(3, 0) = AVG2(C, D);
        P(0, 3) = AVG3(K, J, I);
        P(0, 2) = AVG3(J, I, X);
        P(0, 1) = P(1, 3) = AVG3(I, X, A);
        P(1, 1) = P(2, 3) = AVG3(X, A, B);
        P(2, 1) = P(3, 3) = AVG3(A, B, C);
        P(3, 1) = AVG3(B, C, D);
        break;
    case B_VL:
        P(0, 0) = AVG2(A, B);
        P(1, 0) = P(0, 2) = AVG2(B, C);
        P(2, 0) = P(1, 2) = AVG2(C, D);
        P(3, 0) = P(2, 2) = AVG2(D, E);
        P(0, 1) = AVG3(A, B, C);
        P(1, 1) = P(0, 3) = AVG3(B, C, D);
        P(2, 1) = P(1, 3) = AVG3(C, D, E);
        P(3, 1) = P(2, 3) = AVG3(D, E, F);
        P(3, 2) = AVG3(E, F, G);
        P(3, 3) = AVG3(F, G, H);
        break;
    case B_HD:
        P(0, 0) = P(2, 1) = AVG2(I, X);
        P(0, 1) = P(2, 2) = AVG2(J, I);
        P(0, 2) = P(2, 3) = AVG2(K, J);
        P(0, 3) = AVG2(L, K);
        P(3, 0) = AVG3(A, B, C);
        P(2, 0) = AVG3(X, A, B);
        P(1, 0) = P(3, 1) = AVG3(I, X, A);
        P(1, 1) = P(3, 2) = AVG3(J, I, X);
        P(1, 2) = P(3, 3) = AVG3(K, J, I);
        P(1, 3) = AVG3(L, K, J);
        break;
    default: /* B_HU */
        P(0, 0) = AVG2(I, J);
        P(2, 0) = P(0, 1) = AVG2(J, K);
        P(2, 1) = P(0, 2) = AVG2(K, L);
        P(1, 0) = AVG3(I, J, K);
        P(3, 0) = P(1, 1) = AVG3(J, K, L);
        P(3, 1) = P(1, 2) = AVG3(K, L, L);
        P(3, 2) = P(2, 2) = P(0, 3) = P(1, 3) = P(2, 3) = P(3, 3) = (uint8_t)L;
        break;
    }
#undef P
}

/* 16x16 ya da 8x8: dst'in ustu ve solu kenarlik pikselleri (zaten 127/129 ile dolu) */
static void pred_block(uint8_t *dst, int s, int n, int mode, int have_top, int have_left) {
    const uint8_t *top = dst - s;
    if (mode == DC_PRED) {
        int sum = 0, sh = n == 16 ? 3 : 2;
        int v;
        if (have_top && have_left) {
            for (int i = 0; i < n; i++) sum += top[i] + dst[i * s - 1];
            v = (sum + n) >> (sh + 2);
        } else if (have_top) {
            for (int i = 0; i < n; i++) sum += top[i];
            v = (sum + n / 2) >> (sh + 1);
        } else if (have_left) {
            for (int i = 0; i < n; i++) sum += dst[i * s - 1];
            v = (sum + n / 2) >> (sh + 1);
        } else v = 128;
        for (int y = 0; y < n; y++) memset(dst + y * s, v, (size_t)n);
    } else if (mode == V_PRED) {
        for (int y = 0; y < n; y++) memcpy(dst + y * s, top, (size_t)n);
    } else if (mode == H_PRED) {
        for (int y = 0; y < n; y++) memset(dst + y * s, dst[y * s - 1], (size_t)n);
    } else {
        int p = top[-1];
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) dst[y * s + x] = clip8(dst[y * s - 1] + top[x] - p);
    }
}

/* ------------------------------------------------------------ dongu suzgeci */
static inline int s8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static inline int u2s(int v) { return v - 128; }
static inline uint8_t s2u(int v) { return (uint8_t)(s8(v) + 128); }
static inline int iabs(int v) { return v < 0 ? -v : v; }

static void filter_common(uint8_t *p, int st, int outer) {
    int p1 = u2s(p[-2 * st]), p0 = u2s(p[-st]), q0 = u2s(p[0]), q1 = u2s(p[st]);
    int a = s8((outer ? s8(p1 - q1) : 0) + 3 * (q0 - p0));
    int f1 = s8(a + 4) >> 3, f2 = s8(a + 3) >> 3;
    p[0] = s2u(q0 - f1);
    p[-st] = s2u(p0 + f2);
}

static void filter_simple(uint8_t *p, int st, int lim) {
    if (iabs(p[-st] - p[0]) * 2 + (iabs(p[-2 * st] - p[st]) >> 1) <= lim) filter_common(p, st, 1);
}

static inline bool filter_ok(const uint8_t *p, int st, int I, int E) {
    int p3 = p[-4 * st], p2 = p[-3 * st], p1 = p[-2 * st], p0 = p[-st], q0 = p[0], q1 = p[st], q2 = p[2 * st], q3 = p[3 * st];
    return iabs(p0 - q0) * 2 + (iabs(p1 - q1) >> 1) <= E && iabs(p3 - p2) <= I && iabs(p2 - p1) <= I &&
           iabs(p1 - p0) <= I && iabs(q3 - q2) <= I && iabs(q2 - q1) <= I && iabs(q1 - q0) <= I;
}

static inline bool hev(const uint8_t *p, int st, int t) {
    return iabs(p[-2 * st] - p[-st]) > t || iabs(p[st] - p[0]) > t;
}

/* st: kenara dik adim, along: kenar boyunca adim */
static void filter_mb_edge(uint8_t *p, int st, int along, int n, int I, int E, int T) {
    for (int i = 0; i < n; i++, p += along) {
        if (!filter_ok(p, st, I, E)) continue;
        if (hev(p, st, T)) { filter_common(p, st, 1); continue; }
        int p2 = u2s(p[-3 * st]), p1 = u2s(p[-2 * st]), p0 = u2s(p[-st]), q0 = u2s(p[0]), q1 = u2s(p[st]), q2 = u2s(p[2 * st]);
        int w = s8(s8(p1 - q1) + 3 * (q0 - p0));
        int a = s8((27 * w + 63) >> 7);
        p[0] = s2u(q0 - a); p[-st] = s2u(p0 + a);
        a = s8((18 * w + 63) >> 7);
        p[st] = s2u(q1 - a); p[-2 * st] = s2u(p1 + a);
        a = s8((9 * w + 63) >> 7);
        p[2 * st] = s2u(q2 - a); p[-3 * st] = s2u(p2 + a);
    }
}

static void filter_inner_edge(uint8_t *p, int st, int along, int n, int I, int E, int T) {
    for (int i = 0; i < n; i++, p += along) {
        if (!filter_ok(p, st, I, E)) continue;
        int h = hev(p, st, T);
        int p1 = u2s(p[-2 * st]), p0 = u2s(p[-st]), q0 = u2s(p[0]), q1 = u2s(p[st]);
        int a = s8((h ? s8(p1 - q1) : 0) + 3 * (q0 - p0));
        int f1 = s8(a + 4) >> 3, f2 = s8(a + 3) >> 3;
        p[0] = s2u(q0 - f1);
        p[-st] = s2u(p0 + f2);
        if (!h) {
            a = (f1 + 1) >> 1;
            p[st] = s2u(q1 - a);
            p[-2 * st] = s2u(p1 + a);
        }
    }
}

/* ------------------------------------------------------------ cerceve */
static void parse_quant(struct vp8 *v, struct bd *b) {
    int q = bd_lit(b, 7);
    int ydc = bd_opt_signed(b, 4), y2dc = bd_opt_signed(b, 4), y2ac = bd_opt_signed(b, 4);
    int uvdc = bd_opt_signed(b, 4), uvac = bd_opt_signed(b, 4);
    for (int s = 0; s < 4; s++) {
        int qs = q;
        if (v->seg_on) qs = v->seg_abs ? v->seg_q[s] : q + v->seg_q[s];
#define QI(x) ((x) < 0 ? 0 : (x) > 127 ? 127 : (x))
        v->dq[s][0][0] = vp8_dc_q[QI(qs + ydc)];
        v->dq[s][0][1] = vp8_ac_q[QI(qs)];
        v->dq[s][1][0] = vp8_dc_q[QI(qs + y2dc)] * 2;
        v->dq[s][1][1] = vp8_ac_q[QI(qs + y2ac)] * 155 / 100;
        if (v->dq[s][1][1] < 8) v->dq[s][1][1] = 8;
        v->dq[s][2][0] = vp8_dc_q[QI(qs + uvdc)];
        if (v->dq[s][2][0] > 132) v->dq[s][2][0] = 132;
        v->dq[s][2][1] = vp8_ac_q[QI(qs + uvac)];
#undef QI
        if (!v->seg_on) { for (int k = 1; k < 4; k++) memcpy(v->dq[k], v->dq[0], sizeof v->dq[0]); break; }
    }
}

static uint32_t *decode_vp8(const uint8_t *d, size_t n, int *ow, int *oh, uint8_t **yuv_out) {
    if (n < 10) return 0;
    uint32_t tag = d[0] | d[1] << 8 | d[2] << 16;
    if (tag & 1) return 0;                                      /* anahtar kare degil */
    uint32_t p0 = tag >> 5;
    if (d[3] != 0x9d || d[4] != 0x01 || d[5] != 0x2a) return 0;
    int w = (d[6] | d[7] << 8) & 0x3FFF, h = (d[8] | d[9] << 8) & 0x3FFF;
    if (w <= 0 || h <= 0 || (int64_t)w * h > MAX_WEBP_PIX || 10 + p0 > n) return 0;
    struct vp8 *v = malloc(sizeof *v);
    if (!v) return 0;
    memset(v, 0, sizeof *v);
    v->w = w; v->h = h;
    v->mbw = (w + 15) / 16; v->mbh = (h + 15) / 16;
    struct bd hb;
    bd_init(&hb, d + 10, p0);
    struct bd *b = &hb;
    bd_lit(b, 1);                                               /* renk uzayi */
    bd_lit(b, 1);                                               /* kirpma */
    v->seg_on = bd_lit(b, 1);
    v->seg_prob[0] = v->seg_prob[1] = v->seg_prob[2] = 255;
    if (v->seg_on) {
        v->seg_map_upd = bd_lit(b, 1);
        int upd_data = bd_lit(b, 1);
        if (upd_data) {
            v->seg_abs = bd_lit(b, 1);
            for (int i = 0; i < 4; i++) v->seg_q[i] = (int8_t)bd_opt_signed(b, 7);
            for (int i = 0; i < 4; i++) v->seg_lf[i] = (int8_t)bd_opt_signed(b, 6);
        }
        if (v->seg_map_upd) for (int i = 0; i < 3; i++) v->seg_prob[i] = (uint8_t)(bd_lit(b, 1) ? bd_lit(b, 8) : 255);
    }
    v->filter_type = bd_lit(b, 1);
    v->lf_level = bd_lit(b, 6);
    v->sharp = bd_lit(b, 3);
    v->lf_delta_on = bd_lit(b, 1);
    if (v->lf_delta_on && bd_lit(b, 1)) {
        for (int i = 0; i < 4; i++) if (bd_lit(b, 1)) v->ref_delta[i] = (int8_t)bd_signed(b, 6);
        for (int i = 0; i < 4; i++) if (bd_lit(b, 1)) v->mode_delta[i] = (int8_t)bd_signed(b, 6);
    }
    v->nparts = 1 << bd_lit(b, 2);
    /* belirtec bolumleri */
    const uint8_t *pp = d + 10 + p0;
    size_t left = n - 10 - p0;
    size_t hdr = (size_t)(v->nparts - 1) * 3;
    if (left < hdr) { free(v); return 0; }
    const uint8_t *pd = pp + hdr;
    size_t remain = left - hdr;
    for (int i = 0; i < v->nparts; i++) {
        size_t sz = remain;
        if (i < v->nparts - 1) {
            sz = pp[i * 3] | pp[i * 3 + 1] << 8 | pp[i * 3 + 2] << 16;
            if (sz > remain) sz = remain;
        }
        bd_init(&v->parts[i], pd, sz);
        pd += sz;
        remain -= sz;
    }
    parse_quant(v, b);
    bd_lit(b, 1);                                               /* refresh_entropy_probs */
    memcpy(v->coef, vp8_coef_default, sizeof v->coef);
    for (int i = 0; i < 4; i++) for (int j = 0; j < 8; j++) for (int k = 0; k < 3; k++) for (int l = 0; l < 11; l++)
        if (bd_bool(b, vp8_coef_update[i][j][k][l])) v->coef[i][j][k][l] = (uint8_t)bd_lit(b, 8);
    v->skip_on = bd_lit(b, 1);
    v->skip_prob = v->skip_on ? bd_lit(b, 8) : 0;

    /* duzlemler: 1 piksel sol kenar + 1 satir ust kenar (+4 sag ust icin) */
    v->ys = v->mbw * 16 + 1 + 20;
    v->uvs = v->mbw * 8 + 1 + 8;
    size_t ysz = (size_t)v->ys * (v->mbh * 16 + 1), uvsz = (size_t)v->uvs * (v->mbh * 8 + 1);
    uint8_t *mem = malloc(ysz + 2 * uvsz);
    v->nz_top = malloc((size_t)v->mbw * 9 + 9);
    v->bmode_top = malloc((size_t)v->mbw * 4 + 4);
    uint8_t *mbinfo = malloc((size_t)v->mbw * v->mbh * 2);      /* filtre seviyesi + ic kenar bayragi */
    if (!mem || !v->nz_top || !v->bmode_top || !mbinfo) { free(mem); free(v->nz_top); free(v->bmode_top); free(mbinfo); free(v); return 0; }
    v->y = mem + v->ys + 1;
    v->u = mem + ysz + v->uvs + 1;
    v->v = mem + ysz + uvsz + v->uvs + 1;
    memset(mem, 127, ysz + 2 * uvsz);
    memset(v->nz_top, 0, (size_t)v->mbw * 9 + 9);
    memset(v->bmode_top, B_DC, (size_t)v->mbw * 4 + 4);

    int16_t coeffs[25][16];
    for (int my = 0; my < v->mbh; my++) {
        struct bd *tb = &v->parts[my & (v->nparts - 1)];
        uint8_t nz_left[9] = {0};
        uint8_t bmode_left[4] = {B_DC, B_DC, B_DC, B_DC};
        for (int mx = 0; mx < v->mbw; mx++) {
            /* ---- MB basligi */
            int seg = 0;
            if (v->seg_on && v->seg_map_upd)
                seg = !bd_bool(b, v->seg_prob[0]) ? bd_bool(b, v->seg_prob[1]) : 2 + bd_bool(b, v->seg_prob[2]);
            int skip = v->skip_on ? bd_bool(b, v->skip_prob) : 0;
            int ymode = tree_read(b, kf_ymode_tree, kf_ymode_prob);
            uint8_t bm[16];
            uint8_t *btop = v->bmode_top + mx * 4;
            if (ymode == B_PRED) {
                for (int i = 0; i < 16; i++) {
                    int above = i < 4 ? btop[i] : bm[i - 4];
                    int lft = (i & 3) ? bm[i - 1] : bmode_left[i >> 2];
                    bm[i] = (uint8_t)tree_read(b, bmode_tree, vp8_kf_bmode_prob[above][lft]);
                }
            } else {
                int im = ymode == DC_PRED ? B_DC : ymode == V_PRED ? B_VE : ymode == H_PRED ? B_HE : B_TM;
                memset(bm, im, 16);
            }
            for (int i = 0; i < 4; i++) { btop[i] = bm[12 + i]; bmode_left[i] = bm[i * 4 + 3]; }
            int uvmode = tree_read(b, uv_mode_tree, kf_uv_mode_prob);

            /* ---- katsayilar */
            memset(coeffs, 0, sizeof coeffs);
            uint8_t *nzt = v->nz_top + mx * 9;
            uint32_t nzmask = 0;
            if (!skip) {
                const int(*dq)[2] = v->dq[seg];
                int first = 0;
                if (ymode != B_PRED) {
                    int16_t y2[16] = {0};
                    int ctx = nzt[8] + nz_left[8];
                    int nz = read_coefs(tb, v->coef[1], ctx, 0, dq[1], y2);
                    nzt[8] = nz_left[8] = (uint8_t)nz;
                    int16_t dc[16];
                    iwht(y2, dc);
                    for (int i = 0; i < 16; i++) { coeffs[i][0] = dc[i]; if (dc[i]) nzmask |= 1u << i; }
                    first = 1;
                }
                int ytype = ymode != B_PRED ? 0 : 3;
                for (int by = 0; by < 4; by++)
                    for (int bx = 0; bx < 4; bx++) {
                        int i = by * 4 + bx;
                        int ctx = nzt[bx] + nz_left[by];
                        int nz = read_coefs(tb, v->coef[ytype], ctx, first, dq[0], coeffs[i]);
                        nzt[bx] = nz_left[by] = (uint8_t)nz;
                        if (nz) nzmask |= 1u << i;
                    }
                for (int pl = 0; pl < 2; pl++)
                    for (int by = 0; by < 2; by++)
                        for (int bx = 0; bx < 2; bx++) {
                            int i = 16 + pl * 4 + by * 2 + bx;
                            int ctx = nzt[4 + pl * 2 + bx] + nz_left[4 + pl * 2 + by];
                            int nz = read_coefs(tb, v->coef[2], ctx, 0, dq[2], coeffs[i]);
                            nzt[4 + pl * 2 + bx] = nz_left[4 + pl * 2 + by] = (uint8_t)nz;
                            if (nz) nzmask |= 1u << i;
                        }
            } else {
                for (int i = 0; i < 8; i++) nzt[i] = nz_left[i] = 0;
                if (ymode != B_PRED) nzt[8] = nz_left[8] = 0;
            }

            /* ---- yeniden yapilandirma */
            uint8_t *ydst = v->y + my * 16 * v->ys + mx * 16;
            uint8_t *udst = v->u + my * 8 * v->uvs + mx * 8, *vdst = v->v + my * 8 * v->uvs + mx * 8;
            /* kenarlar: sol sutun 129 (sol kenarda), ust satir 127 (ilk satirda) */
            if (mx == 0) {
                for (int j = -1; j < 16; j++) ydst[j * v->ys - 1] = (uint8_t)(j < 0 && my == 0 ? 127 : 129);
                for (int j = -1; j < 8; j++) { udst[j * v->uvs - 1] = vdst[j * v->uvs - 1] = (uint8_t)(j < 0 && my == 0 ? 127 : 129); }
            }
            if (ymode == B_PRED) {
                uint8_t top_right[4];
                const uint8_t *above = ydst - v->ys;
                if (my == 0) memset(top_right, 127, 4);
                else if (mx == v->mbw - 1) memset(top_right, above[15], 4);
                else memcpy(top_right, above + 16, 4);
                for (int i = 0; i < 16; i++) {
                    int bx = i & 3, by = i >> 2;
                    uint8_t *dst = ydst + by * 4 * v->ys + bx * 4;
                    uint8_t topbuf[9], lft[4];
                    topbuf[0] = dst[-v->ys - 1];
                    memcpy(topbuf + 1, dst - v->ys, 4);
                    if (bx < 3) {
                        if (by == 0) memcpy(topbuf + 5, dst - v->ys + 4, 4);
                        else memcpy(topbuf + 5, dst - v->ys + 4, 4);
                    } else memcpy(topbuf + 5, top_right, 4);
                    for (int k = 0; k < 4; k++) lft[k] = dst[k * v->ys - 1];
                    pred4(dst, v->ys, bm[i], topbuf + 1, lft);
                    if (nzmask & (1u << i)) idct_add(coeffs[i], dst, v->ys);
                }
            } else {
                pred_block(ydst, v->ys, 16, ymode, my > 0, mx > 0);
                for (int i = 0; i < 16; i++)
                    if (nzmask & (1u << i)) idct_add(coeffs[i], ydst + (i >> 2) * 4 * v->ys + (i & 3) * 4, v->ys);
            }
            pred_block(udst, v->uvs, 8, uvmode, my > 0, mx > 0);
            pred_block(vdst, v->uvs, 8, uvmode, my > 0, mx > 0);
            for (int i = 0; i < 4; i++) {
                if (nzmask & (1u << (16 + i))) idct_add(coeffs[16 + i], udst + (i >> 1) * 4 * v->uvs + (i & 1) * 4, v->uvs);
                if (nzmask & (1u << (20 + i))) idct_add(coeffs[20 + i], vdst + (i >> 1) * 4 * v->uvs + (i & 1) * 4, v->uvs);
            }
            /* sag ust ornekler icin: bir sonraki satirda kullanilacak satir zaten duzlemde */
            int lvl = v->lf_level;
            if (v->seg_on) lvl = v->seg_abs ? v->seg_lf[seg] : lvl + v->seg_lf[seg];
            if (v->lf_delta_on) { lvl += v->ref_delta[0]; if (ymode == B_PRED) lvl += v->mode_delta[0]; }
            if (lvl < 0) lvl = 0;
            if (lvl > 63) lvl = 63;
            mbinfo[(my * v->mbw + mx) * 2] = (uint8_t)lvl;
            mbinfo[(my * v->mbw + mx) * 2 + 1] = (uint8_t)(ymode == B_PRED || nzmask);
        }
        /* sonraki satir icin sag kenar dolgusu (sag ust ornekleri) */
        uint8_t *lastrow = v->y + (my * 16 + 15) * v->ys;
        memset(lastrow + v->mbw * 16, lastrow[v->mbw * 16 - 1], 4);
    }

    /* ---- dongu suzgeci (tum cerceve, MB sirasiyla) */
    if (v->lf_level) {
        for (int my = 0; my < v->mbh; my++)
            for (int mx = 0; mx < v->mbw; mx++) {
                int lvl = mbinfo[(my * v->mbw + mx) * 2], inner = mbinfo[(my * v->mbw + mx) * 2 + 1];
                if (!lvl) continue;
                int il = lvl;
                if (v->sharp) { il >>= v->sharp > 4 ? 2 : 1; if (il > 9 - v->sharp) il = 9 - v->sharp; }
                if (il < 1) il = 1;
                int hevt = lvl >= 40 ? 2 : lvl >= 15 ? 1 : 0;
                int mbe = (lvl + 2) * 2 + il, sbe = lvl * 2 + il;
                uint8_t *yp = v->y + my * 16 * v->ys + mx * 16;
                uint8_t *up = v->u + my * 8 * v->uvs + mx * 8, *vp = v->v + my * 8 * v->uvs + mx * 8;
                if (v->filter_type) {                           /* basit suzgec: yalnizca parlaklik */
                    if (mx > 0) for (int i = 0; i < 16; i++) filter_simple(yp + i * v->ys, 1, mbe);
                    if (inner) for (int x = 4; x < 16; x += 4) for (int i = 0; i < 16; i++) filter_simple(yp + i * v->ys + x, 1, sbe);
                    if (my > 0) for (int i = 0; i < 16; i++) filter_simple(yp + i, v->ys, mbe);
                    if (inner) for (int y = 4; y < 16; y += 4) for (int i = 0; i < 16; i++) filter_simple(yp + y * v->ys + i, v->ys, sbe);
                    continue;
                }
                if (mx > 0) {
                    filter_mb_edge(yp, 1, v->ys, 16, il, mbe, hevt);
                    filter_mb_edge(up, 1, v->uvs, 8, il, mbe, hevt);
                    filter_mb_edge(vp, 1, v->uvs, 8, il, mbe, hevt);
                }
                if (inner) {
                    for (int x = 4; x < 16; x += 4) filter_inner_edge(yp + x, 1, v->ys, 16, il, sbe, hevt);
                    filter_inner_edge(up + 4, 1, v->uvs, 8, il, sbe, hevt);
                    filter_inner_edge(vp + 4, 1, v->uvs, 8, il, sbe, hevt);
                }
                if (my > 0) {
                    filter_mb_edge(yp, v->ys, 1, 16, il, mbe, hevt);
                    filter_mb_edge(up, v->uvs, 1, 8, il, mbe, hevt);
                    filter_mb_edge(vp, v->uvs, 1, 8, il, mbe, hevt);
                }
                if (inner) {
                    for (int y = 4; y < 16; y += 4) filter_inner_edge(yp + y * v->ys, v->ys, 1, 16, il, sbe, hevt);
                    filter_inner_edge(up + 4 * v->uvs, v->uvs, 1, 8, il, sbe, hevt);
                    filter_inner_edge(vp + 4 * v->uvs, v->uvs, 1, 8, il, sbe, hevt);
                }
            }
    }

    /* ---- YUV 4:2:0 -> RGB */
    uint32_t *px = malloc((size_t)w * h * 4);
    if (px) {
        for (int y = 0; y < h; y++) {
            const uint8_t *yr = v->y + y * v->ys, *ur = v->u + (y >> 1) * v->uvs, *vr = v->v + (y >> 1) * v->uvs;
            uint32_t *o = px + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                int C = (yr[x] - 16) * 298, D = ur[x >> 1] - 128, E = vr[x >> 1] - 128;
                o[x] = RGB(clip8((C + 409 * E + 128) >> 8), clip8((C - 100 * D - 208 * E + 128) >> 8), clip8((C + 516 * D + 128) >> 8));
            }
        }
    }
    (void)yuv_out;
    free(mem); free(v->nz_top); free(v->bmode_top); free(mbinfo); free(v);
    *ow = w; *oh = h;
    return px;
}

/* ------------------------------------------------------------ RIFF kapsayicisi */
static uint32_t rd32le(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

uint32_t *decode_webp(const uint8_t *d, size_t n, struct image_info *inf) {
    if (n < 20 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WEBP", 4)) return 0;
    const uint8_t *vp8 = 0, *vp8l = 0, *alph = 0;
    size_t vp8n = 0, vp8ln = 0, alphn = 0;
    for (size_t o = 12; o + 8 <= n;) {
        uint32_t sz = rd32le(d + o + 4);
        const uint8_t *body = d + o + 8;
        if (o + 8 + sz > n) sz = (uint32_t)(n - o - 8);
        if (!memcmp(d + o, "VP8 ", 4)) { vp8 = body; vp8n = sz; }
        else if (!memcmp(d + o, "VP8L", 4)) { vp8l = body; vp8ln = sz; }
        else if (!memcmp(d + o, "ALPH", 4)) { alph = body; alphn = sz; }
        o += 8 + sz + (sz & 1);
    }
    int w = 0, h = 0;
    uint32_t *px = 0;
    if (vp8) {
        px = decode_vp8(vp8, vp8n, &w, &h, 0);
        /* saydamlik: ALPH (ham veya VP8L sikistirmali); zemine karistir */
        uint8_t *am = (px && alph) ? webp_decode_alpha(alph, alphn, w, h) : 0;
        if (am) {
            bool on;
            uint32_t mc;
            codec_matte_get(&on, &mc);
            if (!on) mc = RGB(255, 255, 255);
            for (size_t i = 0; i < (size_t)w * h; i++) px[i] = gfx_mix(mc, px[i], am[i]);
            free(am);
        }
    } else if (vp8l) {
        px = decode_webp_lossless(vp8l, vp8ln, &w, &h);
    }
    if (!px) return 0;
    if (inf) { inf->format = IMG_WEBP; inf->width = w; inf->height = h; inf->channels = 3; inf->format_name = vp8l ? "WebP (kayipsiz)" : "WebP"; }
    return px;
}
