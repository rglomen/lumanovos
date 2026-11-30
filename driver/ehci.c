/* =============================================================================
 *  USB 2.0 EHCI (Enhanced Host Controller Interface) surucusu
 *  PCI sinif 0x0C / alt 0x03 / prog_if 0x20.
 *
 *  - BIOS USB oykunmesi kullaniyorsa (USBLEGSUP BIOS biti) denetleyiciye
 *    DOKUNMAZ: eski makinelerde klavye/fare BIOS uzerinden calismaya devam eder.
 *  - Asenkron liste: her aygitin kontrol (EP0) ve toplu (bulk) uc noktalari icin
 *    birer QH; qTD zincirleriyle aktarim (16 KB'lik parcalar, kisa paket destegi).
 *  - Periyodik liste: 1024 girdilik cerceve listesi, kesme (interrupt) IN uc
 *    noktalari her cercevede (1 ms) yoklanir -> HID klavye/fare/tablet.
 *  - Yuksek hizli (480 Mbps) aygitlar kok kapilarda surulur; dusuk/tam hizli
 *    aygitlar eslikci denetleyiciye (UHCI/OHCI) birakilir. Hub desteklenmez.
 *  - Sinif suruculeri (usb_hid, usb_msc) xHCI ile ortak: usb_control/usb_bulk
 *    cagrilari aygitin denetleyici turune gore buraya yonlenir.
 *  - Takma/cikarma: usb gorevi ehci_poll ile kapi durumlarini izler.
 * ============================================================================= */
#include "usb.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "wm.h"
#include "gfx.h"

#define MAX_EHCI_DEVS 16
#define NTD           64                /* uc nokta basina qTD havuzu (1 sayfa) */
#define TD_CHUNK      16384

struct ehci_qtd {
    uint32_t next, alt_next, token;
    uint32_t buf[5], buf_hi[5];
    uint32_t pad[3];
} __attribute__((packed, aligned(64)));

struct ehci_qh {
    uint32_t horiz, ch, caps, cur_qtd;
    uint32_t next_qtd, alt_qtd, token;
    uint32_t buf[5], buf_hi[5];
    uint32_t pad[4];
} __attribute__((packed, aligned(64)));

struct ehci {
    volatile uint8_t *op;
    int nports, next_addr;
    struct ehci_qh *async_head, *intr_head;
    uint32_t *frames;
    struct ehci_qtd *idle_td;           /* kisa pakette HC'nin durdugu bos qTD */
    struct usb_dev *port_dev[16];
};

static bool present;
static struct ehci hcs[4];
static int nhc;
static struct ehci_dev_info edevs[MAX_EHCI_DEVS];
static int nedevs;

#define TOK_ACTIVE 0x80u
#define TOK_HALTED 0x40u
#define TOK_ERRS   0x7Cu

