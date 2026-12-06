/* =============================================================================
 *  Lumanov WindowServer - pencere yoneticisi ve compositor
 *
 *  - Her uygulama ayri bir surec; penceresinin piksel tamponu kernel'in
 *    ayirdigi fiziksel sayfalardir ve surecin adres alanina eslenir.
 *    Tampon her zaman ekran boyutundadir (pitch = ekran genisligi), boylece
 *    pencere yeniden boyutlandirilinca yeniden esleme gerekmez.
 *  - Uygulama tamponuna cizer, SYS_WIN_FLUSH ile haber verir.
 *  - Compositor sadece degisen bolgeyi (dirty rect) yeniden birlestirir:
 *    duvar kagidi -> masaustu simgeleri -> pencereler -> dock -> menu cubugu
 *    -> menuler -> arama -> imlec; once arka tampona, sonra ekrana.
 *  - Ekran durumlari: acilis -> giris -> masaustu (kilit = tekrar giris).
 *  - Canlilik: pencere acilma/kapanma/kucultme animasyonlari (olceklenen
 *    goruntu + saydamlik), buyutecli dock, ziplayan simgeler, masaustu
 *    widget'lari (analog saat, takvim, sistem), bildirimler, gecis solmalari.
 *    Animasyon varken compositor 100 Hz'de calisir, yoksa uyur.
 * ============================================================================= */
#include "lum.h"
#include "gfx.h"
#include "ws.h"
#include "codec.h"
#include "acilis_cizim.h"

/* ---- kullanici alani uyarlamalari */
#define HZ 100
#define PAGE_SIZE 4096
#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((uint64_t)(a) - 1))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
static uint64_t ticks(void) { return uptime_ms() / 10; }
static size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = '\0'; }
    return l;
}
static void wake(void) {}
static int32_t tz_sec = 3 * 3600;
static bool live_mode;
static int srv_port;
/* oturum */
static struct user users[16];
static int nusers, sel_user;                /* giris ekraninda secili kullanici */
static struct user session;                 /* oturumdaki kullanici (uid < 0: yok) */
static bool in_session;

#define MAX_WIN        32
#define EVQ            64
#define RAWQ           256
#define TITLE_H        28
#define MENU_H         24
#define DOCK_ICON      (cfg.dock_size)
#define DOCK_PAD       10
#define DOCK_SEP       14
#define DOCK_TOTAL     (DOCK_ICON + 2 * DOCK_PAD + 12)
#define SHADOW         14
#define SCREEN_W       1024
#define SCREEN_H       768
#define MIN_W          220
#define MIN_H          120
#define WINBUF_BASE    0x0000600000000000ULL
#define WINBUF_STRIDE  0x0000000001000000ULL
#define ANIM_KEY       0x00FF00FEu   /* animasyon tamponunda "bos" piksel */
#define T_OPEN         22            /* animasyon sureleri (tik = 10 ms) */
#define T_MIN          30
#define T_RESTORE      26
#define T_CLOSE        16
#define T_FADE         28
#define T_NOTE_IN      24
#define T_NOTE_STAY    480
#define T_NOTE_OUT     30
#define NOTE_W         330
#define NOTE_H         72
#define MAX_NOTES      3
#define WIDGET_X       20
#define WIDGET_W       184

enum { ST_SPLASH, ST_LOGIN, ST_DESKTOP, ST_POWER };
enum { RZ_RIGHT = 1, RZ_BOTTOM = 2, RZ_LEFT = 4, RZ_TOP = 8 };
enum { AN_NONE, AN_OPEN, AN_MIN, AN_RESTORE };

struct window {
    bool     used, minimized, resizable, zoomed;
    bool     popup, alpha;          /* WIN_POPUP: cercevesiz acilir pencere; WIN_ALPHA: saydam */
    int      id, pid;
    int      nx, ny;                /* uygulamaya son bildirilen konum (EV_MOVED) */
    int      x, y, w, h;            /* icerik alaninin ekrandaki yeri */
    int      sx, sy, sw, sh;        /* buyutmeden onceki konum */
    char     title[96];
    char     app[32];
    uint32_t *buf;                  /* sunucudaki esleme (paylasilan bellek) */
    int      shm, pitch, alloc_h;   /* tampon: pitch x alloc_h piksel */
    int      port;                  /* uygulamanin yanit kapisi */
    int      anim;                  /* AN_* */
    uint64_t anim_t0;
    rect_t   anim_last;             /* son cizilen animasyon dikdortgeni */
};

/* kapanan pencerenin son goruntusu (kuculup solarak kaybolur) */
struct ghost { bool used; uint32_t *buf; size_t pages; rect_t r, last; uint64_t t0; };

struct note {
    bool used, closing;
    char title[64], body[128];
    int icon;
    uint64_t t0, t_close;
};

struct raw { uint8_t type, abs; int16_t dx, dy, dz; uint8_t buttons; uint32_t key, ch, mods; };
enum { RAW_MOUSE = 1, RAW_KEY };

/* ------------------------------------------------------------ uygulamalar */
/* Yerlesik uygulamalarimiz + kurulu Linux uygulamalari (/usr/share/applications altindaki .desktop dosyalari:
 * apt ile kurulanlar, Brave, VSCodium...). Harici uygulamalarin simgesi PNG/SVG'den yuklenir. */
struct app {
    const char *label, *proc, *path;
    int icon;
    const char *match;              /* X11 penceresi basliginda gecen ad (or. "Brave") */
    char **argv;                    /* harici: Exec satiri (%U gibi alan kodlari atilmis) */
    uint32_t *img;                  /* harici: simge (ARGB) */
    int iw, ih;
    char id[48];                    /* harici: masaustu dosyasi adi (uzantisiz) */
};
#define APP_MAX 128
#define APP(l, p, i) {.label = l, .proc = p, .path = LUM_BIN p, .icon = i}
static struct app apps[APP_MAX] = {
    APP(N_("Dosyalar"), "dosyalar", ICON_FILES),
    APP(N_("Terminal"), "terminal", ICON_TERMINAL),
    APP(N_("Not Defteri"), "notdefteri", ICON_NOTES),
    APP(N_("Resimler"), "resimler", ICON_PHOTOS),
    APP(N_("Videolar"), "videolar", ICON_VIDEO),
    APP(N_("Hesap Makinesi"), "hesap", ICON_CALC),
    APP(N_("Sistem İzleyici"), "izleyici", ICON_MONITOR),
    APP(N_("Sistem Ayarları"), "ayarlar", ICON_SETTINGS),
    APP(N_("Hakkında"), "hakkinda", ICON_ABOUT),
    APP(N_("LumanovOS Kurulum"), "kurulum", ICON_DISK),
#ifndef LUM_LINUX
    {.label = N_("Firefox"), .proc = "firefox", .path = LUM_BIN "firefox", .icon = ICON_FIREFOX, .match = "Firefox"},
#endif
};
enum { APP_FILES, APP_TERMINAL, APP_NOTES, APP_PHOTOS, APP_VIDEO, APP_CALC, APP_MONITOR, APP_SETTINGS, APP_ABOUT, APP_INSTALL,
       APP_BUILTIN };
static int app_n = APP_BUILTIN
#ifndef LUM_LINUX
    + 1
#endif
    ;
#define APP_N app_n
#define DOCK_APPS 10                /* cekmece + 9 uygulama + ayirici + cop kutusu */
#define DOCK_DRAWER (-1)
/* dock yuvalari: apps[] indeksi; DOCK_DRAWER = uygulama cekmecesi (tum uygulamalar).
 * 2 ve 3: tarayici ve kod duzenleyici (Brave, VSCodium; kurulu degilse yerlesikler) */
static int dock_apps[DOCK_APPS] = {DOCK_DRAWER, APP_FILES, APP_CALC, APP_CALC, APP_TERMINAL, APP_NOTES,
                                   APP_PHOTOS, APP_VIDEO, APP_MONITOR, APP_SETTINGS};
#define DOCK_N (DOCK_APPS + 1)
#define DOCK_TRASH DOCK_APPS

static const struct { const char *label, *path; int icon; } desk_icons[] = {
    {N_("LumanovHD"), "/", ICON_DISK},
    {"lumanov", "/home/lumanov", ICON_FILES},
};
#define DESK_N 2

/* ------------------------------------------------------------ menuler */
enum {
    A_NONE, A_ABOUT, A_SETTINGS, A_MONITOR, A_LOCK, A_RESTART, A_SHUTDOWN, A_NEW_WINDOW,
    A_CLOSE, A_MINIMIZE, A_ZOOM, A_NEXT, A_FOCUS, A_HELP, A_TERMINAL, A_FILES, A_WALLPAPER, A_SEARCH,
    A_WIDGETS, A_LOGOUT, A_DRAWER,
};
enum { M_NONE = -1, M_LOGO, M_APP, M_FILE, M_WINDOW, M_HELP, M_CONTEXT };
#define MB_N 5

struct mitem { char label[56]; int action, arg; bool sep, disabled; };
static struct { int which, x, y, w, h, n, hover; struct mitem items[24]; } menu = {.which = M_NONE};
static rect_t mb_rect[MB_N];

/* ------------------------------------------------------------ durum */
static struct window wins[MAX_WIN];
static int zorder[MAX_WIN], nz;
static int focused = -1;
static int next_id = 1;
static bool available, active;
static int state = ST_SPLASH;
static uint8_t *fbmem;
static struct lum_fbinfo fbi;
static canvas_t scr;
static uint32_t *backbuf, *wallpaper;
static int W, H;
static int cur_x, cur_y, cur_buttons;
static bool cursor_resize;
static rect_t dirty;
static bool has_dirty;
static int drag = -1, drag_dx, drag_dy;
static int rs_win = -1, rs_mode, rs_x0, rs_y0, rs_w0, rs_h0, rs_wx0, rs_wy0;
static int mouse_target = -1;
static uint32_t mouse_mods;             /* fare olayindaki Shift/Ctrl/Alt (Linux tabani) */
static int dock_hover = -1;
static uint32_t desk_sel;               /* secili masaustu simgeleri (bit maskesi) */
static int desk_hover = -1;
static bool band_on;                    /* masaustunde secim dikdortgeni */
static int band_x0, band_y0;
static rect_t band;
static int lights_hover = -1;           /* trafik isiklari uzerindeki pencere */
static uint64_t last_minute, last_click;
static int last_cx, last_cy;
static uint8_t font[4096];
static struct raw rawq[RAWQ];
static volatile uint32_t rq_head, rq_tail;
/* Ayarlar (/etc/ayarlar.conf). Ayarlar uygulamasi dosyayi yazip WMCTL_RELOAD gonderir. */
static struct {
    int  wallpaper, dark, accent, night, night_warm, anim, widgets, dock_size, dock_mag, menu_cpu;
    int  secs, h24, show_date, tz_min, mouse_speed, natural, lefty, dbl_ms, kbd_us, rep_delay, rep_rate;
    int  notif, dnd, notif_sound, volume, mute, alert, startup_sound, lock_min;
    char password[32], user[32], host[32], dil[16];
    char wp_image[160];             /* duvarkagidi_resim=: resim dosyasi (bos = cizilen desen) */
} cfg;
#define wallpaper_style cfg.wallpaper
#define widgets_on cfg.widgets

/* tema renkleri */
static struct {
    uint32_t bar, bar_text, bar_inner, menu_bg, menu_border, menu_text, menu_dim, menu_sep, menu_key;
    uint32_t title_top, title_bot, title_inact, border, border_inact, title_text, title_text_inact;
    uint32_t light_off, light_off_edge, dock_a, dock_b, dot, note_bg, note_border, note_text, note_body;
    int bar_alpha, dock_alpha;
} th;
static uint32_t accent = RGB(0, 122, 255);
static const uint32_t accents[8] = {RGB(0, 122, 255), RGB(175, 82, 222), RGB(255, 45, 85), RGB(255, 59, 48),
                                    RGB(255, 149, 0), RGB(255, 204, 0), RGB(40, 205, 65), RGB(142, 142, 147)};
static int mouse_fx, mouse_fy;                  /* imlec hizi icin kesirli kalan */
static uint64_t last_input;
static char login_pw[32], login_msg[48];
static int power_action = -1;       /* 0 kapat, 1 yeniden baslat */
static struct { bool open; char q[48]; int sel; int res[APP_MAX], n; } spot;

/* animasyon / canlilik */
static uint32_t *animbuf, *fadebuf;
static canvas_t animc;
static bool no_shadow;
static struct ghost ghosts[4];
static struct note notes[MAX_NOTES];
static uint64_t fade_t0;
static bool fading;
static int dock_mag;                    /* 0..256: dock buyutecinin gucu */
static int dock_sizes[DOCK_N], dock_xs[DOCK_N];
static uint64_t bounce_t0[DOCK_APPS];   /* acilan uygulamanin simgesi ziplar */
static uint64_t last_sec, last_idle, last_total, cached_mem_tot, cached_mem_free;
static int cpu_hist[32], cpu_now, cpu_n;
static bool welcomed, login_need_pw;
static char clip_buf[WS_CLIP_MAX];
static int clip_len;
static uint32_t *blurbuf;               /* bulanik duvar kagidi (giris ekrani, cekmece) */
static bool blur_ok;
static int ease(uint64_t t, int dur);

bool wm_available(void) { return available; }
bool wm_active(void) { return active; }
const uint8_t *wm_font(void) { return font; }

/* ------------------------------------------------------------ yardimcilar */
static bool pid_alive_q(int pid) {
    if (pid <= 0) return false;
    struct lum_procinfo p[128];
    int n = ps(p, 128);
    for (int i = 0; i < n; i++) if (p[i].pid == pid && p[i].state != PS_ZOMBIE) return true;
    return false;
}

static void add_dirty(rect_t r) {
    r = rect_intersect(r, rect_make(0, 0, W, H));
    if (rect_empty(r)) return;
    dirty = has_dirty ? rect_union(dirty, r) : r;
    has_dirty = true;
}

static void dirty_all(void) { add_dirty(rect_make(0, 0, W, H)); }

static rect_t frame_rect(struct window *w) {
    if (w->popup) return rect_make(w->x, w->y, w->w, w->h);
    return rect_make(w->x - 1, w->y - TITLE_H, w->w + 2, w->h + TITLE_H + 1);
}

static rect_t frame_dirty(struct window *w) {
    rect_t f = frame_rect(w);
    if (w->popup) return f;
    return rect_make(f.x - SHADOW, f.y - SHADOW, f.w + 2 * SHADOW, f.h + 2 * SHADOW + 6);
}

static rect_t menubar_rect(void) { return rect_make(0, 0, W, MENU_H); }
static rect_t cursor_rect(void)  { return rect_make(cur_x - 8, cur_y - 8, 24, 28); }

/* buyutulmemis dock (yerlesimin temeli) */
static rect_t dock_base(void) {
    int w = DOCK_N * (DOCK_ICON + DOCK_PAD) + DOCK_PAD + DOCK_SEP, h = DOCK_ICON + 2 * DOCK_PAD;
    return rect_make((W - w) / 2, H - h - 6, w, h);
}

static int dock_base_center(int i) {
    rect_t d = dock_base();
    return d.x + DOCK_PAD + i * (DOCK_ICON + DOCK_PAD) + (i >= DOCK_APPS ? DOCK_SEP : 0) + DOCK_ICON / 2;
}

/* Buyutec (macOS "magnification"): imlece yakin simgeler buyur, komsulari
 * kenara itilir. Boyutlar imlecin TEMEL simge merkezlerine uzakligindan. */
static void dock_layout(void) {
    rect_t d = dock_base();
    int total = DOCK_PAD + DOCK_SEP;
    for (int i = 0; i < DOCK_N; i++) {
        int dist = cur_x - dock_base_center(i);
        if (dist < 0) dist = -dist;
        int f = dist < 140 ? (140 * 140 - dist * dist) * 256 / (140 * 140) : 0;   /* 0..256 */
        dock_sizes[i] = DOCK_ICON + 28 * f / 256 * dock_mag / 256;
        total += dock_sizes[i] + DOCK_PAD;
    }
    int x = (W - total) / 2 + DOCK_PAD;
    (void)d;
    for (int i = 0; i < DOCK_N; i++) {
        if (i == DOCK_APPS) x += DOCK_SEP;
        dock_xs[i] = x;
        x += dock_sizes[i] + DOCK_PAD;
    }
}

static rect_t dock_rect(void) {
    rect_t d = dock_base();
    int l = dock_xs[0] - DOCK_PAD, r = dock_xs[DOCK_N - 1] + dock_sizes[DOCK_N - 1] + DOCK_PAD;
    return rect_make(l, d.y, r - l, d.h);
}

static rect_t dock_area(void) {
    rect_t d = dock_base();
    return rect_make(d.x - 150, d.y - 84, d.w + 300, d.h + 90);
}

static rect_t dock_item(int i) {
    rect_t d = dock_base();
    int s = dock_sizes[i];
    return rect_make(dock_xs[i], d.y + DOCK_PAD + DOCK_ICON - s, s, s);
}

static int dock_hit(int x, int y) {
    dock_layout();
    rect_t d = dock_base();
    for (int i = 0; i < DOCK_N; i++) {
        rect_t r = dock_item(i);
        if (x >= r.x - DOCK_PAD / 2 && x < r.x + r.w + DOCK_PAD / 2 && y >= r.y && y < d.y + d.h) return i;
    }
    return -1;
}

static bool in_dock_band(int x, int y) {
    rect_t d = dock_base();
    return y >= d.y - 4 && x >= d.x - 30 && x < d.x + d.w + 30;
}

/* Masaustu widget'lari (sol sutun) */
static rect_t widget_rect(int i) {
    static const int hs[3] = {184, 176, 112};
    int y = MENU_H + 16;
    for (int k = 0; k < i; k++) y += hs[k] + 14;
    return rect_make(WIDGET_X, y, WIDGET_W, hs[i]);
}

static void widget_dirty(int i) {                   /* golgesiyle birlikte */
    rect_t r = widget_rect(i);
    add_dirty(rect_make(r.x, r.y, r.w + 4, r.h + 6));
}

static rect_t desk_icon_rect(int i) { return rect_make(W - 104, MENU_H + 18 + i * 96, 88, 88); }

static int desk_hit(int x, int y) {
    for (int i = 0; i < DESK_N; i++) if (rect_contains(desk_icon_rect(i), x, y)) return i;
    return -1;
}

static struct window *find_win(int id, int pid) {
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used && wins[i].id == id && wins[i].pid == pid) return &wins[i];
    return 0;
}

static void send_msg(int port, const void *data, int len) {
    struct lum_msg m;
    m.len = len;
    m.reply = srv_port;
    memcpy(m.data, data, (size_t)len);
    port_send(port, &m);
}

static bool win_matches_app(const struct window *w, int ai) {
    if (!strcmp(w->app, apps[ai].proc) && strcmp(w->app, "xsunucu")) return true;
    /* X11 uygulamalari xsunucu uzerinden gorunur: basliktan taninir ("Yeni Sekme - Brave") */
    if (apps[ai].match && apps[ai].match[0] && !strcmp(w->app, "xsunucu") && strstr(w->title, apps[ai].match))
        return true;
    return false;
}

static const char *app_label(struct window *w) {
    for (int i = 0; i < APP_N; i++) if (win_matches_app(w, i)) return _(apps[i].label);
    return w->title;
}

static bool double_click(void) {
    uint64_t now = ticks();
    int dx = cur_x - last_cx, dy = cur_y - last_cy;
    bool dbl = now - last_click < (uint64_t)HZ * (uint64_t)cfg.dbl_ms / 1000 && dx * dx + dy * dy < 36;
    last_click = dbl ? 0 : now;
    last_cx = cur_x;
    last_cy = cur_y;
    return dbl;
}

static void push_event(int wi, struct gui_event *e) {
    struct window *w = &wins[wi];
    e->win = (uint32_t)w->id;
    struct ws_event m = {WS_EVENT, w->id, *e};
    send_msg(w->port, &m, sizeof m);
}

/* odak degisimini pencerelere bildir (EV_FOCUS) */
static int focus_notified = -1, focus_notified_id = -1;
static void move_notify(void) {
    for (int i = 0; i < MAX_WIN; i++) {
        struct window *w = &wins[i];
        if (!w->used || w->popup || w->anim || (w->x == w->nx && w->y == w->ny)) continue;
        w->nx = w->x; w->ny = w->y;
        struct gui_event e = {.type = EV_MOVED, .x = w->x, .y = w->y};
        push_event(i, &e);
    }
}

static void focus_notify(void) {
    int cur = focused;
    int cid = cur >= 0 ? wins[cur].id : -1;
    if (cur == focus_notified && cid == focus_notified_id) return;
    if (focus_notified >= 0 && wins[focus_notified].used && wins[focus_notified].id == focus_notified_id) {
        struct gui_event e = {.type = EV_FOCUS, .x = 0};
        push_event(focus_notified, &e);
    }
    if (cur >= 0 && wins[cur].used) {
        struct gui_event e = {.type = EV_FOCUS, .x = 1};
        push_event(cur, &e);
    }
    focus_notified = cur;
    focus_notified_id = cid;
}

/* pencere tamponu: genislik 64'e yuvarlanir (kucuk boyutlandirmalarda yeniden
 * ayirmaya gerek kalmasin) */
static bool alloc_buffer(struct window *w, int nw, int nh, int *shm, uint32_t **buf, int *pitch, int *ah) {
    int p = (nw + 63) & ~63, hh = (nh + 63) & ~63;
    long id = shm_create((uint64_t)p * hh * 4);
    if (id < 0) return false;
    uint32_t *b = shm_map(id);
    if (!b) { shm_free(id); return false; }
    for (long i = 0; i < (long)p * hh; i++) b[i] = RGB(255, 255, 255);
    shm_grant(id, w->pid);                      /* tamponu sadece pencerenin sahibi esleyebilir */
    *shm = (int)id; *buf = b; *pitch = p; *ah = hh;
    return true;
}

static void send_resize(int wi) {
    struct window *w = &wins[wi];
    if (w->w > w->pitch || w->h > w->alloc_h) {         /* daha buyuk tampon gerek */
        int shm, pitch, ah;
        uint32_t *buf;
        if (!alloc_buffer(w, w->w, w->h, &shm, &buf, &pitch, &ah)) return;
        int cw = w->pitch < pitch ? w->pitch : pitch;
        for (int y = 0; y < w->alloc_h && y < ah; y++) memcpy(buf + (size_t)y * pitch, w->buf + (size_t)y * w->pitch, (size_t)cw * 4);
        shm_unmap(w->buf);
        shm_free(w->shm);
        w->shm = shm; w->buf = buf; w->pitch = pitch; w->alloc_h = ah;
    }
    struct ws_resized m = {WS_RESIZED, w->id, w->shm, w->w, w->h, w->pitch};
    send_msg(w->port, &m, sizeof m);
}

static void z_remove(int wi) {
    int k = 0;
    for (int i = 0; i < nz; i++) if (zorder[i] != wi) zorder[k++] = zorder[i];
    nz = k;
}

static void focus_top(void) {
    if (focused >= 0) add_dirty(frame_rect(&wins[focused]));
    focused = -1;
    for (int k = nz - 1; k >= 0; k--)
        if (!wins[zorder[k]].minimized && !wins[zorder[k]].popup) { focused = zorder[k]; break; }
    if (focused >= 0) add_dirty(frame_rect(&wins[focused]));
    add_dirty(menubar_rect());
}

static void raise_win(int wi) {
    if (wins[wi].popup) {                           /* acilir: en uste, odak degismez */
        z_remove(wi);
        zorder[nz++] = wi;
        add_dirty(frame_rect(&wins[wi]));
        return;
    }
    if (focused >= 0 && focused != wi) add_dirty(frame_rect(&wins[focused]));
    z_remove(wi);
    zorder[nz++] = wi;
    {                                               /* acilir pencereler ustte kalir (sira korunur) */
        int tmp[MAX_WIN], k2 = 0;
        for (int k = 0; k < nz; k++) if (!wins[zorder[k]].popup) tmp[k2++] = zorder[k];
        for (int k = 0; k < nz; k++) if (wins[zorder[k]].popup) tmp[k2++] = zorder[k];
        memcpy(zorder, tmp, sizeof(int) * (size_t)nz);
    }
    focused = wi;
    if (wins[wi].minimized) {
        wins[wi].minimized = false;
        wins[wi].anim = cfg.anim ? AN_RESTORE : AN_NONE;    /* dock'tan geri buyuyerek gelir */
        wins[wi].anim_t0 = ticks();
        wins[wi].anim_last = rect_make(0, 0, 0, 0);
        add_dirty(dock_area());
    }
    add_dirty(frame_dirty(&wins[wi]));
    add_dirty(menubar_rect());
}

