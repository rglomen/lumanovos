/* =============================================================================
 *  Dosyalar - dosya yoneticisi
 *
 *  - Simge ve liste gorunumu (Ad / Boyut / Tur / Degistirilme; basliga tiklayinca siralama)
 *  - Tiklanabilir adres cubugu, geri/ileri, kenar cubugu (favoriler, diskler, cop)
 *  - Coklu secim (Ctrl/Shift + tik, Ctrl+A), kopyala/kes/yapistir (pencereler arasi:
 *    sistem panosu uzerinden), cogalt, yeniden adlandir, cope at, bilgi paneli
 *  - Klasorde arama (filtre), gizli dosyalar, resim onizlemeleri, Terminalde Ac
 *
 *  Kisayollar: Enter ac • F2 adlandir • Delete cope • Ctrl+C/X/V • Ctrl+A • Ctrl+N klasor
 *              Ctrl+F ara • Ctrl+H gizli • Ctrl+I bilgi • Ctrl+T terminal • Ctrl+1/2 gorunum
 *              Backspace ust klasor • Alt+Sol/Sag geri/ileri • F5 yenile • harf: o adla baslayana git
 * ============================================================================= */
#include "ui.h"
#include "codec.h"

#define TOOL_H   48
#define SIDE_W   176
#define STATUS_H 26
#define HEAD_H   26
#define ROW_H    24
#define CELL_W   104
#define CELL_H   100
#define MAXE     2048
#define THUMB    64
#define TRANSP   0x00FF00FEu

enum { T_DIR, T_IMAGE, T_VIDEO, T_AUDIO, T_TEXT, T_HTML, T_ARCHIVE, T_CODE, T_DOC, T_OTHER };
static const char *kind_name[] = {N_("Klasör"), N_("Resim"), N_("Video"), N_("Ses dosyası"), N_("Metin"), N_("Web sayfası"), N_("Arşiv"), N_("Kaynak kodu"),
                                  N_("Belge"), N_("Dosya")};
static const uint32_t kind_col[] = {0, RGB(175, 82, 222), RGB(255, 55, 95), RGB(255, 149, 0), RGB(120, 120, 130),
                                    RGB(10, 132, 255), RGB(162, 132, 94), RGB(48, 176, 99), RGB(0, 122, 255),
                                    RGB(142, 142, 147)};

struct entry {
    char name[64];
    uint32_t type;
    uint64_t size, mtime;
    int kind;
    bool sel, thumb_tried;
    uint32_t *thumb;            /* resim onizlemesi (THUMB x THUMB) */
};

static window_t *win;
static char cwd[LUM_PATH_MAX];
static char home_path[64], trash_path[80];
static struct entry *all;       /* klasordeki tum girdiler */
static int nall;
static int *vis, nvis;          /* gorunen (aramaya uyan) girdiler: all[] indeksleri */
static int cur = -1, anchor = -1, scroll;
static bool list_view, show_hidden, renaming, searching;
static int sort_key, sort_desc;  /* 0 ad, 1 boyut, 2 tur, 3 tarih */
static char status[160];
static ui_field_t field, search;
static ui_menu_t ctx;
static int ctx_target = -2;
static char back_stack[16][LUM_PATH_MAX], fwd_stack[16][LUM_PATH_MAX];
static int nback, nfwd;
static bool info_open;
static int info_idx = -1;
static uint64_t info_bytes, info_files;
static bool info_more;
static uint64_t free_bytes;
static char tdc[64];             /* harfle git */
static uint64_t tdc_t;
static int tz_off;

/* ------------------------------------------------------------ yardimcilar */
static void path_in(char *out, const char *dir, const char *name) {
    if (!strcmp(dir, "/")) snprintf(out, LUM_PATH_MAX, "/%s", name);
    else snprintf(out, LUM_PATH_MAX, "%s/%s", dir, name);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool has_ext(const char *name, const char *ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl <= el) return false;
    const char *s = name + nl - el;
    for (size_t i = 0; i < el; i++) if (lower(s[i]) != ext[i]) return false;
    return true;
}

static int kind_of(const char *name, uint32_t type) {
    if (type == FT_DIR) return T_DIR;
    static const struct { const char *ext; int k; } m[] = {
        {".png", T_IMAGE}, {".jpg", T_IMAGE}, {".jpeg", T_IMAGE}, {".gif", T_IMAGE}, {".bmp", T_IMAGE}, {".qoi", T_IMAGE},
        {".ico", T_IMAGE}, {".tga", T_IMAGE}, {".ppm", T_IMAGE}, {".pgm", T_IMAGE}, {".svg", T_IMAGE}, {".webp", T_IMAGE},
        {".mp4", T_VIDEO}, {".lmv", T_VIDEO}, {".avi", T_VIDEO}, {".mkv", T_VIDEO}, {".webm", T_VIDEO},
        {".wav", T_AUDIO}, {".mp3", T_AUDIO}, {".ogg", T_AUDIO}, {".flac", T_AUDIO},
        {".txt", T_TEXT}, {".md", T_TEXT}, {".log", T_TEXT}, {".conf", T_TEXT}, {".cfg", T_TEXT}, {".ini", T_TEXT},
        {".csv", T_TEXT}, {".json", T_TEXT},
        {".html", T_HTML}, {".htm", T_HTML},
        {".zip", T_ARCHIVE}, {".tar", T_ARCHIVE}, {".gz", T_ARCHIVE}, {".xz", T_ARCHIVE}, {".zst", T_ARCHIVE},
        {".deb", T_ARCHIVE}, {".iso", T_ARCHIVE}, {".7z", T_ARCHIVE},
        {".c", T_CODE}, {".h", T_CODE}, {".py", T_CODE}, {".js", T_CODE}, {".sh", T_CODE}, {".asm", T_CODE},
        {".css", T_CODE}, {".rs", T_CODE}, {".go", T_CODE},
        {".pdf", T_DOC}, {".odt", T_DOC}, {".docx", T_DOC}, {".xlsx", T_DOC}, {".pptx", T_DOC},
    };
    for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++) if (has_ext(name, m[i].ext)) return m[i].k;
    return T_OTHER;
}

static const char *ext_label(const char *name) {
    static char b[6];
    const char *d = strrchr(name, '.');
    if (!d || d == name || !d[1] || strlen(d + 1) > 4) return "";
    int k = 0;
    for (const char *p = d + 1; *p && k < 4; p++) b[k++] = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
    b[k] = 0;
    return b;
}

static void fmt_date(uint64_t t, char *out, size_t n) {
    if (!t) { snprintf(out, n, "-"); return; }
    struct tm_lite tm;
    time_to_tm(t + (uint64_t)(int64_t)tz_off, &tm);
    static const char *mon[] = {"", N_("Oca"), N_("Şub"), N_("Mar"), N_("Nis"), N_("May"), N_("Haz"), N_("Tem"), N_("Ağu"), N_("Eyl"), N_("Eki"), N_("Kas"), N_("Ara")};
    snprintf(out, n, "%d %s %d %02d:%02d", tm.day, _(mon[tm.mon >= 1 && tm.mon <= 12 ? tm.mon : 0]), tm.year, tm.hour, tm.min);
}

static bool in_trash(void) { return !strcmp(cwd, trash_path); }
static struct entry *E(int v) { return &all[vis[v]]; }

/* ------------------------------------------------------------ yerlesim */
static rect_t content(void) { return rect_make(SIDE_W, TOOL_H, win->w - SIDE_W, win->h - TOOL_H - STATUS_H); }
static int cols(void) { int c = (content().w - 16) / CELL_W; return c < 1 ? 1 : c; }
static int body_top(void) { return TOOL_H + (list_view ? HEAD_H : 0); }
static int vis_rows(void) {
    rect_t a = content();
    int r = list_view ? (a.h - HEAD_H) / ROW_H : (a.h - 8) / CELL_H;
    return r < 1 ? 1 : r;
}
static int total_rows(void) { return list_view ? nvis : (nvis + cols() - 1) / cols(); }
static int max_scroll(void) { int m = total_rows() - vis_rows(); return m < 0 ? 0 : m; }

static rect_t item_rect(int v) {
    rect_t a = content();
    if (list_view) return rect_make(a.x + 4, body_top() + (v - scroll) * ROW_H, a.w - 8, ROW_H);
    int r = v / cols() - scroll, c = v % cols();
    return rect_make(a.x + 8 + c * CELL_W, a.y + 8 + r * CELL_H, CELL_W - 4, CELL_H - 4);
}

