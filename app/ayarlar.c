/* =============================================================================
 *  LumanovOS Sistem Ayarlari (v0.8)
 *
 *  Yeniden tasarlanmis masaustu kontrol merkezi:
 *   - Yeniden boyutlandirilabilir pencere + dikey kaydirma (fare tekerlegi)
 *   - Sol panelde aktif kullanici profil karti + anlik ayar arama cubugu
 *   - ONBELLEKLI duvar kagidi ve tema kucuk resimleri (sifir gecikmeli arayuz)
 *   - Canli Ekran Cozunurlugu Degistirici (1024x768 .. 1920x1080 aninda gecis)
 *   - Tam Coklu Kullanici Yonetimi (hesap listesi, ekleme, silme, parola, oturum kapatma)
 *   - LumFS Copy-on-Write paylasimli blok analizi ve Sync araci
 *   - Fare cift tiklama test alani ve canli deger gostergeli surguler
 * ============================================================================= */
#include "ui.h"
#include "tls.h"
#include "codec.h"

#define SIDE    226
#define WW      (win->w)
#define WH      (win->h)
#define CX      (SIDE + 26)
#define CW      (WW - SIDE - 52)
#define ROW     44
#define TH_W    124
#define TH_H    74

/* ------------------------------------------------------------ ayar deposu */
static struct { char k[24], v[64]; } kv[64];
static int nkv;
static char cfg_path[96], trash_path[96], sess_user[32];
static struct user cur_u;
static struct user all_users[16];
static int nall_users;

/* Duvar kagidi kucuk resim onbellegi: her cizimde bastan hesaplanmaz! */
static uint32_t wp_thumbs[WALLPAPER_COUNT][TH_W * TH_H];
static bool thumbs_ready;

static void build_thumbs(void) {
    if (thumbs_ready) return;
    for (int i = 0; i < WALLPAPER_COUNT; i++) {
        canvas_t tc;
        gfx_canvas(&tc, wp_thumbs[i], TH_W, TH_H, TH_W);
        gfx_wallpaper(&tc, i);
    }
    thumbs_ready = true;
}

static void parse_cfg_buf(char *buf) {
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        char *eq = strchr(l, '=');
        if (eq) {
            *eq = '\0';
            int idx = -1;
            for (int i = 0; i < nkv; i++) if (!strcmp(kv[i].k, l)) { idx = i; break; }
            if (idx < 0 && nkv < 64) idx = nkv++;
            if (idx >= 0) {
                snprintf(kv[idx].k, sizeof kv[0].k, "%s", l);
                snprintf(kv[idx].v, sizeof kv[0].v, "%s", eq + 1);
            }
        }
        if (!e) break;
        l = e + 1;
    }
}

static bool admin_now;                  /* yonetici mi (ya da yonetici parolasiyla kilit acildi mi) */
static int root_locked = 1;

static void reload_account_list(void) {
    nall_users = user_list(all_users, 16);
    admin_now = wm_ctl_str(WMCTL_IS_ADMIN, 0, "", 0, 0) == 1;
    root_locked = (int)wm_ctl_str(WMCTL_USER_LOCKED, 0, "root", 0, 0);
    if (wm_ctl_str(WMCTL_SESSION, 0, 0, sess_user, sizeof sess_user) < 0 || !sess_user[0]) {
        if (user_by_uid(getuid(), &cur_u) == 0) snprintf(sess_user, sizeof sess_user, "%s", cur_u.name);
        else strcpy(sess_user, "lumanov");
    }
    if (user_by_name(sess_user, &cur_u) < 0) {
        memset(&cur_u, 0, sizeof cur_u);
        snprintf(cur_u.name, sizeof cur_u.name, "%s", sess_user);
        snprintf(cur_u.full, sizeof cur_u.full, "%s", sess_user);
        cur_u.uid = getuid();
        cur_u.admin = 1;
    }
}

static void cfg_load(void) {
    nkv = 0;
    snprintf(cfg_path, sizeof cfg_path, "%s/.ayarlar", home_dir());
    snprintf(trash_path, sizeof trash_path, "%s/.cop", home_dir());
    reload_account_list();
    static char buf[2048];
    int fd = open("/etc/sistem.conf", O_RDONLY);
    if (fd >= 0) {
        long n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n > 0) { buf[n] = '\0'; parse_cfg_buf(buf); }
    }
    fd = open(cfg_path, O_RDONLY);
    if (fd >= 0) {
        long n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n > 0) { buf[n] = '\0'; parse_cfg_buf(buf); }
    }
}

static const char *cget(const char *k, const char *def) {
    for (int i = 0; i < nkv; i++) if (!strcmp(kv[i].k, k)) return kv[i].v;
    return def;
}
static int cgeti(const char *k, int def) {
    const char *v = cget(k, 0);
    return v ? atoi(v) : def;
}

static void cfg_save(void) {
    int fd = open(cfg_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;
    for (int i = 0; i < nkv; i++) dprintf(fd, "%s=%s\n", kv[i].k, kv[i].v);
    close(fd);
    wm_ctl(WMCTL_RELOAD, 0);
}

static void cset(const char *k, const char *v) {
    for (int i = 0; i < nkv; i++)
        if (!strcmp(kv[i].k, k)) { snprintf(kv[i].v, sizeof kv[0].v, "%s", v); cfg_save(); return; }
    if (nkv >= 64) return;
    snprintf(kv[nkv].k, sizeof kv[0].k, "%s", k);
    snprintf(kv[nkv].v, sizeof kv[0].v, "%s", v);
    nkv++;
    cfg_save();
}
static void cseti(const char *k, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); cset(k, b); }

static int g(const char *k) {
    static const struct { const char *k; int v; } d[] = {
        {"tema", 0}, {"vurgu", 0}, {"gece", 0}, {"gece_sicaklik", 50}, {"animasyon", 1}, {"widget", 1},
        {"dock_boyut", 48}, {"dock_buyutec", 1}, {"menu_cpu", 1}, {"saniye", 0}, {"saat24", 1}, {"tarih", 1},
        {"saat_dilimi", 180}, {"fare_hiz", 2}, {"dogal_kaydirma", 0}, {"solak", 0}, {"cift_tik", 450},
        {"klavye_us", 0}, {"tekrar_gecikme", 500}, {"tekrar_hiz", 30}, {"bildirim", 1}, {"rahatsiz_etme", 0},
        {"bildirim_sesi", 1}, {"ses", 70}, {"sessiz", 0}, {"uyari_sesi", SOUND_NOTIFY}, {"acilis_sesi", 1},
        {"kilit_dk", 0}, {"duvarkagidi", 0},
    };
    for (unsigned i = 0; i < sizeof d / sizeof d[0]; i++) if (!strcmp(d[i].k, k)) return cgeti(k, d[i].v);
    return cgeti(k, 0);
}

/* ------------------------------------------------------------ kontroller */
enum { K_TOGGLE, K_SLIDER, K_PICK, K_BUTTON, K_FIELD, K_SIDE, K_RES, K_DELUSER, K_DBLTEST, K_ONLINE, K_ADMINUSER, K_LANG, K_WIFI };
struct ctl { rect_t r; int kind; const char *key; int a, b; };
static struct ctl ctls[140];
static int nctl;

static window_t *win;
static canvas_t *c;
static int page, drag = -1, drag_val, focus = -1;
static int page_scroll, content_h, dev_scroll;
static bool new_admin = false;
static int dbl_hits = 0;
static char msg[112];
static uint32_t msg_col;
/* Metin alanlari:
 *  0: arama cubugu
 *  1: bilgisayar adi, 2: yeni parola, 3: klavye deneme
 *  4: yeni kul. adi, 5: yeni tam ad, 6: yeni kul. parola */
#define F_SEARCH 0
#define F_HOST   1
#define F_PASS   2
#define F_KBD    3
#define F_NEW_ID 4
#define F_NEW_NM 5
#define F_NEW_PW 6
#define F_OLD    7
#define F_VNC    8
#define F_AUTH_NM 9
#define F_AUTH_PW 10
#define F_ROOT_PW 11
#define F_WIFI_PW 12
static ui_field_t fields[13];

static void reg(rect_t r, int kind, const char *key, int a, int b) {
    if (nctl < 140) ctls[nctl++] = (struct ctl){r, kind, key, a, b};
}

static void say(const char *m, uint32_t col) { snprintf(msg, sizeof msg, "%s", m); msg_col = col; }

/* ------------------------------------------------------------ sayfalar & arama */
static const struct { const char *name; uint32_t col; const char *glyph; const char *kw; } pages[] = {
    {N_("Görünüm"),            RGB(88, 86, 214),   "G", N_("gorunum tema koyu acik vurgu renk duvar kagidi")},
    {N_("Ekran"),              RGB(0, 122, 255),   "E", N_("ekran cozunurluk piksel hd gece isigi animasyon")},
    {N_("Masaüstü ve Dock"),   RGB(52, 170, 220),  "D", N_("masaustu dock simge buyutec widget cpu")},
    {N_("Bildirimler"),        RGB(255, 59, 48),   "B", N_("bildirim rahatsiz etme uyari")},
    {N_("Ses"),                RGB(255, 45, 85),   "S", N_("ses seviye sessiz hoparlor hda ac97 akor")},
    {N_("Ağ ve İnternet"),     RGB(0, 122, 255),   "A", N_("ag internet ethernet ip dhcp dns mac ping")},
    {N_("Klavye"),             RGB(142, 142, 147), "K", N_("klavye turkce ingilizce tekrar kisayol")},
    {N_("Fare ve İmleç"),      RGB(142, 142, 147), "F", N_("fare imlec hiz cift tik kaydirma solak")},
    {N_("Tarih ve Saat"),      RGB(255, 149, 0),   "T", N_("tarih saat dilim ntp saniye")},
    {N_("Kullanıcılar"),       RGB(52, 199, 89),   "U", N_("kullanici hesap parola kilit oturum yonetici")},
    {N_("Depolama"),           RGB(120, 120, 128), "L", N_("depolama disk lumfs cow cop kutusu sync")},
    {N_("Genel"),              RGB(100, 100, 108), "i", N_("genel sistem islemci bellek aygit hakkinda kapat dil")},
};
#define NPAGES ((int)(sizeof pages / sizeof pages[0]))

static char ascii_fold(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return (char)(cp + 32);
    switch (cp) {
    case 0x131: case 0x130: case 'I': return 'i';
    case 0x11F: case 0x11E: return 'g';
    case 0xFC:  case 0xDC:  return 'u';
    case 0x15F: case 0x15E: return 's';
    case 0xF6:  case 0xD6:  return 'o';
    case 0xE7:  case 0xC7:  return 'c';
    case 0xE2:  case 0xC2:  return 'a';
    default: return cp < 128 ? (char)cp : '?';
    }
}

static void fold_str(const char *s, char *out, size_t max) {
    size_t o = 0;
    while (*s && o + 1 < max) out[o++] = ascii_fold(utf8_next(&s));
    out[o] = '\0';
}

static bool page_matches(int i, const char *q) {
    if (!q[0]) return true;
    char fq[64], fn[64];
    fold_str(q, fq, sizeof fq);
    fold_str(_(pages[i].name), fn, sizeof fn);
    size_t ql = strlen(fq);
    for (const char *p = fn; *p; p++) if (!strncmp(p, fq, ql)) return true;
    for (const char *p = _(pages[i].kw); *p; p++) if (!strncmp(p, fq, ql)) return true;
    return false;
}

/* ------------------------------------------------------------ bilesen cizicileri */
static void card(int y, int rows) {
    ui_card(c, rect_make(CX, y, CW, rows * ROW));
    for (int i = 1; i < rows; i++) gfx_fill(c, CX + 16, y + i * ROW, CW - 16, 1, UI_LINE);
}

static void section(int *y, const char *t) {
    gfx_text_bold(c, CX + 4, *y, t, UI_DIM);
    *y += 22;
}

static void row_label(int y, const char *label, const char *desc) {
    if (desc) {
        gfx_text(c, CX + 16, y + 5, label, UI_TEXT);
        ui_text_clip(c, CX + 16, y + 23, CW - 90, desc, UI_DIM);
    } else {
        gfx_text(c, CX + 16, y + (ROW - FONT_H) / 2, label, UI_TEXT);
    }
}

static void row_toggle(int y, const char *label, const char *desc, const char *key) {
    row_label(y, label, desc);
    rect_t s = ui_switch_rect(CX + CW - 58, y + 10);
    ui_switch(c, s.x, s.y, g(key) != 0);
    reg(s, K_TOGGLE, key, 0, 0);
}

static void row_slider_unit(int y, const char *label, const char *key, int mn, int mx, const char *unit) {
    int val = (drag >= 0 && ctls[drag].key && !strcmp(ctls[drag].key, key)) ? drag_val : g(key);
    gfx_text(c, CX + 16, y + (ROW - FONT_H) / 2, label, UI_TEXT);
    char vb[24];
    snprintf(vb, sizeof vb, "%d%s", val, unit ? unit : "");
    int vw = gfx_text_width(vb);
    gfx_text_bold(c, CX + CW - 16 - vw, y + (ROW - FONT_H) / 2, vb, UI_ACCENT);
    int sx = CX + 200, sw = CW - 200 - 80;
    if (sw < 80) sw = 80;
    rect_t s = rect_make(sx, y + 6, sw, ROW - 12);
    ui_slider(c, s, val, mn, mx);
    reg(s, K_SLIDER, key, mn, mx);
}

