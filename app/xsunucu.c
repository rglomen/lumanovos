/* =============================================================================
 *  xsunucu - LumanovOS X11 sunucusu (X Window System cekirdek protokolu)
 *
 *  Linux X istemcileri (gercek libX11/libxcb) /tmp/.X11-unix/X0 Unix soketine
 *  baglanir (SYS_USOCK). Her ust duzey X penceresi bir LumanovOS penceresidir;
 *  alt pencereler onun tamponuna (konum + kirpma ile) cizilir.
 *
 *  Destek: baglanti kurulumu (LSB), pencereler/haritalama/yapilandirma, ozellikler,
 *  atomlar, secimler (temel), GC + cizim (nokta/cizgi/dikdortgen/yay/cokgen/
 *  PutImage/GetImage/CopyArea/metin), pixmap, renk haritasi (TrueColor),
 *  yazitipleri (tek 'fixed' yazitipi), klavye/fare olaylari, BIG-REQUESTS,
 *  MIT-SHM 1.1 (System V bolgeleri, SHM_MAP_LX ile eslenir; goruntu soketten gecmez).
 *  Yok: RENDER, XKB, XInput2, RANDR (istemciler cekirdek yola duser).
 * ============================================================================= */
#include "lum.h"
#include "ui.h"

#define MAXCL   32
#define SCR_W   1280
#define SCR_H   800
#define ROOT    0x00000100u
#define CMAP    0x00000101u
#define VIS24   0x00000021u
#define VIS32   0x00000022u
#define FONTID  0x00000102u

enum { R_WIN = 1, R_PIX, R_GC, R_FONT, R_CMAP, R_CURSOR, R_SHMSEG };
struct xshm { uint8_t *addr; unsigned long size; };
#define SHM_MAJOR 131                      /* MIT-SHM istek kodu */
#define SHM_EVENT 65                       /* ShmCompletion */
#define SHM_ERROR 128                      /* BadShmSeg */

struct prop { uint32_t atom, type; int format, len; uint8_t *data; struct prop *next; };
struct xsel { int cl; uint32_t mask; };

struct xwin {
    uint32_t id;
    struct xwin *parent, *first, *next;
    int x, y, w, h, bw;
    bool mapped, ovr, input_only;
    uint32_t bg;
    bool has_bg;
    struct xsel sel[8];
    int nsel;
    uint32_t dont_prop;
    struct prop *props;
    window_t *top;                 /* ust duzey: LumanovOS penceresi */
    int depth;                     /* 24 ya da 32 (ARGB, saydam acilir pencereler) */
    bool dirty;
    rect_t drect;                  /* degisen alan (ust duzey koordinatlari) */
    bool wm_delete;
    int owner;                     /* olusturan istemci */
};

struct xpix { uint32_t id; int w, h, depth; uint32_t *px; };

struct xgc {
    uint32_t id;
    int func;
    uint32_t fg, bg;
    int lw, lstyle, fill, subwin, gexp;
    int cx, cy;                    /* kirpma kokeni */
    int nclip;                     /* -1: kirpma yok */
    rect_t clip[32];
    uint32_t cmask;                /* 1-bit kirpma maskesi (Pixmap) */
    uint32_t font;
};

struct res { uint32_t id; int type, owner; void *p; };

struct cl {
    int fd;
    bool used, setup;
    uint8_t *in;
    int inlen, incap;
    uint8_t *out;
    int outlen, outcap;
    uint16_t seq;
    bool bigreq;
};

static struct cl cls[MAXCL];
static struct xwin root;
static struct res *rt;
static int rtcap = 4096, rtcount;
static uint32_t focus_win = ROOT;
static bool xdebug;
static bool no_shm;                        /* /etc/xshm-yok: MIT-SHM kapali (karsilastirma icin) */
static int ptr_x, ptr_y;
static struct xwin *ptr_win;
static uint32_t ptr_state;
static uint32_t sel_owner[64], sel_atom[64];
static int nsel;
static uint64_t t0;
static bool tree_changed;                  /* ust duzey pencere silindi: dongu listesini yenile */

static uint32_t now_ms(void) { return (uint32_t)(uptime_ms() - t0); }

/* ---------------------------------------------------------------- atomlar */
static const char *const pre_atoms[] = { "", "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL", "COLORMAP", "CURSOR",
    "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2", "CUT_BUFFER3", "CUT_BUFFER4", "CUT_BUFFER5", "CUT_BUFFER6", "CUT_BUFFER7",
    "DRAWABLE", "FONT", "INTEGER", "PIXMAP", "POINT", "RECTANGLE", "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP",
    "RGB_BLUE_MAP", "RGB_DEFAULT_MAP", "RGB_GRAY_MAP", "RGB_GREEN_MAP", "RGB_RED_MAP", "STRING", "VISUALID", "WINDOW",
    "WM_COMMAND", "WM_HINTS", "WM_CLIENT_MACHINE", "WM_ICON_NAME", "WM_ICON_SIZE", "WM_NAME", "WM_NORMAL_HINTS",
    "WM_SIZE_HINTS", "WM_ZOOM_HINTS", "MIN_SPACE", "NORM_SPACE", "MAX_SPACE", "END_SPACE", "SUPERSCRIPT_X", "SUPERSCRIPT_Y",
    "SUBSCRIPT_X", "SUBSCRIPT_Y", "UNDERLINE_POSITION", "UNDERLINE_THICKNESS", "STRIKEOUT_ASCENT", "STRIKEOUT_DESCENT",
    "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH", "WEIGHT", "POINT_SIZE", "RESOLUTION", "COPYRIGHT", "NOTICE", "FONT_NAME",
    "FAMILY_NAME", "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR" };
#define NPRE 69
static char **atoms;
static int natoms, atomcap;

static uint32_t atom_intern(const char *s, int n, bool only_if_exists) {
    for (int i = 1; i < natoms; i++) if ((int)strlen(atoms[i]) == n && !memcmp(atoms[i], s, (size_t)n)) return (uint32_t)i;
    if (only_if_exists) return 0;
    if (natoms == atomcap) { atomcap *= 2; atoms = realloc(atoms, sizeof(char *) * (size_t)atomcap); }
    char *c = malloc((size_t)n + 1);
    memcpy(c, s, (size_t)n);
    c[n] = 0;
    atoms[natoms] = c;
    return (uint32_t)natoms++;
}
static const char *atom_name(uint32_t a) { return a && (int)a < natoms ? atoms[a] : 0; }
static uint32_t A_WM_PROTOCOLS, A_WM_DELETE, A_NET_WM_NAME, A_UTF8;

/* ---------------------------------------------------------------- kaynaklar */
static uint32_t rhash(uint32_t id) { return (id * 2654435761u) & (uint32_t)(rtcap - 1); }
static void res_add(uint32_t id, int type, int owner, void *p) {
    if (rtcount * 2 >= rtcap) {                        /* buyut */
        struct res *old = rt;
        int oc = rtcap;
        rtcap *= 2;
        rt = calloc((size_t)rtcap, sizeof *rt);
        rtcount = 0;
        for (int i = 0; i < oc; i++) if (old[i].type > 0) res_add(old[i].id, old[i].type, old[i].owner, old[i].p);
        free(old);
    }
    uint32_t h = rhash(id);
    while (rt[h].type > 0) { if (rt[h].id == id) break; h = (h + 1) & (uint32_t)(rtcap - 1); }
    if (rt[h].type <= 0) rtcount++;
    rt[h].id = id; rt[h].type = type; rt[h].owner = owner; rt[h].p = p;
}
static struct res *res_get(uint32_t id) {
    uint32_t h = rhash(id);
    for (int i = 0; i < rtcap; i++) {
        if (rt[h].type == 0) return 0;
        if (rt[h].type > 0 && rt[h].id == id) return &rt[h];
        h = (h + 1) & (uint32_t)(rtcap - 1);
    }
    return 0;
}
static void res_del(uint32_t id) { struct res *r = res_get(id); if (r) { r->type = -1; rtcount--; } }
static struct xwin *win_get(uint32_t id) {
    if (id == ROOT) return &root;
    struct res *r = res_get(id);
    return r && r->type == R_WIN ? r->p : 0;
}

/* ---------------------------------------------------------------- cikti */
static void put16(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint32_t g16(const uint8_t *b) { return (uint32_t)(b[0] | b[1] << 8); }
static uint32_t g32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static int16_t gs16(const uint8_t *b) { return (int16_t)g16(b); }

static void out_raw(struct cl *c, const void *p, int n) {
    if (c->outlen + n > c->outcap) {
        int nc = c->outcap ? c->outcap * 2 : 65536;
        while (nc < c->outlen + n) nc *= 2;
        uint8_t *nb = realloc(c->out, (size_t)nc);
        if (!nb) return;
        c->out = nb;
        c->outcap = nc;
    }
    memcpy(c->out + c->outlen, p, (size_t)n);
    c->outlen += n;
}

/* 32 baytlik yanit basligi + ek veri */
static void reply(struct cl *c, uint8_t *r32, const void *extra, int elen) {
    int pad = (4 - (elen & 3)) & 3;
    r32[0] = 1;
    put16(r32 + 2, c->seq);
    put32(r32 + 4, (uint32_t)((elen + pad) / 4));
    out_raw(c, r32, 32);
    if (elen) out_raw(c, extra, elen);
    static const uint8_t z[4];
    if (pad) out_raw(c, z, pad);
}
static void error(struct cl *c, int code, uint32_t val, int major) {
    uint8_t e[32] = {0};
    e[0] = 0; e[1] = (uint8_t)code;
    put16(e + 2, c->seq);
    put32(e + 4, val);
    e[10] = (uint8_t)major;
    out_raw(c, e, 32);
}
static void send_event(int ci, uint8_t *ev) {
    struct cl *c = &cls[ci];
    if (!c->used || !c->setup) return;
    if ((ev[0] & 0x7F) != 11) put16(ev + 2, c->seq);   /* KeymapNotify haric */
    out_raw(c, ev, 32);
}

static void flush_client(struct cl *c) {
    while (c->outlen > 0) {
        long n = usock_write(c->fd, c->out, c->outlen);
        if (n <= 0) break;
        memmove(c->out, c->out + n, (size_t)(c->outlen - n));
        c->outlen -= (int)n;
    }
}

/* pencereye maske ile olay dagit (secen tum istemciler) */
static bool deliver(struct xwin *w, uint32_t mask, uint8_t *ev) {
    bool any = false;
    for (int i = 0; i < w->nsel; i++)
        if (w->sel[i].mask & mask) { send_event(w->sel[i].cl, ev); any = true; }
    return any;
}

/* ---------------------------------------------------------------- pencere yardimcilari */
static struct xwin *top_of(struct xwin *w) {
    while (w && w->parent && w->parent != &root) w = w->parent;
    return w && w != &root ? w : 0;
}
static bool viewable(struct xwin *w) {
    for (; w && w != &root; w = w->parent) if (!w->mapped) return false;
    return true;
}
/* ust duzeye gore konum */
static void top_pos(struct xwin *w, int *x, int *y) {
    *x = *y = 0;
    for (; w && w->parent && w->parent != &root; w = w->parent) { *x += w->x + w->parent->bw * 0; *y += w->y; }
}

struct dctx { uint32_t *px; int pitch, w, h, ox, oy; rect_t clip; struct xwin *top; int depth; };

static bool drawable(uint32_t id, struct dctx *d) {
    memset(d, 0, sizeof *d);
    struct res *r = id == ROOT ? 0 : res_get(id);
    if (r && r->type == R_PIX) {
        struct xpix *p = r->p;
        d->px = p->px; d->pitch = p->w; d->w = p->w; d->h = p->h;
        d->clip = rect_make(0, 0, p->w, p->h);
        d->depth = p->depth;
        return true;
    }
    struct xwin *w = r && r->type == R_WIN ? r->p : 0;
    if (!w || w->input_only) return false;
    struct xwin *t = top_of(w);
    if (!t || !t->top || !viewable(w)) return false;
    canvas_t *c = &t->top->c;
    d->px = c->px; d->pitch = c->pitch; d->w = c->w; d->h = c->h; d->top = t; d->depth = t->depth == 32 ? 32 : 24;
    int x, y;
    top_pos(w, &x, &y);
    d->ox = x; d->oy = y;
    rect_t cl = rect_make(x, y, w->w, w->h);
    for (struct xwin *p = w->parent; p && p != t && p != &root; p = p->parent) {
        int px, py;
        top_pos(p, &px, &py);
        cl = rect_intersect(cl, rect_make(px, py, p->w, p->h));
    }
    d->clip = rect_intersect(cl, rect_make(0, 0, c->w, c->h));
    return true;
}

static void dirty_add(struct xwin *t, rect_t r) {
    if (!t->top) return;
    r = rect_intersect(r, rect_make(0, 0, t->top->w, t->top->h));
    if (rect_empty(r)) return;
    t->drect = t->dirty ? rect_union(t->drect, r) : r;
    t->dirty = true;
}
static void dirty_full(struct xwin *t) { if (t->top) dirty_add(t, rect_make(0, 0, t->top->w, t->top->h)); }
static void mark_dirty(struct dctx *d) { if (d->top) dirty_add(d->top, d->clip); }
/* cizimin kapsadigi alan (cizilebilir koordinatlari) */
static void mark_dirty_r(struct dctx *d, int x, int y, int w, int h) {
    if (d->top) dirty_add(d->top, rect_intersect(rect_make(x + d->ox, y + d->oy, w, h), d->clip));
}

/* ---------------------------------------------------------------- cizim */
static int eff_clips(struct dctx *d, struct xgc *g, rect_t *out) {
    if (!g || g->nclip < 0) { out[0] = d->clip; return d->clip.w > 0 && d->clip.h > 0; }
    int n = 0;
    for (int i = 0; i < g->nclip && n < 32; i++) {
        rect_t r = rect_make(g->clip[i].x + g->cx + d->ox, g->clip[i].y + g->cy + d->oy, g->clip[i].w, g->clip[i].h);
        r = rect_intersect(r, d->clip);
        if (r.w > 0 && r.h > 0) out[n++] = r;
    }
    return n;
}

static inline uint32_t rop(int f, uint32_t src, uint32_t dst) {
    switch (f) {
    case 0: return 0;
    case 1: return src & dst;
    case 2: return src & ~dst;
    case 4: return ~src & dst;
    case 5: return dst;
    case 6: return src ^ dst;
    case 7: return src | dst;
    case 10: return ~dst;
    case 12: return ~src;
    case 15: return 0xFFFFFFFFu;
    default: return src;
    }
}

static void fill_rect(struct dctx *d, struct xgc *g, int x, int y, int w, int h, uint32_t col) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    rect_t r = rect_make(x + d->ox, y + d->oy, w, h);
    int f = g ? g->func : 3;
    for (int i = 0; i < n; i++) {
        rect_t q = rect_intersect(r, cl[i]);
        if (q.w <= 0 || q.h <= 0) continue;
        for (int yy = q.y; yy < q.y + q.h; yy++) {
            uint32_t *row = d->px + (size_t)yy * d->pitch;
            if (f == 3) for (int xx = q.x; xx < q.x + q.w; xx++) row[xx] = col;
            else for (int xx = q.x; xx < q.x + q.w; xx++) row[xx] = rop(f, col, row[xx]) & 0xFFFFFF;
        }
    }
    mark_dirty_r(d, x, y, w, h);
}