static void ensure_visible(int v) {
    if (v < 0) return;
    int row = list_view ? v : v / cols();
    if (row < scroll) scroll = row;
    if (row >= scroll + vis_rows()) scroll = row - vis_rows() + 1;
    if (scroll < 0) scroll = 0;
}

static rect_t btn_back(void) { return rect_make(SIDE_W + 10, 10, 30, 28); }
static rect_t btn_fwd(void)  { return rect_make(SIDE_W + 42, 10, 30, 28); }
static rect_t btn_view(int i) { return rect_make(win->w - 252 + i * 36, 10, 36, 28); }
static rect_t search_rect(void) { return rect_make(win->w - 170, 10, 160, 28); }
static rect_t btn_empty(void) { return rect_make(win->w - 136, win->h - STATUS_H + 3, 126, 20); }
static int crumb_x0(void) { return SIDE_W + 84; }
static int crumb_x1(void) { return win->w - 262; }

/* ------------------------------------------------------------ kenar cubugu */
#define SB_MAX 16
struct sbitem { char label[40], path[LUM_PATH_MAX]; int icon; bool header; };
static struct sbitem sb[SB_MAX];
static int nsb;

static void sb_add(const char *label, const char *path, int icon, bool header) {
    if (nsb >= SB_MAX) return;
    snprintf(sb[nsb].label, sizeof sb[nsb].label, "%s", label);
    snprintf(sb[nsb].path, sizeof sb[nsb].path, "%s", path ? path : "");
    sb[nsb].icon = icon;
    sb[nsb].header = header;
    nsb++;
}

static bool is_dir(const char *p) { struct lum_stat st; return stat(p, &st) == 0 && st.type == FT_DIR; }
#ifdef LUM_LINUX
static bool nonempty(const char *p) { struct lum_dirent e; return readdir(p, 0, &e) > 0; }
#endif

static void build_sidebar(void) {
    nsb = 0;
    sb_add(_("Favoriler"), 0, 0, true);
    sb_add(_("Ana Klasör"), home_path, 0, false);
    static const char *sub[] = {N_("Masaüstü"), N_("Belgeler"), N_("İndirilenler"), N_("Resimler"), N_("Videolar")};
    for (unsigned i = 0; i < 5; i++) {
        char p[LUM_PATH_MAX];
        path_in(p, home_path, sub[i]);
        if (is_dir(p)) sb_add(_(sub[i]), p, 0, false);
    }
    sb_add(_("Konumlar"), 0, 0, true);
    sb_add(_("Bilgisayar"), "/", ICON_DISK, false);
#ifdef LUM_LINUX
    if (is_dir("/veri") && nonempty("/veri")) sb_add(_("Kalıcı Veri"), "/veri", ICON_DISK, false);
    static const char *mp[] = {"/media", "/mnt", "/run/media"};
    for (unsigned i = 0; i < 3; i++) {
        if (!is_dir(mp[i])) continue;
        char names[8][64];
        int nn = 0;
        struct lum_dirent e;
        for (int k = 0; nn < 8 && readdir(mp[i], k, &e) > 0; k++) if (e.type == FT_DIR) snprintf(names[nn++], 64, "%s", e.name);
        for (int k = 0; k < nn && nsb < SB_MAX - 1; k++) {
            char p[LUM_PATH_MAX];
            path_in(p, mp[i], names[k]);
            if (nonempty(p)) sb_add(names[k], p, ICON_DISK, false);   /* bos baglama noktasi gosterilmez */
        }
    }
#endif
    sb_add(_("Çöp Kutusu"), trash_path, ICON_TRASH, false);
}

static rect_t sb_rect(int i) {
    int y = TOOL_H - 36;
    for (int k = 0; k <= i; k++) {
        if (sb[k].header) y += k ? 34 : 22;
        else y += 26;
    }
    return rect_make(8, y, SIDE_W - 16, sb[i].header ? 22 : 24);
}

/* ------------------------------------------------------------ girdiler */
/* Turkce alfabe sirasi: c < ç < d, g < ğ < h, ı < i, o < ö < p, s < ş < t, u < ü < v (buyuk/kucuk harf duyarsiz) */
static void tr_key(const char *s, char *out, size_t n) {
    size_t o = 0;
    while (*s && o + 3 < n) {
        const char *p = s;
        uint32_t cp = utf8_next(&p);
        s = p;
        char base = 0, mark = 'm';                      /* 'm': normal harf; 'n': Turkce ek harf */
        switch (cp) {
        case 0xC7: case 0xE7:   base = 'c'; mark = 'n'; break;      /* Ç ç */
        case 0x11E: case 0x11F: base = 'g'; mark = 'n'; break;      /* Ğ ğ */
        case 0x131:             base = 'i'; mark = 'l'; break;      /* ı (i'den once) */
        case 0x130:             base = 'i'; break;                  /* İ */
        case 0xD6: case 0xF6:   base = 'o'; mark = 'n'; break;      /* Ö ö */
        case 0x15E: case 0x15F: base = 's'; mark = 'n'; break;      /* Ş ş */
        case 0xDC: case 0xFC:   base = 'u'; mark = 'n'; break;      /* Ü ü */
        default:
            if (cp == 'I') { base = 'i'; mark = 'l'; }               /* Turkcede I = ı */
            else if (cp < 128) base = lower((char)cp);
            else base = '~';
        }
        out[o++] = base;
        out[o++] = mark;
    }
    out[o] = 0;
}

static int cmp_entries(const struct entry *a, const struct entry *b) {
    if ((a->type == FT_DIR) != (b->type == FT_DIR)) return a->type == FT_DIR ? -1 : 1;
    int r = 0;
    bool dirs = a->type == FT_DIR;                     /* klasorlerin "boyutu" anlamsiz: ada gore */
    if (sort_key == 1 && !dirs) r = a->size < b->size ? -1 : a->size > b->size;
    else if (sort_key == 2) r = a->kind - b->kind;
    else if (sort_key == 3) r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime;
    if (!r) {
        char ka[160], kb[160];
        tr_key(a->name, ka, sizeof ka);
        tr_key(b->name, kb, sizeof kb);
        r = strcmp(ka, kb);
    }
    return sort_desc ? -r : r;
}

static void sort_all(void) {
    for (int i = 1; i < nall; i++) {                    /* ekleme siralamasi (kararli) */
        struct entry t = all[i];
        int j = i - 1;
        while (j >= 0 && cmp_entries(&all[j], &t) > 0) { all[j + 1] = all[j]; j--; }
        all[j + 1] = t;
    }
}

static bool matches(const char *name, const char *q) {
    if (!q[0]) return true;
    size_t ql = strlen(q);
    for (const char *p = name; *p; p++) {
        size_t k = 0;
        while (k < ql && p[k] && lower(p[k]) == lower(q[k])) k++;
        if (k == ql) return true;
    }
    return false;
}

static void filter(void) {
    nvis = 0;
    for (int i = 0; i < nall; i++) if (matches(all[i].name, search.text)) vis[nvis++] = i;
    if (cur >= nvis) cur = nvis - 1;
    if (anchor >= nvis) anchor = -1;
    if (scroll > max_scroll()) scroll = max_scroll();
}

static int nsel(void) { int n = 0; for (int v = 0; v < nvis; v++) if (E(v)->sel) n++; return n; }

static void update_status(void) {
    int n = nsel();
    char f[16];
    format_size(free_bytes, f, sizeof f);
    if (!n) {
        snprintf(status, sizeof status, search.text[0] ? _("%d öğe (arama)  •  %s boş") : _("%d öğe  •  %s boş"), nvis, f);
        return;
    }
    uint64_t bytes = 0;
    for (int v = 0; v < nvis; v++) if (E(v)->sel && E(v)->type != FT_DIR) bytes += E(v)->size;
    char b[16];
    format_size(bytes, b, sizeof b);
    if (n == 1 && cur >= 0 && E(cur)->sel) {
        struct entry *e = E(cur);
        if (e->type == FT_DIR) snprintf(status, sizeof status, _("\"%s\" — klasör"), e->name);
        else snprintf(status, sizeof status, "\"%s\" — %s, %s", e->name, _(kind_name[e->kind]), b);
    } else snprintf(status, sizeof status, _("%d / %d öğe seçildi%s%s"), n, nvis, bytes ? "  •  " : "", bytes ? b : "");
}