static void minimize_win(int wi) {
    if (wins[wi].minimized) return;
    wins[wi].minimized = true;
    wins[wi].anim = cfg.anim ? AN_MIN : AN_NONE;            /* dock'a dogru kuculur */
    wins[wi].anim_t0 = ticks();
    wins[wi].anim_last = rect_make(0, 0, 0, 0);
    add_dirty(frame_dirty(&wins[wi]));
    if (focused == wi) focus_top();
}

static void zoom_win(int wi) {
    struct window *w = &wins[wi];
    if (!w->resizable) return;
    add_dirty(frame_dirty(w));
    if (!w->zoomed) {
        w->sx = w->x; w->sy = w->y; w->sw = w->w; w->sh = w->h;
        w->x = 1;
        w->y = MENU_H + TITLE_H + 1;
        w->w = W - 2;
        w->h = H - w->y - DOCK_TOTAL;
        w->zoomed = true;
    } else {
        w->x = w->sx; w->y = w->sy; w->w = w->sw; w->h = w->sh;
        w->zoomed = false;
    }
    add_dirty(frame_dirty(w));
    send_resize(wi);
}

static void close_request(int wi) {
    struct gui_event e = {.type = EV_CLOSE};
    push_event(wi, &e);
}

static bool app_running(int ai) {
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used && win_matches_app(&wins[i], ai)) return true;
    return false;
}

/* oturumda baslatilan surecler (root oturumunda cikista yalnizca bunlar kapatilir) */
static int sess_pids[64], nsess;
static void sess_add(int pid) {
    if (pid <= 0) return;
    for (int i = 0; i < nsess; i++) if (!pid_alive_q(sess_pids[i])) { sess_pids[i] = pid; return; }
    if (nsess < 64) sess_pids[nsess++] = pid;
}

/* X11 sunucusu (Linux grafik uygulamalari icin): oturumla birlikte, arka planda */
static int x11_pid = -1;
static void start_x11(void) {
    struct lum_stat st;
    if (stat(LUM_BIN "xsunucu", &st) < 0) return;
    if (x11_pid > 0) {
        struct lum_procinfo p[64];
        int n = ps(p, 64);
        for (int i = 0; i < n; i++) if (p[i].pid == x11_pid) return;
    }
    char *argv[] = {"xsunucu", 0};
    x11_pid = spawn(LUM_BIN "xsunucu", argv, SPAWN_DETACH | SPAWN_AS_UID | session.uid << 16);
    sess_add(x11_pid);
#ifdef LUM_LINUX
    /* oturum D-Bus'i (Brave, VSCodium, GTK uygulamalari): /run/user/<uid>/bus */
    if (stat("/usr/bin/dbus-daemon", &st) == 0) {
        char addr[64];
        snprintf(addr, sizeof addr, "--address=unix:path=/run/user/%d/bus", session.uid);
        char *dargv[] = {"dbus-daemon", "--session", addr, "--nofork", "--nopidfile", "--syslog-only", 0};
        sess_add(spawn("/usr/bin/dbus-daemon", dargv, SPAWN_DETACH | SPAWN_AS_UID | session.uid << 16));
    }
#endif
}

static void spawn_argv(const char *path, char *const *argv, const char *proc) {
    if (!in_session) return;
    chdir(session.home);                        /* uygulama kullanicinin ev dizininde baslar */
    /* canli modda kurulum sihirbazi disklere yazabilmek icin yonetici (root) olarak calisir */
    bool as_root = live_mode && !strcmp(proc, "kurulum");
    int pid = spawn(path, argv, SPAWN_DETACH | (as_root ? 0 : SPAWN_AS_UID | session.uid << 16));
    if (pid < 0) { printf("[ws] %s baslatilamadi: %d\n", path, pid); return; }
    sess_add(pid);
    for (int i = 0; i < DOCK_APPS; i++)         /* dock simgesi pencere acilana dek ziplar */
        if (dock_apps[i] >= 0 && !strcmp(apps[dock_apps[i]].proc, proc)) { bounce_t0[i] = ticks() | 1; add_dirty(dock_area()); }
}

static void spawn_app(const char *path, const char *proc, const char *arg) {
    char *argv[] = {(char *)proc, (char *)arg, 0};
    spawn_argv(path, argv, proc);
}

/* Uygulama aciksa one getir, degilse baslat */
static void launch(int ai) {
    for (int k = nz - 1; k >= 0; k--) {
        struct window *w = &wins[zorder[k]];
        if (!w->popup && win_matches_app(w, ai)) { raise_win(zorder[k]); return; }
    }
    if (apps[ai].argv) spawn_argv(apps[ai].path, apps[ai].argv, apps[ai].proc);
    else spawn_app(apps[ai].path, apps[ai].proc, 0);
}

/* ------------------------------------------------------------ kurulu Linux uygulamalari (.desktop) */
static int app_builtin_n;
static void lower_ascii(const char *s, char *o, size_t n);
static int app_find(const char *id) {
    for (int i = 0; i < app_n; i++)
        if ((apps[i].id[0] && !strcmp(apps[i].id, id)) || (!apps[i].id[0] && !strcmp(apps[i].proc, id))) return i;
    return -1;
}

static void dock_setup(void) {
    static const char *const browsers[] = {"brave-browser", "com.brave.Browser", "firefox-esr", "firefox", "chromium", 0};
    static const char *const editors[] = {"com.visualstudio.CodeOSS", "codium", "com.vscodium.codium", "com.microsoft.VSCode", "code", "org.gnome.TextEditor", 0};
    int b = -1, e = -1;
    for (int i = 0; b < 0 && browsers[i]; i++) b = app_find(browsers[i]);
    for (int i = 0; e < 0 && editors[i]; i++) e = app_find(editors[i]);
    dock_apps[2] = b >= 0 ? b : APP_CALC;
    dock_apps[3] = e >= 0 ? e : b >= 0 ? APP_CALC : APP_ABOUT;
}

#ifdef LUM_LINUX
static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* simge onbellegi: ad -> resim (cekmece her acilista yeniden taranir, resimler yeniden cozulmez) */
static struct { char name[96]; uint32_t *px; int dim; } icache[APP_MAX];
static int icache_n;

static uint32_t *icon_load(const char *name, int *dim) {
    for (int i = 0; i < icache_n; i++)
        if (!strcmp(icache[i].name, name)) { *dim = icache[i].dim; return icache[i].px; }
    static const char *const fmt[] = {
        "/usr/share/icons/hicolor/256x256/apps/%s.png", "/usr/share/icons/hicolor/128x128/apps/%s.png",
        "/usr/share/icons/hicolor/512x512/apps/%s.png", "/usr/share/icons/hicolor/96x96/apps/%s.png",
        "/usr/share/icons/hicolor/64x64/apps/%s.png", "/usr/share/icons/hicolor/48x48/apps/%s.png",
        "/usr/share/pixmaps/%s.png", "/usr/share/icons/hicolor/scalable/apps/%s.svg", "/usr/share/pixmaps/%s.svg",
        "/usr/share/icons/Adwaita/256x256/apps/%s.png", 0};
    struct image_info inf;
    uint32_t *px = 0;
    codec_set_keep_alpha(true);
    if (name[0] == '/') px = codec_load_image(name, &inf, 0);
    for (int i = 0; !px && name[0] != '/' && fmt[i]; i++) {
        char p[256];
        snprintf(p, sizeof p, fmt[i], name);
        px = codec_load_image(p, &inf, 0);
    }
    codec_set_keep_alpha(false);
    if (!px || inf.width <= 0 || inf.height <= 0) return 0;
    int w = inf.width, h = inf.height, m = w > h ? w : h;
    if (w != h) {                                   /* kare yap: ortala, kenarlar saydam */
        uint32_t *q = calloc((size_t)m * m, 4);
        if (!q) { free(px); return 0; }
        for (int y = 0; y < h; y++) memcpy(q + (size_t)(y + (m - h) / 2) * m + (m - w) / 2, px + (size_t)y * w, (size_t)w * 4);
        free(px);
        px = q;
    }
    if (icache_n < APP_MAX) {
        snprintf(icache[icache_n].name, sizeof icache[icache_n].name, "%s", name);
        icache[icache_n].px = px;
        icache[icache_n].dim = m;
        icache_n++;
    }
    *dim = m;
    return px;
}

static bool exec_find(const char *prog, char *out, size_t n) {
    struct lum_stat st;
    if (prog[0] == '/') { snprintf(out, n, "%s", prog); return stat(out, &st) == 0; }
    static const char *const dirs[] = {"/usr/local/bin", "/usr/bin", "/bin", "/usr/games", "/usr/local/games", 0};
    for (int i = 0; dirs[i]; i++) {
        snprintf(out, n, "%s/%s", dirs[i], prog);
        if (stat(out, &st) == 0) return true;
    }
    return false;
}

/* Exec satiri -> argv (tirnaklar; %f %U gibi alan kodlari atilir) */
static char **exec_argv(const char *line) {
    char *tok[16];
    int nt = 0;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", line);
    for (char *p = buf; *p && nt < 15;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *start = p, *d = p;
        bool q = false;
        while (*p && (q || (*p != ' ' && *p != '\t'))) {
            if (*p == '"') { q = !q; p++; continue; }
            if (*p == '\\' && p[1]) p++;
            *d++ = *p++;
        }
        if (*p) p++;
        *d = 0;
        if (start[0] == '%' && start[1]) continue;
        tok[nt++] = start;
    }
    if (!nt) return 0;
    char **argv = calloc((size_t)nt + 1, sizeof(char *));
    if (!argv) return 0;
    for (int i = 0; i < nt; i++) argv[i] = xstrdup(tok[i]);
    return argv;
}

static void app_free(struct app *a) {
    free((void *)a->label);
    free((void *)a->path);
    free((void *)a->match);
    if (a->argv) { for (char **p = a->argv; *p; p++) free(*p); free(a->argv); }
    memset(a, 0, sizeof *a);
}

/* tek bir .desktop dosyasi ([Desktop Entry] grubu) */
static void desktop_load(const char *dir, const char *file) {
    if (app_n >= APP_MAX) return;
    char path[256];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    static char buf[16384];
    long n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    char name[96] = "", lname[96] = "", exec[512] = "", icon[96] = "", type[32] = "", only[96] = "", tryexec[128] = "";
    bool nodisplay = false, terminal = false, in_entry = false;
    char lkey[16];
    snprintf(lkey, sizeof lkey, "Name[%s]=", dil_kodu());
    for (char *l = buf; l && *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (l[0] == '[') in_entry = !strncmp(l, "[Desktop Entry]", 15);
        else if (in_entry) {
#define KV(k, dst) if (!strncmp(l, k, sizeof k - 1)) snprintf(dst, sizeof dst, "%s", l + sizeof k - 1)
            KV("Name=", name);
            else if (!strncmp(l, lkey, strlen(lkey))) snprintf(lname, sizeof lname, "%s", l + strlen(lkey));
            else KV("Exec=", exec);
            else KV("Icon=", icon);
            else KV("Type=", type);
            else KV("OnlyShowIn=", only);
            else KV("TryExec=", tryexec);
            else if (!strncmp(l, "NoDisplay=true", 14) || !strncmp(l, "Hidden=true", 11)) nodisplay = true;
            else if (!strncmp(l, "Terminal=true", 13)) terminal = true;
#undef KV
        }
        l = e ? e + 1 : 0;
    }
    if (nodisplay || terminal || strcmp(type, "Application") || !name[0] || !exec[0]) return;
    if (only[0] && !strstr(only, "LumanovOS")) return;
    char full[256];
    if (tryexec[0] && !exec_find(tryexec, full, sizeof full)) return;
    char **argv = exec_argv(exec);
    if (!argv) return;
    if (!exec_find(argv[0], full, sizeof full)) { for (char **p = argv; *p; p++) free(*p); free(argv); return; }
    for (int i = app_builtin_n; i < app_n; i++)                 /* ayni programi baslatan ikinci dosya */
        if (!strcmp(apps[i].path, full)) { for (char **p = argv; *p; p++) free(*p); free(argv); return; }
    struct app *a = &apps[app_n];
    memset(a, 0, sizeof *a);
    snprintf(a->id, sizeof a->id, "%.*s", (int)(strlen(file) - 8), file);
    a->label = xstrdup(lname[0] ? lname : name);
    a->path = xstrdup(full);
    a->proc = a->id;
    a->argv = argv;
    a->icon = ICON_BROWSER;
    /* X11 penceresi eslesmesi: tam ad ya da ilk kelime ("Brave Web Browser" -> "Brave") */
    char m[64];
    snprintf(m, sizeof m, "%s", name);
    char *sp = strchr(m, ' ');
    if (sp && sp - m >= 4) *sp = 0;
    a->match = xstrdup(m);
    if (icon[0]) a->img = icon_load(icon, &a->iw);
    a->ih = a->iw;
    app_n++;
}

static int app_cmp(const struct app *a, const struct app *b) {
    char x[64], y[64];
    lower_ascii(a->label, x, sizeof x);
    lower_ascii(b->label, y, sizeof y);
    return strcmp(x, y);
}

static void apps_scan(void) {
    if (!app_builtin_n) app_builtin_n = app_n;
    for (int i = app_builtin_n; i < app_n; i++) app_free(&apps[i]);
    app_n = app_builtin_n;
    static const char *const dirs[] = {"/usr/share/applications", "/usr/local/share/applications", 0};
    for (int d = 0; dirs[d]; d++) {
        struct lum_dirent e;
        for (int i = 0; readdir(dirs[d], i, &e) > 0; i++) {
            size_t l = strlen(e.name);
            if (l > 8 && !strcmp(e.name + l - 8, ".desktop")) desktop_load(dirs[d], e.name);
        }
    }
    for (int i = app_builtin_n + 1; i < app_n; i++)       /* ada gore sirala */
        for (int j = i; j > app_builtin_n && app_cmp(&apps[j - 1], &apps[j]) > 0; j--) {
            struct app t = apps[j]; apps[j] = apps[j - 1]; apps[j - 1] = t;
        }
    for (int i = app_builtin_n; i < app_n; i++) apps[i].proc = apps[i].id;
    dock_setup();
}
#else
static void apps_scan(void) { dock_setup(); }
#endif

static void next_window(void) {
    if (nz < 2) { if (nz == 1) raise_win(zorder[0]); return; }
    raise_win(zorder[0]);
}

/* ------------------------------------------------------------ ayarlar */
static void theme_apply(void) {
    bool d = cfg.dark;
    accent = accents[cfg.accent & 7];
    th.bar = d ? RGB(36, 36, 40) : RGB(246, 246, 248);       th.bar_alpha = d ? 210 : 215;
    th.bar_text = d ? RGB(236, 236, 240) : RGB(25, 25, 25);  th.bar_inner = d ? RGB(40, 40, 44) : RGB(240, 240, 242);
    th.menu_bg = d ? RGB(44, 44, 48) : RGB(246, 246, 248);   th.menu_border = d ? RGB(76, 76, 82) : RGB(200, 200, 205);
    th.menu_text = d ? RGB(236, 236, 240) : RGB(25, 25, 25); th.menu_dim = d ? RGB(110, 110, 118) : RGB(170, 170, 175);
    th.menu_sep = d ? RGB(70, 70, 76) : RGB(210, 210, 214);  th.menu_key = d ? RGB(150, 150, 158) : RGB(140, 140, 145);
    th.title_top = d ? RGB(62, 62, 66) : RGB(238, 238, 238); th.title_bot = d ? RGB(48, 48, 52) : RGB(214, 214, 214);
    th.title_inact = d ? RGB(44, 44, 48) : RGB(244, 244, 244);
    th.border = d ? RGB(20, 20, 22) : RGB(150, 150, 150);    th.border_inact = d ? RGB(30, 30, 32) : RGB(185, 185, 185);
    th.title_text = d ? RGB(230, 230, 235) : RGB(40, 40, 40); th.title_text_inact = d ? RGB(120, 120, 126) : RGB(150, 150, 150);
    th.light_off = d ? RGB(80, 80, 86) : RGB(212, 212, 212); th.light_off_edge = d ? RGB(64, 64, 70) : RGB(196, 196, 196);
    th.dock_a = d ? RGB(90, 90, 100) : RGB(255, 255, 255);   th.dock_b = d ? RGB(28, 28, 34) : RGB(240, 240, 250);
    th.dock_alpha = d ? 150 : 110;                           th.dot = d ? RGB(230, 230, 235) : RGB(30, 30, 30);
    th.note_bg = d ? RGB(46, 46, 50) : RGB(246, 246, 248);   th.note_border = d ? RGB(80, 80, 86) : RGB(190, 190, 198);
    th.note_text = d ? RGB(240, 240, 244) : RGB(25, 25, 25); th.note_body = d ? RGB(190, 190, 198) : RGB(70, 70, 76);
}

static int cfg_int(const char *v) {
    int x = 0, sg = 1;
    if (*v == '-') { sg = -1; v++; }
    while (*v >= '0' && *v <= '9') x = x * 10 + (*v++ - '0');
    return x * sg;
}

static char *getenv_lum(const char *k) {
    size_t kl = strlen(k);
    for (char **e = lx_environ(); e && *e; e++) if (!strncmp(*e, k, kl) && (*e)[kl] == '=') return *e + kl + 1;
    return 0;
}

static void load_settings(void) {
    /* varsayilanlar */
    memset(&cfg, 0, sizeof cfg);
    cfg.night_warm = 50; cfg.anim = 1; cfg.widgets = 1; cfg.dock_size = 48; cfg.dock_mag = 1; cfg.menu_cpu = 1;
    cfg.h24 = 1; cfg.show_date = 1; cfg.tz_min = 180; cfg.mouse_speed = 2; cfg.dbl_ms = 450;
    cfg.rep_delay = 500; cfg.rep_rate = 30; cfg.notif = 1; cfg.notif_sound = 1; cfg.volume = 70; cfg.alert = SOUND_NOTIFY;
    cfg.startup_sound = 1;
    strlcpy(cfg.user, "Lumanov", sizeof cfg.user);
    strlcpy(cfg.host, "LumanovPC", sizeof cfg.host);
    char buf[1536], path[96];
    long n = 0;
    /* sistem geneli (/etc/sistem.conf) once, sonra kullanicinin ~/.ayarlar dosyasi */
    int fd = open("/etc/sistem.conf", O_RDONLY);
    if (fd >= 0) { n = read(fd, buf, 500); close(fd); if (n < 0) n = 0; buf[n++] = '\n'; }
    snprintf(path, sizeof path, "%s/.ayarlar", in_session ? session.home : "/nonexistent");
    fd = open(path, O_RDONLY);
    if (fd >= 0) { long k = read(fd, buf + n, sizeof buf - 1 - (size_t)n); close(fd); if (k > 0) n += k; }
    buf[n] = '\0';
    static const struct { const char *k; int *v; } keys[] = {
        {"duvarkagidi", &cfg.wallpaper}, {"tema", &cfg.dark}, {"vurgu", &cfg.accent}, {"gece", &cfg.night},
        {"gece_sicaklik", &cfg.night_warm}, {"animasyon", &cfg.anim}, {"widget", &cfg.widgets},
        {"dock_boyut", &cfg.dock_size}, {"dock_buyutec", &cfg.dock_mag}, {"menu_cpu", &cfg.menu_cpu},
        {"saniye", &cfg.secs}, {"saat24", &cfg.h24}, {"tarih", &cfg.show_date}, {"saat_dilimi", &cfg.tz_min},
        {"fare_hiz", &cfg.mouse_speed}, {"dogal_kaydirma", &cfg.natural}, {"solak", &cfg.lefty},
        {"cift_tik", &cfg.dbl_ms}, {"klavye_us", &cfg.kbd_us}, {"tekrar_gecikme", &cfg.rep_delay},
        {"tekrar_hiz", &cfg.rep_rate}, {"bildirim", &cfg.notif}, {"rahatsiz_etme", &cfg.dnd},
        {"bildirim_sesi", &cfg.notif_sound}, {"ses", &cfg.volume}, {"sessiz", &cfg.mute}, {"uyari_sesi", &cfg.alert},
        {"acilis_sesi", &cfg.startup_sound}, {"kilit_dk", &cfg.lock_min},
    };
    for (char *line = buf; *line;) {
        char *end = line;
        while (*end && *end != '\n') end++;
        char saved = *end;
        *end = '\0';
        char *eq = line;
        while (*eq && *eq != '=') eq++;
        if (*eq) {
            *eq = '\0';
            const char *v = eq + 1;
            if (!strcmp(line, "kullanici") && *v) strlcpy(cfg.user, v, sizeof cfg.user);
            else if (!strcmp(line, "bilgisayar") && *v) strlcpy(cfg.host, v, sizeof cfg.host);
            else if (!strcmp(line, "duvarkagidi_resim")) strlcpy(cfg.wp_image, v, sizeof cfg.wp_image);
            else if (!strcmp(line, "dil")) strlcpy(cfg.dil, v, sizeof cfg.dil);
            else for (unsigned k = 0; k < ARRAY_SIZE(keys); k++) if (!strcmp(line, keys[k].k)) *keys[k].v = cfg_int(v);
        }
        if (!saved) break;
        line = end + 1;
    }
    /* sinirla */
    cfg.wallpaper = ((cfg.wallpaper % WALLPAPER_COUNT) + WALLPAPER_COUNT) % WALLPAPER_COUNT;
    if (cfg.dock_size < 36) cfg.dock_size = 36;
    if (cfg.dock_size > 64) cfg.dock_size = 64;
    if (cfg.mouse_speed < 0 || cfg.mouse_speed > 4) cfg.mouse_speed = 2;
    if (cfg.dbl_ms < 200 || cfg.dbl_ms > 900) cfg.dbl_ms = 450;
    if (cfg.alert < 1 || cfg.alert >= SOUND_COUNT) cfg.alert = SOUND_NOTIFY;
    /* uygula */
    {   /* arayuz dili: kullanici > sistem > LANG > Turkce */
        char kod[16];
        if (cfg.dil[0]) strlcpy(kod, cfg.dil, sizeof kod);
        else { char *h = getenv_lum("LANG"); int k = 0; kod[0] = 0;
               if (h && *h && strcmp(h, "C") && strcmp(h, "POSIX")) { while (h[k] && h[k] != '_' && h[k] != '.' && k < 15) { kod[k] = h[k]; k++; } kod[k] = 0; } }
        if (!kod[0]) strlcpy(kod, "tr", sizeof kod);
        if (strcmp(kod, dil_kodu())) { dil_yukle(kod); dirty_all(); }
    }
    theme_apply();
    if (in_session) strlcpy(cfg.user, session.full[0] ? session.full : session.name, sizeof cfg.user);
    tz_sec = cfg.tz_min * 60;
    sysctl(SYSCTL_TZ, tz_sec);
    sysctl(SYSCTL_VOLUME, cfg.volume);
    sysctl(SYSCTL_MUTE, cfg.mute);
    sysctl(SYSCTL_KBD_LAYOUT, cfg.kbd_us);
    sysctl(SYSCTL_KBD_REPEAT, (long)cfg.rep_delay << 16 | cfg.rep_rate);
}

static uint64_t local_now(void) { return time() + (uint64_t)(int64_t)tz_sec; }

static void civil(uint64_t t, int *y, int *mo, int *d, int *h, int *mi, int *wd);
static const char *day_short[], *mon_short[];

/* menu cubugu saati: Ayarlar > Tarih ve Saat secenekleri */
static void clock_text(char *out, size_t n) {
    int y, mo, d, h, mi, wd;
    uint64_t t = local_now();
    civil(t, &y, &mo, &d, &h, &mi, &wd);
    char tm[24], dt[24] = "";
    int hh = cfg.h24 ? h : (h % 12 ? h % 12 : 12);
    if (cfg.secs) snprintf(tm, sizeof tm, "%02d:%02d:%02d", hh, mi, (int)(t % 60));
    else snprintf(tm, sizeof tm, "%02d:%02d", hh, mi);
    if (!cfg.h24) strlcpy(tm + strlen(tm), h < 12 ? _(" ÖÖ") : _(" ÖS"), sizeof tm - strlen(tm));
    if (cfg.show_date) snprintf(dt, sizeof dt, "%s %d %s  ", _(day_short[wd]), d, _(mon_short[mo]));
    snprintf(out, n, "%s%s", dt, tm);
}