static void row_seg(int y, const char *label, const char *key, const char **items, const int *vals, int n, int w) {
    gfx_text(c, CX + 16, y + (ROW - FONT_H) / 2, label, UI_TEXT);
    rect_t s = rect_make(CX + CW - 16 - w, y + 8, w, ROW - 16);
    int sel = 0, v = g(key);
    for (int i = 0; i < n; i++) if (vals[i] == v) sel = i;
    ui_segment(c, s, items, n, sel);
    for (int i = 0; i < n; i++) reg(rect_make(s.x + i * (w / n), s.y, w / n, s.h), K_PICK, key, vals[i], 0);
}

static void row_value(int y, const char *label, const char *val) {
    gfx_text(c, CX + 16, y + (ROW - FONT_H) / 2, label, UI_TEXT);
    int w = gfx_text_width(val);
    if (w > CW - 190) w = CW - 190;
    ui_text_clip(c, CX + CW - 16 - w, y + (ROW - FONT_H) / 2, w, val, UI_DIM);
}

static rect_t button(int x, int y, int w, const char *label, int id, bool primary) {
    rect_t r = rect_make(x, y, w, 30);
    ui_button(c, r, label, primary);
    reg(r, K_BUTTON, 0, id, 0);
    return r;
}

static void field(int x, int y, int w, int id, bool secret, const char *placeholder) {
    rect_t r = rect_make(x, y, w, 30);
    bool f = focus == id;
    gfx_round(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 7, f ? UI_ACCENT : UI_LINE);
    gfx_round(c, r.x, r.y, r.w, r.h, 6, UI_WHITE);
    char shown[96];
    if (secret) {
        int n = utf8_len(fields[id].text), k = 0;
        for (int i = 0; i < n && k < 90; i++) k += utf8_encode(0x2022, shown + k);
        shown[k] = '\0';
    } else snprintf(shown, sizeof shown, "%s", fields[id].text);
    rect_t old = c->clip;
    gfx_clip(c, rect_intersect(old, rect_make(r.x + 6, r.y, r.w - 12, r.h)));
    if (!shown[0] && !f) gfx_text(c, r.x + 10, r.y + 7, placeholder, UI_DIM);
    int tw = gfx_text(c, r.x + 10, r.y + 7, shown, UI_TEXT);
    if (f) gfx_fill(c, r.x + 10 + tw, r.y + 7, 2, 16, UI_ACCENT);
    c->clip = old;
    reg(r, K_FIELD, 0, id, 0);
}

/* ------------------------------------------------------------ internetten duvar kagitlari
 * Unsplash fotograflari (ucretsiz lisans). Onizlemeler ~/.onbellek'te saklanir,
 * secilen fotograf tam cozunurlukte ~/Resimler/Duvar/<ad>.jpg olarak indirilir. */
static const struct { const char *id, *file, *name; } online_wp[] = {
    {"1506744038136-46273834b3fb", "vadi", N_("Vadi")},
    {"1470071459604-3b5ec3a7fe05", "bulutlar", N_("Bulutlar")},
    {"1501785888041-af3ef285b470", "gol", N_("Göl")},
    {"1441974231531-c6227db76b6e", "orman", N_("Orman")},
    {"1500530855697-b586d89ba3ee", "kanyon", N_("Kanyon")},
    {"1469474968028-56623f02e42e", "sisli", N_("Sisli Dağlar")},
    {"1507525428034-b723cf961d3e", "sahil", N_("Sahil")},
    {"1472214103451-9374bd1c798e", "cember", N_("Çember")},
    {"1519681393784-d120267933ba", "samanyolu", N_("Samanyolu")},
    {"1501854140801-50d01698950b", "tepeler", N_("Yeşil Tepeler")},
    {"1433086966358-54859d0ed716", "selale", N_("Şelale")},
    {"1444080748397-f442aa95c3e5", "yildizlar", N_("Yıldızlar")},
};
#define N_ONLINE ((int)(sizeof online_wp / sizeof online_wp[0]))
static uint32_t *online_th[N_ONLINE];
static bool online_cache_checked, online_fetched;
static void draw(void);

static void online_paths(int i, char *full, size_t fn, char *prev, size_t pn) {
    if (full) snprintf(full, fn, "%s/Resimler/Duvar/%s.jpg", home_dir(), online_wp[i].file);
    if (prev) snprintf(prev, pn, "%s/.onbellek/duvar_%s.jpg", home_dir(), online_wp[i].file);
}

static uint32_t *make_thumb(const uint32_t *img, int w, int h) {
    uint32_t *t = malloc(TH_W * TH_H * 4);
    if (!t) return 0;
    int dw = TH_W, dh = h * TH_W / w;
    if (dh < TH_H) { dh = TH_H; dw = w * TH_H / h; }
    codec_blit_bilinear(t, TH_W, 0, 0, TH_W, TH_H, (TH_W - dw) / 2, (TH_H - dh) / 2, dw, dh, img, w, h);
    return t;
}

static bool write_file(const char *path, const void *data, long n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return false;
    bool ok = write(fd, data, (size_t)n) == n;
    close(fd);
    return ok;
}

/* fetch=false: sadece onbellekteki onizlemeler; true: eksikleri internetten al */
static int load_online_thumbs(bool fetch) {
    char prev[LUM_PATH_MAX], dir[LUM_PATH_MAX];
    snprintf(dir, sizeof dir, "%s/.onbellek", home_dir());
    if (fetch) mkdir(dir);
    int fails = 0;
    for (int i = 0; i < N_ONLINE; i++) {
        if (online_th[i]) continue;
        online_paths(i, 0, 0, prev, sizeof prev);
        struct image_info inf;
        uint32_t *img = codec_load_image(prev, &inf, 0);
        if (!img && fetch) {
            char url[200], m[96];
            snprintf(m, sizeof m, _("Önizlemeler indiriliyor... (%d/%d)"), i + 1, N_ONLINE);
            say(m, UI_DIM);
            draw();
            snprintf(url, sizeof url, "https://images.unsplash.com/photo-%s?w=%d&h=%d&fit=crop&fm=jpg&q=70",
                     online_wp[i].id, TH_W * 2, TH_H * 2);
            struct http_resp r;
            if (http_get(url, &r, 1 << 20, 0, 0) == 0 && r.status == 200) {
                img = codec_decode_image((const uint8_t *)r.body, (size_t)r.len, &inf);
                if (img) write_file(prev, r.body, r.len);
            } else {
                fails++;
                snprintf(msg, sizeof msg, _("İnternet hatası: %s"), r.err[0] ? r.err : _("sunucu yanıt vermedi"));
                msg_col = UI_RED;
                http_free(&r);
                if (r.err[0] && strstr(r.err, "DNS")) return fails;   /* ag yok: bosuna deneme */
                continue;
            }
            http_free(&r);
        }
        if (img) { online_th[i] = make_thumb(img, inf.width, inf.height); free(img); }
    }
    return fails;
}

static void dl_progress(long got, long total, void *ctx) {
    static long last;
    if (got - last < 48 * 1024 && got != total) return;
    last = got;
    char m[96];
    if (total > 0) snprintf(m, sizeof m, _("%s indiriliyor... %%%ld"), (const char *)ctx, got * 100 / total);
    else snprintf(m, sizeof m, _("%s indiriliyor... %ld KB"), (const char *)ctx, got / 1024);
    say(m, UI_DIM);
    draw();
}

static void pick_online(int i) {
    char full[LUM_PATH_MAX], dir[LUM_PATH_MAX];
    online_paths(i, full, sizeof full, 0, 0);
    struct lum_stat st;
    if (stat(full, &st) < 0) {
        snprintf(dir, sizeof dir, "%s/Resimler", home_dir());
        mkdir(dir);
        snprintf(dir, sizeof dir, "%s/Resimler/Duvar", home_dir());
        mkdir(dir);
        /* ekran boyutuna yakin cozunurluk (en fazla 2048: codec siniri) */
        struct gui_info gi;
        int sw = 1920;
        if (gui_info(&gi) == 0 && gi.width > 0) sw = gi.width <= 1280 ? 1280 : gi.width <= 1600 ? 1600 : 1920;
        char url[200];
        snprintf(url, sizeof url, "https://images.unsplash.com/photo-%s?w=%d&fm=jpg&q=82", online_wp[i].id, sw);
        struct http_resp r;
        if (http_get(url, &r, 8 << 20, dl_progress, (void *)_(online_wp[i].name)) < 0 || r.status != 200) {
            char m[112];
            snprintf(m, sizeof m, _("İndirilemedi: %s"), r.err[0] ? r.err : _("sunucu hatası"));
            say(m, UI_RED);
            http_free(&r);
            return;
        }
        bool ok = write_file(full, r.body, r.len);
        http_free(&r);
        if (!ok) { say(_("Dosya kaydedilemedi (disk dolu ya da izin yok)."), UI_RED); return; }
    }
    say(_("Duvar kâğıdı ayarlandı. Dosya: Resimler/Duvar"), UI_GREEN);
    cset("duvarkagidi_resim", full);
}

/* ------------------------------------------------------------ eylemler */
enum {
    B_NOTIFY_TEST = 1, B_DHCP, B_NETTEST, B_NTP, B_SAVE_HOST, B_SAVE_PW, B_CLEAR_PW,
    B_LOCK, B_LOGOUT, B_ADD_USER, B_TOGGLE_ADMIN, B_EMPTY_TRASH, B_SYNC_FS,
    B_REBOOT, B_SHUTDOWN, B_PLAY_STARTUP, B_ONLINE_LOAD, B_WP_PATTERN, B_SHARE_TOGGLE, B_SHARE_PW,
    B_AUTH, B_ROOT_SET, B_ROOT_LOCK, B_WIFI_SCAN, B_WIFI_JOIN, B_WIFI_OFF, B_WIFI_FORGET,
};

/* ---- Wi-Fi durumu (Ag sayfasi) */
static struct lum_wifi_ag wnets[16];
static int nwnets, wifi_sel = -1;
static char wifi_sel_ssid[33];
static uint64_t wifi_scan_t, wifi_list_t;
static bool wifi_started;

struct fs_scan { long bytes; uint64_t shared_blks; };

static void scan_tree(const char *path, int depth, struct fs_scan *out) {
    struct lum_dirent e;
    char p[LUM_PATH_MAX];
    for (int i = 0; readdir(path, i, &e) > 0; i++) {
        snprintf(p, sizeof p, "%s/%s", strcmp(path, "/") ? path : "", e.name);
        if (e.type == FT_DIR) {
            if (depth < 6) scan_tree(p, depth + 1, out);
        } else {
            out->bytes += (long)e.size;
            struct lum_stat st;
            if (stat(p, &st) == 0) out->shared_blks += st.shared_blocks;
        }
    }
}

static int rm_rec(const char *path) {
    struct lum_stat st;
    if (stat(path, &st) < 0) return -1;
    if (st.type == FT_DIR) {
        struct lum_dirent e;
        char child[LUM_PATH_MAX];
        while (readdir(path, 0, &e) > 0) {
            snprintf(child, sizeof child, "%s/%s", path, e.name);
            if (rm_rec(child) < 0) return -1;
        }
    }
    return unlink(path);
}

static void draw(void);
static void busy(const char *m) { say(m, UI_DIM); draw(); }

static void net_test(void) {
    struct lum_netinfo n;
    net_info(&n);
    if (!n.configured) { say(_("Ağ bağlı değil: önce DHCP ile adres alınmalı."), UI_RED); return; }
    busy(_("Ağ geçidine ping gönderiliyor…"));
    long t1 = net_ping(n.gw, 2000);
    busy(_("DNS sorgulanıyor (example.com)…"));
    uint32_t ip = 0;
    int r = net_resolve("example.com", &ip);
    long t2 = r == 0 ? net_ping(ip, 2000) : -1;
    char b[112];
    if (t1 < 0) snprintf(b, sizeof b, _("Ağ geçidi yanıt vermiyor."));
    else if (r < 0) snprintf(b, sizeof b, _("Ağ geçidi %ld ms; DNS yanıt vermedi."), t1);
    else if (t2 < 0) snprintf(b, sizeof b, _("Ağ geçidi %ld ms, DNS çözümlendi (dış ICMP kapalı olabilir)."), t1);
    else snprintf(b, sizeof b, _("İnternet hazır: ağ geçidi %ld ms, example.com %ld ms."), t1, t2);
    say(b, t1 >= 0 && r == 0 ? UI_GREEN : UI_RED);
}

