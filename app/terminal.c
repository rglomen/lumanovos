/* Terminal - /bin/sh'i iki pipe uzerinden calistirir, ciktisini pencerede gosterir.
 * Boyutlandirilabilir, 400 satirlik gecmis, ANSI 16 renk, ok tuslari/Tab ve Ctrl+V pano destegi. */
#include "ui.h"

#define MAXC 160
#define SB   400
#define PAD  8
#define BG   RGB(22, 22, 26)
#define FG   RGB(232, 232, 238)

static uint32_t lines[SB][MAXC];
static uint32_t cols_fg[SB][MAXC];
static int first, last, crow, ccol, scroll;      /* crow: imlecin bulundugu satir (mutlak) */
static uint32_t cur_fg = FG;
static window_t *win;
static int in_w, out_r, sh_pid;
static bool pty;                                  /* Linux: gercek uc birim (bash, apt, nano) */
static int pty_cols, pty_rows;

static const uint32_t ansi_pal[16] = {
    RGB(40, 42, 54),    RGB(255, 85, 85),   RGB(80, 250, 123),  RGB(241, 250, 140),
    RGB(98, 160, 255),  RGB(255, 121, 198), RGB(139, 233, 253), RGB(232, 232, 238),
    RGB(110, 114, 135), RGB(255, 110, 110), RGB(105, 255, 148), RGB(255, 255, 165),
    RGB(130, 185, 255), RGB(255, 146, 218), RGB(164, 255, 255), RGB(255, 255, 255),
};

static int cols(void) { int c = (win->w - 2 * PAD) / FONT_W; return c > MAXC ? MAXC : (c < 1 ? 1 : c); }
static int rows(void) { int r = (win->h - 2 * PAD) / FONT_H; return r < 1 ? 1 : r; }
static uint32_t *line(int n) { return lines[n % SB]; }
static uint32_t *lcol(int n) { return cols_fg[n % SB]; }

static void clear_line(int n) {
    for (int c = 0; c < MAXC; c++) { line(n)[c] = ' '; lcol(n)[c] = FG; }
}

static void append_line(void) {
    last++;
    clear_line(last);
    if (last - first >= SB) first = last - SB + 1;
}

static void newline(void) {
    ccol = 0;
    if (crow < last) crow++;
    else { append_line(); crow = last; }
}

static void clear_screen_all(void) {
    last++;
    first = last;
    crow = last;
    ccol = 0;
    clear_line(last);
}

/* ekran izgarasi: son rows() satir; tam ekran programlar (top, vi) icin */
static int screen_top(void) {
    while (last - first + 1 < rows()) append_line();
    return last - rows() + 1;
}

static void put_cp(uint32_t cp) {
    switch (cp) {
    case '\n': newline(); return;
    case '\r': ccol = 0; return;
    case '\t': do put_cp(' '); while (ccol % 8); return;
    case '\b':                                     /* uc birimde yalnizca imleci geri al */
        if (ccol > 0) { ccol--; if (!pty) line(crow)[ccol] = ' '; }
        return;
    case 7: return;                                /* zil */
    }
    if (cp < 32) return;
    if (ccol >= cols()) newline();
    line(crow)[ccol] = cp;
    lcol(crow)[ccol] = cur_fg;
    ccol++;
}