/* Resim duvar kagidi: sunucu root calistigi icin yalnizca oturumdaki kullanicinin
 * ev dizini ya da sistemin /kaynaklar klasoru kabul edilir ("..", baska ev yok). */
static bool wp_path_ok(const char *p) {
    if (!p[0] || strstr(p, "..")) return false;
    if (!strncmp(p, "/kaynaklar/", 11)) return true;
    size_t hl = strlen(session.home);
    return in_session && hl > 1 && !strncmp(p, session.home, hl) && p[hl] == '/';
}

static bool draw_wallpaper_image(void) {
    if (!wp_path_ok(cfg.wp_image)) return false;
    struct image_info inf;
    uint32_t *img = codec_load_image(cfg.wp_image, &inf, 0);
    if (!img) return false;
    /* "doldur": en-boy oranini koruyarak ekrani kapla, tasan kismi ortala/kirp */
    int dw = W, dh = (int)((int64_t)inf.height * W / inf.width);
    if (dh < H) { dh = H; dw = (int)((int64_t)inf.width * H / inf.height); }
    codec_blit_bilinear(wallpaper, W, 0, 0, W, H, (W - dw) / 2, (H - dh) / 2, dw, dh, img, inf.width, inf.height);
    free(img);
    return true;
}

static void set_wallpaper(int style) {
    wallpaper_style = ((style % WALLPAPER_COUNT) + WALLPAPER_COUNT) % WALLPAPER_COUNT;
    if (!draw_wallpaper_image()) {
        canvas_t c;
        gfx_canvas(&c, wallpaper, W, H, W);
        gfx_wallpaper(&c, wallpaper_style);
    }
    blur_ok = false;
    dirty_all();
}

/* ------------------------------------------------------------ zaman */
static void civil(uint64_t t, int *y, int *mo, int *d, int *h, int *mi, int *wd) {
    int64_t days = (int64_t)(t / 86400);
    *h = (int)(t % 86400 / 3600);
    *mi = (int)(t % 3600 / 60);
    *wd = (int)((days + 4) % 7);
    days += 719468;
    int64_t era = days / 146097, doe = days - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *mo = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*mo <= 2));
}

static void clock_text(char *out, size_t n);
static const char *day_short[] = {N_("Paz"), N_("Pzt"), N_("Sal"), N_("Çar"), N_("Per"), N_("Cum"), N_("Cmt")};
static const char *day_long[] = {N_("Pazar"), N_("Pazartesi"), N_("Salı"), N_("Çarşamba"), N_("Perşembe"), N_("Cuma"), N_("Cumartesi")};
static const char *mon_short[] = {"", N_("Oca"), N_("Şub"), N_("Mar"), N_("Nis"), N_("May"), N_("Haz"), N_("Tem"), N_("Ağu"), N_("Eyl"), N_("Eki"), N_("Kas"), N_("Ara")};
static const char *mon_long[] = {"", N_("Ocak"), N_("Şubat"), N_("Mart"), N_("Nisan"), N_("Mayıs"), N_("Haziran"), N_("Temmuz"),
                                 N_("Ağustos"), N_("Eylül"), N_("Ekim"), N_("Kasım"), N_("Aralık")};

/* ------------------------------------------------------------ menuler */
static void menu_add(const char *label, int action, int arg, bool disabled) {
    if (menu.n >= (int)ARRAY_SIZE(menu.items)) return;
    struct mitem *m = &menu.items[menu.n++];
    memset(m, 0, sizeof *m);
    strlcpy(m->label, label, sizeof m->label);
    m->action = action;
    m->arg = arg;
    m->disabled = disabled;
}

static void menu_sep(void) {
    if (menu.n >= (int)ARRAY_SIZE(menu.items)) return;
    memset(&menu.items[menu.n], 0, sizeof menu.items[0]);
    menu.items[menu.n++].sep = true;
}

static int item_h(struct mitem *m) { return m->sep ? 9 : 22; }

static void menu_close(void) {
    if (menu.which == M_NONE) return;
    add_dirty(rect_make(menu.x - 12, menu.y - 4, menu.w + 24, menu.h + 20));
    add_dirty(menubar_rect());
    menu.which = M_NONE;
}

static void menu_open(int which, int x, int y) {
    menu_close();
    menu.which = which;
    menu.n = 0;
    menu.hover = -1;
    bool has = focused >= 0;
    switch (which) {
    case M_LOGO:
        menu_add(_("Bu Bilgisayar Hakkında"), A_ABOUT, 0, false);
        menu_sep();
        menu_add(_("Sistem Ayarları…"), A_SETTINGS, 0, false);
        menu_add(_("Sistem İzleyici"), A_MONITOR, 0, false);
        menu_add(_("Uygulamalar\tAlt+A"), A_DRAWER, 0, false);
        menu_add(_("Ara…\tAlt+Boşluk"), A_SEARCH, 0, false);
        menu_sep();
        menu_add(_("Ekranı Kilitle"), A_LOCK, 0, false);
        {
            char l[56];
            snprintf(l, sizeof l, _("%s Oturumunu Kapat…"), cfg.user);
            menu_add(l, A_LOGOUT, 0, false);
        }
        menu_add(_("Yeniden Başlat…"), A_RESTART, 0, false);
        menu_add(_("Kapat…"), A_SHUTDOWN, 0, false);
        break;
    case M_APP:
        if (has) {
            menu_add(_("Gizle\tAlt+M"), A_MINIMIZE, 0, false);
            menu_add(_("Çık\tAlt+Q"), A_CLOSE, 0, false);
        } else {
            menu_add(_("Yeni Terminal"), A_TERMINAL, 0, false);
            menu_add(_("Dosyalar"), A_FILES, 0, false);
        }
        break;
    case M_FILE:
        menu_add(_("Yeni Pencere"), A_NEW_WINDOW, 0, !has);
        menu_add(_("Yeni Terminal"), A_TERMINAL, 0, false);
        menu_add(_("Dosyalar"), A_FILES, 0, false);
        menu_sep();
        menu_add(_("Pencereyi Kapat\tAlt+Q"), A_CLOSE, 0, !has);
        break;
    case M_WINDOW:
        menu_add(_("Küçült\tAlt+M"), A_MINIMIZE, 0, !has);
        menu_add(_("Büyüt"), A_ZOOM, 0, !has || !wins[focused].resizable);
        menu_add(_("Sonraki Pencere\tAlt+Tab"), A_NEXT, 0, nz < 2);
        if (nz) menu_sep();
        for (int k = nz - 1; k >= 0 && menu.n < 20; k--) {
            char l[56];
            struct window *w = &wins[zorder[k]];
            if (w->popup) continue;
            snprintf(l, sizeof l, "%s %s", zorder[k] == focused ? "•" : " ", w->title);
            menu_add(l, A_FOCUS, zorder[k], false);
        }
        break;
    case M_HELP:
        menu_add(_("LumanovOS Yardım"), A_HELP, 0, false);
        menu_add(_("Bu Bilgisayar Hakkında"), A_ABOUT, 0, false);
        break;
    case M_CONTEXT:
        menu_add(_("Yeni Terminal"), A_TERMINAL, 0, false);
        menu_add(_("Dosyalar"), A_FILES, 0, false);
        menu_sep();
        menu_add(_("Duvar Kâğıdını Değiştir"), A_WALLPAPER, 0, false);
        menu_add(widgets_on ? _("Widget'ları Gizle") : _("Widget'ları Göster"), A_WIDGETS, 0, false);
        menu_add(_("Sistem Ayarları…"), A_SETTINGS, 0, false);
        menu_sep();
        menu_add(_("Bu Bilgisayar Hakkında"), A_ABOUT, 0, false);
        break;
    }
    menu.w = 200;
    menu.h = 8;
    for (int i = 0; i < menu.n; i++) {
        int tw = gfx_text_width(menu.items[i].label) + 48;
        if (tw > menu.w) menu.w = tw;
        menu.h += item_h(&menu.items[i]);
    }
    if (x + menu.w > W - 4) x = W - 4 - menu.w;
    if (y + menu.h > H - 4) y = H - 4 - menu.h;
    menu.x = x;
    menu.y = y;
    add_dirty(rect_make(menu.x - 12, menu.y - 4, menu.w + 24, menu.h + 20));
    add_dirty(menubar_rect());
}

static int menu_item_at(int x, int y) {
    if (!rect_contains(rect_make(menu.x, menu.y, menu.w, menu.h), x, y)) return -1;
    int yy = menu.y + 4;
    for (int i = 0; i < menu.n; i++) {
        int h = item_h(&menu.items[i]);
        if (y >= yy && y < yy + h) return menu.items[i].sep || menu.items[i].disabled ? -1 : i;
        yy += h;
    }
    return -1;
}

static void open_spotlight(void);
static void open_drawer(void);
static void enter_power(int action);
static void logout(void);
static void start_fade(void);

static void do_action(int action, int arg) {
    switch (action) {
    case A_ABOUT:     launch(APP_ABOUT); break;
    case A_SETTINGS:  launch(APP_SETTINGS); break;
    case A_MONITOR:   launch(APP_MONITOR); break;
    case A_TERMINAL:  spawn_app(apps[APP_TERMINAL].path, apps[APP_TERMINAL].proc, 0); break;
    case A_FILES:     spawn_app(apps[APP_FILES].path, apps[APP_FILES].proc, 0); break;
    case A_HELP:      spawn_app(apps[APP_NOTES].path, apps[APP_NOTES].proc, "/etc/yardim.txt"); break;
    case A_WALLPAPER: cfg.wp_image[0] = 0; set_wallpaper(wallpaper_style + 1); break;
    case A_SEARCH:    open_spotlight(); break;
    case A_DRAWER:    open_drawer(); break;
    case A_WIDGETS:
        widgets_on = !widgets_on;
        for (int i = 0; i < 3; i++) widget_dirty(i);
        break;
    case A_NEXT:      next_window(); break;
    case A_FOCUS:     if (arg >= 0 && arg < MAX_WIN && wins[arg].used) raise_win(arg); break;
    case A_LOCK:
        start_fade();
        state = ST_LOGIN;
        login_pw[0] = login_msg[0] = '\0';
        dirty_all();
        break;
    case A_LOGOUT:    logout(); break;
    case A_RESTART:   enter_power(1); break;
    case A_SHUTDOWN:  enter_power(0); break;
    case A_NEW_WINDOW:
        if (focused >= 0) {
            char path[64];
            snprintf(path, sizeof path, LUM_BIN "%s", wins[focused].app);
            spawn_app(path, wins[focused].app, 0);
        }
        break;
    case A_CLOSE:     if (focused >= 0) close_request(focused); break;
    case A_MINIMIZE:  if (focused >= 0) minimize_win(focused); break;
    case A_ZOOM:      if (focused >= 0) zoom_win(focused); break;
    }
}

/* ------------------------------------------------------------ arama (Spotlight) */
static char tr_fold(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return (char)(cp + 32);
    switch (cp) {
    case 0x131: case 0x130: return 'i';
    case 0x11F: case 0x11E: return 'g';
    case 0xFC:  case 0xDC:  return 'u';
    case 0x15F: case 0x15E: return 's';
    case 0xF6:  case 0xD6:  return 'o';
    case 0xE7:  case 0xC7:  return 'c';
    default: return cp < 128 ? (char)cp : '?';
    }
}

static void lower_ascii(const char *s, char *o, size_t n) {
    size_t i = 0;
    while (*s && i + 1 < n) o[i++] = tr_fold(utf8_next(&s));
    o[i] = '\0';
}

static bool contains(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    if (!n) return true;
    for (; *hay; hay++) if (!strncmp(hay, needle, n)) return true;
    return false;
}

static rect_t spot_rect(void) { return rect_make((W - 520) / 2, H / 5, 520, 52 + spot.n * 34); }

#define SPOT_MAX 8
static void spot_filter(void) {
    char q[48], l[64], p[32];
    lower_ascii(spot.q, q, sizeof q);
    spot.n = 0;
    for (int i = 0; i < APP_N; i++) {
        lower_ascii(_(apps[i].label), l, sizeof l);
        lower_ascii(apps[i].proc, p, sizeof p);
        if ((contains(l, q) || contains(p, q)) && spot.n < SPOT_MAX) spot.res[spot.n++] = i;
    }
    if (spot.sel >= spot.n) spot.sel = spot.n - 1;
    if (spot.sel < 0) spot.sel = 0;
}

static void spot_dirty(void) {
    rect_t r = spot_rect();
    add_dirty(rect_make(r.x - 20, r.y - 20, r.w + 40, 52 + SPOT_MAX * 34 + 50));
}

static void open_spotlight(void) {
    menu_close();
    apps_scan();
    spot.open = true;
    spot.q[0] = '\0';
    spot.sel = 0;
    spot_filter();
    spot_dirty();
}

static void close_spotlight(void) {
    spot_dirty();
    spot.open = false;
}

static void spot_key(uint32_t key, uint32_t ch) {
    spot_dirty();
    size_t l = strlen(spot.q);
    if (key == KEY_ESC) { close_spotlight(); return; }
    if (key == KEY_ENTER) {
        if (spot.n) { int ai = spot.res[spot.sel]; close_spotlight(); launch(ai); }
        return;
    }
    if (key == KEY_UP && spot.sel > 0) spot.sel--;
    if (key == KEY_DOWN && spot.sel < spot.n - 1) spot.sel++;
    if (key == KEY_BACKSPACE && l) {
        do l--; while (l && (spot.q[l] & 0xC0) == 0x80);
        spot.q[l] = '\0';
    }
    if (key == KEY_CHAR && ch >= 32 && l + 4 < sizeof spot.q) {
        l += (size_t)utf8_encode(ch, spot.q + l);
        spot.q[l] = '\0';
        spot.sel = 0;
    }
    spot_filter();
}

/* ------------------------------------------------------------ buzlu cam (bulanik duvar kagidi) */
/* giris ekrani ve uygulama cekmecesi icin: duvar kagidi 16'da bire kucultulup
 * yumusakca buyutulur (ucuz ama guzel bir bulaniklik), sonra hafif karartilir */

static void make_blur(void) {
    if (blur_ok && blurbuf) return;
    free(blurbuf);
    blurbuf = malloc((size_t)W * H * 4);
    if (!blurbuf) return;
    enum { F = 16 };
    int sw = (W + F - 1) / F + 1, sh = (H + F - 1) / F + 1;
    uint32_t *sm = malloc((size_t)sw * sh * 4 * 3);
    if (!sm) { memcpy(blurbuf, wallpaper, (size_t)W * H * 4); blur_ok = true; return; }
    for (int by = 0; by < sh; by++)
        for (int bx = 0; bx < sw; bx++) {
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int y = by * F - F / 2; y < by * F + F / 2; y += 2)
                for (int x = bx * F - F / 2; x < bx * F + F / 2; x += 2) {
                    int cx = x < 0 ? 0 : x >= W ? W - 1 : x, cy = y < 0 ? 0 : y >= H ? H - 1 : y;
                    uint32_t p = wallpaper[(size_t)cy * W + cx];
                    r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; n++;
                }
            sm[by * sw + bx] = RGB(r / n, g / n, b / n);
        }
    for (int y = 0; y < H; y++) {
        int fy = y * 256 / F, y0 = fy >> 8, wy = fy & 255;
        if (y0 >= sh - 1) { y0 = sh - 2; wy = 255; }
        uint32_t *d = blurbuf + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            int fx = x * 256 / F, x0 = fx >> 8, wx = fx & 255;
            if (x0 >= sw - 1) { x0 = sw - 2; wx = 255; }
            uint32_t a = sm[y0 * sw + x0], b = sm[y0 * sw + x0 + 1], c = sm[(y0 + 1) * sw + x0], e = sm[(y0 + 1) * sw + x0 + 1];
            uint32_t top = gfx_mix(a, b, wx), bot = gfx_mix(c, e, wx);
            d[x] = gfx_mix(top, bot, wy);
        }
    }
    free(sm);
    blur_ok = true;
}

static void draw_blur_bg(int dim) {
    make_blur();
    rect_t c = scr.clip;
    for (int y = c.y; y < c.y + c.h; y++)
        memcpy(backbuf + (size_t)y * W + c.x, (blurbuf ? blurbuf : wallpaper) + (size_t)y * W + c.x, (size_t)c.w * 4);
    if (dim) gfx_blend(&scr, 0, 0, W, H, RGB(0, 0, 0), dim);
}

static void draw_app_icon(int ai, int x, int y, int s) {
    if (apps[ai].img) gfx_icon_image(&scr, x, y, s, apps[ai].img, apps[ai].iw, apps[ai].ih);
    else gfx_icon(&scr, x, y, s, apps[ai].icon);
}

/* ------------------------------------------------------------ uygulama cekmecesi (Launchpad) */
static struct { bool open; char q[48]; int list[APP_MAX], n, hover, sel; uint64_t t0; } drawer = {.hover = -1};
#define DR_CELL_W 150
#define DR_CELL_H 136
#define DR_ICON   84

static bool drawer_visible(int ai) { return ai != APP_INSTALL || live_mode; }

static void drawer_filter(void) {
    char q[48], l[64], p[32];
    lower_ascii(drawer.q, q, sizeof q);
    drawer.n = 0;
    for (int i = 0; i < APP_N; i++) {
        if (!drawer_visible(i)) continue;
        lower_ascii(_(apps[i].label), l, sizeof l);
        lower_ascii(apps[i].proc, p, sizeof p);
        if (contains(l, q) || contains(p, q)) drawer.list[drawer.n++] = i;
    }
    if (drawer.sel >= drawer.n) drawer.sel = drawer.n - 1;
    if (drawer.sel < 0) drawer.sel = 0;
}

static int drawer_cols(void) { int c = (W - 120) / DR_CELL_W; return c > 7 ? 7 : c < 2 ? 2 : c; }
static rect_t drawer_search(void) { return rect_make((W - 300) / 2, MENU_H + 30, 300, 34); }
static rect_t drawer_cell(int k) {
    int cols = drawer_cols(), n = drawer.n < cols ? drawer.n : cols;
    int x0 = (W - n * DR_CELL_W) / 2, y0 = MENU_H + 110;
    return rect_make(x0 + (k % cols) * DR_CELL_W, y0 + (k / cols) * DR_CELL_H, DR_CELL_W, DR_CELL_H);
}
static int drawer_hit(int x, int y) {
    for (int k = 0; k < drawer.n; k++) {
        rect_t c = drawer_cell(k);
        rect_t ic = rect_make(c.x + 10, c.y + 4, c.w - 20, c.h - 8);
        if (rect_contains(ic, x, y)) return k;
    }
    return -1;
}

static void open_drawer(void) {
    menu_close();
    apps_scan();
    if (spot.open) close_spotlight();
    drawer.open = true;
    drawer.q[0] = '\0';
    drawer.sel = 0;
    drawer.hover = -1;
    drawer.t0 = ticks();
    drawer_filter();
    dirty_all();
}

static void close_drawer(void) {
    drawer.open = false;
    dirty_all();
}

static void drawer_launch(int k) {
    if (k < 0 || k >= drawer.n) return;
    int ai = drawer.list[k];
    close_drawer();
    launch(ai);
}

static void drawer_key(uint32_t key, uint32_t ch) {
    size_t l = strlen(drawer.q);
    int cols = drawer_cols();
    if (key == KEY_ESC) { if (l) { drawer.q[0] = '\0'; drawer_filter(); dirty_all(); } else close_drawer(); return; }
    if (key == KEY_ENTER) { drawer_launch(drawer.sel); return; }
    if (key == KEY_RIGHT && drawer.sel < drawer.n - 1) drawer.sel++;
    if (key == KEY_LEFT && drawer.sel > 0) drawer.sel--;
    if (key == KEY_DOWN && drawer.sel + cols < drawer.n) drawer.sel += cols;
    if (key == KEY_UP && drawer.sel - cols >= 0) drawer.sel -= cols;
    if (key == KEY_BACKSPACE && l) {
        do l--; while (l && (drawer.q[l] & 0xC0) == 0x80);
        drawer.q[l] = '\0';
        drawer_filter();
    }
    if (key == KEY_CHAR && ch >= 32 && l + 4 < sizeof drawer.q) {
        l += (size_t)utf8_encode(ch, drawer.q + l);
        drawer.q[l] = '\0';
        drawer.sel = 0;
        drawer_filter();
    }
    dirty_all();
}

static void draw_drawer(void) {
    if (!drawer.open) return;
    int e = cfg.anim ? ease(ticks() - drawer.t0, 18) : 1024;          /* 0..1024 acilis */
    draw_blur_bg(70);
    if (e < 1024) gfx_blend(&scr, 0, 0, W, H, RGB(0, 0, 0), 90 * (1024 - e) / 1024);
    /* arama kutusu */
    rect_t s = drawer_search();
    gfx_round_blend(&scr, s.x, s.y, s.w, s.h, 10, RGB(255, 255, 255), 46);
    gfx_round_blend(&scr, s.x + 1, s.y + 1, s.w - 2, s.h - 2, 9, RGB(30, 30, 36), 60);
    gfx_circle(&scr, s.x + 20, s.y + 15, 7, RGB(225, 225, 232));
    gfx_circle(&scr, s.x + 20, s.y + 15, 5, gfx_mix(RGB(30, 30, 36), RGB(255, 255, 255), 50));
    gfx_line(&scr, s.x + 25, s.y + 20, s.x + 29, s.y + 24, RGB(225, 225, 232));
    if (drawer.q[0]) {
        int tw = gfx_text(&scr, s.x + 40, s.y + 9, drawer.q, RGB(255, 255, 255));
        gfx_fill(&scr, s.x + 41 + tw, s.y + 8, 2, 18, RGB(255, 255, 255));
    } else gfx_text(&scr, s.x + 40, s.y + 9, _("Ara"), RGB(200, 200, 210));
    /* izgara: hafifce buyuyerek belirir */
    int sc = 900 + 100 * e / 1024;
    for (int k = 0; k < drawer.n; k++) {
        int ai = drawer.list[k];
        rect_t c = drawer_cell(k);
        if (c.y + c.h > H - 30) break;
        int is = DR_ICON * sc / 1000;
        int ix = c.x + (c.w - is) / 2, iy = c.y + 12 + (DR_ICON - is) / 2;
        if (k == drawer.hover || (k == drawer.sel && (drawer.q[0] || drawer.hover < 0)))
            gfx_round_blend(&scr, c.x + 12, c.y + 2, c.w - 24, c.h - 6, 16, RGB(255, 255, 255), k == drawer.hover ? 40 : 26);
        gfx_round_blend(&scr, ix + 3, iy + 5, is - 6, is - 4, is / 4, RGB(0, 0, 0), 28);
        draw_app_icon(ai, ix, iy, is);
        const char *l = _(apps[ai].label);
        int lw = gfx_text_width(l);
        if (lw > c.w - 8) lw = c.w - 8;
        int lx = c.x + (c.w - gfx_text_width(l)) / 2;
        gfx_text(&scr, lx + 1, c.y + 108, l, RGB(0, 0, 0));
        gfx_text(&scr, lx, c.y + 107, l, RGB(255, 255, 255));
    }
    if (!drawer.n) {
        const char *t = _("Uygulama bulunamadı");
        gfx_text_scaled(&scr, (W - gfx_text_width_scaled(t, 2)) / 2, H / 2 - 20, t, RGB(230, 230, 235), 2);
    }
    const char *hint = _("Yazarak ara  •  Enter ile aç  •  Esc ile kapat");
    gfx_text(&scr, (W - gfx_text_width(hint)) / 2, H - 34, hint, RGB(210, 210, 220));
}

/* ------------------------------------------------------------ cizim */
static void put_px(int x, int y, uint32_t c) {
    if (rect_contains(scr.clip, x, y)) backbuf[y * W + x] = c;
}

static void text_shadow(int x, int y, const char *s, uint32_t col) {
    gfx_text(&scr, x + 1, y + 1, s, RGB(0, 0, 0));
    gfx_text(&scr, x, y, s, col);
}

