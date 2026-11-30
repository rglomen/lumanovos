/* =============================================================================
 *  LumanovOS Xlib -> WindowServer Dogrudan Grafik Koprusu (libX11.so.6)
 *
 *  Onceden derlenmis Linux grafik uygulamalari (Links 2.29 `links -g` vb.)
 *  tarafindan cagirilan X11 / Xlib API'sini dogrudan LumanovOS Pencere
 *  Sunucusu (WindowServer) paylasilan bellek (SYS_SHM) ve mesaj kapisi
 *  (SYS_PORT) protokolune cevirir. Harici bir Xorg sunucusuna gerek kalmadan
 *  Linux uygulamalari yerel, yeniden boyutlandirilabilir LumanovOS masaustu
 *  pencereleri icinde tam hizda calisir.
 * ============================================================================= */
#define _POSIX_C_SOURCE 200809L
#define XLIB_ILLEGAL_ACCESS 1
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>

#undef O_RDONLY
#undef O_WRONLY
#undef O_RDWR
#undef O_ACCMODE
#undef O_CREAT
#undef O_TRUNC
#undef O_APPEND
#undef O_NONBLOCK
#undef SEEK_SET
#undef SEEK_CUR
#undef SEEK_END
#include "abi.h"
#include "ws.h"

/* LumanovOS dogal sistem cagrilari (int 0x80, cekirdekte Linux sureclerine de aciktir) */
static inline long lum_syscall3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile("int $0x80" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}

static long lum_shm_map(long id)   { return lum_syscall3(SYS_SHM, SHM_MAP, id, 0); }
static long lum_shm_unmap(void *p) { return lum_syscall3(SYS_SHM, SHM_UNMAP, (long)p, 0); }
static int  lum_port_create(void)  { return (int)lum_syscall3(SYS_PORT, PORT_CREATE, 0, 0); }
static int  lum_port_lookup(const char *nm) { return (int)lum_syscall3(SYS_PORT, PORT_LOOKUP, (long)nm, 0); }
static int  lum_port_send(int port, struct lum_msg *m) { return (int)lum_syscall3(SYS_PORT, PORT_SEND, port, (long)m); }
static int  lum_port_recv(int port, struct lum_msg *m, long tmo) {
    long ret;
    register long r10 __asm__("r10") = tmo;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"((long)SYS_PORT), "D"((long)PORT_RECV), "S"((long)port), "d"((long)m), "r"(r10)
                     : "rcx", "r11", "memory");
    return (int)ret;
}

/* ---------------- Yuzey (Window + Offscreen Pixmap) ve GC Tablolari ---------------- */
#define ROOT_WIN_ID 1UL
#define MAIN_WIN_ID 100UL
#define MAX_PIXMAPS 128
#define MAX_CLIPS   32
#define EVQ_CAP     256

struct lum_pixmap {
    XID       id;
    int       w, h;
    uint32_t *px;
};

struct lum_gc {
    uint32_t   fg;
    int        line_w;
    int        nclips;
    XRectangle clips[MAX_CLIPS];
};

struct ev_meta {
    XEvent ev;
    char   utf8[8];
    int    utf8_len;
    KeySym ksym;
};

static Display      g_dpy;
static Screen       g_scr;
static Visual       g_vis;
static Depth        g_depth;
static ScreenFormat  g_sfmt;
static struct lum_gc g_def_gc;

static int       g_ws_port = -1;
static int       g_me_port = -1;
static int       g_poll_fd = -1;
static int       g_win_id  = -1;
static int       g_shm_id  = -1;
static uint32_t *g_canvas  = 0;
static int       g_win_w   = 980;
static int       g_win_h   = 620;
static int       g_pitch   = 980;
static bool      g_dirty   = false;
static int       g_dx0, g_dy0, g_dx1, g_dy1;

static uint32_t  g_last_btns = 0;
static int       g_last_mx = 0, g_last_my = 0;
static XID       g_next_xid = 200;
static struct lum_pixmap g_pixmaps[MAX_PIXMAPS];

static struct ev_meta g_evq[EVQ_CAP];
static int g_ev_head = 0, g_ev_tail = 0;
static struct ev_meta g_last_key;

static Atom g_atom_wm_protocols = 1001;
static Atom g_atom_wm_delete    = 1002;
static Atom g_atom_clipboard    = 1003;
static Atom g_atom_utf8_string  = 1004;
static Atom g_atom_targets      = 1005;
static Atom g_next_atom         = 1100;

static char *g_sel_buf = 0;
static int   g_sel_len = 0;

static void mark_dirty(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_win_w) w = g_win_w - x;
    if (y + h > g_win_h) h = g_win_h - y;
    if (w <= 0 || h <= 0) return;
    if (!g_dirty) {
        g_dx0 = x; g_dy0 = y; g_dx1 = x + w; g_dy1 = y + h;
        g_dirty = true;
    } else {
        if (x < g_dx0) g_dx0 = x;
        if (y < g_dy0) g_dy0 = y;
        if (x + w > g_dx1) g_dx1 = x + w;
        if (y + h > g_dy1) g_dy1 = y + h;
    }
}

static void flush_dirty(void) {
    if (!g_dirty || g_win_id < 0 || g_ws_port < 0) return;
    struct lum_msg m;
    struct ws_flush *fl = (struct ws_flush *)m.data;
    fl->op  = WS_FLUSH;
    fl->win = g_win_id;
    fl->x   = g_dx0;
    fl->y   = g_dy0;
    fl->w   = g_dx1 - g_dx0;
    fl->h   = g_dy1 - g_dy0;
    m.reply = g_me_port;
    m.len   = sizeof(*fl);
    lum_port_send(g_ws_port, &m);
    g_dirty = false;
}