static void plot(struct dctx *d, struct xgc *g, rect_t *cl, int n, int x, int y, uint32_t col) {
    if (g && g->cmask) {
        struct res *mr = res_get(g->cmask);
        if (mr && mr->type == R_PIX) {
            struct xpix *mp = mr->p;
            int mx = x - g->cx, my = y - g->cy;
            if (mx < 0 || my < 0 || mx >= mp->w || my >= mp->h || !mp->px[(size_t)my * mp->w + mx]) return;
        }
    }
    x += d->ox; y += d->oy;
    for (int i = 0; i < n; i++)
        if (x >= cl[i].x && y >= cl[i].y && x < cl[i].x + cl[i].w && y < cl[i].y + cl[i].h) {
            uint32_t *p = d->px + (size_t)y * d->pitch + x;
            *p = g && g->func != 3 ? rop(g->func, col, *p) & 0xFFFFFF : col;
            return;
        }
}

static void draw_line(struct dctx *d, struct xgc *g, int x0, int y0, int x1, int y1) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    if (!n) return;
    int lw = g && g->lw > 1 ? g->lw : 1;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int guard = 0; guard < 100000; guard++) {
        if (lw == 1) plot(d, g, cl, n, x0, y0, g ? g->fg : 0);
        else for (int a = -lw / 2; a < lw - lw / 2; a++) for (int b = -lw / 2; b < lw - lw / 2; b++) plot(d, g, cl, n, x0 + a, y0 + b, g ? g->fg : 0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    mark_dirty(d);
}

/* tam sayi sinus tablosu (derece * 64 birimi icin) */
static double xsin(double a) {
    while (a > 3.14159265358979) a -= 6.28318530717959;
    while (a < -3.14159265358979) a += 6.28318530717959;
    double t = a, s = a, a2 = a * a;
    for (int i = 1; i < 10; i++) { t *= -a2 / ((2 * i) * (2 * i + 1)); s += t; }
    return s;
}
static double xcos(double a) { return xsin(a + 1.5707963267949); }

static void draw_arc(struct dctx *d, struct xgc *g, int x, int y, int w, int h, int a1, int a2, bool fill) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    if (!n || w <= 0 || h <= 0) return;
    double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0;
    if (a2 > 360 * 64) a2 = 360 * 64;
    if (a2 < -360 * 64) a2 = -360 * 64;
    double s = a1 / 64.0 * 3.14159265358979 / 180, e = (a1 + a2) / 64.0 * 3.14159265358979 / 180;
    bool full = a2 >= 360 * 64 || a2 <= -360 * 64;
    if (fill && full) {
        for (int yy = 0; yy < h; yy++) {
            double fy = (yy + 0.5 - ry) / ry;
            double q = 1 - fy * fy;
            if (q < 0) continue;
            double sq; __asm__("sqrtsd %1, %0" : "=x"(sq) : "x"(q));
            int hw = (int)(rx * sq + 0.5);
            for (int xx = (int)cx - hw; xx < (int)cx + hw; xx++) plot(d, g, cl, n, xx, y + yy, g->fg);
        }
    } else {
        int steps = (int)((rx + ry) * 2) + 16;
        double lx = 0, ly = 0;
        for (int i = 0; i <= steps; i++) {
            double t = s + (e - s) * i / steps;
            double px = cx + rx * xcos(t), py = cy - ry * xsin(t);
            if (fill) { int ix0 = (int)cx, iy0 = (int)cy; (void)ix0; (void)iy0;
                /* dilim: merkezden kenara cizgiler */
                int k = (int)(rx > ry ? rx : ry);
                for (int j = 0; j <= k; j++) plot(d, g, cl, n, (int)(cx + (px - cx) * j / k), (int)(cy + (py - cy) * j / k), g->fg);
            } else if (i) {
                draw_line(d, g, (int)lx, (int)ly, (int)px, (int)py);
            }
            lx = px; ly = py;
        }
    }
    mark_dirty_r(d, x - 8, y - 8, w + 16, h + 16);
}

static void fill_poly(struct dctx *d, struct xgc *g, int *xs, int *ys, int np) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    if (!n || np < 3) return;
    int miny = ys[0], maxy = ys[0];
    for (int i = 1; i < np; i++) { if (ys[i] < miny) miny = ys[i]; if (ys[i] > maxy) maxy = ys[i]; }
    int xi[256];
    for (int y = miny; y <= maxy; y++) {
        int k = 0;
        for (int i = 0; i < np && k < 256; i++) {
            int j = (i + 1) % np;
            int y0 = ys[i], y1 = ys[j];
            if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) xi[k++] = xs[i] + (y - y0) * (xs[j] - xs[i]) / (y1 - y0);
        }
        for (int a = 1; a < k; a++) { int v = xi[a], b = a - 1; while (b >= 0 && xi[b] > v) { xi[b + 1] = xi[b]; b--; } xi[b + 1] = v; }
        for (int a = 0; a + 1 < k; a += 2) for (int x = xi[a]; x < xi[a + 1]; x++) plot(d, g, cl, n, x, y, g->fg);
    }
    int minx = xs[0], maxx = xs[0];
    for (int i = 1; i < np; i++) { if (xs[i] < minx) minx = xs[i]; if (xs[i] > maxx) maxx = xs[i]; }
    mark_dirty_r(d, minx, miny, maxx - minx + 1, maxy - miny + 1);
}

/* ---------------------------------------------------------------- yazitipi */
static int font_w = 8, font_h = 16, font_asc = 13;
static void draw_text(struct dctx *d, struct xgc *g, int x, int y, const char *s, int len, bool image) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    if (!n) return;
    if (image) fill_rect(d, g, x, y - font_asc, len * font_w, font_h, g->bg);
    canvas_t c;
    gfx_canvas(&c, d->px, d->w, d->h, d->pitch);
    for (int i = 0; i < n; i++) {
        c.clip = cl[i];
        /* tek genislikli: karakter karakter yerlestir */
        int px = x + d->ox;
        for (int k = 0; k < len;) {
            int l = 1;
            uint8_t ch = (uint8_t)s[k];
            if (ch >= 0xC0) { while (k + l < len && ((uint8_t)s[k + l] & 0xC0) == 0x80) l++; }
            gfx_font_text_n(&c, px, y + d->oy - font_asc, s + k, l, g->fg, FONT_MONO);
            px += font_w;
            k += l;
        }
    }
    mark_dirty_r(d, x, y - font_asc, len * font_w, font_h);
}

/* ---------------------------------------------------------------- klavye */
#define KC_SPECIAL 103
static const uint32_t special_ks[] = { 0xff0d, 0xff08, 0xff09, 0xff1b, 0xffff, 0xff50, 0xff51, 0xff52, 0xff53, 0xff54, 0xff57,
                                       0xff55, 0xff56, 0xffe1, 0xffe3, 0xffe9, 0xffeb };
#define NSPECIAL 17
static const uint32_t extra_cp[] = { 0xE7, 0xC7, 0x11F, 0x11E, 0x131, 0x130, 0xF6, 0xD6, 0x15F, 0x15E, 0xFC, 0xDC, 0xE9, 0xC9, 0xE0,
                                     0xE8, 0xE2, 0xEA, 0xEE, 0xF4, 0xFB, 0xE4, 0xEB, 0xEF, 0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1,
                                     0x20AC, 0xA3, 0xB0, 0xA7, 0xDF, 0xC4, 0xE5, 0xC5, 0xF8, 0xD8, 0xE6, 0xC6 };
#define NEXTRA 42
#define KC_EXTRA (KC_SPECIAL + NSPECIAL)

static uint32_t cp_keysym(uint32_t cp) {
    switch (cp) {
    case 0x11F: return 0x2bb; case 0x11E: return 0x2ab; case 0x131: return 0x2b9; case 0x130: return 0x2a9;
    case 0x15F: return 0x1ba; case 0x15E: return 0x1aa; case 0x20AC: return 0x20ac;
    }
    return cp < 0x100 ? cp : 0x01000000 | cp;
}
static uint32_t keycode_keysym(int kc) {
    if (kc >= 8 && kc < 8 + 95) return (uint32_t)(0x20 + kc - 8);
    if (kc >= KC_SPECIAL && kc < KC_SPECIAL + NSPECIAL) return special_ks[kc - KC_SPECIAL];
    if (kc >= KC_EXTRA && kc < KC_EXTRA + NEXTRA) return cp_keysym(extra_cp[kc - KC_EXTRA]);
    return 0;
}
static int char_keycode(uint32_t cp) {
    if (cp >= 0x20 && cp < 0x7F) return 8 + (int)(cp - 0x20);
    for (int i = 0; i < NEXTRA; i++) if (extra_cp[i] == cp) return KC_EXTRA + i;
    return 0;
}

/* ---------------------------------------------------------------- pencere olaylari */
static void ev_expose(struct xwin *w) {
    if (!viewable(w) || w->input_only) return;
    if (w->has_bg) {
        struct dctx d;
        if (drawable(w->id, &d)) fill_rect(&d, 0, 0, 0, w->w, w->h, w->bg);
    }
    uint8_t ev[32] = {12};
    put32(ev + 4, w->id);
    put16(ev + 12, (uint32_t)w->w);
    put16(ev + 14, (uint32_t)w->h);
    deliver(w, 1u << 15, ev);
    for (struct xwin *c = w->first; c; c = c->next) if (c->mapped) ev_expose(c);
}

static void ev_structure(struct xwin *w, uint8_t *ev, int evoff) {
    /* StructureNotify (penceresine) + SubstructureNotify (ebeveynine) */
    put32(ev + evoff, w->id);
    deliver(w, 1u << 17, ev);
    if (w->parent) { put32(ev + evoff, w->parent->id); deliver(w->parent, 1u << 19, ev); }
}

static void ev_configure(struct xwin *w) {
    uint8_t ev[32] = {22};
    put32(ev + 8, w->id);
    put16(ev + 16, (uint32_t)w->x); put16(ev + 18, (uint32_t)w->y);
    put16(ev + 20, (uint32_t)w->w); put16(ev + 22, (uint32_t)w->h);
    put16(ev + 24, (uint32_t)w->bw);
    ev[26] = w->ovr;
    ev_structure(w, ev, 4);
}

