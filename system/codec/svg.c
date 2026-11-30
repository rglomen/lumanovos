/* =============================================================================
 *  SVG cizici (tarayici logolari ve simgeleri icin alt kume)
 *   ogeler : svg, g, path, rect, circle, ellipse, line, polyline, polygon
 *            (defs/clipPath/mask/symbol/pattern icerigi cizilmez)
 *   path   : M L H V C S Q T A Z (goreli/mutlak), ortuk tekrarlar
 *   stil   : fill, stroke, stroke-width, fill-rule, opacity, fill-opacity,
 *            stroke-opacity, style="...", currentColor, url(#gradyan) -> ilk durak
 *   donusum: matrix translate scale rotate skewX skewY; viewBox (xMidYMid meet)
 *   tarama : alt tarama satirli (4x dikey, yatay tam kapsama) kenar yumusatma,
 *            nonzero / evenodd; cizgiler dortgen olarak doldurulur
 * ============================================================================= */
#include "codec.h"
#include "lum.h"
#include "gfx.h"

/* ---- matematik (libc'de yok) */
static double s_sqrt(double x) {
    if (x <= 0) return 0;
    double r = x > 1 ? x : 1;
    for (int i = 0; i < 30; i++) r = 0.5 * (r + x / r);
    return r;
}
static const double PI = 3.14159265358979323846;
static double s_sin(double x) {
    while (x > PI) x -= 2 * PI;
    while (x < -PI) x += 2 * PI;
    double t = x, s = x, x2 = x * x;
    for (int i = 1; i < 10; i++) { t *= -x2 / ((2 * i) * (2 * i + 1)); s += t; }
    return s;
}
static double s_cos(double x) { return s_sin(x + PI / 2); }
static double s_fabs(double x) { return x < 0 ? -x : x; }
static double s_atan2(double y, double x) {
    /* yeterli dogrulukta atan2 (yay donusumu icin) */
    if (x == 0 && y == 0) return 0;
    double ax = s_fabs(x), ay = s_fabs(y);
    double a = ax > ay ? ay / ax : ax / ay;
    double s = a * a;
    double r = ((-0.0464964749 * s + 0.15931422) * s - 0.327622764) * s * a + a;
    if (ay > ax) r = PI / 2 - r;
    if (x < 0) r = PI - r;
    if (y < 0) r = -r;
    return r;
}

/* ---- kenarlar */
struct edge { float x0, y0, x1, y1; int dir; };
struct raster {
    int w, h;
    uint32_t *px;
    struct edge *e;
    int ne, cap;
    float m[6];                 /* gecerli donusum */
    float cx, cy, sx, sy;       /* yol kalemi */
    bool open;
};

static void add_edge(struct raster *r, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    if (r->ne >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 256;
        if (nc > 400000) return;
        struct edge *ne = realloc(r->e, sizeof(struct edge) * (size_t)nc);
        if (!ne) return;
        r->e = ne;
        r->cap = nc;
    }
    struct edge *e = &r->e[r->ne++];
    if (y0 < y1) { e->x0 = x0; e->y0 = y0; e->x1 = x1; e->y1 = y1; e->dir = 1; }
    else { e->x0 = x1; e->y0 = y1; e->x1 = x0; e->y1 = y0; e->dir = -1; }
}

static void xf(const float *m, float x, float y, float *ox, float *oy) {
    *ox = m[0] * x + m[2] * y + m[4];
    *oy = m[1] * x + m[3] * y + m[5];
}

/* kullanici koordinatlarinda bir dogru parcasi (donusturulerek) */
static void seg(struct raster *r, float x0, float y0, float x1, float y1) {
    float a, b, c, d;
    xf(r->m, x0, y0, &a, &b);
    xf(r->m, x1, y1, &c, &d);
    add_edge(r, a, b, c, d);
}

/* ---- tarama: kenar listesini renkle doldur */
/* saydam ARGB uzerine "over" karistirma */
#define GSTOPS 8
struct gradstop {
    uint32_t idh; uint32_t col;                    /* col: duraklarin ortalamasi (yedek) */
    uint32_t href;                                 /* duraklar baska gradyandan */
    uint8_t radial, user, nst;
    float c[5];                                    /* x1 y1 x2 y2 | cx cy r */
    float off[GSTOPS]; uint32_t scol[GSTOPS]; float sop[GSTOPS];
};
static int last_grad;                              /* parse_paint: url(#..) -> indeks+1 */
static struct gradstop *paint_grad;                /* fill_edges: gradyan dolgu */
static float paint_m[6];

static inline uint32_t over(uint32_t dst, uint32_t col, int a) {
    int da = (int)(dst >> 24);
    if (a >= 255 || da == 0) return (uint32_t)a << 24 | (col & 0xFFFFFF);
    int oa = a + da * (255 - a) / 255;
    if (oa <= 0) return 0;
    int w2 = da * (255 - a) / 255;
    int rr = (int)((col >> 16 & 255) * a + (dst >> 16 & 255) * w2) / oa;
    int gg = (int)((col >> 8 & 255) * a + (dst >> 8 & 255) * w2) / oa;
    int bb = (int)((col & 255) * a + (dst & 255) * w2) / oa;
    return (uint32_t)oa << 24 | (uint32_t)rr << 16 | (uint32_t)gg << 8 | (uint32_t)bb;
}