static int ws_rpc(const void *req, int req_len, uint32_t want_op, void *rep, int rep_len) {
    struct lum_msg m;
    m.reply = g_me_port;
    m.len   = req_len;
    memcpy(m.data, req, (size_t)req_len);
    if (lum_port_send(g_ws_port, &m) < 0) return -1;
    for (int tries = 0; tries < 300; tries++) {
        int r = lum_port_recv(g_me_port, &m, 50);
        if (r < 0) return -1;
        if (r == 0) continue;
        if (m.sender != 0 && *(uint32_t *)m.data == want_op) {
            memcpy(rep, m.data, (size_t)(m.len < rep_len ? m.len : rep_len));
            return 0;
        }
    }
    return -1;
}

static bool get_surface(Drawable d, uint32_t **px, int *w, int *h, int *pitch, bool *is_win) {
    if (d == MAIN_WIN_ID || d == ROOT_WIN_ID) {
        if (!g_canvas) return false;
        *px = g_canvas; *w = g_win_w; *h = g_win_h; *pitch = g_pitch; *is_win = true;
        return true;
    }
    for (int i = 0; i < MAX_PIXMAPS; i++) {
        if (g_pixmaps[i].px && g_pixmaps[i].id == d) {
            *px = g_pixmaps[i].px;
            *w  = g_pixmaps[i].w;
            *h  = g_pixmaps[i].h;
            *pitch = g_pixmaps[i].w;
            *is_win = false;
            return true;
        }
    }
    return false;
}

static bool pt_in_gc_clip(GC raw_gc, int x, int y) {
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    if (!gc || gc->nclips <= 0) return true;
    for (int i = 0; i < gc->nclips; i++) {
        int cx = gc->clips[i].x, cy = gc->clips[i].y;
        if (x >= cx && x < cx + (int)gc->clips[i].width &&
            y >= cy && y < cy + (int)gc->clips[i].height)
            return true;
    }
    return false;
}

static void evq_push(const struct ev_meta *em) {
    int nx = (g_ev_tail + 1) % EVQ_CAP;
    if (nx == g_ev_head) g_ev_head = (g_ev_head + 1) % EVQ_CAP;
    g_evq[g_ev_tail] = *em;
    g_ev_tail = nx;
    g_dpy.qlen = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
}

