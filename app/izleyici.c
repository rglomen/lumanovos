/* Sistem Izleyici - CPU grafigi, bellek/disk, surec listesi, sonlandirma */
#include "ui.h"

#define WW (win->w)
#define WH (win->h)
#define HIST 60
#define ROW_H 20
#define LIST_Y 186

static window_t *win;
static int hist[HIST];
#define MAXP 128
static struct lum_procinfo procs[MAXP], prev[MAXP];
static int nproc, nprev, sel_pid = -1;
static int pct[MAXP];
static uint64_t last_ms, last_idle, last_total;
static int cpu_now, list_off;

static rect_t btn_kill(void) { return rect_make(WW - 130, WH - 40, 114, 28); }

static uint64_t prev_ticks(int pid) {
    for (int i = 0; i < nprev; i++) if (prev[i].pid == pid) return prev[i].ticks;
    return 0;
}

static void sample(void) {
    memcpy(prev, procs, sizeof procs);
    nprev = nproc;
    nproc = ps(procs, MAXP);
    struct lum_sysinfo si;
    sysinfo(&si);
    int ncpu = si.cpu_online ? (int)si.cpu_online : 1;
    uint64_t dms = last_ms && si.uptime_ms > last_ms ? si.uptime_ms - last_ms : 0;
    /* surec yuzdesi: tikler 250 Hz; tum cekirdeklerin toplam suresine gore (en cok %100) */
    uint64_t cap = dms * 250 / 1000 * (uint64_t)ncpu;
    uint64_t sum = 0, idle = 0;
    for (int i = 0; i < nproc; i++) {
        uint64_t pt = prev_ticks(procs[i].pid);
        uint64_t d = procs[i].ticks >= pt ? procs[i].ticks - pt : 0;
        sum += d;
        if (procs[i].pid == 0) idle = d;
        int v = cap ? (int)(d * 100 / cap) : 0;
        pct[i] = procs[i].pid == 0 ? 0 : v > 100 ? 100 : v;
    }
    /* toplam CPU: sistemin bosta/toplam sayaclari (Linux'ta "bosta" sureci yok) */
    if (last_total && si.total_ticks > last_total) {
        uint64_t dt = si.total_ticks - last_total, di = si.idle_ticks >= last_idle ? si.idle_ticks - last_idle : 0;
        cpu_now = di >= dt ? 0 : (int)(100 - di * 100 / dt);
    } else if (!si.total_ticks) cpu_now = sum ? (int)(100 - idle * 100 / sum) : 0;
    else if (!last_total) {                         /* ilk olcum: henuz karsilastiracak yok */
        last_ms = si.uptime_ms; last_idle = si.idle_ticks; last_total = si.total_ticks;
        return;
    }
    if (cpu_now < 0) cpu_now = 0;
    if (cpu_now > 100) cpu_now = 100;
    last_ms = si.uptime_ms; last_idle = si.idle_ticks; last_total = si.total_ticks;
    /* en cok CPU kullanan uste (pct ile birlikte sirala) */
    for (int i = 1; i < nproc; i++)
        for (int j = i; j > 0 && pct[j] > pct[j - 1]; j--) {
            struct lum_procinfo tp = procs[j]; procs[j] = procs[j - 1]; procs[j - 1] = tp;
            int tv = pct[j]; pct[j] = pct[j - 1]; pct[j - 1] = tv;
        }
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
    snprintf(t, sizeof t, _("CPU  %%%d  (%u çekirdek SMP)"), cpu_now, si.cpu_online ? si.cpu_online : 1);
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
    gfx_text_bold(c, 306, 20, _("Bellek"), UI_TEXT);
    snprintf(t, sizeof t, "%s / %s", a, b);
    gfx_text(c, 306, 40, t, UI_DIM);
    ui_bar(c, rect_make(306, 62, WW - 330, 10), si.mem_total ? (int)((si.mem_total - si.mem_free) * 100 / si.mem_total) : 0, UI_ACCENT);
    if (fi.live) snprintf(t, sizeof t, _("Disk (canlı mod: RAM)"));
    else if (fi.device[0]) snprintf(t, sizeof t, _("Disk (%s)"), fi.device);
    else snprintf(t, sizeof t, _("Disk"));
    gfx_text_bold(c, 306, 86, t, UI_TEXT);
    format_size((fi.total_blocks - fi.free_blocks) * fi.block_size, a, sizeof a);
    format_size(fi.total_blocks * fi.block_size, b, sizeof b);
    snprintf(t, sizeof t, "%s / %s", a, b);
    gfx_text(c, 306, 106, t, UI_DIM);
    ui_bar(c, rect_make(306, 128, WW - 330, 10),
           fi.total_blocks ? (int)((fi.total_blocks - fi.free_blocks) * 100 / fi.total_blocks) : 0, RGB(255, 149, 0));
    snprintf(t, sizeof t, _("%d süreç"), nproc);
    gfx_text(c, 306, 148, t, UI_DIM);

    /* surec tablosu */
    gfx_round(c, 12, LIST_Y - 4, WW - 24, WH - LIST_Y - 48, 10, UI_WHITE);
    static const char *states[] = {"?", N_("hazır"), N_("çalışıyor"), "uyuyor", "bekliyor", "zombi"};
    int y = LIST_Y + 4;
    gfx_text_bold(c, 24, y, "PID", UI_DIM);
    gfx_text_bold(c, 80, y, _("İsim"), UI_DIM);
    gfx_text_bold(c, 220, y, _("Durum"), UI_DIM);
    gfx_text_bold(c, 340, y, "CPU", UI_DIM);
    gfx_text_bold(c, 420, y, _("Bellek"), UI_DIM);
    y += ROW_H + 2;
    for (int i = list_off; i < nproc && y + ROW_H <= WH - 54; i++, y += ROW_H) {
        struct lum_procinfo *p = &procs[i];
        if (p->pid == sel_pid) gfx_fill(c, 16, y - 2, WW - 32, ROW_H, UI_SELECT);
        snprintf(t, sizeof t, "%d", p->pid);
        gfx_text(c, 24, y, t, UI_TEXT);
        gfx_text(c, 80, y, p->name, UI_TEXT);
        gfx_text(c, 220, y, p->state <= PS_ZOMBIE ? states[p->state] : "?", UI_TEXT);
        snprintf(t, sizeof t, "%%%d", p->pid == 0 ? 0 : pct[i]);
        gfx_text(c, 340, y, t, UI_TEXT);
        if (p->user) format_size(p->mem_pages * 4096, t, sizeof t);
        else snprintf(t, sizeof t, _("çekirdek"));
        gfx_text(c, 420, y, t, UI_TEXT);
    }
    ui_button(c, btn_kill(), _("Sonlandır"), sel_pid > 0);
    gfx_text(c, 16, WH - 34, _("Süreç seç, sonra Sonlandır'a bas."), UI_DIM);
    ui_flush(win);
}

int main(void) {
    win = ui_open_ex(_("Sistem İzleyici"), 580, 440, WIN_RESIZABLE);
    if (!win) return 1;
    sample();
    struct lum_sysinfo si;
    sysinfo(&si);
    uint64_t next = si.uptime_ms + 1000;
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