static void fill_edges(struct raster *r, uint32_t col, int alpha, bool evenodd) {
    if (!r->ne || alpha <= 0) { r->ne = 0; return; }
    float miny = 1e9f, maxy = -1e9f, minx = 1e9f, maxx = -1e9f;
    for (int i = 0; i < r->ne; i++) {
        if (r->e[i].y0 < miny) miny = r->e[i].y0;
        if (r->e[i].y1 > maxy) maxy = r->e[i].y1;
        float a = r->e[i].x0 < r->e[i].x1 ? r->e[i].x0 : r->e[i].x1, b = r->e[i].x0 < r->e[i].x1 ? r->e[i].x1 : r->e[i].x0;
        if (a < minx) minx = a;
        if (b > maxx) maxx = b;
    }
    /* gradyan: aygit uzayina cevir */
    struct gradstop *G = paint_grad;
    float gx1 = 0, gy1 = 0, gx2 = 0, gy2 = 0, grx = 1, gry = 1, gdd = 1;
    if (G) {
        float bw = maxx - minx, bh = maxy - miny;
        if (bw < 1) bw = 1;
        if (bh < 1) bh = 1;
        if (G->radial) {
            if (G->user) { xf(paint_m, G->c[0], G->c[1], &gx1, &gy1); float k = s_sqrt(paint_m[0] * paint_m[0] + paint_m[1] * paint_m[1]); grx = gry = G->c[2] * k; }
            else { gx1 = minx + G->c[0] * bw; gy1 = miny + G->c[1] * bh; grx = G->c[2] * bw; gry = G->c[2] * bh; }
            if (grx < 0.5f) grx = 0.5f;
            if (gry < 0.5f) gry = 0.5f;
        } else {
            if (G->user) { xf(paint_m, G->c[0], G->c[1], &gx1, &gy1); xf(paint_m, G->c[2], G->c[3], &gx2, &gy2); }
            else { gx1 = minx + G->c[0] * bw; gy1 = miny + G->c[1] * bh; gx2 = minx + G->c[2] * bw; gy2 = miny + G->c[3] * bh; }
            gdd = (gx2 - gx1) * (gx2 - gx1) + (gy2 - gy1) * (gy2 - gy1);
            if (gdd < 0.0001f) gdd = 0.0001f;
        }
    }
    int y0 = (int)miny, y1 = (int)maxy + 1;
    if (y0 < 0) y0 = 0;
    if (y1 > r->h) y1 = r->h;
    float *cov = malloc(sizeof(float) * (size_t)(r->w + 2));
    struct { float x; int dir; } *xs = malloc(sizeof(*xs) * (size_t)(r->ne + 1));
    if (!cov || !xs) { free(cov); free(xs); r->ne = 0; return; }
    for (int y = y0; y < y1; y++) {
        memset(cov, 0, sizeof(float) * (size_t)(r->w + 2));
        bool any = false;
        for (int sub = 0; sub < 4; sub++) {
            float sy = (float)y + 0.125f + 0.25f * (float)sub;
            int n = 0;
            for (int i = 0; i < r->ne; i++) {
                struct edge *e = &r->e[i];
                if (sy < e->y0 || sy >= e->y1) continue;
                float t = (sy - e->y0) / (e->y1 - e->y0);
                xs[n].x = e->x0 + t * (e->x1 - e->x0);
                xs[n].dir = e->dir;
                n++;
            }
            if (n < 2) continue;
            for (int i = 1; i < n; i++) {                  /* ekleme siralamasi */
                float xv = xs[i].x; int dv = xs[i].dir; int j = i - 1;
                while (j >= 0 && xs[j].x > xv) { xs[j + 1] = xs[j]; j--; }
                xs[j + 1].x = xv; xs[j + 1].dir = dv;
            }
            int wind = 0;
            for (int i = 0; i < n - 1; i++) {
                wind += xs[i].dir;
                bool inside = evenodd ? (i & 1) == 0 : wind != 0;
                if (!inside) continue;
                float a = xs[i].x, b = xs[i + 1].x;
                if (b <= 0 || a >= r->w) continue;
                if (a < 0) a = 0;
                if (b > r->w) b = (float)r->w;
                int ia = (int)a, ib = (int)b;
                any = true;
                if (ia == ib) { cov[ia] += (b - a) * 0.25f; continue; }
                cov[ia] += ((float)(ia + 1) - a) * 0.25f;
                for (int x = ia + 1; x < ib; x++) cov[x] += 0.25f;
                if (ib < r->w) cov[ib] += (b - (float)ib) * 0.25f;
            }
        }
        if (!any) continue;
        uint32_t *row = r->px + (size_t)y * r->w;
        for (int x = 0; x < r->w; x++) {
            if (cov[x] <= 0.002f) continue;
            float c = cov[x] > 1 ? 1 : cov[x];
            uint32_t pc = col;
            if (G) {
                float px = (float)x + 0.5f, py = (float)y + 0.5f, t;
                if (G->radial) { float dx = (px - gx1) / grx, dy = (py - gy1) / gry; t = s_sqrt(dx * dx + dy * dy); }
                else t = ((px - gx1) * (gx2 - gx1) + (py - gy1) * (gy2 - gy1)) / gdd;
                int k = 0;
                while (k + 1 < G->nst && t > G->off[k + 1]) k++;
                uint32_t c0 = G->scol[k], c1 = G->scol[k + 1 < G->nst ? k + 1 : k];
                float o0 = G->sop[k], o1 = G->sop[k + 1 < G->nst ? k + 1 : k];
                float f = 0;
                if (t > G->off[k] && k + 1 < G->nst && G->off[k + 1] > G->off[k]) f = (t - G->off[k]) / (G->off[k + 1] - G->off[k]);
                if (f > 1) f = 1;
                if (t <= G->off[0]) { c1 = c0; o1 = o0; f = 0; }
                int rr = (int)((float)(c0 >> 16 & 255) * (1 - f) + (float)(c1 >> 16 & 255) * f);
                int gg = (int)((float)(c0 >> 8 & 255) * (1 - f) + (float)(c1 >> 8 & 255) * f);
                int bb = (int)((float)(c0 & 255) * (1 - f) + (float)(c1 & 255) * f);
                pc = (uint32_t)rr << 16 | (uint32_t)gg << 8 | (uint32_t)bb;
                c *= o0 * (1 - f) + o1 * f;
            }
            int a = (int)(c * (float)alpha);
            if (a > 0) row[x] = over(row[x], pc, a > 255 ? 255 : a);
        }
    }
    free(cov);
    free(xs);
    r->ne = 0;
}