static void draw_desk_icons(void) {
    for (int i = 0; i < DESK_N; i++) {
        rect_t r = desk_icon_rect(i);
        if (rect_empty(rect_intersect(r, scr.clip))) continue;
        if (desk_sel & (1u << i)) gfx_round_blend(&scr, r.x, r.y, r.w, r.h, 8, RGB(255, 255, 255), 70);
        else if (i == desk_hover) gfx_round_blend(&scr, r.x, r.y, r.w, r.h, 8, RGB(255, 255, 255), 28);
        if (desk_icons[i].icon == ICON_FILES) gfx_icon_folder(&scr, r.x + 16, r.y + 6, 56);
        else gfx_icon(&scr, r.x + 16, r.y + 6, 56, desk_icons[i].icon);
        const char *l = (i == 1 && in_session) ? session.name : _(desk_icons[i].label);
        text_shadow(r.x + (r.w - gfx_text_width(l)) / 2, r.y + 66, l, RGB(255, 255, 255));
    }
}

static void draw_box_shadow(rect_t f, bool foc) {
    /* Icerideki milyonlarca pikseli bos yere 4 kez harmanlamak yerine sadece dis cerceve seritlerini ciz */
    for (int i = 4; i >= 1; i--) {
        int a = foc ? 18 : 11;
        int sx = f.x - i * 3, sy = f.y - i * 2 + 5;
        int sw = f.w + i * 6, sh = f.h + i * 4;
        int top_h = f.y - sy;
        if (top_h > 0) gfx_blend(&scr, sx + 4, sy, sw - 8, top_h, 0, a);
        int bot_y = f.y + f.h, bot_h = (sy + sh) - bot_y;
        if (bot_h > 0) gfx_blend(&scr, sx + 4, bot_y, sw - 8, bot_h, 0, a);
        int my = top_h > 0 ? f.y : sy;
        int mh = (bot_h > 0 ? bot_y : sy + sh) - my;
        if (mh > 0) {
            if (f.x > sx) gfx_blend(&scr, sx, my, f.x - sx, mh, 0, a);
            int rx = f.x + f.w, rw = (sx + sw) - rx;
            if (rw > 0) gfx_blend(&scr, rx, my, rw, mh, 0, a);
        }
    }
}

static void draw_window(int wi) {
    struct window *w = &wins[wi];
    bool foc = wi == focused;
    if (rect_empty(rect_intersect(frame_dirty(w), scr.clip))) return;
    if (w->popup) {                                 /* acilir pencere: yalniz icerik */
        if (w->alpha) gfx_blit_alpha(&scr, w->x, w->y, w->buf, w->w, w->h, w->pitch);
        else gfx_blit(&scr, w->x, w->y, w->buf, w->w, w->h, w->pitch);
        return;
    }
    rect_t f = frame_rect(w);

    if (!no_shadow) draw_box_shadow(f, foc);

    uint32_t border = foc ? th.border : th.border_inact;
    gfx_round(&scr, f.x, f.y, f.w, TITLE_H + 12, 10, border);
    gfx_fill(&scr, f.x, f.y + 12, f.w, f.h - 12, border);
    if (foc) gfx_round_gradient(&scr, f.x + 1, f.y + 1, f.w - 2, TITLE_H + 8, 9, th.title_top, th.title_bot);
    else     gfx_round(&scr, f.x + 1, f.y + 1, f.w - 2, TITLE_H + 8, 9, th.title_inact);

    static const uint32_t lights[3] = {RGB(255, 95, 87), RGB(254, 188, 46), RGB(40, 200, 64)};
    bool hov = wi == lights_hover;
    for (int i = 0; i < 3; i++) {
        int cx = f.x + 18 + i * 20, cy = f.y + TITLE_H / 2;
        bool on = (foc || hov) && (i < 2 || w->resizable);
        gfx_circle(&scr, cx, cy, 6, on ? gfx_mix(lights[i], 0, 40) : th.light_off_edge);
        gfx_circle(&scr, cx, cy, 5, on ? lights[i] : th.light_off);
        if (!hov || !on) continue;
        uint32_t ink = gfx_mix(lights[i], 0, 150);          /* uzerine gelince sembol */
        if (i == 0) {
            gfx_line(&scr, cx - 2, cy - 2, cx + 2, cy + 2, ink);
            gfx_line(&scr, cx - 2, cy + 2, cx + 2, cy - 2, ink);
        } else {
            gfx_fill(&scr, cx - 3, cy, 7, 1, ink);
            if (i == 2) gfx_fill(&scr, cx, cy - 3, 1, 7, ink);
        }
    }
    int tw = gfx_text_width(w->title);
    int tx = f.x + (f.w - tw) / 2;
    if (tx < f.x + 78) tx = f.x + 78;
    gfx_clip(&scr, rect_intersect(scr.clip, rect_make(f.x, f.y, f.w - 8, TITLE_H)));
    gfx_text_bold(&scr, tx, f.y + 6, w->title, foc ? th.title_text : th.title_text_inact);
    gfx_clip(&scr, dirty);
    gfx_blit(&scr, w->x, w->y, w->buf, w->w, w->h, w->pitch);
    if (w->resizable && !w->zoomed)        /* boyutlandirma tutamaci */
        for (int i = 0; i < 3; i++)
            gfx_line(&scr, w->x + w->w - 3 - i * 4, w->y + w->h - 2, w->x + w->w - 2, w->y + w->h - 3 - i * 4,
                     RGB(170, 170, 170));
}

static void draw_menubar(void) {
    if (rect_empty(rect_intersect(menubar_rect(), scr.clip))) return;
    gfx_blend(&scr, 0, 0, W, MENU_H, th.bar, th.bar_alpha);
    gfx_blend(&scr, 0, MENU_H - 1, W, 1, 0, 40);

    static const char *titles[MB_N] = {0, 0, N_("Dosya"), N_("Pencere"), N_("Yardım")};
    const char *app = focused >= 0 ? app_label(&wins[focused]) : _("Masaüstü");
    int x = 6;
    for (int i = 0; i < MB_N; i++) {
        const char *t = i == M_APP ? app : _(titles[i]);
        int w = i == M_LOGO ? 30 : gfx_text_width(t) + 20;
        mb_rect[i] = rect_make(x, 2, w, MENU_H - 4);
        if (menu.which == i) gfx_round(&scr, x, 2, w, MENU_H - 4, 5, accent);
        uint32_t col = menu.which == i ? RGB(255, 255, 255) : th.bar_text;
        if (i == M_LOGO) {
            gfx_round(&scr, x + 7, 4, 16, 16, 4, menu.which == i ? RGB(255, 255, 255) : th.bar_text);
            gfx_text_bold(&scr, x + 11, 4, "L", menu.which == i ? accent : th.bar);
        } else if (i == M_APP) {
            gfx_text_bold(&scr, x + 10, 4, t, col);
        } else {
            gfx_text(&scr, x + 10, 4, t, col);
        }
        x += w + 2;
    }

    int y, mo, d, h, mi, wd;
    civil(local_now(), &y, &mo, &d, &h, &mi, &wd);
    char clock[48];
    (void)y; (void)mo; (void)d; (void)h; (void)mi; (void)wd;
    clock_text(clock, sizeof clock);
    int cx = W - gfx_text_width(clock) - 14;
    gfx_text(&scr, cx, 4, clock, th.bar_text);
    /* arama simgesi (buyutec) */
    int sx = cx - 26;
    gfx_circle(&scr, sx + 6, 10, 5, th.bar_text);
    gfx_circle(&scr, sx + 6, 10, 3, th.bar_inner);
    gfx_line(&scr, sx + 9, 14, sx + 13, 18, th.bar_text);
    gfx_line(&scr, sx + 10, 14, sx + 13, 17, th.bar_text);
    /* CPU mini grafigi */
    int gx = cfg.menu_cpu ? sx - 58 : sx;
    if (cfg.menu_cpu) gfx_round_blend(&scr, gx, 5, 44, 14, 3, 0, 30);
    for (int i = 0; cfg.menu_cpu && i < cpu_n && i < 20; i++) {
        int v = cpu_hist[(cpu_n - 1 - i) % 32], hgt = v * 12 / 100;
        if (hgt < 1) hgt = 1;
        gfx_fill(&scr, gx + 41 - i * 2, 18 - hgt, 2, hgt, v > 70 ? RGB(255, 80, 70) : RGB(30, 150, 80));
    }
    if (live_mode) {                            /* kalici olmayan oturum uyarisi */
        const char *t = _("CANLI MOD");
        int tw = gfx_text_width(t) + 14, bx = gx - tw - 10;
        gfx_round(&scr, bx, 3, tw, 18, 9, RGB(255, 149, 0));
        gfx_text_bold(&scr, bx + 7, 4, t, RGB(255, 255, 255));
    }
}

static rect_t search_icon_rect(void) {
    char clock[48];
    clock_text(clock, sizeof clock);
    return rect_make(W - gfx_text_width(clock) - 14 - 30, 0, 24, MENU_H);
}

static void draw_menu(void) {
    if (menu.which == M_NONE) return;
    gfx_round_blend(&scr, menu.x + 2, menu.y + 4, menu.w, menu.h, 8, 0, 40);
    gfx_round(&scr, menu.x - 1, menu.y - 1, menu.w + 2, menu.h + 2, 8, th.menu_border);
    gfx_round_blend(&scr, menu.x, menu.y, menu.w, menu.h, 7, th.menu_bg, 245);
    int y = menu.y + 4;
    for (int i = 0; i < menu.n; i++) {
        struct mitem *m = &menu.items[i];
        int h = item_h(m);
        if (m->sep) {
            gfx_fill(&scr, menu.x + 10, y + 4, menu.w - 20, 1, th.menu_sep);
        } else {
            bool hot = i == menu.hover;
            if (hot) gfx_round(&scr, menu.x + 5, y, menu.w - 10, h, 4, accent);
            uint32_t col = m->disabled ? th.menu_dim : hot ? RGB(255, 255, 255) : th.menu_text;
            char main[56];
            strlcpy(main, m->label, sizeof main);
            char *tab = 0;
            for (char *p = main; *p; p++) if (*p == '\t') { *p = '\0'; tab = p + 1; break; }
            gfx_text(&scr, menu.x + 16, y + 3, main, col);
            if (tab) gfx_text(&scr, menu.x + menu.w - 14 - gfx_text_width(tab), y + 3, tab,
                              hot ? RGB(230, 236, 255) : th.menu_key);
        }
        y += h;
    }
}

/* ziplama: 0.5 sn'lik parabol, en fazla 18 piksel */
static int bounce_off(int i) {
    if (i >= DOCK_APPS || !bounce_t0[i]) return 0;
    int k = (int)((ticks() - bounce_t0[i]) % 50);
    return 18 * 4 * k * (50 - k) / 2500;
}

static void draw_dock(void) {
    if (rect_empty(rect_intersect(dock_area(), scr.clip))) return;
    dock_layout();
    rect_t d = dock_rect();
    gfx_round_blend(&scr, d.x - 1, d.y - 1, d.w + 2, d.h + 2, 18, th.dock_a, 70);
    gfx_round_blend(&scr, d.x, d.y, d.w, d.h, 17, th.dock_b, th.dock_alpha);
    gfx_fill(&scr, dock_xs[DOCK_APPS] - DOCK_PAD / 2 - DOCK_SEP / 2, d.y + 10, 1, d.h - 20, RGB(255, 255, 255));
    for (int i = 0; i < DOCK_N; i++) {
        rect_t r = dock_item(i);
        if (i != DOCK_TRASH && dock_apps[i] >= 0) draw_app_icon(dock_apps[i], r.x, r.y - bounce_off(i), r.w);
        else gfx_icon(&scr, r.x, r.y - bounce_off(i), r.w, i == DOCK_TRASH ? ICON_TRASH : ICON_APPS);
        if (i < DOCK_APPS && dock_apps[i] >= 0 && app_running(dock_apps[i])) gfx_circle(&scr, r.x + r.w / 2, d.y + d.h - 4, 2, th.dot);
    }
    if (dock_hover >= 0) {
        rect_t r = dock_item(dock_hover);
        const char *l = dock_hover == DOCK_TRASH ? _("Çöp Kutusu") :
                        dock_apps[dock_hover] == DOCK_DRAWER ? _("Uygulamalar") : apps[dock_apps[dock_hover]].label;
        int tw = gfx_text_width(l) + 20;
        int lx = r.x + r.w / 2 - tw / 2, ly = r.y - 34;
        gfx_round_blend(&scr, lx + 1, ly + 2, tw, 24, 7, 0, 40);
        gfx_round_blend(&scr, lx, ly, tw, 24, 7, th.menu_bg, 235);
        gfx_text(&scr, lx + 10, ly + 4, l, th.menu_text);
    }
}

/* ------------------------------------------------------------ widget'lar */
static int days_in_month(int y, int m) {
    static const int dm[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : dm[m];
}

/* Kapsul SDF ile alt-piksel yumusatmali kalin cizgi (saat akrep/yelkovani) */
static void thick_line(int x0, int y0, int x1, int y1, int t, uint32_t col) {
    int pad = t / 2 + 2;
    int bx0 = (x0 < x1 ? x0 : x1) - pad, by0 = (y0 < y1 ? y0 : y1) - pad;
    int bx1 = (x0 > x1 ? x0 : x1) + pad, by1 = (y0 > y1 ? y0 : y1) + pad;
    rect_t b = rect_intersect(rect_make(bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1), scr.clip);
    if (rect_empty(b)) return;
    int dx = x1 - x0, dy = y1 - y0;
    int len2 = dx * dx + dy * dy;
    int rad16 = t * 8;
    for (int py = b.y; py < b.y + b.h; py++) {
        for (int px = b.x; px < b.x + b.w; px++) {
            int h256 = len2 > 0 ? ((px - x0) * dx + (py - y0) * dy) * 256 / len2 : 0;
            if (h256 < 0) h256 = 0;
            if (h256 > 256) h256 = 256;
            int qx16 = (px - x0) * 16 - (dx * h256 >> 4);
            int qy16 = (py - y0) * 16 - (dy * h256 >> 4);
            int d2 = qx16 * qx16 + qy16 * qy16;
            int lim_out = (rad16 + 16) * (rad16 + 16);
            if (d2 >= lim_out) continue;
            int lim_in = rad16 > 8 ? (rad16 - 8) * (rad16 - 8) : 0;
            if (d2 <= lim_in) {
                backbuf[py * W + px] = col;
            } else {
                /* Dogrusal ara gecis */
                int a = (lim_out - d2) * 255 / (lim_out - lim_in);
                backbuf[py * W + px] = gfx_mix(backbuf[py * W + px], col, a);
            }
        }
    }
}

static void hand(int cx, int cy, int deg, int len, int tail, int t, uint32_t c) {
    int s = gfx_isin(deg), co = gfx_isin(deg + 90);
    thick_line(cx - s * tail / 1000, cy + co * tail / 1000, cx + s * len / 1000, cy - co * len / 1000, t, c);
}

static void widget_card(rect_t r) {
    gfx_round_blend(&scr, r.x + 2, r.y + 4, r.w, r.h, 20, 0, 35);
    gfx_round_blend(&scr, r.x, r.y, r.w, r.h, 20, RGB(18, 18, 26), 120);
}

static void draw_clock_widget(rect_t r, int h, int mi, int sec) {
    widget_card(r);
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2, R = 78;
    gfx_circle(&scr, cx, cy, R, RGB(250, 250, 252));
    for (int i = 0; i < 60; i++) {
        int s = gfx_isin(i * 6), co = gfx_isin(i * 6 + 90);
        int r1 = R - 5, r0 = i % 5 ? R - 9 : R - 15;
        uint32_t c = i % 5 ? RGB(170, 170, 176) : RGB(40, 40, 46);
        if (i % 5) gfx_line(&scr, cx + s * r0 / 1000, cy - co * r0 / 1000, cx + s * r1 / 1000, cy - co * r1 / 1000, c);
        else thick_line(cx + s * r0 / 1000, cy - co * r0 / 1000, cx + s * r1 / 1000, cy - co * r1 / 1000, 2, c);
    }
    static const char *nums[4] = {"12", "3", "6", "9"};
    for (int i = 0; i < 4; i++) {
        int s = gfx_isin(i * 90), co = gfx_isin(i * 90 + 90), rr = R - 26;
        int tw = gfx_text_width(nums[i]);
        gfx_text_bold(&scr, cx + s * rr / 1000 - tw / 2, cy - co * rr / 1000 - 8, nums[i], RGB(40, 40, 46));
    }
    hand(cx, cy, (h % 12) * 30 + mi / 2, 40, 8, 4, RGB(30, 30, 36));
    hand(cx, cy, mi * 6 + sec / 10, 60, 10, 3, RGB(30, 30, 36));
    hand(cx, cy, sec * 6, 66, 14, 1, RGB(255, 149, 0));
    gfx_circle(&scr, cx, cy, 4, RGB(255, 149, 0));
    gfx_circle(&scr, cx, cy, 1, RGB(255, 255, 255));
}

static void draw_calendar_widget(rect_t r, int y, int mo, int d, int wd) {
    widget_card(r);
    static const char *hdr[7] = {N_("Pt"), N_("Sa"), N_("Ça"), N_("Pe"), N_("Cu"), N_("Ct"), N_("Pz")};
    char t[32];
    gfx_text_bold(&scr, r.x + 16, r.y + 12, _(mon_long[mo]), RGB(255, 95, 87));
    snprintf(t, sizeof t, "%d", y);
    gfx_text_bold(&scr, r.x + r.w - 16 - gfx_text_width(t), r.y + 12, t, RGB(235, 235, 240));
    int cw = (r.w - 20) / 7, x0 = r.x + 10;
    for (int i = 0; i < 7; i++)
        gfx_text(&scr, x0 + i * cw + (cw - gfx_text_width(_(hdr[i]))) / 2, r.y + 36, _(hdr[i]),
                 i >= 5 ? RGB(150, 150, 160) : RGB(190, 190, 200));
    int first = ((wd - (d - 1)) % 7 + 7) % 7;       /* ayin 1'i (0 = pazar) */
    int col = (first + 6) % 7, row = 0;              /* pazartesi ilk sutun */
    int n = days_in_month(y, mo);
    for (int day = 1; day <= n; day++) {
        int x = x0 + col * cw, yy = r.y + 58 + row * 19;
        snprintf(t, sizeof t, "%d", day);
        int tw = gfx_text_width(t);
        if (day == d) {
            gfx_circle(&scr, x + cw / 2, yy + 7, 9, RGB(255, 69, 58));
            gfx_text_bold(&scr, x + (cw - tw) / 2, yy, t, RGB(255, 255, 255));
        } else {
            gfx_text(&scr, x + (cw - tw) / 2, yy, t, col >= 5 ? RGB(160, 160, 170) : RGB(235, 235, 240));
        }
        if (++col == 7) { col = 0; row++; }
    }
}

static void draw_system_widget(rect_t r) {
    widget_card(r);
    char t[48], a[16], b[16];
    gfx_text_bold(&scr, r.x + 16, r.y + 12, _("Sistem"), RGB(235, 235, 240));
    snprintf(t, sizeof t, _("İşlemci %%%d"), cpu_now);
    gfx_text(&scr, r.x + 16, r.y + 36, t, RGB(200, 200, 210));
    /* son 32 saniyelik islemci grafigi */
    int gx = r.x + 16, gy = r.y + 56, gw = r.w - 32, gh = 18;
    gfx_round_blend(&scr, gx, gy, gw, gh, 4, RGB(255, 255, 255), 25);
    int bars = cpu_n < 32 ? cpu_n : 32, bw = gw / 32;
    for (int i = 0; i < bars; i++) {
        int v = cpu_hist[(cpu_n - 1 - i) % 32], hh = v * (gh - 2) / 100;
        if (hh < 1) hh = 1;
        gfx_fill(&scr, gx + gw - (i + 1) * bw, gy + gh - 1 - hh, bw - 1, hh, v > 70 ? RGB(255, 95, 87) : RGB(52, 199, 89));
    }
    uint64_t tot = cached_mem_tot, used = cached_mem_tot - cached_mem_free;
    if (!tot) {
        struct lum_sysinfo si;
        sysinfo(&si);
        tot = cached_mem_tot = si.mem_total;
        cached_mem_free = si.mem_free;
        used = tot - cached_mem_free;
    }
    uint64_t mb = 1024 * 1024;
    snprintf(a, sizeof a, "%lu", used / mb);
    snprintf(b, sizeof b, "%lu", tot / mb);
    snprintf(t, sizeof t, _("Bellek %s / %s MB"), a, b);
    gfx_text(&scr, r.x + 16, r.y + 80, t, RGB(200, 200, 210));
    gfx_round_blend(&scr, gx, r.y + 98, gw, 6, 3, RGB(255, 255, 255), 35);
    gfx_round(&scr, gx, r.y + 98, (int)((uint64_t)gw * used / (tot ? tot : 1)), 6, 3, RGB(10, 132, 255));
}

static void draw_widgets(void) {
    if (!widgets_on) return;
    int y, mo, d, h, mi, wd;
    uint64_t now = local_now();
    civil(now, &y, &mo, &d, &h, &mi, &wd);
    rect_t r0 = widget_rect(0), r1 = widget_rect(1), r2 = widget_rect(2);
    if (!rect_empty(rect_intersect(r0, scr.clip))) draw_clock_widget(r0, h, mi, (int)(now % 60));
    if (!rect_empty(rect_intersect(r1, scr.clip))) draw_calendar_widget(r1, y, mo, d, wd);
    if (!rect_empty(rect_intersect(r2, scr.clip))) draw_system_widget(r2);
}

static void draw_spotlight(void) {
    if (!spot.open) return;
    rect_t r = spot_rect();
    gfx_round_blend(&scr, r.x + 3, r.y + 8, r.w, r.h, 14, 0, 60);
    gfx_round(&scr, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 14, th.menu_border);
    gfx_round_blend(&scr, r.x, r.y, r.w, r.h, 13, th.menu_bg, 245);
    gfx_circle(&scr, r.x + 26, r.y + 23, 8, RGB(120, 120, 125));
    gfx_circle(&scr, r.x + 26, r.y + 23, 6, th.menu_bg);
    gfx_line(&scr, r.x + 31, r.y + 29, r.x + 36, r.y + 34, RGB(120, 120, 125));
    if (spot.q[0]) {
        int w = gfx_text_scaled(&scr, r.x + 48, r.y + 10, spot.q, th.menu_text, 2) / 1;
        gfx_fill(&scr, r.x + 50 + w, r.y + 10, 2, 32, accent);
    } else {
        gfx_text_scaled(&scr, r.x + 48, r.y + 10, _("Uygulama ara"), th.menu_dim, 2);
        gfx_fill(&scr, r.x + 48, r.y + 10, 2, 32, accent);
    }
    if (spot.n) gfx_fill(&scr, r.x, r.y + 50, r.w, 1, th.menu_sep);
    for (int i = 0; i < spot.n; i++) {
        int y = r.y + 52 + i * 34;
        if (i == spot.sel) gfx_round(&scr, r.x + 6, y + 1, r.w - 12, 32, 6, accent);
        draw_app_icon(spot.res[i], r.x + 14, y + 5, 24);
        gfx_text(&scr, r.x + 48, y + 9, _(apps[spot.res[i]].label), i == spot.sel ? RGB(255, 255, 255) : th.menu_text);
    }
}

static void draw_arrow_cursor(void) {
    /* Yumusak golgeli ve kenar yumusatmali macOS ok imleci */
    static const uint8_t cur_map[20][14] = {
        {2,2,0,0,0,0,0,0,0,0,0,0,0,0},
        {2,3,2,0,0,0,0,0,0,0,0,0,0,0},
        {2,3,3,2,0,0,0,0,0,0,0,0,0,0},
        {2,3,3,3,2,0,0,0,0,0,0,0,0,0},
        {2,3,3,3,3,2,0,0,0,0,0,0,0,0},
        {2,3,3,3,3,3,2,0,0,0,0,0,0,0},
        {2,3,3,3,3,3,3,2,0,0,0,0,0,0},
        {2,3,3,3,3,3,3,3,2,0,0,0,0,0},
        {2,3,3,3,3,3,3,3,3,2,0,0,0,0},
        {2,3,3,3,3,3,3,3,3,3,2,0,0,0},
        {2,3,3,3,3,3,3,3,3,3,3,2,0,0},
        {2,3,3,3,3,3,3,2,2,2,2,2,1,0},
        {2,3,3,3,2,3,3,2,1,0,0,0,0,0},
        {2,3,3,2,2,2,3,3,2,0,0,0,0,0},
        {2,3,2,1,0,2,3,3,2,1,0,0,0,0},
        {2,2,1,0,0,0,2,3,3,2,0,0,0,0},
        {2,1,0,0,0,0,2,3,3,2,1,0,0,0},
        {0,0,0,0,0,0,0,2,3,3,2,0,0,0},
        {0,0,0,0,0,0,0,1,2,2,1,0,0,0},
        {0,0,0,0,0,0,0,0,1,1,0,0,0,0},
    };
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 14; x++) {
            uint8_t v = cur_map[y][x];
            if (!v) continue;
            if (v >= 2 && rect_contains(scr.clip, cur_x + x + 1, cur_y + y + 2))
                backbuf[(cur_y + y + 2) * W + (cur_x + x + 1)] = gfx_mix(backbuf[(cur_y + y + 2) * W + (cur_x + x + 1)], 0, 55);
        }
    }
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 14; x++) {
            uint8_t v = cur_map[y][x];
            if (!v || !rect_contains(scr.clip, cur_x + x, cur_y + y)) continue;
            uint32_t *dst = &backbuf[(cur_y + y) * W + (cur_x + x)];
            if (v == 3) *dst = RGB(255, 255, 255);
            else if (v == 2) *dst = gfx_mix(*dst, RGB(15, 15, 18), 235);
            else *dst = gfx_mix(*dst, RGB(0, 0, 0), 95);
        }
    }
}