static int encode_utf8(uint32_t cp, char out[8]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static unsigned int lum_mods_to_x(uint32_t mods, uint32_t btns) {
    unsigned int st = 0;
    if (mods & MOD_SHIFT) st |= ShiftMask;
    if (mods & MOD_CTRL)  st |= ControlMask;
    if (mods & MOD_ALT)   st |= Mod1Mask;
    if (btns & 1) st |= Button1Mask;
    if (btns & 2) st |= Button3Mask;
    if (btns & 4) st |= Button2Mask;
    return st;
}

static void push_expose(int x, int y, int w, int h) {
    struct ev_meta em;
    memset(&em, 0, sizeof em);
    em.ev.type            = Expose;
    em.ev.xexpose.display = &g_dpy;
    em.ev.xexpose.window  = MAIN_WIN_ID;
    em.ev.xexpose.x       = x;
    em.ev.xexpose.y       = y;
    em.ev.xexpose.width   = w;
    em.ev.xexpose.height  = h;
    em.ev.xexpose.count   = 0;
    evq_push(&em);
}

static void push_configure(int w, int h) {
    struct ev_meta em;
    memset(&em, 0, sizeof em);
    em.ev.type                    = ConfigureNotify;
    em.ev.xconfigure.display      = &g_dpy;
    em.ev.xconfigure.event        = MAIN_WIN_ID;
    em.ev.xconfigure.window       = MAIN_WIN_ID;
    em.ev.xconfigure.width        = w;
    em.ev.xconfigure.height       = h;
    evq_push(&em);
}

static void translate_ws_msg(const struct lum_msg *m) {
    if (m->len < 4) return;
    uint32_t op = *(const uint32_t *)m->data;

    if (op == WS_RESIZED) {
        const struct ws_resized *z = (const struct ws_resized *)m->data;
        if (z->win != g_win_id) return;
        uint32_t *npx = (uint32_t *)lum_shm_map(z->shm);
        if (!npx) return;
        if (g_canvas) lum_shm_unmap(g_canvas);
        g_canvas = npx;
        g_shm_id = z->shm;
        g_win_w  = z->w;
        g_win_h  = z->h;
        g_pitch  = z->pitch;
        push_configure(g_win_w, g_win_h);
        push_expose(0, 0, g_win_w, g_win_h);
        return;
    }

    if (op != WS_EVENT) return;
    const struct ws_event *we = (const struct ws_event *)m->data;
    if (we->win != g_win_id) return;
    const struct gui_event *ge = &we->ev;

    if (ge->type == EV_CLOSE) {
        struct ev_meta em;
        memset(&em, 0, sizeof em);
        em.ev.type                 = ClientMessage;
        em.ev.xclient.display      = &g_dpy;
        em.ev.xclient.window       = MAIN_WIN_ID;
        em.ev.xclient.message_type = g_atom_wm_protocols;
        em.ev.xclient.format       = 32;
        em.ev.xclient.data.l[0]    = (long)g_atom_wm_delete;
        evq_push(&em);
    } else if (ge->type == EV_THEME) {
        push_expose(0, 0, g_win_w, g_win_h);
    } else if (ge->type == EV_MOUSE_MOVE) {
        g_last_mx = ge->x; g_last_my = ge->y;
        struct ev_meta em;
        memset(&em, 0, sizeof em);
        em.ev.type            = MotionNotify;
        em.ev.xmotion.display = &g_dpy;
        em.ev.xmotion.window  = MAIN_WIN_ID;
        em.ev.xmotion.root    = ROOT_WIN_ID;
        em.ev.xmotion.x       = ge->x;
        em.ev.xmotion.y       = ge->y;
        em.ev.xmotion.x_root  = ge->x;
        em.ev.xmotion.y_root  = ge->y;
        em.ev.xmotion.state   = lum_mods_to_x(ge->mods, ge->buttons);
        evq_push(&em);
    } else if (ge->type == EV_MOUSE_DOWN || ge->type == EV_MOUSE_UP) {
        g_last_mx = ge->x; g_last_my = ge->y;
        uint32_t diff = ge->buttons ^ g_last_btns;
        static const uint32_t bmap[3][2] = { {1, Button1}, {2, Button3}, {4, Button2} };
        for (int i = 0; i < 3; i++) {
            if (!(diff & bmap[i][0])) continue;
            bool down = (ge->buttons & bmap[i][0]) != 0;
            struct ev_meta em;
            memset(&em, 0, sizeof em);
            em.ev.type            = down ? ButtonPress : ButtonRelease;
            em.ev.xbutton.display = &g_dpy;
            em.ev.xbutton.window  = MAIN_WIN_ID;
            em.ev.xbutton.root    = ROOT_WIN_ID;
            em.ev.xbutton.x       = ge->x;
            em.ev.xbutton.y       = ge->y;
            em.ev.xbutton.x_root  = ge->x;
            em.ev.xbutton.y_root  = ge->y;
            em.ev.xbutton.button  = bmap[i][1];
            em.ev.xbutton.state   = lum_mods_to_x(ge->mods, g_last_btns);
            evq_push(&em);
        }
        g_last_btns = ge->buttons;
    } else if (ge->type == EV_SCROLL && ge->y != 0) {
        unsigned int btn = ge->y < 0 ? Button4 : Button5;
        int steps = ge->y < 0 ? -ge->y : ge->y;
        if (steps > 5) steps = 5;
        for (int s = 0; s < steps; s++) {
            for (int pr = 0; pr < 2; pr++) {
                struct ev_meta em;
                memset(&em, 0, sizeof em);
                em.ev.type            = pr == 0 ? ButtonPress : ButtonRelease;
                em.ev.xbutton.display = &g_dpy;
                em.ev.xbutton.window  = MAIN_WIN_ID;
                em.ev.xbutton.root    = ROOT_WIN_ID;
                em.ev.xbutton.x       = g_last_mx;
                em.ev.xbutton.y       = g_last_my;
                em.ev.xbutton.button  = btn;
                evq_push(&em);
            }
        }
    } else if (ge->type == EV_KEY) {
        struct ev_meta em;
        memset(&em, 0, sizeof em);
        em.ev.type         = KeyPress;
        em.ev.xkey.display = &g_dpy;
        em.ev.xkey.window  = MAIN_WIN_ID;
        em.ev.xkey.root    = ROOT_WIN_ID;
        em.ev.xkey.x       = g_last_mx;
        em.ev.xkey.y       = g_last_my;
        em.ev.xkey.state   = lum_mods_to_x(ge->mods, g_last_btns);
        em.ev.xkey.keycode = 10 + (ge->key & 0x7F);

        switch (ge->key) {
        case KEY_ENTER:     em.ksym = XK_Return;    em.utf8[0] = '\r'; em.utf8_len = 1; break;
        case KEY_BACKSPACE: em.ksym = XK_BackSpace; em.utf8[0] = '\b'; em.utf8_len = 1; break;
        case KEY_TAB:       em.ksym = XK_Tab;       em.utf8[0] = '\t'; em.utf8_len = 1; break;
        case KEY_ESC:       em.ksym = XK_Escape;    em.utf8[0] = 27;   em.utf8_len = 1; break;
        case KEY_UP:        em.ksym = XK_Up;        break;
        case KEY_DOWN:      em.ksym = XK_Down;      break;
        case KEY_LEFT:      em.ksym = XK_Left;      break;
        case KEY_RIGHT:     em.ksym = XK_Right;     break;
        case KEY_DELETE:    em.ksym = XK_Delete;    break;
        case KEY_HOME:      em.ksym = XK_Home;      break;
        case KEY_END:       em.ksym = XK_End;       break;
        case KEY_CHAR:
            if (ge->ch >= 32 && ge->ch < 127) em.ksym = (KeySym)ge->ch;
            else em.ksym = (KeySym)(0x01000000u | ge->ch);
            if ((ge->mods & MOD_CTRL) && ge->ch >= 'a' && ge->ch <= 'z') {
                em.utf8[0] = (char)(ge->ch - 'a' + 1);
                em.utf8_len = 1;
            } else if ((ge->mods & MOD_CTRL) && ge->ch >= 'A' && ge->ch <= 'Z') {
                em.utf8[0] = (char)(ge->ch - 'A' + 1);
                em.utf8_len = 1;
            } else if (ge->ch > 0) {
                em.utf8_len = encode_utf8(ge->ch, em.utf8);
            }
            break;
        }
        em.ev.xkey.serial = (unsigned long)em.ksym;
        evq_push(&em);
    }
}

static void pump_ws(long timeout_ms) {
    flush_dirty();
    struct lum_msg m;
    for (;;) {
        int r = lum_port_recv(g_me_port, &m, timeout_ms);
        if (r <= 0) break;
        translate_ws_msg(&m);
        timeout_ms = 0;
    }
}

/* ================================================================ Xlib API */

Bool XSupportsLocale(void) { return True; }
XErrorHandler XSetErrorHandler(XErrorHandler h) { (void)h; return 0; }

static XID dummy_alloc(struct _XDisplay *d) { (void)d; return g_next_xid++; }

Display *XOpenDisplay(_Xconst char *display_name) {
    (void)display_name;
    g_ws_port = lum_port_lookup(WS_PORT);
    if (g_ws_port < 0) return 0;
    g_me_port = lum_port_create();
    if (g_me_port < 0) return 0;

    char ppath[48];
    snprintf(ppath, sizeof ppath, "/dev/lumport:%d", g_me_port);
    g_poll_fd = open(ppath, O_RDONLY);
    if (g_poll_fd < 0) return 0;

    struct ws_ctl q = { WS_INFO, 0, 0, "" };
    struct ws_info_r ir;
    int scr_w = 1280, scr_h = 800;
    if (ws_rpc(&q, 8, WS_INFO_R, &ir, sizeof ir) == 0 && ir.gi.active) {
        scr_w = ir.gi.width;
        scr_h = ir.gi.height;
    }

    memset(&g_vis, 0, sizeof g_vis);
    g_vis.visualid     = 0x21;
    g_vis.class        = TrueColor;
    g_vis.red_mask     = 0x00FF0000UL;
    g_vis.green_mask   = 0x0000FF00UL;
    g_vis.blue_mask    = 0x000000FFUL;
    g_vis.bits_per_rgb = 8;
    g_vis.map_entries  = 256;

    memset(&g_depth, 0, sizeof g_depth);
    g_depth.depth    = 24;
    g_depth.nvisuals = 1;
    g_depth.visuals  = &g_vis;

    memset(&g_sfmt, 0, sizeof g_sfmt);
    g_sfmt.depth          = 24;
    g_sfmt.bits_per_pixel = 32;
    g_sfmt.scanline_pad   = 32;

    memset(&g_def_gc, 0, sizeof g_def_gc);
    g_def_gc.fg = 0xFF000000u;

    memset(&g_scr, 0, sizeof g_scr);
    g_scr.display      = &g_dpy;
    g_scr.root         = ROOT_WIN_ID;
    g_scr.width        = scr_w;
    g_scr.height       = scr_h;
    g_scr.mwidth       = scr_w * 254 / 960;
    g_scr.mheight      = scr_h * 254 / 960;
    g_scr.ndepths      = 1;
    g_scr.depths       = &g_depth;
    g_scr.root_depth   = 24;
    g_scr.root_visual  = &g_vis;
    g_scr.default_gc   = (GC)&g_def_gc;
    g_scr.cmap         = 1;
    g_scr.white_pixel  = 0x00FFFFFFUL;
    g_scr.black_pixel  = 0x00000000UL;

    memset(&g_dpy, 0, sizeof g_dpy);
    g_dpy.fd                  = g_poll_fd;
    g_dpy.proto_major_version = 11;
    g_dpy.proto_minor_version = 0;
    g_dpy.vendor              = "LumanovOS WindowServer";
    g_dpy.resource_alloc      = dummy_alloc;
    g_dpy.byte_order          = LSBFirst;
    g_dpy.bitmap_unit         = 32;
    g_dpy.bitmap_pad          = 32;
    g_dpy.bitmap_bit_order    = LSBFirst;
    g_dpy.nformats            = 1;
    g_dpy.pixmap_format       = &g_sfmt;
    g_dpy.display_name        = ":0";
    g_dpy.default_screen      = 0;
    g_dpy.nscreens            = 1;
    g_dpy.screens             = &g_scr;
    g_dpy.min_keycode         = 8;
    g_dpy.max_keycode         = 255;

    return &g_dpy;
}

int XCloseDisplay(Display *dpy) {
    (void)dpy;
    if (g_win_id >= 0 && g_ws_port >= 0) {
        struct lum_msg m;
        struct ws_close *cl = (struct ws_close *)m.data;
        cl->op = WS_CLOSE; cl->win = g_win_id;
        m.reply = g_me_port; m.len = sizeof(*cl);
        lum_port_send(g_ws_port, &m);
        g_win_id = -1;
    }
    if (g_canvas) { lum_shm_unmap(g_canvas); g_canvas = 0; }
    if (g_poll_fd >= 0) { close(g_poll_fd); g_poll_fd = -1; }
    return 0;
}

int XConnectionNumber(Display *dpy) { return dpy ? dpy->fd : g_poll_fd; }
Colormap XDefaultColormap(Display *dpy, int scr) { (void)dpy; (void)scr; return 1; }
Colormap XCreateColormap(Display *dpy, Window w, Visual *v, int alloc) { (void)dpy; (void)w; (void)v; (void)alloc; return 1; }

Status XMatchVisualInfo(Display *dpy, int screen, int depth, int class, XVisualInfo *vinfo_return) {
    (void)dpy;
    if ((depth != 24 && depth != 32) || class != TrueColor || !vinfo_return) return 0;
    memset(vinfo_return, 0, sizeof *vinfo_return);
    vinfo_return->visual        = &g_vis;
    vinfo_return->visualid      = g_vis.visualid;
    vinfo_return->screen        = screen;
    vinfo_return->depth         = 24;
    vinfo_return->class         = TrueColor;
    vinfo_return->red_mask      = 0x00FF0000UL;
    vinfo_return->green_mask    = 0x0000FF00UL;
    vinfo_return->blue_mask     = 0x000000FFUL;
    vinfo_return->colormap_size = 256;
    vinfo_return->bits_per_rgb  = 8;
    return 1;
}

XPixmapFormatValues *XListPixmapFormats(Display *dpy, int *count_return) {
    (void)dpy;
    XPixmapFormatValues *pf = malloc(sizeof(*pf));
    if (!pf) { *count_return = 0; return 0; }
    pf->depth          = 24;
    pf->bits_per_pixel = 32;
    pf->scanline_pad   = 32;
    *count_return = 1;
    return pf;
}

Window XCreateWindow(Display *dpy, Window parent, int x, int y,
                     unsigned int width, unsigned int height, unsigned int border_width,
                     int depth, unsigned int class, Visual *visual,
                     unsigned long valuemask, XSetWindowAttributes *attributes) {
    (void)dpy; (void)parent; (void)x; (void)y; (void)border_width;
    (void)depth; (void)class; (void)visual; (void)valuemask; (void)attributes;

    int max_w = g_scr.width - 60 > 640 ? g_scr.width - 60 : 640;
    int max_h = g_scr.height - 100 > 440 ? g_scr.height - 100 : 440;
    int w = (int)width > max_w ? max_w : ((int)width < 400 ? 960 : (int)width);
    int h = (int)height > max_h ? max_h : ((int)height < 300 ? 600 : (int)height);

    struct ws_create req;
    memset(&req, 0, sizeof req);
    req.op    = WS_CREATE;
    req.w     = w;
    req.h     = h;
    req.flags = WIN_CENTER | WIN_RESIZABLE;
    snprintf(req.title, sizeof req.title, "Links Web Tarayıcı");

    struct ws_created rep;
    if (ws_rpc(&req, sizeof req, WS_CREATED, &rep, sizeof rep) < 0 || rep.win < 0)
        return 0;

    uint32_t *px = (uint32_t *)lum_shm_map(rep.shm);
    if (!px) return 0;

    g_win_id = rep.win;
    g_shm_id = rep.shm;
    g_canvas = px;
    g_win_w  = rep.w;
    g_win_h  = rep.h;
    g_pitch  = rep.pitch;
    for (int r = 0; r < g_win_h; r++)
        for (int c = 0; c < g_win_w; c++)
            g_canvas[r * g_pitch + c] = 0xFFFFFFFFu;

    return MAIN_WIN_ID;
}

int XDestroyWindow(Display *dpy, Window w) {
    (void)dpy;
    if (w == MAIN_WIN_ID && g_win_id >= 0) {
        struct lum_msg m;
        struct ws_close *cl = (struct ws_close *)m.data;
        cl->op = WS_CLOSE; cl->win = g_win_id;
        m.reply = g_me_port; m.len = sizeof(*cl);
        lum_port_send(g_ws_port, &m);
        g_win_id = -1;
    }
    return 0;
}

int XMapWindow(Display *dpy, Window w) {
    (void)dpy;
    if (w == MAIN_WIN_ID) {
        push_configure(g_win_w, g_win_h);
        push_expose(0, 0, g_win_w, g_win_h);
        mark_dirty(0, 0, g_win_w, g_win_h);
        flush_dirty();
    }
    return 0;
}

int XSelectInput(Display *dpy, Window w, long mask) { (void)dpy; (void)w; (void)mask; return 0; }
int XSetWindowBackgroundPixmap(Display *dpy, Window w, Pixmap p) { (void)dpy; (void)w; (void)p; return 0; }

Pixmap XCreatePixmap(Display *dpy, Drawable d, unsigned int width, unsigned int height, unsigned int depth) {
    (void)dpy; (void)d; (void)depth;
    if (width == 0 || height == 0 || width > 8192 || height > 8192) return 0;
    for (int i = 0; i < MAX_PIXMAPS; i++) {
        if (!g_pixmaps[i].px) {
            uint32_t *buf = calloc((size_t)width * height, sizeof(uint32_t));
            if (!buf) return 0;
            g_pixmaps[i].id = g_next_xid++;
            g_pixmaps[i].w  = (int)width;
            g_pixmaps[i].h  = (int)height;
            g_pixmaps[i].px = buf;
            return g_pixmaps[i].id;
        }
    }
    return 0;
}

int XFreePixmap(Display *dpy, Pixmap pixmap) {
    (void)dpy;
    for (int i = 0; i < MAX_PIXMAPS; i++) {
        if (g_pixmaps[i].px && g_pixmaps[i].id == pixmap) {
            free(g_pixmaps[i].px);
            memset(&g_pixmaps[i], 0, sizeof g_pixmaps[i]);
            return 0;
        }
    }
    return 0;
}

GC XCreateGC(Display *dpy, Drawable d, unsigned long valuemask, XGCValues *values) {
    (void)dpy; (void)d;
    struct lum_gc *gc = calloc(1, sizeof(struct lum_gc));
    if (!gc) return (GC)&g_def_gc;
    gc->fg = 0xFF000000u;
    if ((valuemask & GCForeground) && values)
        gc->fg = 0xFF000000u | ((uint32_t)values->foreground & 0x00FFFFFFu);
    return (GC)gc;
}

int XFreeGC(Display *dpy, GC raw_gc) {
    (void)dpy;
    if (raw_gc && raw_gc != (GC)&g_def_gc) free(raw_gc);
    return 0;
}

int XSetForeground(Display *dpy, GC raw_gc, unsigned long fg) {
    (void)dpy;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    if (gc) gc->fg = 0xFF000000u | ((uint32_t)fg & 0x00FFFFFFu);
    return 0;
}

int XSetLineAttributes(Display *dpy, GC raw_gc, unsigned int lw, int ls, int cs, int js) {
    (void)dpy; (void)ls; (void)cs; (void)js;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    if (gc) gc->line_w = (int)lw;
    return 0;
}

int XSetClipRectangles(Display *dpy, GC raw_gc, int clip_x, int clip_y, XRectangle rects[], int n, int ordering) {
    (void)dpy; (void)ordering;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    if (!gc) return 0;
    if (n <= 0 || !rects) { gc->nclips = 0; return 0; }
    gc->nclips = n > MAX_CLIPS ? MAX_CLIPS : n;
    for (int i = 0; i < gc->nclips; i++) {
        gc->clips[i].x      = (short)(rects[i].x + clip_x);
        gc->clips[i].y      = (short)(rects[i].y + clip_y);
        gc->clips[i].width  = rects[i].width;
        gc->clips[i].height = rects[i].height;
    }
    return 0;
}

static int ximg_destroy(XImage *img) {
    if (!img) return 0;
    if (img->data) free(img->data);
    free(img);
    return 1;
}

XImage *XCreateImage(Display *dpy, Visual *vis, unsigned int depth, int format,
                     int offset, char *data, unsigned int width, unsigned int height,
                     int bitmap_pad, int bytes_per_line) {
    (void)dpy; (void)vis;
    XImage *im = calloc(1, sizeof(*im));
    if (!im) return 0;
    im->width            = (int)width;
    im->height           = (int)height;
    im->xoffset          = offset;
    im->format           = format;
    im->data             = data;
    im->byte_order       = LSBFirst;
    im->bitmap_unit      = 32;
    im->bitmap_bit_order = LSBFirst;
    im->bitmap_pad       = bitmap_pad ? bitmap_pad : 32;
    im->depth            = (int)depth;
    im->bits_per_pixel   = 32;
    im->bytes_per_line   = bytes_per_line ? bytes_per_line : (int)(width * 4);
    im->red_mask         = 0x00FF0000UL;
    im->green_mask       = 0x0000FF00UL;
    im->blue_mask        = 0x000000FFUL;
    im->f.destroy_image  = ximg_destroy;
    return im;
}

int XPutImage(Display *dpy, Drawable d, GC raw_gc, XImage *img,
              int src_x, int src_y, int dest_x, int dest_y,
              unsigned int width, unsigned int height) {
    (void)dpy;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    if (!img || !img->data) return 0;
    uint32_t *dst; int dw, dh, dpitch; bool is_win;
    if (!get_surface(d, &dst, &dw, &dh, &dpitch, &is_win)) return 0;

    for (int ry = 0; ry < (int)height; ry++) {
        int sy = src_y + ry, ty = dest_y + ry;
        if (sy < 0 || sy >= img->height || ty < 0 || ty >= dh) continue;
        const uint32_t *srow = (const uint32_t *)(img->data + (size_t)sy * img->bytes_per_line);
        uint32_t *drow = dst + (size_t)ty * dpitch;
        for (int rx = 0; rx < (int)width; rx++) {
            int sx = src_x + rx, tx = dest_x + rx;
            if (sx < 0 || sx >= img->width || tx < 0 || tx >= dw) continue;
            if (gc && gc->nclips > 0 && !pt_in_gc_clip(raw_gc, tx, ty)) continue;
            drow[tx] = 0xFF000000u | (srow[sx] & 0x00FFFFFFu);
        }
    }
    if (is_win) mark_dirty(dest_x, dest_y, (int)width, (int)height);
    return 0;
}

int XFillRectangle(Display *dpy, Drawable d, GC raw_gc, int x, int y, unsigned int width, unsigned int height) {
    (void)dpy;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    uint32_t *dst; int dw, dh, dpitch; bool is_win;
    if (!get_surface(d, &dst, &dw, &dh, &dpitch, &is_win)) return 0;
    uint32_t col = gc ? gc->fg : 0xFF000000u;

    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + (int)width > dw ? dw : x + (int)width;
    int y1 = y + (int)height > dh ? dh : y + (int)height;
    for (int ty = y0; ty < y1; ty++) {
        uint32_t *drow = dst + (size_t)ty * dpitch;
        for (int tx = x0; tx < x1; tx++) {
            if (gc && gc->nclips > 0 && !pt_in_gc_clip(raw_gc, tx, ty)) continue;
            drow[tx] = col;
        }
    }
    if (is_win) mark_dirty(x0, y0, x1 - x0, y1 - y0);
    return 0;
}

int XDrawLine(Display *dpy, Drawable d, GC raw_gc, int x1, int y1, int x2, int y2) {
    (void)dpy;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    uint32_t *dst; int dw, dh, dpitch; bool is_win;
    if (!get_surface(d, &dst, &dw, &dh, &dpitch, &is_win)) return 0;
    uint32_t col = gc ? gc->fg : 0xFF000000u;

    int dx = x2 > x1 ? x2 - x1 : x1 - x2, sx = x1 < x2 ? 1 : -1;
    int dy = y2 > y1 ? y1 - y2 : y2 - y1, sy = y1 < y2 ? 1 : -1;
    int err = dx + dy, cx = x1, cy = y1;
    for (;;) {
        if (cx >= 0 && cx < dw && cy >= 0 && cy < dh && (!gc || gc->nclips <= 0 || pt_in_gc_clip(raw_gc, cx, cy)))
            dst[(size_t)cy * dpitch + cx] = col;
        if (cx == x2 && cy == y2) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; cx += sx; }
        if (e2 <= dx) { err += dx; cy += sy; }
    }
    if (is_win) {
        int lx = x1 < x2 ? x1 : x2, ly = y1 < y2 ? y1 : y2;
        mark_dirty(lx, ly, dx + 1, (-dy) + 1);
    }
    return 0;
}