/* ---- ayristirma yardimcilari */
static bool isn(char c) { return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.'; }
static bool spc(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ','; }

static const char *num(const char *s, const char *e, float *out) {
    while (s < e && spc(*s)) s++;
    if (s >= e || !isn(*s)) return 0;
    double sign = 1, v = 0, frac = 0.1;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    bool any = false, dot = false;
    while (s < e) {
        if (*s >= '0' && *s <= '9') { if (dot) { v += (*s - '0') * frac; frac *= 0.1; } else v = v * 10 + (*s - '0'); any = true; s++; }
        else if (*s == '.' && !dot) { dot = true; s++; }
        else break;
    }
    if (s < e && (*s == 'e' || *s == 'E') && s + 1 < e && (isn(s[1]) && s[1] != '.')) {
        s++;
        int es = 1, ev = 0;
        if (*s == '-') { es = -1; s++; } else if (*s == '+') s++;
        while (s < e && *s >= '0' && *s <= '9') ev = ev * 10 + (*s++ - '0');
        while (ev--) v = es > 0 ? v * 10 : v / 10;
    }
    if (!any) return 0;
    *out = (float)(sign * v);
    return s;
}

static int lowc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* nitelik (ya da style icindeki ozellik) degeri */
static bool attr(const char *a, const char *ae, const char *name, char *out, int max) {
    int nl = (int)strlen(name);
    /* once style="...;name:val" */
    for (const char *p = a; p + 6 < ae; p++) {
        if ((p == a || spc(p[-1])) && !memcmp(p, "style", 5) && (p[5] == '=' )) {
            char q = p[6];
            const char *s = p + 7, *se = s;
            while (se < ae && *se != q) se++;
            for (const char *t = s; t + nl < se; t++) {
                if ((t == s || t[-1] == ';' || spc(t[-1])) && !memcmp(t, name, (size_t)nl)) {
                    const char *v = t + nl;
                    while (v < se && *v == ' ') v++;
                    if (v < se && *v == ':') {
                        v++;
                        while (v < se && *v == ' ') v++;
                        int k = 0;
                        while (v < se && *v != ';' && k < max - 1) out[k++] = *v++;
                        while (k && out[k - 1] == ' ') k--;
                        out[k] = 0;
                        return true;
                    }
                }
            }
        }
    }
    for (const char *p = a; p + nl < ae; p++) {
        if ((p == a || spc(p[-1])) && !memcmp(p, name, (size_t)nl) && p[nl] == '=') {
            char q = p[nl + 1];
            if (q != '"' && q != '\'') continue;
            const char *v = p + nl + 2;
            int k = 0;
            while (v < ae && *v != q && k < max - 1) out[k++] = *v++;
            out[k] = 0;
            return true;
        }
    }
    return false;
}

static const struct { const char *n; uint32_t c; } svg_colors[] = {
    {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000}, {"blue", 0x0000FF},
    {"yellow", 0xFFFF00}, {"orange", 0xFFA500}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xC0C0C0},
    {"navy", 0x000080}, {"purple", 0x800080}, {"teal", 0x008080}, {"maroon", 0x800000}, {"lime", 0x00FF00},
    {"darkgray", 0xA9A9A9}, {"lightgray", 0xD3D3D3}, {"gold", 0xFFD700}, {"pink", 0xFFC0CB}, {"brown", 0xA52A2A},
};


static struct gradstop grads[64];
static int ngrads;

static uint32_t hsh(const char *s, int n) { uint32_t h = 2166136261u; for (int i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; } return h; }

/* renk: 0x01RRGGBB = gecerli, 0 = none */
static uint32_t parse_paint(const char *v, uint32_t current) {
    last_grad = 0;
    while (*v == ' ') v++;
    if (!*v || !strncmp(v, "none", 4) || !strncmp(v, "transparent", 11)) return 0;
    if (!strncmp(v, "currentColor", 12) || !strncmp(v, "currentcolor", 12)) return 0x01000000 | (current & 0xFFFFFF);
    if (!strncmp(v, "url(", 4)) {
        const char *h = strchr(v, '#');
        if (h) {
            h++;
            int k = 0;
            while (h[k] && h[k] != ')' && h[k] != '"' && h[k] != '\'') k++;
            uint32_t id = hsh(h, k);
            for (int i = 0; i < ngrads; i++) if (grads[i].idh == id) { last_grad = i + 1; return 0x01000000 | grads[i].col; }
        }
        return 0x01000000 | 0x808080;
    }
    if (*v == '#') {
        uint32_t x = 0;
        int k = 0;
        for (const char *p = v + 1; *p; p++) {
            int c = lowc(*p), d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) break;
            x = x << 4 | (uint32_t)d;
            k++;
        }
        if (k == 3) x = ((x >> 8 & 15) * 17) << 16 | ((x >> 4 & 15) * 17) << 8 | (x & 15) * 17;
        else if (k == 8) x >>= 8;
        else if (k != 6) return 0x01000000;
        return 0x01000000 | x;
    }
    if (!strncmp(v, "rgb", 3)) {
        const char *p = strchr(v, '(');
        float c[3] = {0, 0, 0};
        if (p) {
            p++;
            const char *e = p + strlen(p);
            for (int i = 0; i < 3 && p; i++) {
                p = num(p, e, &c[i]);
                if (p && *p == '%') { c[i] *= 2.55f; p++; }
            }
        }
        return 0x01000000 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | (uint32_t)c[2];
    }
    for (unsigned i = 0; i < sizeof svg_colors / sizeof svg_colors[0]; i++)
        if (!strncmp(v, svg_colors[i].n, strlen(svg_colors[i].n)) && !((v[strlen(svg_colors[i].n)] >= 'a' && v[strlen(svg_colors[i].n)] <= 'z')))
            return 0x01000000 | svg_colors[i].c;
    return 0x01000000;
}

static void mat_mul(float *m, const float *t) {                 /* m = m * t */
    float r[6];
    r[0] = m[0] * t[0] + m[2] * t[1];
    r[1] = m[1] * t[0] + m[3] * t[1];
    r[2] = m[0] * t[2] + m[2] * t[3];
    r[3] = m[1] * t[2] + m[3] * t[3];
    r[4] = m[0] * t[4] + m[2] * t[5] + m[4];
    r[5] = m[1] * t[4] + m[3] * t[5] + m[5];
    memcpy(m, r, sizeof r);
}