static void draw_resize_cursor(void) {
    int x0 = cur_x - 7, y0 = cur_y - 7;
    for (int i = 3; i < 12; i++) {
        put_px(x0 + i + 1, y0 + i, 0);
        put_px(x0 + i, y0 + i + 1, 0);
        put_px(x0 + i, y0 + i, RGB(255, 255, 255));
    }
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 6 - i; j++) {
            uint32_t c = (i == 0 || j == 0 || i + j == 5) ? 0 : RGB(255, 255, 255);
            put_px(x0 + i, y0 + j, c);
            put_px(x0 + 14 - i, y0 + 14 - j, c);
        }
}

static void draw_cursor(void) {
    if (cursor_resize) draw_resize_cursor();
    else draw_arrow_cursor();
}

static int splash_logo_a = 255;                 /* acilis programi yoksa logo burada belirir */
static void draw_splash(void) { acilis_kare(&scr, W, H, uptime_ms(), splash_logo_a, 255, 0); }

/* ---- giris ekrani: kullanici kartlari, "Diger kullanici" (or. root), parola, guc dugmeleri */
static char login_name[32];                 /* "Diger kullanici": yazilan kullanici adi */
static int login_field;                     /* 0 parola, 1 kullanici adi */
static int login_hover = -1;                /* imlecin uzerindeki kart / dugme */
static uint64_t login_shake_t0;
static uint32_t *face_img[16];              /* ~/.face (kare, FACE_PX) */
#define FACE_PX 128

static bool login_other(void) { return !in_session && sel_user >= nusers; }
static int login_cards(void) { return in_session ? 1 : nusers + 1; }
static int login_gap(void) { int n = login_cards(), g = 150; if (n * g > W - 80) g = (W - 80) / n; return g; }
static int login_cy(void) { return H / 2 - 20; }
static int login_cx(int i) { int n = login_cards(); return W / 2 - (n - 1) * login_gap() / 2 + i * login_gap(); }
static int login_shake(void) {
    if (!login_shake_t0) return 0;
    uint64_t t = ticks() - login_shake_t0;
    if (t >= 40) { login_shake_t0 = 0; return 0; }
    int amp = 14 * (40 - (int)t) / 40;
    return (t / 3) % 2 ? amp : -amp;
}
static rect_t login_field_rect(int which) {         /* which 0: parola, 1: kullanici adi */
    int y = login_cy() + 138;
    if (login_other() && which == 0) y += 44;
    return rect_make(W / 2 - 140 + login_shake(), y, 280, 36);
}
static rect_t login_power_rect(int i) { return rect_make(W / 2 - 100 + i * 150 - 22, H - 104, 44, 44); }

static uint32_t avatar_color(const char *name) {
    static const uint32_t pal[8] = {RGB(10, 132, 255), RGB(191, 90, 242), RGB(255, 55, 95), RGB(255, 159, 10),
                                    RGB(48, 209, 88), RGB(100, 210, 255), RGB(94, 92, 230), RGB(255, 105, 180)};
    uint32_t h = 5381;
    for (const char *p = name; *p; p++) h = h * 33 + (uint8_t)*p;
    return pal[h % 8];
}

static void load_faces(void) {
    for (int i = 0; i < 16; i++) { free(face_img[i]); face_img[i] = 0; }
    for (int i = 0; i < nusers && i < 16; i++) {
        char p[96];
        snprintf(p, sizeof p, "%s/.face", users[i].home);
        struct lum_stat st;
        if (stat(p, &st) < 0 || st.size > 4 * 1024 * 1024) continue;
        struct image_info inf;
        uint32_t *img = codec_load_image(p, &inf, 0);
        if (!img) continue;
        uint32_t *sq = malloc(FACE_PX * FACE_PX * 4);
        if (sq) {                                       /* kareye kirp + olcekle */
            int side = inf.width < inf.height ? inf.width : inf.height;
            int dw = inf.width * FACE_PX / side, dh = inf.height * FACE_PX / side;
            codec_blit_bilinear(sq, FACE_PX, 0, 0, FACE_PX, FACE_PX, (FACE_PX - dw) / 2, (FACE_PX - dh) / 2, dw, dh,
                                img, inf.width, inf.height);
            face_img[i] = sq;
        }
        free(img);
    }
}

/* yuvarlak profil resmi: ~/.face ya da renkli zemin + bas harfler; ui < 0: "Diger kullanici" */
static void draw_avatar(int cx, int cy, int r, int ui, const struct user *u, bool dim) {
    uint32_t base = ui == -1 ? RGB(110, 110, 122) : avatar_color(u->name);
    uint32_t top = gfx_mix(base, RGB(255, 255, 255), 70), bot = gfx_mix(base, RGB(0, 0, 0), 40);
    uint32_t *face = ui >= 0 && ui < 16 ? face_img[ui] : 0;
    for (int dy = -r; dy <= r; dy++) {
        int y = cy + dy;
        if (y < scr.clip.y || y >= scr.clip.y + scr.clip.h) continue;
        for (int dx = -r; dx <= r; dx++) {
            int x = cx + dx, d2 = dx * dx + dy * dy;
            if (d2 > r * r || x < scr.clip.x || x >= scr.clip.x + scr.clip.w) continue;
            uint32_t c;
            if (face) c = face[((dy + r) * (FACE_PX - 1) / (2 * r)) * FACE_PX + (dx + r) * (FACE_PX - 1) / (2 * r)];
            else c = gfx_mix(top, bot, (dy + r) * 255 / (2 * r));
            if (dim) c = gfx_mix(c, RGB(40, 40, 50), 90);
            int edge = r * r - d2;                      /* kenar yumusatma */
            uint32_t *px = &backbuf[(size_t)y * W + x];
            *px = edge < 2 * r ? gfx_mix(*px, c, 255 * edge / (2 * r)) : c;
        }
    }
    if (face) return;
    char ini[8] = "";
    if (ui == -1) {                                     /* kisi silueti */
        gfx_circle(&scr, cx, cy - r / 5, r / 3, RGB(235, 235, 240));
        for (int dy = 0; dy < r / 2; dy++) {
            int hw = r / 2 + dy / 3;
            int y = cy + r / 5 + 4 + dy;
            for (int dx = -hw; dx <= hw; dx++)
                if ((dx * dx + (y - cy) * (y - cy)) < (r - 3) * (r - 3)) put_px(cx + dx, y, RGB(235, 235, 240));
        }
        return;
    }
    const char *nm = u->full[0] ? u->full : u->name;
    const char *sp = strchr(nm, ' ');
    ini[0] = nm[0];
    if (sp && sp[1]) ini[1] = sp[1];
    for (int k = 0; ini[k]; k++) {
        if (ini[k] >= 'a' && ini[k] <= 'z') ini[k] -= 32;
        if ((uint8_t)ini[k] >= 0x80) ini[k] = '?';
    }
    int sc = r >= 50 ? 3 : 2;
    gfx_text_scaled(&scr, cx - gfx_text_width_scaled(ini, sc) / 2, cy - 8 * sc, ini, RGB(255, 255, 255), sc);
}

static void draw_field(rect_t f, const char *text, bool secret, const char *placeholder, bool focus, bool arrow) {
    gfx_round_blend(&scr, f.x, f.y, f.w, f.h, f.h / 2, RGB(255, 255, 255), focus ? 80 : 50);
    if (focus) {
        gfx_round_blend(&scr, f.x - 2, f.y - 2, f.w + 4, f.h + 4, f.h / 2 + 2, accent, 60);
        gfx_round_blend(&scr, f.x, f.y, f.w, f.h, f.h / 2, RGB(255, 255, 255), 70);
    }
    int tx = f.x + 18, ty = f.y + (f.h - 16) / 2;
    char shown[100];
    int k = 0;
    if (secret) for (int i = 0, n = utf8_len(text); i < n && k < 90; i++) k += utf8_encode(0x2022, shown + k);
    else k = snprintf(shown, sizeof shown, "%s", text);
    shown[k] = '\0';
    if (shown[0]) {
        int tw = gfx_text(&scr, tx, ty, shown, RGB(255, 255, 255));
        if (focus) gfx_fill(&scr, tx + tw + 1, ty - 1, 2, 18, RGB(255, 255, 255));
    } else {
        if (focus) gfx_fill(&scr, tx, ty - 1, 2, 18, RGB(255, 255, 255));
        gfx_text(&scr, tx + (focus ? 6 : 0), ty, placeholder, RGB(215, 215, 225));
    }
    if (arrow) {
        int ax = f.x + f.w - f.h / 2, ay = f.y + f.h / 2;
        gfx_circle(&scr, ax, ay, f.h / 2 - 5, RGB(255, 255, 255));
        for (int i = 0; i < 6; i++) {                   /* sag ok */
            gfx_fill(&scr, ax - 5, ay - 1, 9, 2, RGB(70, 70, 82));
            gfx_fill(&scr, ax + 3 - i, ay - 1 - i, 2, 2, RGB(70, 70, 82));
            gfx_fill(&scr, ax + 3 - i, ay + i - 1, 2, 2, RGB(70, 70, 82));
        }
    }
}

static void draw_power_btn(int i, bool hover) {
    rect_t b = login_power_rect(i);
    int cx = b.x + 22, cy = b.y + 22;
    gfx_circle(&scr, cx, cy, 22, gfx_mix(RGB(60, 60, 70), RGB(255, 255, 255), hover ? 110 : 60));
    uint32_t ink = RGB(255, 255, 255), bg = gfx_mix(RGB(60, 60, 70), RGB(255, 255, 255), hover ? 110 : 60);
    gfx_circle(&scr, cx, cy, 10, ink);
    gfx_circle(&scr, cx, cy, 8, bg);
    if (i) {                                            /* guc simgesi: ustte bosluk + cizgi */
        gfx_fill(&scr, cx - 4, cy - 11, 9, 7, bg);
        gfx_fill(&scr, cx - 1, cy - 13, 3, 11, ink);
    } else {                                            /* yeniden baslat: ok ucu */
        gfx_fill(&scr, cx + 2, cy - 11, 9, 8, bg);
        for (int k = 0; k < 6; k++) gfx_fill(&scr, cx + 2 + k, cy - 13 + k, 6 - k, 1, ink);
        gfx_fill(&scr, cx + 2, cy - 13, 1, 7, ink);
    }
    static const char *lbl[2] = {N_("Yeniden Başlat"), N_("Sistemi Kapat")};
    gfx_text(&scr, cx - gfx_text_width(_(lbl[i])) / 2, b.y + 52, _(lbl[i]), RGB(235, 235, 242));
}

static void draw_login(void) {
    draw_blur_bg(80);
    int y, mo, d, h, mi, wd;
    civil(local_now(), &y, &mo, &d, &h, &mi, &wd);
    char t[64];
    snprintf(t, sizeof t, "%s %d %s", _(day_long[wd]), d, _(mon_long[mo]));
    int top = H / 2 - 300 > 36 ? H / 2 - 300 : 36;
    gfx_text_scaled(&scr, (W - gfx_text_width_scaled(t, 2)) / 2, top, t, RGB(235, 235, 242), 2);
    snprintf(t, sizeof t, "%02d:%02d", h, mi);
    gfx_text_scaled(&scr, (W - gfx_text_width_scaled(t, 7)) / 2, top + 38, t, RGB(255, 255, 255), 7);

    int n = login_cards(), cy = login_cy(), sh = login_shake();
    for (int i = 0; i < n; i++) {
        bool other = !in_session && i == nusers;
        struct user *u = in_session ? &session : other ? 0 : &users[i];
        bool sel = in_session || i == sel_user;
        int cx = login_cx(i) + (sel ? sh : 0), r = sel ? 56 : 40;
        if (sel) {
            gfx_circle(&scr, cx, cy, r + 4, RGB(255, 255, 255));
            gfx_circle(&scr, cx, cy, r + 2, gfx_mix(RGB(255, 255, 255), RGB(0, 0, 0), 40));
        } else if (i == login_hover) gfx_circle(&scr, cx, cy, r + 3, gfx_mix(RGB(255, 255, 255), RGB(0, 0, 0), 110));
        int fi = i;
        if (in_session) { fi = -2; for (int k = 0; k < nusers; k++) if (users[k].uid == session.uid) fi = k; }
        draw_avatar(cx, cy, r, other ? -1 : fi, u ? u : &session, !sel && i != login_hover);
        const char *nm = other ? _("Diğer Kullanıcı") : (u->full[0] ? u->full : u->name);
        if (sel) {
            gfx_text_scaled(&scr, cx - gfx_text_width_scaled(nm, 2) / 2, cy + r + 8, nm, RGB(255, 255, 255), 2);
            const char *sub = other ? _("Kullanıcı adı ile giriş") : in_session ? _("Ekran kilitli") :
                              u->uid == 0 ? _("Sistem yöneticisi (root)") : u->admin ? _("Yönetici") : _("Standart kullanıcı");
            gfx_text(&scr, cx - gfx_text_width(sub) / 2, cy + r + 44, sub, RGB(210, 210, 222));
        } else {
            gfx_text_bold(&scr, cx - gfx_text_width_bold(nm) / 2 + 1, cy + r + 11, nm, RGB(0, 0, 0));
            gfx_text_bold(&scr, cx - gfx_text_width_bold(nm) / 2, cy + r + 10, nm, RGB(225, 225, 232));
        }
    }
    bool other = login_other();
    if (other) draw_field(login_field_rect(1), login_name, false, _("Kullanıcı adı"), login_field == 1, false);
    draw_field(login_field_rect(0), login_pw, true, login_need_pw || other ? _("Parola") : _("Giriş için Enter"),
               !other || login_field == 0, true);
    rect_t f = login_field_rect(0);
    if (login_msg[0]) {
        gfx_round_blend(&scr, W / 2 - gfx_text_width(login_msg) / 2 - 12, f.y + 46, gfx_text_width(login_msg) + 24, 26, 13,
                        RGB(200, 40, 40), 150);
        gfx_text(&scr, W / 2 - gfx_text_width(login_msg) / 2, f.y + 51, login_msg, RGB(255, 255, 255));
    } else if (!in_session && n > 1) {
        const char *hint = other ? _("Tab: alan değiştir  •  ← →: kullanıcı seç") : _("← →: kullanıcı seç");
        gfx_text(&scr, W / 2 - gfx_text_width(hint) / 2, f.y + 52, hint, RGB(200, 200, 212));
    }
    for (int i = 0; i < 2; i++) draw_power_btn(i, login_hover == 100 + i);
    char bl[64];
    snprintf(bl, sizeof bl, "LumanovOS " LUM_VERSION "%s", live_mode ? _("  •  canlı mod") : "");
    gfx_text(&scr, 18, H - 30, bl, RGB(205, 205, 215));
    snprintf(bl, sizeof bl, "%s  •  %s", cfg.host[0] ? cfg.host : "lumanov", cfg.kbd_us ? "US" : "TR-Q");
    gfx_text(&scr, W - 18 - gfx_text_width(bl), H - 30, bl, RGB(205, 205, 215));
}

/* kapanis: masaustu kararir (0-500 ms), logo + halka + yazi (uygulamalar kapanir, diske yazilir),
 * sonra her sey solar ve makine kapanir (power_tick) */
static uint64_t power_t0;
static int power_stage;
static void draw_power(void) {
    uint64_t e = uptime_ms() - power_t0;
    if (e < 500 && fadebuf) {
        int a = (int)(e * 255 / 500);
        for (int y = scr.clip.y; y < scr.clip.y + scr.clip.h; y++) {
            uint32_t *d = backbuf + (size_t)y * W, *sp = fadebuf + (size_t)y * W;
            for (int x = scr.clip.x; x < scr.clip.x + scr.clip.w; x++) d[x] = gfx_mix(sp[x], 0, a);
        }
        return;
    }
    int logo_a = e < 900 ? (int)((e - 500) * 255 / 400) : 255;
    int all_a = e < 2300 ? 255 : e < 2800 ? (int)(255 - (e - 2300) * 255 / 500) : 0;
    acilis_kare(&scr, W, H, uptime_ms(), logo_a, all_a, power_action == 1 ? _("Yeniden başlatılıyor…") : _("Kapatılıyor…"));
}

/* ------------------------------------------------------------ bildirimler */
static rect_t note_rect(int i) {
    return rect_make(W - NOTE_W - 12, MENU_H + 10 + i * (NOTE_H + 10), NOTE_W, NOTE_H);
}

static rect_t note_area(void) {
    return rect_make(W - NOTE_W - 40, MENU_H + 4, NOTE_W + 40, MAX_NOTES * (NOTE_H + 10) + 20);
}

/* 0..1024 arasi "ease-out" (yavaslayarak biten) egri */
static int ease(uint64_t t, int dur) {
    if ((int)t >= dur) return 1024;
    int p = 1024 - (int)t * 1024 / dur;
    return 1024 - p * p / 1024 * p / 1024;
}

static void note_geom(int i, int *dx, int *alpha) {
    struct note *n = &notes[i];
    uint64_t now = ticks();
    int e = ease(now - n->t0, T_NOTE_IN);
    *dx = (1024 - e) * (NOTE_W + 20) / 1024;
    *alpha = 255;
    if (n->closing) {
        int k = (int)(now - n->t_close);
        *alpha = k >= T_NOTE_OUT ? 0 : 255 - 255 * k / T_NOTE_OUT;
    }
}

/* metni en fazla iki satira sar (UTF-8 bayt sinirlarina dikkat ederek) */
static void wrap2(const char *s, int maxw, char *l1, char *l2, size_t n) {
    l1[0] = l2[0] = '\0';
    size_t len = strlen(s), cut = len, last_sp = 0;
    char tmp[160];
    for (size_t i = 1; i <= len && i < sizeof tmp; i++) {
        if ((s[i] & 0xC0) == 0x80) continue;
        memcpy(tmp, s, i);
        tmp[i] = '\0';
        if (s[i - 1] == ' ') last_sp = i;
        if (gfx_text_width(tmp) > maxw) { cut = last_sp ? last_sp : i - 1; break; }
    }
    size_t k = cut < n - 1 ? cut : n - 1;
    memcpy(l1, s, k);
    l1[k] = '\0';
    if (cut >= len) return;
    strlcpy(l2, s + cut, n);
    if (gfx_text_width(l2) <= maxw) return;
    size_t m = strlen(l2);                      /* sigmayan ikinci satir: "…" ile kisalt */
    while (m > 0) {
        do m--; while (m && (l2[m] & 0xC0) == 0x80);
        strlcpy(l2 + m, "…", n - m);
        if (gfx_text_width(l2) <= maxw) return;
    }
}

static void draw_notes(void) {
    if (rect_empty(rect_intersect(note_area(), scr.clip))) return;
    for (int i = 0; i < MAX_NOTES; i++) {
        if (!notes[i].used) continue;
        int dx, a;
        note_geom(i, &dx, &a);
        if (a <= 0) continue;
        rect_t r = note_rect(i);
        r.x += dx;
        gfx_round_blend(&scr, r.x + 2, r.y + 5, r.w, r.h, 14, 0, a * 45 / 255);
        gfx_round_blend(&scr, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 14, th.note_border, a * 200 / 255);
        gfx_round_blend(&scr, r.x, r.y, r.w, r.h, 13, th.note_bg, a * 240 / 255);
        if (a < 200) continue;                          /* solarken sadece kart */
        int ic = notes[i].icon;
        if (ic >= 0) gfx_icon(&scr, r.x + 12, r.y + 16, 40, ic);
        else {
            gfx_round(&scr, r.x + 12, r.y + 16, 40, 40, 10, RGB(28, 28, 30));
            gfx_text_scaled(&scr, r.x + 24, r.y + 20, "L", RGB(255, 255, 255), 2);
        }
        canvas_t save = scr;
        gfx_clip(&scr, rect_intersect(scr.clip, rect_make(r.x + 62, r.y, r.w - 70, r.h)));
        gfx_text_bold(&scr, r.x + 64, r.y + 10, notes[i].title, th.note_text);
        gfx_text(&scr, r.x + r.w - 46, r.y + 10, _("şimdi"), RGB(150, 150, 155));
        char l1[128], l2[128];
        wrap2(notes[i].body, r.w - 80, l1, l2, sizeof l1);
        gfx_text(&scr, r.x + 64, r.y + 30, l1, th.note_body);
        gfx_text(&scr, r.x + 64, r.y + 48, l2, th.note_body);
        scr = save;
    }
}

void wm_notify(const char *title, const char *body, int icon) {
    if (!active || !cfg.notif || cfg.dnd) return;
    if (cfg.notif_sound) sound_play(cfg.alert);
    int slot = -1;
    for (int i = 0; i < MAX_NOTES; i++) if (!notes[i].used) { slot = i; break; }
    if (slot < 0) {                                     /* en eskisini kaydir */
        for (int i = 0; i < MAX_NOTES - 1; i++) notes[i] = notes[i + 1];
        slot = MAX_NOTES - 1;
    }
    struct note *n = &notes[slot];
    memset(n, 0, sizeof *n);
    n->used = true;
    strlcpy(n->title, title, sizeof n->title);
    strlcpy(n->body, body, sizeof n->body);
    n->icon = icon >= 0 && icon <= ICON_BROWSER ? icon : -1;
    n->t0 = ticks();
    add_dirty(note_area());
    wake();
}

void wm_app_crashed(const char *name, const char *reason) {
    char t[64], b[128];
    const char *label = name;
    for (int i = 0; i < APP_N; i++) if (!strcmp(name, apps[i].proc)) label = _(apps[i].label);
    snprintf(t, sizeof t, _("%s çöktü"), label);
    snprintf(b, sizeof b, _("%s nedeniyle kapatıldı. Sistem etkilenmedi."), reason);
    wm_notify(t, b, ICON_MONITOR);
}

/* ------------------------------------------------------------ animasyon cizimi */
static int lerp(int a, int b, int e) { return a + (b - a) * e / 1024; }

static rect_t lerp_rect(rect_t a, rect_t b, int e) {
    return rect_make(lerp(a.x, b.x, e), lerp(a.y, b.y, e), lerp(a.w, b.w, e), lerp(a.h, b.h, e));
}

static rect_t dock_target(struct window *w) {
    dock_layout();
    for (int i = 0; i < DOCK_APPS; i++)
        if (dock_apps[i] >= 0 && win_matches_app(w, dock_apps[i])) return dock_item(i);
    rect_t d = dock_rect();
    return rect_make(d.x + d.w / 2 - 24, d.y + 10, 48, 48);
}