int XCopyArea(Display *dpy, Drawable src, Drawable dest, GC raw_gc,
              int src_x, int src_y, unsigned int width, unsigned int height,
              int dest_x, int dest_y) {
    (void)dpy;
    struct lum_gc *gc = (struct lum_gc *)raw_gc;
    uint32_t *sp, *dp; int sw, sh, spitch, dw, dh, dpitch; bool swin, dwin;
    if (!get_surface(src, &sp, &sw, &sh, &spitch, &swin)) return 0;
    if (!get_surface(dest, &dp, &dw, &dh, &dpitch, &dwin)) return 0;

    int h = (int)height, w = (int)width;
    int y_start = (sp == dp && dest_y > src_y) ? h - 1 : 0;
    int y_end   = (sp == dp && dest_y > src_y) ? -1 : h;
    int y_step  = (sp == dp && dest_y > src_y) ? -1 : 1;

    for (int ry = y_start; ry != y_end; ry += y_step) {
        int sy = src_y + ry, ty = dest_y + ry;
        if (sy < 0 || sy >= sh || ty < 0 || ty >= dh) continue;
        if (sp == dp && dest_x > src_x) {
            for (int rx = w - 1; rx >= 0; rx--) {
                int sx = src_x + rx, tx = dest_x + rx;
                if (sx < 0 || sx >= sw || tx < 0 || tx >= dw) continue;
                if (gc && gc->nclips > 0 && !pt_in_gc_clip(raw_gc, tx, ty)) continue;
                dp[(size_t)ty * dpitch + tx] = sp[(size_t)sy * spitch + sx];
            }
        } else {
            for (int rx = 0; rx < w; rx++) {
                int sx = src_x + rx, tx = dest_x + rx;
                if (sx < 0 || sx >= sw || tx < 0 || tx >= dw) continue;
                if (gc && gc->nclips > 0 && !pt_in_gc_clip(raw_gc, tx, ty)) continue;
                dp[(size_t)ty * dpitch + tx] = sp[(size_t)sy * spitch + sx];
            }
        }
    }
    if (dwin) mark_dirty(dest_x, dest_y, w, h);
    if (dwin && sp == dp) flush_dirty();
    return 0;
}