static inline uint32_t er32(volatile uint8_t *b, int o) { return *(volatile uint32_t *)(b + o); }
static inline void ew32(volatile uint8_t *b, int o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline uint32_t phys(const void *p) { return (uint32_t)(uint64_t)p; }
static inline void mb(void) { __asm__ volatile("mfence" ::: "memory"); }

bool ehci_present(void) { return present; }
int  ehci_dev_count(void) { return nedevs; }
const struct ehci_dev_info *ehci_get_dev(int i) { return (i >= 0 && i < nedevs) ? &edevs[i] : 0; }

/* ------------------------------------------------------------ QH yonetimi */
static struct ehci_qh *qh_new(struct usb_dev *d, int epnum, int mps, bool control) {
    uint8_t *page = usb_dma_page();
    if (!page) return 0;
    struct ehci_qh *qh = (struct ehci_qh *)page;
    qh->ch = (uint32_t)mps << 16 | (control ? 1u << 14 : 0) | 2u << 12 | (uint32_t)epnum << 8 | d->usb_addr;
    qh->caps = 1u << 30;
    qh->next_qtd = 1;
    qh->alt_qtd = 1;
    return qh;
}

static void async_link(struct ehci *h, struct ehci_qh *qh) {
    qh->horiz = h->async_head->horiz;
    mb();
    h->async_head->horiz = phys(qh) | 2u;
    mb();
}

static void list_unlink(struct ehci_qh *head, struct ehci_qh *qh) {
    for (struct ehci_qh *p = head; p;) {
        uint32_t nx = p->horiz;
        if (nx & 1) break;
        struct ehci_qh *n = (struct ehci_qh *)(uint64_t)(nx & ~31u);
        if (n == qh) { p->horiz = qh->horiz; mb(); return; }
        if (n == head) break;
        p = n;
    }
}

static struct usb_ep *ep_setup(struct usb_dev *d, int dci, int addr, int mps, int type) {
    struct usb_ep *ep = &d->ep[dci];
    if (!ep->qh) {
        ep->qh = qh_new(d, addr & 15, mps, type == 0);
        ep->tds = usb_dma_page();
        if (!ep->qh || !ep->tds) return 0;
        if (type == 3) {                                    /* kesme: periyodik liste, her cerceve */
            struct ehci_qh *qh = ep->qh;
            qh->caps = 1u << 30 | 0x01u;                    /* S-mask: mikro cerceve 0 */
            qh->horiz = d->ehc->intr_head->horiz;
            mb();
            d->ehc->intr_head->horiz = phys(qh) | 2u;
        } else async_link(d->ehc, ep->qh);
    }
    ep->addr = (uint8_t)addr;
    ep->mps = (uint16_t)mps;
    ep->type = (uint8_t)type;
    return ep;
}

/* qTD zinciri kur ve QH'ye bagla. pid: 0 OUT, 1 IN, 2 SETUP. toggle<0: QH yonetir */
static int td_fill(struct ehci_qtd *td, uint8_t *buf, uint32_t len, int pid, int toggle, bool ioc) {
    memset(td, 0, sizeof *td);
    td->next = 1;
    td->alt_next = 1;
    td->token = (len << 16) | (ioc ? 1u << 15 : 0) | 3u << 10 | (uint32_t)pid << 8 | TOK_ACTIVE |
                (toggle > 0 ? 1u << 31 : 0);
    uint64_t a = (uint64_t)buf;
    td->buf[0] = (uint32_t)a;
    for (int i = 1; i < 5; i++) td->buf[i] = (uint32_t)((a & ~0xFFFull) + (uint64_t)i * 4096);
    return 0;
}

/* tamamlanmayi bekle: 0 tamam, -1 zaman asimi, -2 hata/takilma. *got = alinan bayt */
static int td_wait(struct ehci_qh *qh, struct ehci_qtd *td, int n, const uint32_t *lens, int ms, uint32_t *got) {
    uint64_t end = pit_ticks() + (uint64_t)ms * pit_hz() / 1000 + 2;
    for (;;) {
        mb();
        uint32_t total = 0;
        bool done = true, err = false, shrt = false;
        for (int i = 0; i < n; i++) {
            uint32_t t = td[i].token;
            if (t & TOK_ACTIVE) { done = false; break; }
            if (t & (TOK_HALTED | TOK_ERRS)) { err = true; break; }
            uint32_t rem = (t >> 16) & 0x7FFF;
            total += lens[i] - rem;
            if (rem) { shrt = true; break; }
        }
        if (got) *got = total;
        if (err) return -2;
        if (done || shrt) {
            if (shrt) {                                     /* kalan qTD'leri pasiflestir */
                for (int i = 0; i < n; i++) td[i].token &= ~TOK_ACTIVE;
                qh->next_qtd = 1;
                qh->token &= ~TOK_ACTIVE;
                mb();
            }
            return 0;
        }
        if (pit_ticks() > end) return -1;
        for (int k = 0; k < 20; k++) io_wait();
    }
}

static void qh_start(struct ehci_qh *qh, struct ehci_qtd *first) {
    qh->next_qtd = phys(first);
    qh->alt_qtd = 1;
    mb();
}

/* ------------------------------------------------------------ aktarimlar (ortak arayuz) */
int ehci_control(struct usb_dev *d, uint8_t rtype, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *buf) {
    if (!d->present || len > 2048) return -1;
    struct usb_ep *ep = &d->ep[1];
    if (!ep->qh) return -1;
    struct ehci_qh *qh = ep->qh;
    struct ehci_qtd *td = ep->tds;
    uint8_t *setup = d->ctrl_buf, *data = d->ctrl_buf + 64;
    bool in = rtype & 0x80;
    setup[0] = rtype; setup[1] = req; setup[2] = (uint8_t)val; setup[3] = (uint8_t)(val >> 8);
    setup[4] = (uint8_t)idx; setup[5] = (uint8_t)(idx >> 8); setup[6] = (uint8_t)len; setup[7] = (uint8_t)(len >> 8);
    if (!in && len) memcpy(data, buf, len);
    uint32_t lens[3];
    int n = 0;
    td_fill(&td[n], setup, 8, 2, 0, false); lens[n++] = 8;
    if (len) { td_fill(&td[n], data, len, in ? 1 : 0, 1, false); lens[n++] = len; }
    td_fill(&td[n], data + 2048, 0, in && len ? 0 : 1, 1, true); lens[n++] = 0;
    for (int i = 0; i < n - 1; i++) td[i].next = phys(&td[i + 1]);
    /* veri asamasi kisa gelirse durum asamasina gec */
    if (len && in) td[1].alt_next = phys(&td[2]);
    qh->ch = (qh->ch & ~0x7Fu) | d->usb_addr;
    qh->token = 0;
    qh_start(qh, &td[0]);
    uint32_t got = 0;
    /* kisa veri: alt_next durumda devam eder; tamami icin son qTD'yi bekle */
    uint64_t end = pit_ticks() + pit_hz() + 2;
    int r = 0;
    for (;;) {
        mb();
        uint32_t t = td[n - 1].token;
        bool err = false;
        for (int i = 0; i < n; i++) if (td[i].token & (TOK_HALTED | TOK_ERRS)) err = true;
        if (err) { r = -2; break; }
        if (!(t & TOK_ACTIVE)) break;
        if (pit_ticks() > end) { r = -1; break; }
        for (int k = 0; k < 20; k++) io_wait();
    }
    if (r < 0) {
        for (int i = 0; i < n; i++) td[i].token &= ~TOK_ACTIVE;
        qh->next_qtd = 1;
        qh->token = 0;
        mb();
        return r;
    }
    if (len && in) {
        got = len - ((td[1].token >> 16) & 0x7FFF);
        memcpy(buf, data, got < len ? got : len);
    }
    return 0;
}

int ehci_bulk(struct usb_dev *d, int dci, void *buf, uint32_t len, uint32_t *actual) {
    if (!d->present) return -1;
    struct usb_ep *ep = &d->ep[dci];
    if (!ep->qh) return -1;
    bool in = ep->addr & 0x80;
    struct ehci_qtd *td = ep->tds;
    uint32_t lens[NTD];
    int n = 0;
    uint8_t *p = buf;
    uint32_t left = len;
    do {
        uint32_t c = left > TD_CHUNK ? TD_CHUNK : left;
        if (n >= NTD) return -1;
        td_fill(&td[n], p, c, in ? 1 : 0, -1, false);
        td[n].alt_next = phys(d->ehc->idle_td);
        lens[n++] = c;
        p += c;
        left -= c;
    } while (left);
    td[n - 1].token |= 1u << 15;
    for (int i = 0; i < n - 1; i++) td[i].next = phys(&td[i + 1]);
    qh_start(ep->qh, &td[0]);
    uint32_t got = 0;
    int r = td_wait(ep->qh, td, n, lens, 5000, &got);
    if (actual) *actual = got;
    if (r == -2) { ep->dead = true; return -4; }       /* takilma (STALL) */
    if (r == -1) {
        for (int i = 0; i < n; i++) td[i].token &= ~TOK_ACTIVE;
        ((struct ehci_qh *)ep->qh)->next_qtd = 1;
        return -1;
    }
    return 0;
}

static void intr_arm(struct usb_ep *ep) {
    struct ehci_qtd *td = ep->tds;
    td_fill(&td[0], ep->buf, (uint32_t)ep->len, 1, -1, true);
    qh_start(ep->qh, &td[0]);
}

int ehci_intr_start(struct usb_dev *d, int dci, int len, usb_intr_cb cb) {
    struct usb_ep *ep = &d->ep[dci];
    if (!ep->qh || len <= 0 || len > 1024) return -1;
    if (!ep->buf && !(ep->buf = usb_dma_page())) return -1;
    ep->len = len;
    ep->cb = cb;
    ep->dead = false;
    intr_arm(ep);
    return 0;
}

/* takilan uc nokta: QH ust katmanini sifirla (toggle 0) + CLEAR_FEATURE(ENDPOINT_HALT) */
int ehci_reset_ep(struct usb_dev *d, int dci) {
    struct usb_ep *ep = &d->ep[dci];
    if (!ep->qh) return -1;
    struct ehci_qh *qh = ep->qh;
    qh->next_qtd = 1;
    qh->alt_qtd = 1;
    qh->token = 0;
    mb();
    ep->dead = false;
    return ehci_control(d, 0x02, 1, 0, ep->addr, 0, 0);
}

/* ------------------------------------------------------------ numaralandirma */
static void utf16_ascii(const uint8_t *s, char *out, size_t max) {
    int blen = s[0];
    if (blen < 2 || s[1] != 3) return;
    size_t o = 0;
    for (int i = 2; i + 1 < blen && o + 1 < max; i += 2) {
        uint16_t ch = (uint16_t)(s[i] | s[i + 1] << 8);
        if (ch >= 32 && ch < 127) out[o++] = (char)ch;
    }
    if (o) out[o] = 0;
}

static const char *class_label(uint8_t cls) {
    switch (cls) {
    case 0x03: return "HID aygit";
    case 0x08: return "USB 2 depolama";
    case 0x09: return "USB 2 hub (desteklenmiyor)";
    case 0x0E: return "USB kamera";
    case 0x01: return "USB ses";
    default:   return "USB 2 aygit";
    }
}

static void add_info(int port, struct usb_dev_desc *dd, const char *product, uint8_t cls) {
    if (nedevs >= MAX_EHCI_DEVS) return;
    struct ehci_dev_info *info = &edevs[nedevs++];
    memset(info, 0, sizeof *info);
    info->present = true;
    info->port = port;
    info->vid = dd->vid;
    info->pid = dd->pid;
    strlcpy(info->product, product, sizeof info->product);
    strlcpy(info->kind, class_label(cls), sizeof info->kind);
}

/* sifirlanmis yuksek hizli kok kapidaki aygiti surucuye bagla */
static struct usb_dev *enumerate(struct ehci *h, int port) {
    struct usb_dev *d = usb_dev_alloc();
    if (!d) return 0;
    d->hc_type = 1;
    d->ehc = h;
    d->present = true;
    d->port = port;
    d->speed = 3;
    d->usb_addr = 0;
    d->ctrl_buf = usb_dma_page();
    if (!d->ctrl_buf || !ep_setup(d, 1, 0, 64, 0)) { d->used = false; return 0; }
    struct usb_dev_desc dd;
    memset(&dd, 0, sizeof dd);
    if (ehci_control(d, 0x80, 6, 0x0100, 0, 8, &dd) < 0) goto fail;
    int addr = h->next_addr++;
    if (h->next_addr > 127) h->next_addr = 1;
    if (ehci_control(d, 0x00, 5, (uint16_t)addr, 0, 0, 0) < 0) goto fail;
    usb_delay_ms(3);
    d->usb_addr = (uint8_t)addr;
    struct ehci_qh *q0 = d->ep[1].qh;
    q0->ch = (q0->ch & ~(0x7FFu << 16)) | (uint32_t)(dd.mps0 ? dd.mps0 : 64) << 16;
    if (ehci_control(d, 0x80, 6, 0x0100, 0, 18, &dd) < 0) goto fail;
    d->vid = dd.vid;
    d->pid = dd.pid;
    ksnprintf(d->product, sizeof d->product, "USB 2.0 %04x:%04x", dd.vid, dd.pid);
    if (dd.i_product) {
        uint8_t s[128];
        memset(s, 0, sizeof s);
        if (ehci_control(d, 0x80, 6, (uint16_t)(0x0300 | dd.i_product), 0x0409, 128, s) == 0) utf16_ascii(s, d->product, sizeof d->product);
    }
    uint8_t hdr[9];
    if (ehci_control(d, 0x80, 6, 0x0200, 0, 9, hdr) < 0) goto fail;
    int total = hdr[2] | hdr[3] << 8;
    if (total < 9 || total > 1024) total = 9;
    uint8_t *cfg = kmalloc((size_t)total);
    if (!cfg || ehci_control(d, 0x80, 6, 0x0200, 0, (uint16_t)total, cfg) < 0) { kfree(cfg); goto fail; }
    uint8_t cls = dd.cls;
    /* desteklenen arayuzlerin uc noktalari */
    bool usable = false;
    const uint8_t *cur = 0;
    for (int o = 0; o + 2 <= total && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) {
            const struct usb_if_desc *f = (const struct usb_if_desc *)(cfg + o);
            if (!cls) cls = f->cls;
            cur = f->alt == 0 && (f->cls == 3 || (f->cls == 8 && f->sub == 6 && f->proto == 0x50) || (f->cls == 0xE0 && f->sub == 1 && f->proto == 1)) ? cfg + o : 0;
            continue;
        }
        if (cfg[o + 1] != 5 || !cur) continue;
        const struct usb_ep_desc *e = (const struct usb_ep_desc *)(cfg + o);
        int tt = e->attr & 3;
        if (tt != 2 && tt != 3) continue;
        if (ep_setup(d, usb_dci(e->addr), e->addr, e->mps & 0x7FF, tt)) usable = true;
    }
    if (!usable) {
        add_info(port, &dd, d->product, cls);           /* yalnizca listede gorunur */
        kprintf("[ehci] port %d: %s (%s) - surucu yok\n", port, d->product, class_label(cls));
        kfree(cfg);
        d->present = false;
        d->used = false;
        return 0;
    }
    if (ehci_control(d, 0x00, 9, ((struct usb_cfg_desc *)cfg)->value, 0, 0, 0) < 0) { kfree(cfg); goto fail; }
    usb_attach_classes(d, cfg, total);
    kfree(cfg);
    kprintf("[ehci] port %d: %s -> %s\n", port, d->product, d->driver[0] ? d->driver : "surucu yok");
    return d;
fail:
    kprintf("[ehci] port %d: aygit yanit vermedi\n", port);
    for (int i = 0; i < USB_MAX_EP; i++)
        if (d->ep[i].qh) { list_unlink(h->async_head, d->ep[i].qh); list_unlink(h->intr_head, d->ep[i].qh); }
    d->present = false;
    d->used = false;
    return 0;
}

