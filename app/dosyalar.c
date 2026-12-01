/* Dosyalar - dosya yoneticisi (Finder benzeri)
 *  - Cogalt: APFS tarzi aninda klon (CoW)
 *  - Sil: Cop Kutusu'na tasir (LumFS'te tasima = sadece yol degisikligi)
 *  - Sag tik menusu, yeniden adlandirma, tekerlekle kaydirma, boyutlandirma */
#include "ui.h"

#define TOOL_H 44
#define SIDE_W 156
#define STATUS_H 26
#define CELL_W 100
#define CELL_H 88
#define MAXE 2048

struct entry { char name[64]; uint32_t type; uint64_t size; };

static window_t *win;
static char cwd[LUM_PATH_MAX];
static char home_path[64], docs_path[80], pics_path[80], vids_path[80], trash_path[80];
static struct entry ents[MAXE];
static int nents, sel = -1, scroll;
static char status[128];
static ui_menu_t ctx;
static int ctx_target = -1;
static bool renaming, show_hidden;
static ui_field_t field;

static const struct { const char *label, *path; } favs[] = {
    {"Ana Klasör", home_path}, {"Belgeler", docs_path},
    {"Resimler", pics_path}, {"Videolar", vids_path}, {"Çöp Kutusu", trash_path},
};
#define FAV_N ((int)(sizeof favs / sizeof favs[0]))

static bool in_trash(void)     { return !strcmp(cwd, trash_path); }
static rect_t btn_back(void)   { return rect_make(SIDE_W + 10, 8, 30, 28); }
static rect_t btn_new(void)    { return rect_make(win->w - 304, 8, 112, 28); }
static rect_t btn_dup(void)    { return rect_make(win->w - 186, 8, 80, 28); }
static rect_t btn_del(void)    { return rect_make(win->w - 100, 8, 92, 28); }
static rect_t fav_rect(int i)  { return rect_make(8, TOOL_H + 30 + i * 26, SIDE_W - 16, 24); }
static int cols(void)          { int c = (win->w - SIDE_W - 16) / CELL_W; return c < 1 ? 1 : c; }
static int vis_rows(void)      { return (win->h - TOOL_H - STATUS_H - 8) / CELL_H; }
static int max_scroll(void)    { int m = (nents + cols() - 1) / cols() - vis_rows(); return m < 0 ? 0 : m; }

static rect_t cell_rect(int i) {
    int r = i / cols() - scroll, c = i % cols();
    return rect_make(SIDE_W + 8 + c * CELL_W, TOOL_H + 8 + r * CELL_H, CELL_W - 4, CELL_H - 4);
}

static void path_in(char *out, const char *dir, const char *name) {
    if (!strcmp(dir, "/")) snprintf(out, LUM_PATH_MAX, "/%s", name);
    else snprintf(out, LUM_PATH_MAX, "%s/%s", dir, name);
}
static void path_join(char *out, const char *name) { path_in(out, cwd, name); }

static void update_status(void) {
    struct lum_fsinfo fi;
    fsinfo(&fi);
    char f[16];
    format_size(fi.free_blocks * fi.block_size, f, sizeof f);
    snprintf(status, sizeof status, "%d öğe • %s boş", nents, f);
}

static void load(void) {
    nents = 0;
    sel = -1;
    renaming = false;
    struct lum_dirent e;
    for (int i = 0; nents < MAXE && readdir(cwd, i, &e) > 0; i++) {
        if (!show_hidden && !in_trash() && e.name[0] == '.') continue;
        snprintf(ents[nents].name, sizeof ents[nents].name, "%s", e.name);
        ents[nents].type = e.type;
        ents[nents].size = e.size;
        nents++;
    }
    for (int i = 1; i < nents; i++)                 /* once klasorler, sonra alfabetik */
        for (int j = i; j > 0; j--) {
            struct entry *a = &ents[j - 1], *b = &ents[j];
            bool swap = a->type != b->type ? b->type == FT_DIR : strcmp(a->name, b->name) > 0;
            if (!swap) break;
            struct entry t = *a; *a = *b; *b = t;
        }
    if (scroll > max_scroll()) scroll = max_scroll();
    update_status();
}