static void apply_resolution(int w, int h) {
    long r = wm_ctl(WMCTL_SET_RES, ((long)w << 16) | h);
    if (r == 0) {
        ui_theme_load();
        char b[96];
        snprintf(b, sizeof b, _("Ekran çözünürlüğü %d × %d olarak canlı uygulandı."), w, h);
        say(b, UI_GREEN);
    } else if (r == 1) {
        char b[96];
        snprintf(b, sizeof b, _("%d × %d açılış ayarına kaydedildi; yeniden başlatınca etkinleşecek."), w, h);
        say(b, UI_ORANGE);
    } else {
        say(_("Çözünürlük değiştirilemedi (yönetici yetkisi ya da sürücü sınırı)."), UI_RED);
    }
}

static void action(int id) {
    switch (id) {
    case B_NOTIFY_TEST: wm_ctl(WMCTL_NOTIFY_TEST, 0); break;
    case B_DHCP:
        busy(_("DHCP ile adres isteniyor…"));
        say(net_dhcp() == 0 ? _("Ağ adresi başarıyla yenilendi.") : _("DHCP sunucusu yanıt vermedi."), UI_GREEN);
        break;
    case B_NETTEST: net_test(); break;
    case B_NTP: {
        busy(_("Saat sunucusuna bağlanılıyor (pool.ntp.org)…"));
        long t = net_ntp();
        say(t > 0 ? _("Sistem saati internetten eşitlendi.") : _("Saat sunucusuna ulaşılamadı."), t > 0 ? UI_GREEN : UI_RED);
        break;
    }
    case B_SAVE_HOST:
        if (fields[F_HOST].text[0]) cset("bilgisayar", fields[F_HOST].text);
        say(_("Bilgisayar adı güncellendi."), UI_GREEN);
        focus = -1;
        break;
    case B_SHARE_TOGGLE:
    case B_SHARE_PW: {
        char addr[128];
        int st = (int)wm_ctl_str(WMCTL_SHARING, -1, "", addr, sizeof addr);
        bool turn_on = id == B_SHARE_PW || !(st > 0 && (st & SHARE_ON));
        if (turn_on && !(st > 0 && (st & SHARE_HAS_PW)) && strlen(fields[F_VNC].text) < 4) {
            say(_("Önce en az 4 karakterlik bir paylaşım parolası yaz."), UI_RED);
            focus = F_VNC;
            break;
        }
        long r = wm_ctl_str(WMCTL_SHARING, turn_on ? 1 : 0, turn_on ? fields[F_VNC].text : "", addr, sizeof addr);
        if (r == -E_PERM) say(_("Ekran paylaşımını yalnızca yönetici açabilir."), UI_RED);
        else if (r == -E_INVAL) say(_("Parola 4-32 karakter olmalı."), UI_RED);
        else if (r < 0) say(_("Ekran paylaşımı ayarlanamadı."), UI_RED);
        else if (turn_on) {
            char m[112];
            snprintf(m, sizeof m, _("Ekran paylaşımı açık: VNC istemcisiyle %s adresine bağlan."), addr);
            say(m, UI_GREEN);
        } else say(_("Ekran paylaşımı kapatıldı."), UI_GREEN);
        fields[F_VNC].text[0] = 0; fields[F_VNC].len = 0;
        break;
    }
    case B_ONLINE_LOAD: {
        online_fetched = true;
        int f = load_online_thumbs(true);
        if (!f) say(_("Galeri hazır. Bir fotoğrafa tıkla: indirilir ve duvar kâğıdı olur."), UI_GREEN);
        break;
    }
    case B_WP_PATTERN:
        cset("duvarkagidi_resim", "");
        say(_("Çizilen desen duvar kâğıdına dönüldü."), UI_GREEN);
        break;
    case B_SAVE_PW: {
        char spec[128];
        snprintf(spec, sizeof spec, "%s:%s:%s", sess_user, fields[F_OLD].text, fields[F_PASS].text);
        long r = wm_ctl_str(WMCTL_USER_PASSWD, 0, spec, 0, 0);
        if (r < 0) { say(_("Parola değiştirilemedi: mevcut parola yanlış."), UI_RED); break; }
        fields[F_OLD].text[0] = '\0'; fields[F_OLD].len = 0;
#ifdef LUM_LINUX
        say(fields[F_PASS].text[0] ? _("Parola kaydedildi (/etc/shadow, SHA-512).") : _("Parola kaldırıldı."), UI_GREEN);
#else
        say(fields[F_PASS].text[0] ? _("Parola SHA-256 ile şifrelenerek kaydedildi.") : _("Parola kaldırıldı."), UI_GREEN);
#endif
        fields[F_PASS].text[0] = '\0'; fields[F_PASS].len = 0;
        focus = -1;
        break;
    }
    case B_CLEAR_PW: {
        char spec[64];
        snprintf(spec, sizeof spec, "%s:%s:", sess_user, fields[F_OLD].text);
        if (wm_ctl_str(WMCTL_USER_PASSWD, 0, spec, 0, 0) < 0) { say(_("Parola kaldırılamadı: mevcut parola yanlış."), UI_RED); break; }
        fields[F_OLD].text[0] = '\0'; fields[F_OLD].len = 0;
        say(_("Parola kaldırıldı: giriş için Enter yeterli."), UI_GREEN);
        break;
    }
    case B_TOGGLE_ADMIN: new_admin = !new_admin; break;
    case B_WIFI_SCAN:
        if (wifi_tara() == 0) { say(_("Kablosuz ağlar taranıyor…"), UI_DIM); wifi_scan_t = uptime_ms(); wifi_list_t = 0; }
        else say(_("Tarama başlatılamadı (kablosuz hizmet hazır değil)."), UI_RED);
        break;
    case B_WIFI_OFF:
        wifi_kes();
        say(_("Kablosuz bağlantı kesildi."), UI_GREEN);
        wifi_list_t = 0;
        break;
    case B_WIFI_FORGET:
        if (wifi_sel_ssid[0] && wifi_unut(wifi_sel_ssid) == 0) {
            say(_("Ağ unutuldu: parolası silindi."), UI_GREEN);
            wifi_sel = -1;
            wifi_list_t = 0;
        }
        break;
    case B_WIFI_JOIN: {
        if (!wifi_sel_ssid[0]) break;
        int r = wifi_baglan(wifi_sel_ssid, fields[F_WIFI_PW].text[0] ? fields[F_WIFI_PW].text : 0);
        memset(fields[F_WIFI_PW].text, 0, sizeof fields[F_WIFI_PW].text);
        fields[F_WIFI_PW].len = 0;
        if (r == -E_INVAL) say(_("WPA parolası 8-63 karakter olmalı."), UI_RED);
        else if (r < 0) say(_("Bağlanılamadı (kablosuz hizmet yanıt vermedi)."), UI_RED);
        else { say(_("Bağlanıyor… Parola yanlışsa birkaç saniye içinde bağlantı kurulamaz."), UI_DIM); wifi_sel = -1; }
        focus = -1;
        wifi_list_t = 0;
        break;
    }
    case B_AUTH: {
        char spec[128];
        snprintf(spec, sizeof spec, "%s:%s", fields[F_AUTH_NM].text, fields[F_AUTH_PW].text);
        long r = wm_ctl_str(WMCTL_AUTH, 0, spec, 0, 0);
        memset(spec, 0, sizeof spec);
        fields[F_AUTH_PW].text[0] = '\0'; fields[F_AUTH_PW].len = 0;
        if (r == -E_AGAIN) { say(_("Çok hızlı deneme: birkaç saniye bekle."), UI_RED); break; }
        if (r < 0) { say(_("Yönetici adı ya da parolası yanlış (yönetici: sudo grubundaki bir hesap)."), UI_RED); break; }
        reload_account_list();
        say(_("Kilit açıldı: 5 dakika boyunca yönetici ayarlarını değiştirebilirsin."), UI_GREEN);
        focus = -1;
        break;
    }
    case B_ROOT_SET: {
        if (strlen(fields[F_ROOT_PW].text) < 4) { say(_("root parolası en az 4 karakter olmalı."), UI_RED); break; }
        char spec[96];
        snprintf(spec, sizeof spec, "root::%s", fields[F_ROOT_PW].text);
        long r = wm_ctl_str(WMCTL_USER_PASSWD, 0, spec, 0, 0);
        memset(spec, 0, sizeof spec);
        fields[F_ROOT_PW].text[0] = '\0'; fields[F_ROOT_PW].len = 0;
        if (r < 0) { say(_("root parolası ayarlanamadı (yönetici izni gerekir)."), UI_RED); break; }
        reload_account_list();
        say(_("root hesabı etkin: giriş ekranında 'Diğer Kullanıcı' ile ya da 'su' ile kullanılabilir."), UI_GREEN);
        focus = -1;
        break;
    }
    case B_ROOT_LOCK:
        if (wm_ctl_str(WMCTL_USER_LOCK, 0, "root", 0, 0) < 0) { say(_("root kilitlenemedi (yönetici izni gerekir)."), UI_RED); break; }
        reload_account_list();
        say(_("root hesabı devre dışı. Yönetici işleri için sudo kullan."), UI_GREEN);
        break;
    case B_ADD_USER: {
        if (!fields[F_NEW_ID].text[0]) { say(_("Kullanıcı adı boş olamaz (küçük harf/rakam)."), UI_RED); break; }
        char spec[160];
        snprintf(spec, sizeof spec, "%s:%s:%s:%d",
                 fields[F_NEW_ID].text,
                 fields[F_NEW_NM].text[0] ? fields[F_NEW_NM].text : fields[F_NEW_ID].text,
                 fields[F_NEW_PW].text,
                 new_admin ? 1 : 0);
        long uid = wm_ctl_str(WMCTL_USER_ADD, 0, spec, 0, 0);
        if (uid < 0) {
            say(uid == -E_EXIST ? _("Bu kullanıcı adı zaten var.") :
                uid == -E_PERM ? _("Kullanıcı eklemek için yönetici yetkisi gerekir.") :
                _("Geçersiz kullanıcı adı (küçük harfle başlamalı; a-z, 0-9, - ve _)."), UI_RED);
            break;
        }
        char b[96];
        snprintf(b, sizeof b, _("'%s' hesabı (UID %ld) ve ev dizini oluşturuldu."), fields[F_NEW_ID].text, uid);
        say(b, UI_GREEN);
        fields[F_NEW_ID].text[0] = fields[F_NEW_NM].text[0] = fields[F_NEW_PW].text[0] = '\0';
        fields[F_NEW_ID].len = fields[F_NEW_NM].len = fields[F_NEW_PW].len = 0;
        focus = -1;
        reload_account_list();
        break;
    }
    case B_LOCK:   wm_ctl(WMCTL_LOCK, 0); break;
    case B_LOGOUT: wm_ctl(WMCTL_LOGOUT, 0); break;
    case B_SYNC_FS:
        sync();
        say(_("LumFS önbelleği ve referans tabloları diske yazıldı."), UI_GREEN);
        break;
    case B_EMPTY_TRASH: {
        struct lum_dirent e;
        int n = 0;
        while (readdir(trash_path, 0, &e) > 0) {
            char p[LUM_PATH_MAX];
            snprintf(p, sizeof p, "%s/%s", trash_path, e.name);
            if (rm_rec(p) < 0) break;
            n++;
        }
        sync();
        char b[64];
        snprintf(b, sizeof b, _("Çöp Kutusu boşaltıldı (%d öğe)."), n);
        say(b, UI_GREEN);
        break;
    }
    case B_REBOOT:   sync(); wm_ctl(WMCTL_POWEROFF, 1); break;
    case B_SHUTDOWN: sync(); wm_ctl(WMCTL_POWEROFF, 0); break;
    case B_PLAY_STARTUP: sound_play(SOUND_STARTUP); break;
    }
}