/* kapiyi sifirla; yuksek hiz ise aygiti numaralandir, degilse eslikciye birak */
static struct usb_dev *port_attach(struct ehci *h, int p) {
    volatile uint8_t *op = h->op;
    int reg = 0x44 + p * 4;
    uint32_t sc = er32(op, reg);
    if (!(sc & 1u)) return 0;
    if (((sc >> 10) & 3u) == 1u) { ew32(op, reg, (sc & ~0x2Au) | (1u << 13)); return 0; }   /* dusuk hiz */
    ew32(op, reg, (sc & ~(0x2Au | 4u)) | (1u << 8));
    usb_delay_ms(50);
    ew32(op, reg, er32(op, reg) & ~(0x2Au | (1u << 8)));
    for (int i = 0; i < 20 && (er32(op, reg) & (1u << 8)); i++) usb_delay_ms(1);
    usb_delay_ms(10);
    sc = er32(op, reg);
    if (!(sc & 4u)) { ew32(op, reg, (sc & ~0x2Au) | (1u << 13)); return 0; }                 /* tam hiz */
    struct usb_dev *d = enumerate(h, p + 1);
    h->port_dev[p] = d;
    return d;
}

static void port_detach(struct ehci *h, int p) {
    struct usb_dev *d = h->port_dev[p];
    h->port_dev[p] = 0;
    for (int i = 0; i < nedevs; i++) if (edevs[i].port == p + 1) edevs[i].present = false;
    if (!d || !d->present) return;
    d->present = false;
    for (int i = 0; i < USB_MAX_EP; i++)
        if (d->ep[i].qh) { list_unlink(h->async_head, d->ep[i].qh); list_unlink(h->intr_head, d->ep[i].qh); d->ep[i].cb = 0; }
    kprintf("[ehci] %s cikarildi\n", d->product);
    char b[96];
    ksnprintf(b, sizeof b, "%s çıkarıldı.", d->product);
    wm_notify("USB aygıtı çıkarıldı", b, d->cls == 8 ? ICON_DISK : -1);
    usb_bt_gone(d);
    if (d->cls == 8) usb_msc_gone(d);
    else d->used = false;
}