static void go(const char *path) {
    snprintf(cwd, sizeof cwd, "%s", path);
    scroll = 0;
    load();
    const char *base = strrchr(cwd, '/');
    ui_title(win, in_trash() ? "Çöp Kutusu" : !strcmp(cwd, "/") ? "Sistem" : base + 1);
}

static int find(const char *name) {
    for (int i = 0; i < nents; i++) if (!strcmp(ents[i].name, name)) return i;
    return -1;
}

static void select_entry(int i) {
    sel = i;
    renaming = false;
    if (i < 0) { update_status(); return; }
    char p[LUM_PATH_MAX], sz[16];
    path_join(p, ents[i].name);
    struct lum_stat st;
    if (stat(p, &st) < 0) return;
    format_size(st.size, sz, sizeof sz);
    if (st.type == FT_DIR) snprintf(status, sizeof status, "%s — klasör", ents[i].name);
#ifdef LUM_LINUX
    else snprintf(status, sizeof status, "%s — %s", ents[i].name, sz);
#else
    else snprintf(status, sizeof status, "%s — %s, %lu blok (%lu paylaşımlı)", ents[i].name, sz,
                  st.blocks, st.shared_blocks);
#endif
}

static void unique_in(const char *dir, const char *base, char *out) {
    char p[LUM_PATH_MAX];
    struct lum_stat st;
    for (int n = 1; n < 100; n++) {
        if (n == 1) snprintf(out, 64, "%s", base);
        else snprintf(out, 64, "%s %d", base, n);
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

static bool has_ext(const char *name, const char *ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl <= el) return false;
    const char *s = name + nl - el;
    for (size_t i = 0; i < el; i++) {
        char a = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + 32) : s[i];
        if (a != ext[i]) return false;
    }
    return true;
}

static void open_entry(int i) {
    char p[LUM_PATH_MAX];
    path_join(p, ents[i].name);
    if (ents[i].type == FT_DIR) { go(p); return; }
    if (!strcmp(cwd, "/bin")) {
        char *argv[] = {ents[i].name, 0};
        spawn(p, argv, SPAWN_DETACH);
    } else if (has_ext(ents[i].name, ".png") || has_ext(ents[i].name, ".jpg") ||
               has_ext(ents[i].name, ".jpeg") || has_ext(ents[i].name, ".ico") ||
               has_ext(ents[i].name, ".qoi") || has_ext(ents[i].name, ".bmp") ||
               has_ext(ents[i].name, ".tga") || has_ext(ents[i].name, ".ppm") ||
               has_ext(ents[i].name, ".pgm")) {
        char *argv[] = {"resimler", p, 0};
        spawn("/bin/resimler", argv, SPAWN_DETACH);
    } else if (has_ext(ents[i].name, ".mp4") || has_ext(ents[i].name, ".lmv") ||
               has_ext(ents[i].name, ".avi") || has_ext(ents[i].name, ".wav")) {
        char *argv[] = {"videolar", p, 0};
        spawn("/bin/videolar", argv, SPAWN_DETACH);
    } else if (has_ext(ents[i].name, ".html") || has_ext(ents[i].name, ".htm")) {
        char url[LUM_PATH_MAX + 8];
        snprintf(url, sizeof url, "file://%s", p);
        char *argv[] = {"firefox", url, 0};
        spawn("/bin/firefox", argv, SPAWN_DETACH);
    } else {
        char *argv[] = {"notdefteri", p, 0};
        spawn("/bin/notdefteri", argv, SPAWN_DETACH);
    }
}

static void duplicate(int i) {
    char base[64], name[64], src[LUM_PATH_MAX], dst[LUM_PATH_MAX];
    snprintf(base, sizeof base, "%s kopya", ents[i].name);
    unique_in(cwd, base, name);
    path_join(src, ents[i].name);
    path_join(dst, name);
    int r = clone(src, dst);
    load();
    if (r < 0) snprintf(status, sizeof status, "Çoğaltılamadı: %s", strerror(r));
    else {
        select_entry(find(name));
        char b[128];
#ifdef LUM_LINUX
        snprintf(b, sizeof b, "\"%s\" oluşturuldu.", name);
#else
        snprintf(b, sizeof b, "\"%s\" anında kopyalandı; veri bloklarını paylaştığı için ek yer kaplamıyor.", name);
#endif
        notify("Çoğaltıldı", b, ICON_FILES);
    }
}

