/* Hesap Makinesi - sabit noktali (6 ondalik) aritmetik; FPU kullanmaz */
#include "ui.h"

#define SCALE 1000000LL
#define BW 52
#define BH 40
#define GAP 6
#define TOP 96

static int64_t acc, cur;
static char op;                 /* + - * / veya 0 */
static bool entering, error, dot;
static int64_t frac_div;        /* girilen ondaligin basamak degeri */

static const char *labels[5][4] = {
    {"C", "±", "%", "÷"}, {"7", "8", "9", "×"}, {"4", "5", "6", "−"},
    {"1", "2", "3", "+"}, {"0", "", ",", "="},
};

static rect_t button_rect(int r, int c) {
    int w = (r == 4 && c == 0) ? BW * 2 + GAP : BW;
    return rect_make(GAP + c * (BW + GAP), TOP + GAP + r * (BH + GAP), w, BH);
}

static int64_t mul(int64_t a, int64_t b) { return (a / SCALE) * b + (a % SCALE) * b / SCALE; }

static bool divide(int64_t a, int64_t b, int64_t *out) {
    if (b == 0) return false;
    *out = (a / b) * SCALE + (a % b) * SCALE / b;
    return true;
}

static void apply(void) {
    switch (op) {
    case '+': acc += cur; break;
    case '-': acc -= cur; break;
    case '*': acc = mul(acc, cur); break;
    case '/': if (!divide(acc, cur, &acc)) error = true; break;
    default:  acc = cur; break;
    }
}

static void format(int64_t v, char *out, size_t n) {
    bool neg = v < 0;
    uint64_t u = neg ? (uint64_t)-v : (uint64_t)v;
    uint64_t ip = u / SCALE, fp = u % SCALE;
    char frac[8];
    int fl = 0;
    if (fp) {
        snprintf(frac, sizeof frac, "%06lu", fp);
        fl = 6;
        while (fl > 0 && frac[fl - 1] == '0') fl--;
        frac[fl] = 0;
    }
    if (fl) snprintf(out, n, "%s%lu,%s", neg ? "-" : "", ip, frac);
    else snprintf(out, n, "%s%lu", neg ? "-" : "", ip);
}

static void press(const char *l) {
    if (error && strcmp(l, "C")) return;
    if (l[0] >= '0' && l[0] <= '9') {
        int d = l[0] - '0';
        if (!entering) { cur = 0; entering = true; dot = false; frac_div = SCALE; }
        if (dot) { if (frac_div > 1) { frac_div /= 10; cur += (cur < 0 ? -d : d) * frac_div; } }
        else if (cur / SCALE < 100000000000LL) cur = cur * 10 + (int64_t)d * SCALE;
        return;
    }
    if (!strcmp(l, ",")) {
        if (!entering) { cur = 0; entering = true; frac_div = SCALE; }
        dot = true;
        return;
    }
    if (!strcmp(l, "C")) { acc = cur = 0; op = 0; entering = error = dot = false; return; }
    if (!strcmp(l, "±")) { cur = -cur; return; }
    if (!strcmp(l, "%")) { cur /= 100; return; }
    char o = !strcmp(l, "+") ? '+' : !strcmp(l, "−") ? '-' : !strcmp(l, "×") ? '*' : !strcmp(l, "÷") ? '/' : '=';
    if (entering || !op) apply();
    entering = false;
    cur = acc;
    op = o == '=' ? 0 : o;
}

static void draw(window_t *w) {
    canvas_t *c = &w->c;
    gfx_fill(c, 0, 0, w->w, w->h, RGB(28, 28, 30));
    char txt[32];
    if (error) snprintf(txt, sizeof txt, _("Hata"));
    else format(entering ? cur : (op ? acc : cur), txt, sizeof txt);
    int sc = utf8_len(txt) <= 9 ? 3 : 2;
    int tw = gfx_text_width_scaled(txt, sc);
    gfx_text_scaled(c, w->w - GAP - 8 - tw, TOP - FONT_H * sc - 10, txt, RGB(255, 255, 255), sc);
    for (int r = 0; r < 5; r++)
        for (int k = 0; k < 4; k++) {
            if (!labels[r][k][0]) continue;
            rect_t b = button_rect(r, k);
            uint32_t bg = r == 0 && k < 3 ? RGB(165, 165, 165) : k == 3 ? RGB(255, 159, 10) : RGB(60, 60, 62);
            uint32_t fg = r == 0 && k < 3 ? RGB(0, 0, 0) : RGB(255, 255, 255);
            if (k == 3 && op && !entering && ((op == '+' && r == 3) || (op == '-' && r == 2) ||
                                              (op == '*' && r == 1) || (op == '/' && r == 0))) {
                bg = RGB(255, 255, 255);
                fg = RGB(255, 159, 10);
            }
            gfx_round(c, b.x, b.y, b.w, b.h, BH / 2, bg);
            int lw = gfx_text_width(labels[r][k]);
            gfx_text_bold(c, b.x + (b.w - lw) / 2, b.y + (BH - FONT_H) / 2, labels[r][k], fg);
        }
    ui_flush(w);
}

int main(void) {
    window_t *w = ui_open(_("Hesap Makinesi"), 4 * BW + 5 * GAP, TOP + 5 * BH + 6 * GAP);
    if (!w) return 1;
    for (;;) {
        draw(w);
        struct gui_event e;
        if (ui_event(w, &e, -1) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_MOUSE_DOWN)
            for (int r = 0; r < 5; r++)
                for (int k = 0; k < 4; k++)
                    if (labels[r][k][0] && ui_hit(button_rect(r, k), e.x, e.y)) press(labels[r][k]);
        if (e.type == EV_KEY) {
            uint32_t ch = e.ch;
            char s[2] = {(char)ch, 0};
            if (e.key == KEY_ENTER) press("=");
            else if (e.key == KEY_ESC || e.key == KEY_BACKSPACE) press("C");
            else if (ch >= '0' && ch <= '9') press(s);
            else if (ch == ',' || ch == '.') press(",");
            else if (ch == '+') press("+");
            else if (ch == '-') press("−");
            else if (ch == '*' || ch == 'x') press("×");
            else if (ch == '/') press("÷");
            else if (ch == '=') press("=");
            else if (ch == '%') press("%");
        }
    }
    ui_close(w);
    return 0;
}