static void set_title(struct xwin *t) {
    if (!t->top) return;
    struct prop *best = 0;
    for (struct prop *p = t->props; p; p = p->next)
        if (p->atom == A_NET_WM_NAME || (p->atom == 39 && !best)) best = p;
    char title[96] = "X11";
    if (best && best->len) { int l = best->len < 95 ? best->len : 95; memcpy(title, best->data, (size_t)l); title[l] = 0; }
    ui_title(t->top, title);
}

/* X odagi: FocusIn/FocusOut (FocusChangeMask) - GTK/Firefox pencereyi ancak bununla etkin sayar */
static void focus_ev(struct xwin *w, int code, int detail) {
    if (!w || w == &root) return;
    if (xdebug) printf("[x] odak olayi %d det %d -> %x\n", code, detail, w->id);
    uint8_t ev[32] = {(uint8_t)code, (uint8_t)detail};
    put32(ev + 4, w->id);
    ev[8] = 0;                                         /* NotifyNormal */
    deliver(w, 1u << 21, ev);
}
static void set_focus(uint32_t id) {
    if (id == focus_win) return;
    struct xwin *old = win_get(focus_win), *nw = win_get(id);
    if (old && old != &root) {
        focus_ev(old, 10, 3);                          /* FocusOut, NotifyNonlinear */
        struct xwin *ot = top_of(old);
        if (ot && ot != old) focus_ev(ot, 10, 1);
    }
    focus_win = id;
    if (nw && nw != &root) {
        struct xwin *nt = top_of(nw);
        if (nt && nt != nw) focus_ev(nt, 9, 1);        /* FocusIn, NotifyVirtual */
        focus_ev(nw, 9, 3);                            /* FocusIn, NotifyNonlinear */
    }
}
static struct xwin *unfocus_pending;
static uint64_t unfocus_at;

static void map_top(struct xwin *w) {
    if (w->top) return;
    char title[48] = "X11";
    if (xdebug) printf("[x] map_top %x ovr %d derinlik %d %dx%d+%d+%d\n", w->id, w->ovr, w->depth, w->w, w->h, w->x, w->y);
    if (w->ovr) {                                      /* acilir menu/ipucu: cercevesiz, ekran konumunda */
        w->top = ui_open_popup(title, w->x, w->y, w->w, w->h, w->depth == 32 ? WIN_ALPHA : 0);
        if (!w->top) return;
        gfx_fill(&w->top->c, 0, 0, w->top->w, w->top->h, w->depth == 32 ? 0 : w->has_bg ? w->bg : 0xFFFFFF);
        dirty_full(w);
        return;
    }
    int ww = w->w < 80 ? 80 : w->w, hh = w->h < 40 ? 40 : w->h;
    if (ww > SCR_W - 40) ww = SCR_W - 40;
    if (hh > SCR_H - 120) hh = SCR_H - 120;
    w->top = ui_open_ex(title, ww, hh, WIN_RESIZABLE);
    if (!w->top) return;
    set_title(w);
    gfx_fill(&w->top->c, 0, 0, w->top->w, w->top->h, w->has_bg ? w->bg : 0xFFFFFF);
    if (w->top->w != w->w || w->top->h != w->h) { w->w = w->top->w; w->h = w->top->h; ev_configure(w); }
    dirty_full(w);
    if (!w->ovr) set_focus(w->id);
}

static void do_map(struct xwin *w) {
    if (w->mapped) return;
    w->mapped = true;
    uint8_t ev[32] = {19};
    put32(ev + 8, w->id);
    ev[12] = w->ovr;
    ev_structure(w, ev, 4);
    if (w->parent == &root) map_top(w);
    if (viewable(w)) {
        ev_expose(w);
        if (w->parent == &root) {
            uint8_t f[32] = {9, 3};
            put32(f + 4, w->id);
            deliver(w, 1u << 21, f);
        }
    }
}

static void do_unmap(struct xwin *w) {
    if (!w->mapped) return;
    w->mapped = false;
    uint8_t ev[32] = {18};
    put32(ev + 8, w->id);
    ev_structure(w, ev, 4);
    if (w->top) { ui_close(w->top); w->top = 0; tree_changed = true; }
    else if (w->parent && viewable(w->parent)) ev_expose(w->parent);
}

static void free_props(struct xwin *w) {
    for (struct prop *p = w->props, *n; p; p = n) { n = p->next; free(p->data); free(p); }
    w->props = 0;
}

static void destroy_win(struct xwin *w) {
    while (w->first) destroy_win(w->first);
    if (w->top) { ui_close(w->top); w->top = 0; }
    tree_changed = true;
    uint8_t ev[32] = {17};
    put32(ev + 8, w->id);
    ev_structure(w, ev, 4);
    struct xwin *p = w->parent;
    if (p) {
        if (p->first == w) p->first = w->next;
        else for (struct xwin *c = p->first; c; c = c->next) if (c->next == w) { c->next = w->next; break; }
    }
    if (ptr_win == w) ptr_win = 0;
    if (focus_win == w->id) focus_win = ROOT;
    if (unfocus_pending == w) unfocus_pending = 0;
    res_del(w->id);
    free_props(w);
    free(w);
}

/* derindeki gorunur pencere (ust duzey koordinatlariyla) */
static struct xwin *win_at(struct xwin *w, int x, int y) {
    struct xwin *hit = w;
    for (struct xwin *c = w->first; c; c = c->next) {
        if (!c->mapped) continue;
        if (x >= c->x && y >= c->y && x < c->x + c->w && y < c->y + c->h) hit = win_at(c, x - c->x, y - c->y);
    }
    return hit;
}

/* girdi olayini pencereden yukari yay */
static void input_event(struct xwin *w, int code, int detail, uint32_t mask, int tx, int ty, uint32_t state) {
    if (xdebug && code != 6) {
        printf("[x] olay %d det %d -> %x (", code, detail, w ? w->id : 0);
        for (struct xwin *c = w; c && c != &root; c = c->parent) {
            uint32_t m = 0; for (int i = 0; i < c->nsel; i++) m |= c->sel[i].mask;
            printf(" %x:%x", c->id, m);
        }
        printf(" ) odak %x\n", focus_win);
    }
    uint8_t ev[32] = {0};
    ev[0] = (uint8_t)code;
    ev[1] = (uint8_t)detail;
    put32(ev + 4, now_ms());
    put32(ev + 8, ROOT);
    {
        struct xwin *tt = top_of(w);
        put16(ev + 20, (uint32_t)(tx + (tt ? tt->x : 0))); put16(ev + 22, (uint32_t)(ty + (tt ? tt->y : 0)));
    }
    put16(ev + 28, state);
    ev[30] = 1;
    uint32_t child = 0;
    for (struct xwin *c = w; c && c != &root; c = c->parent) {
        int wx, wy;
        top_pos(c, &wx, &wy);
        put32(ev + 12, c->id);
        put32(ev + 16, child);
        put16(ev + 24, (uint32_t)(tx - wx)); put16(ev + 26, (uint32_t)(ty - wy));
        if (deliver(c, mask, ev)) return;
        if (c->dont_prop & mask) return;
        child = c->id;
    }
}

static uint32_t gmods(uint32_t m) { return (m & MOD_SHIFT ? 1 : 0) | (m & MOD_CTRL ? 4 : 0) | (m & MOD_ALT ? 8 : 0); }

static void handle_ui(struct xwin *t, struct gui_event *e) {
    switch (e->type) {
    case EV_CLOSE:
        if (t->wm_delete) {
            uint8_t ev[32] = {33, 32};
            put32(ev + 4, t->id);
            put32(ev + 8, A_WM_PROTOCOLS);
            put32(ev + 12, A_WM_DELETE);
            put32(ev + 16, now_ms());
            send_event(t->owner, ev);
        } else if (t->owner >= 0 && cls[t->owner].used) {
            /* WM_DELETE_WINDOW yok: istemcinin baglantisini kes */
            extern void drop_client(int ci);
            drop_client(t->owner);
        }
        break;
    case EV_MOVED:                                     /* LumanovOS penceresi tasindi: kok konumu */
        if (!t->ovr && (t->x != e->x || t->y != e->y)) { t->x = e->x; t->y = e->y; ev_configure(t); }
        break;
    case EV_FOCUS:
        if (e->x) {                                    /* odak geldi */
            if (unfocus_pending == t) unfocus_pending = 0;
            if (t->ovr) { unfocus_pending = 0; break; } /* acilir menu: ana pencere odakta kalir */
            unfocus_pending = 0;
            if (top_of(win_get(focus_win)) != t) set_focus(t->id);
        } else if (!t->ovr && top_of(win_get(focus_win)) == t) {
            unfocus_pending = t;                       /* baska bir X penceresine gecis olabilir */
            unfocus_at = uptime_ms();
        }
        break;
    case EV_RESIZE:
        t->w = t->top->w;
        t->h = t->top->h;
        gfx_fill(&t->top->c, 0, 0, t->w, t->h, t->depth == 32 ? 0 : t->has_bg ? t->bg : 0xFFFFFF);
        ev_configure(t);
        ev_expose(t);
        dirty_full(t);
        break;
    case EV_MOUSE_MOVE: {
        ptr_x = e->x; ptr_y = e->y;
        struct xwin *w = win_at(t, e->x, e->y);
        if (w != ptr_win) {
            if (ptr_win && ptr_win != &root) input_event(ptr_win, 8, 0, 1u << 5, e->x, e->y, ptr_state);
            input_event(w, 7, 0, 1u << 4, e->x, e->y, ptr_state);
            ptr_win = w;
        }
        uint32_t mask = 1u << 6;
        if (ptr_state & 0x1F00) mask |= 1u << 13 | (ptr_state & 0x100 ? 1u << 8 : 0) | (ptr_state & 0x200 ? 1u << 9 : 0) | (ptr_state & 0x400 ? 1u << 10 : 0);
        input_event(w, 6, 0, mask, e->x, e->y, ptr_state);
        break;
    }
    case EV_MOUSE_DOWN:
    case EV_MOUSE_UP: {
        ptr_x = e->x; ptr_y = e->y;
        if (!t->ovr && top_of(win_get(focus_win)) != t) set_focus(t->id);
        int b = e->buttons & 1 ? 1 : e->buttons & 4 ? 2 : e->buttons & 2 ? 3 : 1;
        struct xwin *w = win_at(t, e->x, e->y);
        uint32_t st = ptr_state | gmods(e->mods);
        if (e->type == EV_MOUSE_DOWN) { input_event(w, 4, b, 1u << 2, e->x, e->y, st); ptr_state |= 0x100u << (b - 1); }
        else {
            /* birakma: basili tum dugmeler icin */
            for (int k = 1; k <= 3; k++) if (ptr_state & (0x100u << (k - 1))) { input_event(w, 5, k, 1u << 3, e->x, e->y, st); }
            ptr_state &= ~0x1F00u;
        }
        break;
    }
    case EV_SCROLL: {
        struct xwin *w = win_at(t, ptr_x, ptr_y);
        int b = e->y > 0 ? 5 : 4, n = e->y > 0 ? e->y : -e->y;
        if (n > 5) n = 5;
        for (int i = 0; i < n; i++) {
            input_event(w, 4, b, 1u << 2, ptr_x, ptr_y, ptr_state);
            input_event(w, 5, b, 1u << 3, ptr_x, ptr_y, ptr_state | (0x100u << (b - 1)));
        }
        break;
    }
    case EV_KEY: {
        int kc = 0;
        switch (e->key) {
        case KEY_CHAR: kc = char_keycode(e->ch); break;
        case KEY_ENTER: kc = KC_SPECIAL + 0; break;
        case KEY_BACKSPACE: kc = KC_SPECIAL + 1; break;
        case KEY_TAB: kc = KC_SPECIAL + 2; break;
        case KEY_ESC: kc = KC_SPECIAL + 3; break;
        case KEY_DELETE: kc = KC_SPECIAL + 4; break;
        case KEY_HOME: kc = KC_SPECIAL + 5; break;
        case KEY_LEFT: kc = KC_SPECIAL + 6; break;
        case KEY_UP: kc = KC_SPECIAL + 7; break;
        case KEY_RIGHT: kc = KC_SPECIAL + 8; break;
        case KEY_DOWN: kc = KC_SPECIAL + 9; break;
        case KEY_END: kc = KC_SPECIAL + 10; break;
        }
        if (!kc) break;
        uint32_t st = gmods(e->mods) | ptr_state;
        /* buyuk harf kendi tus kodunda: Shift'i durumdan dusur (keysym zaten dogru) */
        if (e->key == KEY_CHAR) st &= ~1u;
        struct xwin *fw = win_get(focus_win);
        if (!fw || fw == &root) fw = t;
        struct xwin *pw = top_of(fw) == t ? win_at(t, ptr_x, ptr_y) : fw;
        if (!pw || top_of(pw) != top_of(fw)) pw = fw;
        input_event(pw, 2, kc, 1u << 0, ptr_x, ptr_y, st);
        input_event(pw, 3, kc, 1u << 1, ptr_x, ptr_y, st);
        break;
    }
    }
}