static void delete_entry(int i) {
    char p[LUM_PATH_MAX], name[64], dst[LUM_PATH_MAX];
    path_join(p, ents[i].name);
    if (in_trash()) {
        if (rm_rec(p) < 0) { load(); snprintf(status, sizeof status, "Silinemedi: %s", ents[i].name); return; }
    } else {                                        /* cope tasi: sadece yol degisir */
        mkdir(trash_path);
        unique_in(trash_path, ents[i].name, name);
        path_in(dst, trash_path, name);
        int r = rename(p, dst);
        if (r == -18) {                             /* EXDEV: baska disk -> kopyala, sonra sil */
            r = clone(p, dst);
            if (r == 0 && rm_rec(p) < 0) r = -E_PERM;
        }
        if (r == 0) {
            char b[128];
            snprintf(b, sizeof b, "\"%s\" Çöp Kutusu'na taşındı.", ents[i].name);
            notify("Çöpe atıldı", b, ICON_TRASH);
        } else {
            load();
            snprintf(status, sizeof status, "Çöpe atılamadı: %s", strerror(r));
            return;
        }
    }
    load();
}

static void empty_trash(void) {
    struct lum_dirent e;
    char p[LUM_PATH_MAX];
    while (readdir(trash_path, 0, &e) > 0) {
        path_in(p, trash_path, e.name);
        if (rm_rec(p) < 0) break;
    }
    load();
}

static void start_rename(int i) {
    sel = i;
    renaming = true;
    snprintf(field.text, sizeof field.text, "%s", ents[i].name);
    field.len = (int)strlen(field.text);
}

static void finish_rename(void) {
    renaming = false;
    if (sel < 0 || !field.len || !strcmp(field.text, ents[sel].name)) return;
    char a[LUM_PATH_MAX], b[LUM_PATH_MAX], name[64];
    snprintf(name, sizeof name, "%s", field.text);
    path_join(a, ents[sel].name);
    path_join(b, name);
    int r = rename(a, b);
    load();
    if (r < 0) snprintf(status, sizeof status, "Yeniden adlandırılamadı: %s", strerror(r));
    else select_entry(find(name));
}

