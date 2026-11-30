/* =============================================================================
 *  Ekran ve girdi aygitlari (kernel tarafi)
 *
 *  Masaustu kullanici alaninda calisir (/bin/windowserver). Kernel sadece:
 *   - ekran tamponunu (framebuffer) root yetkili sunucunun adres alanina esler
 *   - klavye/fare olaylarini sunucunun mesaj kapisina KMSG_INPUT olarak yollar
 *   - kernel olaylarini (USB, ag, coken uygulama) KMSG_NOTIFY olarak yollar
 *   - cozunurlugu degistirir (BGA: aninda; VESA: acilis ayarina yazar)
 *   - sunucu olurse ekrani ve klavyeyi metin konsoluna geri verir
 * ============================================================================= */
#include "wm.h"
#include "blk.h"
#include "boot.h"
#include "drivers.h"
#include "fs.h"
#include "gfx.h"
#include "ipc.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

static struct framebuffer fb;
static bool available;
static int owner = -1, in_port = -1;
static uint64_t mapped_pages;
static uint8_t font[4096];

bool wm_available(void) { return available; }
bool wm_active(void) { return in_port >= 0; }
const uint8_t *wm_font(void) { return font; }

void display_init(const uint8_t *bios_font) {
    if (bios_font) {
        memcpy(font, bios_font, sizeof font);
        gfx_patch_turkish(font);
    }
    if (!bios_font || !fb_detect()) return;
    int def_w = 1280, def_h = 800;
    if (g_boot_info && g_boot_info->fb_width >= 800 && g_boot_info->fb_height >= 600) {
        /* VBE zaten kullanici tercihini (LMCF) ya da genis ekrani sectiyse koru;
         * yalnizca eski 1024x768 / 800x600 ise ve BGA varsa 1280x800 genis ekrana gec */
        if (!fb_can_switch() || g_boot_info->fb_width >= 1280) {
            def_w = (int)g_boot_info->fb_width;
            def_h = (int)g_boot_info->fb_height;
        }
    }
    if (!fb_set_mode(def_w, def_h, &fb) && !fb_set_mode(1024, 768, &fb)) return;
    available = true;
}

/* ------------------------------------------------------------ girdi */
void wm_key_event(uint32_t key, uint32_t ch, uint32_t mods) {
    if (in_port < 0) return;
    struct lum_input e = {KMSG_INPUT, IN_KEY, key, ch, mods, 0, 0, 0, 0};
    port_post(in_port, &e, sizeof e, false);
}

void wm_mouse_event(int dx, int dy, int buttons, int wheel) {
    if (in_port < 0) return;
    struct lum_input e = {KMSG_INPUT, IN_MOUSE, 0, 0, 0, dx, dy, wheel, (uint32_t)buttons};
    port_post(in_port, &e, sizeof e, true);
}

void wm_mouse_abs(int x, int y, int buttons, int wheel) {
    if (in_port < 0) return;
    struct lum_input e = {KMSG_INPUT, IN_MOUSE_ABS, 0, 0, 0, x, y, wheel, (uint32_t)buttons};
    port_post(in_port, &e, sizeof e, true);
}

void wm_notify(const char *title, const char *body, int icon) {
    if (in_port < 0) return;
    struct lum_knotify n;
    memset(&n, 0, sizeof n);
    n.kmsg = KMSG_NOTIFY;
    n.icon = icon;
    strlcpy(n.title, title, sizeof n.title);
    strlcpy(n.body, body, sizeof n.body);
    port_post(in_port, &n, sizeof n, false);
}

void wm_app_crashed(const char *name, const char *reason) {
    char t[64], b[160];
    ksnprintf(t, sizeof t, "%s çöktü", name);
    ksnprintf(b, sizeof b, "%s nedeniyle kapatıldı. Sistem etkilenmedi.", reason);
    wm_notify(t, b, -2);
}

/* ------------------------------------------------------------ ekran */
static void unmap_fb(void) {
    struct task *t = current;
    for (uint64_t i = 0; i < mapped_pages; i++) vmm_unmap(t->cr3, FB_BASE + i * PAGE_SIZE);
    mapped_pages = 0;
}

static void reclaim(void) {
    owner = -1;
    in_port = -1;
    mapped_pages = 0;
    vga_reclaim(fb.addr, fb.width, fb.height, fb.pitch, fb.bpp);
    kprintf("[ekran] pencere sunucusu kapandi - metin konsolu\n");
}

void wm_task_exit(int pid) {
    if (pid == owner) reclaim();
}

