/* Intel High Definition Audio (HDA) surucusu.
 *  - Denetleyici: CORB/RIRB komut halkalari, cikis akisi (BDL, 2 girdi)
 *  - Kodek: ses islev grubu (AFG) taranir; cikis yapabilen, fiziksel
 *    baglantisi olan pinlerden (hoparlor > kulaklik > hat cikisi) karistirici
 *    ve secicilerin uzerinden bir DAC'a giden yol derinlemesine aranir. Yol
 *    uzerindeki tum yukselticiler acilir, secimler yapilir, DAC akis 1'e baglanir.
 *  Gercek kodeklerin (Realtek, Conexant, IDT...) cogunda bu genel yontem calisir. */
#include "sound.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define GCAP     0x00
#define GCTL     0x08
#define STATESTS 0x0E
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP   0x48
#define CORBRP   0x4A
#define CORBCTL  0x4C
#define CORBSIZE 0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP   0x58
#define RINTCNT  0x5A
#define RIRBCTL  0x5C
#define RIRBSIZE 0x5E
#define ICOI     0x60
#define ICII     0x64
#define ICIS     0x68

#define FMT_48K_16_2 0x0011
#define MAXW 128

static volatile uint8_t *hd;
static uint32_t *corb;
static uint32_t *rirb;
static int corb_n, corb_wp, rirb_rp, codec;
static bool use_imm;
static int sd;                          /* cikis akisi tanimlayicisinin ofseti */
static int afg;
static uint32_t *bdl;
static struct { uint8_t type; uint32_t caps; uint8_t nconn; uint8_t conn[16]; } wg[MAXW];
static int wstart, wcount;
static struct snd_drv drv;

static inline uint8_t  r8(int o)  { return *(volatile uint8_t *)(hd + o); }
static inline uint16_t r16(int o) { return *(volatile uint16_t *)(hd + o); }
static inline uint32_t r32(int o) { return *(volatile uint32_t *)(hd + o); }
static inline void w8(int o, uint8_t v)   { *(volatile uint8_t *)(hd + o) = v; }
static inline void w16(int o, uint16_t v) { *(volatile uint16_t *)(hd + o) = v; }
static inline void w32(int o, uint32_t v) { *(volatile uint32_t *)(hd + o) = v; }

static void udelay(int us) { for (int i = 0; i < us; i++) io_wait(); }

static uint32_t cmd(uint32_t v) {
    if (!use_imm) {
        corb_wp = (corb_wp + 1) % corb_n;
        corb[corb_wp] = v;
        w16(CORBWP, (uint16_t)corb_wp);
        for (int i = 0; i < 20000; i++) {
            if ((r16(RIRBWP) & 0xFF) != rirb_rp) {
                rirb_rp = (rirb_rp + 1) % corb_n;
                return rirb[rirb_rp * 2];
            }
            udelay(1);
        }
        use_imm = true;                 /* halka yanit vermedi: dogrudan komut arayuzu */
    }
    for (int i = 0; i < 2000 && (r16(ICIS) & 1); i++) udelay(1);
    w32(ICOI, v);
    w16(ICIS, 2);                       /* gecerli bitini temizle */
    w16(ICIS, 1);                       /* gonder */
    for (int i = 0; i < 20000; i++) {
        if ((r16(ICIS) & 3) == 2) return r32(ICII);
        udelay(1);
    }
    return 0;
}

static uint32_t verb(int nid, uint32_t v, uint32_t payload) {    /* 12 bitlik fiil */
    return cmd((uint32_t)codec << 28 | (uint32_t)nid << 20 | v << 8 | (payload & 0xFF));
}
static uint32_t verb4(int nid, uint32_t v, uint32_t payload) {   /* 4 bitlik fiil */
    return cmd((uint32_t)codec << 28 | (uint32_t)nid << 20 | v << 16 | (payload & 0xFFFF));
}
static uint32_t param(int nid, int p) { return verb(nid, 0xF00, (uint32_t)p); }

static int widx(int nid) { int i = nid - wstart; return i >= 0 && i < wcount && i < MAXW ? i : -1; }

/* pin'den DAC'a yol ara (path[0] = pin) */
static int find_path(int nid, int *path, int depth) {
    int i = widx(nid);
    if (i < 0 || depth >= 8) return 0;
    path[depth] = nid;
    if (wg[i].type == 0) return depth + 1;                      /* ses cikisi (DAC) */
    if (depth && wg[i].type != 2 && wg[i].type != 3) return 0;  /* sadece karistirici/secici uzerinden */
    for (int k = 0; k < wg[i].nconn; k++) {
        int n = find_path(wg[i].conn[k], path, depth + 1);
        if (n) return n;
    }
    return 0;
}