static void draw(void) {
    canvas_t *c = &win->c;
    int W = win->w, H = win->h;
    gfx_fill(c, 0, 0, W, H, UI_WHITE);
    gfx_fill(c, 0, 0, SIDE_W, H, UI_SIDEBAR);
    gfx_fill(c, SIDE_W - 1, 0, 1, H, UI_LINE);
    gfx_text_bold(c, 14, TOOL_H + 8, "Favoriler", UI_DIM);
    for (int i = 0; i < FAV_N; i++) {
        rect_t r = fav_rect(i);
        if (!strcmp(cwd, favs[i].path)) gfx_round(c, r.x, r.y, r.w, r.h, 6, UI_HOVER);
        if (!strcmp(favs[i].path, trash_path)) gfx_icon(c, r.x + 4, r.y + 1, 22, ICON_TRASH);
        else gfx_icon_folder(c, r.x + 6, r.y + 3, 18);
        gfx_text(c, r.x + 30, r.y + 4, favs[i].label, UI_TEXT);
    }
    gfx_fill(c, SIDE_W, 0, W - SIDE_W, TOOL_H, UI_PANEL);
    gfx_fill(c, SIDE_W, TOOL_H - 1, W - SIDE_W, 1, UI_LINE);
    ui_button(c, btn_back(), "<", false);
    ui_text_clip(c, SIDE_W + 50, 14, W - SIDE_W - 360, cwd, UI_TEXT);
    ui_button(c, btn_new(), in_trash() ? "Çöpü Boşalt" : "Yeni Klasör", false);
    ui_button(c, btn_dup(), "Çoğalt", sel >= 0);
    ui_button(c, btn_del(), in_trash() ? "Kalıcı Sil" : "Çöpe At", false);

    rect_t area = rect_make(SIDE_W, TOOL_H, W - SIDE_W, H - TOOL_H - STATUS_H);
    rect_t old = c->clip;
    gfx_clip(c, area);
    if (!nents) ui_text_center(c, area, in_trash() ? "Çöp Kutusu boş" : "Bu klasör boş", UI_DIM);
    for (int i = 0; i < nents; i++) {
        rect_t r = cell_rect(i);
        if (r.y + r.h < area.y || r.y > area.y + area.h) continue;
        if (i == sel) gfx_round(c, r.x, r.y, r.w, r.h, 8, UI_SELECT);
        if (ents[i].type == FT_DIR) gfx_icon_folder(c, r.x + (r.w - 48) / 2, r.y + 4, 48);
        else gfx_icon_file(c, r.x + (r.w - 48) / 2, r.y + 4, 48);
        if (renaming && i == sel) {
            gfx_fill(c, r.x - 2, r.y + 57, r.w + 4, 20, UI_ACCENT);
            gfx_fill(c, r.x - 1, r.y + 58, r.w + 2, 18, UI_WHITE);
            rect_t o2 = c->clip;
            gfx_clip(c, rect_intersect(o2, rect_make(r.x, r.y + 58, r.w, 18)));
            int tw = gfx_text_width(field.text);
            int tx = tw > r.w - 6 ? r.x + r.w - 6 - tw : r.x + 2;
            gfx_text(c, tx, r.y + 59, field.text, UI_TEXT);
            gfx_fill(c, tx + tw, r.y + 59, 1, 16, UI_ACCENT);
            c->clip = o2;
            continue;
        }
        char label[64];
        snprintf(label, sizeof label, "%s", ents[i].name);
        if (utf8_len(label) > 11) {
            const char *p = label;
            for (int k = 0; k < 10; k++) utf8_next(&p);
            snprintf(label + (p - label), sizeof label - (size_t)(p - label), "..");
        }
        gfx_text(c, r.x + (r.w - gfx_text_width(label)) / 2, r.y + 60, label, UI_TEXT);
    }
    c->clip = old;
    gfx_fill(c, SIDE_W, H - STATUS_H, W - SIDE_W, STATUS_H, UI_PANEL);
    gfx_fill(c, SIDE_W, H - STATUS_H, W - SIDE_W, 1, UI_LINE);
    ui_text_clip(c, SIDE_W + 12, H - STATUS_H + 5, W - SIDE_W - 24, status, UI_DIM);
    ui_menu_draw(&ctx, c);
    ui_flush(win);
}

static int item_at(int x, int y) {
    if (x <= SIDE_W || y <= TOOL_H || y >= win->h - STATUS_H) return -2;
    for (int i = 0; i < nents; i++) if (ui_hit(cell_rect(i), x, y)) return i;
    return -1;
}

static void context_action(int choice) {
    int t = ctx_target;
    if (t < 0) {                                    /* bos alan menusu */
        if (choice == 0) { char n[64], p[LUM_PATH_MAX]; unique_in(cwd, "yeni klasör", n); path_join(p, n); mkdir(p); load(); select_entry(find(n)); }
        else if (choice == 1) { show_hidden = !show_hidden; load(); }
        else if (choice == 2) load();
        return;
    }
    switch (choice) {
    case 0: open_entry(t); break;
    case 1: duplicate(t); break;
    case 2: start_rename(t); break;
    case 3: delete_entry(t); break;
    }
}

static void right_click(int x, int y) {
    int i = item_at(x, y);
    if (i == -2) return;
    ctx_target = i;
    if (i >= 0) {
        select_entry(i);
        ctx.items[0] = "Aç";
#ifdef LUM_LINUX
        ctx.items[1] = "Çoğalt";
#else
        ctx.items[1] = "Çoğalt (anında kopya)";
#endif
        ctx.items[2] = "Yeniden Adlandır";
        ctx.items[3] = in_trash() ? "Kalıcı Olarak Sil" : "Çöp Kutusuna Taşı";
        ctx.n = 4;
    } else {
        select_entry(-1);
        ctx.items[0] = "Yeni Klasör";
        ctx.items[1] = show_hidden ? "Gizli Dosyaları Gizle" : "Gizli Dosyaları Göster";
        ctx.items[2] = "Yenile";
        ctx.n = 3;
    }
    ui_menu_open(&ctx, win, x, y);
}