/* ---------------------------------------------------------------- ozellikler */
static struct prop *prop_find(struct xwin *w, uint32_t a) {
    for (struct prop *p = w->props; p; p = p->next) if (p->atom == a) return p;
    return 0;
}

static void prop_notify(struct xwin *w, uint32_t atom, int state) {
    uint8_t ev[32] = {28};
    put32(ev + 4, w->id);
    put32(ev + 8, atom);
    put32(ev + 12, now_ms());
    ev[16] = (uint8_t)state;
    deliver(w, 1u << 22, ev);
}

/* ---------------------------------------------------------------- istemciler */
static void remove_sel_of(struct xwin *w, int ci) {
    for (int i = 0; i < w->nsel; i++) if (w->sel[i].cl == ci) { w->sel[i] = w->sel[--w->nsel]; i--; }
    for (struct xwin *c = w->first; c; c = c->next) remove_sel_of(c, ci);
}

void drop_client(int ci) {
    struct cl *c = &cls[ci];
    if (!c->used) return;
    /* istemcinin kaynaklari */
    for (int i = 0; i < rtcap; i++) {
        struct res *r = &rt[i];
        if (r->type <= 0 || r->owner != ci) continue;
        if (r->type == R_WIN) {
            struct xwin *w = r->p;
            if (w->parent && (w->parent == &root || !(res_get(w->parent->id) && res_get(w->parent->id)->owner == ci))) { destroy_win(w); i = -1; continue; }
        }
    }
    for (int i = 0; i < rtcap; i++) {
        struct res *r = &rt[i];
        if (r->type <= 0 || r->owner != ci) continue;
        if (r->type == R_PIX) { struct xpix *p = r->p; free(p->px); free(p); }
        else if (r->type == R_GC) free(r->p);
        else if (r->type == R_SHMSEG) { struct xshm *m = r->p; shm_unmap(m->addr); free(m); }
        if (r->type != R_WIN) { r->type = -1; rtcount--; }
    }
    /* olay maskelerinden cikar */
    remove_sel_of(&root, ci);
    close(c->fd);
    free(c->in);
    free(c->out);
    memset(c, 0, sizeof *c);
}

static void setup_reply(struct cl *c, int ci) {
    static const char vendor[] = "LumanovOS";
    int vlen = (int)sizeof vendor - 1, vpad = (4 - vlen % 4) % 4;
    uint8_t b[512];
    memset(b, 0, sizeof b);
    int o = 8;
    put32(b + o, 11800000); o += 4;                        /* release */
    put32(b + o, (uint32_t)(ci + 1) << 21); o += 4;       /* resource-id-base */
    put32(b + o, 0x001FFFFF); o += 4;                      /* mask */
    put32(b + o, 0); o += 4;
    put16(b + o, (uint32_t)vlen); o += 2;
    put16(b + o, 65535); o += 2;
    b[o++] = 1;                                            /* ekran */
    b[o++] = 3;                                            /* bicim */
    b[o++] = 0; b[o++] = 0; b[o++] = 32; b[o++] = 32; b[o++] = 8; b[o++] = 255;
    o += 4;
    memcpy(b + o, vendor, (size_t)vlen); o += vlen + vpad;
    uint8_t fm[3][3] = {{1, 1, 32}, {24, 32, 32}, {32, 32, 32}};
    for (int i = 0; i < 3; i++) { b[o] = fm[i][0]; b[o + 1] = fm[i][1]; b[o + 2] = fm[i][2]; o += 8; }
    put32(b + o, ROOT); put32(b + o + 4, CMAP); put32(b + o + 8, 0xFFFFFF); put32(b + o + 12, 0);
    put32(b + o + 16, 0);
    put16(b + o + 20, SCR_W); put16(b + o + 22, SCR_H); put16(b + o + 24, SCR_W * 254 / 960); put16(b + o + 26, SCR_H * 254 / 960);
    put16(b + o + 28, 1); put16(b + o + 30, 1);
    put32(b + o + 32, VIS24);
    b[o + 36] = 0; b[o + 37] = 0; b[o + 38] = 24; b[o + 39] = 3;
    o += 40;
    /* derinlik 24 + gorsel */
    b[o] = 24; put16(b + o + 2, 1); o += 8;
    put32(b + o, VIS24); b[o + 4] = 4; b[o + 5] = 8; put16(b + o + 6, 256);
    put32(b + o + 8, 0xFF0000); put32(b + o + 12, 0xFF00); put32(b + o + 16, 0xFF); o += 24;
    b[o] = 1; o += 8;
    b[o] = 32; put16(b + o + 2, 1); o += 8;
    put32(b + o, VIS32); b[o + 4] = 4; b[o + 5] = 8; put16(b + o + 6, 256);
    put32(b + o + 8, 0xFF0000); put32(b + o + 12, 0xFF00); put32(b + o + 16, 0xFF); o += 24;
    b[0] = 1;
    put16(b + 2, 11);
    put16(b + 4, 0);
    put16(b + 6, (uint32_t)((o - 8) / 4));
    out_raw(c, b, o);
}

/* ---------------------------------------------------------------- renk adlari */
static const struct { const char *n; uint32_t c; } colors[] = {
    {"black", 0}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x00FF00}, {"blue", 0x0000FF}, {"yellow", 0xFFFF00},
    {"cyan", 0x00FFFF}, {"magenta", 0xFF00FF}, {"gray", 0xBEBEBE}, {"grey", 0xBEBEBE}, {"darkgray", 0xA9A9A9}, {"lightgray", 0xD3D3D3},
    {"lightgrey", 0xD3D3D3}, {"orange", 0xFFA500}, {"brown", 0xA52A2A}, {"navy", 0x000080}, {"purple", 0xA020F0}, {"pink", 0xFFC0CB},
    {"gray50", 0x7F7F7F}, {"gray75", 0xBFBFBF}, {"gray90", 0xE5E5E5}, {"darkgreen", 0x006400}, {"darkblue", 0x00008B},
    {"darkred", 0x8B0000}, {"lightblue", 0xADD8E6}, {"gold", 0xFFD700}, {"beige", 0xF5F5DC}, {"wheat", 0xF5DEB3}, {0, 0}
};
static bool color_name(const uint8_t *s, int n, uint32_t *out) {
    char b[64];
    int k = 0;
    for (int i = 0; i < n && k < 63; i++) if (s[i] != ' ') b[k++] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
    b[k] = 0;
    if (b[0] == '#' && (k == 7 || k == 4)) {
        uint32_t v = 0;
        for (int i = 1; i < k; i++) { int c = b[i], d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 0; v = v << 4 | (uint32_t)d; }
        if (k == 4) v = ((v >> 8 & 15) * 17) << 16 | ((v >> 4 & 15) * 17) << 8 | (v & 15) * 17;
        *out = v;
        return true;
    }
    for (int i = 0; colors[i].n; i++) if (!strcmp(colors[i].n, b)) { *out = colors[i].c; return true; }
    if (!strncmp(b, "gray", 4) || !strncmp(b, "grey", 4)) { int p = atoi(b + 4); uint32_t v = (uint32_t)(p * 255 / 100); *out = v << 16 | v << 8 | v; return true; }
    return false;
}

/* ---------------------------------------------------------------- GC */
static void gc_values(struct xgc *g, uint32_t mask, const uint8_t *v) {
    for (int bit = 0; bit < 23; bit++) {
        if (!(mask & (1u << bit))) continue;
        uint32_t x = g32(v);
        v += 4;
        switch (bit) {
        case 0: g->func = (int)x; break;
        case 2: g->fg = x & 0xFFFFFF; break;
        case 3: g->bg = x & 0xFFFFFF; break;
        case 4: g->lw = (int)x; break;
        case 5: g->lstyle = (int)x; break;
        case 8: g->fill = (int)x; break;
        case 14: g->font = x; break;
        case 15: g->subwin = (int)x; break;
        case 16: g->gexp = (int)x; break;
        case 17: g->cx = (int16_t)x; break;
        case 18: g->cy = (int16_t)x; break;
        case 19: g->cmask = x; g->nclip = -1; break;   /* clip-mask pixmap */
        }
    }
}

/* ---------------------------------------------------------------- istek isleme */
static void win_attrs(struct xwin *w, int ci, uint32_t mask, const uint8_t *v) {
    for (int bit = 0; bit < 15; bit++) {
        if (!(mask & (1u << bit))) continue;
        uint32_t x = g32(v);
        v += 4;
        switch (bit) {
        case 0: w->has_bg = false; break;              /* background-pixmap */
        case 1: w->bg = x & 0xFFFFFF; w->has_bg = true; break;
        case 9: w->ovr = x != 0; break;
        case 11: {                                     /* event-mask */
            int k;
            for (k = 0; k < w->nsel; k++) if (w->sel[k].cl == ci) break;
            if (k == w->nsel) { if (w->nsel >= 8) break; w->nsel++; w->sel[k].cl = ci; }
            w->sel[k].mask = x;
            if (!x) w->sel[k] = w->sel[--w->nsel];
            break;
        }
        case 12: w->dont_prop = x; break;
        }
    }
}

/* kok (ekran) koordinatlari: ust duzey pencerenin x,y'si ekrandaki gercek konumdur */
static uint32_t abs_x(struct xwin *w) { int x, y; top_pos(w, &x, &y); struct xwin *t = top_of(w); return (uint32_t)(x + (t ? t->x : 0)); }
static uint32_t abs_y(struct xwin *w) { int x, y; top_pos(w, &x, &y); struct xwin *t = top_of(w); return (uint32_t)(y + (t ? t->y : 0)); }

/* ZPixmap 32 bpp goruntuyu cizilebilire yaz (PutImage ve ShmPutImage ortak) */
static void put_z32(struct dctx *d, struct xgc *g, int dx, int dy, int w, int h, const uint8_t *src, size_t stride) {
    rect_t cl[32];
    int n = eff_clips(d, g, cl);
    if (!n || w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = (const uint32_t *)(const void *)(src + (size_t)y * stride);
        if (g->cmask) {
            for (int x = 0; x < w; x++) plot(d, g, cl, n, dx + x, dy + y, row[x] & 0xFFFFFF);
            continue;
        }
        int py = dy + y + d->oy;
        for (int i = 0; i < n; i++) {
            if (py < cl[i].y || py >= cl[i].y + cl[i].h) continue;
            int x0 = cl[i].x - d->ox - dx, x1 = cl[i].x + cl[i].w - d->ox - dx;
            if (x0 < 0) x0 = 0;
            if (x1 > w) x1 = w;
            if (x0 >= x1) continue;
            uint32_t *dst = d->px + (size_t)py * d->pitch + dx + d->ox;
            if (g->func == 3 && d->depth == 32) memcpy(dst + x0, row + x0, (size_t)(x1 - x0) * 4);
            else if (g->func == 3) for (int x = x0; x < x1; x++) dst[x] = row[x] & 0xFFFFFF;
            else for (int x = x0; x < x1; x++) dst[x] = rop(g->func, row[x], dst[x]) & 0xFFFFFF;
        }
    }
    mark_dirty_r(d, dx, dy, w, h);
}