static void parse_transform(float *m, const char *s) {
    const char *e = s + strlen(s);
    while (s < e) {
        while (s < e && (spc(*s))) s++;
        const char *nm = s;
        while (s < e && *s != '(') s++;
        if (s >= e) break;
        int nl = (int)(s - nm);
        s++;
        float a[6] = {0};
        int n = 0;
        const char *q;
        while (n < 6 && (q = num(s, e, &a[n]))) { s = q; n++; }
        while (s < e && *s != ')') s++;
        s++;
        float t[6] = {1, 0, 0, 1, 0, 0};
        if (nl >= 6 && !memcmp(nm, "matrix", 6) && n == 6) memcpy(t, a, sizeof t);
        else if (nl >= 9 && !memcmp(nm, "translate", 9)) { t[4] = a[0]; t[5] = n > 1 ? a[1] : 0; }
        else if (nl >= 5 && !memcmp(nm, "scale", 5)) { t[0] = a[0]; t[3] = n > 1 ? a[1] : a[0]; }
        else if (nl >= 6 && !memcmp(nm, "rotate", 6)) {
            double r = a[0] * PI / 180;
            float c = (float)s_cos(r), sn = (float)s_sin(r);
            if (n == 3) { float t1[6] = {1, 0, 0, 1, a[1], a[2]}; mat_mul(m, t1); }
            t[0] = c; t[1] = sn; t[2] = -sn; t[3] = c;
            mat_mul(m, t);
            if (n == 3) { float t2[6] = {1, 0, 0, 1, -a[1], -a[2]}; mat_mul(m, t2); }
            continue;
        } else if (nl >= 5 && !memcmp(nm, "skewX", 5)) { double r = a[0] * PI / 180; t[2] = (float)(s_sin(r) / s_cos(r)); }
        else if (nl >= 5 && !memcmp(nm, "skewY", 5)) { double r = a[0] * PI / 180; t[1] = (float)(s_sin(r) / s_cos(r)); }
        mat_mul(m, t);
    }
}

/* ---- egriler */
static void cubic(struct raster *r, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3) {
    float px = x0, py = y0;
    float sc = s_fabs(r->m[0]) + s_fabs(r->m[3]);
    float len = (float)(s_fabs(x3 - x0) + s_fabs(y3 - y0) + s_fabs(x1 - x0) + s_fabs(y2 - y3)) * sc;
    int n = (int)(len / 3) + 4;
    if (n > 64) n = 64;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
        float y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
        seg(r, px, py, x, y);
        px = x; py = y;
    }
}

static void arc(struct raster *r, float x1, float y1, float rx, float ry, float phi_deg, int large, int sweep, float x2, float y2) {
    if (rx == 0 || ry == 0) { seg(r, x1, y1, x2, y2); return; }
    rx = (float)s_fabs(rx); ry = (float)s_fabs(ry);
    double phi = phi_deg * PI / 180, cp = s_cos(phi), sp = s_sin(phi);
    double dx = (x1 - x2) / 2.0, dy = (y1 - y2) / 2.0;
    double x1p = cp * dx + sp * dy, y1p = -sp * dx + cp * dy;
    double lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lam > 1) { double s = s_sqrt(lam); rx = (float)(rx * s); ry = (float)(ry * s); }
    double num2 = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    double co = den > 0 && num2 > 0 ? s_sqrt(num2 / den) : 0;
    if (large == sweep) co = -co;
    double cxp = co * rx * y1p / ry, cyp = -co * ry * x1p / rx;
    double cx = cp * cxp - sp * cyp + (x1 + x2) / 2.0, cy = sp * cxp + cp * cyp + (y1 + y2) / 2.0;
    double t1 = s_atan2((y1p - cyp) / ry, (x1p - cxp) / rx);
    double t2 = s_atan2((-y1p - cyp) / ry, (-x1p - cxp) / rx);
    double dt = t2 - t1;
    if (sweep && dt < 0) dt += 2 * PI;
    else if (!sweep && dt > 0) dt -= 2 * PI;
    int n = (int)(s_fabs(dt) * 8) + 4;
    float px = x1, py = y1;
    for (int i = 1; i <= n; i++) {
        double t = t1 + dt * i / n;
        double ct = s_cos(t), st = s_sin(t);
        float x = (float)(cp * rx * ct - sp * ry * st + cx), y = (float)(sp * rx * ct + cp * ry * st + cy);
        if (i == n) { x = x2; y = y2; }
        seg(r, px, py, x, y);
        px = x; py = y;
    }
}

/* path d -> kenarlar (cizgi icin noktalar da toplanir) */
struct pts { float *v; int n, cap; };
static void pt_add(struct pts *p, float x, float y, bool brk) {
    if (!p) return;
    if (p->n + 3 > p->cap) {
        int nc = p->cap ? p->cap * 2 : 128;
        float *nv = realloc(p->v, sizeof(float) * (size_t)nc);
        if (!nv) return;
        p->v = nv; p->cap = nc;
    }
    p->v[p->n++] = brk ? 1e30f : x;
    p->v[p->n++] = y;
}

