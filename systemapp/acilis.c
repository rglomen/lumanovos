/* acilis - acilis animasyonu (Linux tabani)
 *
 * init tarafindan cekirdek yuklenirken baslatilir: metin konsolunu gizler ve
 * /dev/fb0 uzerine logo + isilti + donen halka cizer. Ekran surucusu yuklenince
 * fb0 degisir (efifb -> drm fbdev): yeniden eslenir. Pencere sunucusu baslayinca
 * /run/acilis-bitti olusturur; acilis o an cikar ve sunucu ayni kareyi devralir.
 * Pencere sunucusu 60 sn icinde gelmezse metin konsolunu geri acip cikar (hata gorunsun). */
#include "lum.h"
#include "gfx.h"
#include "acilis_cizim.h"

#ifdef LUM_LINUX
static uint8_t font[4096];

static void load_fonts(void) {
    get_font(font);
    gfx_set_font(font);
    struct lum_stat st;
    if (stat("/etc/sistem.luf", &st) < 0 || st.size < 64 || st.size > 2 * 1024 * 1024) return;
    uint8_t *luf = malloc((size_t)st.size);
    int fd = open("/etc/sistem.luf", O_RDONLY);
    long got = 0;
    while (luf && fd >= 0 && got < (long)st.size) {
        long r = read(fd, luf + got, (size_t)st.size - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    if (fd >= 0) close(fd);
    if (luf && got == (long)st.size) gfx_load_pack(luf, (uint32_t)got);   /* paket kalici kullanilir */
}
#endif

int main(void) {
#ifndef LUM_LINUX
    return 0;
#else
    struct lum_stat st;
    if (stat("/run/acilis-bitti", &st) == 0) return 0;
    load_fonts();
    lx_console_graphics(1);                             /* cekirdek/init yazilari gorunmesin */
    int fd = open("/run/acilis.pid", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) { dprintf(fd, "%d\n", getpid()); close(fd); }

    int w = 0, h = 0, pitch = 0, bpp = 0;
    uint64_t ident = 0, size = 0, t0 = uptime_ms(), last_check = 0;
    uint8_t *fb = 0;
    uint32_t *back = 0;
    canvas_t c;
    for (;;) {
        uint64_t now = uptime_ms();
        if (stat("/run/acilis-bitti", &st) == 0) break;
        if (now - t0 > 60000) {                         /* masaustu gelmedi: hata mesajlari gorunsun */
            lx_console_graphics(0);
            break;
        }
        if (!fb || now - last_check >= 250) {           /* surucu degisti mi? */
            last_check = now;
            uint64_t id = lx_fbdev_ident();
            if (!fb || id != ident) {
                lx_fbdev_unmap(fb, size);
                fb = lx_fbdev_map(&w, &h, &pitch, &bpp, &ident, &size);
                free(back);
                back = fb && bpp == 32 ? malloc((size_t)w * h * 4) : 0;
                if (back) gfx_canvas(&c, back, w, h, w);
                lx_console_graphics(1);                 /* yeni fbcon da metin yazmasin */
            }
        }
        if (!fb || !back) { sleep_ms(100); continue; }
        uint64_t t = now - t0;
        int logo_a = t < 700 ? (int)(t * 255 / 700) : 255;   /* logo yumusakca belirir */
        acilis_kare(&c, w, h, now, logo_a, 255, 0);
        for (int y = 0; y < h; y++) memcpy(fb + (size_t)y * pitch, back + (size_t)y * w, (size_t)w * 4);
        sleep_ms(30);
    }
    unlink("/run/acilis.pid");
    return 0;
#endif
}