static void free_entries(void) {
    for (int i = 0; i < nall; i++) free(all[i].thumb);
    nall = 0;
}

/* klasoru oku; secim ve onizlemeler adla korunur */
static void load(void) {
    static char keep[64][64];
    int nkeep = 0;
    char curname[64] = "";
    for (int i = 0; i < nall && nkeep < 64; i++) if (all[i].sel) snprintf(keep[nkeep++], 64, "%s", all[i].name);
    if (cur >= 0 && cur < nvis) snprintf(curname, sizeof curname, "%s", E(cur)->name);
    /* eski onizlemeleri adlariyla sakla */
    static struct { char name[64]; uint32_t *t; } old_th[64];
    int nth = 0;
    for (int i = 0; i < nall; i++) {
        if (all[i].thumb && nth < 64) { snprintf(old_th[nth].name, 64, "%s", all[i].name); old_th[nth++].t = all[i].thumb; }
        else free(all[i].thumb);
        all[i].thumb = 0;
    }
    nall = 0;
    struct lum_dirent e;
    for (int i = 0; nall < MAXE && readdir(cwd, i, &e) > 0; i++) {
        if (!show_hidden && !in_trash() && e.name[0] == '.') continue;
        struct entry *x = &all[nall++];
        memset(x, 0, sizeof *x);
        snprintf(x->name, sizeof x->name, "%s", e.name);
        x->type = e.type;
        x->size = e.size;
        x->mtime = e.mtime;
        x->kind = kind_of(e.name, e.type);
        for (int k = 0; k < nkeep; k++) if (!strcmp(keep[k], e.name)) x->sel = true;
        for (int k = 0; k < nth; k++)
            if (old_th[k].t && !strcmp(old_th[k].name, e.name)) { x->thumb = old_th[k].t; old_th[k].t = 0; x->thumb_tried = true; }
    }
    for (int k = 0; k < nth; k++) free(old_th[k].t);
    sort_all();
    struct lum_fsinfo fi;
    if (fsinfo(&fi) == 0) free_bytes = fi.free_blocks * fi.block_size;
    filter();
    cur = -1;
    for (int v = 0; v < nvis; v++) if (curname[0] && !strcmp(E(v)->name, curname)) cur = v;
    update_status();
}

static void set_title(void) {
    const char *base = strrchr(cwd, '/');
    ui_title(win, in_trash() ? _("Çöp Kutusu") : !strcmp(cwd, "/") ? _("Bilgisayar") :
                  !strcmp(cwd, home_path) ? _("Ana Klasör") : base + 1);
}

static void go_ex(const char *path, bool record) {
    if (!is_dir(path)) { snprintf(status, sizeof status, _("Açılamadı: %s"), path); return; }
    struct lum_dirent probe;
    int pr = readdir(path, 0, &probe);
    if (pr < 0) { snprintf(status, sizeof status, _("\"%s\" açılamadı: %s"), path, strerror(pr)); return; }
    if (record && strcmp(path, cwd)) {
        if (nback == 16) { memmove(back_stack[0], back_stack[1], 15 * sizeof back_stack[0]); nback--; }
        snprintf(back_stack[nback++], LUM_PATH_MAX, "%s", cwd);
        nfwd = 0;
    }
    char newp[LUM_PATH_MAX];
    snprintf(newp, sizeof newp, "%s", path);
    for (int i = 0; i < nall; i++) all[i].sel = false;
    snprintf(cwd, sizeof cwd, "%s", newp);
    scroll = 0;
    cur = anchor = -1;
    renaming = searching = false;
    search.text[0] = 0; search.len = 0;
    free_entries();
    load();
    set_title();
}
static void go(const char *path) { go_ex(path, true); }

static void go_up(void) {
    if (!strcmp(cwd, "/")) return;
    char p[LUM_PATH_MAX], child[64];
    snprintf(p, sizeof p, "%s", cwd);
    snprintf(child, sizeof child, "%s", strrchr(cwd, '/') + 1);
    char *s = strrchr(p, '/');
    if (s == p) p[1] = 0; else *s = 0;
    go(p);
    for (int v = 0; v < nvis; v++)
        if (!strcmp(E(v)->name, child)) { cur = anchor = v; E(v)->sel = true; ensure_visible(v); }
    update_status();
}

static void go_back(void) {
    if (!nback) return;
    if (nfwd < 16) snprintf(fwd_stack[nfwd++], LUM_PATH_MAX, "%s", cwd);
    char p[LUM_PATH_MAX];
    snprintf(p, sizeof p, "%s", back_stack[--nback]);
    go_ex(p, false);
}

static void go_fwd(void) {
    if (!nfwd) return;
    if (nback < 16) snprintf(back_stack[nback++], LUM_PATH_MAX, "%s", cwd);
    char p[LUM_PATH_MAX];
    snprintf(p, sizeof p, "%s", fwd_stack[--nfwd]);
    go_ex(p, false);
}

/* ------------------------------------------------------------ secim */
static void select_only(int v) {
    for (int i = 0; i < nvis; i++) E(i)->sel = false;
    if (v >= 0 && v < nvis) E(v)->sel = true;
    cur = anchor = v;
    ensure_visible(v);
    update_status();
}

static void select_range(int a, int b) {
    if (a > b) { int t = a; a = b; b = t; }
    for (int i = 0; i < nvis; i++) E(i)->sel = i >= a && i <= b;
}

static void select_all(void) {
    for (int i = 0; i < nvis; i++) E(i)->sel = true;
    update_status();
}