/* ------------------------------------------------------------ sayfa icerikleri */
static int page_appearance(int y) {
    build_thumbs();
    section(&y, _("Görünüm Modu"));
    static const char *tn[2] = {N_("Açık Mod"), N_("Koyu Mod")};
    int wp = g("duvarkagidi") % WALLPAPER_COUNT;
    for (int i = 0; i < 2; i++) {
        rect_t r = rect_make(CX + i * 168, y, 148, 88);
        bool sel = g("tema") == i;
        gfx_round(c, r.x - 3, r.y - 3, r.w + 6, r.h + 6, 11, sel ? UI_ACCENT : UI_LINE);
        gfx_round(c, r.x, r.y, r.w, r.h, 8, i ? RGB(24, 24, 28) : RGB(230, 234, 242));
        gfx_blit(c, r.x + 12, r.y + 7, wp_thumbs[wp], TH_W, TH_H, TH_W);
        uint32_t wbg = i ? RGB(40, 40, 46) : RGB(250, 250, 252), wbar = i ? RGB(60, 60, 68) : RGB(226, 226, 230);
        gfx_round(c, r.x + 24, r.y + 18, 100, 56, 6, wbg);
        gfx_round(c, r.x + 24, r.y + 18, 100, 13, 6, wbar);
        for (int k = 0; k < 3; k++) gfx_circle(c, r.x + 32 + k * 8, r.y + 24, 2, k == 0 ? UI_RED : k == 1 ? UI_ORANGE : UI_GREEN);
        gfx_round(c, r.x + 34, r.y + 39, 46, 6, 3, UI_ACCENT);
        gfx_round(c, r.x + 34, r.y + 50, 74, 5, 2, i ? RGB(92, 92, 100) : RGB(210, 210, 216));
        gfx_round(c, r.x + 34, r.y + 60, 58, 5, 2, i ? RGB(92, 92, 100) : RGB(210, 210, 216));
        gfx_text_bold(c, r.x + (r.w - gfx_text_width(_(tn[i]))) / 2, r.y + r.h + 8, _(tn[i]), sel ? UI_ACCENT : UI_TEXT);
        reg(rect_make(r.x, r.y, r.w, r.h + 26), K_PICK, "tema", i, 0);
    }
    y += 126;

    section(&y, _("Vurgu Rengi"));
    ui_card(c, rect_make(CX, y, CW, 48));
    static const uint32_t ac[8] = {RGB(0, 122, 255), RGB(175, 82, 222), RGB(255, 45, 85), RGB(255, 59, 48),
                                   RGB(255, 149, 0), RGB(255, 204, 0), RGB(40, 205, 65), RGB(142, 142, 147)};
    static const char *an[8] = {N_("Mavi"), N_("Mor"), N_("Pembe"), N_("Kırmızı"), N_("Turuncu"), N_("Sarı"), N_("Yeşil"), N_("Grafit")};
    int cur = g("vurgu") & 7;
    for (int i = 0; i < 8; i++) {
        int cx = CX + 26 + i * 38, cy = y + 24;
        if (i == cur) gfx_circle(c, cx, cy, 14, UI_TEXT);
        gfx_circle(c, cx, cy, 12, UI_PANEL);
        gfx_circle(c, cx, cy, 10, ac[i]);
        if (i == cur) gfx_circle(c, cx, cy, 4, RGB(255, 255, 255));
        reg(rect_make(cx - 15, cy - 15, 30, 30), K_PICK, "vurgu", i, 0);
    }
    gfx_text_bold(c, CX + CW - 18 - gfx_text_width(_(an[cur])), y + 16, _(an[cur]), UI_ACCENT);
    y += 64;

    const char *cur_img = cget("duvarkagidi_resim", "");
    section(&y, _("Masaüstü Duvar Kâğıdı (6 Sahne)"));
    int cols = CW >= 430 ? 3 : 2;
    int gap = (CW - cols * TH_W) / (cols > 1 ? cols - 1 : 1);
    if (gap > 26) gap = 26;
    for (int i = 0; i < WALLPAPER_COUNT; i++) {
        int col = i % cols, row = i / cols;
        rect_t r = rect_make(CX + col * (TH_W + gap), y + row * (TH_H + 30), TH_W, TH_H);
        bool sel = !cur_img[0] && (g("duvarkagidi") % WALLPAPER_COUNT) == i;
        if (sel) gfx_round(c, r.x - 3, r.y - 3, r.w + 6, r.h + 6, 8, UI_ACCENT);
        else gfx_frame(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, UI_LINE);
        gfx_blit(c, r.x, r.y, wp_thumbs[i], TH_W, TH_H, TH_W);
        const char *n = gfx_wallpaper_name(i);
        gfx_text(c, r.x + (r.w - gfx_text_width(n)) / 2, r.y + r.h + 5, n, sel ? UI_ACCENT : UI_TEXT);
        reg(rect_make(r.x, r.y, r.w, r.h + 24), K_PICK, "duvarkagidi", i, 0);
    }
    int rows = (WALLPAPER_COUNT + cols - 1) / cols;
    y += rows * (TH_H + 30) + 10;

    /* ---- internetten fotograf duvar kagitlari */
    if (!online_cache_checked) { online_cache_checked = true; load_online_thumbs(false); }
    section(&y, _("Fotoğraf Duvar Kâğıtları (İnternet)"));
    int have = 0;
    for (int i = 0; i < N_ONLINE; i++) if (online_th[i]) have++;
    if (have < N_ONLINE && !online_fetched) {
        ui_card(c, rect_make(CX, y, CW, 56));
        gfx_text(c, CX + 14, y + 9, _("Unsplash'tan 12 doğa fotoğrafı (HTTPS)."), UI_TEXT);
        gfx_text(c, CX + 14, y + 29, _("Seçtiğin fotoğraf Resimler/Duvar'a iner."), UI_DIM);
        button(CX + CW - 150, y + 13, 136, _("Galeriyi Yükle"), B_ONLINE_LOAD, true);
        y += 70;
    }
    char full[LUM_PATH_MAX];
    int shown = 0;
    for (int i = 0; i < N_ONLINE; i++) {
        if (!online_th[i]) continue;
        int col = shown % cols, row = shown / cols;
        shown++;
        rect_t r = rect_make(CX + col * (TH_W + gap), y + row * (TH_H + 30), TH_W, TH_H);
        online_paths(i, full, sizeof full, 0, 0);
        bool sel = cur_img[0] && !strcmp(cur_img, full);
        struct lum_stat st;
        bool local = stat(full, &st) == 0;
        if (sel) gfx_round(c, r.x - 3, r.y - 3, r.w + 6, r.h + 6, 8, UI_ACCENT);
        else gfx_frame(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, UI_LINE);
        gfx_blit(c, r.x, r.y, online_th[i], TH_W, TH_H, TH_W);
        if (!local) {                                    /* indirilmedi: bulut rozeti */
            gfx_round(c, r.x + r.w - 26, r.y + 5, 21, 17, 8, RGB(0, 0, 0));
            gfx_fill(c, r.x + r.w - 16, r.y + 8, 2, 8, RGB(255, 255, 255));
            gfx_fill(c, r.x + r.w - 19, r.y + 13, 8, 2, RGB(255, 255, 255));
            gfx_fill(c, r.x + r.w - 17, r.y + 15, 4, 2, RGB(255, 255, 255));
            gfx_fill(c, r.x + r.w - 20, r.y + 18, 10, 1, RGB(255, 255, 255));
        }
        const char *n = _(online_wp[i].name);
        gfx_text(c, r.x + (r.w - gfx_text_width(n)) / 2, r.y + r.h + 5, n, sel ? UI_ACCENT : UI_TEXT);
        reg(rect_make(r.x, r.y, r.w, r.h + 24), K_ONLINE, 0, i, 0);
    }
    y += (shown + cols - 1) / cols * (TH_H + 30);
    if (cur_img[0]) {
        ui_card(c, rect_make(CX, y, CW, 44));
        char lbl[128];
        const char *b = strrchr(cur_img, '/');
        snprintf(lbl, sizeof lbl, _("Fotoğraf: %s"), b ? b + 1 : cur_img);
        ui_text_clip(c, CX + 14, y + 13, CW - 190, lbl, UI_TEXT);
        button(CX + CW - 150, y + 7, 136, _("Desene Dön"), B_WP_PATTERN, false);
        y += 54;
    }
    return y + 10;
}

static int page_display(int y) {
    struct gui_info gi;
    struct lum_fbinfo fbi;
    gui_info(&gi);
    bool has_fb = fb_info(&fbi) == 0;

    section(&y, _("Aktif Ekran Bağdaştırıcısı"));
    ui_card(c, rect_make(CX, y, CW, 62));
    gfx_round(c, CX + 16, y + 13, 52, 36, 6, UI_ACCENT);
    gfx_round(c, CX + 19, y + 16, 46, 26, 4, UI_PANEL);
    gfx_fill(c, CX + 34, y + 49, 16, 3, UI_DIM);
    char b[96];
    snprintf(b, sizeof b, _("%d × %d  •  %d-bit  (%s)"), gi.width, gi.height, gi.bpp, gi.driver);
    gfx_text_bold(c, CX + 82, y + 13, b, UI_TEXT);
    gfx_text(c, CX + 82, y + 34,
             (has_fb && fbi.can_switch) ? _("Canlı çözünürlük geçişi — tıkladığın anda uygulanır ve kaydedilir.")
                                        : _("Sabit ekran modu (VESA/EFI) — seçim bir sonraki açılışta uygulanır."),
             (has_fb && fbi.can_switch) ? UI_GREEN : UI_DIM);
    y += 78;

    section(&y, _("Ekran Çözünürlüğü Seç"));
    /* ekranin destekledigi modlar (Linux DRM: monitorun EDID listesi); yoksa yaygin boyutlar */
    static const struct { int w, h; } presets[] = {
        {1024, 768}, {1280, 720}, {1280, 800}, {1366, 768}, {1440, 900}, {1600, 900}, {1920, 1080}, {1920, 1200},
    };
    int nres = 0;
    struct { int w, h; } list[24];
    if (has_fb && fbi.nmodes > 1)
        for (int i = 0; i < fbi.nmodes && nres < 16; i++) { list[nres].w = fbi.modes[i].w; list[nres].h = fbi.modes[i].h; nres++; }
    else
        for (int i = 0; i < 8; i++) { list[nres].w = presets[i].w; list[nres].h = presets[i].h; nres++; }
    int cols = CW >= 520 ? 4 : 3;
    int bw = (CW - (cols - 1) * 10) / cols, bh = 54;
    for (int i = 0; i < nres; i++) {
        int col = i % cols, row = i / cols;
        rect_t r = rect_make(CX + col * (bw + 10), y + row * (bh + 10), bw, bh);
        bool cur = (gi.width == list[i].w && gi.height == list[i].h);
        gfx_round(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 9, cur ? UI_ACCENT : UI_LINE);
        gfx_round(c, r.x, r.y, r.w, r.h, 8, cur ? UI_SELECT : UI_PANEL);
        char res[24], tag[32];
        snprintf(res, sizeof res, "%d × %d", list[i].w, list[i].h);
        /* en-boy orani etiketi */
        /* en yakin bilinen en-boy orani (1366x768 gibi yuvarlak olmayanlar icin) */
        static const struct { int a, b; } ar[] = {{16, 9}, {16, 10}, {4, 3}, {5, 4}, {21, 9}, {3, 2}, {5, 3}, {32, 9}};
        int best = 0, bestd = 1 << 30;
        for (int k = 0; k < 8; k++) {
            int dd = list[i].w * ar[k].b * 1000 / (list[i].h * ar[k].a) - 1000;
            if (dd < 0) dd = -dd;
            if (dd < bestd) { bestd = dd; best = k; }
        }
        snprintf(tag, sizeof tag, "%s%d:%d", (has_fb && i == 0 && !strcmp(fbi.driver, "DRM/KMS")) ? _("Önerilen • ") : "",
                 ar[best].a, ar[best].b);
        gfx_text_bold(c, r.x + (r.w - gfx_text_width(res)) / 2, r.y + 10, res, cur ? UI_ACCENT : UI_TEXT);
        gfx_text(c, r.x + (r.w - gfx_text_width(tag)) / 2, r.y + 30, tag, UI_DIM);
        reg(r, K_RES, 0, list[i].w, list[i].h);
    }
    int rrows = (nres + cols - 1) / cols;
    y += rrows * (bh + 10) + 14;

    section(&y, _("Gece Işığı ve Hareket"));
    card(y, 3);
    row_toggle(y, _("Gece Işığı"), _("Mavi ışığı azaltıp ekranı sıcak kehribar tonuna kaydırır."), "gece");
    row_slider_unit(y + ROW, _("Renk sıcaklığı"), "gece_sicaklik", 10, 100, "%");
    row_toggle(y + 2 * ROW, _("Pencere Animasyonları"), _("60 FPS açılma, küçülme ve ekran geçiş efektleri."), "animasyon");
    return y + 3 * ROW + 16;
}

static int page_dock(int y) {
    section(&y, _("Dock Davranışı"));
    card(y, 2);
    row_slider_unit(y, _("Simge boyutu"), "dock_boyut", 36, 64, " px");
    row_toggle(y + ROW, _("İmleç Büyütmesi"), _("Fare yaklaştığında Dock simgeleri yumuşakça büyür."), "dock_buyutec");
    y += 2 * ROW + 20;
    section(&y, _("Masaüstü ve Menü Çubuğu"));
    card(y, 2);
    row_toggle(y, _("Masaüstü Widget'ları"), _("Analog saat, aylık takvim ve canlı sistem izleme kartları."), "widget");
    row_toggle(y + ROW, _("Menü çubuğunda CPU grafiği"), _("Sağ üstte son 20 saniyenin işlemci yükünü gösterir."), "menu_cpu");
    return y + 2 * ROW + 16;
}

static int page_notify(int y) {
    section(&y, _("Bildirim Merkezi"));
    card(y, 3);
    row_toggle(y, _("Bildirimlere izin ver"), _("Sağ üstten kayarak gelen sistem ve uygulama kartları."), "bildirim");
    row_toggle(y + ROW, _("Rahatsız Etme"), _("Açıkken hiçbir görsel bildirim ya da uyarı sesi çalmaz."), "rahatsiz_etme");
    row_toggle(y + 2 * ROW, _("Bildirim sesi çal"), _("Seçili uyarı tonunu bildirim geldiğinde oynatır."), "bildirim_sesi");
    y += 3 * ROW + 16;
    button(CX, y, 230, _("Deneme Bildirimi Gönder"), B_NOTIFY_TEST, true);
    return y + 46;
}