static void parse_path(struct raster *r, const char *d, const char *e, struct pts *stroke) {
    float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;   /* lc: son kontrol noktasi */
    char cmd = 0, prev = 0;
    int ecount0 = r->ne;
    (void)ecount0;
    while (d < e) {
        while (d < e && spc(*d)) d++;
        if (d >= e) break;
        if ((*d >= 'A' && *d <= 'Z') || (*d >= 'a' && *d <= 'z')) { cmd = *d++; if (cmd == 'Z' || cmd == 'z') goto close; }
        else if (!cmd) break;
        bool rel = cmd >= 'a';
        float a[7];
        const char *q;
        switch (cmd | 32) {
        case 'm':
            if (!(q = num(d, e, &a[0])) || !(q = num(q, e, &a[1]))) return;
            d = q;
            if (rel) { a[0] += cx; a[1] += cy; }
            cx = sx = a[0]; cy = sy = a[1];
            pt_add(stroke, 0, 0, true);
            pt_add(stroke, cx, cy, false);
            cmd = rel ? 'l' : 'L';
            break;
        case 'l':
            if (!(q = num(d, e, &a[0])) || !(q = num(q, e, &a[1]))) return;
            d = q;
            if (rel) { a[0] += cx; a[1] += cy; }
            seg(r, cx, cy, a[0], a[1]);
            cx = a[0]; cy = a[1];
            pt_add(stroke, cx, cy, false);
            break;
        case 'h':
            if (!(q = num(d, e, &a[0]))) return;
            d = q;
            if (rel) a[0] += cx;
            seg(r, cx, cy, a[0], cy);
            cx = a[0];
            pt_add(stroke, cx, cy, false);
            break;
        case 'v':
            if (!(q = num(d, e, &a[0]))) return;
            d = q;
            if (rel) a[0] += cy;
            seg(r, cx, cy, cx, a[0]);
            cy = a[0];
            pt_add(stroke, cx, cy, false);
            break;
        case 'c': case 's': case 'q': case 't': {
            int k = (cmd | 32) == 'c' ? 6 : (cmd | 32) == 't' ? 2 : 4;
            q = d;
            for (int i = 0; i < k; i++) if (!(q = num(q, e, &a[i]))) return;
            d = q;
            if (rel) for (int i = 0; i < k; i += 2) { a[i] += cx; a[i + 1] += cy; }
            float x1, y1, x2, y2, x3, y3;
            int pc = prev | 32;
            if ((cmd | 32) == 'c') { x1 = a[0]; y1 = a[1]; x2 = a[2]; y2 = a[3]; x3 = a[4]; y3 = a[5]; lcx = x2; lcy = y2; }
            else if ((cmd | 32) == 's') {
                x1 = (pc == 'c' || pc == 's') ? 2 * cx - lcx : cx; y1 = (pc == 'c' || pc == 's') ? 2 * cy - lcy : cy;
                x2 = a[0]; y2 = a[1]; x3 = a[2]; y3 = a[3]; lcx = x2; lcy = y2;
            } else {
                float qx, qy;
                if ((cmd | 32) == 'q') { qx = a[0]; qy = a[1]; x3 = a[2]; y3 = a[3]; }
                else { qx = (pc == 'q' || pc == 't') ? 2 * cx - lcx : cx; qy = (pc == 'q' || pc == 't') ? 2 * cy - lcy : cy; x3 = a[0]; y3 = a[1]; }
                lcx = qx; lcy = qy;
                x1 = cx + 2.0f / 3 * (qx - cx); y1 = cy + 2.0f / 3 * (qy - cy);
                x2 = x3 + 2.0f / 3 * (qx - x3); y2 = y3 + 2.0f / 3 * (qy - y3);
            }
            if (stroke) {                                   /* cizgi icin egriyi noktalara ayir */
                for (int i = 1; i <= 12; i++) {
                    float t = (float)i / 12, u = 1 - t;
                    pt_add(stroke, u * u * u * cx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
                           u * u * u * cy + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3, false);
                }
            }
            cubic(r, cx, cy, x1, y1, x2, y2, x3, y3);
            cx = x3; cy = y3;
            break;
        }
        case 'a': {
            q = d;
            for (int i = 0; i < 7; i++) {
                while (q < e && spc(*q)) q++;
                if (i == 3 || i == 4) {                     /* bayraklar: tek hane, ayiricisiz olabilir */
                    if (q < e && (*q == '0' || *q == '1')) { a[i] = (float)(*q - '0'); q++; continue; }
                    return;
                }
                if (!(q = num(q, e, &a[i]))) return;
            }
            d = q;
            if (rel) { a[5] += cx; a[6] += cy; }
            arc(r, cx, cy, a[0], a[1], a[2], (int)a[3], (int)a[4], a[5], a[6]);
            cx = a[5]; cy = a[6];
            pt_add(stroke, cx, cy, false);
            break;
        }
        default:
            d++;
            break;
        }
        prev = cmd;
        continue;
    close:
        seg(r, cx, cy, sx, sy);
        pt_add(stroke, sx, sy, false);
        cx = sx; cy = sy;
        prev = cmd;
        cmd = 0;
    }
    /* acik alt yollar dolgu icin kapatilir (dolgu kurali) */
    if (cx != sx || cy != sy) seg(r, cx, cy, sx, sy);
}

/* cizgi: her parcayi kalinlik kadar dortgene cevir */
static void stroke_pts(struct raster *r, struct pts *p, float w, bool closed_ok) {
    (void)closed_ok;
    float hw = w / 2;
    for (int i = 2; i + 1 < p->n; i += 2) {
        float x0 = p->v[i - 2], y0 = p->v[i - 1], x1 = p->v[i], y1 = p->v[i + 1];
        if (x0 > 1e29f || x1 > 1e29f) continue;
        float dx = x1 - x0, dy = y1 - y0;
        float L = (float)s_sqrt(dx * dx + dy * dy);
        if (L < 1e-6f) continue;
        float nx = -dy / L * hw, ny = dx / L * hw;
        float ex = dx / L * hw * 0.5f, ey = dy / L * hw * 0.5f;   /* kucuk uzatma: eklemlerde bosluk kalmasin */
        float ax = x0 - ex, ay = y0 - ey, bx = x1 + ex, by = y1 + ey;
        seg(r, ax + nx, ay + ny, bx + nx, by + ny);
        seg(r, bx + nx, by + ny, bx - nx, by - ny);
        seg(r, bx - nx, by - ny, ax - nx, ay - ny);
        seg(r, ax - nx, ay - ny, ax + nx, ay + ny);
    }
}

/* ---- belge */
struct gstate { uint32_t fill, stroke; float sw, op, fop, sop; bool evenodd; float m[6]; int fgrad, sgrad; };

static float attr_f(const char *a, const char *ae, const char *n, float def) {
    char v[64];
    if (!attr(a, ae, n, v, sizeof v)) return def;
    float f;
    const char *q = num(v, v + strlen(v), &f);
    if (!q) return def;
    if (*q == '%') f = f * 2;                                   /* kaba: yuzde -> 200 tabanli */
    return f;
}

static bool svg_dims(const char *s, size_t n, float *vb, float *w, float *h) {
    const char *e = s + n, *t = 0;
    for (const char *p = s; p + 4 < e; p++) if (p[0] == '<' && p[1] == 's' && p[2] == 'v' && p[3] == 'g' && (spc(p[4]) || p[4] == '>')) { t = p; break; }
    if (!t) return false;
    const char *ae = t;
    while (ae < e && *ae != '>') ae++;
    char v[128];
    vb[0] = vb[1] = 0; vb[2] = vb[3] = 0;
    if (attr(t, ae, "viewBox", v, sizeof v)) {
        const char *q = v, *ve = v + strlen(v);
        for (int i = 0; i < 4 && q; i++) q = num(q, ve, &vb[i]);
    }
    *w = attr_f(t, ae, "width", 0);
    *h = attr_f(t, ae, "height", 0);
    char wv[32];
    if (attr(t, ae, "width", wv, sizeof wv) && strchr(wv, '%')) *w = 0;
    if (attr(t, ae, "height", wv, sizeof wv) && strchr(wv, '%')) *h = 0;
    if (*w <= 0 && *h <= 0) { *w = vb[2] > 0 ? vb[2] : 300; *h = vb[3] > 0 ? vb[3] : 150; }
    else if (*w <= 0) *w = vb[3] > 0 ? *h * vb[2] / vb[3] : *h;
    else if (*h <= 0) *h = vb[2] > 0 ? *w * vb[3] / vb[2] : *w;
    return true;
}

