/* Not Defteri - UTF-8 metin duzenleyici. Ctrl+S kaydeder. */
#include "ui.h"

#define WW (win->w)
#define WH (win->h)
#define TOOL_H 40
#define STATUS_H 24
#define PADX 10
#define CAP (256 * 1024)

static window_t *win;
static char *text;
static int len, cur, top_line;
static char path[LUM_PATH_MAX];
static bool modified;
static char msg[64];

static rect_t btn_save(void)  { return rect_make(10, 6, 80, 28); }
static rect_t btn_copy(void)  { return rect_make(96, 6, 80, 28); }
static rect_t btn_paste(void) { return rect_make(182, 6, 84, 28); }
static int vis_lines(void) { return (WH - TOOL_H - STATUS_H - 8) / FONT_H; }

static void set_title(void) {
    const char *b = strrchr(path, '/');
    char t[64];
    snprintf(t, sizeof t, _("%s%s — Not Defteri"), modified ? "• " : "", b ? b + 1 : path);
    ui_title(win, t);
}

static void load(void) {
    len = 0;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        long n;
        while (len < CAP - 1 && (n = read(fd, text + len, (size_t)(CAP - 1 - len))) > 0) len += (int)n;
        close(fd);
        snprintf(msg, sizeof msg, _("Açıldı"));
    } else {
        snprintf(msg, sizeof msg, _("Yeni dosya"));
    }
    cur = 0;
    modified = false;
}

static void save(void) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { snprintf(msg, sizeof msg, _("Kaydedilemedi: %s"), strerror(fd)); return; }
    long w = write(fd, text, (size_t)len);
    close(fd);
    modified = false;
    snprintf(msg, sizeof msg, w == len ? _("Kaydedildi (%d bayt)") : _("Kayit hatasi"), len);
    set_title();
}

static int line_start(int pos) { while (pos > 0 && text[pos - 1] != '\n') pos--; return pos; }
static int line_end(int pos) { while (pos < len && text[pos] != '\n') pos++; return pos; }
static int prev_char(int pos) { do pos--; while (pos > 0 && (text[pos] & 0xC0) == 0x80); return pos < 0 ? 0 : pos; }
static int next_char(int pos) { do pos++; while (pos < len && (text[pos] & 0xC0) == 0x80); return pos > len ? len : pos; }

static int col_of(int pos) {
    int n = 0;
    for (int p = line_start(pos); p < pos; p = next_char(p)) n++;
    return n;
}

static int total_lines(void) {
    int n = 1;
    for (int i = 0; i < len; i++) if (text[i] == '\n') n++;
    return n;
}

static bool follow_cursor = true;

static int line_of(int pos) {
    int n = 0;
    for (int i = 0; i < pos; i++) if (text[i] == '\n') n++;
    return n;
}

static int pos_at(int ls, int col) {
    int p = ls, end = line_end(ls);
    while (col-- > 0 && p < end) p = next_char(p);
    return p;
}

static void insert(const char *s, int n) {
    if (len + n >= CAP) return;
    memmove(text + cur + n, text + cur, (size_t)(len - cur));
    memcpy(text + cur, s, (size_t)n);
    len += n;
    cur += n;
    if (!modified) { modified = true; set_title(); }
}

static void erase(int from, int to) {
    if (from >= to) return;
    memmove(text + from, text + to, (size_t)(len - to));
    len -= to - from;
    cur = from;
    if (!modified) { modified = true; set_title(); }
}

static void draw(void) {
    canvas_t *c = &win->c;
    int cl = line_of(cur);
    if (follow_cursor) {
        if (cl < top_line) top_line = cl;
        if (cl >= top_line + vis_lines()) top_line = cl - vis_lines() + 1;
    }

    gfx_fill(c, 0, 0, WW, WH, UI_WHITE);
    gfx_fill(c, 0, 0, WW, TOOL_H, UI_PANEL);
    gfx_fill(c, 0, TOOL_H - 1, WW, 1, UI_LINE);
    ui_button(c, btn_save(), _("Kaydet"), true);
    ui_button(c, btn_copy(), _("Kopyala"), false);
    ui_button(c, btn_paste(), _("Yapıştır"), false);
    ui_text_clip(c, 278, 12, WW - 290, path, UI_DIM);

    int line = 0, y = TOOL_H + 6;
    rect_t area = rect_make(0, TOOL_H, WW, WH - TOOL_H - STATUS_H);
    rect_t old = c->clip;
    gfx_clip(c, area);
    int p = 0;
    while (p <= len && y < TOOL_H + 6 + vis_lines() * FONT_H) {
        int e = line_end(p);
        if (line >= top_line) {
            int x = PADX;
            const char *s = text + p;
            while (s < text + e) {
                if (s == text + cur) gfx_fill(c, x, y, 2, FONT_H, UI_ACCENT);
                gfx_glyph(c, x, y, utf8_next(&s), UI_TEXT);
                x += FONT_W;
            }
            if (cur == e) gfx_fill(c, x, y, 2, FONT_H, UI_ACCENT);
            y += FONT_H;
        }
        line++;
        if (e >= len) break;
        p = e + 1;
    }
    c->clip = old;

    gfx_fill(c, 0, WH - STATUS_H, WW, STATUS_H, UI_PANEL);
    gfx_fill(c, 0, WH - STATUS_H, WW, 1, UI_LINE);
    char st[96];
    snprintf(st, sizeof st, _("Satır %d, Sütun %d   •   %d bayt   •   %s"), cl + 1, col_of(cur) + 1, len, msg);
    gfx_text(c, 10, WH - STATUS_H + 4, st, UI_DIM);
    ui_flush(win);
}

