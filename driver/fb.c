/* Grafik ekran.
 *  1) VESA VBE: stage2 BIOS uzerinden dogrusal framebuffer'li bir mod acar
 *     (QEMU, VirtualBox, VMware, gercek PC'ler). Bilgi boot_info'da gelir.
 *  2) Bochs BGA: VESA yoksa QEMU/Bochs/VirtualBox'in VBE portlari.
 * Framebuffer sayfalari "write-combining" yapilir: gercek donanimda ekrana
 * yazma hizini kat kat artirir. */
#include "boot.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define VBE_INDEX 0x01CE
#define VBE_DATA  0x01CF
enum { VBE_ID = 0, VBE_XRES, VBE_YRES, VBE_BPP, VBE_ENABLE, VBE_BANK, VBE_VWIDTH, VBE_VHEIGHT };

/* VMware SVGA II (15AD:0405) yazmaclari */
enum {
    SVGA_REG_ID = 0, SVGA_REG_ENABLE = 1, SVGA_REG_WIDTH = 2, SVGA_REG_HEIGHT = 3,
    SVGA_REG_BPP = 7, SVGA_REG_BYTES_PER_LINE = 12, SVGA_REG_FB_START = 13, SVGA_REG_CONFIG_DONE = 20
};

static uint32_t lfb_phys;
static uint16_t svga_io;
static bool use_vesa;

static void vbe_write(uint16_t idx, uint16_t v) { outw(VBE_INDEX, idx); outw(VBE_DATA, v); }
static uint16_t vbe_read(uint16_t idx) { outw(VBE_INDEX, idx); return inw(VBE_DATA); }
static void svga_write(uint32_t idx, uint32_t v) { outl(svga_io, idx); outl((uint16_t)(svga_io + 1), v); }
static uint32_t svga_read(uint32_t idx) { outl(svga_io, idx); return inl((uint16_t)(svga_io + 1)); }

static bool bga_ok, svga_ok, switched;

bool fb_detect(void) {
    struct boot_info *bi = g_boot_info;
    /* BGA (QEMU std, Bochs, VirtualBox): calisirken mod degistirmeye izin verir */
    uint16_t id = vbe_read(VBE_ID);
    if (id >= 0xB0C0 && id <= 0xB0C5) {
        struct pci_dev d;
        if (pci_find(0x1234, 0x1111, 0, 0, 0, &d) || pci_find(0x80EE, 0xBEEF, 0, 0, 0, &d))
            lfb_phys = pci_bar(&d, 0) & 0xFFFFFFF0;
        bga_ok = lfb_phys != 0;
    }
    /* VMware SVGA II (VMware Workstation/Fusion, QEMU -vga vmware) */
    if (!bga_ok) {
        struct pci_dev d;
        if (pci_find(0x15AD, 0x0405, 0, 0, 0, &d) && (pci_bar(&d, 0) & 1u)) {
            uint32_t c = pci_read(d.bus, d.dev, d.fn, 4);
            pci_write(d.bus, d.dev, d.fn, 4, c | 7u);
            svga_io = (uint16_t)(pci_bar(&d, 0) & ~0xFu);
            for (uint32_t ver = 0x90000002u; ver >= 0x90000000u; ver--) {
                svga_write(SVGA_REG_ID, ver);
                if (svga_read(SVGA_REG_ID) == ver) {
                    lfb_phys = svga_read(SVGA_REG_FB_START);
                    if (!lfb_phys) lfb_phys = pci_bar(&d, 1) & 0xFFFFFFF0u;
                    svga_ok = lfb_phys != 0;
                    break;
                }
            }
        }
    }
    if (bi->fb_addr && bi->fb_addr + (uint64_t)bi->fb_pitch * bi->fb_height <= 0x100000000ULL &&
        (bi->fb_bpp == 32 || bi->fb_bpp == 24) && bi->fb_width >= 640 && bi->fb_height >= 480) {
        use_vesa = true;
        return true;
    }
    if (bi->flags & BOOT_FLAG_TEXT) return false;           /* kullanici metin modu istedi */
    return bga_ok || svga_ok;
}

bool fb_can_switch(void) { return bga_ok || svga_ok; }

/* desteklenen modlar: BGA/SVGA -> standart liste; VESA -> stage2'nin BIOS'tan topladigi */
int fb_modes(int16_t (*out)[2], int max) {
    static const int16_t std[][2] = {{800, 600}, {1024, 768}, {1152, 864}, {1280, 720}, {1280, 800},
        {1280, 1024}, {1360, 768}, {1440, 900}, {1600, 900}, {1680, 1050}, {1920, 1080}, {1920, 1200}};
    int n = 0;
    if (bga_ok || svga_ok) {
        for (unsigned i = 0; i < sizeof std / sizeof std[0] && n < max; i++) { out[n][0] = std[i][0]; out[n][1] = std[i][1]; n++; }
        return n;
    }
    const uint32_t *cnt = (const uint32_t *)BOOT_MODES_ADDR;
    const uint16_t *m = (const uint16_t *)(BOOT_MODES_ADDR + 4);
    for (uint32_t i = 0; i < *cnt && i < 32 && n < max; i++) { out[n][0] = (int16_t)m[i * 2]; out[n][1] = (int16_t)m[i * 2 + 1]; n++; }
    return n;
}