bool codec_svg_size(const char *s, size_t n, int *w, int *h) {
    float vb[4], fw, fh;
    if (!svg_dims(s, n, vb, &fw, &fh)) return false;
    *w = (int)(fw + 0.5f);
    *h = (int)(fh + 0.5f);
    if (*w > 2048) *w = 2048;
    if (*h > 2048) *h = 2048;
    return *w > 0 && *h > 0;
}

/* cikti: ARGB (ust bayt = saydamlik) */
/* id'li ogenin kaynak araligi: symbol ise yalnizca icerigi (+ viewBox) */
static bool find_id(const char *s, const char *e, const char *id, const char **ob, const char **oe, bool *sym, float *vb) {
    int il = (int)strlen(id);
    for (const char *p = s; p + il + 5 < e; p++) {
        if (memcmp(p, "id=", 3) || (p[3] != '"' && p[3] != '\'') || memcmp(p + 4, id, (size_t)il) || p[4 + il] != p[3]) continue;
        if (p > s && !spc(p[-1])) continue;
        const char *t = p;
        while (t > s && *t != '<') t--;
        if (*t != '<') return false;
        const char *nm = t + 1, *ne = nm;
        while (ne < e && !spc(*ne) && *ne != '>' && *ne != '/') ne++;
        int nl = (int)(ne - nm);
        const char *ae = ne;
        char q = 0;
        while (ae < e && (q || *ae != '>')) { if (q) { if (*ae == q) q = 0; } else if (*ae == '"' || *ae == '\'') q = *ae; ae++; }
        if (ae >= e) return false;
        *sym = nl == 6 && !memcmp(nm, "symbol", 6);
        vb[0] = vb[1] = vb[2] = vb[3] = 0;
        if (ae[-1] == '/') { *ob = t; *oe = ae + 1; return !*sym; }
        /* eslesen kapanis etiketi (ayni adli ic ice ogeler sayilir) */
        int depth = 1;
        const char *c = ae + 1;
        while (c < e && depth) {
            if (*c == '<') {
                bool cl = c[1] == '/';
                const char *cn = c + (cl ? 2 : 1);
                if (cn + nl <= e && !memcmp(cn, nm, (size_t)nl) && (spc(cn[nl]) || cn[nl] == '>' || cn[nl] == '/')) {
                    const char *ce = cn;
                    while (ce < e && *ce != '>') ce++;
                    if (cl) depth--;
                    else if (ce[-1] != '/') depth++;
                    if (!depth) break;
                }
            }
            c++;
        }
        if (*sym) {
            char v[128];
            if (attr(t, ae, "viewBox", v, sizeof v)) {
                const char *q2 = v, *qe = v + strlen(v);
                for (int i = 0; i < 4 && q2; i++) q2 = num(q2, qe, &vb[i]);
            }
            *ob = ae + 1; *oe = c;
        } else {
            const char *ce = c;
            while (ce < e && *ce != '>') ce++;
            *ob = t; *oe = ce < e ? ce + 1 : e;
        }
        return true;
    }
    return false;
}