static void amp_max(int nid, bool output, int index) {
    uint32_t caps = param(nid, output ? 0x12 : 0x0D);
    if (!caps || !(param(nid, 9) & (1u << 3))) caps = param(afg, output ? 0x12 : 0x0D);   /* AFG varsayilani */
    int off = caps & 0x7F, steps = (caps >> 8) & 0x7F;
    int gain = off ? off : steps;                               /* 0 dB, yoksa en yuksek */
    if (output) verb4(nid, 0x3, 0xB000u | (uint32_t)gain);
    else verb4(nid, 0x3, 0x7000u | (uint32_t)index << 8 | (uint32_t)gain);
}

static int setup_path(int *path, int n) {
    for (int k = 0; k < n; k++) {
        int nid = path[k], i = widx(nid);
        verb(nid, 0x705, 0);                                    /* guc D0 */
        if (k + 1 < n) {
            int sel = 0;
            for (int c = 0; c < wg[i].nconn; c++) if (wg[i].conn[c] == path[k + 1]) sel = c;
            if (wg[i].nconn > 1 && wg[i].type != 2) verb(nid, 0x701, (uint32_t)sel);
            if (wg[i].caps & (1u << 1)) amp_max(nid, false, sel); /* giris yukselticisi */
        }
        if (wg[i].caps & (1u << 2)) amp_max(nid, true, 0);      /* cikis yukselticisi */
    }
    int pin = path[0], dac = path[n - 1];
    uint32_t cfg = verb(pin, 0xF1C, 0);
    int dev = (cfg >> 20) & 0xF;
    verb(pin, 0x707, 0x40 | (dev == 2 ? 0x80 : 0));            /* cikis etkin (+ kulaklik) */
    verb(pin, 0x70C, 2);                                        /* EAPD (harici yukseltec) */
    verb4(dac, 0x2, FMT_48K_16_2);
    verb(dac, 0x706, 1 << 4);                                   /* akis 1, kanal 0 */
    return dev;
}

static void stream_stop(void) {
    w8(sd, r8(sd) & ~2u);
    for (int i = 0; i < 1000 && (r8(sd) & 2); i++) udelay(1);
}

static int hda_start(void *buf, uint32_t bytes) {
    stream_stop();
    w8(sd, 1);                                                  /* akis sifirla */
    for (int i = 0; i < 1000 && !(r8(sd) & 1); i++) udelay(1);
    w8(sd, 0);
    for (int i = 0; i < 1000 && (r8(sd) & 1); i++) udelay(1);
    bytes &= ~255u;
    uint32_t half = bytes / 2 & ~127u;
    uint64_t a = (uint64_t)buf;
    bdl[0] = (uint32_t)a; bdl[1] = (uint32_t)(a >> 32); bdl[2] = half; bdl[3] = 0;
    a += half;
    bdl[4] = (uint32_t)a; bdl[5] = (uint32_t)(a >> 32); bdl[6] = bytes - half; bdl[7] = 0;
    w32(sd + 0x18, (uint32_t)(uint64_t)bdl);
    w32(sd + 0x1C, (uint32_t)((uint64_t)bdl >> 32));
    w32(sd + 0x08, bytes);                                      /* CBL */
    w16(sd + 0x0C, 1);                                          /* LVI */
    w16(sd + 0x12, FMT_48K_16_2);
    w8(sd + 2, 1 << 4);                                         /* akis numarasi 1 */
    w8(sd, 2);                                                  /* calistir */
    return 0;
}