/* MIT-SHM: istemci System V bolgesine cizer, sunucu dogrudan okur */
static void shm_request(int ci, struct cl *c, uint8_t *q, int qlen, uint8_t *r) {
    switch (q[1]) {
    case 0:                                            /* ShmQueryVersion */
        r[1] = 0;                                      /* paylasilan pixmap yok */
        put16(r + 8, 1); put16(r + 10, 1);
        put16(r + 12, (uint32_t)getuid()); put16(r + 14, (uint32_t)getuid());
        r[16] = 2;                                     /* ZPixmap */
        reply(c, r, 0, 0);
        break;
    case 1: {                                          /* ShmAttach */
        if (qlen < 16) break;
        unsigned long size = 0;
        uint8_t *a = shm_map_linux_sz((long)g32(q + 8), &size);
        if (!a) { error(c, 10 /* BadAccess */, g32(q + 8), SHM_MAJOR); break; }
        struct xshm *m = calloc(1, sizeof *m);
        m->addr = a; m->size = size;
        res_add(g32(q + 4), R_SHMSEG, ci, m);
        static bool said;
        if (!said || xdebug) { printf("xsunucu: MIT-SHM bolge %u eklendi (%lu KB)\n", g32(q + 8), size / 1024); said = true; }
        break;
    }
    case 2: {                                          /* ShmDetach */
        struct res *rs = res_get(g32(q + 4));
        if (!rs || rs->type != R_SHMSEG) { error(c, SHM_ERROR, g32(q + 4), SHM_MAJOR); break; }
        struct xshm *m = rs->p;
        shm_unmap(m->addr);
        free(m);
        res_del(g32(q + 4));
        break;
    }
    case 3: {                                          /* ShmPutImage */
        if (qlen < 40) break;
        struct res *rs = res_get(g32(q + 32)), *gr = res_get(g32(q + 8));
        if (!rs || rs->type != R_SHMSEG) { error(c, SHM_ERROR, g32(q + 32), SHM_MAJOR); break; }
        struct xshm *m = rs->p;
        int tw = (int)g16(q + 12), th = (int)g16(q + 14), sx = (int)g16(q + 16), sy = (int)g16(q + 18);
        int sw = (int)g16(q + 20), sh = (int)g16(q + 22), dx = gs16(q + 24), dy = gs16(q + 26), depth = q[28], fmt = q[29];
        uint32_t off = g32(q + 36);
        struct dctx d;
        if (gr && gr->type == R_GC && drawable(g32(q + 4), &d) && fmt == 2 && depth >= 24 &&
            sx + sw <= tw && sy + sh <= th && (uint64_t)off + (uint64_t)tw * th * 4 <= m->size)
            put_z32(&d, gr->p, dx, dy, sw, sh, m->addr + off + ((size_t)sy * tw + sx) * 4, (size_t)tw * 4);
        if (q[30]) {                                   /* ShmCompletion */
            uint8_t ev[32] = {SHM_EVENT};
            put32(ev + 4, g32(q + 4));
            put16(ev + 8, 3);
            ev[10] = SHM_MAJOR;
            put32(ev + 12, g32(q + 32));
            put32(ev + 16, off);
            send_event(ci, ev);
        }
        break;
    }
    case 4: {                                          /* ShmGetImage */
        if (qlen < 32) break;
        struct res *rs = res_get(g32(q + 24));
        if (!rs || rs->type != R_SHMSEG) { error(c, SHM_ERROR, g32(q + 24), SHM_MAJOR); break; }
        struct xshm *m = rs->p;
        int x = gs16(q + 8), y = gs16(q + 10), w = (int)g16(q + 12), h = (int)g16(q + 14);
        uint32_t off = g32(q + 28);
        struct dctx d;
        bool ok = drawable(g32(q + 4), &d);
        r[1] = (uint8_t)(ok ? d.depth : 24);
        put32(r + 8, ok && d.depth == 32 ? VIS32 : VIS24);
        put32(r + 12, (uint32_t)(w * h * 4));
        if ((uint64_t)off + (uint64_t)w * h * 4 <= m->size) {
            uint32_t *out = (uint32_t *)(void *)(m->addr + off);
            for (int yy = 0; yy < h; yy++)
                for (int xx = 0; xx < w; xx++) {
                    int px = x + xx + d.ox, py = y + yy + d.oy;
                    out[(size_t)yy * w + xx] = ok && px >= 0 && py >= 0 && px < d.w && py < d.h ? d.px[(size_t)py * d.pitch + px] : 0;
                }
        }
        reply(c, r, 0, 0);
        break;
    }
    default:
        error(c, 1, 0, SHM_MAJOR);                     /* BadRequest (ShmCreatePixmap vb.) */
        break;
    }
}

