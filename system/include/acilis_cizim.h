/* =============================================================================
 *  Acilis / kapanis animasyonu - ortak cizim
 *
 *  /bin/acilis (Linux: cekirdek yuklenirken, /dev/fb0 uzerinde) ve pencere
 *  sunucusu (acilisin devami, kapanis) ayni kareyi cizer; donen halka saati
 *  CLOCK_MONOTONIC (uptime_ms) oldugu icin iki surec arasinda gecis kesintisizdir.
 *
 *  Kare: siyah zemin, ortada logo + arkasinda nefes alan mavi isilti,
 *  altinda 12 noktali donen halka, istege bagli yazi.
 *    logo_a: 0..255 logo gorunurlugu (belirme / solma)
 *    all_a : 0..255 tum sahnenin gorunurlugu (son solma)
 * ============================================================================= */
#pragma once
#include "gfx.h"

static inline int acz_sin256(int deg) {                 /* 0..359 -> -256..256 (parabolik yaklasim) */
    deg %= 360;
    if (deg < 0) deg += 360;
    int x = deg % 180;                                  /* 0..179 */
    int v = 4 * x * (180 - x) * 256 / (180 * 180);
    return deg < 180 ? v : -v;
}

static inline void acilis_kare(canvas_t *c, int W, int H, uint64_t ms, int logo_a, int all_a, const char *yazi) {
    gfx_fill(c, 0, 0, W, H, RGB(0, 0, 0));
    if (all_a <= 0) return;
    int s = H >= 700 ? 112 : 88;                        /* logo boyutu */
    int cx = W / 2, cy = H / 2 - s / 2 - 10;
    /* isilti: logonun arkasinda yavasca nefes alan mavi hale */
    int breath = 160 + acz_sin256((int)(ms / 9 % 360)) * 60 / 256;   /* 100..220 */
    int ga = logo_a * all_a / 255;
    for (int k = 6; k >= 1; k--) {
        int r = s / 2 + k * s / 9;
        int a = ga * breath / 255 * (7 - k) / 70;
        if (a > 0) gfx_round_blend(c, cx - r, cy - r, 2 * r, 2 * r, r, RGB(40, 120, 255), a);
    }
    if (ga > 0) {
        gfx_icon(c, cx - s / 2, cy - s / 2, s, ICON_ABOUT);
        if (ga < 255) gfx_blend(c, cx - s / 2 - 1, cy - s / 2 - 1, s + 2, s + 2, RGB(0, 0, 0), 255 - ga);
    }
    /* donen halka: bas nokta parlak, arkasindakiler solar */
    int sy = cy + s / 2 + 58, rr = 15, head = (int)(ms / 75 % 12);
    for (int i = 0; i < 12; i++) {
        int age = (head - i + 12) % 12;                 /* 0 = bas */
        int a = (255 - age * 19) * all_a / 255;
        if (a < 24 * all_a / 255) a = 24 * all_a / 255;
        int deg = i * 30;
        int px = cx + acz_sin256(deg) * rr / 256, py = sy - acz_sin256(deg + 90) * rr / 256;
        gfx_round_blend(c, px - 2, py - 2, 5, 5, 2, RGB(235, 235, 242), a);
    }
    if (yazi && yazi[0]) {
        int tw = gfx_text_width(yazi);
        uint32_t col = gfx_mix(RGB(0, 0, 0), RGB(215, 215, 222), all_a);
        gfx_text(c, cx - tw / 2, sy + 34, yazi, col);
    }
    if (all_a < 255) gfx_blend(c, 0, 0, W, H, RGB(0, 0, 0), 255 - all_a);
}