/* ESC[...X imlec/silme komutlari */
static void csi(const char *esc, char cmd) {
    int a[4] = {0, 0, 0, 0}, na = 0;
    const char *p = esc + 1;
    if (*p == '?') return;                           /* ozel kipler (imleci gizle vb.) */
    while (na < 4) {
        while (*p >= '0' && *p <= '9') a[na] = a[na] * 10 + (*p++ - '0');
        na++;
        if (*p != ';') break;
        p++;
    }
    int n = a[0] ? a[0] : 1;
    switch (cmd) {
    case 'H': case 'f': {                            /* imleci konumla (1 tabanli) */
        int top = screen_top();
        int r = (a[0] ? a[0] : 1) - 1, c = (a[1] ? a[1] : 1) - 1;
        if (r > rows() - 1) r = rows() - 1;
        crow = top + r;
        ccol = c < cols() ? c : cols() - 1;
        break;
    }
    case 'J':
        if (a[0] == 2 || a[0] == 3) { clear_screen_all(); break; }
        if (a[0] == 0) {                             /* imlecten ekran sonuna */
            for (int c = ccol; c < MAXC; c++) { line(crow)[c] = ' '; lcol(crow)[c] = FG; }
            for (int r = crow + 1; r <= last; r++) clear_line(r);
        }
        break;
    case 'K':                                        /* satir sonuna kadar sil */
        if (a[0] == 0) for (int c = ccol; c < MAXC; c++) { line(crow)[c] = ' '; lcol(crow)[c] = FG; }
        else if (a[0] == 1) for (int c = 0; c <= ccol && c < MAXC; c++) { line(crow)[c] = ' '; lcol(crow)[c] = FG; }
        else if (a[0] == 2) clear_line(crow);
        break;
    case 'A': { int top = screen_top(); crow -= n; if (crow < top) crow = top; break; }
    case 'B': crow += n; if (crow > last) crow = last; break;
    case 'C': ccol += n; if (ccol >= cols()) ccol = cols() - 1; break;
    case 'D': ccol -= n; if (ccol < 0) ccol = 0; break;
    case 'G': ccol = n - 1 < cols() ? n - 1 : cols() - 1; break;
    case 'P': {                                      /* karakter sil (satir sola kayar) */
        uint32_t *l = line(crow), *f = lcol(crow);
        for (int c = ccol; c < MAXC; c++) { l[c] = c + n < MAXC ? l[c + n] : ' '; f[c] = c + n < MAXC ? f[c + n] : FG; }
        break;
    }
    case '@': {                                      /* bosluk ekle */
        uint32_t *l = line(crow), *f = lcol(crow);
        for (int c = MAXC - 1; c >= ccol; c--) { l[c] = c - n >= ccol ? l[c - n] : ' '; f[c] = c - n >= ccol ? f[c - n] : FG; }
        break;
    }
    case 'X':                                        /* karakterleri bosalt */
        for (int c = ccol; c < ccol + n && c < MAXC; c++) { line(crow)[c] = ' '; lcol(crow)[c] = FG; }
        break;
    case 'd': { int top = screen_top(); crow = top + (n - 1 < rows() ? n - 1 : rows() - 1); break; }
    }
}

static void apply_sgr(const char *esc) {
    /* "[32m", "[1;34m", "[0m" */
    const char *p = esc + 1;
    bool bold = false;
    while (*p && *p != 'm') {
        int code = 0;
        while (*p >= '0' && *p <= '9') code = code * 10 + (*p++ - '0');
        if (code == 0) { cur_fg = FG; bold = false; }
        else if (code == 1) bold = true;
        else if (code >= 30 && code <= 37) cur_fg = ansi_pal[(code - 30) + (bold ? 8 : 0)];
        else if (code >= 90 && code <= 97) cur_fg = ansi_pal[(code - 90) + 8];
        if (*p == ';') p++;
        else if (*p != 'm') break;
    }
}

/* bayt akisi: UTF-8 + ANSI (ESC[2J, ESC[H, ESC[...m) */
static void feed(const char *buf, long n) {
    static char u8[4], esc[24];
    static int u8n, u8need, escn;
    static bool in_esc;
    for (long i = 0; i < n; i++) {
        unsigned char b = (unsigned char)buf[i];
        if (in_esc) {
            if (escn < 23) esc[escn++] = (char)b;
            if (esc[0] == ']') {                     /* OSC (pencere basligi vb.): BEL ya da ESC \ ile biter */
                if (b == 7 || b == '\\') in_esc = false;
                continue;
            }
            if (escn == 1 && b != '[' && b != '(' && b != ')') { in_esc = false; continue; }   /* ESC =, ESC > ... */
            if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')) {
                esc[escn] = 0;
                if (b == 'm' && esc[0] == '[') apply_sgr(esc);
                else if (esc[0] == '[') csi(esc, (char)b);
                in_esc = false;
            }
            continue;
        }
        if (b == 27) { in_esc = true; escn = 0; continue; }
        if (u8need) {
            u8[u8n++] = (char)b;
            if (u8n == u8need) {
                const char *p = u8;
                put_cp(utf8_next(&p));
                u8need = 0;
            }
            continue;
        }
        if (b < 0x80) { put_cp(b); continue; }
        u8n = 0;
        u8[u8n++] = (char)b;
        u8need = (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
    }
}