static void render_elems(struct raster *rr, const char *s, const char *e, const char *b, const char *be,
                         struct gstate g0, uint32_t current, int depth) {
    struct gstate stk[32];
    int sd = 0;
    stk[0] = g0;
    struct raster *rp = rr;
    int skip = 0;                                               /* defs/clipPath/... derinligi */
    for (const char *p = b; p < be; p++) {
        if (*p != '<') continue;
        if (p[1] == '!' || p[1] == '?') { while (p < be && *p != '>') p++; continue; }
        bool close = p[1] == '/';
        const char *nm = p + (close ? 2 : 1), *ne = nm;
        while (ne < be && !spc(*ne) && *ne != '>' && *ne != '/') ne++;
        int nl = (int)(ne - nm);
        const char *ae = ne;
        char quote = 0;
        while (ae < be && (quote || *ae != '>')) { if (quote) { if (*ae == quote) quote = 0; } else if (*ae == '"' || *ae == '\'') quote = *ae; ae++; }
        bool selfc = ae > ne && ae[-1] == '/';
#define IS(x) (nl == (int)sizeof(x) - 1 && !memcmp(nm, x, sizeof(x) - 1))
        bool container = IS("g") || IS("svg") || IS("a") || IS("switch");
        bool hidden_c = IS("defs") || IS("clipPath") || IS("mask") || IS("symbol") || IS("pattern") || IS("linearGradient") ||
                        IS("radialGradient") || IS("filter") || IS("marker") || IS("style") || IS("title") || IS("desc") || IS("metadata");
        if (close) {
            if (hidden_c && skip) skip--;
            else if (container && !skip && sd > 0) sd--;
            p = ae;
            continue;
        }
        if (hidden_c) { if (!selfc) skip++; p = ae; continue; }
        if (skip) { p = ae; continue; }
        struct gstate g = stk[sd];
        char v[256];
        if (attr(nm, ae, "fill", v, sizeof v)) { g.fill = parse_paint(v, current); g.fgrad = last_grad; }
        if (attr(nm, ae, "stroke", v, sizeof v)) { g.stroke = parse_paint(v, current); g.sgrad = last_grad; }
        if (attr(nm, ae, "color", v, sizeof v)) { uint32_t c = parse_paint(v, current); if (c) current = c & 0xFFFFFF; }
        g.sw = attr_f(nm, ae, "stroke-width", g.sw);
        g.op *= attr_f(nm, ae, "opacity", 1);
        g.fop = attr_f(nm, ae, "fill-opacity", g.fop);
        g.sop = attr_f(nm, ae, "stroke-opacity", g.sop);
        if (attr(nm, ae, "fill-rule", v, sizeof v)) g.evenodd = !strncmp(v, "evenodd", 7);
        if (attr(nm, ae, "display", v, sizeof v) && !strncmp(v, "none", 4)) { if (container && !selfc) skip++; p = ae; continue; }
        if (attr(nm, ae, "transform", v, sizeof v)) parse_transform(g.m, v);
        if (IS("svg") && sd > 0) {                              /* ic ice svg: x/y kaydirmasi */
            float t[6] = {1, 0, 0, 1, attr_f(nm, ae, "x", 0), attr_f(nm, ae, "y", 0)};
            mat_mul(g.m, t);
        }
        if (IS("use") && depth < 6) {                           /* <use href="#id"> : tanimi yerinde ciz */
            char ref[128];
            if ((attr(nm, ae, "href", ref, sizeof ref) || attr(nm, ae, "xlink:href", ref, sizeof ref)) && ref[0] == '#') {
                float t[6] = {1, 0, 0, 1, attr_f(nm, ae, "x", 0), attr_f(nm, ae, "y", 0)};
                mat_mul(g.m, t);
                const char *tb, *te;
                bool sym;
                float svb[4];
                if (find_id(s, e, ref + 1, &tb, &te, &sym, svb)) {
                    if (sym && svb[2] > 0 && svb[3] > 0) {          /* symbol viewBox -> use genislik/yukseklik */
                        float uw = attr_f(nm, ae, "width", svb[2]), uh = attr_f(nm, ae, "height", svb[3]);
                        float sx = uw / svb[2], sy = uh / svb[3], sc = sx < sy ? sx : sy;
                        float t2[6] = {sc, 0, 0, sc, (uw - svb[2] * sc) / 2 - svb[0] * sc, (uh - svb[3] * sc) / 2 - svb[1] * sc};
                        mat_mul(g.m, t2);
                    }
                    render_elems(rp, s, e, tb, te, g, current, depth + 1);
                }
            }
            p = ae;
            continue;
        }
        if (container) {
            if (!selfc && sd < 31) stk[++sd] = g;
            p = ae;
            continue;
        }
        memcpy(rp->m, g.m, sizeof rp->m);
        struct pts sp = {0, 0, 0};
        bool want_stroke = g.stroke && g.sw > 0;
        struct pts *spp = want_stroke ? &sp : 0;
        bool shape = true;
        if (IS("path")) {
            const char *dq = 0, *de = 0;
            for (const char *q = nm; q + 3 < ae; q++)
                if (spc(q[-1]) && q[0] == 'd' && q[1] == '=' && (q[2] == '"' || q[2] == '\'')) { char qq = q[2]; dq = q + 3; de = dq; while (de < ae && *de != qq) de++; break; }
            if (dq) parse_path(rp, dq, de, spp);
        } else if (IS("rect")) {
            float x = attr_f(nm, ae, "x", 0), y = attr_f(nm, ae, "y", 0), w = attr_f(nm, ae, "width", 0), h = attr_f(nm, ae, "height", 0);
            float rx = attr_f(nm, ae, "rx", -1), ry = attr_f(nm, ae, "ry", -1);
            if (rx < 0) rx = ry; if (ry < 0) ry = rx;
            if (rx < 0) rx = ry = 0;
            if (rx > w / 2) rx = w / 2;
            if (ry > h / 2) ry = h / 2;
            if (rx > 0) {
                float k = 0.5523f;
                cubic(rp, x + w - rx, y, x + w - rx + rx * k, y, x + w, y + ry - ry * k, x + w, y + ry);
                seg(rp, x + w, y + ry, x + w, y + h - ry);
                cubic(rp, x + w, y + h - ry, x + w, y + h - ry + ry * k, x + w - rx + rx * k, y + h, x + w - rx, y + h);
                seg(rp, x + w - rx, y + h, x + rx, y + h);
                cubic(rp, x + rx, y + h, x + rx - rx * k, y + h, x, y + h - ry + ry * k, x, y + h - ry);
                seg(rp, x, y + h - ry, x, y + ry);
                cubic(rp, x, y + ry, x, y + ry - ry * k, x + rx - rx * k, y, x + rx, y);
                seg(rp, x + rx, y, x + w - rx, y);
            } else {
                seg(rp, x, y, x + w, y); seg(rp, x + w, y, x + w, y + h); seg(rp, x + w, y + h, x, y + h); seg(rp, x, y + h, x, y);
            }
            if (spp) { pt_add(spp, 0, 0, true); pt_add(spp, x, y, false); pt_add(spp, x + w, y, false); pt_add(spp, x + w, y + h, false); pt_add(spp, x, y + h, false); pt_add(spp, x, y, false); }
        } else if (IS("circle") || IS("ellipse")) {
            float cx = attr_f(nm, ae, "cx", 0), cy = attr_f(nm, ae, "cy", 0);
            float rx = IS("circle") ? attr_f(nm, ae, "r", 0) : attr_f(nm, ae, "rx", 0);
            float ry = IS("circle") ? rx : attr_f(nm, ae, "ry", 0);
            int segs = 48;
            float px = cx + rx, py = cy;
            if (spp) { pt_add(spp, 0, 0, true); pt_add(spp, px, py, false); }
            for (int i = 1; i <= segs; i++) {
                double t = 2 * PI * i / segs;
                float x = cx + rx * (float)s_cos(t), y = cy + ry * (float)s_sin(t);
                seg(rp, px, py, x, y);
                if (spp) pt_add(spp, x, y, false);
                px = x; py = y;
            }
        } else if (IS("line")) {
            float x1 = attr_f(nm, ae, "x1", 0), y1 = attr_f(nm, ae, "y1", 0), x2 = attr_f(nm, ae, "x2", 0), y2 = attr_f(nm, ae, "y2", 0);
            g.fill = 0;
            if (spp) { pt_add(spp, 0, 0, true); pt_add(spp, x1, y1, false); pt_add(spp, x2, y2, false); }
        } else if (IS("polyline") || IS("polygon")) {
            char pv[2048];
            if (attr(nm, ae, "points", pv, sizeof pv)) {
                const char *q = pv, *qe = pv + strlen(pv);
                float x0 = 0, y0 = 0, px = 0, py = 0, x, y;
                int k = 0;
                if (spp) pt_add(spp, 0, 0, true);
                while ((q = num(q, qe, &x)) && (q = num(q, qe, &y))) {
                    if (k++) seg(rp, px, py, x, y); else { x0 = x; y0 = y; }
                    if (spp) pt_add(spp, x, y, false);
                    px = x; py = y;
                }
                if (k > 1) seg(rp, px, py, x0, y0);
                if (IS("polygon") && spp && k > 1) pt_add(spp, x0, y0, false);
            }
        } else shape = false;
        if (shape) {
            if (g.fill) {
                int a = (int)(255 * g.op * g.fop);
                paint_grad = g.fgrad > 0 && g.fgrad <= ngrads && grads[g.fgrad - 1].nst ? &grads[g.fgrad - 1] : 0;
                memcpy(paint_m, g.m, sizeof paint_m);
                fill_edges(rp, g.fill & 0xFFFFFF, a > 255 ? 255 : a, g.evenodd);
                paint_grad = 0;
            } else rp->ne = 0;
            if (want_stroke && sp.n) {
                stroke_pts(rp, &sp, g.sw, true);
                int a = (int)(255 * g.op * g.sop);
                paint_grad = g.sgrad > 0 && g.sgrad <= ngrads && grads[g.sgrad - 1].nst ? &grads[g.sgrad - 1] : 0;
                memcpy(paint_m, g.m, sizeof paint_m);
                fill_edges(rp, g.stroke & 0xFFFFFF, a > 255 ? 255 : a, false);
                paint_grad = 0;
            }
        }
        free(sp.v);
        p = ae;
#undef IS
    }
}