static void copy_cur_line(bool cut) {
    int ls = line_start(cur), le = line_end(cur);
    int n = le - ls;
    if (n > 0) {
        clip_set(text + ls, n);
        snprintf(msg, sizeof msg, cut ? _("Satır kesildi (%d bayt)") : _("Satır panoya kopyalandı (%d bayt)"), n);
        if (cut) erase(ls, le < len && text[le] == '\n' ? le + 1 : le);
    }
}

static void paste_clip(void) {
    char cb[512];
    int n = clip_get(cb, sizeof cb);
    if (n > 0) { insert(cb, n); snprintf(msg, sizeof msg, _("Yapıştırıldı (%d bayt)"), n); }
}

static void key(struct gui_event *e) {
    msg[0] = 0;
    switch (e->key) {
    case KEY_CHAR:
        if ((e->mods & MOD_CTRL) && (e->ch == 's' || e->ch == 'S')) { save(); return; }
        if ((e->mods & MOD_CTRL) && (e->ch == 'c' || e->ch == 'C')) { copy_cur_line(false); return; }
        if ((e->mods & MOD_CTRL) && (e->ch == 'x' || e->ch == 'X')) { copy_cur_line(true); return; }
        if ((e->mods & MOD_CTRL) && (e->ch == 'v' || e->ch == 'V')) { paste_clip(); return; }
        if (e->mods & MOD_CTRL) return;
        { char b[4]; insert(b, utf8_encode(e->ch, b)); }
        break;
    case KEY_ENTER:     insert("\n", 1); break;
    case KEY_TAB:       insert("    ", 4); break;
    case KEY_BACKSPACE: if (cur > 0) erase(prev_char(cur), cur); break;
    case KEY_DELETE:    if (cur < len) erase(cur, next_char(cur)); break;
    case KEY_LEFT:      if (cur > 0) cur = prev_char(cur); break;
    case KEY_RIGHT:     if (cur < len) cur = next_char(cur); break;
    case KEY_HOME:      cur = (e->mods & MOD_CTRL) ? 0 : line_start(cur); break;
    case KEY_END:       cur = (e->mods & MOD_CTRL) ? len : line_end(cur); break;
    case KEY_UP: {
        int ls = line_start(cur);
        if (ls > 0) cur = pos_at(line_start(ls - 1), col_of(cur));
        break;
    }
    case KEY_DOWN: {
        int le = line_end(cur);
        if (le < len) cur = pos_at(le + 1, col_of(cur));
        break;
    }
    }
}

static void click(int x, int y) {
    if (ui_hit(btn_save(), x, y)) { save(); return; }
    if (ui_hit(btn_copy(), x, y)) { copy_cur_line(false); return; }
    if (ui_hit(btn_paste(), x, y)) { paste_clip(); return; }
    if (y < TOOL_H || y >= WH - STATUS_H) return;
    int target = top_line + (y - TOOL_H - 6) / FONT_H, line = 0, p = 0;
    while (line < target) {
        int e = line_end(p);
        if (e >= len) break;
        p = e + 1;
        line++;
    }
    cur = pos_at(p, (x - PADX + FONT_W / 2) / FONT_W);
}

int main(int argc, char **argv) {
    text = malloc(CAP);
    if (!text) return 1;
    if (argc > 1) snprintf(path, sizeof path, "%s", argv[1]);
    else snprintf(path, sizeof path, "%s/notlar.txt", home_dir());
    win = ui_open_ex(_("Not Defteri"), 640, 440, WIN_RESIZABLE);
    if (!win) return 1;
    load();
    set_title();
    for (;;) {
        draw();
        struct gui_event e;
        if (ui_event(win, &e, -1) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_KEY) { follow_cursor = true; key(&e); }
        if (e.type == EV_MOUSE_DOWN) { follow_cursor = true; click(e.x, e.y); }
        if (e.type == EV_SCROLL) {
            follow_cursor = false;
            top_line += e.y * 3;
            int max = total_lines() - vis_lines();
            if (top_line > max) top_line = max;
            if (top_line < 0) top_line = 0;
        }
    }
    ui_close(win);
    return 0;
}