/* acilis ayari: onyukleme bolumunun son sektoru (LBA 4095) */
static int save_boot_mode(int w, int h) {
    struct blkdev *root = fs_device();
    if (!root || root->kind != BLK_PART || !root->parent) return -E_IO;
    uint8_t *s = kcalloc(1, 512);
    if (!s) return -E_NOMEM;
    memcpy(s, "LMCF", 4);
    *(uint16_t *)(s + 4) = (uint16_t)w;
    *(uint16_t *)(s + 6) = (uint16_t)h;
    int r = blk_write(root->parent, 4095, 1, s);
    kfree(s);
    return r < 0 ? -E_IO : 0;
}

int64_t fb_syscall(uint64_t op, uint64_t a, uint64_t b) {
    switch (op) {
    case FB_INFO: {
        if (a < USER_BASE || a + sizeof(struct lum_fbinfo) > USER_END) return -E_FAULT;
        if (!available) return -E_NOSYS;
        struct lum_fbinfo *i = (void *)a;
        memset(i, 0, sizeof *i);
        i->width = fb.width; i->height = fb.height; i->pitch = fb.pitch; i->bpp = fb.bpp;
        i->can_switch = fb_can_switch();
        strlcpy(i->driver, fb.driver, sizeof i->driver);
        i->nmodes = fb_modes((int16_t (*)[2])i->modes, 24);
        return 0;
    }
    case FB_MAP: {
        if (!available) return -E_NOSYS;
        if (current->uid != 0) return -E_PERM;
        if (owner >= 0 && owner != current->pid) return -E_BUSY;
        if (owner == current->pid) unmap_fb();
        uint64_t n = ALIGN_UP((uint64_t)fb.pitch * fb.height, PAGE_SIZE) / PAGE_SIZE;
        for (uint64_t i = 0; i < n; i++)
            if (vmm_map(current->cr3, FB_BASE + i * PAGE_SIZE, (uint64_t)fb.addr + i * PAGE_SIZE,
                        PTE_W | PTE_U | PTE_NOFREE | 0x08 /* PWT: yazma birlestirme */) < 0) return -E_NOMEM;
        mapped_pages = n;
        owner = current->pid;
        vga_release();
        return (int64_t)FB_BASE;
    }
    case FB_SETMODE: {
        if (current->uid != 0) return -E_PERM;
        int w = (int)a, h = (int)b;
        if (w < 640 || h < 480 || w > 2560 || h > 1600) return -E_INVAL;
        if (fb_can_switch()) {
            if (owner == current->pid) unmap_fb();
            if (!fb_set_mode(w, h, &fb)) return -E_INVAL;
            return 0;                               /* sunucu yeniden FB_MAP yapar */
        }
        int r = save_boot_mode(w, h);
        return r < 0 ? r : 1;                       /* 1: yeniden baslatinca */
    }
    case FB_MAP_RO: {
        /* uzak masaustu (VNC) / ekran goruntusu: salt-okunur, sahiplik almaz */
        if (!available) return -E_NOSYS;
        if (current->uid != 0) return -E_PERM;
        if (a > 65536) return -E_INVAL;
        for (uint64_t i = 0; i < a; i++) vmm_unmap(current->cr3, FB_RO_BASE + i * PAGE_SIZE);
        uint64_t n = ALIGN_UP((uint64_t)fb.pitch * fb.height, PAGE_SIZE) / PAGE_SIZE;
        for (uint64_t i = 0; i < n; i++)
            if (vmm_map(current->cr3, FB_RO_BASE + i * PAGE_SIZE, (uint64_t)fb.addr + i * PAGE_SIZE,
                        PTE_U | PTE_NOFREE) < 0) return -E_NOMEM;
        return (int64_t)FB_RO_BASE;
    }
    case FB_RELEASE:
        if (owner != current->pid) return -E_PERM;
        unmap_fb();
        reclaim();
        return 0;
    }
    return -E_INVAL;
}

int64_t input_syscall(uint64_t op, uint64_t a) {
    if (current->uid != 0) return -E_PERM;
    if (op == INPUT_INJECT) {                       /* uzak masaustu: olay sanki donanimdan gelmis gibi */
        if (a < USER_BASE || a + sizeof(struct lum_input) > USER_END) return -E_FAULT;
        if (in_port < 0) return -E_NOENT;
        struct lum_input e = *(struct lum_input *)a;
        e.kmsg = KMSG_INPUT;
        if (e.type != IN_KEY && e.type != IN_MOUSE && e.type != IN_MOUSE_ABS) return -E_INVAL;
        return port_post(in_port, &e, sizeof e, e.type != IN_KEY);
    }
    if (op == INPUT_CLAIM) { in_port = (int)a; return 0; }
    if (op == INPUT_RELEASE) { in_port = -1; return 0; }
    return -E_INVAL;
}