static int page_sound(int y) {
    struct lum_soundinfo si;
    memset(&si, 0, sizeof si);
    sound_info(&si);
    section(&y, _("Ses Çıkışı"));
    card(y, 3);
    row_value(y, _("Ses Denetleyicisi"), si.present ? si.device : _("Ses aygıtı bulunamadı"));
    row_slider_unit(y + ROW, _("Ana ses seviyesi"), "ses", 0, 100, "%");
    row_toggle(y + 2 * ROW, _("Tüm sesleri sustur"), 0, "sessiz");
    y += 3 * ROW + 20;
    section(&y, _("Uyarı Tonu (Dinlemek için tıkla)"));
    static const char *an[4] = {N_("Bildirim"), N_("Cam Tınısı"), N_("Pıt"), N_("Hata Sesi")};
    static const int av[4] = {SOUND_NOTIFY, SOUND_GLASS, SOUND_POP, SOUND_ERROR};
    card(y, 4);
    for (int i = 0; i < 4; i++) {
        int yy = y + i * ROW;
        bool sel = g("uyari_sesi") == av[i];
        gfx_text(c, CX + 44, yy + (ROW - FONT_H) / 2, _(an[i]), UI_TEXT);
        if (sel) {
            gfx_circle(c, CX + 24, yy + ROW / 2, 7, UI_ACCENT);
            gfx_circle(c, CX + 24, yy + ROW / 2, 3, RGB(255, 255, 255));
        } else {
            gfx_circle(c, CX + 24, yy + ROW / 2, 7, UI_LINE);
            gfx_circle(c, CX + 24, yy + ROW / 2, 6, UI_PANEL);
        }
        reg(rect_make(CX, yy, CW, ROW), K_PICK, "uyari_sesi", av[i], 1);
    }
    y += 4 * ROW + 20;
    card(y, 1);
    row_toggle(y, _("Oturum açılış akoru"), _("Masaüstüne giriş yapıldığında başlangıç müziği çalar."), "acilis_sesi");
    button(CX + CW - 170, y + 7, 96, _("Dinle"), B_PLAY_STARTUP, false);
    return y + ROW + 20;
}

#ifdef LUM_LINUX
static void signal_bars(int x, int y, int dbm, uint32_t on) {
    int lv = dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) gfx_round(c, x + i * 5, y + 12 - i * 4, 3, 4 + i * 4, 1, i < lv ? on : UI_LINE);
}

static int wifi_section(int y) {
    char ifn[32];
    section(&y, "Wi-Fi");
    if (wifi_arayuz(ifn, sizeof ifn) < 0) {
        ui_card(c, rect_make(CX, y, CW, 56));
        gfx_text_bold(c, CX + 16, y + 10, _("Kablosuz ağ kartı bulunamadı"), UI_TEXT);
        gfx_text(c, CX + 16, y + 30, _("Kart takılıysa sürücüsü ya da donanım yazılımı (firmware) eksik olabilir."), UI_DIM);
        return y + 72;
    }
    if (!wifi_started) { wm_ctl(WMCTL_ROOTOP, ROOTOP_WIFI); wifi_started = true; wifi_tara(); wifi_scan_t = uptime_ms(); }
    uint64_t now = uptime_ms();
    if (now - wifi_scan_t > 15000) { wifi_tara(); wifi_scan_t = now; }
    if (now - wifi_list_t > 2000) {
        int k = wifi_liste(wnets, 16);
        nwnets = k < 0 ? 0 : k;
        wifi_list_t = now;
    }
    struct lum_wifi_durum d;
    int dr = wifi_durum(&d);
    ui_card(c, rect_make(CX, y, CW, 60));
    uint32_t dot = dr < 0 ? UI_RED : d.durum == WIFI_BAGLI ? UI_GREEN : d.durum == WIFI_BAGLANIYOR ? UI_ORANGE : UI_DIM;
    gfx_circle(c, CX + 26, y + 30, 8, dot);
    char t[128];
    if (dr < 0) snprintf(t, sizeof t, "%s", _("Kablosuz hizmet başlatılamadı"));
    else if (d.durum == WIFI_BAGLI) snprintf(t, sizeof t, _("Bağlı: %s"), d.ssid);
    else if (d.durum == WIFI_BAGLANIYOR) snprintf(t, sizeof t, _("Bağlanıyor: %s…"), d.ssid);
    else snprintf(t, sizeof t, "%s", _("Bağlı değil"));
    ui_text_clip(c, CX + 46, y + 11, CW - 330, t, UI_TEXT);
    if (d.durum == WIFI_BAGLI && d.ip[0]) snprintf(t, sizeof t, "%s  •  %s", ifn, d.ip);
    else snprintf(t, sizeof t, "%s", ifn);
    gfx_text(c, CX + 46, y + 32, t, UI_DIM);
    button(CX + CW - 266, y + 15, 110, _("Tara"), B_WIFI_SCAN, false);
    if (d.durum == WIFI_BAGLI || d.durum == WIFI_BAGLANIYOR) button(CX + CW - 148, y + 15, 134, _("Bağlantıyı Kes"), B_WIFI_OFF, false);
    y += 72;
    if (!nwnets) {
        gfx_text(c, CX + 4, y, now - wifi_scan_t < 6000 ? _("Ağlar aranıyor…") : _("Çevrede kablosuz ağ bulunamadı."), UI_DIM);
        return y + 30;
    }
    int rows = nwnets > 8 ? 8 : nwnets;
    card(y, rows);
    for (int i = 0; i < rows; i++) {
        struct lum_wifi_ag *a = &wnets[i];
        int yy = y + i * ROW;
        bool sel = wifi_sel >= 0 && !strcmp(a->ssid, wifi_sel_ssid);
        if (sel) gfx_round(c, CX + 4, yy + 3, CW - 8, ROW - 6, 6, UI_SELECT);
        signal_bars(CX + 16, yy + (ROW - 16) / 2, a->sinyal, UI_TEXT);
        ui_text_clip(c, CX + 48, yy + (ROW - FONT_H) / 2, CW - 230, a->ssid, UI_TEXT);
        int rx = CX + CW - 16;
        if (a->guvenlik != WIFI_ACIK) {                 /* asma kilit */
            rx -= 12;
            gfx_round(c, rx, yy + ROW / 2 - 1, 11, 9, 2, UI_DIM);
            gfx_round(c, rx + 2, yy + ROW / 2 - 6, 7, 8, 3, UI_DIM);
            gfx_round(c, rx + 4, yy + ROW / 2 - 4, 3, 5, 1, sel ? UI_SELECT : UI_WHITE);
        }
        const char *tag = a->bagli ? _("Bağlı") : a->kayitli ? _("Kayıtlı") : a->guvenlik == WIFI_KURUMSAL ? _("Kurumsal") : "";
        if (tag[0]) gfx_text(c, rx - 10 - gfx_text_width(tag), yy + (ROW - FONT_H) / 2, tag, a->bagli ? UI_GREEN : UI_DIM);
        reg(rect_make(CX, yy, CW, ROW), K_WIFI, 0, i, 0);
    }
    y += rows * ROW + 10;
    if (wifi_sel >= 0) {                                /* secili ag icin islemler */
        struct lum_wifi_ag *a = 0;
        for (int i = 0; i < nwnets; i++) if (!strcmp(wnets[i].ssid, wifi_sel_ssid)) a = &wnets[i];
        if (!a) { wifi_sel = -1; return y; }
        if (a->guvenlik == WIFI_KURUMSAL) {
            gfx_text(c, CX + 4, y + 6, _("Kurumsal (802.1X) ağlar henüz desteklenmiyor."), UI_ORANGE);
            return y + 34;
        }
        if (!a->bagli && !a->kayitli && a->guvenlik != WIFI_ACIK) {
            snprintf(t, sizeof t, _("\"%s\" parolası"), a->ssid);
            ui_text_clip(c, CX + 4, y + 7, 200, t, UI_TEXT);
            field(CX + 210, y, 220, F_WIFI_PW, true, _("en az 8 karakter"));
            button(CX + 440, y, 110, _("Bağlan"), B_WIFI_JOIN, true);
        } else if (!a->bagli) {
            button(CX, y, 110, _("Bağlan"), B_WIFI_JOIN, true);
            if (a->kayitli) button(CX + 120, y, 110, _("Unut"), B_WIFI_FORGET, false);
        } else button(CX, y, 150, _("Bu Ağı Unut"), B_WIFI_FORGET, false);
        y += 44;
    }
    return y + 8;
}
#endif

static int page_network(int y) {
    struct lum_netinfo n;
    memset(&n, 0, sizeof n);
    net_info(&n);
    char b[80], a[16];
#ifdef LUM_LINUX
    y = wifi_section(y);
#endif
    section(&y, _("Ağ Durumu"));
    ui_card(c, rect_make(CX, y, CW, 64));
    uint32_t dot = !n.present ? UI_DIM : !n.link ? UI_RED : n.configured ? UI_GREEN : UI_ORANGE;
    gfx_circle(c, CX + 26, y + 32, 8, dot);
    gfx_text_bold(c, CX + 46, y + 13, n.present ? n.driver : _("Ağ kartı algılanmadı"), UI_TEXT);
    gfx_text(c, CX + 46, y + 34, !n.present ? _("Desteklenen donanım: Intel e1000 Gigabit Ethernet") : !n.link ? _("Kablo takılı değil")
                                 : n.configured ? _("Bağlı — IPv4 / TCP / DNS / NTP etkin") : _("DHCP adresi bekleniyor"), UI_DIM);
    y += 78;
    if (!n.present) return y;
    card(y, 6);
    ip_to_str(n.ip, a);   row_value(y,           _("IPv4 Adresi"), n.configured ? a : "-");
    ip_to_str(n.mask, a); row_value(y + ROW,     _("Alt Ağ Maskesi"), n.configured ? a : "-");
    ip_to_str(n.gw, a);   row_value(y + 2 * ROW, _("Varsayılan Ağ Geçidi"), n.configured ? a : "-");
    ip_to_str(n.dns, a);  row_value(y + 3 * ROW, _("DNS Sunucusu"), n.configured ? a : "-");
    snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    row_value(y + 4 * ROW, _("MAC Adresi"), b);
    char rx[16], tx[16];
    format_size(n.rx_bytes, rx, sizeof rx);
    format_size(n.tx_bytes, tx, sizeof tx);
    snprintf(b, sizeof b, _("↓ %s (%lu pkt)   ↑ %s (%lu pkt)"), rx, n.rx_packets, tx, n.tx_packets);
    row_value(y + 5 * ROW, _("Veri Trafiği"), b);
    y += 6 * ROW + 16;
    button(CX, y, 160, _("DHCP Yenile"), B_DHCP, false);
    button(CX + 172, y, 196, _("Bağlantıyı Test Et"), B_NETTEST, true);
    y += 46;

    /* ---- ekran paylasimi (VNC sunucusu) */
    char addr[128];
    int st = (int)wm_ctl_str(WMCTL_SHARING, -1, "", addr, sizeof addr);
    if (st < 0) st = 0;
    section(&y, _("Ekran Paylaşımı (VNC)"));
    card(y, 3);
    row_label(y, _("Ekran Paylaşımı"), _("Bu ekranı ağdaki başka bir bilgisayardan gör ve yönet"));
    rect_t sw = ui_switch_rect(CX + CW - 58, y + 10);
    ui_switch(c, sw.x, sw.y, (st & SHARE_ON) != 0);
    reg(sw, K_BUTTON, 0, B_SHARE_TOGGLE, 0);
    char v[160];
    if (st & SHARE_ON) snprintf(v, sizeof v, "%s%s", addr, st & SHARE_RUNNING ? "" : _(" (başlatılıyor)"));
    else snprintf(v, sizeof v, _("kapalı"));
    row_value(y + ROW, _("Bağlantı adresi"), v);
    row_value(y + 2 * ROW, _("Paylaşım parolası"), st & SHARE_HAS_PW ? "belirlendi" : "yok");
    y += 3 * ROW + 12;
    field(CX, y, 220, F_VNC, true, st & SHARE_HAS_PW ? _("Yeni paylaşım parolası") : _("Paylaşım parolası"));
    button(CX + 232, y, 150, (st & SHARE_ON) ? _("Parolayı Değiştir") : _("Kaydet ve Aç"), B_SHARE_PW, true);
    y += 40;
    gfx_text(c, CX, y, _("VNC görüntüyü şifrelemez: yalnızca güvendiğin yerel ağda kullan."), UI_DIM);
    gfx_text(c, CX, y + 20, _("İstemci: RealVNC, TigerVNC, macOS Ekran Paylaşma (vnc://adres)."), UI_DIM);
    return y + 50;
}

