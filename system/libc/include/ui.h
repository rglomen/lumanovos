/* LumanovOS uygulama arayuz kutuphanesi (pencere + basit bilesenler) */
#pragma once
#include "lum.h"
#include "gfx.h"

typedef struct {
    int      id;
    int      w, h;
    canvas_t c;                 /* cizim: ozel arka tampon (titreme yok) */
    uint32_t *front;            /* sunucuyla paylasilan tampon; ui_flush kopyalar */
} window_t;

/* Renk paleti (macOS benzeri). Acik/koyu tema ve vurgu rengi Ayarlar'dan
 * gelir; tema degisince ui_event EV_THEME'i yakalar, paleti yeniler ve
 * uygulamaya ayni boyutta EV_RESIZE olarak iletir (yeniden cizim). */
enum { P_BG, P_PANEL, P_SURFACE, P_TEXT, P_DIM, P_LINE, P_ACCENT, P_SELECT, P_SIDEBAR, P_HOVER, P_BTN_TOP, P_BTN_BOT, P_BTN_EDGE, P_N };
extern uint32_t ui_pal[P_N];
extern bool ui_dark;
#define UI_BG        ui_pal[P_BG]
#define UI_PANEL     ui_pal[P_PANEL]
#define UI_WHITE     ui_pal[P_SURFACE]      /* icerik zemini (koyu temada koyu) */
#define UI_TEXT      ui_pal[P_TEXT]
#define UI_DIM       ui_pal[P_DIM]
#define UI_LINE      ui_pal[P_LINE]
#define UI_ACCENT    ui_pal[P_ACCENT]
#define UI_SELECT    ui_pal[P_SELECT]
#define UI_SIDEBAR   ui_pal[P_SIDEBAR]
#define UI_HOVER     ui_pal[P_HOVER]
#define UI_ONACCENT  RGB(255, 255, 255)     /* vurgu rengi uzerindeki yazi */
#define UI_RED       RGB(255, 69, 58)
#define UI_GREEN     RGB(52, 199, 89)
#define UI_ORANGE    RGB(255, 149, 0)

bool      ui_init(void);                                 /* masaustu yoksa false */
window_t *ui_open(const char *title, int w, int h);                 /* sabit boyut */
window_t *ui_open_ex(const char *title, int w, int h, uint32_t flags); /* WIN_RESIZABLE ... */
void      ui_flush(window_t *w);
void      ui_flush_rect(window_t *w, int x, int y, int rw, int rh);
window_t *ui_open_popup(const char *title, int x, int y, int w, int h, uint32_t flags); /* WIN_ALPHA */
void      ui_move(window_t *w, int x, int y, int ww, int hh);    /* yalniz acilir pencereler; boyut degisirse EV_RESIZE gelir */
extern bool ui_focus_events;   /* true: EV_FOCUS olaylarini da al */
int       ui_event(window_t *w, struct gui_event *ev, long timeout_ms);   /* EV_RESIZE: w/h/c guncellenir */
void      ui_close(window_t *w);
void      ui_title(window_t *w, const char *title);

/* Bilesenler */
void ui_button(canvas_t *c, rect_t r, const char *label, bool primary);
void ui_text_center(canvas_t *c, rect_t r, const char *s, uint32_t col);
void ui_text_clip(canvas_t *c, int x, int y, int max_w, const char *s, uint32_t col);
void ui_bar(canvas_t *c, rect_t r, int percent, uint32_t col);
bool ui_hit(rect_t r, int x, int y);
bool ui_double_click(int x, int y);                     /* son tikla ile 450 ms icinde */

/* Acilir menu (uygulama penceresi icinde, sag tik icin) */
typedef struct { const char *items[12]; int n, x, y, w, hover; bool open; } ui_menu_t;
void ui_menu_open(ui_menu_t *m, window_t *win, int x, int y);
void ui_menu_draw(ui_menu_t *m, canvas_t *c);
int  ui_menu_hit(ui_menu_t *m, int x, int y);           /* oge indeksi ya da -1 */
bool ui_menu_inside(ui_menu_t *m, int x, int y);

void ui_theme_load(void);                               /* paleti sistem ayarlarindan yukle */

/* Ayar bilesenleri */
void ui_switch(canvas_t *c, int x, int y, bool on);              /* 42x24 acma/kapama */
rect_t ui_switch_rect(int x, int y);
void ui_slider(canvas_t *c, rect_t r, int value, int min, int max);
int  ui_slider_value(rect_t r, int x, int min, int max);
void ui_segment(canvas_t *c, rect_t r, const char **items, int n, int sel);
int  ui_segment_hit(rect_t r, int n, int x, int y);              /* -1 = disarida */
void ui_card(canvas_t *c, rect_t r);                             /* yuvarlak koseli grup */

/* Tek satirlik metin girisi */
typedef struct { char text[160]; int len; } ui_field_t;
bool ui_field_key(ui_field_t *f, struct gui_event *e);    /* true = degisti */
