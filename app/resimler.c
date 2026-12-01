/* Resim Goruntuleyici (/bin/resimler)
 *  - Codec kutuphanesiyle PNG, QOI, BMP, TGA, PPM, PGM cozer
 *  - Cift dogrusal (bilinear) yumusak olcekleme, 90 derece dondurme, fareyle kaydirma, alt film seridi */
#include "ui.h"
#include "codec.h"

#define TOOL_H   42
#define STRIP_H  54
#define STATUS_H 24
#define MAX_IMGS 64

static window_t *win;
static uint32_t *img_px;
static struct image_info img_inf;
static uint64_t img_bytes;
static char cur_dir[LUM_PATH_MAX], files[MAX_IMGS][64];
static int nfiles, cur_idx;
static int zoom_pct;                /* 0 = pencereye sigdir */
static int pan_x, pan_y;
static bool dragging;
static int drag_x0, drag_y0;
static char err_msg[96];

/* Alt film seridi kucuk resimleri (48x34) */
#define TW 48
#define TH 34
static uint32_t *thumbs[MAX_IMGS];

static rect_t btn_prev(void) { return rect_make(10, 7, 34, 28); }
static rect_t btn_next(void) { return rect_make(48, 7, 34, 28); }
static rect_t btn_rot(void)  { return rect_make(win->w - 284, 7, 80, 28); }
static rect_t btn_zout(void) { return rect_make(win->w - 196, 7, 34, 28); }
static rect_t btn_fit(void)  { return rect_make(win->w - 158, 7, 110, 28); }
static rect_t btn_zin(void)  { return rect_make(win->w - 44, 7, 34, 28); }

static bool is_img(const char *s) {
    static const char *exts[] = {".png", ".jpg", ".jpeg", ".ico", ".qoi", ".bmp", ".tga", ".ppm", ".pgm"};
    size_t l = strlen(s);
    for (unsigned k = 0; k < sizeof exts / sizeof exts[0]; k++) {
        size_t el = strlen(exts[k]);
        if (l <= el) continue;
        bool ok = true;
        for (size_t i = 0; i < el; i++) {
            char c = s[l - el + i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != exts[k][i]) { ok = false; break; }
        }
        if (ok) return true;
    }
    return false;
}

static void free_thumbs(void) {
    for (int i = 0; i < MAX_IMGS; i++) { free(thumbs[i]); thumbs[i] = 0; }
}

static void ensure_thumb(int i) {
    if (thumbs[i] || i < 0 || i >= nfiles) return;
    char full[LUM_PATH_MAX];
    snprintf(full, sizeof full, "%s/%s", strcmp(cur_dir, "/") ? cur_dir : "", files[i]);
    struct image_info ti;
    uint32_t *src = codec_load_image(full, &ti, 0);
    if (!src) return;
    thumbs[i] = malloc(TW * TH * 4);
    if (thumbs[i]) codec_blit_bilinear(thumbs[i], TW, 0, 0, TW, TH, 0, 0, TW, TH, src, ti.width, ti.height);
    free(src);
}

static void rotate_90(void) {
    if (!img_px || img_inf.width <= 0 || img_inf.height <= 0) return;
    int nw = img_inf.height, nh = img_inf.width;
    uint32_t *np = malloc((size_t)nw * nh * 4);
    if (!np) return;
    for (int y = 0; y < img_inf.height; y++)
        for (int x = 0; x < img_inf.width; x++)
            np[(size_t)x * nw + (nw - 1 - y)] = img_px[(size_t)y * img_inf.width + x];
    free(img_px);
    img_px = np;
    img_inf.width = nw;
    img_inf.height = nh;
    pan_x = pan_y = 0;
}

static void open_current(void) {
    err_msg[0] = '\0';
    free(img_px); img_px = 0;
    pan_x = pan_y = 0;
    if (nfiles <= 0) {
        snprintf(err_msg, sizeof err_msg, _("Bu klasörde desteklenen görsel (.jpg, .png, .ico, .qoi, .bmp, .tga, .ppm) yok."));
        return;
    }
    char full[LUM_PATH_MAX];
    snprintf(full, sizeof full, "%s/%s", strcmp(cur_dir, "/") ? cur_dir : "", files[cur_idx]);
    img_px = codec_load_image(full, &img_inf, &img_bytes);
    if (!img_px) snprintf(err_msg, sizeof err_msg, _("Görsel çözülemedi: %s"), files[cur_idx]);
    char title[64];
    snprintf(title, sizeof title, _("%s — Resimler"), files[cur_idx]);
    ui_title(win, title);
}