static rect_t anim_rect(struct window *w, int *alpha) {
    rect_t f = frame_rect(w);
    uint64_t t = ticks() - w->anim_t0;
    int e;
    switch (w->anim) {
    case AN_OPEN: {
        e = ease(t, T_OPEN);
        int s = 870 + 154 * e / 1024;                   /* %85 -> %100 */
        int nw = f.w * s / 1024, nh = f.h * s / 1024;
        *alpha = 255 * e / 1024;
        return rect_make(f.x + (f.w - nw) / 2, f.y + (f.h - nh) / 2 + (1024 - e) * 12 / 1024, nw, nh);
    }
    case AN_MIN: {
        e = ease(t, T_MIN);
        rect_t d = dock_target(w);
        int k = f.h * d.w / (f.w ? f.w : 1);            /* oran korunsun */
        d = rect_make(d.x, d.y + d.h - k, d.w, k);
        *alpha = 255 - 200 * e / 1024;
        return lerp_rect(f, d, e);
    }
    default: {
        e = ease(t, T_RESTORE);
        rect_t d = dock_target(w);
        int k = f.h * d.w / (f.w ? f.w : 1);
        d = rect_make(d.x, d.y + d.h - k, d.w, k);
        *alpha = 55 + 200 * e / 1024;
        return lerp_rect(d, f, e);
    }
    }
}

/* kaynak goruntuyu (sw x sh, pitch) hedef dikdortgene olcekleyerek, saydam karistir */
static void blit_scaled(const uint32_t *src, int sw, int sh, int pitch, rect_t dst, int alpha) {
    if (dst.w <= 0 || dst.h <= 0 || alpha <= 0) return;
    rect_t c = rect_intersect(dst, scr.clip);
    if (rect_empty(c)) return;
    int step = (sw << 16) / dst.w;
    for (int y = c.y; y < c.y + c.h; y++) {
        int sy = (y - dst.y) * sh / dst.h;
        const uint32_t *s = src + (size_t)sy * pitch;
        uint32_t *d = backbuf + (size_t)y * W;
        int sxf = (c.x - dst.x) * step;
        for (int x = c.x; x < c.x + c.w; x++, sxf += step) {
            uint32_t p = s[sxf >> 16];
            if (p == ANIM_KEY) continue;
            d[x] = alpha >= 255 ? p : gfx_mix(d[x], p, alpha);
        }
    }
}

/* pencere cercevesini (golgesiz) animbuf'ta kendi yerine ciz; ekrandaki kismini dondur */
static rect_t render_frame(int wi) {
    struct window *w = &wins[wi];
    rect_t f = rect_intersect(frame_rect(w), rect_make(0, 0, W, H));
    canvas_t save = scr;
    rect_t sd = dirty;
    scr = animc;
    gfx_clip(&scr, f);
    dirty = f;
    gfx_fill(&scr, f.x, f.y, f.w, f.h, ANIM_KEY);
    no_shadow = true;
    draw_window(wi);
    no_shadow = false;
    scr = save;
    dirty = sd;
    return f;
}

static void draw_anim_window(int wi) {
    struct window *w = &wins[wi];
    int a;
    rect_t dr = anim_rect(w, &a);
    rect_t full = frame_rect(w);
    if (rect_empty(rect_intersect(rect_make(dr.x - 20, dr.y - 20, dr.w + 40, dr.h + 40), scr.clip))) return;
    rect_t f = render_frame(wi);
    if (rect_empty(f) || full.w <= 0 || full.h <= 0) return;
    /* ekran disinda kalan kisim varsa hedefi de ayni oranda kirp */
    rect_t d = rect_make(dr.x + (f.x - full.x) * dr.w / full.w, dr.y + (f.y - full.y) * dr.h / full.h,
                         f.w * dr.w / full.w, f.h * dr.h / full.h);
    gfx_round_blend(&scr, d.x - 4, d.y + 2, d.w + 8, d.h + 8, 12, 0, a * 30 / 255);
    blit_scaled(animbuf + (size_t)f.y * W + f.x, f.w, f.h, W, d, a);
}

static rect_t ghost_rect(struct ghost *g, int *alpha) {
    int e = ease(ticks() - g->t0, T_CLOSE);
    int s = 1024 - 120 * e / 1024;
    int nw = g->r.w * s / 1024, nh = g->r.h * s / 1024;
    *alpha = 255 - 255 * e / 1024;
    return rect_make(g->r.x + (g->r.w - nw) / 2, g->r.y + (g->r.h - nh) / 2, nw, nh);
}

static void draw_ghosts(void) {
    for (int i = 0; i < (int)ARRAY_SIZE(ghosts); i++) {
        struct ghost *g = &ghosts[i];
        if (!g->used) continue;
        int a;
        rect_t d = ghost_rect(g, &a);
        blit_scaled(g->buf, g->r.w, g->r.h, g->r.w, d, a);
    }
}

/* kapanan pencerenin goruntusunu sakla */
static void make_ghost(int wi) {
    if (!animbuf || !cfg.anim || wins[wi].minimized || state != ST_DESKTOP) return;
    struct ghost *g = 0;
    for (int i = 0; i < (int)ARRAY_SIZE(ghosts); i++) if (!ghosts[i].used) { g = &ghosts[i]; break; }
    if (!g) return;
    rect_t f = render_frame(wi);
    if (rect_empty(f)) return;
    size_t pages = ALIGN_UP((uint64_t)f.w * f.h * 4, PAGE_SIZE) / PAGE_SIZE;
    uint32_t *buf = malloc(pages * PAGE_SIZE);
    if (!buf) return;
    for (int y = 0; y < f.h; y++) memcpy(buf + (size_t)y * f.w, animbuf + (size_t)(f.y + y) * W + f.x, (size_t)f.w * 4);
    g->used = true;
    g->buf = buf;
    g->pages = pages;
    g->r = f;
    g->last = f;
    g->t0 = ticks();
}

static void draw_band(void) {
    if (!band_on || rect_empty(band)) return;
    gfx_blend(&scr, band.x, band.y, band.w, band.h, accent, 45);
    gfx_blend(&scr, band.x, band.y, band.w, 1, accent, 170);
    gfx_blend(&scr, band.x, band.y + band.h - 1, band.w, 1, accent, 170);
    gfx_blend(&scr, band.x, band.y + 1, 1, band.h - 2, accent, 170);
    gfx_blend(&scr, band.x + band.w - 1, band.y + 1, 1, band.h - 2, accent, 170);
}

/* arka tampondan ekrana (24 bit ekranlarda donusturerek) */
static void present(int x, int y, int w, int h) {
    for (int r = y; r < y + h; r++) {
        const uint32_t *src = backbuf + (size_t)r * W + x;
        uint8_t *d = fbmem + (size_t)r * fbi.pitch + (size_t)x * (fbi.bpp / 8);
        if (fbi.bpp == 32) memcpy(d, src, (size_t)w * 4);
        else for (int i = 0; i < w; i++) { uint32_t p = src[i]; d[0] = (uint8_t)p; d[1] = (uint8_t)(p >> 8); d[2] = (uint8_t)(p >> 16); d += 3; }
    }
    fb_damage(x, y, w, h);
}

static void compose(void) {
    if (!has_dirty) return;
    rect_t r = dirty;
    has_dirty = false;
    gfx_clip(&scr, r);
    dirty = r;                      /* draw_window kirpmayi buna geri yukler */
    if (state == ST_DESKTOP) {
        for (int y = r.y; y < r.y + r.h; y++)
            memcpy(backbuf + y * W + r.x, wallpaper + y * W + r.x, (size_t)r.w * 4);
        draw_widgets();
        draw_desk_icons();
        draw_band();
        for (int k = 0; k < nz; k++) {
            int wi = zorder[k];
            if (wins[wi].anim) draw_anim_window(wi);
            else if (!wins[wi].minimized) draw_window(wi);
        }
        draw_ghosts();
        draw_dock();
        draw_menubar();
        draw_menu();
        draw_spotlight();
        draw_drawer();
        draw_notes();
        draw_cursor();
    } else if (state == ST_LOGIN) {
        draw_login();
        draw_arrow_cursor();
    } else if (state == ST_SPLASH) {
        draw_splash();
    } else {
        draw_power();
    }
    if (fading && fadebuf) {                    /* onceki ekran solarak kaybolur */
        int a = 255 - 255 * ease(ticks() - fade_t0, T_FADE) / 1024;
        if (a > 0)
            for (int y = r.y; y < r.y + r.h; y++) {
                uint32_t *d = backbuf + (size_t)y * W, *s = fadebuf + (size_t)y * W;
                for (int x = r.x; x < r.x + r.w; x++) d[x] = gfx_mix(d[x], s[x], a);
            }
    }
    if (cfg.night) {                            /* gece isigi: maviyi azalt, sicak ton */
        int gk = 1000 - 120 * cfg.night_warm / 100, bk = 1000 - 480 * cfg.night_warm / 100;
        for (int y = r.y; y < r.y + r.h; y++) {
            uint32_t *d = backbuf + (size_t)y * W;
            for (int x = r.x; x < r.x + r.w; x++) {
                uint32_t p = d[x];
                d[x] = (p & 0xFF0000) | (((p >> 8 & 0xFF) * (uint32_t)gk / 1000) << 8) | ((p & 0xFF) * (uint32_t)bk / 1000);
            }
        }
    }
    present(r.x, r.y, r.w, r.h);
}

/* ekran durumu degisirken (giris -> masaustu, kilit) yumusak gecis */
static void start_fade(void) {
    if (!fadebuf || !cfg.anim) { dirty_all(); return; }
    memcpy(fadebuf, backbuf, (size_t)W * H * 4);
    fade_t0 = ticks();
    fading = true;
    dirty_all();
}

/* Her dongude: animasyonlari ilerlet, ilgili bolgeleri kirlet.
 * Dondurdugu deger: hala suren animasyon var mi (varsa 10 ms'de bir uyan) */
static bool anim_step(void) {
    bool busy = false;
    uint64_t now = ticks();
    if (drawer.open && cfg.anim && now - drawer.t0 <= 20) { dirty_all(); busy = true; }
    if (state == ST_POWER || state == ST_SPLASH) { dirty_all(); busy = true; }
    if (state == ST_LOGIN && login_shake_t0) { dirty_all(); busy = true; if (now - login_shake_t0 >= 40) login_shake_t0 = 0; }
    if (fading) {
        if (now - fade_t0 >= T_FADE) fading = false;
        dirty_all();
        busy = true;
    }
    for (int i = 0; i < MAX_WIN; i++) {
        struct window *w = &wins[i];
        if (!w->used || !w->anim) continue;
        int a;
        rect_t r = anim_rect(w, &a);
        rect_t u = rect_empty(w->anim_last) ? r : rect_union(r, w->anim_last);
        add_dirty(rect_make(u.x - 14, u.y - 10, u.w + 28, u.h + 24));
        w->anim_last = r;
        int dur = w->anim == AN_OPEN ? T_OPEN : w->anim == AN_MIN ? T_MIN : T_RESTORE;
        if (now - w->anim_t0 >= (uint64_t)dur) {
            w->anim = AN_NONE;
            add_dirty(frame_dirty(w));
            if (w->minimized) add_dirty(dock_area());
        }
        busy = true;
    }
    for (int i = 0; i < (int)ARRAY_SIZE(ghosts); i++) {
        struct ghost *g = &ghosts[i];
        if (!g->used) continue;
        int a;
        rect_t r = ghost_rect(g, &a);
        add_dirty(rect_union(r, g->last));
        g->last = r;
        if (now - g->t0 >= T_CLOSE) {
            add_dirty(g->r);
            free(g->buf);
            g->used = false;
        }
        busy = true;
    }
    /* dock buyuteci: imlec dock'a girince 0 -> 256 yumusakca */
    int target = cfg.dock_mag && state == ST_DESKTOP && !spot.open && menu.which == M_NONE && drag < 0 && rs_win < 0 &&
                 in_dock_band(cur_x, cur_y) ? 256 : 0;
    if (dock_mag != target) {
        dock_mag += dock_mag < target ? 48 : -48;
        if (dock_mag > 256) dock_mag = 256;
        if (dock_mag < 0) dock_mag = 0;
        add_dirty(dock_area());
        busy = true;
    }
    for (int i = 0; i < DOCK_APPS; i++) {
        if (!bounce_t0[i]) continue;
        uint64_t t = now - bounce_t0[i];
        /* pencere acildiysa ya da 3 sn gectiyse, zipla bittiginde dur */
        if ((dock_apps[i] >= 0 && app_running(dock_apps[i]) && t >= 25) || t >= 300) { if (t % 50 < 3) { bounce_t0[i] = 0; } }
        add_dirty(dock_area());
        busy = true;
    }
    for (int i = 0; i < MAX_NOTES; i++) {
        struct note *n = &notes[i];
        if (!n->used) continue;
        uint64_t t = now - n->t0;
        if (!n->closing && t >= T_NOTE_STAY) { n->closing = true; n->t_close = now; }
        if (t < T_NOTE_IN || n->closing) { add_dirty(note_area()); busy = true; }
        if (n->closing && now - n->t_close >= T_NOTE_OUT) {
            n->used = false;
            for (int k = i; k < MAX_NOTES - 1; k++) notes[k] = notes[k + 1];   /* yukari kaydir */
            notes[MAX_NOTES - 1].used = false;
            add_dirty(note_area());
            i--;
        }
    }
    return busy;
}

/* ------------------------------------------------------------ girdi: masaustu */
static int window_at(int x, int y, bool with_border) {
    for (int k = nz - 1; k >= 0; k--) {
        struct window *w = &wins[zorder[k]];
        if (w->minimized) continue;
        rect_t f = frame_rect(w);
        if (with_border && !w->popup) f = rect_make(f.x - 4, f.y, f.w + 8, f.h + 5);
        if (rect_contains(f, x, y)) return zorder[k];
    }
    return -1;
}

static int resize_zone(int wi, int x, int y) {
    struct window *w = &wins[wi];
    if (!w->resizable || w->zoomed) return 0;
    rect_t f = frame_rect(w);
    int z = 0;
    if (x >= f.x - 4 && x <= f.x + 4 && y > f.y + 8) z |= RZ_LEFT;
    if (x >= f.x + f.w - 5 && x < f.x + f.w + 4 && y > f.y + 8) z |= RZ_RIGHT;
    if (y >= f.y - 3 && y <= f.y + 4 && x > f.x + 74) z |= RZ_TOP;
    if (y >= f.y + f.h - 5 && y < f.y + f.h + 5 && x >= f.x - 4) z |= RZ_BOTTOM;
    return z;
}

static void refresh_login_pw(void) {
    struct user *cu = in_session ? &session : (nusers && sel_user < nusers) ? &users[sel_user] : 0;
    login_need_pw = !cu || !user_check_password(cu->name, "");
}

static void reload_users(void) {
    nusers = user_list(users, 16);
    if (sel_user > nusers) sel_user = 0;
    load_faces();
    refresh_login_pw();
}

static void login_fail(const char *msg) {
    login_pw[0] = '\0';
    strlcpy(login_msg, msg, sizeof login_msg);
    login_shake_t0 = ticks() | 1;
    sound_play(SOUND_ERROR);
    dirty_all();
}

static void login_as(struct user *u);
static void login_try(void) {
    struct user tmp, *u;
    if (in_session) u = &session;
    else if (login_other()) {
        if (!login_name[0]) { login_field = 1; login_fail(_("Kullanıcı adını yaz")); return; }
        if (user_by_name(login_name, &tmp) < 0) { login_fail(_("Kullanıcı adı ya da parola yanlış")); return; }
        u = &tmp;
    } else if (nusers) u = &users[sel_user];
    else return;
    if (user_locked(u->name)) {
        login_fail(u->uid == 0 ? _("root hesabı devre dışı (Ayarlar > Kullanıcılar)") : _("Bu hesap kilitli"));
        return;
    }
    if (!user_check_password(u->name, login_pw)) {
        login_fail(login_other() ? _("Kullanıcı adı ya da parola yanlış") : _("Parola yanlış, tekrar dene"));
        return;
    }
    login_as(u);
}

/* parola dogrulandi (ya da otomatik giris): oturumu ac */
static void login_as(struct user *u) {
    bool fresh = !in_session;
    if (fresh) { session = *u; in_session = true; welcomed = false; }
    load_settings();
    set_wallpaper(cfg.wallpaper);
    start_fade();
    state = ST_DESKTOP;
    login_pw[0] = login_msg[0] = login_name[0] = '\0';
    login_field = 0;
    if (!welcomed) {
        welcomed = true;
        char t[64];
        snprintf(t, sizeof t, _("Hoş geldin, %s"), cfg.user);
        char hb[160];
        snprintf(hb, sizeof hb, _("LumanovOS %s hazır. Alt+A: uygulamalar, Alt+Boşluk: ara."), LUM_VERSION);
        wm_notify(t, session.uid == 0 ? _("root olarak oturum açtın: tüm sistem değişikliklerine yetkin var, dikkatli ol.") : hb, -1);
        if (cfg.startup_sound) sound_play(SOUND_STARTUP);
        if (live_mode)
            wm_notify(_("Canlı mod"), _("Sistem RAM'den çalışıyor, değişiklikler kaydedilmez. Diske kurmak için: LumanovOS Kurulum."), ICON_DISK);
    }
    printf("[ws] oturum acildi: %s (uid %d)\n", session.name, session.uid);
    start_x11();
    apps_scan();
    if (live_mode && fresh) launch(APP_INSTALL);         /* canli mod: kurulum sihirbazi acilir */
    dirty_all();
}

/* ------------------------------------------------------------ ekran paylasimi (VNC) */
#define SHARE_CONF "/etc/ekranpaylasimi"
static int vnc_pid = -1;

static bool pid_alive(int pid) {
    if (pid < 0) return false;
    struct lum_procinfo p[64];
    int n = ps(p, 64);
    for (int i = 0; i < n; i++) if (p[i].pid == pid) return true;
    return false;
}

static int share_read(char *pw, size_t pwn) {
    char buf[256];
    int on = 0;
    pw[0] = 0;
    int fd = open(SHARE_CONF, O_RDONLY);
    if (fd < 0) return 0;
    long n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (!strncmp(l, "acik=", 5)) on = atoi(l + 5) == 1;
        else if (!strncmp(l, "parola=", 7)) strlcpy(pw, l + 7, pwn);
        if (!e) break;
        l = e + 1;
    }
    return on;
}

static void share_apply(void) {
    char pw[64];
    bool on = share_read(pw, sizeof pw) && strlen(pw) >= 4;
    bool run = pid_alive(vnc_pid);
    if (on && !run) {
        char *argv[] = {"vncsunucu", 0};
        vnc_pid = spawn(LUM_BIN "vncsunucu", argv, SPAWN_DETACH);   /* root olarak */
        printf("[ws] ekran paylasimi basladi (pid %d)\n", vnc_pid);
    } else if (!on && run) {
        kill(vnc_pid);
        vnc_pid = -1;
        printf("[ws] ekran paylasimi durduruldu\n");
    }
}

static int64_t share_ctl(int64_t arg, const char *str, bool admin, char *out, size_t outn) {
    char pw[64];
    if (arg >= 0) {
        if (!admin) return -E_PERM;
        int on = share_read(pw, sizeof pw);
        if (arg == 1) {
            if (str[0]) {
                if (strlen(str) < 4 || strlen(str) > 32 || strchr(str, '\n')) return -E_INVAL;
                strlcpy(pw, str, sizeof pw);
            }
            if (strlen(pw) < 4) return -E_INVAL;            /* parolasiz paylasim yok */
            on = 1;
        } else on = 0;
        int fd = open(SHARE_CONF, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0) return fd;
        dprintf(fd, "acik=%d\nparola=%s\nport=5900\n", on, pw);
        close(fd);
        chmod(SHARE_CONF, 0600);
        share_apply();
        if (on) sleep_ms(200);
    }
    int on = share_read(pw, sizeof pw);
    struct lum_netinfo ni;
    if (net_info(&ni) == 0 && ni.configured)
    { char ip[20]; ip_to_str(ni.ip, ip); snprintf(out, outn, "%s:5900", ip); }
    else strlcpy(out, _("ağ bağlı değil"), outn);
    return (on ? SHARE_ON : 0) | (pw[0] ? SHARE_HAS_PW : 0) | (pid_alive(vnc_pid) ? SHARE_RUNNING : 0);
}

/* oturumu kapat: kullanicinin tum sureclerini sonlandir, giris ekranina don */
static void logout(void) {
    if (!in_session) return;
    struct lum_procinfo p[128];
    int n = ps(p, 128), me = getpid();
    if (session.uid != 0) {                     /* kullanicinin tum surecleri */
        for (int i = 0; i < n; i++) if (p[i].user && p[i].uid == session.uid && p[i].pid != me) kill(p[i].pid);
    } else {                                    /* root oturumu: yalnizca oturumda acilanlar ve pencereler */
        for (int i = 0; i < nsess; i++) if (sess_pids[i] != me && pid_alive_q(sess_pids[i])) kill(sess_pids[i]);
        for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && wins[i].pid != me) kill(wins[i].pid);
    }
    nsess = 0;
    x11_pid = -1;
    printf("[ws] oturum kapandi: %s\n", session.name);
    in_session = false;
    start_fade();
    state = ST_LOGIN;
    login_pw[0] = login_msg[0] = '\0';
    reload_users();
    load_settings();
    set_wallpaper(cfg.wallpaper);
    dirty_all();
}

static int login_hit(int x, int y) {
    int n = login_cards(), cy = login_cy();
    for (int i = 0; i < n && !in_session; i++) {
        int dx = x - login_cx(i), dy = y - cy, r = i == sel_user ? 60 : 46;
        if (dx * dx + dy * dy <= r * r) return i;
    }
    for (int i = 0; i < 2; i++) {
        rect_t b = login_power_rect(i);
        if (rect_contains(rect_make(b.x - 30, b.y, b.w + 60, b.h + 20), x, y)) return 100 + i;
    }
    return -1;
}

static void login_select(int i) {
    if (i == sel_user) return;
    sel_user = i;
    login_pw[0] = login_msg[0] = login_name[0] = '\0';
    login_field = login_other() ? 1 : 0;
    refresh_login_pw();
    dirty_all();
}

static void login_click(void) {
    int k = login_hit(cur_x, cur_y);
    if (k >= 100) { enter_power(k == 100 ? 1 : 0); return; }
    if (k >= 0) { login_select(k); return; }
    if (login_other() && rect_contains(login_field_rect(1), cur_x, cur_y)) { login_field = 1; dirty_all(); return; }
    rect_t f = login_field_rect(0);
    if (rect_contains(rect_make(f.x + f.w - f.h, f.y, f.h, f.h), cur_x, cur_y)) { login_try(); return; }
    if (rect_contains(f, cur_x, cur_y)) { login_field = 0; dirty_all(); }
}

