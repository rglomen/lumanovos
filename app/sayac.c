/* sayac - ornek LumanovOS uygulamasi: pencere, dugme, klavye */
#include "ui.h"

static int sayi;

static void ciz(window_t *w) {
    canvas_t *c = &w->c;
    gfx_fill(c, 0, 0, w->w, w->h, UI_BG);                       /* zemin (tema rengi) */
    char s[32];
    snprintf(s, sizeof s, "%d", sayi);
    ui_text_center(c, rect_make(0, 30, w->w, 40), s, UI_TEXT);
    ui_button(c, rect_make(20, 100, 120, 36), _("Arttir"), true);
    ui_button(c, rect_make(160, 100, 120, 36), _("Sifirla"), false);
    ui_flush(w);                                                 /* ekrana gonder */
}

int main(void) {
    window_t *w = ui_open(_("Sayac"), 300, 160);
    if (!w) return 1;
    for (;;) {
        ciz(w);
        struct gui_event e;
        if (ui_event(w, &e, -1) <= 0) continue;                  /* olay bekle */
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_MOUSE_DOWN) {
            if (ui_hit(rect_make(20, 100, 120, 36), e.x, e.y)) sayi++;
            if (ui_hit(rect_make(160, 100, 120, 36), e.x, e.y)) sayi = 0;
        }
        if (e.type == EV_KEY && e.ch == '+') sayi++;
    }
    ui_close(w);
    return 0;
}