static void scan_dir(const char *dir, const char *pick) {
    free_thumbs();
    snprintf(cur_dir, sizeof cur_dir, "%s", dir);
    nfiles = 0; cur_idx = 0;
    struct lum_dirent e;
    for (int i = 0; nfiles < MAX_IMGS && readdir(cur_dir, i, &e) > 0; i++) {
        if (e.type == FT_FILE && is_img(e.name)) {
            if (pick && !strcmp(e.name, pick)) cur_idx = nfiles;
            snprintf(files[nfiles++], sizeof files[0], "%s", e.name);
        }
    }
    open_current();
}

static rect_t thumb_rect(int i) {
    int total_w = nfiles * (TW + 8) - 8;
    int x0 = (win->w - total_w) / 2;
    if (x0 < 10) x0 = 10;
    return rect_make(x0 + i * (TW + 8), win->h - STATUS_H - STRIP_H + 10, TW, TH);
}

static void draw(void) {
    canvas_t *c = &win->c;
    int W = win->w, H = win->h;
    int strip = nfiles > 1 ? STRIP_H : 0;
    gfx_fill(c, 0, 0, W, H, ui_dark ? RGB(20, 20, 24) : RGB(228, 230, 236));
    gfx_fill(c, 0, 0, W, TOOL_H, UI_PANEL);
    gfx_fill(c, 0, TOOL_H - 1, W, 1, UI_LINE);

    ui_button(c, btn_prev(), "<", false);
    ui_button(c, btn_next(), ">", false);
    if (nfiles > 0) {
        char lbl[96];
        snprintf(lbl, sizeof lbl, "%s  (%d / %d)", files[cur_idx], cur_idx + 1, nfiles);
        ui_text_clip(c, 94, 13, W - 390, lbl, UI_TEXT);
    }
    ui_button(c, btn_rot(), _("Döndür"), false);
    ui_button(c, btn_zout(), "-", false);
    char zlbl[24];
    if (zoom_pct == 0) strcpy(zlbl, _("Sığdır"));
    else snprintf(zlbl, sizeof zlbl, "%%%d", zoom_pct);
    ui_button(c, btn_fit(), zlbl, zoom_pct == 0);
    ui_button(c, btn_zin(), "+", false);

    rect_t area = rect_make(0, TOOL_H, W, H - TOOL_H - STATUS_H - strip);
    if (!img_px) {
        ui_text_center(c, area, err_msg[0] ? err_msg : _("Görsel yok"), UI_DIM);
    } else {
        int dw, dh;
        if (zoom_pct == 0) {
            int mw = area.w - 28, mh = area.h - 28;
            if (mw < 16) mw = 16;
            if (mh < 16) mh = 16;
            if (img_inf.width * mh > img_inf.height * mw) { dw = mw; dh = img_inf.height * mw / img_inf.width; }
            else { dh = mh; dw = img_inf.width * mh / img_inf.height; }
        } else {
            dw = img_inf.width * zoom_pct / 100;
            dh = img_inf.height * zoom_pct / 100;
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        int dx = area.x + (area.w - dw) / 2 + pan_x;
        int dy = area.y + (area.h - dh) / 2 + pan_y;
        rect_t old = c->clip;
        gfx_clip(c, area);
        gfx_blend(c, dx + 4, dy + 5, dw, dh, 0, 65);
        codec_blit_bilinear(c->px, c->pitch, area.x, area.y, area.x + area.w, area.y + area.h,
                            dx, dy, dw, dh, img_px, img_inf.width, img_inf.height);
        gfx_frame(c, dx - 1, dy - 1, dw + 2, dh + 2, UI_LINE);
        c->clip = old;
    }

    if (strip) {
        int sy = H - STATUS_H - strip;
        gfx_fill(c, 0, sy, W, strip, UI_PANEL);
        gfx_fill(c, 0, sy, W, 1, UI_LINE);
        for (int i = 0; i < nfiles && i < 16; i++) {
            ensure_thumb(i);
            rect_t tr = thumb_rect(i);
            if (tr.x + tr.w > W - 8) break;
            if (i == cur_idx) gfx_round(c, tr.x - 3, tr.y - 3, tr.w + 6, tr.h + 6, 5, UI_ACCENT);
            else gfx_frame(c, tr.x - 1, tr.y - 1, tr.w + 2, tr.h + 2, UI_LINE);
            if (thumbs[i]) gfx_blit(c, tr.x, tr.y, thumbs[i], TW, TH, TW);
        }
    }

    gfx_fill(c, 0, H - STATUS_H, W, STATUS_H, UI_PANEL);
    gfx_fill(c, 0, H - STATUS_H, W, 1, UI_LINE);
    if (img_px) {
        char sz[16], st[140];
        format_size(img_bytes, sz, sizeof sz);
        snprintf(st, sizeof st, "[%s]  %d × %d piksel (%d kanal)  •  %s  •  R: döndür, sürükle: kaydır",
                 img_inf.format_name ? img_inf.format_name : "IMG", img_inf.width, img_inf.height, img_inf.channels, sz);
        ui_text_clip(c, 12, H - STATUS_H + 4, W - 24, st, UI_DIM);
    }
    ui_flush(win);
}

static void step_zoom(int delta) {
    if (zoom_pct == 0) zoom_pct = 100;
    zoom_pct += delta;
    if (zoom_pct < 25) zoom_pct = 25;
    if (zoom_pct > 400) zoom_pct = 400;
}

int main(int argc, char **argv) {
    win = ui_open_ex(_("Resimler"), 740, 520, WIN_RESIZABLE);
    if (!win) return 1;
    if (argc > 1) {
        struct lum_stat st;
        if (stat(argv[1], &st) == 0 && st.type == FT_DIR) {
            scan_dir(argv[1], 0);
        } else {
            char d[LUM_PATH_MAX];
            snprintf(d, sizeof d, "%s", argv[1]);
            char *s = strrchr(d, '/');
            if (s) {
                const char *nm = s + 1;
                if (s == d) d[1] = '\0'; else *s = '\0';
                scan_dir(d, nm);
            } else {
                char cwd[LUM_PATH_MAX];
                getcwd(cwd, sizeof cwd);
                scan_dir(cwd, argv[1]);
            }
        }
    } else {
        char def[96];
        snprintf(def, sizeof def, "%s/Resimler", home_dir());
        scan_dir(def, 0);
    }

    for (;;) {
        draw();
        struct gui_event e;
        if (ui_event(win, &e, -1) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_MOUSE_DOWN && (e.buttons & 1)) {
            if (ui_hit(btn_prev(), e.x, e.y) && nfiles > 1) { cur_idx = (cur_idx + nfiles - 1) % nfiles; open_current(); }
            else if (ui_hit(btn_next(), e.x, e.y) && nfiles > 1) { cur_idx = (cur_idx + 1) % nfiles; open_current(); }
            else if (ui_hit(btn_rot(), e.x, e.y)) rotate_90();
            else if (ui_hit(btn_zout(), e.x, e.y)) step_zoom(-25);
            else if (ui_hit(btn_zin(), e.x, e.y)) step_zoom(25);
            else if (ui_hit(btn_fit(), e.x, e.y)) { zoom_pct = zoom_pct == 0 ? 100 : 0; pan_x = pan_y = 0; }
            else if (nfiles > 1 && e.y >= win->h - STATUS_H - STRIP_H && e.y < win->h - STATUS_H) {
                for (int i = 0; i < nfiles && i < 16; i++)
                    if (ui_hit(thumb_rect(i), e.x, e.y) && i != cur_idx) { cur_idx = i; open_current(); break; }
            } else if (e.y > TOOL_H && zoom_pct > 0) {
                dragging = true; drag_x0 = e.x - pan_x; drag_y0 = e.y - pan_y;
            }
        } else if (e.type == EV_MOUSE_MOVE && dragging && (e.buttons & 1)) {
            pan_x = e.x - drag_x0; pan_y = e.y - drag_y0;
        } else if (e.type == EV_MOUSE_UP) {
            dragging = false;
        } else if (e.type == EV_SCROLL) {
            step_zoom(e.y < 0 ? 25 : -25);
        } else if (e.type == EV_KEY) {
            if (e.key == KEY_LEFT && nfiles > 1) { cur_idx = (cur_idx + nfiles - 1) % nfiles; open_current(); }
            else if (e.key == KEY_RIGHT && nfiles > 1) { cur_idx = (cur_idx + 1) % nfiles; open_current(); }
            else if (e.key == KEY_ESC) break;
            else if (e.key == KEY_CHAR && (e.ch == 'r' || e.ch == 'R')) rotate_90();
            else if (e.key == KEY_CHAR && (e.ch == '+' || e.ch == '=')) step_zoom(25);
            else if (e.key == KEY_CHAR && e.ch == '-') step_zoom(-25);
            else if (e.key == KEY_CHAR && e.ch == '0') { zoom_pct = 0; pan_x = pan_y = 0; }
        }
    }
    free_thumbs();
    free(img_px);
    ui_close(win);
    return 0;
}