/* usb gorevi: kesme uc noktalari ve kapi degisiklikleri */
void ehci_poll(void) {
    for (int c = 0; c < nhc; c++) {
        struct ehci *h = &hcs[c];
        for (int p = 0; p < h->nports && p < 16; p++) {
            int reg = 0x44 + p * 4;
            uint32_t sc = er32(h->op, reg);
            if (!(sc & 2u)) continue;                       /* baglanti degisikligi yok */
            ew32(h->op, reg, (sc & ~0x2Au) | 2u);           /* temizle */
            if ((sc & 1u) && !h->port_dev[p]) {
                usb_delay_ms(100);
                struct usb_dev *d = port_attach(h, p);
                if (d) usb_notify_attach(d);
            } else if (!(sc & 1u)) port_detach(h, p);
        }
    }
    for (int i = 0; i < USB_MAX_DEV; i++) {
        struct usb_dev *d = usb_get(i);
        if (!d || !d->present || d->hc_type != 1) continue;
        for (int k = 2; k < USB_MAX_EP; k++) {
            struct usb_ep *ep = &d->ep[k];
            if (!ep->cb || !ep->tds || ep->dead) continue;
            struct ehci_qtd *td = ep->tds;
            uint32_t t = td[0].token;
            if (t & TOK_ACTIVE) continue;
            if (t & (TOK_HALTED | TOK_ERRS)) { ep->dead = true; continue; }
            int got = ep->len - (int)((t >> 16) & 0x7FFF);
            if (got > 0) ep->cb(d, k, ep->buf, got);
            intr_arm(ep);
        }
    }
}