int XFlush(Display *dpy) { (void)dpy; flush_dirty(); return 0; }
int XSync(Display *dpy, Bool discard) {
    (void)dpy;
    flush_dirty();
    if (discard) { g_ev_head = g_ev_tail = 0; g_dpy.qlen = 0; }
    else pump_ws(0);
    return 0;
}

int XPending(Display *dpy) {
    (void)dpy;
    pump_ws(0);
    return (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
}

int XNextEvent(Display *dpy, XEvent *event_return) {
    (void)dpy;
    while (g_ev_head == g_ev_tail)
        pump_ws(25);
    struct ev_meta em = g_evq[g_ev_head];
    g_ev_head = (g_ev_head + 1) % EVQ_CAP;
    g_dpy.qlen = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
    if (em.ev.type == KeyPress) g_last_key = em;
    *event_return = em.ev;
    return 0;
}

Bool XCheckWindowEvent(Display *dpy, Window w, long event_mask, XEvent *event_return) {
    (void)dpy; (void)w; (void)event_mask;
    pump_ws(0);
    if (g_ev_head == g_ev_tail) return False;
    struct ev_meta em = g_evq[g_ev_head];
    g_ev_head = (g_ev_head + 1) % EVQ_CAP;
    g_dpy.qlen = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
    if (em.ev.type == KeyPress) g_last_key = em;
    *event_return = em.ev;
    return True;
}

Bool XCheckTypedEvent(Display *dpy, int event_type, XEvent *event_return) {
    (void)dpy;
    pump_ws(0);
    int n = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
    for (int i = 0; i < n; i++) {
        int idx = (g_ev_head + i) % EVQ_CAP;
        if (g_evq[idx].ev.type == event_type) {
            *event_return = g_evq[idx].ev;
            for (int k = i; k > 0; k--)
                g_evq[(g_ev_head + k) % EVQ_CAP] = g_evq[(g_ev_head + k - 1) % EVQ_CAP];
            g_ev_head = (g_ev_head + 1) % EVQ_CAP;
            g_dpy.qlen = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
            return True;
        }
    }
    return False;
}

int XPutBackEvent(Display *dpy, XEvent *event) {
    (void)dpy;
    g_ev_head = (g_ev_head - 1 + EVQ_CAP) % EVQ_CAP;
    memset(&g_evq[g_ev_head], 0, sizeof(g_evq[0]));
    g_evq[g_ev_head].ev = *event;
    g_dpy.qlen = (g_ev_tail - g_ev_head + EVQ_CAP) % EVQ_CAP;
    return 0;
}

Bool XFilterEvent(XEvent *ev, Window w) { (void)ev; (void)w; return False; }

int XLookupString(XKeyEvent *ev, char *buf, int bytes_buf, KeySym *keysym_ret, XComposeStatus *st) {
    (void)st;
    KeySym ks = (KeySym)ev->serial;
    if (keysym_ret) *keysym_ret = ks;
    if (buf && bytes_buf > 0) {
        int cp = g_last_key.utf8_len < bytes_buf ? g_last_key.utf8_len : bytes_buf;
        if (cp > 0) memcpy(buf, g_last_key.utf8, (size_t)cp);
        if (cp < bytes_buf) buf[cp] = 0;
        return cp;
    }
    return 0;
}

int Xutf8LookupString(XIC ic, XKeyPressedEvent *ev, char *buf, int bytes_buf, KeySym *keysym_ret, Status *status_ret) {
    (void)ic;
    int n = XLookupString(ev, buf, bytes_buf, keysym_ret, 0);
    if (status_ret) *status_ret = (n > 0 && keysym_ret && *keysym_ret) ? XLookupBoth : (n > 0 ? XLookupChars : XLookupKeySym);
    return n;
}

char *XKeysymToString(KeySym ks) {
    static char sbuf[16];
    if (ks >= 32 && ks < 127) { sbuf[0] = (char)ks; sbuf[1] = 0; return sbuf; }
    return 0;
}

/* ---------------- Pencere Basligi, Atomlar, Pano ve Girdi Yontemi ---------------- */

static void set_win_title(const char *title) {
    if (!title || g_win_id < 0 || g_ws_port < 0) return;
    struct lum_msg m;
    struct ws_title *wt = (struct ws_title *)m.data;
    memset(wt, 0, sizeof *wt);
    wt->op  = WS_TITLE;
    wt->win = g_win_id;
    snprintf(wt->title, sizeof wt->title, "%s", title);
    m.reply = g_me_port;
    m.len   = sizeof(*wt);
    lum_port_send(g_ws_port, &m);
}

int XStoreName(Display *dpy, Window w, _Xconst char *window_name) {
    (void)dpy;
    if (w == MAIN_WIN_ID) set_win_title(window_name);
    return 0;
}

void XSetWMName(Display *dpy, Window w, XTextProperty *tp) {
    (void)dpy;
    if (w == MAIN_WIN_ID && tp && tp->value) set_win_title((const char *)tp->value);
}

void XSetWMIconName(Display *dpy, Window w, XTextProperty *tp) { (void)dpy; (void)w; (void)tp; }
int  XSetWMHints(Display *dpy, Window w, XWMHints *h) { (void)dpy; (void)w; (void)h; return 0; }
int  XSetClassHint(Display *dpy, Window w, XClassHint *h) { (void)dpy; (void)w; (void)h; return 0; }

Status XStringListToTextProperty(char **list, int count, XTextProperty *tp) {
    if (!list || count <= 0 || !tp) return 0;
    size_t l = strlen(list[0]);
    tp->value    = (unsigned char *)strdup(list[0]);
    tp->encoding = XA_STRING;
    tp->format   = 8;
    tp->nitems   = l;
    return tp->value ? 1 : 0;
}

int XmbTextListToTextProperty(Display *dpy, char **list, int count, XICCEncodingStyle style, XTextProperty *tp) {
    (void)dpy; (void)style;
    return XStringListToTextProperty(list, count, tp) ? 0 : -1;
}

Atom XInternAtom(Display *dpy, _Xconst char *atom_name, Bool only_if_exists) {
    (void)dpy; (void)only_if_exists;
    if (!atom_name) return None;
    if (!strcmp(atom_name, "WM_PROTOCOLS"))     return g_atom_wm_protocols;
    if (!strcmp(atom_name, "WM_DELETE_WINDOW")) return g_atom_wm_delete;
    if (!strcmp(atom_name, "CLIPBOARD"))        return g_atom_clipboard;
    if (!strcmp(atom_name, "UTF8_STRING"))      return g_atom_utf8_string;
    if (!strcmp(atom_name, "TARGETS"))          return g_atom_targets;
    return g_next_atom++;
}

Status XSetWMProtocols(Display *dpy, Window w, Atom *protocols, int count) {
    (void)dpy; (void)w; (void)protocols; (void)count;
    return 1;
}

int XChangeProperty(Display *dpy, Window w, Atom prop, Atom type, int fmt, int mode, _Xconst unsigned char *data, int nelements) {
    (void)dpy; (void)w; (void)prop; (void)type; (void)mode;
    if (fmt == 8 && data && nelements > 0) {
        free(g_sel_buf);
        g_sel_buf = malloc((size_t)nelements + 1);
        if (g_sel_buf) {
            memcpy(g_sel_buf, data, (size_t)nelements);
            g_sel_buf[nelements] = 0;
            g_sel_len = nelements;
        }
    }
    return 0;
}

int XGetWindowProperty(Display *dpy, Window w, Atom prop, long off, long len, Bool del, Atom req_type,
                       Atom *actual_type, int *actual_fmt, unsigned long *nitems, unsigned long *bytes_after, unsigned char **prop_ret) {
    (void)dpy; (void)w; (void)prop; (void)off; (void)len; (void)del; (void)req_type;
    if (actual_type) *actual_type = XA_STRING;
    if (actual_fmt)  *actual_fmt  = 8;
    if (bytes_after) *bytes_after = 0;
    if (g_sel_buf && g_sel_len > 0) {
        *prop_ret = malloc((size_t)g_sel_len + 1);
        if (*prop_ret) { memcpy(*prop_ret, g_sel_buf, (size_t)g_sel_len + 1); *nitems = (unsigned long)g_sel_len; return Success; }
    }
    *nitems = 0;
    *prop_ret = 0;
    return Success;
}

int XSetSelectionOwner(Display *dpy, Atom sel, Window owner, Time t) { (void)dpy; (void)sel; (void)owner; (void)t; return 0; }
int XConvertSelection(Display *dpy, Atom sel, Atom target, Atom prop, Window requestor, Time t) {
    (void)dpy; (void)sel; (void)target; (void)prop; (void)requestor; (void)t;
    return 0;
}
Status XSendEvent(Display *dpy, Window w, Bool prop, long mask, XEvent *ev) {
    (void)dpy; (void)w; (void)prop; (void)mask;
    if (ev) { struct ev_meta em; memset(&em, 0, sizeof em); em.ev = *ev; evq_push(&em); }
    return 1;
}

Status XAllocColor(Display *dpy, Colormap cmap, XColor *c) {
    (void)dpy; (void)cmap;
    if (c) c->pixel = ((unsigned long)(c->red >> 8) << 16) | ((unsigned long)(c->green >> 8) << 8) | (c->blue >> 8);
    return 1;
}
int XFreeColors(Display *dpy, Colormap cmap, unsigned long px[], int np, unsigned long pl) { (void)dpy; (void)cmap; (void)px; (void)np; (void)pl; return 0; }
int XQueryColor(Display *dpy, Colormap cmap, XColor *c) { (void)dpy; (void)cmap; (void)c; return 0; }
int XQueryColors(Display *dpy, Colormap cmap, XColor cs[], int nc) { (void)dpy; (void)cmap; (void)cs; (void)nc; return 0; }
int XStoreColors(Display *dpy, Colormap cmap, XColor cs[], int nc) { (void)dpy; (void)cmap; (void)cs; (void)nc; return 0; }

XIM XOpenIM(Display *dpy, struct _XrmHashBucketRec *db, char *rn, char *rc) { (void)dpy; (void)db; (void)rn; (void)rc; return (XIM)1; }
Status XCloseIM(XIM im) { (void)im; return 1; }
XIC XCreateIC(XIM im, ...) { (void)im; return (XIC)1; }
void XDestroyIC(XIC ic) { (void)ic; }

int XFree(void *data) { free(data); return 1; }