/* ------------------------------------------------------------ islemler */
static void unique_in(const char *dir, const char *base, char *out) {
    char p[LUM_PATH_MAX];
    struct lum_stat st;
    const char *dot = strrchr(base, '.');
    int stem = dot && dot != base ? (int)(dot - base) : (int)strlen(base);
    for (int n = 1; n < 200; n++) {
        if (n == 1) snprintf(out, 64, "%s", base);
        else snprintf(out, 64, "%.*s %d%s", stem, base, n, base + stem);
        path_in(p, dir, out);
        if (stat(p, &st) < 0) return;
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

/* tasi: ayni diskte rename, degilse kopyala + sil */
static int move_path(const char *src, const char *dst) {
    int r = rename(src, dst);
    if (r == -18 /* EXDEV */) {
        r = clone(src, dst);
        if (r == 0 && rm_rec(src) < 0) r = -E_PERM;
    }
    return r;
}

static void open_path(const char *p, int kind) {
    if (kind == T_DIR) { go(p); return; }
    const char *name = strrchr(p, '/') ? strrchr(p, '/') + 1 : p;
    if (!strncmp(p, "/bin/", 5) && !strchr(p + 5, '/')) {
        char *argv[] = {(char *)name, 0};
        spawn(p, argv, SPAWN_DETACH);
        return;
    }
    if (kind == T_IMAGE && !has_ext(name, ".svg")) {
        char *argv[] = {"resimler", (char *)p, 0};
        spawn(LUM_BIN "resimler", argv, SPAWN_DETACH);
    } else if (kind == T_VIDEO || kind == T_AUDIO) {
        char *argv[] = {"videolar", (char *)p, 0};
        spawn(LUM_BIN "videolar", argv, SPAWN_DETACH);
    } else if (kind == T_HTML || kind == T_DOC || has_ext(name, ".svg")) {
        char url[LUM_PATH_MAX + 8];
        snprintf(url, sizeof url, "file://%s", p);
#ifdef LUM_LINUX
        char *argv[] = {"x-www-browser", url, 0};          /* varsayilan tarayici (Brave) */
        spawn("/usr/bin/x-www-browser", argv, SPAWN_DETACH);
#else
        char *argv[] = {"firefox", url, 0};
        spawn(LUM_BIN "firefox", argv, SPAWN_DETACH);
#endif
    } else if (kind == T_ARCHIVE) {
        snprintf(status, sizeof status, _("Arşivler henüz açılamıyor: Terminal'de 'tar' kullanabilirsin."));
    } else {
        char *argv[] = {"notdefteri", (char *)p, 0};
        spawn(LUM_BIN "notdefteri", argv, SPAWN_DETACH);
    }
}

static void open_sel(void) {
    int n = nsel();
    if (!n && cur >= 0) { E(cur)->sel = true; n = 1; }
    for (int v = 0; v < nvis; v++) {
        if (!E(v)->sel) continue;
        char p[LUM_PATH_MAX];
        path_in(p, cwd, E(v)->name);
        if (E(v)->type == FT_DIR) { if (n == 1) { go(p); return; } continue; }
        open_path(p, E(v)->kind);
    }
}

static void open_terminal(const char *dir) {
    char *argv[] = {"terminal", (char *)dir, 0};
    spawn(LUM_BIN "terminal", argv, SPAWN_DETACH);
}

static void new_item(bool folder) {
    char n[64], p[LUM_PATH_MAX];
    unique_in(cwd, folder ? _("yeni klasör") : _("yeni belge.txt"), n);
    path_in(p, cwd, n);
    int r = folder ? mkdir(p) : open(p, O_WRONLY | O_CREAT | O_TRUNC);
    if (!folder && r >= 0) close(r);
    if (r < 0) { snprintf(status, sizeof status, _("Oluşturulamadı: %s"), strerror(r)); return; }
    search.text[0] = 0; search.len = 0;
    load();
    for (int v = 0; v < nvis; v++) if (!strcmp(E(v)->name, n)) {
        select_only(v);
        renaming = true;
        snprintf(field.text, sizeof field.text, "%s", n);
        field.len = (int)strlen(field.text);
    }
}

static void start_rename(void) {
    if (cur < 0 || cur >= nvis) return;
    select_only(cur);
    renaming = true;
    snprintf(field.text, sizeof field.text, "%s", E(cur)->name);
    field.len = (int)strlen(field.text);
}

static void finish_rename(void) {
    renaming = false;
    if (cur < 0 || cur >= nvis || !field.len || !strcmp(field.text, E(cur)->name)) return;
    if (strchr(field.text, '/')) { snprintf(status, sizeof status, _("Ad '/' içeremez.")); return; }
    char a[LUM_PATH_MAX], b[LUM_PATH_MAX], name[64];
    snprintf(name, sizeof name, "%s", field.text);
    path_in(a, cwd, E(cur)->name);
    path_in(b, cwd, name);
    struct lum_stat st;
    if (stat(b, &st) == 0) { snprintf(status, sizeof status, _("\"%s\" zaten var."), name); return; }
    int r = rename(a, b);
    for (int v = 0; v < nvis; v++) E(v)->sel = false;
    load();
    if (r < 0) { snprintf(status, sizeof status, _("Yeniden adlandırılamadı: %s"), strerror(r)); return; }
    for (int v = 0; v < nvis; v++) if (!strcmp(E(v)->name, name)) select_only(v);
}

static void trash_sel(void) {
    int done = 0, failed = 0, err = 0;
    bool tr = in_trash();
    if (!tr) mkdir(trash_path);
    for (int v = 0; v < nvis; v++) {
        if (!E(v)->sel) continue;
        char p[LUM_PATH_MAX], dst[LUM_PATH_MAX], name[64];
        path_in(p, cwd, E(v)->name);
        int r;
        if (tr) r = rm_rec(p) < 0 ? -E_PERM : 0;
        else {
            unique_in(trash_path, E(v)->name, name);
            path_in(dst, trash_path, name);
            r = move_path(p, dst);
        }
        if (r < 0) { failed++; err = r; } else done++;
    }
    load();
    if (failed) snprintf(status, sizeof status, tr ? _("%d öğe silinemedi: %s") : _("%d öğe çöpe atılamadı: %s"), failed, strerror(err));
    else if (done) {
        char b[96];
        snprintf(b, sizeof b, tr ? _("%d öğe kalıcı olarak silindi.") : _("%d öğe Çöp Kutusu'na taşındı."), done);
        if (!tr) notify(_("Çöpe atıldı"), b, ICON_TRASH);
        snprintf(status, sizeof status, "%s", b);
    }
}

static void empty_trash(void) {
    struct lum_dirent e;
    char p[LUM_PATH_MAX];
    int n = 0;
    while (readdir(trash_path, 0, &e) > 0) {
        path_in(p, trash_path, e.name);
        if (rm_rec(p) < 0) break;
        n++;
    }
    load();
    snprintf(status, sizeof status, _("Çöp Kutusu boşaltıldı (%d öğe)."), n);
}

/* pano: "lumanov-dosyalar\nkopyala|kes\n/yol1\n/yol2..." (diger Dosyalar pencereleri de okur) */
#define CLIP_MAGIC "lumanov-dosyalar\n"
static void clip_sel(bool cut) {
    static char b[8192];
    int o = snprintf(b, sizeof b, CLIP_MAGIC "%s\n", cut ? "kes" : "kopyala"), n = 0;
    for (int v = 0; v < nvis && o < (int)sizeof b - LUM_PATH_MAX; v++) {
        if (!E(v)->sel) continue;
        char p[LUM_PATH_MAX];
        path_in(p, cwd, E(v)->name);
        o += snprintf(b + o, sizeof b - (size_t)o, "%s\n", p);
        n++;
    }
    if (!n) return;
    clip_set(b, o);
    snprintf(status, sizeof status, cut ? _("%d öğe kesildi. Hedef klasörde Ctrl+V ile yapıştır.")
                                        : _("%d öğe kopyalandı. Hedef klasörde Ctrl+V ile yapıştır."), n);
}

static bool clip_has_files(void) {
    char b[32];
    int n = clip_get(b, sizeof b);
    return n >= (int)strlen(CLIP_MAGIC) && !strncmp(b, CLIP_MAGIC, strlen(CLIP_MAGIC));
}

static void paste(void) {
    static char b[8192];
    int n = clip_get(b, sizeof b - 1);
    if (n <= 0 || strncmp(b, CLIP_MAGIC, strlen(CLIP_MAGIC))) { snprintf(status, sizeof status, _("Panoda dosya yok.")); return; }
    b[n] = 0;
    char *l = b + strlen(CLIP_MAGIC);
    char *e = strchr(l, '\n');
    if (!e) return;
    *e = 0;
    bool cut = !strcmp(l, "kes");
    int ok = 0, fail = 0, err = 0;
    char last[64] = "";
    for (l = e + 1; *l; l = e + 1) {
        e = strchr(l, '\n');
        if (e) *e = 0;
        if (l[0] == '/' && l[1]) {
            const char *base = strrchr(l, '/') + 1;
            char name[64], dst[LUM_PATH_MAX], parent[LUM_PATH_MAX];
            snprintf(parent, sizeof parent, "%s", l);
            char *sl = strrchr(parent, '/');
            if (sl == parent) parent[1] = 0; else *sl = 0;
            size_t ll = strlen(l);
            if (!strncmp(cwd, l, ll) && (cwd[ll] == '/' || !cwd[ll])) { fail++; err = -E_INVAL; }   /* kendi icine */
            else if (cut && !strcmp(parent, cwd)) ok++;                                         /* ayni yere */
            else {
                if (!strcmp(parent, cwd)) {
                    char t[64];
                    const char *dot = strrchr(base, '.');
                    if (dot && dot != base) snprintf(t, sizeof t, _("%.*s kopya%s"), (int)(dot - base), base, dot);
                    else snprintf(t, sizeof t, _("%s kopya"), base);
                    unique_in(cwd, t, name);
                } else unique_in(cwd, base, name);
                path_in(dst, cwd, name);
                int r = cut ? move_path(l, dst) : clone(l, dst);
                if (r < 0) { fail++; err = r; } else { ok++; snprintf(last, sizeof last, "%s", name); }
            }
        }
        if (!e) break;
    }
    if (cut && ok) clip_set("", 0);
    for (int v = 0; v < nvis; v++) E(v)->sel = false;
    load();
    for (int v = 0; v < nvis; v++) if (last[0] && !strcmp(E(v)->name, last)) { cur = anchor = v; E(v)->sel = true; ensure_visible(v); }
    update_status();
    if (fail) snprintf(status, sizeof status, _("%d öğe yapıştırıldı, %d başarısız: %s"), ok, fail, strerror(err));
    else snprintf(status, sizeof status, cut ? _("%d öğe taşındı.") : _("%d öğe kopyalandı."), ok);
}

static void duplicate_sel(void) {
    char saved[8192];
    int sn = clip_get(saved, sizeof saved);           /* kullanicinin panosunu bozma */
    clip_sel(false);
    paste();
    if (sn > 0) clip_set(saved, sn);
}

/* ------------------------------------------------------------ bilgi paneli */
static void du(const char *path, int depth) {
    if (info_files > 20000 || depth > 24) { info_more = true; return; }
    static char names[256][64];
    int n = 0;                                        /* readdir onbellegi ic ice cagrida bozulur: once adlari al */
    struct lum_dirent e;
    uint32_t types[256];
    for (int i = 0; n < 256 && readdir(path, i, &e) > 0; i++) {
        info_files++;
        if (e.type == FT_DIR) { snprintf(names[n], 64, "%s", e.name); types[n++] = 1; }
        else info_bytes += e.size;
    }
    if (n == 256) info_more = true;
    char (*local)[64] = malloc((size_t)n * 64);
    if (!local) return;
    memcpy(local, names, (size_t)n * 64);
    for (int i = 0; i < n; i++) {
        char c[LUM_PATH_MAX];
        path_in(c, path, local[i]);
        du(c, depth + 1);
    }
    (void)types;
    free(local);
}

static void open_info(int v) {
    if (v < 0 || v >= nvis) return;
    info_idx = v;
    info_open = true;
    info_bytes = info_files = 0;
    info_more = false;
    struct entry *e = E(v);
    if (e->type == FT_DIR) {
        char p[LUM_PATH_MAX];
        path_in(p, cwd, e->name);
        du(p, 0);
    } else info_bytes = e->size;
}

static rect_t info_rect(void) { return rect_make((win->w - 400) / 2, (win->h - 300) / 2, 400, 300); }
static rect_t info_close(void) { rect_t r = info_rect(); return rect_make(r.x + r.w - 104, r.y + r.h - 44, 88, 28); }

static void draw_info(canvas_t *c) {
    if (!info_open || info_idx < 0 || info_idx >= nvis) return;
    struct entry *e = E(info_idx);
    gfx_blend(c, 0, 0, win->w, win->h, RGB(0, 0, 0), 60);
    rect_t r = info_rect();
    gfx_round_blend(c, r.x + 2, r.y + 6, r.w, r.h, 12, 0, 50);
    gfx_round(c, r.x, r.y, r.w, r.h, 12, UI_LINE);
    gfx_round(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 11, UI_BG);
    char p[LUM_PATH_MAX];
    path_in(p, cwd, e->name);
    if (e->type == FT_DIR) gfx_icon_folder(c, r.x + 20, r.y + 18, 48);
    else gfx_icon_file(c, r.x + 20, r.y + 18, 48);
    ui_text_clip(c, r.x + 82, r.y + 24, r.w - 100, e->name, UI_TEXT);
    gfx_text(c, r.x + 82, r.y + 44, _(kind_name[e->kind]), UI_DIM);
    gfx_fill(c, r.x + 16, r.y + 80, r.w - 32, 1, UI_LINE);
    struct lum_stat st;
    bool ok = stat(p, &st) == 0;
    char sz[16];
    format_size(info_bytes, sz, sizeof sz);
    static const char *labels[6] = {N_("Boyut"), N_("İçerik"), N_("Konum"), N_("Sahibi"), N_("İzinler"), N_("Değiştirilme")};
    char vals[6][96];
    snprintf(vals[0], 96, _("%s (%lu bayt)%s"), sz, (unsigned long)info_bytes, info_more ? "+" : "");
    if (e->type == FT_DIR) snprintf(vals[1], 96, _("%lu öğe%s"), (unsigned long)info_files, info_more ? _(" (ve fazlası)") : "");
    else snprintf(vals[1], 96, "%s", ext_label(e->name)[0] ? ext_label(e->name) : _("Uzantısız dosya"));
    snprintf(vals[2], 96, "%s", cwd);
    struct user u;
    if (ok && user_by_uid((int)st.uid, &u) == 0) snprintf(vals[3], 96, _("%s (uid %u)"), u.name, st.uid);
    else snprintf(vals[3], 96, _("uid %u"), ok ? st.uid : 0);
    char perm[10] = "---------";
    for (int k = 0; k < 9 && ok; k++) if (st.mode & (0400u >> k)) perm[k] = "rwx"[k % 3];
    snprintf(vals[4], 96, "%s  (%03o)", perm, ok ? st.mode & 0777 : 0);
    fmt_date(ok ? st.mtime : e->mtime, vals[5], 96);
    for (int i = 0; i < 6; i++) {
        gfx_text(c, r.x + 20, r.y + 94 + i * 26, _(labels[i]), UI_DIM);
        ui_text_clip(c, r.x + 124, r.y + 94 + i * 26, r.w - 144, vals[i], UI_TEXT);
    }
    ui_button(c, info_close(), _("Kapat"), true);
}

/* ------------------------------------------------------------ onizleme */
static int thumbs_this_frame;
static void make_thumb(struct entry *e) {
    if (e->kind != T_IMAGE || e->size > 4 * 1024 * 1024 || has_ext(e->name, ".svg")) { e->thumb_tried = true; return; }
    if (thumbs_this_frame >= 2) return;                 /* kare basina en fazla iki: arayuz akici kalsin */
    thumbs_this_frame++;
    e->thumb_tried = true;
    char p[LUM_PATH_MAX];
    path_in(p, cwd, e->name);
    struct image_info inf;
    uint32_t *img = codec_load_image(p, &inf, 0);
    if (!img) return;
    uint32_t *t = malloc(THUMB * THUMB * 4);
    if (t && inf.width > 0 && inf.height > 0) {
        for (int i = 0; i < THUMB * THUMB; i++) t[i] = TRANSP;
        int dw = THUMB, dh = THUMB;
        if (inf.width > inf.height) dh = inf.height * THUMB / inf.width; else dw = inf.width * THUMB / inf.height;
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        codec_blit_bilinear(t, THUMB, 0, 0, THUMB, THUMB, (THUMB - dw) / 2, (THUMB - dh) / 2, dw, dh, img, inf.width, inf.height);
        e->thumb = t;
    } else free(t);
    free(img);
}

/* ------------------------------------------------------------ cizim */
static void draw_kind_icon(canvas_t *c, int x, int y, int s, struct entry *e) {
    if (e->type == FT_DIR) { gfx_icon_folder(c, x, y, s); return; }
    if (e->thumb && s >= 40) {
        int o = (s - THUMB) / 2;
        for (int yy = 0; yy < THUMB; yy++) {
            int Y = y + o + yy;
            if (Y < c->clip.y || Y >= c->clip.y + c->clip.h) continue;
            for (int xx = 0; xx < THUMB; xx++) {
                uint32_t px = e->thumb[yy * THUMB + xx];
                int X = x + o + xx;
                if (px != TRANSP && X >= c->clip.x && X < c->clip.x + c->clip.w) c->px[(size_t)Y * c->pitch + X] = px;
            }
        }
        return;
    }
    gfx_icon_file(c, x, y, s);
    const char *lab = ext_label(e->name);
    if (lab[0] && s >= 32) {
        int lw = gfx_text_width(lab) + 8;
        gfx_round(c, x + (s - lw) / 2, y + s - 22, lw, 16, 4, kind_col[e->kind]);
        gfx_text(c, x + (s - lw) / 2 + 4, y + s - 22, lab, RGB(255, 255, 255));
    } else if (e->kind != T_OTHER) gfx_round(c, x + s / 2 - 5, y + s - 10, 10, 6, 3, kind_col[e->kind]);
}

/* adres cubugu parcalari (cizim ve tiklama ayni hesabi kullanir) */
static int crumbs(char segs[][64], int *first) {
    int ns = 0;
    snprintf(segs[ns++], 64, _("Bilgisayar"));
    if (strcmp(cwd, "/")) {
        char tmp[LUM_PATH_MAX];
        snprintf(tmp, sizeof tmp, "%s", cwd + 1);
        for (char *p = tmp, *s; p && *p && ns < 16; p = s ? s + 1 : 0) {
            s = strchr(p, '/');
            if (s) *s = 0;
            snprintf(segs[ns++], 64, "%s", p);
        }
    }
    int total = 0;
    for (int i = 0; i < ns; i++) total += gfx_text_width(segs[i]) + 22;
    *first = 0;
    while (*first < ns - 1 && total > crumb_x1() - crumb_x0() - 16) { total -= gfx_text_width(segs[*first]) + 22; (*first)++; }
    return ns;
}

static void draw_toolbar(canvas_t *c) {
    int Wd = win->w;
    gfx_fill(c, SIDE_W, 0, Wd - SIDE_W, TOOL_H, UI_PANEL);
    gfx_fill(c, SIDE_W, TOOL_H - 1, Wd - SIDE_W, 1, UI_LINE);
    ui_button(c, btn_back(), "<", false);
    ui_button(c, btn_fwd(), ">", false);
    if (!nback) gfx_blend(c, btn_back().x, btn_back().y, 30, 28, UI_PANEL, 150);
    if (!nfwd) gfx_blend(c, btn_fwd().x, btn_fwd().y, 30, 28, UI_PANEL, 150);
    char segs[16][64];
    int first, ns = crumbs(segs, &first), x = crumb_x0();
    if (first) { gfx_text(c, x, 16, "…", UI_DIM); x += 16; }
    for (int i = first; i < ns; i++) {
        bool last = i == ns - 1;
        int tw = gfx_text_width(segs[i]);
        if (last) gfx_round(c, x - 6, 11, tw + 12, 26, 6, UI_HOVER);
        gfx_text(c, x, 16, segs[i], last ? UI_TEXT : UI_DIM);
        x += tw + 6;
        if (!last) { gfx_text(c, x, 16, "›", UI_DIM); x += 16; }
    }
    for (int i = 0; i < 2; i++) {                       /* gorunum: simge / liste */
        rect_t r = btn_view(i);
        bool on = (i == 1) == list_view;
        gfx_round(c, r.x, r.y, r.w, r.h, 6, on ? UI_ACCENT : UI_LINE);
        gfx_round(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 5, on ? UI_ACCENT : UI_WHITE);
        uint32_t ink = on ? RGB(255, 255, 255) : UI_DIM;
        if (!i) for (int k = 0; k < 4; k++) gfx_round(c, r.x + 11 + (k % 2) * 8, r.y + 7 + (k / 2) * 8, 6, 6, 1, ink);
        else for (int k = 0; k < 3; k++) { gfx_fill(c, r.x + 10, r.y + 8 + k * 5, 3, 3, ink); gfx_fill(c, r.x + 15, r.y + 8 + k * 5, 11, 3, ink); }
    }
    rect_t s = search_rect();                            /* arama */
    gfx_round(c, s.x, s.y, s.w, s.h, 8, searching ? UI_ACCENT : UI_LINE);
    gfx_round(c, s.x + 1, s.y + 1, s.w - 2, s.h - 2, 7, UI_WHITE);
    gfx_circle(c, s.x + 15, s.y + 13, 5, UI_DIM);
    gfx_circle(c, s.x + 15, s.y + 13, 3, UI_WHITE);
    gfx_line(c, s.x + 18, s.y + 17, s.x + 21, s.y + 20, UI_DIM);
    rect_t o = c->clip;
    gfx_clip(c, rect_intersect(o, rect_make(s.x + 26, s.y, s.w - 30, s.h)));
    if (search.text[0]) {
        int tw = gfx_text_width(search.text);
        int tx = tw > s.w - 40 ? s.x + s.w - 10 - tw : s.x + 28;
        gfx_text(c, tx, s.y + 6, search.text, UI_TEXT);
        if (searching) gfx_fill(c, tx + tw + 1, s.y + 5, 1, 18, UI_ACCENT);
    } else {
        gfx_text(c, s.x + 30, s.y + 6, _("Bu klasörde ara"), UI_DIM);
        if (searching) gfx_fill(c, s.x + 28, s.y + 5, 1, 18, UI_ACCENT);
    }
    c->clip = o;
}

static void draw_sidebar(canvas_t *c) {
    gfx_fill(c, 0, 0, SIDE_W, win->h, UI_SIDEBAR);
    gfx_fill(c, SIDE_W - 1, 0, 1, win->h, UI_LINE);
    for (int i = 0; i < nsb; i++) {
        rect_t r = sb_rect(i);
        if (r.y > win->h - 30) break;
        if (sb[i].header) { gfx_text_bold(c, r.x + 6, r.y + 4, sb[i].label, UI_DIM); continue; }
        if (!strcmp(cwd, sb[i].path)) gfx_round(c, r.x, r.y, r.w, r.h, 6, UI_HOVER);
        if (sb[i].icon) gfx_icon(c, r.x + 5, r.y + 2, 20, sb[i].icon);
        else gfx_icon_folder(c, r.x + 6, r.y + 3, 18);
        ui_text_clip(c, r.x + 32, r.y + 4, r.w - 36, sb[i].label, UI_TEXT);
    }
}

static int col_x(int i) {                                /* liste sutunlari: ad, boyut, tur, tarih */
    rect_t a = content();
    int xs[4] = {a.x + 36, a.x + a.w - 380, a.x + a.w - 290, a.x + a.w - 166};
    return xs[i];
}

static void draw_header(canvas_t *c) {
    rect_t a = content();
    gfx_fill(c, a.x, a.y, a.w, HEAD_H, UI_PANEL);
    gfx_fill(c, a.x, a.y + HEAD_H - 1, a.w, 1, UI_LINE);
    static const char *h[4] = {N_("Ad"), N_("Boyut"), N_("Tür"), N_("Değiştirilme")};
    for (int i = 0; i < 4; i++) {
        if (i) gfx_fill(c, col_x(i) - 8, a.y + 5, 1, HEAD_H - 10, UI_LINE);
        gfx_text_bold(c, col_x(i), a.y + 5, _(h[i]), sort_key == i ? UI_TEXT : UI_DIM);
        if (sort_key == i) {                             /* siralama oku */
            int ax = col_x(i) + gfx_text_width_bold(_(h[i])) + 8, ay = a.y + 10;
            for (int k = 0; k < 4; k++) gfx_fill(c, ax + k, sort_desc ? ay + k : ay + 3 - k, 7 - 2 * k, 1, UI_DIM);
        }
    }
}

static int header_hit(int x) {
    rect_t a = content();
    int xs[5] = {a.x, col_x(1) - 8, col_x(2) - 8, col_x(3) - 8, a.x + a.w};
    for (int i = 0; i < 4; i++) if (x >= xs[i] && x < xs[i + 1]) return i;
    return -1;
}

static void draw_items(canvas_t *c) {
    rect_t a = content();
    rect_t body = rect_make(a.x, body_top(), a.w, a.y + a.h - body_top());
    rect_t old = c->clip;
    gfx_clip(c, rect_intersect(old, body));
    thumbs_this_frame = 0;
    if (!nvis) ui_text_center(c, body, search.text[0] ? _("Aramayla eşleşen öğe yok") : in_trash() ? _("Çöp Kutusu boş") : _("Bu klasör boş"), UI_DIM);
    for (int v = 0; v < nvis; v++) {
        rect_t r = item_rect(v);
        if (r.y + r.h < body.y) continue;
        if (r.y > body.y + body.h) break;
        struct entry *e = E(v);
        bool ren = renaming && v == cur;
        if (list_view) {
            if (e->sel) gfx_round(c, r.x, r.y + 1, r.w, r.h - 2, 5, UI_SELECT);
            else if (v % 2) gfx_fill(c, r.x, r.y, r.w, r.h, gfx_mix(UI_WHITE, UI_PANEL, 90));
            draw_kind_icon(c, r.x + 8, r.y + 3, 18, e);
            int x1 = col_x(1);
            if (ren) {
                gfx_fill(c, r.x + 30, r.y + 2, x1 - r.x - 40, r.h - 4, UI_ACCENT);
                gfx_fill(c, r.x + 31, r.y + 3, x1 - r.x - 42, r.h - 6, UI_WHITE);
                int tw = gfx_text(c, r.x + 35, r.y + 4, field.text, UI_TEXT);
                gfx_fill(c, r.x + 36 + tw, r.y + 4, 1, 16, UI_ACCENT);
            } else ui_text_clip(c, r.x + 32, r.y + 4, x1 - r.x - 44, e->name, UI_TEXT);
            char t[48];
            if (e->type == FT_DIR) snprintf(t, sizeof t, "—");
            else format_size(e->size, t, sizeof t);
            gfx_text(c, x1, r.y + 4, t, UI_DIM);
            gfx_text(c, col_x(2), r.y + 4, _(kind_name[e->kind]), UI_DIM);
            fmt_date(e->mtime, t, sizeof t);
            ui_text_clip(c, col_x(3), r.y + 4, a.x + a.w - col_x(3) - 8, t, UI_DIM);
            continue;
        }
        if (e->sel) gfx_round(c, r.x, r.y, r.w, r.h, 8, UI_SELECT);
        if (!e->thumb_tried && e->kind == T_IMAGE) make_thumb(e);
        draw_kind_icon(c, r.x + (r.w - 56) / 2, r.y + 4, 56, e);
        if (ren) {
            gfx_fill(c, r.x - 2, r.y + 63, r.w + 4, 20, UI_ACCENT);
            gfx_fill(c, r.x - 1, r.y + 64, r.w + 2, 18, UI_WHITE);
            rect_t o2 = c->clip;
            gfx_clip(c, rect_intersect(o2, rect_make(r.x, r.y + 64, r.w, 18)));
            int tw = gfx_text_width(field.text);
            int tx = tw > r.w - 6 ? r.x + r.w - 6 - tw : r.x + 2;
            gfx_text(c, tx, r.y + 65, field.text, UI_TEXT);
            gfx_fill(c, tx + tw, r.y + 65, 1, 16, UI_ACCENT);
            c->clip = o2;
            continue;
        }
        /* ad: en fazla iki satir, sigmazsa ".." */
        char l1[64], l2[64];
        int k = 0;
        for (const char *p = e->name; *p;) {
            const char *q = p;
            utf8_next(&q);
            char tryb[64];
            snprintf(tryb, sizeof tryb, "%.*s", (int)(q - e->name), e->name);
            if (gfx_text_width(tryb) > r.w - 6) break;
            k = (int)(q - e->name);
            p = q;
        }
        snprintf(l1, sizeof l1, "%.*s", k, e->name);
        snprintf(l2, sizeof l2, "%s", e->name + k);
        if (gfx_text_width(l2) > r.w - 6) {
            int keep = 0;
            for (const char *q = l2; *q;) {
                const char *q2 = q;
                utf8_next(&q2);
                char tb[64];
                snprintf(tb, sizeof tb, "%.*s..", (int)(q2 - l2), l2);
                if (gfx_text_width(tb) > r.w - 6) break;
                keep = (int)(q2 - l2);
                q = q2;
            }
            snprintf(l2 + keep, sizeof l2 - (size_t)keep, "..");
        }
        gfx_text(c, r.x + (r.w - gfx_text_width(l1)) / 2, r.y + 64, l1, UI_TEXT);
        if (l2[0]) gfx_text(c, r.x + (r.w - gfx_text_width(l2)) / 2, r.y + 80, l2, UI_TEXT);
    }
    c->clip = old;
    /* kaydirma cubugu */
    int tr = total_rows(), vr = vis_rows();
    if (tr > vr) {
        int bh = body.h * vr / tr;
        if (bh < 24) bh = 24;
        int by = body.y + (body.h - bh) * scroll / (tr - vr);
        gfx_round_blend(c, a.x + a.w - 8, by + 2, 5, bh - 4, 2, UI_DIM, 120);
    }
}

static void draw(void) {
    canvas_t *c = &win->c;
    int Wd = win->w, Hd = win->h;
    gfx_fill(c, 0, 0, Wd, Hd, UI_WHITE);
    draw_sidebar(c);
    draw_toolbar(c);
    if (list_view) draw_header(c);
    draw_items(c);
    gfx_fill(c, SIDE_W, Hd - STATUS_H, Wd - SIDE_W, STATUS_H, UI_PANEL);
    gfx_fill(c, SIDE_W, Hd - STATUS_H, Wd - SIDE_W, 1, UI_LINE);
    int sw = Wd - SIDE_W - 24;
    if (in_trash() && nall) { ui_button(c, btn_empty(), _("Çöpü Boşalt"), false); sw -= 140; }
    ui_text_clip(c, SIDE_W + 12, Hd - STATUS_H + 5, sw, status, UI_DIM);
    ui_menu_draw(&ctx, c);
    draw_info(c);
    ui_flush(win);
}

/* ------------------------------------------------------------ fare */
static int item_at(int x, int y) {
    rect_t a = content();
    if (x < a.x || y < body_top() || y >= a.y + a.h) return -2;
    for (int v = 0; v < nvis; v++) {
        rect_t r = item_rect(v);
        if (r.y > a.y + a.h) break;
        if (ui_hit(r, x, y)) return v;
    }
    return -1;
}

enum { C_OPEN, C_CUT, C_COPY, C_PASTE, C_DUP, C_RENAME, C_TRASH, C_INFO, C_TERM,
       C_NEWDIR, C_NEWDOC, C_HIDDEN, C_VIEW, C_REFRESH, C_EMPTY };
static int ctx_act[12];

static void ctx_add(const char *label, int act) {
    if (ctx.n >= 12) return;
    ctx.items[ctx.n] = label;
    ctx_act[ctx.n++] = act;
}

static void right_click(int x, int y) {
    int v = item_at(x, y);
    if (v == -2) return;
    if (renaming) finish_rename();
    ctx.n = 0;
    if (v >= 0) {
        if (!E(v)->sel) select_only(v);
        cur = v;
        bool one = nsel() == 1;
        ctx_add(_("Aç"), C_OPEN);
        ctx_add(_("Kes"), C_CUT);
        ctx_add(_("Kopyala"), C_COPY);
        ctx_add(_("Çoğalt"), C_DUP);
        if (one) ctx_add(_("Yeniden Adlandır"), C_RENAME);
        ctx_add(in_trash() ? _("Kalıcı Olarak Sil") : _("Çöp Kutusuna Taşı"), C_TRASH);
        if (one) ctx_add(_("Bilgi Al"), C_INFO);
        if (one && E(v)->type == FT_DIR) ctx_add(_("Terminalde Aç"), C_TERM);
    } else {
        select_only(-1);
        ctx_add(_("Yeni Klasör"), C_NEWDIR);
        ctx_add(_("Yeni Belge"), C_NEWDOC);
        if (clip_has_files()) ctx_add(_("Yapıştır"), C_PASTE);
        ctx_add(list_view ? _("Simge Görünümü") : _("Liste Görünümü"), C_VIEW);
        ctx_add(show_hidden ? _("Gizli Dosyaları Gizle") : _("Gizli Dosyaları Göster"), C_HIDDEN);
        ctx_add(_("Terminalde Aç"), C_TERM);
        if (in_trash() && nall) ctx_add(_("Çöpü Boşalt"), C_EMPTY);
        ctx_add(_("Yenile"), C_REFRESH);
    }
    ctx_target = v;
    ui_menu_open(&ctx, win, x, y);
}

static void ctx_do(int act) {
    switch (act) {
    case C_OPEN: open_sel(); break;
    case C_CUT: clip_sel(true); break;
    case C_COPY: clip_sel(false); break;
    case C_PASTE: paste(); break;
    case C_DUP: duplicate_sel(); break;
    case C_RENAME: start_rename(); break;
    case C_TRASH: trash_sel(); break;
    case C_INFO: open_info(cur); break;
    case C_TERM:
        if (ctx_target >= 0 && ctx_target < nvis) { char p[LUM_PATH_MAX]; path_in(p, cwd, E(ctx_target)->name); open_terminal(p); }
        else open_terminal(cwd);
        break;
    case C_NEWDIR: new_item(true); break;
    case C_NEWDOC: new_item(false); break;
    case C_HIDDEN: show_hidden = !show_hidden; load(); break;
    case C_VIEW: list_view = !list_view; scroll = 0; ensure_visible(cur); break;
    case C_REFRESH: load(); build_sidebar(); break;
    case C_EMPTY: empty_trash(); break;
    }
}

static bool crumb_click(int x, int y) {
    if (y < 8 || y > 40 || x < crumb_x0() || x > crumb_x1()) return false;
    char segs[16][64];
    int first, ns = crumbs(segs, &first), xx = crumb_x0();
    if (first) xx += 16;
    for (int i = first; i < ns; i++) {
        int tw = gfx_text_width(segs[i]);
        if (x >= xx - 6 && x < xx + tw + 8) {
            if (i == ns - 1) return true;
            char p[LUM_PATH_MAX] = "/";
            int o = 1;
            for (int k = 1; k <= i; k++) o += snprintf(p + o, sizeof p - (size_t)o, "%s%s", k > 1 ? "/" : "", segs[k]);
            go(p);
            return true;
        }
        xx += tw + 22;
    }
    return true;
}

static void click(int x, int y, uint32_t mods) {
    if (info_open) {
        if (!ui_hit(info_rect(), x, y) || ui_hit(info_close(), x, y)) info_open = false;
        return;
    }
    if (ctx.open) {
        int k = ui_menu_hit(&ctx, x, y);
        ctx.open = false;
        if (k >= 0) ctx_do(ctx_act[k]);
        return;
    }
    if (renaming) finish_rename();
    searching = ui_hit(search_rect(), x, y);
    if (searching) return;
    if (ui_hit(btn_back(), x, y)) { go_back(); return; }
    if (ui_hit(btn_fwd(), x, y)) { go_fwd(); return; }
    for (int i = 0; i < 2; i++)
        if (ui_hit(btn_view(i), x, y)) { list_view = i == 1; scroll = 0; ensure_visible(cur); return; }
    if (crumb_click(x, y)) return;
    if (in_trash() && nall && ui_hit(btn_empty(), x, y)) { empty_trash(); return; }
    for (int i = 0; i < nsb; i++)
        if (!sb[i].header && ui_hit(sb_rect(i), x, y)) { go(sb[i].path); return; }
    if (list_view && y >= TOOL_H && y < TOOL_H + HEAD_H && x >= SIDE_W) {
        int h = header_hit(x);
        if (h >= 0) { if (sort_key == h) sort_desc = !sort_desc; else { sort_key = h; sort_desc = 0; } load(); }
        return;
    }
    int v = item_at(x, y);
    if (v == -2) return;
    bool dbl = ui_double_click(x, y);
    if (v < 0) { select_only(-1); return; }
    if (mods & MOD_CTRL) { E(v)->sel = !E(v)->sel; cur = anchor = v; update_status(); return; }
    if ((mods & MOD_SHIFT) && anchor >= 0) { select_range(anchor, v); cur = v; update_status(); return; }
    if (dbl && v == cur) { open_sel(); return; }
    if (!E(v)->sel || nsel() > 1) select_only(v);
    cur = anchor = v;
    update_status();
}

/* ------------------------------------------------------------ klavye */
static void move_cursor(int nv, uint32_t mods) {
    if (!nvis) return;
    if (nv < 0) nv = 0;
    if (nv >= nvis) nv = nvis - 1;
    if ((mods & MOD_SHIFT) && anchor >= 0) { select_range(anchor, nv); cur = nv; ensure_visible(nv); update_status(); }
    else select_only(nv);
}

static void key(struct gui_event *e) {
    if (info_open) { if (e->key == KEY_ESC || e->key == KEY_ENTER) info_open = false; return; }
    if (ctx.open) { if (e->key == KEY_ESC) ctx.open = false; return; }
    if (renaming) {
        if (e->key == KEY_ENTER) finish_rename();
        else if (e->key == KEY_ESC) renaming = false;
        else ui_field_key(&field, e);
        return;
    }
    bool ctrl = e->mods & MOD_CTRL, alt = e->mods & MOD_ALT;
    if (searching && !ctrl) {
        if (e->key == KEY_ESC) { search.text[0] = 0; search.len = 0; searching = false; filter(); update_status(); return; }
        if (e->key == KEY_ENTER || e->key == KEY_DOWN) { searching = false; if (nvis) select_only(0); return; }
        if (ui_field_key(&search, e)) { scroll = 0; cur = -1; filter(); update_status(); }
        return;
    }
    int step = list_view ? 1 : cols();
    if (ctrl && e->key == KEY_CHAR) {
        switch (lower((char)e->ch)) {
        case 'a': select_all(); return;
        case 'c': clip_sel(false); return;
        case 'x': clip_sel(true); return;
        case 'v': paste(); return;
        case 'd': duplicate_sel(); return;
        case 'n': new_item(!(e->mods & MOD_SHIFT)); return;
        case 'f': searching = true; return;
        case 'h': show_hidden = !show_hidden; load(); return;
        case 'i': open_info(cur); return;
        case 't': open_terminal(cwd); return;
        case '1': list_view = false; ensure_visible(cur); return;
        case '2': list_view = true; ensure_visible(cur); return;
        }
        return;
    }
    switch (e->key) {
    case KEY_LEFT:  if (alt) go_back(); else if (!list_view) move_cursor(cur < 0 ? 0 : cur - 1, e->mods); return;
    case KEY_RIGHT: if (alt) go_fwd(); else if (!list_view) move_cursor(cur < 0 ? 0 : cur + 1, e->mods); return;
    case KEY_UP:    if (alt) go_up(); else move_cursor(cur < 0 ? 0 : cur - step, e->mods); return;
    case KEY_DOWN:  if (alt) open_sel(); else move_cursor(cur < 0 ? 0 : cur + step, e->mods); return;
    case KEY_HOME:  move_cursor(0, e->mods); return;
    case KEY_END:   move_cursor(nvis - 1, e->mods); return;
    case KEY_PGUP:  move_cursor(cur - step * vis_rows(), e->mods); return;
    case KEY_PGDN:  move_cursor(cur + step * vis_rows(), e->mods); return;
    case KEY_ENTER: open_sel(); return;
    case KEY_F2:    start_rename(); return;
    case KEY_F5:    load(); build_sidebar(); return;
    case KEY_DELETE: trash_sel(); return;
    case KEY_BACKSPACE: go_up(); return;
    case KEY_ESC:
        if (search.text[0]) { search.text[0] = 0; search.len = 0; filter(); update_status(); }
        else select_only(-1);
        return;
    case KEY_CHAR:                                  /* harf yaz: o adla baslayan ogeye git */
        if (e->ch > ' ' && e->ch < 127 && !alt) {
            uint64_t now = uptime_ms();
            size_t l = now - tdc_t > 900 ? 0 : strlen(tdc);
            tdc_t = now;
            if (l < sizeof tdc - 1) { tdc[l] = lower((char)e->ch); tdc[l + 1] = 0; }
            for (int v = 0; v < nvis; v++) {
                size_t k = 0;
                while (tdc[k] && lower(E(v)->name[k]) == tdc[k]) k++;
                if (!tdc[k]) { select_only(v); return; }
            }
        }
        return;
    }
}

/* ------------------------------------------------------------ ana dongu */
static bool thumbs_pending(void) {
    if (list_view) return false;
    for (int v = scroll * cols(); v < nvis; v++) {
        rect_t r = item_rect(v);
        if (r.y > win->h) break;
        if (E(v)->kind == T_IMAGE && !E(v)->thumb_tried) return true;
    }
    return false;
}

int main(int argc, char **argv) {
    all = malloc(sizeof(struct entry) * MAXE);
    vis = malloc(sizeof(int) * MAXE);
    if (!all || !vis) return 1;
    struct lum_sysinfo si;
    sysinfo(&si);
    tz_off = (int)si.tz_offset;
    snprintf(home_path, sizeof home_path, "%s", home_dir());
    snprintf(trash_path, sizeof trash_path, "%s/.cop", home_path);
    win = ui_open_ex(_("Dosyalar"), 880, 540, WIN_RESIZABLE);
    if (!win) return 1;
    build_sidebar();
    const char *start = argc > 1 ? argv[1] : home_path;
    if (!strcmp(start, "/cop")) start = trash_path;
    snprintf(cwd, sizeof cwd, "/");
    go_ex(start, false);
    if (strcmp(cwd, start) && strcmp(start, "/")) go_ex(home_path, false);
    uint64_t last_reload = uptime_ms();
    for (;;) {
        draw();
        bool pend = thumbs_pending();
        struct gui_event e;
        int got = ui_event(win, &e, pend ? 0 : 2000);
        if (got <= 0) {
            /* bosta: klasoru tazele (baska uygulamalarin degisiklikleri, takilan diskler) */
            if (!pend && !renaming && !ctx.open && !info_open && uptime_ms() - last_reload >= 2000) {
                load();
                build_sidebar();
                last_reload = uptime_ms();
            }
            continue;
        }
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_RESIZE) { if (scroll > max_scroll()) scroll = max_scroll(); continue; }
        if (e.type == EV_MOUSE_DOWN) {
            if (e.buttons & 2) { if (!info_open) right_click(e.x, e.y); }
            else click(e.x, e.y, e.mods);
        }
        if (e.type == EV_MOUSE_MOVE && ctx.open) ctx.hover = ui_menu_hit(&ctx, e.x, e.y);
        if (e.type == EV_SCROLL && !info_open) {
            scroll += e.y * (list_view ? 3 : 1);
            if (scroll > max_scroll()) scroll = max_scroll();
            if (scroll < 0) scroll = 0;
        }
        if (e.type == EV_KEY) key(&e);
    }
    free_entries();
    ui_close(win);
    return 0;
}