static int page_keyboard(int y) {
    section(&y, _("Klavye Düzeni ve Tekrar Hızı"));
    card(y, 3);
    static const char *ln[2] = {N_("Türkçe Q"), N_("İngilizce (ABD)")};
    static const int lv[2] = {0, 1};
    row_seg(y, _("Tuş Düzeni"), "klavye_us", ln, lv, 2, 260);
    row_slider_unit(y + ROW, _("Tekrar gecikmesi"), "tekrar_gecikme", 250, 1000, " ms");
    row_slider_unit(y + 2 * ROW, _("Tekrar hızı"), "tekrar_hiz", 2, 30, "/sn");
    y += 3 * ROW + 16;
    gfx_text(c, CX + 4, y + 7, _("Canlı deneme:"), UI_DIM);
    field(CX + 126, y, CW - 126, F_KBD, false, _("Yazın ya da Ctrl+C / Ctrl+V deneyin…"));
    y += 48;
    section(&y, _("Sistem Kısayolları"));
    static const char *k[][2] = {
        {N_("Alt + Boşluk"), N_("Spotlight uygulama arama")},
        {N_("Alt + Tab"), N_("Açık pencereler arasında geçiş")},
        {N_("Alt + Q / Alt + M"), N_("Aktif pencereyi kapat / küçült")},
        {N_("Ctrl + C / V / X"), N_("Sistem panosu kopyala / yapıştır / kes")},
        {N_("Yukarı / Aşağı / Tab"), N_("Kabukta geçmiş ve otomatik tamamlama")},
    };
    card(y, 5);
    for (int i = 0; i < 5; i++) row_value(y + i * ROW, _(k[i][1]), _(k[i][0]));
    return y + 5 * ROW + 16;
}

static int page_mouse(int y) {
    section(&y, _("Fare ve Dokunmatik Yüzey"));
    card(y, 4);
    row_slider_unit(y, _("İmleç hızı"), "fare_hiz", 0, 4, "x");
    row_slider_unit(y + ROW, _("Çift tıklama eşiği"), "cift_tik", 200, 900, " ms");
    row_toggle(y + 2 * ROW, _("Doğal kaydırma"), _("İçerik tekerlek hareketiyle ters/doğal yönde kayar."), "dogal_kaydirma");
    row_toggle(y + 3 * ROW, _("Sol el kipi"), _("Birincil ve ikincil fare tuşlarının yerini değiştirir."), "solak");
    y += 4 * ROW + 20;

    section(&y, _("Çift Tıklama Test Alanı"));
    rect_t box = rect_make(CX, y, CW, 56);
    ui_card(c, box);
    gfx_round(c, CX + 14, y + 10, 36, 36, 9, dbl_hits & 1 ? UI_GREEN : UI_ACCENT);
    char num[16];
    snprintf(num, sizeof num, "%d", dbl_hits);
    ui_text_center(c, rect_make(CX + 14, y + 10, 36, 36), num, RGB(255, 255, 255));
    gfx_text_bold(c, CX + 64, y + 11, _("Çift tıklama hızını test etmek için bu karta çift tıklayın"), UI_TEXT);
    gfx_text(c, CX + 64, y + 31, dbl_hits ? _("Harika! Çift tıklama algılandı.") : _("Henüz çift tıklanmadı."), dbl_hits ? UI_GREEN : UI_DIM);
    reg(box, K_DBLTEST, 0, 0, 0);
    return y + 72;
}

static int page_datetime(int y) {
    struct tm_lite tm;
    time_to_tm(time() + (uint64_t)TZ_OFFSET, &tm);
    static const char *mn[] = {"", N_("Ocak"), N_("Şubat"), N_("Mart"), N_("Nisan"), N_("Mayıs"), N_("Haziran"), N_("Temmuz"), N_("Ağustos"),
                               N_("Eylül"), N_("Ekim"), N_("Kasım"), N_("Aralık")};
    static const char *dn[] = {N_("Pazar"), N_("Pazartesi"), N_("Salı"), N_("Çarşamba"), N_("Perşembe"), N_("Cuma"), N_("Cumartesi")};
    char b[64];
    ui_card(c, rect_make(CX, y, CW, 76));
    snprintf(b, sizeof b, "%02d:%02d:%02d", tm.hour, tm.min, tm.sec);
    gfx_text_scaled(c, CX + 18, y + 10, b, UI_TEXT, 2);
    snprintf(b, sizeof b, "%d %s %d, %s", tm.day, _(mn[tm.mon]), tm.year, _(dn[tm.wday]));
    gfx_text(c, CX + 20, y + 48, b, UI_DIM);
    button(CX + CW - 208, y + 23, 192, _("NTP ile Eşitle"), B_NTP, true);
    y += 94;

    section(&y, _("Saat Dilimi"));
    static const struct { int m; const char *n; } tz[] = {
        {-300, N_("UTC-5  New York")}, {0, N_("UTC+0  Londra")}, {60, N_("UTC+1  Berlin, Paris")}, {120, N_("UTC+2  Atina, Kahire")},
        {180, N_("UTC+3  İstanbul, Ankara")}, {240, N_("UTC+4  Bakü, Dubai")}, {330, N_("UTC+5:30  Yeni Delhi")},
        {480, N_("UTC+8  Singapur, Pekin")}, {540, N_("UTC+9  Tokyo, Seul")}, {600, N_("UTC+10  Sidney")},
    };
    int half = CW / 2;
    ui_card(c, rect_make(CX, y, CW, 5 * 30 + 8));
    for (int i = 0; i < 10; i++) {
        int x = CX + (i / 5) * half, yy = y + 4 + (i % 5) * 30;
        bool sel = g("saat_dilimi") == tz[i].m;
        if (sel) gfx_round(c, x + 6, yy + 1, half - 12, 28, 6, UI_ACCENT);
        gfx_text(c, x + 16, yy + 7, _(tz[i].n), sel ? UI_ONACCENT : UI_TEXT);
        reg(rect_make(x, yy, half, 30), K_PICK, "saat_dilimi", tz[i].m, 0);
    }
    y += 5 * 30 + 22;

    section(&y, _("Saat Görünümü"));
    card(y, 3);
    row_toggle(y, _("24 saat biçimi"), 0, "saat24");
    row_toggle(y + ROW, _("Menü çubuğunda saniye göster"), 0, "saniye");
    row_toggle(y + 2 * ROW, _("Menü çubuğunda tarih göster"), 0, "tarih");
    return y + 3 * ROW + 16;
}

static uint32_t acct_color(const char *name) {
    static const uint32_t pal[8] = {RGB(10, 132, 255), RGB(191, 90, 242), RGB(255, 55, 95), RGB(255, 159, 10),
                                    RGB(48, 209, 88), RGB(100, 210, 255), RGB(94, 92, 230), RGB(255, 105, 180)};
    uint32_t h = 5381;
    for (const char *p = name; *p; p++) h = h * 33 + (uint8_t)*p;
    return pal[h % 8];
}

static int page_user(int y) {
    section(&y, _("Aktif Oturum"));
    ui_card(c, rect_make(CX, y, CW, 72));
    const char *disp = cur_u.full[0] ? cur_u.full : cur_u.name;
    gfx_circle(c, CX + 38, y + 36, 24, acct_color(cur_u.name));
    char ini[2] = {disp[0] >= 'a' && disp[0] <= 'z' ? (char)(disp[0] - 32) : disp[0], 0};
    if ((uint8_t)ini[0] >= 0x80 || !ini[0]) ini[0] = 'L';
    gfx_text_scaled(c, CX + 38 - gfx_text_width_scaled(ini, 2) / 2, y + 20, ini, RGB(255, 255, 255), 2);
    gfx_text_bold(c, CX + 76, y + 15, disp, UI_TEXT);
    char sub[96];
    snprintf(sub, sizeof sub, _("@%s  •  UID %d  •  %s"), cur_u.name, cur_u.uid,
             cur_u.uid == 0 ? _("root (sistem yöneticisi)") : cur_u.admin ? _("Yönetici (sudo)") : _("Standart Kullanıcı"));
    ui_text_clip(c, CX + 76, y + 37, CW - 370, sub, UI_DIM);
    button(CX + CW - 278, y + 21, 126, _("Kilitle"), B_LOCK, false);
    button(CX + CW - 144, y + 21, 130, _("Oturumu Kapat"), B_LOGOUT, false);
    y += 90;

    if (!admin_now) {                           /* standart kullanici: yonetici onayiyla kilidi ac */
        section(&y, _("Yönetici İzni"));
        ui_card(c, rect_make(CX, y, CW, 96));
        gfx_round(c, CX + 16, y + 18, 26, 20, 4, UI_DIM);              /* asma kilit */
        gfx_round(c, CX + 21, y + 8, 16, 18, 8, UI_DIM);
        gfx_round(c, CX + 25, y + 12, 8, 14, 4, UI_WHITE);
        gfx_text_bold(c, CX + 56, y + 12, _("Hesapları ve sistem ayarlarını değiştirmek için yönetici izni gerekli"), UI_TEXT);
        field(CX + 56, y + 46, 150, F_AUTH_NM, false, _("yönetici adı"));
        field(CX + 214, y + 46, 170, F_AUTH_PW, true, _("parolası"));
        button(CX + 392, y + 46, 112, _("Kilidi Aç"), B_AUTH, true);
        y += 112;
    }

    section(&y, _("Parola ve Kilit Süresi"));
    bool has = wm_ctl_str(WMCTL_HAS_PASSWORD, 0, sess_user, 0, 0) == 1;
    if (has && !admin_now) {                    /* yonetici degilse mevcut parola gerekir */
        gfx_text(c, CX + 4, y + 7, _("Mevcut parola"), UI_TEXT);
        field(CX + 136, y, 210, F_OLD, true, _("Şu anki parola…"));
        y += 42;
    }
    gfx_text(c, CX + 4, y + 7, has ? _("Yeni parola") : _("Parola belirle"), UI_TEXT);
    field(CX + 136, y, 210, F_PASS, true, _("Giriş parolası…"));
    button(CX + 356, y, 96, _("Kaydet"), B_SAVE_PW, true);
    if (has) button(CX + 460, y, 90, _("Kaldır"), B_CLEAR_PW, false);
    y += 42;
    card(y, 1);
    static const char *ln[5] = {N_("Asla"), N_("1 dk"), N_("5 dk"), N_("15 dk"), N_("30 dk")};
    static const int lv[5] = {0, 1, 5, 15, 30};
    row_seg(y, _("Boşta kalınca kilitle"), "kilit_dk", ln, lv, 5, 290);
    y += ROW + 20;

    section(&y, _("Kullanıcılar ve Gruplar"));
    int urows = nall_users > 0 ? nall_users : 1;
    card(y, urows);
    for (int i = 0; i < nall_users; i++) {
        int yy = y + i * ROW;
        struct user *u = &all_users[i];
        gfx_circle(c, CX + 28, yy + ROW / 2, 14, acct_color(u->name));
        char ci[2] = {u->name[0] >= 'a' && u->name[0] <= 'z' ? (char)(u->name[0] - 32) : u->name[0], 0};
        gfx_text_bold(c, CX + 28 - gfx_text_width_bold(ci) / 2, yy + (ROW - FONT_H) / 2, ci, RGB(255, 255, 255));
        char info[112];
        snprintf(info, sizeof info, _("%s  @%s  •  UID %d"), u->full[0] ? u->full : u->name, u->name, u->uid);
        ui_text_clip(c, CX + 52, yy + 6, CW - 280, info, UI_TEXT);
        gfx_text(c, CX + 52, yy + 24, u->admin ? _("Yönetici — sudo grubunda") : _("Standart kullanıcı"), u->admin ? UI_ACCENT : UI_DIM);
        if (admin_now && strcmp(u->name, sess_user) != 0) {
            rect_t ab = rect_make(CX + CW - 222, yy + 8, 136, 28);
            ui_button(c, ab, u->admin ? _("Standart Yap") : _("Yönetici Yap"), false);
            reg(ab, K_ADMINUSER, 0, i, 0);
            rect_t db = rect_make(CX + CW - 78, yy + 8, 64, 28);
            ui_button(c, db, _("Sil"), false);
            reg(db, K_DELUSER, 0, i, 0);
        }
    }
    y += urows * ROW + 8;
    gfx_text(c, CX + 4, y, _("Yöneticiler Terminal'de 'sudo komut' ile root yetkisiyle komut çalıştırabilir."), UI_DIM);
    y += 28;

#ifdef LUM_LINUX
    section(&y, _("root Hesabı"));
    ui_card(c, rect_make(CX, y, CW, admin_now ? 104 : 60));
    gfx_text_bold(c, CX + 16, y + 12, root_locked ? _("Devre dışı (önerilen)") : _("Etkin"), root_locked ? UI_TEXT : UI_ORANGE);
    gfx_text(c, CX + 16, y + 32, root_locked ? _("root ile doğrudan giriş kapalı; yönetici işleri sudo ile yapılır.")
                                             : _("root, giriş ekranında 'Diğer Kullanıcı' ile ve 'su' ile kullanılabilir."), UI_DIM);
    if (admin_now) {
        field(CX + 16, y + 62, 210, F_ROOT_PW, true, _("yeni root parolası"));
        button(CX + 234, y + 62, 170, root_locked ? _("Etkinleştir") : _("Parolayı Değiştir"), B_ROOT_SET, root_locked == 0 ? false : true);
        if (!root_locked) button(CX + 412, y + 62, 150, _("Devre Dışı Bırak"), B_ROOT_LOCK, false);
        y += 120;
    } else y += 76;
#endif

    if (admin_now) {
        section(&y, _("Yeni Kullanıcı Hesabı Oluştur"));
        ui_card(c, rect_make(CX, y, CW, 128));
        gfx_text(c, CX + 16, y + 15, _("Kullanıcı adı"), UI_TEXT);
        field(CX + 136, y + 8, 160, F_NEW_ID, false, _("örn: ali"));
        gfx_text(c, CX + 312, y + 15, _("Tam ad"), UI_TEXT);
        field(CX + 374, y + 8, CW - 390, F_NEW_NM, false, _("Ali Yılmaz"));

        gfx_text(c, CX + 16, y + 55, _("Parola"), UI_TEXT);
        field(CX + 136, y + 48, 160, F_NEW_PW, true, _("isteğe bağlı"));
        gfx_text(c, CX + 312, y + 55, _("Yönetici"), UI_TEXT);
        rect_t sw = ui_switch_rect(CX + 390, y + 51);
        ui_switch(c, sw.x, sw.y, new_admin);
        reg(sw, K_BUTTON, 0, B_TOGGLE_ADMIN, 0);

        button(CX + 16, y + 88, 168, _("Hesap Oluştur"), B_ADD_USER, true);
        gfx_text(c, CX + 198, y + 95, "/home/<ad>, standart klasörler ve gruplar (audio, video…) hazırlanır.", UI_DIM);
        y += 144;
    }

    section(&y, _("Bilgisayar Adı"));
    gfx_text(c, CX + 4, y + 7, _("Ağ / Sistem adı"), UI_TEXT);
    field(CX + 136, y, 210, F_HOST, false, cget("bilgisayar", "LumanovPC"));
    button(CX + 356, y, 96, _("Kaydet"), B_SAVE_HOST, false);
    return y + 46;
}