static bool dispatch(int ci, uint8_t *q, int qlen) {
    struct cl *c = &cls[ci];
    int op = q[0];
    uint8_t r[32];
    memset(r, 0, sizeof r);
    c->seq++;
    switch (op) {
    case 1: {                                          /* CreateWindow */
        uint32_t id = g32(q + 4), par = g32(q + 8);
        struct xwin *p = win_get(par);
        if (!p) { error(c, 3, par, op); break; }
        struct xwin *w = calloc(1, sizeof *w);
        w->id = id; w->parent = p; w->owner = ci;
        w->x = gs16(q + 12); w->y = gs16(q + 14); w->w = (int)g16(q + 16); w->h = (int)g16(q + 18); w->bw = (int)g16(q + 20);
        w->input_only = g16(q + 22) == 2;
        w->depth = q[1] ? q[1] : (p == &root ? 24 : p->depth);
        if (w->w <= 0) w->w = 1;
        if (w->h <= 0) w->h = 1;
        /* sona ekle (yigin ustu) */
        if (!p->first) p->first = w;
        else { struct xwin *t = p->first; while (t->next) t = t->next; t->next = w; }
        res_add(id, R_WIN, ci, w);
        win_attrs(w, ci, g32(q + 28), q + 32);
        uint8_t ev[32] = {16};
        put32(ev + 4, par); put32(ev + 8, id);
        put16(ev + 12, (uint32_t)w->x); put16(ev + 14, (uint32_t)w->y); put16(ev + 16, (uint32_t)w->w); put16(ev + 18, (uint32_t)w->h);
        deliver(p, 1u << 19, ev);
        break;
    }
    case 2: {                                          /* ChangeWindowAttributes */
        struct xwin *w = win_get(g32(q + 4));
        if (w) win_attrs(w, ci, g32(q + 8), q + 12);
        break;
    }
    case 3: {                                          /* GetWindowAttributes */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) { error(c, 3, g32(q + 4), op); break; }
        uint8_t e[12] = {0};
        put32(r + 8, VIS24);
        put16(r + 12, w->input_only ? 2 : 1);
        r[14] = 1; r[15] = 1;
        r[26] = w->mapped ? (viewable(w) ? 2 : 1) : 0;
        r[27] = w->ovr;
        put32(r + 28, CMAP);
        uint32_t all = 0, mine = 0;
        for (int i = 0; i < w->nsel; i++) { all |= w->sel[i].mask; if (w->sel[i].cl == ci) mine = w->sel[i].mask; }
        put32(e, all); put32(e + 4, mine); put16(e + 8, w->dont_prop);
        reply(c, r, e, 12);
        break;
    }
    case 4: {                                          /* DestroyWindow */
        struct xwin *w = win_get(g32(q + 4));
        if (w && w != &root) destroy_win(w);
        break;
    }
    case 5: {                                          /* DestroySubwindows */
        struct xwin *w = win_get(g32(q + 4));
        if (w) while (w->first) destroy_win(w->first);
        break;
    }
    case 7: {                                          /* ReparentWindow */
        struct xwin *w = win_get(g32(q + 4)), *np = win_get(g32(q + 8));
        if (!w || !np || w == &root) break;
        bool was = w->mapped;
        if (was) do_unmap(w);
        struct xwin *p = w->parent;
        if (p->first == w) p->first = w->next; else for (struct xwin *k = p->first; k; k = k->next) if (k->next == w) { k->next = w->next; break; }
        w->next = 0; w->parent = np;
        if (!np->first) np->first = w; else { struct xwin *t = np->first; while (t->next) t = t->next; t->next = w; }
        w->x = gs16(q + 12); w->y = gs16(q + 14);
        uint8_t ev[32] = {21};
        put32(ev + 8, w->id); put32(ev + 12, np->id); put16(ev + 16, (uint32_t)w->x); put16(ev + 18, (uint32_t)w->y);
        ev_structure(w, ev, 4);
        if (was) do_map(w);
        break;
    }
    case 8: {                                          /* MapWindow */
        struct xwin *w = win_get(g32(q + 4));
        if (w && w != &root) do_map(w);
        break;
    }
    case 9: {                                          /* MapSubwindows */
        struct xwin *w = win_get(g32(q + 4));
        if (w) for (struct xwin *k = w->first; k; k = k->next) do_map(k);
        break;
    }
    case 10: {                                         /* UnmapWindow */
        struct xwin *w = win_get(g32(q + 4));
        if (w && w != &root) do_unmap(w);
        break;
    }
    case 11: {                                         /* UnmapSubwindows */
        struct xwin *w = win_get(g32(q + 4));
        if (w) for (struct xwin *k = w->first; k; k = k->next) do_unmap(k);
        break;
    }
    case 12: {                                         /* ConfigureWindow */
        struct xwin *w = win_get(g32(q + 4));
        if (!w || w == &root) break;
        uint32_t m = g16(q + 8);
        const uint8_t *v = q + 12;
        int ow = w->w, oh = w->h, ox = w->x, oy = w->y;
        if (m & 1) { w->x = (int16_t)g32(v); v += 4; }
        if (m & 2) { w->y = (int16_t)g32(v); v += 4; }
        if (m & 4) { w->w = (int)g32(v); v += 4; }
        if (m & 8) { w->h = (int)g32(v); v += 4; }
        if (m & 16) { w->bw = (int)g32(v); v += 4; }
        if (m & 64) {                                  /* stack-mode: ustte = listenin sonu */
            uint32_t mode = g32(v + ((m & 32) ? 4 : 0));
            struct xwin *p = w->parent;
            if (p->first == w) p->first = w->next; else for (struct xwin *k = p->first; k; k = k->next) if (k->next == w) { k->next = w->next; break; }
            w->next = 0;
            if (mode == 1 && p->first) { w->next = p->first; p->first = w; }        /* Below */
            else if (!p->first) p->first = w; else { struct xwin *t = p->first; while (t->next) t = t->next; t->next = w; }
        }
        if (w->w <= 0) w->w = 1;
        if (w->h <= 0) w->h = 1;
        if (w->top && w->ovr) {                        /* acilir pencere: istemci konumlandirir */
            if (w->x != ox || w->y != oy || w->w != ow || w->h != oh) ui_move(w->top, w->x, w->y, w->w, w->h);
        } else if (w->top) {                           /* ust duzey: konum/boyut pencere sunucusunda */
            w->w = w->top->w; w->h = w->top->h; w->x = ox; w->y = oy;
        }
        ev_configure(w);
        if ((ow != w->w || oh != w->h || (m & 3)) && w->parent && viewable(w->parent)) ev_expose(top_of(w) ? top_of(w) : w);
        break;
    }
    case 13: break;                                    /* CirculateWindow */
    case 14: {                                         /* GetGeometry */
        uint32_t id = g32(q + 4);
        struct res *rs = res_get(id);
        r[1] = 24;
        put32(r + 8, ROOT);
        if (id == ROOT) { put16(r + 16, SCR_W); put16(r + 18, SCR_H); }
        else if (rs && rs->type == R_WIN) { struct xwin *w = rs->p; put16(r + 12, (uint32_t)w->x); put16(r + 14, (uint32_t)w->y); put16(r + 16, (uint32_t)w->w); put16(r + 18, (uint32_t)w->h); put16(r + 20, (uint32_t)w->bw); }
        else if (rs && rs->type == R_PIX) { struct xpix *p = rs->p; r[1] = (uint8_t)p->depth; put16(r + 16, (uint32_t)p->w); put16(r + 18, (uint32_t)p->h); }
        else { error(c, 9, id, op); break; }
        reply(c, r, 0, 0);
        break;
    }
    case 15: {                                         /* QueryTree */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) { error(c, 3, g32(q + 4), op); break; }
        uint32_t kids[512];
        int n = 0;
        for (struct xwin *k = w->first; k && n < 512; k = k->next) kids[n++] = k->id;
        put32(r + 8, ROOT);
        put32(r + 12, w->parent ? w->parent->id : 0);
        put16(r + 16, (uint32_t)n);
        reply(c, r, kids, n * 4);
        break;
    }
    case 16: {                                         /* InternAtom */
        int n = (int)g16(q + 4);
        put32(r + 8, atom_intern((const char *)q + 8, n, q[1] != 0));
        reply(c, r, 0, 0);
        break;
    }
    case 17: {                                         /* GetAtomName */
        const char *nm = atom_name(g32(q + 4));
        if (!nm) { error(c, 5, g32(q + 4), op); break; }
        put16(r + 8, (uint32_t)strlen(nm));
        reply(c, r, nm, (int)strlen(nm));
        break;
    }
    case 18: {                                         /* ChangeProperty */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) { error(c, 3, g32(q + 4), op); break; }
        uint32_t atom = g32(q + 8), type = g32(q + 12);
        int fmt = q[16], n = (int)g32(q + 20), bytes = n * (fmt / 8);
        if (bytes < 0 || 24 + bytes > qlen) break;
        struct prop *p = prop_find(w, atom);
        if (!p) { p = calloc(1, sizeof *p); p->atom = atom; p->next = w->props; w->props = p; }
        int mode = q[1];
        if (mode == 0 || p->format != fmt) {
            free(p->data);
            p->data = malloc((size_t)bytes + 1);
            memcpy(p->data, q + 24, (size_t)bytes);
            p->len = bytes;
        } else {
            uint8_t *nd = malloc((size_t)(p->len + bytes) + 1);
            if (mode == 1) { memcpy(nd, q + 24, (size_t)bytes); memcpy(nd + bytes, p->data, (size_t)p->len); }
            else { memcpy(nd, p->data, (size_t)p->len); memcpy(nd + p->len, q + 24, (size_t)bytes); }
            free(p->data);
            p->data = nd;
            p->len += bytes;
        }
        p->type = type;
        p->format = fmt;
        if (atom == A_WM_PROTOCOLS && fmt == 32)
            for (int i = 0; i + 4 <= p->len; i += 4) if (g32(p->data + i) == A_WM_DELETE) w->wm_delete = true;
        if ((atom == 39 || atom == A_NET_WM_NAME) && w->parent == &root) set_title(w);
        prop_notify(w, atom, 0);
        break;
    }
    case 19: {                                         /* DeleteProperty */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) break;
        uint32_t atom = g32(q + 8);
        for (struct prop **pp = &w->props; *pp; pp = &(*pp)->next)
            if ((*pp)->atom == atom) { struct prop *p = *pp; *pp = p->next; free(p->data); free(p); prop_notify(w, atom, 1); break; }
        break;
    }
    case 20: {                                         /* GetProperty */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) { error(c, 3, g32(q + 4), op); break; }
        uint32_t atom = g32(q + 8), type = g32(q + 12), off = g32(q + 16) * 4, len = g32(q + 20) * 4;
        struct prop *p = prop_find(w, atom);
        if (!p) { reply(c, r, 0, 0); break; }
        r[1] = (uint8_t)p->format;
        put32(r + 8, p->type);
        if (type && type != p->type) { put32(r + 12, (uint32_t)p->len); reply(c, r, 0, 0); break; }
        if (off > (uint32_t)p->len) { error(c, 2, off, op); break; }
        uint32_t n = (uint32_t)p->len - off;
        if (n > len) n = len;
        put32(r + 12, (uint32_t)p->len - off - n);
        put32(r + 16, p->format ? n / (uint32_t)(p->format / 8) : 0);
        reply(c, r, p->data + off, (int)n);
        if (q[1] && off + n >= (uint32_t)p->len) {
            for (struct prop **pp = &w->props; *pp; pp = &(*pp)->next)
                if (*pp == p) { *pp = p->next; free(p->data); free(p); prop_notify(w, atom, 1); break; }
        }
        break;
    }
    case 21: {                                         /* ListProperties */
        struct xwin *w = win_get(g32(q + 4));
        if (!w) { error(c, 3, g32(q + 4), op); break; }
        uint32_t a[256];
        int n = 0;
        for (struct prop *p = w->props; p && n < 256; p = p->next) a[n++] = p->atom;
        put16(r + 8, (uint32_t)n);
        reply(c, r, a, n * 4);
        break;
    }
    case 22: {                                         /* SetSelectionOwner */
        uint32_t ow = g32(q + 4), sel = g32(q + 8);
        int k;
        for (k = 0; k < nsel; k++) if (sel_atom[k] == sel) break;
        if (k == nsel && nsel < 64) nsel++;
        if (k < 64) {
            uint32_t old = sel_owner[k];
            if (old && old != ow && win_get(old)) {
                uint8_t ev[32] = {29};
                put32(ev + 4, now_ms()); put32(ev + 8, old); put32(ev + 12, sel);
                struct res *rs = res_get(old);
                if (rs) send_event(rs->owner, ev);
            }
            sel_atom[k] = sel; sel_owner[k] = ow;
        }
        break;
    }
    case 23: {                                         /* GetSelectionOwner */
        uint32_t sel = g32(q + 4);
        for (int k = 0; k < nsel; k++) if (sel_atom[k] == sel) put32(r + 8, win_get(sel_owner[k]) ? sel_owner[k] : 0);
        /* pencere sunucusu her pencereyi ayri tamponda birlestirir: "kompozitor var" de.
         * GTK/Firefox acilir pencerelerde 32 bit ARGB gorsel kullanir (saydam golge/koseler). */
        { const char *an = atom_name(sel); if (an && !strcmp(an, "_NET_WM_CM_S0")) put32(r + 8, ROOT); }
        reply(c, r, 0, 0);
        break;
    }
    case 24: {                                         /* ConvertSelection */
        uint32_t req = g32(q + 4), sel = g32(q + 8), target = g32(q + 12), prop = g32(q + 16), t = g32(q + 20);
        uint32_t owner = 0;
        for (int k = 0; k < nsel; k++) if (sel_atom[k] == sel) owner = sel_owner[k];
        struct res *rs = owner ? res_get(owner) : 0;
        if (rs) {                                      /* SelectionRequest sahibine */
            uint8_t ev[32] = {30};
            put32(ev + 4, t); put32(ev + 8, owner); put32(ev + 12, req); put32(ev + 16, sel); put32(ev + 20, target); put32(ev + 24, prop);
            send_event(rs->owner, ev);
        } else {
            uint8_t ev[32] = {31};
            put32(ev + 4, t); put32(ev + 8, req); put32(ev + 12, sel); put32(ev + 16, target); put32(ev + 20, 0);
            send_event(ci, ev);
        }
        break;
    }
    case 25: {                                         /* SendEvent */
        uint32_t dest = g32(q + 4), mask = g32(q + 8);
        uint8_t ev[32];
        memcpy(ev, q + 12, 32);
        ev[0] |= 0x80;
        struct xwin *w = dest == 0 || dest == 1 ? win_get(focus_win) : win_get(dest);
        if (!w) break;
        if (!mask) { struct res *rs = w == &root ? 0 : res_get(w->id); if (rs) send_event(rs->owner, ev); }
        else if (!deliver(w, mask, ev) && q[1]) for (struct xwin *p = w->parent; p; p = p->parent) if (deliver(p, mask, ev)) break;
        break;
    }
    case 26:                                           /* GrabPointer */
    case 31:                                           /* GrabKeyboard */
        if (xdebug) printf("[x] grab %d pencere %x\n", q[0], g32(q + 4));
        reply(c, r, 0, 0);
        break;
    case 38: {                                         /* QueryPointer */
        r[1] = 1;                                      /* same-screen */
        put32(r + 8, ROOT);
        struct xwin *w = win_get(g32(q + 4));
        struct xwin *pt = ptr_win ? top_of(ptr_win) : 0;
        int rx = ptr_x + (pt ? pt->x : 0), ry = ptr_y + (pt ? pt->y : 0);
        put16(r + 16, (uint32_t)rx); put16(r + 18, (uint32_t)ry);
        uint32_t child = 0;
        int wx = 0, wy = 0;
        if (!w || w == &root) {
            /* kokten: isaretcinin uzerindeki ust duzey pencere (GTK bununla isaretciyi bulur) */
            if (pt && pt->mapped) child = pt->id;
            wx = ptr_x - rx; wy = ptr_y - ry;          /* win_x = kok koordinati */
        } else {
            top_pos(w, &wx, &wy);
            if (pt && top_of(w) == pt) {
                int lx = ptr_x - wx, ly = ptr_y - wy;
                for (struct xwin *c = w->first; c; c = c->next)
                    if (c->mapped && lx >= c->x && ly >= c->y && lx < c->x + c->w && ly < c->y + c->h) child = c->id;
            }
        }
        put32(r + 12, child);
        put16(r + 20, (uint32_t)(ptr_x - wx)); put16(r + 22, (uint32_t)(ptr_y - wy));
        put16(r + 24, ptr_state);
        reply(c, r, 0, 0);
        break;
    }
    case 39:                                           /* GetMotionEvents */
        reply(c, r, 0, 0);
        break;
    case 40: {                                         /* TranslateCoordinates */
        struct xwin *s = win_get(g32(q + 4)), *d = win_get(g32(q + 8));
        int sx = gs16(q + 12), sy = gs16(q + 14);
        r[1] = 1;
        int ax = sx + (s && s != &root ? (int)abs_x(s) : 0), ay = sy + (s && s != &root ? (int)abs_y(s) : 0);
        int dx = d && d != &root ? (int)abs_x(d) : 0, dy = d && d != &root ? (int)abs_y(d) : 0;
        put16(r + 12, (uint32_t)(ax - dx)); put16(r + 14, (uint32_t)(ay - dy));
        reply(c, r, 0, 0);
        break;
    }
    case 42: if (g32(q + 4) > 1 && win_get(g32(q + 4))) set_focus(g32(q + 4)); break;   /* SetInputFocus */
    case 43:                                           /* GetInputFocus */
        r[1] = 1;
        put32(r + 8, focus_win);
        reply(c, r, 0, 0);
        break;
    case 44: {                                         /* QueryKeymap */
        uint8_t k[8] = {0};
        put32(r + 4, 2);
        reply(c, r, k, 8);
        break;
    }
    case 45: {                                         /* OpenFont */
        res_add(g32(q + 4), R_FONT, ci, 0);
        break;
    }
    case 46: res_del(g32(q + 4)); break;               /* CloseFont */
    case 47: {                                         /* QueryFont */
        uint8_t e[28];
        memset(e, 0, sizeof e);
        /* min/max bounds (CHARINFO 12 bayt): sol, sag, genislik, ust, alt, nitelik */
        uint8_t ci2[12] = {0};
        put16(ci2 + 2, (uint32_t)font_w); put16(ci2 + 4, (uint32_t)font_w); put16(ci2 + 6, (uint32_t)font_asc); put16(ci2 + 8, (uint32_t)(font_h - font_asc));
        memcpy(r + 8, ci2, 12);
        memcpy(r + 24, ci2, 8);
        /* yanit 32 baytindan tasan kisim */
        memcpy(e, ci2 + 8, 4);                         /* max-bounds kalan */
        put16(e + 8, 32); put16(e + 10, 255); put16(e + 12, 32);
        e[18] = 0; e[19] = 1;
        put16(e + 20, (uint32_t)font_asc); put16(e + 22, (uint32_t)(font_h - font_asc));
        reply(c, r, e, 28);
        break;
    }
    case 48: {                                         /* QueryTextExtents */
        int n = (qlen - 8) / 2 - (q[1] ? 1 : 0);
        r[1] = 0;
        put16(r + 8, (uint32_t)font_asc); put16(r + 10, (uint32_t)(font_h - font_asc));
        put16(r + 12, (uint32_t)font_asc); put16(r + 14, (uint32_t)(font_h - font_asc));
        put32(r + 16, (uint32_t)(n * font_w));
        put32(r + 24, (uint32_t)(n * font_w));
        reply(c, r, 0, 0);
        break;
    }
    case 49: {                                         /* ListFonts */
        const char *nm = "fixed";
        uint8_t e[16];
        e[0] = 5;
        memcpy(e + 1, nm, 5);
        put16(r + 8, 1);
        reply(c, r, e, 6);
        break;
    }
    case 50: {                                         /* ListFontsWithInfo */
        uint8_t e[64] = {0};
        r[1] = 5;
        uint8_t ci2[12] = {0};
        put16(ci2 + 2, (uint32_t)font_w); put16(ci2 + 4, (uint32_t)font_w); put16(ci2 + 6, (uint32_t)font_asc); put16(ci2 + 8, (uint32_t)(font_h - font_asc));
        memcpy(r + 8, ci2, 12);
        memcpy(r + 24, ci2, 8);
        memcpy(e, ci2 + 8, 4);
        put16(e + 8, 32); put16(e + 10, 255); put16(e + 12, 32);
        e[19] = 1;
        put16(e + 20, (uint32_t)font_asc); put16(e + 22, (uint32_t)(font_h - font_asc));
        put32(e + 24, 0);
        memcpy(e + 28, "fixed", 5);
        reply(c, r, e, 33);
        memset(r, 0, sizeof r);                        /* son yanit */
        reply(c, r, e, 28);
        break;
    }
    case 52:                                           /* GetFontPath */
        reply(c, r, 0, 0);
        break;
    case 53: {                                         /* CreatePixmap */
        struct xpix *p = calloc(1, sizeof *p);
        p->id = g32(q + 4);
        p->depth = q[1];
        p->w = (int)g16(q + 12);
        p->h = (int)g16(q + 14);
        if (p->w <= 0) p->w = 1;
        if (p->h <= 0) p->h = 1;
        if ((long)p->w * p->h > 4096L * 4096) { free(p); error(c, 11, 0, op); break; }
        p->px = calloc((size_t)p->w * (size_t)p->h, 4);
        res_add(p->id, R_PIX, ci, p);
        break;
    }
    case 54: {                                         /* FreePixmap */
        struct res *rs = res_get(g32(q + 4));
        if (rs && rs->type == R_PIX) { struct xpix *p = rs->p; free(p->px); free(p); res_del(g32(q + 4)); }
        break;
    }
    case 55: {                                         /* CreateGC */
        struct xgc *g = calloc(1, sizeof *g);
        g->id = g32(q + 4);
        g->func = 3; g->fg = 0; g->bg = 0xFFFFFF; g->lw = 0; g->nclip = -1; g->gexp = 1;
        gc_values(g, g32(q + 12), q + 16);
        res_add(g->id, R_GC, ci, g);
        break;
    }
    case 56: {                                         /* ChangeGC */
        struct res *rs = res_get(g32(q + 4));
        if (rs && rs->type == R_GC) gc_values(rs->p, g32(q + 8), q + 12);
        break;
    }
    case 57: {                                         /* CopyGC */
        struct res *a = res_get(g32(q + 4)), *b = res_get(g32(q + 8));
        if (a && b && a->type == R_GC && b->type == R_GC) { uint32_t id = ((struct xgc *)b->p)->id; *(struct xgc *)b->p = *(struct xgc *)a->p; ((struct xgc *)b->p)->id = id; }
        break;
    }
    case 58: break;                                    /* SetDashes */
    case 59: {                                         /* SetClipRectangles */
        struct res *rs = res_get(g32(q + 4));
        if (!rs || rs->type != R_GC) break;
        struct xgc *g = rs->p;
        g->cmask = 0;
        g->cx = gs16(q + 8); g->cy = gs16(q + 10);
        int n = (qlen - 12) / 8;
        if (n > 32) n = 32;
        g->nclip = n;
        for (int i = 0; i < n; i++) g->clip[i] = rect_make(gs16(q + 12 + i * 8), gs16(q + 14 + i * 8), (int)g16(q + 16 + i * 8), (int)g16(q + 18 + i * 8));
        break;
    }
    case 60: {                                         /* FreeGC */
        struct res *rs = res_get(g32(q + 4));
        if (rs && rs->type == R_GC) { free(rs->p); res_del(g32(q + 4)); }
        break;
    }
    case 61: {                                         /* ClearArea */
        struct xwin *w = win_get(g32(q + 4));
        if (!w || w == &root) break;
        int x = gs16(q + 8), y = gs16(q + 10), ww = (int)g16(q + 12), hh = (int)g16(q + 14);
        if (!ww) ww = w->w - x;
        if (!hh) hh = w->h - y;
        struct dctx d;
        if (w->has_bg && drawable(w->id, &d)) fill_rect(&d, 0, x, y, ww, hh, w->bg);
        if (q[1]) {
            uint8_t ev[32] = {12};
            put32(ev + 4, w->id); put16(ev + 8, (uint32_t)x); put16(ev + 10, (uint32_t)y); put16(ev + 12, (uint32_t)ww); put16(ev + 14, (uint32_t)hh);
            deliver(w, 1u << 15, ev);
        }
        break;
    }
    case 62:                                           /* CopyArea */
    case 63: {                                         /* CopyPlane */
        struct dctx s, d;
        struct res *gr = res_get(g32(q + 12));
        struct xgc *g = gr && gr->type == R_GC ? gr->p : 0;
        bool ok = drawable(g32(q + 4), &s) && drawable(g32(q + 8), &d) && g;
        int sx = gs16(q + 16), sy = gs16(q + 18), dx = gs16(q + 20), dy = gs16(q + 22), w = (int)g16(q + 24), h = (int)g16(q + 26);
        if (ok) {
            uint32_t plane = op == 63 ? g32(q + 28) : 0;
            rect_t cl0[32];
            int n0 = eff_clips(&d, g, cl0);
            if (op == 62 && !g->cmask && g->func == 3 && w > 0 && h > 0) {
                /* hizli yol: kaynak dikdortgeni satir satir tasi (ust uste binme memmove ile guvenli) */
                rect_t sr = rect_intersect(rect_make(sx + s.ox, sy + s.oy, w, h), rect_make(0, 0, s.w, s.h));
                rect_t dr0 = rect_make(dx + d.ox + (sr.x - sx - s.ox), dy + d.oy + (sr.y - sy - s.oy), sr.w, sr.h);
                bool down = s.px == d.px && dr0.y > sr.y;
                for (int i = 0; i < n0; i++) {
                    rect_t dr = rect_intersect(dr0, cl0[i]);
                    if (rect_empty(dr)) continue;
                    int ox = sr.x - dr0.x, oy = sr.y - dr0.y;
                    for (int k = 0; k < dr.h; k++) {
                        int yy = down ? dr.y + dr.h - 1 - k : dr.y + k;
                        uint32_t *dp = d.px + (size_t)yy * d.pitch + dr.x;
                        const uint32_t *sp = s.px + (size_t)(yy + oy) * s.pitch + dr.x + ox;
                        if (d.depth == 32 || s.depth != 32) memmove(dp, sp, (size_t)dr.w * 4);
                        else for (int x = 0; x < dr.w; x++) dp[x] = sp[x] & 0xFFFFFF;
                    }
                }
                mark_dirty_r(&d, dx, dy, w, h);
            } else {
            uint32_t *tmp = malloc((size_t)(w > 0 ? w : 1) * (size_t)(h > 0 ? h : 1) * 4);
            if (tmp) {
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        int px = sx + x + s.ox, py = sy + y + s.oy;
                        uint32_t v = px >= 0 && py >= 0 && px < s.w && py < s.h ? s.px[(size_t)py * s.pitch + px] : 0;
                        if (op == 63) v = (v & plane) ? g->fg : g->bg;
                        tmp[(size_t)y * w + x] = v;
                    }
                rect_t cl[32];
                int n = eff_clips(&d, g, cl);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) plot(&d, g, cl, n, dx + x, dy + y, tmp[(size_t)y * w + x]);
                free(tmp);
                mark_dirty_r(&d, dx, dy, w, h);
            }
            }
        }
        if (g && g->gexp) {                            /* NoExpose */
            uint8_t ev[32] = {14};
            put32(ev + 4, g32(q + 8));
            ev[10] = (uint8_t)op;
            send_event(ci, ev);
        }
        break;
    }
    case 64:                                           /* PolyPoint */
    case 65: {                                         /* PolyLine */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        struct xgc *g = gr->p;
        int n = (qlen - 12) / 4, px = 0, py = 0;
        rect_t cl[32];
        int nc = eff_clips(&d, g, cl);
        for (int i = 0; i < n; i++) {
            int x = gs16(q + 12 + i * 4), y = gs16(q + 14 + i * 4);
            if (q[1] && i) { x += px; y += py; }     /* CoordModePrevious */
            if (op == 64) plot(&d, g, cl, nc, x, y, g->fg);
            else if (i) draw_line(&d, g, px, py, x, y);
            px = x; py = y;
        }
        mark_dirty(&d);
        break;
    }
    case 66: {                                         /* PolySegment */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        for (int i = 0; i + 8 <= qlen - 12; i += 8)
            draw_line(&d, gr->p, gs16(q + 12 + i), gs16(q + 14 + i), gs16(q + 16 + i), gs16(q + 18 + i));
        break;
    }
    case 67:                                           /* PolyRectangle */
    case 70: {                                         /* PolyFillRectangle */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        struct xgc *g = gr->p;
        for (int i = 0; i + 8 <= qlen - 12; i += 8) {
            int x = gs16(q + 12 + i), y = gs16(q + 14 + i), w = (int)g16(q + 16 + i), h = (int)g16(q + 18 + i);
            if (op == 70) fill_rect(&d, g, x, y, w, h, g->fg);
            else { draw_line(&d, g, x, y, x + w, y); draw_line(&d, g, x + w, y, x + w, y + h); draw_line(&d, g, x + w, y + h, x, y + h); draw_line(&d, g, x, y + h, x, y); }
        }
        break;
    }
    case 68:                                           /* PolyArc */
    case 71: {                                         /* PolyFillArc */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        for (int i = 0; i + 12 <= qlen - 12; i += 12)
            draw_arc(&d, gr->p, gs16(q + 12 + i), gs16(q + 14 + i), (int)g16(q + 16 + i), (int)g16(q + 18 + i), gs16(q + 20 + i), gs16(q + 22 + i), op == 71);
        break;
    }
    case 69: {                                         /* FillPoly */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        int n = (qlen - 16) / 4;
        if (n > 1024) n = 1024;
        static int xs[1024], ys[1024];
        for (int i = 0; i < n; i++) {
            xs[i] = gs16(q + 16 + i * 4); ys[i] = gs16(q + 18 + i * 4);
            if (q[13] && i) { xs[i] += xs[i - 1]; ys[i] += ys[i - 1]; }
        }
        fill_poly(&d, gr->p, xs, ys, n);
        break;
    }
    case 72: {                                         /* PutImage */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        struct xgc *g = gr->p;
        int fmt = q[1], w = (int)g16(q + 12), h = (int)g16(q + 14), dx = gs16(q + 16), dy = gs16(q + 18), lpad = q[20], depth = q[21];
        const uint8_t *src = q + 24;
        rect_t cl[32];
        int n = eff_clips(&d, g, cl);
        if (!n) break;
        if (fmt == 2 && depth >= 24) {                 /* ZPixmap 32 bpp */
            int rows = (int)(((size_t)qlen - 24) / ((size_t)w * 4 > 0 ? (size_t)w * 4 : 1));
            put_z32(&d, g, dx, dy, w, h < rows ? h : rows, src, (size_t)w * 4);
        } else if (depth == 1 || fmt == 0) {           /* XYBitmap / derinlik 1 */
            int stride = ((w + lpad + 31) / 32) * 4;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int bit = x + lpad;
                    size_t off = (size_t)y * stride + (size_t)(bit >> 3);
                    if (24 + off >= (size_t)qlen) break;
                    int on = src[off] >> (bit & 7) & 1;
                    if (fmt == 0 || d.depth != 1) plot(&d, g, cl, n, dx + x, dy + y, on ? g->fg : g->bg);
                    else plot(&d, g, cl, n, dx + x, dy + y, on ? 1 : 0);
                }
            mark_dirty_r(&d, dx, dy, w, h);
        } else if (fmt == 2 && depth == 8) {
            int stride = (w + 3) & ~3;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint8_t v = src[(size_t)y * stride + x]; plot(&d, g, cl, n, dx + x, dy + y, (uint32_t)v * 0x010101); }
            mark_dirty_r(&d, dx, dy, w, h);
        }
        break;
    }
    case 73: {                                         /* GetImage */
        struct dctx d;
        if (!drawable(g32(q + 4), &d)) {
            /* gorunmeyen pencere: bos (siyah) goruntu */
            int w = (int)g16(q + 12), h = (int)g16(q + 14);
            r[1] = 24; put32(r + 8, VIS24);
            uint8_t *z = calloc((size_t)w * (size_t)h + 1, 4);
            reply(c, r, z, w * h * 4);
            free(z);
            break;
        }
        int x = gs16(q + 8), y = gs16(q + 10), w = (int)g16(q + 12), h = (int)g16(q + 14);
        uint32_t *buf = malloc((size_t)w * (size_t)h * 4 + 4);
        for (int yy = 0; yy < h; yy++)
            for (int xx = 0; xx < w; xx++) {
                int px = x + xx + d.ox, py = y + yy + d.oy;
                buf[(size_t)yy * w + xx] = px >= 0 && py >= 0 && px < d.w && py < d.h ? d.px[(size_t)py * d.pitch + px] : 0;
            }
        r[1] = (uint8_t)(d.depth ? d.depth : 24);
        put32(r + 8, VIS24);
        reply(c, r, buf, w * h * 4);
        free(buf);
        break;
    }
    case 74:                                           /* PolyText8 */
    case 76: {                                         /* ImageText8 */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        int x = gs16(q + 12), y = gs16(q + 14);
        if (op == 76) { draw_text(&d, gr->p, x, y, (const char *)q + 16, q[1], true); break; }
        for (int i = 16; i + 2 <= qlen;) {
            int l = q[i];
            if (l == 0) break;
            if (l == 255) { i += 5; continue; }
            x += (int8_t)q[i + 1];
            if (i + 2 + l > qlen) break;
            draw_text(&d, gr->p, x, y, (const char *)q + i + 2, l, false);
            x += l * font_w;
            i += 2 + l;
        }
        break;
    }
    case 75:                                           /* PolyText16 */
    case 77: {                                         /* ImageText16 */
        struct dctx d;
        struct res *gr = res_get(g32(q + 8));
        if (!gr || gr->type != R_GC || !drawable(g32(q + 4), &d)) break;
        int x = gs16(q + 12), y = gs16(q + 14);
        char u[1024];
        int cnt = op == 77 ? q[1] : 0;
        const uint8_t *s = q + 16;
        if (op == 75) {
            if (qlen < 18 || q[16] == 255) break;
            cnt = q[16]; x += (int8_t)q[17]; s = q + 18;
        }
        int k = 0;
        for (int i = 0; i < cnt && k < 1000 && (s + i * 2 + 2) <= q + qlen; i++) {
            uint32_t cp = (uint32_t)s[i * 2] << 8 | s[i * 2 + 1];
            if (cp < 0x80) u[k++] = (char)cp;
            else if (cp < 0x800) { u[k++] = (char)(0xC0 | cp >> 6); u[k++] = (char)(0x80 | (cp & 63)); }
            else { u[k++] = (char)(0xE0 | cp >> 12); u[k++] = (char)(0x80 | (cp >> 6 & 63)); u[k++] = (char)(0x80 | (cp & 63)); }
        }
        draw_text(&d, gr->p, x, y, u, k, op == 77);
        break;
    }
    case 78: case 79: case 80: case 81: break;         /* Create/Free/Copy/Install Colormap */
    case 83: {                                         /* ListInstalledColormaps */
        uint32_t m = CMAP;
        put16(r + 8, 1);
        reply(c, r, &m, 4);
        break;
    }
    case 84: {                                         /* AllocColor */
        uint32_t rr = g16(q + 8), gg = g16(q + 10), bb = g16(q + 12);
        put16(r + 8, rr); put16(r + 10, gg); put16(r + 12, bb);
        put32(r + 16, (rr >> 8) << 16 | (gg >> 8) << 8 | (bb >> 8));
        reply(c, r, 0, 0);
        break;
    }
    case 85:                                           /* AllocNamedColor */
    case 92: {                                         /* LookupColor */
        uint32_t col;
        if (!color_name(q + 12, (int)g16(q + 8), &col)) { error(c, 15, 0, op); break; }
        uint32_t rr = (col >> 16 & 255) * 257, gg = (col >> 8 & 255) * 257, bb = (col & 255) * 257;
        if (op == 85) {
            put32(r + 8, col);
            put16(r + 12, rr); put16(r + 14, gg); put16(r + 16, bb);
            put16(r + 18, rr); put16(r + 20, gg); put16(r + 22, bb);
        } else {
            put16(r + 8, rr); put16(r + 10, gg); put16(r + 12, bb);
            put16(r + 14, rr); put16(r + 16, gg); put16(r + 18, bb);
        }
        reply(c, r, 0, 0);
        break;
    }
    case 88: break;                                    /* FreeColors */
    case 91: {                                         /* QueryColors */
        int n = (qlen - 8) / 4;
        uint8_t *e = calloc((size_t)n + 1, 8);
        for (int i = 0; i < n; i++) {
            uint32_t p = g32(q + 8 + i * 4);
            put16(e + i * 8, (p >> 16 & 255) * 257); put16(e + i * 8 + 2, (p >> 8 & 255) * 257); put16(e + i * 8 + 4, (p & 255) * 257);
        }
        put16(r + 8, (uint32_t)n);
        reply(c, r, e, n * 8);
        free(e);
        break;
    }
    case 93: case 94:                                  /* CreateCursor / CreateGlyphCursor */
        res_add(g32(q + 4), R_CURSOR, ci, 0);
        break;
    case 95: res_del(g32(q + 4)); break;               /* FreeCursor */
    case 96: break;                                    /* RecolorCursor */
    case 97:                                           /* QueryBestSize */
        put16(r + 8, g16(q + 8)); put16(r + 10, g16(q + 10));
        reply(c, r, 0, 0);
        break;
    case 98: {                                         /* QueryExtension */
        int n = (int)g16(q + 4);
        if (n == 12 && !memcmp(q + 8, "BIG-REQUESTS", 12)) { r[8] = 1; r[9] = 130; }
        if (n == 7 && !memcmp(q + 8, "MIT-SHM", 7) && !no_shm) { r[8] = 1; r[9] = SHM_MAJOR; r[10] = SHM_EVENT; r[11] = SHM_ERROR; }
        reply(c, r, 0, 0);
        break;
    }
    case 99: {                                         /* ListExtensions */
        uint8_t e[24];
        e[0] = 12;
        memcpy(e + 1, "BIG-REQUESTS", 12);
        e[13] = 7;
        memcpy(e + 14, "MIT-SHM", 7);
        r[1] = no_shm ? 1 : 2;
        reply(c, r, e, no_shm ? 13 : 21);
        break;
    }
    case 101: {                                        /* GetKeyboardMapping */
        int first = q[4], cnt = q[5];
        uint32_t *ks = calloc((size_t)cnt * 2 + 1, 4);
        for (int i = 0; i < cnt; i++) {
            uint32_t s = keycode_keysym(first + i);
            uint32_t up = s >= 'a' && s <= 'z' ? s - 32 : s;
            ks[i * 2] = s;
            ks[i * 2 + 1] = up;
        }
        r[1] = 2;
        reply(c, r, ks, cnt * 8);
        free(ks);
        break;
    }
    case 102: case 104: case 105: case 106: case 107: case 109: case 110: case 111: case 112: case 113: case 114: case 115: case 116: break;
    case 103: {                                        /* GetKeyboardControl */
        uint8_t e[20] = {0};
        r[1] = 1;
        put32(r + 8, 0);
        reply(c, r, e, 20);
        break;
    }
    case 108:                                          /* GetScreenSaver */
        reply(c, r, 0, 0);
        break;
    case 117: {                                        /* GetPointerMapping */
        uint8_t m[8] = {1, 2, 3, 4, 5};
        r[1] = 5;
        reply(c, r, m, 5);
        break;
    }
    case 119: {                                        /* GetModifierMapping */
        uint8_t m[8] = { KC_SPECIAL + 13, 0, KC_SPECIAL + 14, KC_SPECIAL + 15, 0, 0, 0, 0 };
        r[1] = 1;
        reply(c, r, m, 8);
        break;
    }
    case 118: case 120:                                /* SetModifierMapping / SetPointerMapping */
        reply(c, r, 0, 0);
        break;
    case 127: break;                                   /* NoOperation */
    case SHM_MAJOR:
        if (no_shm) { error(c, 1, 0, op); break; }
        shm_request(ci, c, q, qlen, r);
        break;
    case 130:                                          /* BIG-REQUESTS: BigReqEnable */
        c->bigreq = true;
        put32(r + 8, 4194303);
        reply(c, r, 0, 0);
        break;
    case 27: case 28: case 29: case 30: case 32: case 33: case 34: case 35: case 36: case 37: case 41: case 6: case 51: case 100:
        break;                                         /* Ungrab*, Grab/UngrabButton/Key, AllowEvents, Grab/UngrabServer, WarpPointer, ChangeSaveSet, SetFontPath, ChangeKeyboardMapping */
    default:
        printf("xsunucu: desteklenmeyen istek %d\n", op);
        error(c, 1, 0, op);
        break;
    }
    return true;
}

