#include "ui.h"
#include "ws.h"

int  ws_connect(void);
int  ws_send(const void *data, int len);
int  ws_next(struct lum_msg *m, long timeout_ms);
void ws_stash(struct lum_msg *m);
int  ws_call(const void *req, int len, uint32_t want, void *reply, int rlen);

static uint8_t font[4096];
static uint8_t *luf_pack;
static bool ready;
static int dbl_ms = 450;

static void load_luf_pack(void) {
    struct lum_stat st;
    if (stat("/etc/sistem.luf", &st) < 0 || st.size < 64 || st.size > 2 * 1024 * 1024) return;
    luf_pack = malloc((size_t)st.size);
    if (!luf_pack) return;
    int fd = open("/etc/sistem.luf", O_RDONLY);
    long got = 0;
    while (fd >= 0 && got < (long)st.size) {
        long r = read(fd, luf_pack + got, (size_t)st.size - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    if (fd >= 0) close(fd);
    if (got == (long)st.size) gfx_load_pack(luf_pack, (uint32_t)got);
}

uint32_t ui_pal[P_N];
bool ui_dark;

void ui_theme_load(void) {
    struct gui_info gi;
    memset(&gi, 0, sizeof gi);
    gui_info(&gi);
    ui_dark = gi.dark;
    uint32_t a = gi.accent ? gi.accent : RGB(0, 122, 255);
    if (gi.dbl_ms) dbl_ms = gi.dbl_ms;
    static const uint32_t light[P_N] = {RGB(236, 236, 236), RGB(246, 246, 246), RGB(255, 255, 255), RGB(29, 29, 31),
        RGB(134, 134, 139), RGB(214, 214, 214), 0, 0, RGB(232, 232, 234), RGB(220, 220, 224),
        RGB(255, 255, 255), RGB(242, 242, 242), RGB(200, 200, 200)};
    static const uint32_t dark[P_N] = {RGB(38, 38, 40), RGB(46, 46, 50), RGB(30, 30, 32), RGB(236, 236, 240),
        RGB(150, 150, 158), RGB(66, 66, 72), 0, 0, RGB(44, 44, 48), RGB(62, 62, 68),
        RGB(86, 86, 92), RGB(70, 70, 76), RGB(40, 40, 44)};
    memcpy(ui_pal, ui_dark ? dark : light, sizeof ui_pal);
    ui_pal[P_ACCENT] = a;
    ui_pal[P_SELECT] = gfx_mix(ui_pal[P_SURFACE], a, ui_dark ? 110 : 60);
}

bool ui_init(void) {
    if (ready) return true;
    struct gui_info gi;
    if (gui_info(&gi) < 0 || !gi.active) return false;
    if (get_font(font) < 0) return false;
    gfx_set_font(font);
    load_luf_pack();
    ui_theme_load();
    ready = true;
    return true;
}

/* cift tampon: uygulama ozel tampona cizer, ui_flush tek kopyayla gosterir.
 * Boylece sunucu yarim cizilmis kareyi (yukaridan asagi yenilenme) hic gormez. */
static void set_buffers(window_t *win, uint32_t *front, int w, int h, int pitch) {
    win->front = front;
    size_t bytes = (size_t)pitch * (size_t)h * 4;
    uint32_t *back = malloc(bytes);
    if (back) { memcpy(back, front, bytes); gfx_canvas(&win->c, back, w, h, pitch); }
    else { win->front = 0; gfx_canvas(&win->c, front, w, h, pitch); }
}

window_t *ui_open(const char *title, int w, int h) { return ui_open_ex(title, w, h, 0); }

window_t *ui_open_popup(const char *title, int x, int y, int w, int h, uint32_t flags) {
    if (!ui_init()) return 0;
    struct ws_create q;
    memset(&q, 0, sizeof q);
    q.op = WS_CREATE;
    q.w = w;
    q.h = h;
    q.x = x;
    q.y = y;
    q.flags = WIN_POPUP | flags;
    snprintf(q.title, sizeof q.title, "%s", title);
    struct ws_created r;
    if (ws_call(&q, sizeof q, WS_CREATED, &r, sizeof r) < 0 || r.win < 0) return 0;
    uint32_t *px = shm_map(r.shm);
    if (!px) return 0;
    window_t *win = malloc(sizeof *win);
    win->id = r.win;
    win->w = r.w;
    win->h = r.h;
    set_buffers(win, px, r.w, r.h, r.pitch);
    return win;
}

void ui_move(window_t *w, int x, int y, int ww, int hh) {
    struct ws_move m = {WS_MOVE, w->id, x, y, ww, hh};
    ws_send(&m, sizeof m);
}

window_t *ui_open_ex(const char *title, int w, int h, uint32_t flags) {
    if (!ui_init()) {
        printf("Bu uygulama masaustu gerektirir.\n");
        return 0;
    }
    struct ws_create q;
    memset(&q, 0, sizeof q);
    q.op = WS_CREATE;
    q.w = w;
    q.h = h;
    q.flags = WIN_CENTER | flags;
    snprintf(q.title, sizeof q.title, "%s", title);
    struct ws_created r;
    if (ws_call(&q, sizeof q, WS_CREATED, &r, sizeof r) < 0 || r.win < 0) return 0;
    uint32_t *px = shm_map(r.shm);
    if (!px) return 0;
    window_t *win = malloc(sizeof *win);
    win->id = r.win;
    win->w = r.w;
    win->h = r.h;
    set_buffers(win, px, r.w, r.h, r.pitch);
    return win;
}

void ui_flush(window_t *w) {
    if (w->front && w->front != w->c.px) memcpy(w->front, w->c.px, (size_t)w->c.pitch * (size_t)w->h * 4);
    struct ws_flush f = {WS_FLUSH, w->id, 0, 0, w->w, w->h};
    ws_send(&f, sizeof f);
}

/* yalnizca degisen dikdortgeni goster (kopya + sunucuda birlestirme bu alanla sinirli) */
void ui_flush_rect(window_t *w, int x, int y, int rw, int rh) {
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > w->w) rw = w->w - x;
    if (y + rh > w->h) rh = w->h - y;
    if (rw <= 0 || rh <= 0) return;
    if (w->front && w->front != w->c.px)
        for (int yy = y; yy < y + rh; yy++)
            memcpy(w->front + (size_t)yy * w->c.pitch + x, w->c.px + (size_t)yy * w->c.pitch + x, (size_t)rw * 4);
    struct ws_flush f = {WS_FLUSH, w->id, x, y, rw, rh};
    ws_send(&f, sizeof f);
}

/* olay al: once kuyruk, sonra kapi. Baska pencerenin olayi kuyruga doner.
 * WS_RESIZED: yeni tampon eslenir, uygulamaya EV_RESIZE olarak verilir.
 * EV_THEME: palet yenilenir, EV_RESIZE olarak verilir (yeniden cizim). */
bool ui_focus_events;

int ui_event(window_t *w, struct gui_event *ev, long t) {
    uint64_t end = t > 0 ? uptime_ms() + (uint64_t)t : 0;
    struct lum_msg deferred[8];
    int nd = 0, ret = 0;
    for (;;) {
        long left = t < 0 ? -1 : t == 0 ? 0 : (long)(end > uptime_ms() ? end - uptime_ms() : 0);
        struct lum_msg m;
        int r = ws_next(&m, left);
        if (r <= 0) { ret = r; break; }
        uint32_t op = *(uint32_t *)m.data;
        if (op == WS_EVENT) {
            struct ws_event *e = (struct ws_event *)m.data;
            if (e->win != w->id) { if (nd < 8) deferred[nd++] = m; continue; }
            if ((e->ev.type == EV_FOCUS || e->ev.type == EV_MOVED) && !ui_focus_events) continue;
            *ev = e->ev;
            if (ev->type == EV_THEME) { ui_theme_load(); ev->type = EV_RESIZE; ev->x = w->w; ev->y = w->h; }
            ret = 1;
            break;
        }
        if (op == WS_RESIZED) {
            struct ws_resized *z = (struct ws_resized *)m.data;
            if (z->win != w->id) { if (nd < 8) deferred[nd++] = m; continue; }
            uint32_t *px = shm_map(z->shm);
            if (!px) continue;
            if (w->front) { shm_unmap(w->front); free(w->c.px); } else shm_unmap(w->c.px);
            w->w = z->w;
            w->h = z->h;
            set_buffers(w, px, z->w, z->h, z->pitch);
            memset(ev, 0, sizeof *ev);
            ev->type = EV_RESIZE;
            ev->x = z->w;
            ev->y = z->h;
            ret = 1;
            break;
        }
    }
    for (int i = 0; i < nd; i++) ws_stash(&deferred[i]);
    return ret;
}

void ui_close(window_t *w) {
    struct ws_close c = {WS_CLOSE, w->id};
    ws_send(&c, sizeof c);
    if (w->front) { shm_unmap(w->front); free(w->c.px); } else shm_unmap(w->c.px);
    free(w);
}

void ui_title(window_t *w, const char *t) {
    struct ws_title q;
    memset(&q, 0, sizeof q);
    q.op = WS_TITLE;
    q.win = w->id;
    size_t n = strlen(t);
    if (n >= sizeof q.title) {                  /* UTF-8 karakterini bolmeden kes */
        n = sizeof q.title - 1;
        while (n && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
    }
    memcpy(q.title, t, n);
    q.title[n] = '\0';
    ws_send(&q, sizeof q);
}

bool ui_hit(rect_t r, int x, int y) { return rect_contains(r, x, y); }

void ui_text_center(canvas_t *c, rect_t r, const char *s, uint32_t col) {
    gfx_text(c, r.x + (r.w - gfx_text_width(s)) / 2, r.y + (r.h - FONT_H) / 2, s, col);
}

void ui_text_clip(canvas_t *c, int x, int y, int max_w, const char *s, uint32_t col) {
    rect_t old = c->clip;
    gfx_clip(c, rect_intersect(old, rect_make(x, y - 2, max_w, FONT_H + 6)));
    gfx_text(c, x, y, s, col);
    c->clip = old;
}

void ui_button(canvas_t *c, rect_t r, const char *label, bool primary) {
    label = _(label);                                   /* N_() ile verilen etiketler de cevrilir */
    if (primary) {
        gfx_round_gradient(c, r.x, r.y, r.w, r.h, 6, gfx_mix(UI_ACCENT, RGB(255, 255, 255), 50), UI_ACCENT);
        ui_text_center(c, r, label, UI_ONACCENT);
    } else {
        gfx_round(c, r.x, r.y, r.w, r.h, 6, ui_pal[P_BTN_EDGE]);
        gfx_round_gradient(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 5, ui_pal[P_BTN_TOP], ui_pal[P_BTN_BOT]);
        ui_text_center(c, r, label, UI_TEXT);
    }
}

void ui_bar(canvas_t *c, rect_t r, int pct, uint32_t col) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gfx_round(c, r.x, r.y, r.w, r.h, r.h / 2, RGB(225, 225, 228));
    int fw = r.w * pct / 100;
    if (fw > r.h) gfx_round(c, r.x, r.y, fw, r.h, r.h / 2, col);
}

bool ui_double_click(int x, int y) {
    static uint64_t last_ms;
    static int lx = -100, ly = -100;
    struct lum_sysinfo si;
    sysinfo(&si);
    bool dbl = si.uptime_ms - last_ms < (uint64_t)dbl_ms && x - lx < 6 && lx - x < 6 && y - ly < 6 && ly - y < 6;
    last_ms = dbl ? 0 : si.uptime_ms;
    lx = x;
    ly = y;
    return dbl;
}

/* ------------------------------------------------------------ acilir menu */
#define MENU_ITEM_H 22

void ui_menu_open(ui_menu_t *m, window_t *win, int x, int y) {
    m->w = 140;
    for (int i = 0; i < m->n; i++) {
        int tw = gfx_text_width(_(m->items[i])) + 32;
        if (tw > m->w) m->w = tw;
    }
    int h = m->n * MENU_ITEM_H + 8;
    if (x + m->w > win->w - 2) x = win->w - 2 - m->w;
    if (y + h > win->h - 2) y = win->h - 2 - h;
    if (x < 2) x = 2;
    if (y < 2) y = 2;
    m->x = x;
    m->y = y;
    m->hover = -1;
    m->open = true;
}

bool ui_menu_inside(ui_menu_t *m, int x, int y) {
    return m->open && rect_contains(rect_make(m->x, m->y, m->w, m->n * MENU_ITEM_H + 8), x, y);
}

int ui_menu_hit(ui_menu_t *m, int x, int y) {
    if (!ui_menu_inside(m, x, y)) return -1;
    int i = (y - m->y - 4) / MENU_ITEM_H;
    return i >= 0 && i < m->n ? i : -1;
}

void ui_menu_draw(ui_menu_t *m, canvas_t *c) {
    if (!m->open) return;
    int h = m->n * MENU_ITEM_H + 8;
    gfx_round_blend(c, m->x + 2, m->y + 4, m->w, h, 8, 0, 40);
    gfx_round(c, m->x - 1, m->y - 1, m->w + 2, h + 2, 8, RGB(200, 200, 205));
    gfx_round(c, m->x, m->y, m->w, h, 7, RGB(248, 248, 250));
    for (int i = 0; i < m->n; i++) {
        int y = m->y + 4 + i * MENU_ITEM_H;
        bool hot = i == m->hover;
        if (hot) gfx_round(c, m->x + 5, y, m->w - 10, MENU_ITEM_H, 4, UI_ACCENT);
        gfx_text(c, m->x + 14, y + 3, _(m->items[i]), hot ? UI_ONACCENT : UI_TEXT);   /* etiketler N_() olabilir */
    }
}

/* ------------------------------------------------------------ metin girisi */
bool ui_field_key(ui_field_t *f, struct gui_event *e) {
    if (e->type != EV_KEY) return false;
    if (e->key == KEY_BACKSPACE && f->len) {
        do f->len--; while (f->len && (f->text[f->len] & 0xC0) == 0x80);
        f->text[f->len] = '\0';
        return true;
    }
    if (e->key == KEY_CHAR && (e->mods & MOD_CTRL)) {
        if (e->ch == 'c' || e->ch == 'C') { clip_set(f->text, f->len); return false; }
        if (e->ch == 'v' || e->ch == 'V') {
            char cb[64];
            int n = clip_get(cb, sizeof cb);
            if (n > 0) {
                int room = (int)sizeof f->text - 1 - f->len;
                if (n > room) n = room;
                if (n > 0) { memcpy(f->text + f->len, cb, (size_t)n); f->len += n; f->text[f->len] = '\0'; return true; }
            }
        }
        return false;
    }
    if (e->key == KEY_CHAR && !(e->mods & MOD_CTRL) && e->ch >= 32 && f->len + 5 < (int)sizeof f->text) {
        f->len += utf8_encode(e->ch, f->text + f->len);
        f->text[f->len] = '\0';
        return true;
    }
    return false;
}

/* ------------------------------------------------------------ ayar bilesenleri */
rect_t ui_switch_rect(int x, int y) { return rect_make(x, y, 42, 24); }

void ui_switch(canvas_t *c, int x, int y, bool on) {
    gfx_round(c, x, y, 42, 24, 12, on ? UI_ACCENT : (ui_dark ? RGB(80, 80, 86) : RGB(210, 210, 214)));
    int kx = on ? x + 20 : x + 2;
    gfx_round_blend(c, kx, y + 3, 20, 20, 10, 0, 40);
    gfx_round(c, kx, y + 2, 20, 20, 10, RGB(255, 255, 255));
}

void ui_slider(canvas_t *c, rect_t r, int v, int mn, int mx) {
    if (mx <= mn) mx = mn + 1;
    if (v < mn) v = mn;
    if (v > mx) v = mx;
    int cy = r.y + r.h / 2;
    int px = r.x + 10 + (r.w - 20) * (v - mn) / (mx - mn);
    gfx_round(c, r.x + 10, cy - 2, r.w - 20, 4, 2, ui_dark ? RGB(80, 80, 86) : RGB(206, 206, 210));
    gfx_round(c, r.x + 10, cy - 2, px - r.x - 10, 4, 2, UI_ACCENT);
    gfx_circle(c, px, cy + 1, 10, ui_dark ? RGB(20, 20, 22) : RGB(190, 190, 196));
    gfx_circle(c, px, cy, 9, RGB(255, 255, 255));
}

int ui_slider_value(rect_t r, int x, int mn, int mx) {
    int w = r.w - 20;
    int v = mn + (x - r.x - 10) * (mx - mn) / (w > 0 ? w : 1);
    return v < mn ? mn : v > mx ? mx : v;
}

void ui_segment(canvas_t *c, rect_t r, const char **items, int n, int sel) {
    gfx_round(c, r.x, r.y, r.w, r.h, 7, ui_dark ? RGB(56, 56, 60) : RGB(226, 226, 230));
    int w = r.w / n;
    for (int i = 0; i < n; i++) {
        rect_t s = rect_make(r.x + i * w + 2, r.y + 2, w - 4, r.h - 4);
        if (i == sel) gfx_round(c, s.x, s.y, s.w, s.h, 6, ui_dark ? RGB(100, 100, 106) : RGB(255, 255, 255));
        ui_text_center(c, s, _(items[i]), UI_TEXT);
    }
}

int ui_segment_hit(rect_t r, int n, int x, int y) {
    if (!rect_contains(r, x, y)) return -1;
    int i = (x - r.x) / (r.w / n);
    return i >= n ? n - 1 : i;
}

void ui_card(canvas_t *c, rect_t r) {
    gfx_round(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 10, UI_LINE);
    gfx_round(c, r.x, r.y, r.w, r.h, 9, UI_PANEL);
}