static void left_down(void) {
    if (drawer.open) {
        int k = drawer_hit(cur_x, cur_y);
        if (k >= 0) drawer_launch(k);
        else if (!rect_contains(drawer_search(), cur_x, cur_y)) close_drawer();
        return;
    }
    if (spot.open) {
        rect_t r = spot_rect();
        if (!rect_contains(r, cur_x, cur_y)) { close_spotlight(); return; }
        int i = (cur_y - r.y - 52) / 34;
        if (cur_y >= r.y + 52 && i >= 0 && i < spot.n) { int ai = spot.res[i]; close_spotlight(); launch(ai); }
        return;
    }
    if (menu.which != M_NONE) {
        int it = menu_item_at(cur_x, cur_y);
        if (it >= 0) {
            int a = menu.items[it].action, arg = menu.items[it].arg;
            menu_close();
            do_action(a, arg);
            return;
        }
        for (int i = 0; i < MB_N; i++)
            if (rect_contains(mb_rect[i], cur_x, cur_y)) {
                if (menu.which == i) menu_close();
                else menu_open(i, mb_rect[i].x, MENU_H);
                return;
            }
        if (!rect_contains(rect_make(menu.x, menu.y, menu.w, menu.h), cur_x, cur_y)) menu_close();
        return;
    }
    for (int i = 0; i < MAX_NOTES; i++)            /* bildirime tiklayinca kapanir */
        if (notes[i].used && !notes[i].closing && rect_contains(note_rect(i), cur_x, cur_y)) {
            notes[i].closing = true;
            notes[i].t_close = ticks();
            wake();
            return;
        }
    if (cur_y < MENU_H) {
        for (int i = 0; i < MB_N; i++)
            if (rect_contains(mb_rect[i], cur_x, cur_y)) { menu_open(i, mb_rect[i].x, MENU_H); return; }
        if (rect_contains(search_icon_rect(), cur_x, cur_y)) open_spotlight();
        return;
    }
    int di = dock_hit(cur_x, cur_y);
    if (di >= 0) {
        if (di == DOCK_TRASH) {
            char tp[96];
            snprintf(tp, sizeof tp, "%s/.cop", session.home);
            spawn_app(apps[APP_FILES].path, apps[APP_FILES].proc, tp);
        } else if (dock_apps[di] == DOCK_DRAWER) open_drawer();
        else launch(dock_apps[di]);
        return;
    }

    int wi = window_at(cur_x, cur_y, true);
    if (wi >= 0) {
        struct window *w = &wins[wi];
        if (zorder[nz - 1] != wi || focused != wi) raise_win(wi);
        int rz = resize_zone(wi, cur_x, cur_y);
        if (rz) {
            rs_win = wi; rs_mode = rz;
            rs_x0 = cur_x; rs_y0 = cur_y; rs_w0 = w->w; rs_h0 = w->h;
            rs_wx0 = w->x; rs_wy0 = w->y;
            return;
        }
        if (!rect_contains(frame_rect(w), cur_x, cur_y)) return;
        if (cur_y < w->y) {                         /* baslik cubugu */
            rect_t f = frame_rect(w);
            int cy = f.y + TITLE_H / 2;
            for (int i = 0; i < 3; i++) {
                int cx = f.x + 18 + i * 20, dx = cur_x - cx, dy = cur_y - cy;
                if (dx * dx + dy * dy > 49) continue;
                if (i == 0) close_request(wi);
                else if (i == 1) minimize_win(wi);
                else zoom_win(wi);
                return;
            }
            if (double_click()) { zoom_win(wi); return; }
            if (w->zoomed) return;
            drag = wi;
            drag_dx = cur_x - w->x;
            drag_dy = cur_y - w->y;
            return;
        }
        if (cur_x >= w->x && cur_x < w->x + w->w && cur_y < w->y + w->h) {
            mouse_target = wi;
            struct gui_event e = {.type = EV_MOUSE_DOWN, .x = cur_x - w->x, .y = cur_y - w->y, .buttons = 1, .mods = mouse_mods};
            push_event(wi, &e);
        }
        return;
    }

    int ii = desk_hit(cur_x, cur_y);
    uint32_t sel = ii >= 0 ? 1u << ii : 0;
    if (sel != desk_sel) {
        for (int i = 0; i < DESK_N; i++) add_dirty(desk_icon_rect(i));
        desk_sel = sel;
    }
    if (ii >= 0 && double_click())
        spawn_app(apps[APP_FILES].path, apps[APP_FILES].proc,
                  (ii == 1 && in_session) ? session.home : desk_icons[ii].path);
    if (ii < 0) {                                   /* bos alana basildi: secim dikdortgeni */
        band_on = true;
        band_x0 = cur_x;
        band_y0 = cur_y;
        band = rect_make(cur_x, cur_y, 0, 0);
    }
    if (focused >= 0) { add_dirty(frame_rect(&wins[focused])); focused = -1; add_dirty(menubar_rect()); }
}

static void right_down(void) {
    if (drawer.open) { close_drawer(); return; }
    if (spot.open) { close_spotlight(); return; }
    int wi = window_at(cur_x, cur_y, false);
    if (wi >= 0) {
        struct window *w = &wins[wi];
        if (zorder[nz - 1] != wi) raise_win(wi);
        if (rect_contains(rect_make(w->x, w->y, w->w, w->h), cur_x, cur_y)) {
            struct gui_event e = {.type = EV_MOUSE_DOWN, .x = cur_x - w->x, .y = cur_y - w->y, .buttons = 2};
            push_event(wi, &e);
        }
        return;
    }
    if (cur_y >= MENU_H && dock_hit(cur_x, cur_y) < 0) menu_open(M_CONTEXT, cur_x, cur_y);
}

static void handle_mouse(int dx, int dy, int dz, int buttons) {
    add_dirty(cursor_rect());
    cur_x += dx;
    cur_y += dy;
    if (cur_x < 0) cur_x = 0;
    if (cur_y < 0) cur_y = 0;
    if (cur_x >= W) cur_x = W - 1;
    if (cur_y >= H) cur_y = H - 1;

    bool down = buttons & 1, was = cur_buttons & 1;
    bool rdown = buttons & 2, rwas = cur_buttons & 2;
    cur_buttons = buttons;

    if (state == ST_LOGIN) {
        add_dirty(cursor_rect());
        int lh = login_hit(cur_x, cur_y);
        if (lh != login_hover) { login_hover = lh; dirty_all(); }
        if (down && !was) login_click();
        return;
    }
    if (state != ST_DESKTOP) return;

    if (rs_win >= 0 && (dx || dy)) {
        struct window *w = &wins[rs_win];
        int nx = w->x, ny = w->y, nw = w->w, nh = w->h;
        if (rs_mode & RZ_RIGHT) nw = rs_w0 + cur_x - rs_x0;
        if (rs_mode & RZ_BOTTOM) nh = rs_h0 + cur_y - rs_y0;
        if (rs_mode & RZ_LEFT) {
            nw = rs_w0 - (cur_x - rs_x0);
            if (nw < MIN_W) nw = MIN_W;
            nx = rs_wx0 + rs_w0 - nw;
            if (nx < 2) { nx = 2; nw = rs_wx0 + rs_w0 - 2; }
        }
        if (rs_mode & RZ_TOP) {
            nh = rs_h0 - (cur_y - rs_y0);
            if (nh < MIN_H) nh = MIN_H;
            ny = rs_wy0 + rs_h0 - nh;
            if (ny < MENU_H + TITLE_H + 1) { ny = MENU_H + TITLE_H + 1; nh = rs_wy0 + rs_h0 - ny; }
        }
        if (nw < MIN_W) nw = MIN_W;
        if (nh < MIN_H) nh = MIN_H;
        if (nw > W - nx - 2) nw = W - nx - 2;
        if (nh > H - ny - 2) nh = H - ny - 2;
        if (nx != w->x || ny != w->y || nw != w->w || nh != w->h) {
            add_dirty(frame_dirty(w));
            w->x = nx; w->y = ny; w->w = nw; w->h = nh;
            add_dirty(frame_dirty(w));
            send_resize(rs_win);
        }
    } else if (drag >= 0 && (dx || dy)) {
        struct window *w = &wins[drag];
        add_dirty(frame_dirty(w));
        w->x = cur_x - drag_dx;
        w->y = cur_y - drag_dy;
        if (w->y < MENU_H + TITLE_H) w->y = MENU_H + TITLE_H;
        if (w->y > H - 40) w->y = H - 40;
        if (w->x > W - 60) w->x = W - 60;
        if (w->x + w->w < 60) w->x = 60 - w->w;
        add_dirty(frame_dirty(w));
    } else if ((dx || dy) && (mouse_target >= 0 ? down : focused >= 0)) {
        /* surukleme: tiklanan pencereye; yoksa imlec odakli pencerenin uzerindeyse (hover) */
        int t = mouse_target >= 0 ? mouse_target : focused;
        struct window *w = &wins[t];
        if (mouse_target >= 0 || (window_at(cur_x, cur_y, false) == t &&
                                  rect_contains(rect_make(w->x, w->y, w->w, w->h), cur_x, cur_y))) {
            struct gui_event e = {.type = EV_MOUSE_MOVE, .x = cur_x - w->x, .y = cur_y - w->y, .buttons = (uint32_t)buttons};
            push_event(t, &e);
        }
    }

    if (menu.which != M_NONE) {
        int h = menu_item_at(cur_x, cur_y);
        if (h != menu.hover) { menu.hover = h; add_dirty(rect_make(menu.x, menu.y, menu.w, menu.h)); }
        if (menu.which != M_CONTEXT)
            for (int i = 0; i < MB_N; i++)
                if (i != menu.which && rect_contains(mb_rect[i], cur_x, cur_y)) menu_open(i, mb_rect[i].x, MENU_H);
    }

    if (drawer.open) {
        int dh2 = drawer_hit(cur_x, cur_y);
        if (dh2 != drawer.hover) { drawer.hover = dh2; dirty_all(); }
        add_dirty(cursor_rect());
        if (down && !was) left_down();
        if (rdown && !rwas) right_down();
        return;
    }
    int h = spot.open || menu.which != M_NONE ? -1 : dock_hit(cur_x, cur_y);
    if (h != dock_hover) { dock_hover = h; add_dirty(dock_area()); }
    if (dock_mag && (dx || dy) && in_dock_band(cur_x, cur_y)) add_dirty(dock_area());

    if (band_on && (dx || dy)) {                    /* secim dikdortgeni */
        rect_t old = band;
        int x0 = band_x0 < cur_x ? band_x0 : cur_x, y0 = band_y0 < cur_y ? band_y0 : cur_y;
        band = rect_make(x0, y0, (band_x0 > cur_x ? band_x0 : cur_x) - x0, (band_y0 > cur_y ? band_y0 : cur_y) - y0);
        add_dirty(rect_union(old, band));
        uint32_t sel = 0;
        for (int i = 0; i < DESK_N; i++)
            if (!rect_empty(rect_intersect(band, desk_icon_rect(i)))) sel |= 1u << i;
        if (sel != desk_sel) { desk_sel = sel; for (int i = 0; i < DESK_N; i++) add_dirty(desk_icon_rect(i)); }
    }

    /* masaustu simgesi ve trafik isiklari uzerinde gezinme */
    int top = window_at(cur_x, cur_y, false);
    int dh = top < 0 && !band_on ? desk_hit(cur_x, cur_y) : -1;
    if (dh != desk_hover) {
        if (desk_hover >= 0) add_dirty(desk_icon_rect(desk_hover));
        if (dh >= 0) add_dirty(desk_icon_rect(dh));
        desk_hover = dh;
    }
    int lh = -1;
    if (top >= 0) {
        rect_t f = frame_rect(&wins[top]);
        if (cur_x >= f.x + 8 && cur_x < f.x + 70 && cur_y >= f.y + 4 && cur_y < f.y + TITLE_H - 2) lh = top;
    }
    if (lh != lights_hover) {
        if (lights_hover >= 0 && wins[lights_hover].used) add_dirty(frame_rect(&wins[lights_hover]));
        if (lh >= 0) add_dirty(frame_rect(&wins[lh]));
        lights_hover = lh;
    }

    bool rz = false;
    if (rs_win >= 0) rz = true;
    else if (drag < 0 && menu.which == M_NONE) {
        int wi = window_at(cur_x, cur_y, true);
        rz = wi >= 0 && resize_zone(wi, cur_x, cur_y);
    }
    cursor_resize = rz;
    add_dirty(cursor_rect());

    if (dz && !spot.open && menu.which == M_NONE) {
        int wi = window_at(cur_x, cur_y, false);
        if (wi >= 0) {
            struct gui_event e = {.type = EV_SCROLL, .x = cur_x - wins[wi].x, .y = dz};
            push_event(wi, &e);
        }
    }

    if (down && !was) left_down();
    if (rdown && !rwas) right_down();
    if (!down && was) {
        drag = -1;
        if (band_on) { band_on = false; add_dirty(band); band = rect_make(0, 0, 0, 0); }
        if (rs_win >= 0) { rs_win = -1; add_dirty(cursor_rect()); }
        if (mouse_target >= 0) {
            struct window *w = &wins[mouse_target];
            struct gui_event e = {.type = EV_MOUSE_UP, .x = cur_x - w->x, .y = cur_y - w->y};
            push_event(mouse_target, &e);
        }
        mouse_target = -1;
    }
}

static uint64_t login_shown;

static void handle_key(uint32_t key, uint32_t ch, uint32_t mods) {
    if (state == ST_LOGIN && ticks() - login_shown < (uint64_t)HZ / 2) return;  /* acilis menusunden kalan tus */
    if (state == ST_LOGIN) {
        int n = login_cards();
        if (!in_session && n > 1 && (key == KEY_LEFT || key == KEY_RIGHT) &&
            !(login_other() && login_field == 1 && login_name[0])) {
            login_select((sel_user + (key == KEY_RIGHT ? 1 : n - 1)) % n);
            return;
        }
        if (key == KEY_TAB && login_other()) { login_field ^= 1; dirty_all(); return; }
        char *buf = login_other() && login_field == 1 ? login_name : login_pw;
        size_t cap = buf == login_name ? sizeof login_name : sizeof login_pw;
        size_t l = strlen(buf);
        if (key == KEY_ENTER) {
            if (buf == login_name) { login_field = 0; dirty_all(); return; }
            login_try();
            return;
        }
        if (key == KEY_ESC) { buf[0] = '\0'; login_msg[0] = '\0'; dirty_all(); return; }
        if (key == KEY_BACKSPACE && l) {
            do l--; while (l && (buf[l] & 0xC0) == 0x80);
            buf[l] = '\0';
        } else if (key == KEY_CHAR && l + 4 < cap && (buf != login_name || (ch > ' ' && ch < 127 && ch != ':'))) {
            l += (size_t)utf8_encode(ch, buf + l);
            buf[l] = '\0';
        }
        login_msg[0] = '\0';
        dirty_all();
        return;
    }
    if (state != ST_DESKTOP) return;
    if (drawer.open) { drawer_key(key, ch); return; }
    if (spot.open) { spot_key(key, ch); return; }
    if (mods & MOD_ALT) {                       /* genel kisayollar */
        if (key == KEY_TAB) { next_window(); return; }
        if (key == KEY_CHAR && ch == ' ') { open_spotlight(); return; }
        if (key == KEY_CHAR && (ch == 'a' || ch == 'A')) { open_drawer(); return; }
        if (key == KEY_CHAR && (ch == 'q' || ch == 'Q')) { if (focused >= 0) close_request(focused); return; }
        if (key == KEY_CHAR && (ch == 'm' || ch == 'M')) { if (focused >= 0) minimize_win(focused); return; }
    }
    if (menu.which != M_NONE) { if (key == KEY_ESC) menu_close(); return; }
    if (focused >= 0) {
        struct gui_event e = {.type = EV_KEY, .key = key, .ch = ch, .mods = mods};
        push_event(focused, &e);
    }
}

static void process_input(void) {
    for (;;) {
        if (rq_tail == rq_head) break;
        struct raw r = rawq[rq_tail];
        rq_tail = (rq_tail + 1) % RAWQ;
        last_input = ticks();
        if (r.type == RAW_MOUSE) {
            if (cfg.lefty) r.buttons = (uint8_t)((r.buttons & ~3) | (r.buttons & 1) << 1 | (r.buttons & 2) >> 1);
            if (cfg.natural) r.dz = (int16_t)-r.dz;
        }
        if (r.type == RAW_MOUSE && !r.abs) {    /* imlec hizi */
            static const int num[5] = {1, 3, 1, 3, 2}, den[5] = {2, 4, 1, 2, 1};
            int k = cfg.mouse_speed;
            int tx = r.dx * num[k] + mouse_fx, ty = r.dy * num[k] + mouse_fy;
            r.dx = (int16_t)(tx / den[k]); mouse_fx = tx - r.dx * den[k];
            r.dy = (int16_t)(ty / den[k]); mouse_fy = ty - r.dy * den[k];
        }
        if (r.type == RAW_MOUSE && r.abs) {     /* tablet: 0..32767 -> ekran */
            int x = (int)((uint16_t)r.dx * (uint32_t)W / 32768), y = (int)((uint16_t)r.dy * (uint32_t)H / 32768);
            handle_mouse(x - cur_x, y - cur_y, r.dz, r.buttons);
        } else if (r.type == RAW_MOUSE) handle_mouse(r.dx, r.dy, r.dz, r.buttons);
        else handle_key(r.key, r.ch, r.mods);
    }
}

/* kesme baglami */
void wm_mouse_event(int dx, int dy, int buttons, int wheel) {
    if (!active) return;
    uint32_t last = (rq_head + RAWQ - 1) % RAWQ;
    if (rq_head != rq_tail && rawq[last].type == RAW_MOUSE && !rawq[last].abs && rawq[last].buttons == buttons) {
        rawq[last].dx = (int16_t)(rawq[last].dx + dx);
        rawq[last].dy = (int16_t)(rawq[last].dy + dy);
        rawq[last].dz = (int16_t)(rawq[last].dz + wheel);
    } else {
        uint32_t next = (rq_head + 1) % RAWQ;
        if (next == rq_tail) return;
        rawq[rq_head] = (struct raw){.type = RAW_MOUSE, .dx = (int16_t)dx, .dy = (int16_t)dy,
                                     .dz = (int16_t)wheel, .buttons = (uint8_t)buttons};
        rq_head = next;
    }
    wake();
}

/* mutlak konum (USB tablet / sanal makine fare entegrasyonu), x,y: 0..32767 */
void wm_mouse_abs(int x, int y, int buttons, int wheel) {
    if (!active) return;
    uint32_t last = (rq_head + RAWQ - 1) % RAWQ;
    if (rq_head != rq_tail && rawq[last].type == RAW_MOUSE && rawq[last].abs && rawq[last].buttons == buttons) {
        rawq[last].dx = (int16_t)x;
        rawq[last].dy = (int16_t)y;
        rawq[last].dz = (int16_t)(rawq[last].dz + wheel);
    } else {
        uint32_t next = (rq_head + 1) % RAWQ;
        if (next == rq_tail) return;
        rawq[rq_head] = (struct raw){.type = RAW_MOUSE, .abs = 1, .dx = (int16_t)x, .dy = (int16_t)y,
                                     .dz = (int16_t)wheel, .buttons = (uint8_t)buttons};
        rq_head = next;
    }
    wake();
}

void wm_key_event(uint32_t key, uint32_t ch, uint32_t mods) {
    if (!active) return;
    uint32_t next = (rq_head + 1) % RAWQ;
    if (next == rq_tail) return;
    rawq[rq_head] = (struct raw){.type = RAW_KEY, .key = key, .ch = ch, .mods = mods};
    rq_head = next;
    wake();
}

/* ------------------------------------------------------------ pencere istekleri (mesaj) */
static void win_create(struct lum_msg *m) {
    struct ws_create *q = (struct ws_create *)m->data;
    struct ws_created r = {WS_CREATED, -1, 0, 0, 0, 0};
    int w = q->w, h = q->h;
    int slot = -1;
    bool popup = (q->flags & WIN_POPUP) != 0;
    for (int i = 0; i < MAX_WIN; i++) if (!wins[i].used) { slot = i; break; }
    if (popup) {
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (w > W) w = W;
        if (h > H) h = H;
    }
    if (slot < 0 || (!popup && (w < 80 || h < 40 || w > W - 20 || h > H - MENU_H - TITLE_H - 10))) { send_msg(m->reply, &r, sizeof r); return; }
    struct window *win = &wins[slot];
    memset(win, 0, sizeof *win);
    win->pid = m->sender;
    if (!alloc_buffer(win, w, h, &win->shm, &win->buf, &win->pitch, &win->alloc_h)) { send_msg(m->reply, &r, sizeof r); return; }
    win->used = true;
    win->resizable = !popup && (q->flags & WIN_RESIZABLE);
    win->popup = popup;
    win->alpha = (q->flags & WIN_ALPHA) != 0;
    if (win->alpha) for (long i = 0; i < (long)win->pitch * win->alloc_h; i++) win->buf[i] = 0;
    win->id = next_id++;
    win->pid = m->sender;
    win->port = m->reply;
    win->w = w;
    win->h = h;
    q->title[sizeof q->title - 1] = '\0';
    strlcpy(win->title, q->title, sizeof win->title);
    /* uygulama adi: surecin adi */
    struct lum_procinfo p[64];
    int n = ps(p, 64);
    for (int i = 0; i < n; i++) if (p[i].pid == m->sender) strlcpy(win->app, p[i].name, sizeof win->app);

    int open = 0;
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used) open++;
    win->x = (W - w) / 2 + (open - 1) % 6 * 26;
    win->y = MENU_H + TITLE_H + (H - MENU_H - TITLE_H - h - 90) / 2 + (open - 1) % 6 * 22;
    if (win->y < MENU_H + TITLE_H + 4) win->y = MENU_H + TITLE_H + 4;
    if (win->x < 4) win->x = 4;
    if (win->x + w > W - 2) win->x = W - 2 - w;
    if (win->y + h > H - 2) win->y = H - 2 - h;

    if (popup) {
        win->x = q->x; win->y = q->y;
        win->nx = win->x; win->ny = win->y;
        raise_win(slot);
        r.win = win->id; r.shm = win->shm; r.w = w; r.h = h; r.pitch = win->pitch;
        send_msg(m->reply, &r, sizeof r);
        return;
    }
    win->nx = -100000;
    raise_win(slot);
    win->anim = cfg.anim ? AN_OPEN : AN_NONE;
    win->anim_t0 = ticks();
    win->anim_last = rect_make(0, 0, 0, 0);
    add_dirty(dock_area());
    r.win = win->id; r.shm = win->shm; r.w = w; r.h = h; r.pitch = win->pitch;
    send_msg(m->reply, &r, sizeof r);
}

static void destroy(int wi) {
    struct window *w = &wins[wi];
    if (!w->popup) make_ghost(wi);                  /* kuculup solarak kaybolsun */
    add_dirty(frame_dirty(w));
    add_dirty(dock_area());
    z_remove(wi);
    shm_unmap(w->buf);
    shm_free(w->shm);
    w->used = false;
    if (drag == wi) drag = -1;
    if (rs_win == wi) rs_win = -1;
    if (mouse_target == wi) mouse_target = -1;
    if (lights_hover == wi) lights_hover = -1;
    if (menu.which == M_WINDOW) menu_close();
    if (focused == wi) { focused = -1; focus_top(); }
}

static void fill_info(struct gui_info *gi) {
    memset(gi, 0, sizeof *gi);
    gi->active = active;
    gi->width = W;
    gi->height = H;
    gi->menubar_h = MENU_H;
    gi->dock_h = DOCK_TOTAL;
    gi->bpp = fbi.bpp;
    strlcpy(gi->driver, fbi.driver, sizeof gi->driver);
    gi->dark = cfg.dark;
    gi->accent = accent;
    gi->dbl_ms = cfg.dbl_ms;
    gi->h24 = cfg.h24;
}

/* "anahtar=deger" dosyasinda tek anahtari degistir/ekle */
static void conf_set(const char *path, const char *key, const char *val) {
    char b[2048], out[2304];
    int n = 0, fd = open(path, O_RDONLY);
    if (fd >= 0) { long r = read(fd, b, sizeof b - 1); close(fd); n = r > 0 ? (int)r : 0; }
    b[n] = 0;
    int o = 0;
    size_t kl = strlen(key);
    bool done = false;
    for (char *l = b; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (!strncmp(l, key, kl) && l[kl] == '=') { o += snprintf(out + o, sizeof out - (size_t)o, "%s=%s\n", key, val); done = true; }
        else if (*l) o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
        if (!e) break;
        l = e + 1;
    }
    if (!done) o += snprintf(out + o, sizeof out - (size_t)o, "%s=%s\n", key, val);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) { write(fd, out, (size_t)o); close(fd); }
}

/* /etc/sistem.conf'tan tek deger oku */
static bool conf_get(const char *path, const char *key, char *out, size_t n) {
    char b[2048];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    long r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return false;
    b[r] = 0;
    size_t kl = strlen(key);
    for (char *l = b; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (!strncmp(l, key, kl) && l[kl] == '=') { strlcpy(out, l + kl + 1, n); return true; }
        if (!e) break;
        l = e + 1;
    }
    return false;
}

static bool is_admin(int uid) {
    if (uid == 0) return true;
    struct user u;
    return user_by_uid(uid, &u) == 0 && u.admin;
}

/* standart kullanicinin uygulamasina, bir yoneticinin parolasiyla verilen gecici yetki
 * (polkit benzeri): surec basina, 5 dakika */
#define AUTH_N 8
#define AUTH_MS (5 * 60 * 1000)
static struct { int pid; uint64_t until; } auths[AUTH_N];
static uint64_t auth_fail_until;

static bool msg_admin(const struct lum_msg *m) {
    if (is_admin(m->uid)) return true;
    uint64_t now = uptime_ms();
    for (int i = 0; i < AUTH_N; i++) if (auths[i].pid == m->sender && auths[i].until > now) return true;
    return false;
}