void hda_init(void) {
    struct pci_dev pd;
    if (!pci_find(-1, -1, 0x04, 0x03, 0, &pd)) return;
    uint32_t bar = pci_bar(&pd, 0);
    uint64_t base = bar & ~0xFULL;
    if ((bar & 6) == 4) base |= (uint64_t)pci_bar(&pd, 1) << 32;
    if (!base || base >= 0x100000000ULL) return;
    pci_enable_bus_master(&pd);
    hd = (volatile uint8_t *)base;

    w32(GCTL, r32(GCTL) & ~1u);                                 /* denetleyiciyi sifirla */
    for (int i = 0; i < 1000 && (r32(GCTL) & 1); i++) udelay(10);
    udelay(100);
    w32(GCTL, r32(GCTL) | 1);
    for (int i = 0; i < 1000 && !(r32(GCTL) & 1); i++) udelay(10);
    pit_sleep_ms(5);                                            /* kodekler kendini tanitsin */
    uint16_t st = r16(STATESTS);
    if (!st) { kprintf("[hda] kodek bulunamadi\n"); return; }
    while (!(st & (1u << codec))) codec++;

    corb = pmm_alloc_page();
    rirb = pmm_alloc_page();
    bdl = pmm_alloc_page();
    if (!corb || !rirb || !bdl) return;
    memset(corb, 0, PAGE_SIZE); memset(rirb, 0, PAGE_SIZE); memset(bdl, 0, PAGE_SIZE);
    w8(CORBCTL, 0);
    w8(RIRBCTL, 0);
    uint8_t cs = r8(CORBSIZE);
    int szbits = (cs & 0x40) ? 2 : (cs & 0x20) ? 1 : 0;
    corb_n = szbits == 2 ? 256 : szbits == 1 ? 16 : 2;
    w8(CORBSIZE, (uint8_t)((cs & ~3u) | (uint32_t)szbits));
    w8(RIRBSIZE, (uint8_t)((r8(RIRBSIZE) & ~3u) | (uint32_t)szbits));
    w32(CORBLBASE, (uint32_t)(uint64_t)corb); w32(CORBUBASE, 0);
    w32(RIRBLBASE, (uint32_t)(uint64_t)rirb); w32(RIRBUBASE, 0);
    w16(CORBRP, 0x8000);                                        /* okuma isaretcisini sifirla */
    for (int i = 0; i < 1000 && !(r16(CORBRP) & 0x8000); i++) udelay(1);
    w16(CORBRP, 0);
    for (int i = 0; i < 1000 && (r16(CORBRP) & 0x8000); i++) udelay(1);
    w16(CORBWP, 0);
    w16(RIRBWP, 0x8000);
    w16(RINTCNT, 1);
    corb_wp = 0;
    rirb_rp = 0;
    w8(CORBCTL, 2);
    w8(RIRBCTL, 2);

    /* ses islev grubunu bul */
    uint32_t sub = param(0, 4);
    afg = 0;
    for (int n = (sub >> 16) & 0xFF, e = n + (sub & 0xFF); n < e; n++)
        if ((param(n, 5) & 0xFF) == 1) { afg = n; break; }
    if (!afg) { kprintf("[hda] ses islev grubu yok\n"); return; }
    verb(afg, 0x705, 0);
    sub = param(afg, 4);
    wstart = (sub >> 16) & 0xFF;
    wcount = sub & 0xFF;
    if (wcount > MAXW) wcount = MAXW;
    for (int i = 0; i < wcount; i++) {
        int nid = wstart + i;
        wg[i].caps = param(nid, 9);
        wg[i].type = (uint8_t)((wg[i].caps >> 20) & 0xF);
        int len = param(nid, 0x0E) & 0x7F;
        if (len > 16) len = 16;
        wg[i].nconn = (uint8_t)len;
        for (int k = 0; k < len; k += 4) {
            uint32_t r = verb(nid, 0xF02, (uint32_t)k);
            for (int j = 0; j < 4 && k + j < len; j++) wg[i].conn[k + j] = (uint8_t)(r >> (8 * j));
        }
    }
    /* tum uygun cikis pinlerini ac (hoparlor, kulaklik, hat cikisi) */
    int opened = 0;
    for (int i = 0; i < wcount; i++) {
        if (wg[i].type != 4) continue;
        int nid = wstart + i;
        if (!(param(nid, 0x0C) & 0x10)) continue;               /* cikis yapamaz */
        uint32_t cfg = verb(nid, 0xF1C, 0);
        int dev = (cfg >> 20) & 0xF;
        if ((cfg >> 30) == 1 || dev > 2) continue;              /* bagli degil / cikis degil */
        int path[8], n = find_path(nid, path, 0);
        if (n >= 2) { setup_path(path, n); opened++; }
    }
    if (!opened) { kprintf("[hda] cikis yolu bulunamadi\n"); return; }

    uint16_t gcap = r16(GCAP);
    int iss = (gcap >> 8) & 0xF;
    sd = 0x80 + iss * 0x20;
    uint32_t vid = param(0, 0);
    ksnprintf(drv.name, sizeof drv.name, "HD Audio (kodek %04x:%04x)", vid >> 16, vid & 0xFFFF);
    drv.start = hda_start;
    drv.stop = stream_stop;
    drv.cyclic = true;
    snd_register(&drv);
    kprintf("[hda] %s, %d cikis\n", drv.name, opened);
}