static void process(int ci) {
    struct cl *c = &cls[ci];
    int o = 0;
    if (!c->setup) {
        if (c->inlen < 12) return;
        if (c->in[0] != 'l') { printf("xsunucu: yalnizca LSB istemci\n"); drop_client(ci); return; }
        int an = (int)g16(c->in + 6), ad = (int)g16(c->in + 8);
        int need = 12 + ((an + 3) & ~3) + ((ad + 3) & ~3);
        if (c->inlen < need) return;
        o = need;
        c->setup = true;
        setup_reply(c, ci);
    }
    while (c->used && c->inlen - o >= 4) {
        uint8_t *q = c->in + o;
        uint32_t len = g16(q + 2) * 4u;
        int hdr = 0;
        if (len == 0 && c->bigreq) {
            if (c->inlen - o < 8) break;
            len = g32(q + 4) * 4u;
            hdr = 4;
        }
        if (len < 4) { drop_client(ci); return; }
        if ((uint32_t)(c->inlen - o) < len) break;
        if (hdr) {                                     /* buyuk istek: uzunluk alanini at */
            memmove(q + 4, q + 8, len - 8);
            put16(q + 2, 0);
            dispatch(ci, q, (int)len - 4);
        } else dispatch(ci, q, (int)len);
        o += (int)len;
    }
    if (o && c->used) { memmove(c->in, c->in + o, (size_t)(c->inlen - o)); c->inlen -= o; }
}