static void click(int x, int y) {
    if (ctx.open) {
        int k = ui_menu_hit(&ctx, x, y);
        ctx.open = false;
        if (k >= 0) context_action(k);
        return;
    }
    if (renaming) finish_rename();
    if (ui_hit(btn_back(), x, y)) {
        char p[LUM_PATH_MAX];
        snprintf(p, sizeof p, "%s", cwd);
        char *s = strrchr(p, '/');
        if (s == p) p[1] = 0; else if (s) *s = 0;
        go(p);
        return;
    }
    if (ui_hit(btn_new(), x, y)) {
        if (in_trash()) { empty_trash(); return; }
        char name[64], p[LUM_PATH_MAX];
        unique_in(cwd, "yeni klasör", name);
        path_join(p, name);
        int r = mkdir(p);
        load();
        if (r < 0) snprintf(status, sizeof status, "Klasör oluşturulamadı: %s", strerror(r));
        else select_entry(find(name));
        return;
    }
    if (ui_hit(btn_dup(), x, y) && sel >= 0) { duplicate(sel); return; }
    if (ui_hit(btn_del(), x, y) && sel >= 0) { delete_entry(sel); return; }
    for (int i = 0; i < FAV_N; i++)
        if (ui_hit(fav_rect(i), x, y)) { go(favs[i].path); return; }
    int i = item_at(x, y);
    if (i == -2) return;
    bool dbl = ui_double_click(x, y);
    if (i >= 0 && dbl && sel == i) open_entry(i);
    else select_entry(i);
}

int main(int argc, char **argv) {
    snprintf(home_path, sizeof home_path, "%s", home_dir());
    snprintf(docs_path, sizeof docs_path, "%s/Belgeler", home_path);
    snprintf(pics_path, sizeof pics_path, "%s/Resimler", home_path);
    snprintf(vids_path, sizeof vids_path, "%s/Videolar", home_path);
    snprintf(trash_path, sizeof trash_path, "%s/.cop", home_path);
    win = ui_open_ex("Dosyalar", 680, 440, WIN_RESIZABLE);
    if (!win) return 1;
    const char *start = argc > 1 ? argv[1] : home_path;
    if (!strcmp(start, "/cop")) start = trash_path;
    go(start);
    for (;;) {
        draw();
        struct gui_event e;
        if (ui_event(win, &e, 2000) <= 0) { if (sel < 0 && !ctx.open) load(); continue; }
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_RESIZE) { if (scroll > max_scroll()) scroll = max_scroll(); continue; }
        if (e.type == EV_MOUSE_DOWN) {
            if (e.buttons & 2) right_click(e.x, e.y);
            else click(e.x, e.y);
        }
        if (e.type == EV_MOUSE_MOVE && ctx.open) ctx.hover = ui_menu_hit(&ctx, e.x, e.y);
        if (e.type == EV_SCROLL) {
            scroll += e.y;
            if (scroll > max_scroll()) scroll = max_scroll();
            if (scroll < 0) scroll = 0;
        }
        if (e.type == EV_KEY) {
            if (renaming) {
                if (e.key == KEY_ENTER) finish_rename();
                else if (e.key == KEY_ESC) renaming = false;
                else ui_field_key(&field, &e);
                continue;
            }
            if (ctx.open) { if (e.key == KEY_ESC) ctx.open = false; continue; }
            if (e.key == KEY_DOWN && scroll < max_scroll()) scroll++;
            if (e.key == KEY_UP && scroll > 0) scroll--;
            if (e.key == KEY_ENTER && sel >= 0) start_rename(sel);
            if (e.key == KEY_DELETE && sel >= 0) delete_entry(sel);
            if (e.key == KEY_BACKSPACE) click(btn_back().x + 1, btn_back().y + 1);
        }
    }
    ui_close(win);
    return 0;
}