static int page_storage(int y) {
    struct lum_fsinfo fi;
    fsinfo(&fi);
    struct fs_scan s_bin = {0}, s_home = {0}, s_trash = {0};
    scan_tree("/bin", 0, &s_bin);
    scan_tree(trash_path, 0, &s_trash);
    scan_tree(home_dir(), 0, &s_home);
    long home_net = s_home.bytes - s_trash.bytes;
    if (home_net < 0) home_net = 0;

    char a[16], b[16], t[112];
    long total = (long)(fi.total_blocks * fi.block_size), free_ = (long)(fi.free_blocks * fi.block_size);
    long used = total - free_, other = used - s_bin.bytes - home_net - s_trash.bytes;
    if (other < 0) other = 0;

    section(&y, fi.label);
    ui_card(c, rect_make(CX, y, CW, 108));
    format_size((uint64_t)used, a, sizeof a);
    format_size((uint64_t)free_, b, sizeof b);
    snprintf(t, sizeof t, _("%s kullanılıyor  •  %s boş"), a, b);
    gfx_text_bold(c, CX + 16, y + 13, t, UI_TEXT);
    snprintf(t, sizeof t, _("Bölüm: %s%s"), fi.device, fi.live ? _("  (Canlı RAM modu)") : _("  (Kalıcı LumFS CoW)"));
    gfx_text(c, CX + 16, y + 33, t, fi.live ? UI_ORANGE : UI_DIM);

    rect_t bar = rect_make(CX + 16, y + 56, CW - 32, 16);
    gfx_round(c, bar.x, bar.y, bar.w, bar.h, 5, UI_LINE);
    static const uint32_t cols[4] = {RGB(0, 122, 255), RGB(255, 149, 0), RGB(255, 59, 48), RGB(142, 142, 147)};
    static const char *names[4] = {N_("Sistem/Bin"), N_("Belgeler"), N_("Çöp"), N_("Meta")};
    long parts[4] = {s_bin.bytes, home_net, s_trash.bytes, other};
    int x = bar.x;
    for (int i = 0; i < 4; i++) {
        int w = total ? (int)((long long)bar.w * parts[i] / total) : 0;
        if (parts[i] && w < 2) w = 2;
        if (x + w > bar.x + bar.w) w = bar.x + bar.w - x;
        if (w > 0) gfx_fill(c, x, bar.y, w, bar.h, cols[i]);
        x += w;
    }
    for (int i = 0, lx = CX + 16; i < 4; i++) {
        gfx_circle(c, lx + 5, y + 89, 5, cols[i]);
        format_size((uint64_t)parts[i], a, sizeof a);
        snprintf(t, sizeof t, "%s %s", _(names[i]), a);
        lx += 14 + gfx_text(c, lx + 14, y + 82, t, UI_DIM) + 14;
    }
    y += 124;

    /* CoW istatistik + aksiyonlar */
    ui_card(c, rect_make(CX, y, CW, 52));
    uint64_t shared = s_home.shared_blks + s_bin.shared_blks;
    format_size(shared * fi.block_size, a, sizeof a);
    snprintf(t, sizeof t, _("Copy-on-Write paylaşılan bloklar: %lu blok (%s ortak veri)"), shared, a);
    gfx_text(c, CX + 16, y + 18, t, UI_TEXT);
    button(CX + CW - 144, y + 11, 130, _("Diske Yaz (Sync)"), B_SYNC_FS, false);
    y += 66;

    format_size((uint64_t)s_trash.bytes, a, sizeof a);
    snprintf(t, sizeof t, _("Çöp Kutusu (%s): %s"), trash_path, a);
    gfx_text(c, CX + 4, y + 7, t, UI_TEXT);
    button(CX + CW - 190, y, 190, _("Çöp Kutusunu Boşalt"), B_EMPTY_TRASH, false);
    y += 46;

    section(&y, _("Blok Aygıtları"));
    static struct lum_devinfo d[64];
    int n = devlist(d, 64), rows = 0;
    for (int i = 0; i < n; i++) if (!strcmp(d[i].bus, "Disk")) rows++;
    if (rows > 5) rows = 5;
    card(y, rows ? rows : 1);
    for (int i = 0, k = 0; i < n && k < rows; i++) {
        if (strcmp(d[i].bus, "Disk")) continue;
        snprintf(t, sizeof t, "%s  —  %s", d[i].kind, d[i].driver);
        row_value(y + k * ROW, d[i].name, t);
        k++;
    }
    return y + (rows ? rows : 1) * ROW + 16;
}

static struct dil_bilgi diller[16];
static int ndil;

static int page_general(int y) {
    struct lum_sysinfo si;
    struct gui_info gi;
    sysinfo(&si);
    gui_info(&gi);

    /* dil: /usr/share/lumanov/dil altindaki dosyalardan (yeni dil = yeni .dil dosyasi) */
    if (!ndil) ndil = dil_listesi(diller, 16);
    section(&y, _("Dil"));
    card(y, ndil);
    for (int i = 0; i < ndil; i++) {
        int yy = y + i * ROW;
        bool on = !strcmp(diller[i].kod, dil_kodu());
        gfx_text(c, CX + 16, yy + (ROW - FONT_H) / 2, diller[i].ad, UI_TEXT);
        gfx_text(c, CX + 220, yy + (ROW - FONT_H) / 2, diller[i].kod, UI_DIM);
        if (on) {                                   /* onay isareti */
            int cx = CX + CW - 30, cy = yy + ROW / 2;
            for (int k = 0; k < 5; k++) gfx_fill(c, cx - 7 + k, cy + k - 1, 2, 2, UI_ACCENT);
            for (int k = 0; k < 9; k++) gfx_fill(c, cx - 3 + k, cy + 3 - k, 2, 2, UI_ACCENT);
        }
        reg(rect_make(CX, yy, CW, ROW), K_LANG, 0, i, 0);
    }
    y += ndil * ROW + 8;
    ui_text_clip(c, CX + 4, y, CW - 8, _("Masaüstü ve Ayarlar hemen değişir; açık uygulamalar yeniden açılınca yeni dili kullanır."), UI_DIM);
    y += 30;

    ui_card(c, rect_make(CX, y, CW, 80));
    gfx_icon(c, CX + 16, y + 12, 56, ICON_ABOUT);
    gfx_text_scaled(c, CX + 88, y + 12, "LumanovOS " LUM_VERSION, UI_TEXT, 2);
    char sub[96];
    {   /* Linux tabaninda cekirdek surumu (/proc/version), yoksa kendi cekirdegimiz */
        char kv2[96] = "";
        int vf = open("/proc/version", O_RDONLY);
        if (vf >= 0) {
            char vb[160];
            long vn = read(vf, vb, sizeof vb - 1);
            close(vf);
            if (vn > 14 && !strncmp(vb, "Linux version ", 14)) {
                vb[vn] = 0;
                char *e2 = strchr(vb + 14, ' ');
                if (e2) *e2 = 0;
                snprintf(kv2, sizeof kv2, _("Linux %s çekirdeği"), vb + 14);
            }
        }
        snprintf(sub, sizeof sub, "%s  •  %s", cget("bilgisayar", "LumanovPC"),
                 kv2[0] ? kv2 : _("x86_64 Çekirdek + Kullanıcı Modu Masaüstü"));
    }
    gfx_text(c, CX + 90, y + 48, sub, UI_DIM);
    y += 96;

    char a[16], b[128], f[16];
    int sys_rows = si.bat_present ? 6 : 5;
    card(y, sys_rows);
    snprintf(b, sizeof b, _("%s (~%u MHz, %u/%u çekirdek SMP aktif)"), si.cpu_brand, si.cpu_mhz,
             si.cpu_online ? si.cpu_online : 1, si.cpu_cores ? si.cpu_cores : 1);
    row_value(y, _("İşlemci"), b);
    {
        struct lum_fsinfo fi2;
        bool lnx = fsinfo(&fi2) == 0 && !strcmp(fi2.label, "LumanovOS");
        snprintf(b, sizeof b, _("64-bit, SMP, SSE2, NX, %s%s%s"), lnx ? _("Linux sürücüleri") : _("CoW LumFS"),
                 si.lapic_ok ? _(", APIC") : "", si.rdrand_ok ? _(", RDRAND") : "");
    }
    row_value(y + ROW, _("Mimari Özellikleri"), b);
    format_size(si.mem_total, a, sizeof a);
    format_size(si.mem_free, f, sizeof f);
    snprintf(b, sizeof b, _("%s toplam  (%s kullanılabilir)"), a, f);
    row_value(y + 2 * ROW, _("Fiziksel Bellek"), b);
    snprintf(b, sizeof b, _("%d × %d (%d-bit, %s)"), gi.width, gi.height, gi.bpp, gi.driver);
    row_value(y + 3 * ROW, _("Grafik Sunucusu"), b);
    uint64_t s = si.uptime_ms / 1000;
    snprintf(b, sizeof b, _("%lu sa %lu dk %lu sn  •  %u aktif görev"), s / 3600, s / 60 % 60, s % 60, si.tasks);
    row_value(y + 4 * ROW, _("Çalışma Süresi"), b);
    if (si.bat_present) {
        snprintf(b, sizeof b, "%%%u  (%s)", si.bat_percent, si.bat_charging ? _("Şarj Oluyor / AC") : _("Pilde Çalışıyor"));
        row_value(y + 5 * ROW, _("Güç / Batarya"), b);
    }
    y += sys_rows * ROW + 18;

    section(&y, _("Donanım Ağacı (PCI / USB / Depolama)"));
    static struct lum_devinfo d[96];
    int n = devlist(d, 96);
    int vis = 7, lh = 24;
    if (dev_scroll > n - vis) dev_scroll = n - vis;
    if (dev_scroll < 0) dev_scroll = 0;
    ui_card(c, rect_make(CX, y, CW, vis * lh + 8));
    rect_t old = c->clip;
    gfx_clip(c, rect_intersect(old, rect_make(CX, y, CW, vis * lh + 8)));
    for (int i = 0; i < vis && dev_scroll + i < n; i++) {
        struct lum_devinfo *e = &d[dev_scroll + i];
        int yy = y + 6 + i * lh;
        gfx_text_bold(c, CX + 14, yy, e->bus, UI_ACCENT);
        ui_text_clip(c, CX + 64, yy, 156, e->kind, UI_TEXT);
        ui_text_clip(c, CX + 228, yy, CW - 320, e->name, UI_TEXT);
        gfx_text(c, CX + CW - 14 - gfx_text_width(e->driver), yy, e->driver,
                 strcmp(e->driver, "-") ? UI_GREEN : UI_DIM);
    }
    c->clip = old;
    y += vis * lh + 18;
    button(CX, y, 150, _("Yeniden Başlat"), B_REBOOT, false);
    button(CX + 162, y, 110, _("Sistemi Kapat"), B_SHUTDOWN, false);
    return y + 46;
}