/* ------------------------------------------------------------ denetleyici */
static void ehci_init_one(struct pci_dev *pd) {
    if (nhc >= 4) return;
    uint32_t bar0 = pci_bar(pd, 0);
    if (bar0 & 1u) return;
    uint64_t base = bar0 & ~0xFULL;
    if ((bar0 & 6u) == 4u) base |= (uint64_t)pci_bar(pd, 1) << 32;
    if (!base || base >= 0x100000000ULL) return;
    pci_enable_bus_master(pd);

    volatile uint8_t *cap = (volatile uint8_t *)base;
    volatile uint8_t *op = cap + cap[0];
    uint32_t hcsparams = er32(cap, 0x04), hccparams = er32(cap, 0x08);

    uint8_t eecp = (uint8_t)((hccparams >> 8) & 0xFF);
    for (int hop = 0; eecp >= 0x40 && hop < 8; hop++) {
        uint32_t leg = pci_read(pd->bus, pd->dev, pd->fn, eecp);
        if ((leg & 0xFFu) == 1u) {
            /* BIOS bu denetleyiciyi kullaniyorsa (USB klavye/fare oykunmesi) dokunma:
             * devralirsak xHCI'siz eski makinelerde klavye ve fare tamamen olurdu. */
            if (leg & (1u << 16)) {
                kprintf("[ehci] %02x:%02x.%d BIOS kullaniyor (USB oykunmesi) - dokunulmadi\n", pd->bus, pd->dev, pd->fn);
                return;
            }
            pci_write(pd->bus, pd->dev, pd->fn, eecp, leg | (1u << 24));
            pci_write(pd->bus, pd->dev, pd->fn, eecp + 4, 0);   /* SMI kapat */
            break;
        }
        eecp = (uint8_t)((leg >> 8) & 0xFF);
    }
    /* durdur + sifirla */
    ew32(op, 0x00, er32(op, 0x00) & ~1u);
    for (int i = 0; i < 100 && !(er32(op, 0x04) & (1u << 12)); i++) pit_sleep_ms(1);
    ew32(op, 0x00, 2u);
    for (int i = 0; i < 200 && (er32(op, 0x00) & 2u); i++) pit_sleep_ms(1);

    struct ehci *h = &hcs[nhc];
    memset(h, 0, sizeof *h);
    h->op = op;
    h->nports = (int)(hcsparams & 0xFu);
    h->next_addr = 1;
    uint8_t *pg = usb_dma_page();                       /* asenkron bas + periyodik bas + bos qTD */
    h->frames = usb_dma_page();
    if (!pg || !h->frames) return;
    h->async_head = (struct ehci_qh *)pg;
    h->intr_head = (struct ehci_qh *)(pg + 128);
    h->idle_td = (struct ehci_qtd *)(pg + 256);
    h->async_head->horiz = phys(h->async_head) | 2u;
    h->async_head->ch = 1u << 15 | 2u << 12;            /* H: geri kazanim listesi basi */
    h->async_head->next_qtd = h->async_head->alt_qtd = 1;
    h->async_head->token = TOK_HALTED;
    h->intr_head->horiz = 1;
    h->intr_head->ch = 2u << 12;
    h->intr_head->caps = 1u << 30;                      /* S-mask 0: hic calismaz, yalnizca zincir basi */
    h->intr_head->next_qtd = h->intr_head->alt_qtd = 1;
    h->idle_td->next = h->idle_td->alt_next = 1;
    for (int i = 0; i < 1024; i++) h->frames[i] = phys(h->intr_head) | 2u;

    if (hccparams & 1u) ew32(op, 0x10, 0);              /* CTRLDSSEGMENT: ilk 4 GB */
    ew32(op, 0x08, 0);                                  /* kesmeler kapali: yoklama */
    ew32(op, 0x04, 0x3Fu);
    ew32(op, 0x14, phys(h->frames));                    /* PERIODICLISTBASE */
    ew32(op, 0x18, phys(h->async_head));                /* ASYNCLISTADDR */
    ew32(op, 0x0C, 0);                                  /* FRINDEX */
    ew32(op, 0x00, (8u << 16) | (1u << 5) | (1u << 4) | 1u);   /* calis + asenkron + periyodik */
    ew32(op, 0x40, 1u);                                 /* CONFIGFLAG: kapilar EHCI'de */
    nhc++;
    present = true;
    if (hcsparams & 0x10u)
        for (int p = 0; p < h->nports; p++) ew32(op, 0x44 + p * 4, (er32(op, 0x44 + p * 4) & ~0x2Au) | (1u << 12));
    pit_sleep_ms(30);
    for (int p = 0; p < h->nports && p < 16; p++) {
        uint32_t sc = er32(op, 0x44 + p * 4);
        ew32(op, 0x44 + p * 4, (sc & ~0x2Au) | 2u);      /* acilistaki degisiklik bitini temizle */
        if (sc & 1u) port_attach(h, p);
    }
}

void ehci_init(void) {
    struct pci_dev pd;
    for (int n = 0; pci_find(-1, -1, 0x0C, 0x03, n, &pd); n++)
        if (pd.prog_if == 0x20) ehci_init_one(&pd);
}
