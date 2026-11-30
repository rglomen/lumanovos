/* Sistem Izleyici - CPU grafigi, bellek/disk, surec listesi, sonlandirma */
#include "ui.h"

#define WW (win->w)
#define WH (win->h)
#define HIST 60
#define ROW_H 20
#define LIST_Y 186

static window_t *win;
static int hist[HIST];
static struct lum_procinfo procs[64], prev[64];
static int nproc, nprev, sel_pid = -1;
static int pct[64];
static int cpu_now, list_off;

static rect_t btn_kill(void) { return rect_make(WW - 130, WH - 40, 114, 28); }

static uint64_t prev_ticks(int pid) {
    for (int i = 0; i < nprev; i++) if (prev[i].pid == pid) return prev[i].ticks;
    return 0;
}

static void sample(void) {
    memcpy(prev, procs, sizeof procs);
    nprev = nproc;
    nproc = ps(procs, 64);
    uint64_t total = 0, idle = 0;
    for (int i = 0; i < nproc; i++) {
        uint64_t d = procs[i].ticks - prev_ticks(procs[i].pid);
        total += d;
        if (procs[i].pid == 0) idle = d;
    }
    for (int i = 0; i < nproc; i++)
        pct[i] = total ? (int)((procs[i].ticks - prev_ticks(procs[i].pid)) * 100 / total) : 0;
    cpu_now = total ? (int)(100 - idle * 100 / total) : 0;
    memmove(hist, hist + 1, sizeof hist - sizeof hist[0]);
    hist[HIST - 1] = cpu_now;
}

static void draw(void) {
    canvas_t *c = &win->c;
    struct lum_sysinfo si;
    struct lum_fsinfo fi;
    sysinfo(&si);
    fsinfo(&fi);
    char t[96], a[16], b[16];
    gfx_fill(c, 0, 0, WW, WH, UI_BG);

    /* CPU paneli */
    gfx_round(c, 12, 12, 270, 160, 10, UI_WHITE);
    snprintf(t, sizeof t, "CPU  %%%d  (%u çekirdek SMP)", cpu_now, si.cpu_online ? si.cpu_online : 1);
    gfx_text_bold(c, 24, 20, t, UI_TEXT);
    rect_t g = rect_make(24, 44, 246, 116);
    gfx_fill(c, g.x, g.y, g.w, g.h, RGB(24, 24, 26));
    for (int i = 0; i < HIST; i++) {
        int bh = hist[i] * (g.h - 4) / 100;
        gfx_fill(c, g.x + 2 + i * 4, g.y + g.h - 2 - bh, 3, bh, UI_GREEN);
    }

    /* bellek + disk */
    gfx_round(c, 294, 12, WW - 306, 160, 10, UI_WHITE);
    format_size(si.mem_total - si.mem_free, a, sizeof a);
    format_size(si.mem_total, b, sizeof b);
    gfx_text_bold(c, 306, 20, "Bellek", UI_TEXT);
    snprintf(t, sizeof t, "%s / %s", a, b);
    gfx_text(c, 306, 40, t, UI_DIM);
    ui_bar(c, rect_make(306, 62, WW - 330, 10), (int)((si.mem_total - si.mem_free) * 100 / si.mem_total), UI_ACCENT);
    gfx_text_bold(c, 306, 86, "Disk (LumFS)", UI_TEXT);
    format_size((fi.total_blocks - fi.free_blocks) * fi.block_size, a, sizeof a);
    format_size(fi.total_blocks * fi.block_size, b, sizeof b);
    snprintf(t, sizeof t, "%s / %s", a, b);
    gfx_text(c, 306, 106, t, UI_DIM);
    ui_bar(c, rect_make(306, 128, WW - 330, 10),
           (int)((fi.total_blocks - fi.free_blocks) * 100 / fi.total_blocks), RGB(255, 149, 0));
    snprintf(t, sizeof t, "%u süreç", si.tasks);
    gfx_text(c, 306, 148, t, UI_DIM);

    /* surec tablosu */
    gfx_round(c, 12, LIST_Y - 4, WW - 24, WH - LIST_Y - 48, 10, UI_WHITE);
    static const char *states[] = {"?", "hazır", "çalışıyor", "uyuyor", "bekliyor", "zombi"};
    int y = LIST_Y + 4;
    gfx_text_bold(c, 24, y, "PID", UI_DIM);
    gfx_text_bold(c, 80, y, "İsim", UI_DIM);
    gfx_text_bold(c, 220, y, "Durum", UI_DIM);
    gfx_text_bold(c, 340, y, "CPU", UI_DIM);
    gfx_text_bold(c, 420, y, "Bellek", UI_DIM);
    y += ROW_H + 2;
    for (int i = list_off; i < nproc && y < WH - 64; i++, y += ROW_H) {
        struct lum_procinfo *p = &procs[i];
        if (p->pid == sel_pid) gfx_fill(c, 16, y - 2, WW - 32, ROW_H, UI_SELECT);
        snprintf(t, sizeof t, "%d", p->pid);
        gfx_text(c, 24, y, t, UI_TEXT);
        gfx_text(c, 80, y, p->name, UI_TEXT);
        gfx_text(c, 220, y, p->state <= PS_ZOMBIE ? states[p->state] : "?", UI_TEXT);
        snprintf(t, sizeof t, "%%%d", p->pid == 0 ? 0 : pct[i]);
        gfx_text(c, 340, y, t, UI_TEXT);
        if (p->user) format_size(p->mem_pages * 4096, t, sizeof t);
        else snprintf(t, sizeof t, "çekirdek");
        gfx_text(c, 420, y, t, UI_TEXT);
    }
    ui_button(c, btn_kill(), "Sonlandır", sel_pid > 0);
    gfx_text(c, 16, WH - 34, "Süreç seç, sonra Sonlandır'a bas.", UI_DIM);
    ui_flush(win);
}

int main(void) {
    win = ui_open_ex("Sistem İzleyici", 580, 440, WIN_RESIZABLE);
    if (!win) return 1;
    nproc = ps(procs, 64);
    struct lum_sysinfo si;
    sysinfo(&si);
    uint64_t next = si.uptime_ms;
    for (;;) {
        sysinfo(&si);
        if (si.uptime_ms >= next) { sample(); next = si.uptime_ms + 1000; }
        draw();
        struct gui_event e;
        long wait = (long)(next > si.uptime_ms ? next - si.uptime_ms : 0);
        if (ui_event(win, &e, wait) <= 0) continue;
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_SCROLL) {
            list_off += e.y;
            if (list_off > nproc - 1) list_off = nproc - 1;
            if (list_off < 0) list_off = 0;
        }
        if (e.type == EV_MOUSE_DOWN) {
            if (ui_hit(btn_kill(), e.x, e.y) && sel_pid > 0) { kill(sel_pid); sel_pid = -1; continue; }
            int row = (e.y - (LIST_Y + 4 + ROW_H + 2) + 2) / ROW_H;
            row += list_off;
            if (e.y >= LIST_Y + ROW_H && row >= 0 && row < nproc) sel_pid = procs[row].pid;
        }
    }
    ui_close(win);
    return 0;
}