/* ------------------------------------------------------------ ana cizim */
static void draw(void) {
    c = &win->c;
    nctl = 0;
    gfx_fill(c, 0, 0, WW, WH, UI_BG);
    gfx_fill(c, 0, 0, SIDE, WH, UI_SIDEBAR);
    gfx_fill(c, SIDE - 1, 0, 1, WH, UI_LINE);

    /* Sol ust: aktif kullanici profil karti */
    rect_t prof = rect_make(10, 10, SIDE - 20, 44);
    gfx_round(c, prof.x, prof.y, prof.w, prof.h, 8, page == 9 ? UI_SELECT : UI_PANEL);
    const char *disp = cur_u.full[0] ? cur_u.full : cur_u.name;
    gfx_circle(c, prof.x + 22, prof.y + 22, 15, UI_ACCENT);
    char ini[2] = {disp[0] >= 'a' && disp[0] <= 'z' ? (char)(disp[0] - 32) : disp[0], 0};
    if ((uint8_t)ini[0] >= 0x80 || !ini[0]) ini[0] = 'L';
    gfx_text_bold(c, prof.x + 18, prof.y + 14, ini, UI_ONACCENT);
    ui_text_clip(c, prof.x + 44, prof.y + 6, prof.w - 50, disp, UI_TEXT);
    gfx_text(c, prof.x + 44, prof.y + 24, cur_u.admin ? _("Yönetici Hesabı") : _("Standart Hesap"), UI_DIM);
    reg(prof, K_SIDE, 0, 9, 0);

    /* Arama kutusu */
    field(10, 62, SIDE - 20, F_SEARCH, false, _("Ayarlarda ara…"));

    /* Kategori listesi (arama ile suzulur) */
    int sy = 102;
    for (int i = 0; i < NPAGES; i++) {
        if (!page_matches(i, fields[F_SEARCH].text)) continue;
        if (sy + 32 > WH - 8) break;
        rect_t r = rect_make(10, sy, SIDE - 20, 31);
        if (i == page) gfx_round(c, r.x, r.y, r.w, r.h, 7, UI_ACCENT);
        gfx_round(c, r.x + 6, r.y + 4, 22, 22, 6, pages[i].col);
        gfx_text_bold(c, r.x + 13, r.y + 7, pages[i].glyph, RGB(255, 255, 255));
        ui_text_clip(c, r.x + 36, r.y + 7, r.w - 42, _(pages[i].name), i == page ? UI_ONACCENT : UI_TEXT);
        reg(r, K_SIDE, 0, i, 0);
        sy += 34;
    }

    /* Sag ust baslik (sabit) */
    gfx_fill(c, SIDE, 0, WW - SIDE, 54, UI_BG);
    gfx_text_scaled(c, CX, 14, _(pages[page].name), UI_TEXT, 2);
    gfx_fill(c, CX, 52, CW, 1, UI_LINE);

    /* Sag icerik alani (kaydirmali + kirpilmis) */
    int bottom_pad = msg[0] ? 36 : 0;
    rect_t content_clip = rect_make(SIDE, 54, WW - SIDE, WH - 54 - bottom_pad);
    rect_t saved_clip = c->clip;
    gfx_clip(c, content_clip);

    int start_y = 68 - page_scroll;
    int end_y = start_y;
    switch (page) {
    case 0:  end_y = page_appearance(start_y); break;
    case 1:  end_y = page_display(start_y); break;
    case 2:  end_y = page_dock(start_y); break;
    case 3:  end_y = page_notify(start_y); break;
    case 4:  end_y = page_sound(start_y); break;
    case 5:  end_y = page_network(start_y); break;
    case 6:  end_y = page_keyboard(start_y); break;
    case 7:  end_y = page_mouse(start_y); break;
    case 8:  end_y = page_datetime(start_y); break;
    case 9:  end_y = page_user(start_y); break;
    case 10: end_y = page_storage(start_y); break;
    case 11: end_y = page_general(start_y); break;
    }
    content_h = end_y - start_y;
    c->clip = saved_clip;

    /* Kaydirma cubugu gostergesi */
    int view_h = content_clip.h - 14;
    if (content_h > view_h && view_h > 40) {
        int bar_h = view_h * view_h / content_h;
        if (bar_h < 24) bar_h = 24;
        int max_s = content_h - view_h;
        int bar_y = 58 + (page_scroll * (view_h - bar_h)) / (max_s > 0 ? max_s : 1);
        gfx_round(c, WW - 8, bar_y, 4, bar_h, 2, UI_DIM);
    }

    if (msg[0]) {
        gfx_fill(c, SIDE, WH - 34, WW - SIDE, 34, UI_PANEL);
        gfx_fill(c, SIDE, WH - 34, WW - SIDE, 1, UI_LINE);
        ui_text_clip(c, CX, WH - 25, CW, msg, msg_col);
    }
    ui_flush(win);
}

static void clamp_scroll(void) {
    int view_h = WH - 68 - (msg[0] ? 36 : 0);
    int max_s = content_h - view_h;
    if (max_s < 0) max_s = 0;
    if (page_scroll > max_s) page_scroll = max_s;
    if (page_scroll < 0) page_scroll = 0;
}

static void select_page(int np) {
    page = np;
    page_scroll = 0;
    dev_scroll = 0;
    msg[0] = '\0';
    if (focus != F_SEARCH) focus = -1;
    if (page == 9) {
        reload_account_list();
        snprintf(fields[F_HOST].text, sizeof fields[F_HOST].text, "%s", cget("bilgisayar", "LumanovPC"));
        fields[F_HOST].len = (int)strlen(fields[F_HOST].text);
    }
}

/* ------------------------------------------------------------ olaylar */
static void click(int x, int y) {
    for (int i = nctl - 1; i >= 0; i--) {
        struct ctl *k = &ctls[i];
        /* Icerik alanindaki kontroller gorunur bolgede olmali (ust basliga tasmis olanlara tiklanmasin) */
        if (k->kind != K_SIDE && !(k->kind == K_FIELD && k->a == F_SEARCH) && y < 54) continue;
        if (!ui_hit(k->r, x, y)) continue;
        switch (k->kind) {
        case K_SIDE:
            select_page(k->a);
            return;
        case K_TOGGLE:
            cseti(k->key, !g(k->key));
            if (!strcmp(k->key, "tema") || !strcmp(k->key, "vurgu")) ui_theme_load();
            if (!strcmp(k->key, "sessiz") && !g("sessiz")) sound_play(SOUND_POP);
            return;
        case K_ONLINE:
            pick_online(k->a);
            return;
        case K_PICK:
            if (!strcmp(k->key, "saat_dilimi")) wm_ctl(WMCTL_SET_TZ, k->a);
            if (!strcmp(k->key, "duvarkagidi"))         /* desen secildi: fotografi birak */
                for (int j = 0; j < nkv; j++) if (!strcmp(kv[j].k, "duvarkagidi_resim")) kv[j].v[0] = 0;
            cseti(k->key, k->a);
            if (!strcmp(k->key, "tema") || !strcmp(k->key, "vurgu")) ui_theme_load();
            if (k->b == 1) sound_play(k->a);
            return;
        case K_WIFI:
#ifdef LUM_LINUX
            if (k->a >= 0 && k->a < nwnets) {
                wifi_sel = k->a;
                snprintf(wifi_sel_ssid, sizeof wifi_sel_ssid, "%s", wnets[k->a].ssid);
                memset(fields[F_WIFI_PW].text, 0, sizeof fields[F_WIFI_PW].text);
                fields[F_WIFI_PW].len = 0;
                if (!wnets[k->a].kayitli && !wnets[k->a].bagli && wnets[k->a].guvenlik != WIFI_ACIK &&
                    wnets[k->a].guvenlik != WIFI_KURUMSAL) focus = F_WIFI_PW;
            }
#endif
            return;
        case K_LANG:
            if (k->a >= 0 && k->a < ndil) {
                const char *kod = diller[k->a].kod;
                cset("dil", kod);                       /* kullanicinin dili (~/.ayarlar) */
                dil_yukle(kod);                         /* bu pencere hemen */
                if (admin_now) wm_ctl_str(WMCTL_SET_LANG, 0, kod, 0, 0);   /* giris ekrani / yeni kullanicilar */
                ui_title(win, _("Sistem Ayarları"));
                say(_("Dil değiştirildi."), UI_GREEN);
            }
            return;
        case K_RES:
            apply_resolution(k->a, k->b);
            return;
        case K_DELUSER:
            if (k->a >= 0 && k->a < nall_users) {
                char del_name[32];
                snprintf(del_name, sizeof del_name, "%s", all_users[k->a].name);
                long r = wm_ctl_str(WMCTL_USER_DEL, 0, del_name, 0, 0);
                if (r == 0) {
                    char b[64];
                    snprintf(b, sizeof b, _("'%s' hesabı ve ev dizini kaldırıldı."), del_name);
                    say(b, UI_GREEN);
                    reload_account_list();
                } else say(r == -E_BUSY ? _("Silinemedi: oturumu açık ya da son yönetici hesabı.") :
                           r == -E_PERM ? _("Silmek için yönetici izni gerekir.") : _("Kullanıcı silinemedi."), UI_RED);
            }
            return;
        case K_ADMINUSER:
            if (k->a >= 0 && k->a < nall_users) {
                struct user *u = &all_users[k->a];
                long r = wm_ctl_str(WMCTL_USER_ADMIN, u->admin ? 0 : 1, u->name, 0, 0);
                if (r == 0) {
                    char b[96];
                    snprintf(b, sizeof b, _("'%s' artık %s."), u->name, u->admin ? _("standart kullanıcı") : _("yönetici (sudo grubu)"));
                    say(b, UI_GREEN);
                    reload_account_list();
                } else say(r == -E_BUSY ? _("En az bir yönetici kalmalı.") : _("Değiştirilemedi (yönetici izni gerekir)."), UI_RED);
            }
            return;
        case K_DBLTEST:
            if (ui_double_click(x, y)) dbl_hits++;
            return;
        case K_SLIDER:
            drag = i;
            drag_val = ui_slider_value(k->r, x, k->a, k->b);
            return;
        case K_BUTTON:
            action(k->a);
            return;
        case K_FIELD:
            focus = k->a;
            return;
        }
    }
    focus = -1;
}

static void release(void) {
    if (drag < 0) return;
    struct ctl *k = &ctls[drag];
    cseti(k->key, drag_val);
    if (!strcmp(k->key, "ses")) sound_play(SOUND_POP);
    drag = -1;
}

int main(void) {
    win = ui_open_ex(_("Sistem Ayarları"), 860, 580, WIN_RESIZABLE);
    if (!win) return 1;
    cfg_load();
    for (;;) {
        draw();
        clamp_scroll();
        struct gui_event e;
        int r = ui_event(win, &e, page == 8 || page == 5 || page == 11 ? 1000 : 4000);
        if (r <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_RESIZE) { clamp_scroll(); continue; }
        if (e.type == EV_MOUSE_DOWN && e.buttons == 1) click(e.x, e.y);
        else if (e.type == EV_MOUSE_MOVE && drag >= 0 && (e.buttons & 1)) {
            struct ctl *k = &ctls[drag];
            drag_val = ui_slider_value(k->r, e.x, k->a, k->b);
        } else if (e.type == EV_MOUSE_UP) release();
        else if (e.type == EV_SCROLL) {
            if (page == 11 && e.x > CX && e.y > 0) dev_scroll += 2;
            else if (page == 11 && e.x > CX && e.y < 0 && dev_scroll > 0) dev_scroll -= 2;
            page_scroll += e.y * 28;
            clamp_scroll();
        } else if (e.type == EV_KEY) {
            if ((e.mods & MOD_CTRL) && e.key == KEY_CHAR && (e.ch == 'f' || e.ch == 'F')) {
                focus = F_SEARCH;
                continue;
            }
            if (focus >= 0) {
                if (e.key == KEY_ENTER) {
                    if (focus == F_HOST) action(B_SAVE_HOST);
                    else if (focus == F_PASS) action(B_SAVE_PW);
                    else if (focus == F_VNC) action(B_SHARE_PW);
                    else if (focus >= F_NEW_ID && focus <= F_NEW_PW) action(B_ADD_USER);
                    else if (focus == F_AUTH_NM || focus == F_AUTH_PW) action(B_AUTH);
                    else if (focus == F_ROOT_PW) action(B_ROOT_SET);
                    else if (focus == F_WIFI_PW) action(B_WIFI_JOIN);
                    else focus = -1;
                } else if (e.key == KEY_ESC) {
                    if (focus == F_SEARCH) { fields[F_SEARCH].text[0] = '\0'; fields[F_SEARCH].len = 0; }
                    focus = -1;
                } else {
                    ui_field_key(&fields[focus], &e);
                    if (focus == F_SEARCH && !page_matches(page, fields[F_SEARCH].text)) {
                        for (int i = 0; i < NPAGES; i++)
                            if (page_matches(i, fields[F_SEARCH].text)) { select_page(i); focus = F_SEARCH; break; }
                    }
                }
            }
        }
    }
    ui_close(win);
    return 0;
}