static void render(void) {
    canvas_t *c = &win->c;
    gfx_fill(c, 0, 0, win->w, win->h, BG);
    int nr = rows(), nc = cols();
    int bottom = last - scroll, top = bottom - nr + 1;
    if (top < first) top = first;
    for (int r = 0; r < nr; r++) {
        int n = top + r;
        if (n > last) break;
        for (int col = 0; col < nc; col++)
            if (line(n)[col] != ' ') gfx_glyph(c, PAD + col * FONT_W, PAD + r * FONT_H, line(n)[col], lcol(n)[col]);
    }
    if (!scroll) {
        int cx = ccol < nc ? ccol : nc - 1;
        if (crow >= top) gfx_blend(c, PAD + cx * FONT_W, PAD + (crow - top) * FONT_H, FONT_W, FONT_H, RGB(120, 190, 255), 180);
    } else {
        char t[32];
        snprintf(t, sizeof t, _(" %d satır yukarıda "), scroll);
        int tw = gfx_text_width(t);
        gfx_round(c, win->w - tw - 14, 6, tw + 8, 20, 6, RGB(70, 70, 75));
        gfx_text(c, win->w - tw - 10, 8, t, FG);
    }
    ui_flush(win);
}

/* Ctrl+C: kabugun on plandaki cocugunu durdur */
static void interrupt_child(void) {
    struct lum_procinfo p[64];
    int n = ps(p, 64);
    for (int i = 0; i < n; i++) if (p[i].ppid == sh_pid) kill(p[i].pid);
    write(in_w, "\n", 1);
}

static void handle_key_pty(struct gui_event *e) {
    char out[4];
    switch (e->key) {
    case KEY_ENTER:     write(in_w, "\r", 1); break;
    case KEY_BACKSPACE: write(in_w, "\177", 1); break;
    case KEY_TAB:       write(in_w, "\t", 1); break;
    case KEY_ESC:       write(in_w, "\033", 1); break;
    case KEY_UP:        write(in_w, "\033[A", 3); break;
    case KEY_DOWN:      write(in_w, "\033[B", 3); break;
    case KEY_RIGHT:     write(in_w, "\033[C", 3); break;
    case KEY_LEFT:      write(in_w, "\033[D", 3); break;
    case KEY_HOME:      write(in_w, "\033[H", 3); break;
    case KEY_END:       write(in_w, "\033[F", 3); break;
    case KEY_DELETE:    write(in_w, "\033[3~", 4); break;
    case KEY_PGUP:      write(in_w, "\033[5~", 4); break;
    case KEY_PGDN:      write(in_w, "\033[6~", 4); break;
    case KEY_CHAR:
        if ((e->mods & MOD_CTRL) && (e->ch == 'v' || e->ch == 'V') && (e->mods & MOD_SHIFT)) {
            char cb[256];
            int n = clip_get(cb, sizeof cb);
            if (n > 0) write(in_w, cb, (size_t)n);
            break;
        }
        if ((e->mods & MOD_CTRL) && e->ch < 128 && ((e->ch | 0x20) >= 'a' && (e->ch | 0x20) <= 'z')) {
            char c = (char)((e->ch | 0x20) - 'a' + 1);     /* Ctrl+C -> 0x03 (SIGINT), Ctrl+D -> EOF */
            if (c == 22) {                                  /* Ctrl+V: yapistir */
                char cb[256];
                int n = clip_get(cb, sizeof cb);
                if (n > 0) write(in_w, cb, (size_t)n);
                break;
            }
            write(in_w, &c, 1);
            break;
        }
        write(in_w, out, (size_t)utf8_encode(e->ch, out));
        break;
    }
}