static bool read_client(int ci) {
    struct cl *c = &cls[ci];
    bool any = false;
    for (;;) {
        if (c->incap - c->inlen < 65536) {
            int nc = c->incap ? c->incap * 2 : 131072;
            if (nc > (64 << 20)) { drop_client(ci); return true; }
            uint8_t *nb = realloc(c->in, (size_t)nc);
            if (!nb) { drop_client(ci); return true; }
            c->in = nb;
            c->incap = nc;
        }
        long n = usock_read(c->fd, c->in + c->inlen, c->incap - c->inlen);
        if (n == 0) { drop_client(ci); return true; }
        if (n < 0) break;
        c->inlen += (int)n;
        any = true;
        process(ci);
        if (!c->used) return true;
    }
    return any;
}

/* ---------------------------------------------------------------- ana dongu */
static void collect_tops(struct xwin **out, int *n, struct xwin *w) {
    for (struct xwin *c = w->first; c; c = c->next) if (c->top && *n < 64) out[(*n)++] = c;
}

int main(void) {
    t0 = uptime_ms();
    rt = calloc((size_t)rtcap, sizeof *rt);
    atomcap = 256;
    atoms = calloc((size_t)atomcap, sizeof(char *));
    natoms = 0;
    for (int i = 0; i < NPRE; i++) atoms[natoms++] = (char *)pre_atoms[i];
    A_WM_PROTOCOLS = atom_intern("WM_PROTOCOLS", 12, false);
    A_WM_DELETE = atom_intern("WM_DELETE_WINDOW", 16, false);
    A_NET_WM_NAME = atom_intern("_NET_WM_NAME", 12, false);
    A_UTF8 = atom_intern("UTF8_STRING", 11, false);
    root.id = ROOT; root.w = SCR_W; root.h = SCR_H; root.mapped = true; root.owner = -1; root.depth = 24;
    canvas_t tmpc;
    static uint32_t tpx[64];
    gfx_canvas(&tmpc, tpx, 8, 8, 8);
    font_w = gfx_font_text_n(&tmpc, 0, 0, "MMMMMMMMMM", 10, 0, FONT_MONO) / 10;
    if (font_w < 5) font_w = 8;
    font_h = gfx_font_height(FONT_MONO);
    font_asc = gfx_font_ascent(FONT_MONO);
    if (font_h < 8) font_h = 16;

    int l1 = usock_listen("/tmp/.X11-unix/X0"), l2 = usock_listen("@/tmp/.X11-unix/X0");
    if (l1 < 0 && l2 < 0) { printf("xsunucu: :0 zaten kullaniliyor\n"); return 1; }
    printf("xsunucu: X11 ekran :0 hazir (/tmp/.X11-unix/X0)\n");
    uint64_t last_flush = 0;
    ui_focus_events = true;
    { struct lum_stat st; xdebug = stat("/etc/xdebug", &st) == 0; no_shm = stat("/etc/xshm-yok", &st) == 0; }
    for (;;) {
        bool busy = false;
        for (int li = 0; li < 2; li++) {
            int lf = li ? l2 : l1;
            if (lf < 0) continue;
            int fd;
            while ((fd = usock_accept(lf)) >= 0) {
                int ci = -1;
                for (int i = 0; i < MAXCL; i++) if (!cls[i].used) { ci = i; break; }
                if (ci < 0) { close(fd); continue; }
                memset(&cls[ci], 0, sizeof cls[ci]);
                cls[ci].used = true;
                cls[ci].fd = fd;
                busy = true;
            }
        }
        for (int i = 0; i < MAXCL; i++) if (cls[i].used && read_client(i)) busy = true;
        /* pencere olaylari */
        struct xwin *tops[64];
        int nt = 0;
        collect_tops(tops, &nt, &root);
        tree_changed = false;
        for (int i = 0; i < nt && !tree_changed; i++) {
            struct gui_event e;
            for (int k = 0; k < 64 && !tree_changed && tops[i]->top && ui_event(tops[i]->top, &e, 0) > 0; k++) { handle_ui(tops[i], &e); busy = true; }
        }
        /* odak baska (X olmayan) bir pencereye gectiyse FocusOut */
        if (unfocus_pending && uptime_ms() - unfocus_at > 150) {
            if (top_of(win_get(focus_win)) == unfocus_pending) set_focus(ROOT);
            unfocus_pending = 0;
        }
        /* cizimleri goster (~60 Hz) */
        uint64_t now = uptime_ms();
        if (now - last_flush >= 16) {
            nt = 0;
            collect_tops(tops, &nt, &root);
            for (int i = 0; i < nt; i++)
                if (tops[i]->dirty && tops[i]->top) {
                    rect_t r = tops[i]->drect;
                    ui_flush_rect(tops[i]->top, r.x, r.y, r.w, r.h);
                    tops[i]->dirty = false;
                }
            last_flush = now;
        }
        for (int i = 0; i < MAXCL; i++) if (cls[i].used && cls[i].outlen) flush_client(&cls[i]);
        if (!busy) usock_wait(8);
    }
}