/* PAT: PA1 girdisini WC yap, framebuffer'in 2 MB sayfalarina PWT koy */
static void enable_wc(uint64_t base, uint64_t size) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(d & (1u << 16)) || (base & 0x1FFFFF)) return;
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277));
    lo = (lo & ~0x0000FF00u) | 0x00000100u;                 /* PA1 = WC (01) */
    __asm__ volatile("wbinvd; wrmsr" :: "a"(lo), "d"(hi), "c"(0x277) : "memory");
    vmm_set_pwt(base, size);
}

/* Satir genisligi (piksel): QEMU, Mac'te (HVF) ekran tamponunun guncellenen alanini
 * (pitch*(h-1) + w*4 bayt) 4 KB'in kati degilse kendini kapatir (hvf-all.c
 * do_hv_vm_protect). 1680x1050, 1600x900, 1440x900 gibi modlarda satirlar biraz
 * doldurulur: p*(h-1) + w = 0 (mod 1024). Gercek donanimda zararsiz. */
static int bga_pitch_px(int w, int h) {
    for (int p = (w + 7) & ~7; p < w + 1024; p += 8)        /* QEMU: sanal genislik 8'in kati */
        if (((long)p * (h - 1) + w) % 1024 == 0 && (long)p * 4 * h <= 16L * 1024 * 1024) return p;
    return w;
}

bool fb_set_mode(int w, int h, struct framebuffer *out) {
    struct boot_info *bi = g_boot_info;
    if (use_vesa && !switched && (!fb_can_switch() || ((int)bi->fb_width == w && (int)bi->fb_height == h) || !out->ok)) {
        out->addr = (uint8_t *)bi->fb_addr;
        out->width = (int)bi->fb_width;
        out->height = (int)bi->fb_height;
        out->pitch = (int)bi->fb_pitch;
        out->bpp = (int)bi->fb_bpp;
        out->driver = (bi->flags & BOOT_FLAG_UEFI) ? "UEFI GOP" : "VESA VBE";
    } else if (svga_ok) {
        if (!lfb_phys) return false;
        switched = true;
        svga_write(SVGA_REG_CONFIG_DONE, 0);
        svga_write(SVGA_REG_ENABLE, 0);
        svga_write(SVGA_REG_WIDTH, (uint32_t)w);
        svga_write(SVGA_REG_HEIGHT, (uint32_t)h);
        svga_write(SVGA_REG_BPP, 32);
        svga_write(SVGA_REG_ENABLE, 1);
        uint32_t bpl = svga_read(SVGA_REG_BYTES_PER_LINE);
        out->addr = (uint8_t *)(uint64_t)lfb_phys;
        out->width = w;
        out->height = h;
        out->pitch = bpl >= (uint32_t)(w * 4) ? (int)bpl : w * 4;
        out->bpp = 32;
        out->driver = "VMware SVGA II";
    } else {
        if (!lfb_phys) return false;
        switched = true;
        vbe_write(VBE_ENABLE, 0);
        vbe_write(VBE_XRES, (uint16_t)w);
        vbe_write(VBE_YRES, (uint16_t)h);
        vbe_write(VBE_BPP, 32);
        vbe_write(VBE_VWIDTH, (uint16_t)w);
        vbe_write(VBE_ENABLE, 0x01 | 0x40);      /* etkin + dogrusal framebuffer */
        if (vbe_read(VBE_XRES) != w || vbe_read(VBE_YRES) != h) return false;
        int vw = bga_pitch_px(w, h);             /* etkinlestirme sanal genisligi sifirlar: sonra yaz */
        if (vw != w) {
            vbe_write(VBE_VWIDTH, (uint16_t)vw);
            if (vbe_read(VBE_VWIDTH) != vw) { vbe_write(VBE_VWIDTH, (uint16_t)w); vw = w; }
        }
        out->addr = (uint8_t *)(uint64_t)lfb_phys;
        out->width = w;
        out->height = h;
        out->pitch = vw * 4;
        out->bpp = 32;
        out->driver = "Bochs BGA";
    }
    enable_wc((uint64_t)out->addr, (uint64_t)out->pitch * out->height);
    out->ok = true;
    return true;
}

void fb_present(struct framebuffer *fb, const uint32_t *src, int src_pitch, int x, int y, int w, int h) {
    if (fb->bpp == 32) {
        for (int r = y; r < y + h; r++)
            memcpy(fb->addr + (size_t)r * fb->pitch + (size_t)x * 4, src + (size_t)r * src_pitch + x, (size_t)w * 4);
        return;
    }
    for (int r = y; r < y + h; r++) {                       /* 24 bpp: B G R */
        const uint32_t *s = src + (size_t)r * src_pitch + x;
        uint8_t *d = fb->addr + (size_t)r * fb->pitch + (size_t)x * 3;
        for (int i = 0; i < w; i++) {
            uint32_t p = s[i];
            d[0] = (uint8_t)p;
            d[1] = (uint8_t)(p >> 8);
            d[2] = (uint8_t)(p >> 16);
            d += 3;
        }
    }
}