uint32_t *codec_render_svg(const char *s, size_t n, int W, int H, uint32_t current) {
    float vb[4], fw, fh;
    if (!svg_dims(s, n, vb, &fw, &fh)) return 0;
    if (W <= 0 || H <= 0) { W = (int)(fw + 0.5f); H = (int)(fh + 0.5f); }
    if (W <= 0 || H <= 0 || (int64_t)W * H > 2048 * 2048) return 0;
    struct raster r;
    memset(&r, 0, sizeof r);
    r.w = W; r.h = H;
    r.px = malloc((size_t)W * H * 4);
    if (!r.px) return 0;
    memset(r.px, 0, (size_t)W * H * 4);
    const char *e = s + n;
    /* gradyanlar: duraklar + geometri (objectBoundingBox ya da userSpaceOnUse) */
    ngrads = 0;
    for (const char *p = s; p + 16 < e && ngrads < 64; p++) {
        if (*p != '<' || (memcmp(p + 1, "linearGradient", 14) && memcmp(p + 1, "radialGradient", 14))) continue;
        const char *ae = p; while (ae < e && *ae != '>') ae++;
        char id[64], v[96];
        if (!attr(p, ae, "id", id, sizeof id)) continue;
        struct gradstop *G = &grads[ngrads];
        memset(G, 0, sizeof *G);
        G->radial = p[1] == 'r';
        G->user = attr(p, ae, "gradientUnits", v, sizeof v) && !strncmp(v, "userSpaceOnUse", 14);
        static const char *const ln[] = {"x1", "y1", "x2", "y2"}, *const rn[] = {"cx", "cy", "r"};
        static const float ld[] = {0, 0, 1, 0}, rd[] = {0.5f, 0.5f, 0.5f};
        for (int i = 0; i < (G->radial ? 3 : 4); i++) {
            G->c[i] = G->radial ? rd[i] : ld[i];
            if (attr(p, ae, G->radial ? rn[i] : ln[i], v, sizeof v)) {
                float f = 0;
                const char *q = num(v, v + strlen(v), &f);
                if (q && *q == '%') f /= 100;
                G->c[i] = f;
            }
        }
        if ((attr(p, ae, "href", v, sizeof v) || attr(p, ae, "xlink:href", v, sizeof v)) && v[0] == '#') G->href = hsh(v + 1, (int)strlen(v + 1));
        const char *st = ae;
        while (st + 5 < e && memcmp(st, "<stop", 5) && memcmp(st, "</", 2)) st++;
        int sr = 0, sg = 0, sbl = 0, ns = 0;
        while (st + 5 < e && !memcmp(st, "<stop", 5)) {
            const char *se = st; while (se < e && *se != '>') se++;
            uint32_t c = 0;
            float off = 0, op = 1;
            if (attr(st, se, "stop-color", v, sizeof v)) c = parse_paint(v, current) & 0xFFFFFF;
            else if (attr(st, se, "style", v, sizeof v) && strstr(v, "stop-color:")) c = parse_paint(strstr(v, "stop-color:") + 11, current) & 0xFFFFFF;
            if (attr(st, se, "stop-opacity", v, sizeof v)) num(v, v + strlen(v), &op);
            else if (attr(st, se, "style", v, sizeof v) && strstr(v, "stop-opacity:")) { const char *q = strstr(v, "stop-opacity:") + 13; num(q, q + strlen(q), &op); }
            if (attr(st, se, "offset", v, sizeof v)) { const char *q = num(v, v + strlen(v), &off); if (q && *q == '%') off /= 100; }
            if (G->nst < GSTOPS) {
                if (G->nst && off < G->off[G->nst - 1]) off = G->off[G->nst - 1];
                G->off[G->nst] = off; G->scol[G->nst] = c; G->sop[G->nst] = op < 0 ? 0 : op > 1 ? 1 : op; G->nst++;
            }
            sr += c >> 16 & 255; sg += c >> 8 & 255; sbl += c & 255; ns++;
            st = se;
            while (st + 5 < e && memcmp(st, "<stop", 5) && memcmp(st, "</", 2)) st++;
        }
        G->col = ns ? (uint32_t)(sr / ns) << 16 | (uint32_t)(sg / ns) << 8 | (uint32_t)(sbl / ns) : 0x808080;
        G->idh = hsh(id, (int)strlen(id));
        ngrads++;
    }
    for (int i = 0; i < ngrads; i++)                              /* href: duraklari devral */
        if (!grads[i].nst && grads[i].href)
            for (int k = 0; k < ngrads; k++)
                if (grads[k].idh == grads[i].href && grads[k].nst) {
                    grads[i].nst = grads[k].nst; grads[i].col = grads[k].col;
                    memcpy(grads[i].off, grads[k].off, sizeof grads[i].off);
                    memcpy(grads[i].scol, grads[k].scol, sizeof grads[i].scol);
                    memcpy(grads[i].sop, grads[k].sop, sizeof grads[i].sop);
                    break;
                }
    /* viewBox donusumu (xMidYMid meet) */
    float base[6] = {1, 0, 0, 1, 0, 0};
    if (vb[2] > 0 && vb[3] > 0) {
        float sx = (float)W / vb[2], sy = (float)H / vb[3], sc = sx < sy ? sx : sy;
        base[0] = base[3] = sc;
        base[4] = ((float)W - vb[2] * sc) / 2 - vb[0] * sc;
        base[5] = ((float)H - vb[3] * sc) / 2 - vb[1] * sc;
    } else {
        base[0] = (float)W / fw; base[3] = (float)H / fh;
    }
    struct gstate g0 = {0x01000000, 0, 1, 1, 1, 1, false, {0}};
    memcpy(g0.m, base, sizeof base);
    render_elems(&r, s, e, s, e, g0, current, 0);
    free(r.e);
    return r.px;
}