static long auth_grant(const struct lum_msg *m, const char *spec) {
    uint64_t now = uptime_ms();
    if (now < auth_fail_until) return -E_AGAIN;                 /* kaba kuvvete karsi bekleme */
    char b[128];
    strlcpy(b, spec, sizeof b);
    char *pw = strchr(b, ':');
    if (!pw) return -E_INVAL;
    *pw++ = '\0';
    struct user u;
    bool ok = user_by_name(b, &u) == 0 && u.admin && !user_locked(b) && user_check_password(b, pw);
    memset(b, 0, sizeof b);
    if (!ok) { auth_fail_until = now + 2000; return -E_PERM; }
    int slot = 0;
    for (int i = 0; i < AUTH_N; i++) {
        if (auths[i].pid == m->sender || auths[i].until < now) { slot = i; break; }
        if (auths[i].until < auths[slot].until) slot = i;
    }
    auths[slot].pid = m->sender;
    auths[slot].until = now + AUTH_MS;
    printf("[ws] yonetici yetkisi verildi: pid %d (%s onayladi)\n", m->sender, u.name);
    return 0;
}

static int admin_count(void) {
    struct user all[16];
    int n = user_list(all, 16), c = 0;
    for (int i = 0; i < n; i++) if (all[i].admin) c++;
    return c;
}

static bool setup_display(void);

static void theme_broadcast(void) {
    for (int i = 0; i < MAX_WIN; i++)
        if (wins[i].used) { struct gui_event e = {.type = EV_THEME, .x = wins[i].w, .y = wins[i].h}; push_event(i, &e); }
}

/* kullanici ekle: "ad:tam ad:parola:yonetici" */
static long user_add(const char *spec) {
    char b[128], *f[4] = {0};
    strlcpy(b, spec, sizeof b);
    int n = 0;
    f[n++] = b;
    for (char *p = b; *p && n < 4; p++) if (*p == ':') { *p = '\0'; f[n++] = p + 1; }
    if (n < 4 || !f[0][0]) return -E_INVAL;
    char name[32];
    strlcpy(name, f[0], sizeof name);
    int uid = user_create(f[0], f[1], f[2], atoi(f[3]) ? 1 : 0);
    memset(b, 0, sizeof b);                     /* parola bellekte kalmasin */
    if (uid < 0) return uid;
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_IO;
    /* ev dizini ve standart klasorler, sahibi yeni kullanici */
    static const char *sub[] = {"", "/Belgeler", "/Resimler", "/Videolar", "/Masaüstü", "/İndirilenler", "/.cop"};
    for (unsigned i = 0; i < ARRAY_SIZE(sub); i++) {
        char p[96];
        snprintf(p, sizeof p, "%s%s", u.home, sub[i]);
        mkdir(p);
        lx_chown_gid(p, uid, u.gid);
        chmod(p, i == 0 ? 0700 : 0755);
    }
    char p[96];
    snprintf(p, sizeof p, "%s/.ayarlar", u.home);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) { write(fd, "duvarkagidi=1\n", 14); close(fd); lx_chown_gid(p, uid, u.gid); chmod(p, 0600); }
    reload_users();
    printf("[ws] kullanici eklendi: %s (uid %d%s)\n", u.name, uid, u.admin ? ", yonetici" : "");
    return uid;
}

static int rm_tree(const char *path) {
    struct lum_stat st;
    if (stat(path, &st) < 0) return -1;
    if (st.type == FT_DIR) {
        struct lum_dirent e;
        char c[LUM_PATH_MAX];
        while (readdir(path, 0, &e) > 0) {
            snprintf(c, sizeof c, "%s/%s", path, e.name);
            if (rm_tree(c) < 0) return -1;
        }
    }
    return unlink(path);
}

static long user_del(const char *name) {
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_NOENT;
    if (u.uid < 1000) return -E_PERM;
    if (in_session && u.uid == session.uid) return -E_BUSY;
    if (u.admin && admin_count() <= 1) return -E_BUSY;          /* son yonetici silinemez */
    long r = user_remove(name);
    if (r < 0) return r;
    if (!strncmp(u.home, "/home/", 6) && u.home[6]) rm_tree(u.home);
    reload_users();
    return 0;
}

static void handle_ctl(struct lum_msg *m) {
    struct ws_ctl *q = (struct ws_ctl *)m->data;
    struct ws_ctl_r r;
    memset(&r, 0, sizeof r);
    r.op = WS_CTL_R;
    q->str[sizeof q->str - 1] = '\0';
    bool admin = msg_admin(m);
    switch (q->cmd) {
    case WMCTL_WALLPAPER_GET: r.result = wallpaper_style; break;
    case WMCTL_WALLPAPER_SET: set_wallpaper((int)q->arg); break;
    case WMCTL_POWEROFF:      enter_power(q->arg ? 1 : 0); break;
    case WMCTL_LOCK:          do_action(A_LOCK, 0); break;
    case WMCTL_LOGOUT:        logout(); break;
    case WMCTL_RELOAD: {
        int old_wp = cfg.wallpaper, old_dark = cfg.dark, old_acc = cfg.accent;
        char old_img[sizeof cfg.wp_image];
        strlcpy(old_img, cfg.wp_image, sizeof old_img);
        load_settings();
        if (cfg.wallpaper != old_wp || strcmp(old_img, cfg.wp_image) || q->arg == 2) set_wallpaper(cfg.wallpaper);
        if (cfg.dark != old_dark || cfg.accent != old_acc) theme_broadcast();
        dirty_all();
        break;
    }
    case WMCTL_NOTIFY_TEST:
        wm_notify(_("Deneme bildirimi"), _("Bildirimler böyle görünür. Tıklayınca kapanır."), ICON_SETTINGS);
        break;
    case WMCTL_SESSION:
        strlcpy(r.str, in_session ? session.name : "", sizeof r.str);
        r.result = in_session ? session.uid : -1;
        break;
    case WMCTL_SHARING:
        r.result = share_ctl(q->arg, q->str, admin, r.str, sizeof r.str);
        break;
    case WMCTL_USER_ADD:
        r.result = admin ? user_add(q->str) : -E_PERM;
        break;
    case WMCTL_USER_DEL:
        r.result = admin ? user_del(q->str) : -E_PERM;
        break;
    case WMCTL_USER_PASSWD: {                   /* "ad:eski:yeni" */
        char b[128], *f[3] = {b, 0, 0};
        strlcpy(b, q->str, sizeof b);
        int n = 1;
        for (char *p = b; *p && n < 3; p++) if (*p == ':') { *p = '\0'; f[n++] = p + 1; }
        struct user u;
        if (n < 3 || user_by_name(f[0], &u) < 0) { r.result = -E_INVAL; break; }
        bool self = u.uid == m->uid;
        if (!admin && !self) { r.result = -E_PERM; break; }
        if (!admin && !user_check_password(f[0], f[1])) { r.result = -E_PERM; break; }
        r.result = user_set_password(f[0], f[2]);
        refresh_login_pw();
        break;
    }
    case WMCTL_HAS_PASSWORD: {
        struct user u;
        r.result = user_by_name(q->str, &u) < 0 ? -E_NOENT : !user_check_password(q->str, "");
        break;
    }
    case WMCTL_USER_ADMIN: {
        struct user u;
        if (!admin) { r.result = -E_PERM; break; }
        if (user_by_name(q->str, &u) < 0 || u.uid < 1000) { r.result = -E_INVAL; break; }
        if (!q->arg && u.admin && admin_count() <= 1) { r.result = -E_BUSY; break; }   /* son yonetici */
        r.result = user_set_admin(q->str, (int)q->arg);
        reload_users();
        break;
    }
    case WMCTL_USER_LOCK:
        if (!admin) { r.result = -E_PERM; break; }
        r.result = user_lock(q->str);
        reload_users();
        break;
    case WMCTL_USER_LOCKED:
        r.result = user_locked(q->str);
        break;
    case WMCTL_AUTH:
        r.result = auth_grant(m, q->str);
        break;
    case WMCTL_IS_ADMIN:
        r.result = admin ? 1 : 0;
        break;
    case WMCTL_SET_LANG: {
        if (!admin) { r.result = -E_PERM; break; }
        bool ok = q->str[0] && strlen(q->str) < 12;
        for (const char *p = q->str; *p && ok; p++) ok = (*p >= 'a' && *p <= 'z') || *p == '_' || (*p >= 'A' && *p <= 'Z');
        if (!ok) { r.result = -E_INVAL; break; }
        conf_set("/etc/sistem.conf", "dil", q->str);
        load_settings();
        dirty_all();
        break;
    }
    case WMCTL_SET_TZ: {
        if (!admin) { r.result = -E_PERM; break; }
        char v[16];
        snprintf(v, sizeof v, "%d", (int)q->arg);
        conf_set("/etc/sistem.conf", "saat_dilimi", v);    /* diger anahtarlar (klavye, otomatik giris) korunur */
        load_settings();
        dirty_all();
        break;
    }
    case WMCTL_ROOTOP:                          /* kullanici uygulamalari adina root islemi */
        if (q->arg == ROOTOP_WIFI) {                    /* kablosuz kartlar icin wpa_supplicant (herkes isteyebilir) */
            struct lum_stat ws;
            if (stat(LUM_LIB "wifi.sh", &ws) < 0) { r.result = -E_NOSYS; break; }
            char *argv[] = {"wifi.sh", 0};
            int pid = spawn(LUM_LIB "wifi.sh", argv, 0);
            r.result = pid < 0 ? pid : wait(pid);
            break;
        }
        if (!admin) { r.result = -E_PERM; break; }
        r.result = q->arg == ROOTOP_DHCP ? net_dhcp() : q->arg == ROOTOP_NTP ? net_ntp() : -E_INVAL;
        break;
    case WMCTL_SET_RES: {
        if (!admin) { r.result = -E_PERM; break; }
        int w = (int)(q->arg >> 16), h = (int)(q->arg & 0xFFFF);
        int rr = fb_setmode(w, h);
        if (rr == 0) {                          /* aninda: ekrani yeniden kur */
            int efd = open("/etc/ekran.conf", O_WRONLY | O_CREAT | O_TRUNC);   /* sonraki acilis icin */
            if (efd >= 0) { dprintf(efd, "%dx%d\n", w, h); close(efd); }
            r.result = setup_display() ? 0 : -E_IO;
            for (int i = 0; i < MAX_WIN; i++) if (wins[i].used) {       /* pencereler ekranda kalsin */
                struct window *wn = &wins[i];
                if (wn->zoomed) { wn->zoomed = false; wn->w = wn->sw; wn->h = wn->sh; wn->x = wn->sx; wn->y = wn->sy; }
                if (wn->resizable && !wn->popup) {          /* ekrandan buyukse sigdir */
                    int mw = W - 8, mh = H - MENU_H - TITLE_H - 12;
                    bool ch = false;
                    if (wn->w > mw) { wn->w = mw; ch = true; }
                    if (wn->h > mh) { wn->h = mh; ch = true; }
                    if (ch) send_resize(i);
                }
                if (wn->x + wn->w > W) wn->x = W - wn->w - 2 > 2 ? W - wn->w - 2 : 2;
                if (wn->y + wn->h > H) wn->y = H - wn->h - 2 > MENU_H + TITLE_H ? H - wn->h - 2 : MENU_H + TITLE_H;
            }
            theme_broadcast();
        } else {
            r.result = rr;
            if (rr < 0) { setup_display(); theme_broadcast(); }   /* eski tampon birakilmis olabilir: yeniden esle */
        }
        break;
    }
    default: r.result = -E_INVAL;
    }
    send_msg(m->reply, &r, sizeof r);
}

static void handle_msg(struct lum_msg *m) {
    uint32_t op = *(uint32_t *)m->data;
    /* kernel mesajlari; Linux tabaninda uzak masaustu (VNC, root) girdisi de buradan gelir */
    if (m->sender == 0 || (m->uid == 0 && m->reply == KMSG_INJECT_REPLY && op == KMSG_INPUT)) {
        if (op == KMSG_INPUT) {
            struct lum_input *e = (struct lum_input *)m->data;
            if (e->type == IN_KEY) wm_key_event(e->key, e->ch, e->mods);
            else if (e->type == IN_MOUSE) { mouse_mods = e->mods; wm_mouse_event(e->dx, e->dy, (int)e->buttons, e->dz); }
            else { mouse_mods = e->mods; wm_mouse_abs(e->dx, e->dy, (int)e->buttons, e->dz); }
        } else if (op == KMSG_PROC_EXIT) {
            struct lum_procexit *e = (struct lum_procexit *)m->data;
            for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && wins[i].pid == e->pid) destroy(i);
        } else if (op == KMSG_NOTIFY) {
            struct lum_knotify *n = (struct lum_knotify *)m->data;
            n->title[63] = n->body[159] = '\0';
            if (n->icon == -2) {                /* coken uygulama: adini guzellestir */
                char t[64];
                strlcpy(t, n->title, sizeof t);
                for (int i = 0; i < APP_N; i++) {
                    size_t l = strlen(apps[i].proc);
                    if (!strncmp(t, apps[i].proc, l) && t[l] == ' ') snprintf(n->title, sizeof n->title, "%s%s", _(apps[i].label), t + l);
                }
                n->icon = ICON_MONITOR;
            }
            wm_notify(n->title, n->body, n->icon);
        }
        return;
    }
    switch (op) {
    case WS_CREATE: win_create(m); break;
    case WS_FLUSH: {
        struct ws_flush *f = (struct ws_flush *)m->data;
        struct window *w = find_win(f->win, m->sender);
        if (w && !w->minimized) {
            rect_t r = rect_make(w->x, w->y, w->w, w->h);
            if (f->w > 0 && f->h > 0) r = rect_intersect(r, rect_make(w->x + f->x, w->y + f->y, f->w, f->h));
            add_dirty(r);
        }
        break;
    }
    case WS_TITLE: {
        struct ws_title *t = (struct ws_title *)m->data;
        struct window *w = find_win(t->win, m->sender);
        if (!w) break;
        t->title[sizeof t->title - 1] = '\0';
        strlcpy(w->title, t->title, sizeof w->title);
        add_dirty(frame_rect(w));
        add_dirty(menubar_rect());
        add_dirty(dock_area());                     /* X11 uygulamasi basliktan taninir: dock noktasi */
        break;
    }
    case WS_MOVE: {
        struct ws_move *mv = (struct ws_move *)m->data;
        struct window *w = find_win(mv->win, m->sender);
        if (!w || !w->popup) break;
        add_dirty(frame_rect(w));
        w->x = mv->x; w->y = mv->y;
        int nw = mv->w < 1 ? 1 : mv->w > W ? W : mv->w, nh = mv->h < 1 ? 1 : mv->h > H ? H : mv->h;
        if (nw != w->w || nh != w->h) {
            w->w = nw; w->h = nh;
            send_resize((int)(w - wins));
        }
        w->nx = w->x; w->ny = w->y;
        add_dirty(frame_rect(w));
        break;
    }
    case WS_CLOSE: {
        struct ws_close *c = (struct ws_close *)m->data;
        struct window *w = find_win(c->win, m->sender);
        if (w) destroy((int)(w - wins));
        break;
    }
    case WS_INFO: {
        struct ws_info_r r = {WS_INFO_R, {0}};
        fill_info(&r.gi);
        send_msg(m->reply, &r, sizeof r);
        break;
    }
    case WS_CTL: handle_ctl(m); break;
    case WS_NOTIFY: {
        struct ws_notify *n = (struct ws_notify *)m->data;
        n->title[63] = n->body[159] = '\0';
        wm_notify(n->title, n->body, n->icon);
        break;
    }
    case WS_CLIP_SET: {
        struct ws_clip *c = (struct ws_clip *)m->data;
        int n = c->len;
        if (n < 0) n = 0;
        if (n >= WS_CLIP_MAX) n = WS_CLIP_MAX - 1;
        memcpy(clip_buf, c->text, (size_t)n);
        clip_buf[n] = '\0';
        clip_len = n;
        break;
    }
    case WS_CLIP_GET: {
        struct ws_clip r;
        memset(&r, 0, sizeof r);
        r.op = WS_CLIP_R;
        r.len = clip_len;
        memcpy(r.text, clip_buf, (size_t)clip_len);
        send_msg(m->reply, &r, 8 + clip_len + 1);
        break;
    }
    }
}

/* ------------------------------------------------------------ guc */
static void enter_power(int action) {
    if (state == ST_POWER) return;
    power_action = action;
    menu_close();
    drawer.open = false;
    if (spot.open) close_spotlight();
    if (state == ST_DESKTOP) { dirty_all(); compose(); }          /* menusuz son kare */
    if (fadebuf) memcpy(fadebuf, backbuf, (size_t)W * H * 4);       /* kararacak son goruntu */
    fading = false;
    state = ST_POWER;
    power_t0 = uptime_ms();
    power_stage = 0;
    dirty_all();
}

static void power_tick(void) {
    uint64_t e = uptime_ms() - power_t0;
    if (power_stage == 0 && e >= 700) {            /* uygulamalari kapat (dosyalarini yazsinlar) */
        power_stage = 1;
        struct lum_procinfo p[128];
        int n = ps(p, 128), me = getpid();
        for (int i = 0; i < n; i++) if (p[i].user && p[i].pid != me && p[i].pid != 1) kill(p[i].pid);
    }
    if (power_stage == 1 && e >= 1600) { power_stage = 2; sync(); }
    if (power_stage == 2 && e >= 2850) {
        power_stage = 3;
        gfx_clip(&scr, rect_make(0, 0, W, H));
        gfx_fill(&scr, 0, 0, W, H, RGB(0, 0, 0));
        present(0, 0, W, H);
        sysctl(SYSCTL_POWER, power_action == 1);
    }
}

/* ekran tamponunu esle, arka tamponlari ayir (acilista ve cozunurluk degisince) */
static bool setup_display(void) {
    if (fb_info(&fbi) < 0) return false;
    fbmem = fb_map();
    if (!fbmem) return false;
    W = fbi.width;
    H = fbi.height;
    size_t sz = (size_t)W * H * 4;
    free(backbuf); free(wallpaper); free(animbuf); free(fadebuf);
    blur_ok = false;
    backbuf = malloc(sz);
    wallpaper = malloc(sz);
    animbuf = malloc(sz);                       /* yoksa animasyonsuz calisir */
    fadebuf = malloc(sz);
    if (!backbuf || !wallpaper) return false;
    gfx_canvas(&scr, backbuf, W, H, W);
    if (animbuf) gfx_canvas(&animc, animbuf, W, H, W);
    fading = false;
    set_wallpaper(cfg.wallpaper);
    if (cur_x >= W) cur_x = W - 1;
    if (cur_y >= H) cur_y = H - 1;
    dirty_all();
    return true;
}

/* ------------------------------------------------------------ ana dongu */
int main(void) {
    if (getuid() != 0) { printf("windowserver: root olarak calismali\n"); return 1; }
    srv_port = port_create(WS_PORT);
    if (srv_port < 0) { printf("windowserver: zaten calisiyor (%d)\n", srv_port); return 0; }
    port_watch(srv_port);
    if (get_font(font) < 0) { printf("windowserver: ekran yok\n"); return 2; }
    gfx_set_font(font);
    {
        struct lum_stat fst;
        if (stat("/etc/sistem.luf", &fst) == 0 && fst.size >= 64 && fst.size <= 2 * 1024 * 1024) {
            uint8_t *luf = malloc((size_t)fst.size);
            if (luf) {
                int ffd = open("/etc/sistem.luf", O_RDONLY);
                long got = 0;
                while (ffd >= 0 && got < (long)fst.size) {
                    long r = read(ffd, luf + got, (size_t)fst.size - (size_t)got);
                    if (r <= 0) break;
                    got += r;
                }
                if (ffd >= 0) close(ffd);
                if (got == (long)fst.size) gfx_load_pack(luf, (uint32_t)got);
            }
        }
    }
    struct lum_fsinfo fi;
    if (fsinfo(&fi) == 0) live_mode = fi.live;
    reload_users();
    load_settings();
    struct lum_stat ast;
    bool early_splash = stat("/run/acilis.pid", &ast) == 0;    /* Linux: acilis programi calisiyor */
    if (!early_splash) sleep_ms(400);           /* yerli: acilis kayitlari bir an gorunsun */
    if (!setup_display()) { printf("windowserver: ekran eslenemedi\n"); return 2; }
    {   /* kayitli cozunurluk (Ayarlar > Ekran) */
        char eb[32];
        int efd = open("/etc/ekran.conf", O_RDONLY);
        if (efd >= 0) {
            long n = read(efd, eb, sizeof eb - 1);
            close(efd);
            if (n > 0) {
                eb[n] = 0;
                int ew = atoi(eb), eh = 0;
                char *xp = strchr(eb, 'x');
                if (xp) eh = atoi(xp + 1);
                if (ew >= 640 && eh >= 480 && (ew != W || eh != H) && fb_setmode(ew, eh) == 0) setup_display();
            }
        }
    }
    {   /* acilis programina "ekrani devraldim" de */
        int bf = open("/run/acilis-bitti", O_WRONLY | O_CREAT | O_TRUNC);
        if (bf >= 0) close(bf);
    }

    /* acilis ekraninin devami: ayni logo + halka; acilis programi yoksa logo burada belirir */
    state = ST_SPLASH;
    uint64_t s0 = uptime_ms(), sdur = early_splash ? 900 : 1600;
    for (uint64_t t = 0; t < sdur; t = uptime_ms() - s0) {
        splash_logo_a = early_splash ? 255 : t < 700 ? (int)(t * 255 / 700) : 255;
        dirty_all();
        compose();
        sleep_ms(16);
    }

    cur_x = W / 2;
    cur_y = H / 2;
    state = ST_LOGIN;
    {   /* otomatik giris (kurulumda secilir): /etc/sistem.conf otomatik_giris=<ad> */
        char ag[32];
        struct user au;
        if (conf_get("/etc/sistem.conf", "otomatik_giris", ag, sizeof ag) && ag[0] &&
            user_by_name(ag, &au) == 0 && au.uid >= 1000 && !user_locked(ag)) {
            input_claim(srv_port);
            login_shown = ticks();
            active = true;
            login_as(&au);
        }
    }
    refresh_login_pw();
    login_shown = ticks();
    active = true;
    input_claim(srv_port);
    share_apply();
    printf("[ws] masaustu basladi: %dx%d %d bpp (%s), %d kullanici\n", W, H, fbi.bpp, fbi.driver, nusers);

    start_fade();
    for (;;) {
        process_input();
        focus_notify();
        move_notify();
        uint64_t sec = time();
        if (sec != last_sec) {                  /* saniyede bir: saat, islemci olcumu */
            last_sec = sec;
            struct lum_sysinfo si;
            sysinfo(&si);
            cached_mem_tot = si.mem_total;
            cached_mem_free = si.mem_free;
            if (last_total && si.total_ticks > last_total) {
                uint64_t di = si.idle_ticks - last_idle, dt = si.total_ticks - last_total;
                cpu_now = di >= dt ? 0 : (int)(100 - di * 100 / dt);
                cpu_hist[cpu_n % 32] = cpu_now;
                cpu_n++;
            }
            last_idle = si.idle_ticks;
            last_total = si.total_ticks;
            if (state == ST_DESKTOP) {
                add_dirty(menubar_rect());
                if (widgets_on) { widget_dirty(0); widget_dirty(2); }
            }
        }
        uint64_t mn = sec / 60;
        if (mn != last_minute) {
            last_minute = mn;
            if (state == ST_LOGIN) dirty_all();
            else if (widgets_on) widget_dirty(1);
        }
        if (state == ST_DESKTOP && cfg.lock_min > 0 && last_input &&
            ticks() - last_input > (uint64_t)cfg.lock_min * 60 * HZ) {
            last_input = ticks();
            do_action(A_LOCK, 0);
            refresh_login_pw();
        }
        bool busy = anim_step();
        compose();
        if (state == ST_POWER) power_tick();
        if (rq_head == rq_tail && !has_dirty) {
            /* animasyon varsa 60 FPS (16 ms), yoksa bir sonraki saniye */
            long ms = busy ? 16 : (long)(1000 - uptime_ms() % 1000 + 4);
            struct lum_msg m;
            if (port_recv(srv_port, &m, ms) > 0) {
                handle_msg(&m);
                while (port_recv(srv_port, &m, 0) > 0) handle_msg(&m);   /* birikenleri isle */
            }
        } else {
            struct lum_msg m;
            while (port_recv(srv_port, &m, 0) > 0) handle_msg(&m);
        }
    }
}