static void handle_key(struct gui_event *e) {
    char out[4];
    scroll = 0;
    if (pty) { handle_key_pty(e); return; }
    switch (e->key) {
    case KEY_ENTER:     write(in_w, "\n", 1); break;
    case KEY_BACKSPACE: write(in_w, "\b", 1); break;
    case KEY_TAB:       write(in_w, "\t", 1); break;
    case KEY_UP:        write(in_w, "\033[A", 3); break;
    case KEY_DOWN:      write(in_w, "\033[B", 3); break;
    case KEY_CHAR:
        if ((e->mods & MOD_CTRL) && (e->ch == 'c' || e->ch == 'C')) { interrupt_child(); break; }
        if ((e->mods & MOD_CTRL) && (e->ch == 'l' || e->ch == 'L')) { clear_screen_all(); write(in_w, "\n", 1); break; }
        if ((e->mods & MOD_CTRL) && (e->ch == 'v' || e->ch == 'V')) {
            char cb[256];
            int n = clip_get(cb, sizeof cb);
            if (n > 0) write(in_w, cb, (size_t)n);
            break;
        }
        write(in_w, out, (size_t)utf8_encode(e->ch, out));
        break;
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0] == '/') chdir(argv[1]);     /* "Terminalde Ac": bu klasorde basla */
    win = ui_open_ex(_("Terminal"), 84 * FONT_W + 2 * PAD, 26 * FONT_H + 2 * PAD, WIN_RESIZABLE);
    if (!win) return 1;
    int in[2], out[2];
    if (pipe(in, 0) < 0 || pipe(out, O_NONBLOCK) < 0) return 1;
    int fds[3] = {in[0], out[1], out[1]};
    {   /* pencere boyutu: top, less, vi gibi programlar COLUMNS/LINES'a bakar */
        char kv[32];
        snprintf(kv, sizeof kv, "COLUMNS=%d", cols());
        lx_setenv(kv);
        snprintf(kv, sizeof kv, "LINES=%d", rows());
        lx_setenv(kv);
    }
#ifdef LUM_LINUX
    /* kullanicinin kabugu (bash) sahte uc birimde, oturum acma kabugu olarak */
    struct user u;
    char shell[64] = "/bin/bash";
    if (user_by_uid(getuid(), &u) == 0 && u.shell[0] == '/') snprintf(shell, sizeof shell, "%s", u.shell);
    char argv0[40];
    const char *base = strrchr(shell, '/');
    snprintf(argv0, sizeof argv0, "-%s", base ? base + 1 : shell);
    char *login_argv[] = {argv0, 0};
    pty_cols = cols();
    pty_rows = rows();
    int m = -1;
    sh_pid = lx_pty_spawn(shell, login_argv, pty_cols, pty_rows, &m);
    if (sh_pid > 0) {
        pty = true;
        in_w = out_r = m;
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
    } else
#endif
    {
        char *sh_argv[] = {"sh", 0};
        sh_pid = spawn_io(LUM_BIN "sh", sh_argv, SPAWN_DETACH, fds);
        close(in[0]);
        close(out[1]);
        in_w = in[1];
        out_r = out[0];
    }
    clear_line(0);
    if (sh_pid < 0) feed(_("Kabuk baslatilamadi.\n"), 21);
    render();

    for (;;) {
        char buf[512];
        bool dirty = false;
        long n;
        while ((n = read(out_r, buf, sizeof buf)) > 0) { feed(buf, n); dirty = true; scroll = 0; }
        if (n == 0 || (pty && n < 0 && n != -11 /* EAGAIN */)) break;     /* kabuk kapandi (PTY: EIO) */
#ifdef LUM_LINUX
        if (pty && (cols() != pty_cols || rows() != pty_rows)) {
            pty_cols = cols();
            pty_rows = rows();
            lx_pty_resize(in_w, pty_cols, pty_rows);
        }
#endif
        struct gui_event ev;
        int got = ui_event(win, &ev, dirty ? 0 : 20);
        while (got > 0) {
            if (ev.type == EV_CLOSE) { kill(sh_pid); goto done; }
            if (ev.type == EV_KEY) handle_key(&ev);
            if (ev.type == EV_SCROLL) {
                int max = last - first + 1 - rows();
                scroll -= ev.y * 3;
                if (scroll > max) scroll = max;
                if (scroll < 0) scroll = 0;
            }
            dirty = true;
            got = ui_event(win, &ev, 0);
        }
        if (dirty) render();
    }
done:
    ui_close(win);
    return 0;
}
