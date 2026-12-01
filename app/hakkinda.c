/* Hakkinda - "Bu bilgisayar hakkinda" */
#include "ui.h"

int main(void) {
    window_t *w = ui_open("Hakkında", 600, 296);
    if (!w) return 1;
    canvas_t *c = &w->c;
    struct lum_sysinfo si;
    struct lum_fsinfo fi;
    rect_t ok = rect_make(w->w - 110, w->h - 44, 92, 28);

    for (;;) {
        sysinfo(&si);
        fsinfo(&fi);
        gfx_fill(c, 0, 0, w->w, w->h, UI_BG);
        gfx_icon(c, 36, 54, 100, ICON_ABOUT);
        gfx_text_scaled(c, 170, 28, "LumanovOS", UI_TEXT, 2);
        gfx_text(c, 172, 64, "Sürüm " LUM_VERSION " (x86_64)", UI_DIM);
        struct gui_info gi;
        gui_info(&gi);

        char line[96], a[16], b[16];
        int y = 96;
        snprintf(line, sizeof line, "%s", si.cpu_brand);
        gfx_text_bold(c, 172, y, "İşlemci", UI_TEXT);
        ui_text_clip(c, 262, y, w->w - 280, line, UI_TEXT);
        y += 22;
        format_size(si.mem_total, a, sizeof a);
        format_size(si.mem_total - si.mem_free, b, sizeof b);
        snprintf(line, sizeof line, "%s (%s kullanımda)", a, b);
        gfx_text_bold(c, 172, y, "Bellek", UI_TEXT);
        gfx_text(c, 262, y, line, UI_TEXT);
        y += 22;
        format_size(fi.total_blocks * fi.block_size, a, sizeof a);
        format_size(fi.free_blocks * fi.block_size, b, sizeof b);
        snprintf(line, sizeof line, "%s, %s boş  (%s%s)", a, b, fi.device, fi.live ? ", canlı mod" : "");
        gfx_text_bold(c, 172, y, "Disk", UI_TEXT);
        gfx_text(c, 262, y, line, fi.live ? RGB(220, 120, 0) : UI_TEXT);
        y += 22;
        snprintf(line, sizeof line, "%dx%d, %d bit renk (%s)", gi.width, gi.height, gi.bpp, gi.driver);
        gfx_text_bold(c, 172, y, "Ekran", UI_TEXT);
        gfx_text(c, 262, y, line, UI_TEXT);
        y += 22;
        gfx_text_bold(c, 172, y, "Çekirdek", UI_TEXT);
#ifdef LUM_LINUX
        {
            static char kv[64];
            if (!kv[0]) {                           /* "Linux version 6.12.117+deb13-amd64 ..." */
                char vb[160] = "";
                int fd = open("/proc/version", O_RDONLY);
                if (fd >= 0) { long n = read(fd, vb, sizeof vb - 1); if (n > 0) vb[n] = 0; close(fd); }
                char *v = strstr(vb, "version ");
                char num[40] = "?";
                if (v) { v += 8; int k = 0; while (v[k] && v[k] != ' ' && k < 39) { num[k] = v[k]; k++; } num[k] = 0; }
                snprintf(kv, sizeof kv, "Linux %s (64-bit)", num);
            }
            gfx_text(c, 262, y, kv, UI_TEXT);
        }
#else
        gfx_text(c, 262, y, "Lumanov 64-bit, LumFS (CoW)", UI_TEXT);
#endif
        y += 22;
        uint64_t s = si.uptime_ms / 1000;
        static struct lum_procinfo pl[128];
        snprintf(line, sizeof line, "%lu dk %lu sn, %d süreç", s / 60, s % 60, ps(pl, 128));
        gfx_text_bold(c, 172, y, "Açık", UI_TEXT);
        gfx_text(c, 262, y, line, UI_TEXT);

        ui_button(c, ok, "Tamam", true);
        ui_flush(w);

        struct gui_event e;
        int r = ui_event(w, &e, 1000);
        if (r > 0 && (e.type == EV_CLOSE || (e.type == EV_MOUSE_DOWN && ui_hit(ok, e.x, e.y)) ||
                      (e.type == EV_KEY && (e.key == KEY_ENTER || e.key == KEY_ESC))))
            break;
    }
    ui_close(w);
    return 0;
}
