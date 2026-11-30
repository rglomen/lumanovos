/* =============================================================================
 *  xHCI (USB 3) denetleyici surucusu + USB aygit numaralandirma
 *
 *  - BIOS'tan sahiplik devralinir (USB Legacy Support). Bundan sonra BIOS'un
 *    USB->PS/2 oykunmesi durur; klavye/fare usb_hid.c'den gelir.
 *  - Intel 7/8 serisi yonga setlerinde portlar EHCI'den xHCI'ye yonlendirilir.
 *  - Komut halkasi, tek bolumlu olay halkasi, aygit basina uc nokta halkalari
 *    (256 TRB, sonda baglanti TRB'si).
 *  - Kesme kullanilmaz: olay halkasi yoklanir (usb_poll).
 *  - Kok portlara ve hub arkasina (4 kademe, TT) takili aygitlar desteklenir.
 * ============================================================================= */
#include "usb.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "task.h"
#include "wm.h"
#include "gfx.h"
#include "blk.h"

enum {
    TRB_NORMAL = 1, TRB_SETUP = 2, TRB_DATA = 3, TRB_STATUS = 4, TRB_LINK = 6,
    TRB_ENABLE_SLOT = 9, TRB_DISABLE_SLOT = 10, TRB_ADDRESS = 11, TRB_CONFIG_EP = 12,
    TRB_EVAL_CTX = 13, TRB_RESET_EP = 14, TRB_SET_DEQ = 16,
    EV_TRANSFER = 32, EV_COMMAND = 33, EV_PORT = 34,
};
#define CC_SUCCESS 1
#define CC_SHORT   13
#define CC_STALL   6

#define PORT_CCS  (1u << 0)
#define PORT_PED  (1u << 1)
#define PORT_PR   (1u << 4)
#define PORT_PRC  (1u << 21)
#define PORT_CHG  0x00FE0000u
#define PORT_KEEP (~(PORT_PED | PORT_PR | PORT_CHG | 0x80000000u))

struct xhci {
    volatile uint8_t *cap, *op, *rt, *db;
    int max_slots, max_ports, csz;
    uint64_t *dcbaa;
    struct usb_ring cmd;
    uint32_t *evt, evt_idx, evt_cycle;
    uint64_t *erst;
    volatile bool cmd_done;
    volatile uint8_t cmd_code, cmd_slot;
    struct usb_dev *slots[256];
    volatile uint32_t port_change;
    uint16_t vendor, device;
};

static struct xhci hcs[2];
static int nhc;
static struct usb_dev devs[USB_MAX_DEV];
static int usb_chan;
static bool booted;                         /* acilis numaralandirmasi bitti */

static inline uint32_t r32(volatile uint8_t *b, int o) { return *(volatile uint32_t *)(b + o); }
static inline void w32(volatile uint8_t *b, int o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline void w64(volatile uint8_t *b, int o, uint64_t v) { w32(b, o, (uint32_t)v); w32(b, o + 4, (uint32_t)(v >> 32)); }
static inline uint64_t irq_save(void) { uint64_t f; __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(uint64_t f) { if (f & 0x200) __asm__ volatile("sti" ::: "memory"); }

void *usb_dma_page(void) {
    void *p = pmm_alloc_page();
    if (p) memset(p, 0, PAGE_SIZE);
    return p;
}

void usb_delay_ms(int ms) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0" : "=r"(f));
    if (sched_running() && (f & 0x200)) { task_sleep_ms((uint64_t)ms); return; }
    if (f & 0x200) { pit_sleep_ms((uint64_t)ms); return; }
    for (int i = 0; i < ms * 1000; i++) io_wait();          /* kesmeler kapali: ~1 us/port */
}

int usb_dci(uint8_t ep_addr) { return (ep_addr & 0x0F) * 2 + ((ep_addr & 0x80) ? 1 : 0); }
int usb_count(void) { int n = 0; for (int i = 0; i < USB_MAX_DEV; i++) n += devs[i].used; return n; }
struct usb_dev *usb_get(int i) {
    for (int k = 0; k < USB_MAX_DEV; k++) if (devs[k].used && i-- == 0) return &devs[k];
    return 0;
}

/* ------------------------------------------------------------ halkalar */
static void ring_init(struct usb_ring *r) {
    r->trb = usb_dma_page();
    r->idx = 0;
    r->cycle = 1;
    uint32_t *l = r->trb + 255 * 4;
    uint64_t a = (uint64_t)r->trb;
    l[0] = (uint32_t)a;
    l[1] = (uint32_t)(a >> 32);
    l[3] = (TRB_LINK << 10) | (1u << 1);                    /* Toggle Cycle */
}

/* n TRB'lik bir TD bolunmesin: sona sigmiyorsa simdi basa sar */
static void ring_reserve(struct usb_ring *r, int n) {
    if (r->idx + (uint32_t)n <= 255) return;
    uint32_t *l = r->trb + r->idx * 4;
    uint64_t a = (uint64_t)r->trb;
    l[0] = (uint32_t)a;
    l[1] = (uint32_t)(a >> 32);
    l[2] = 0;
    __asm__ volatile("" ::: "memory");
    l[3] = (TRB_LINK << 10) | (1u << 1) | r->cycle;
    r->cycle ^= 1;
    r->idx = 0;
}

static uint64_t ring_push(struct usb_ring *r, uint32_t p0, uint32_t p1, uint32_t st, uint32_t ctl) {
    uint32_t *t = r->trb + r->idx * 4;
    t[0] = p0;
    t[1] = p1;
    t[2] = st;
    __asm__ volatile("" ::: "memory");
    t[3] = ctl | r->cycle;
    uint64_t a = (uint64_t)t;
    if (++r->idx == 255) {
        uint32_t *l = r->trb + 255 * 4;
        l[3] = (l[3] & ~1u) | r->cycle;
        r->cycle ^= 1;
        r->idx = 0;
    }
    return a;
}

static uint64_t ring_ptr(struct usb_ring *r) { return (uint64_t)(r->trb + r->idx * 4); }

/* ------------------------------------------------------------ olaylar */
static void handle_event(struct xhci *h, uint32_t *e) {
    int type = (e[3] >> 10) & 0x3F;
    uint8_t code = (uint8_t)(e[2] >> 24);
    if (type == EV_COMMAND) {
        h->cmd_code = code;
        h->cmd_slot = (uint8_t)(e[3] >> 24);
        h->cmd_done = true;
    } else if (type == EV_TRANSFER) {
        int slot = e[3] >> 24, dci = (e[3] >> 16) & 0x1F;
        struct usb_dev *d = h->slots[slot];
        if (!d) return;
        struct usb_ep *ep = &d->ep[dci];
        uint64_t trb = e[0] | (uint64_t)e[1] << 32;
        ep->residue = e[2] & 0xFFFFFF;
        if (ep->cb) {
            if ((code == CC_SUCCESS || code == CC_SHORT) && d->present) {
                ep->cb(d, dci, ep->buf, ep->len - (int)ep->residue);
                ring_push(&ep->ring, (uint32_t)(uint64_t)ep->buf, (uint32_t)((uint64_t)ep->buf >> 32),
                          (uint32_t)ep->len, (TRB_NORMAL << 10) | (1u << 5) | (1u << 2));
                w32(h->db, slot * 4, (uint32_t)dci);
            } else {
                ep->dead = true;                            /* usb gorevi kurtarir */
            }
            return;
        }
        /* senkron aktarim: TD'nin son TRB'si ya da hata gelince biter */
        if (trb == ep->wait_trb || (code != CC_SUCCESS && code != CC_SHORT)) {
            ep->code = code;
            ep->done = true;
        }
    } else if (type == EV_PORT) {
        int port = (int)(e[0] >> 24);
        if (port >= 1 && port <= 32) h->port_change |= 1u << (port - 1);
    }
}

void usb_poll(void) {
    uint64_t f = irq_save();
    for (int i = 0; i < nhc; i++) {
        struct xhci *h = &hcs[i];
        bool any = false;
        for (;;) {
            uint32_t *t = h->evt + h->evt_idx * 4;
            if ((t[3] & 1) != h->evt_cycle) break;
            uint32_t e[4] = {t[0], t[1], t[2], t[3]};
            if (++h->evt_idx == 256) { h->evt_idx = 0; h->evt_cycle ^= 1; }
            handle_event(h, e);
            any = true;
        }
        if (any) w64(h->rt, 0x20 + 0x18, (uint64_t)(h->evt + h->evt_idx * 4) | (1u << 3));
    }
    irq_restore(f);
}

static int wait_flag(volatile bool *flag, int ms) {
    for (long i = 0; i < (long)ms * 1000; i++) {
        usb_poll();
        if (*flag) return 0;
        io_wait();
    }
    return -1;
}

static int command(struct xhci *h, uint64_t param, uint32_t ctl, int *slot) {
    h->cmd_done = false;
    ring_push(&h->cmd, (uint32_t)param, (uint32_t)(param >> 32), 0, ctl);
    w32(h->db, 0, 0);
    if (wait_flag(&h->cmd_done, 2000) < 0) return -1;
    if (slot) *slot = h->cmd_slot;
    return h->cmd_code == CC_SUCCESS ? 0 : -(int)h->cmd_code;
}

/* ------------------------------------------------------------ aktarimlar */
int usb_control(struct usb_dev *d, uint8_t rtype, uint8_t req, uint16_t val, uint16_t idx,
                uint16_t len, void *buf) {
    if (d->hc_type == 1) return ehci_control(d, rtype, req, val, idx, len, buf);
    if (!d->present || len > PAGE_SIZE) return -1;
    struct usb_ep *ep = &d->ep[1];
    bool in = rtype & 0x80;
    if (!in && len) memcpy(d->ctrl_buf, buf, len);
    ring_reserve(&ep->ring, 3);
    uint32_t trt = len ? (in ? 3u : 2u) : 0u;
    ring_push(&ep->ring, rtype | (uint32_t)req << 8 | (uint32_t)val << 16, idx | (uint32_t)len << 16, 8,
              (TRB_SETUP << 10) | (1u << 6) | (trt << 16));
    if (len) {
        uint64_t a = (uint64_t)d->ctrl_buf;
        ring_push(&ep->ring, (uint32_t)a, (uint32_t)(a >> 32), len, (TRB_DATA << 10) | (in ? 1u << 16 : 0));
    }
    ep->done = false;
    ep->wait_trb = ring_push(&ep->ring, 0, 0, 0, (TRB_STATUS << 10) | (1u << 5) | (len && in ? 0 : 1u << 16));
    w32(d->hc->db, d->slot * 4, 1);
    if (wait_flag(&ep->done, 1000) < 0) return -1;
    if (ep->code != CC_SUCCESS && ep->code != CC_SHORT) return -(int)ep->code;
    if (in && len) memcpy(buf, d->ctrl_buf, len);
    return 0;
}

int usb_bulk(struct usb_dev *d, int dci, void *buf, uint32_t len, uint32_t *actual) {
    if (d->hc_type == 1) return ehci_bulk(d, dci, buf, len, actual);
    if (!d->present) return -1;
    struct usb_ep *ep = &d->ep[dci];
    uint64_t a = (uint64_t)buf;
    ep->done = false;
    ep->wait_trb = ring_push(&ep->ring, (uint32_t)a, (uint32_t)(a >> 32), len,
                             (TRB_NORMAL << 10) | (1u << 5) | (1u << 2));
    w32(d->hc->db, d->slot * 4, (uint32_t)dci);
    if (wait_flag(&ep->done, 5000) < 0) return -1;
    if (actual) *actual = len - ep->residue;
    if (ep->code == CC_SUCCESS || ep->code == CC_SHORT) return 0;
    return -(int)ep->code;
}

int usb_intr_start(struct usb_dev *d, int dci, int len, usb_intr_cb cb) {
    if (d->hc_type == 1) return ehci_intr_start(d, dci, len, cb);
    struct usb_ep *ep = &d->ep[dci];
    if (!ep->ring.trb || len <= 0 || (uint64_t)len > PAGE_SIZE) return -1;
    if (!ep->buf && !(ep->buf = usb_dma_page())) return -1;
    ep->len = len;
    ep->cb = cb;
    ep->dead = false;
    uint64_t a = (uint64_t)ep->buf;
    ring_push(&ep->ring, (uint32_t)a, (uint32_t)(a >> 32), (uint32_t)len, (TRB_NORMAL << 10) | (1u << 5) | (1u << 2));
    w32(d->hc->db, d->slot * 4, (uint32_t)dci);
    return 0;
}

/* takilan (STALL) uc noktayi kurtar: Reset Endpoint + Set TR Dequeue + CLEAR_FEATURE */
int usb_reset_ep(struct usb_dev *d, int dci) {
    if (d->hc_type == 1) return ehci_reset_ep(d, dci);
    struct xhci *h = d->hc;
    struct usb_ep *ep = &d->ep[dci];
    command(h, 0, (TRB_RESET_EP << 10) | (uint32_t)dci << 16 | (uint32_t)d->slot << 24, 0);
    command(h, ring_ptr(&ep->ring) | ep->ring.cycle, (TRB_SET_DEQ << 10) | (uint32_t)dci << 16 | (uint32_t)d->slot << 24, 0);
    return usb_control(d, 0x02, 1, 0, ep->addr, 0, 0);
}

/* ------------------------------------------------------------ numaralandirma */
static uint32_t *ctx(struct usb_dev *d, int i) { return (uint32_t *)(d->in_ctx + i * d->hc->csz); }

static int ep_interval(int speed, int binterval, bool periodic) {
    if (!periodic) return 0;
    if (speed >= 3) {                       /* HS/SS: 2^(b-1) x 125 us */
        int v = binterval - 1;
        return v < 0 ? 0 : v > 15 ? 15 : v;
    }
    int v = 3;                              /* FS/LS: ms -> 125 us birimli us */
    while (v < 10 && (1 << (v + 1)) <= binterval * 8) v++;
    return v;
}

static void read_string(struct usb_dev *d, int idx, char *out, size_t n) {
    uint8_t b[256];
    out[0] = '\0';
    if (!idx || usb_control(d, 0x80, 6, (uint16_t)(0x0300 | idx), 0x0409, 255, b) < 0) return;
    size_t k = 0;
    for (int i = 2; i + 1 < b[0] && k < n - 1; i += 2) {
        uint16_t c = b[i] | (uint16_t)b[i + 1] << 8;
        out[k++] = c >= 32 && c < 127 ? (char)c : '?';
    }
    out[k] = '\0';
    while (k && out[k - 1] == ' ') out[--k] = '\0';
}

static bool supported_if(struct usb_if_desc *f) {
    return f->cls == 3 || f->cls == 9 || (f->cls == 8 && f->sub == 6 && f->proto == 0x50) || (f->cls == 0xE0 && f->sub == 1 && f->proto == 1);
}

static void slot_ctx(struct usb_dev *d, uint32_t *s, int entries) {
    s[0] = d->route | (uint32_t)d->speed << 20 | (uint32_t)entries << 27 | (d->is_hub ? 1u << 26 : 0);
    s[1] = (uint32_t)d->port << 16 | (uint32_t)d->hub_ports << 24;
    s[2] = (uint32_t)d->tt_slot | (uint32_t)d->tt_port << 8;
}

static bool hub_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int len);

static void configure(struct usb_dev *d, uint8_t *cfg, int len) {
    struct usb_cfg_desc *c = (struct usb_cfg_desc *)cfg;
    memset(d->in_ctx, 0, PAGE_SIZE);
    uint32_t add = 1;
    int max_dci = 1;
    struct usb_if_desc *cur = 0;
    for (int o = 0; o + 2 <= len && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) {
            struct usb_if_desc *f = (struct usb_if_desc *)(cfg + o);
            cur = f->alt == 0 && supported_if(f) ? f : 0;
            continue;
        }
        if (cfg[o + 1] != 5 || !cur) continue;
        struct usb_ep_desc *e = (struct usb_ep_desc *)(cfg + o);
        int tt = e->attr & 3;
        bool in = e->addr & 0x80;
        if (tt != 2 && tt != 3) continue;
        if (cur->cls != 8 && !(tt == 3 && in)) continue;
        int dci = usb_dci(e->addr);
        struct usb_ep *ep = &d->ep[dci];
        if (!ep->ring.trb) ring_init(&ep->ring);
        ep->type = (uint8_t)(tt == 2 ? (in ? 6 : 2) : (in ? 7 : 3));
        ep->mps = e->mps & 0x7FF;
        ep->addr = e->addr;
        uint32_t *x = ctx(d, dci + 1);
        uint64_t ra = (uint64_t)ep->ring.trb;
        x[0] = (uint32_t)ep_interval(d->speed, e->interval, tt == 3) << 16;
        x[1] = (3u << 1) | (uint32_t)ep->type << 3 | (uint32_t)ep->mps << 16;
        x[2] = (uint32_t)ra | 1;
        x[3] = (uint32_t)(ra >> 32);
        x[4] = tt == 3 ? (ep->mps | (uint32_t)ep->mps << 16) : 3072;
        add |= 1u << dci;
        if (dci > max_dci) max_dci = dci;
    }
    d->max_dci = max_dci;
    if (add != 1) {
        ctx(d, 0)[1] = add;
        slot_ctx(d, ctx(d, 1), max_dci);
        if (command(d->hc, (uint64_t)d->in_ctx, (TRB_CONFIG_EP << 10) | (uint32_t)d->slot << 24, 0) < 0) {
            kprintf("[usb] %s: uc noktalar yapilandirilamadi\n", d->product);
            return;
        }
    }
    if (usb_control(d, 0x00, 9, c->value, 0, 0, 0) < 0) return;     /* SET_CONFIGURATION */
    usb_attach_classes(d, cfg, len);
}

void usb_attach_classes(struct usb_dev *d, const uint8_t *cfg, int len) {
    for (int o = 0; o + 2 <= len && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] != 4) continue;
        struct usb_if_desc *f = (struct usb_if_desc *)(cfg + o);
        if (f->alt || !supported_if(f)) continue;
        bool ok = f->cls == 3 ? usb_hid_attach(d, f, cfg, len)
                : f->cls == 0xE0 ? usb_bt_attach(d, f, cfg, len)
                : f->cls == 9 ? (d->hc_type == 0 && hub_attach(d, f, cfg, len))
                              : usb_msc_attach(d, f, cfg, len);
        if (ok && !d->cls) { d->cls = f->cls; d->sub = f->sub; d->proto = f->proto; }
    }
}

static struct usb_dev *dev_alloc(void);
static void notify_attach(struct usb_dev *d);
struct usb_dev *usb_dev_alloc(void) { return dev_alloc(); }
void usb_notify_attach(struct usb_dev *d) { notify_attach(d); }

static struct usb_dev *dev_alloc(void) {
    for (int i = 0; i < USB_MAX_DEV; i++)
        if (!devs[i].used) { memset(&devs[i], 0, sizeof devs[i]); devs[i].used = true; return &devs[i]; }
    return 0;
}

static void port_clear_changes(struct xhci *h, int port) {
    volatile uint8_t *pr = h->op + 0x400 + (port - 1) * 0x10;
    uint32_t sc = r32(pr, 0);
    w32(pr, 0, (sc & PORT_KEEP) | (sc & PORT_CHG));
}

static const char *speed_name(int s) {
    return s == 4 ? "5 Gbit" : s == 3 ? "480 Mbit" : s == 2 ? "1.5 Mbit" : "12 Mbit";
}

/* Port etkinlestirilmis bir aygiti adresle, tanimlayicilarini oku, yapilandir.
 * parent = hub (kok port icin 0), pport = hub'daki port */
static struct usb_dev *enumerate(struct xhci *h, int speed, int root, struct usb_dev *parent, int pport) {
    int slot;
    if (command(h, 0, TRB_ENABLE_SLOT << 10, &slot) < 0 || slot <= 0) return 0;
    struct usb_dev *d = dev_alloc();
    if (!d) return 0;
    d->hc = h;
    d->slot = slot;
    d->port = root;
    d->speed = speed;
    d->parent = parent;
    d->parent_port = pport;
    if (parent) {
        d->depth = parent->depth + 1;
        d->route = parent->route | (uint32_t)(pport > 15 ? 15 : pport) << (4 * parent->depth);
        if (speed <= 2 && parent->speed == 3) { d->tt_slot = parent->slot; d->tt_port = pport; }
        else { d->tt_slot = parent->tt_slot; d->tt_port = parent->tt_port; }
    }
    d->present = true;
    d->dev_ctx = usb_dma_page();
    d->in_ctx = usb_dma_page();
    d->ctrl_buf = usb_dma_page();
    if (!d->dev_ctx || !d->in_ctx || !d->ctrl_buf) { d->used = false; return 0; }
    h->dcbaa[slot] = (uint64_t)d->dev_ctx;
    h->slots[slot] = d;
    ring_init(&d->ep[1].ring);
    d->ep[1].type = 4;

    int mps0 = speed == 4 ? 512 : speed == 3 ? 64 : 8;
    ctx(d, 0)[1] = 3;                               /* A0 (slot) + A1 (EP0) */
    slot_ctx(d, ctx(d, 1), 1);
    uint32_t *e0 = ctx(d, 2);
    uint64_t ra = (uint64_t)d->ep[1].ring.trb;
    e0[1] = (3u << 1) | (4u << 3) | (uint32_t)mps0 << 16;
    e0[2] = (uint32_t)ra | 1;
    e0[3] = (uint32_t)(ra >> 32);
    e0[4] = 8;
    if (command(h, (uint64_t)d->in_ctx, (TRB_ADDRESS << 10) | (uint32_t)slot << 24, 0) < 0) {
        kprintf("[usb] port %d.%d: adres atanamadi\n", root, pport);
        d->present = false;
        h->slots[slot] = 0;
        d->used = false;
        return 0;
    }
    usb_delay_ms(5);

    struct usb_dev_desc dd;
    if (usb_control(d, 0x80, 6, 0x0100, 0, 8, &dd) < 0) goto fail;
    int real = speed == 4 ? 1 << dd.mps0 : dd.mps0;
    if (real && real != mps0) {                     /* EP0 paket boyutunu duzelt */
        ctx(d, 0)[0] = 0;
        ctx(d, 0)[1] = 2;
        e0[1] = (3u << 1) | (4u << 3) | (uint32_t)real << 16;
        command(h, (uint64_t)d->in_ctx, (TRB_EVAL_CTX << 10) | (uint32_t)slot << 24, 0);
    }
    if (usb_control(d, 0x80, 6, 0x0100, 0, 18, &dd) < 0) goto fail;
    d->vid = dd.vid;
    d->pid = dd.pid;
    read_string(d, dd.i_product, d->product, sizeof d->product);
    if (!d->product[0]) ksnprintf(d->product, sizeof d->product, "USB aygit %04x:%04x", dd.vid, dd.pid);

    struct usb_cfg_desc cd;
    if (usb_control(d, 0x80, 6, 0x0200, 0, 9, &cd) < 0) goto fail;
    int tl = cd.total_len > 1024 ? 1024 : cd.total_len;
    uint8_t *cfg = kmalloc((size_t)tl);
    if (!cfg) goto fail;
    if (usb_control(d, 0x80, 6, 0x0200, 0, (uint16_t)tl, cfg) == 0) configure(d, cfg, tl);
    kfree(cfg);
    if (parent) kprintf("[usb] port %d.%d: ", root, pport);
    else kprintf("[usb] port %d: ", root);
    kprintf("%s (%04x:%04x, %s) -> %s\n", d->product, d->vid, d->pid, speed_name(speed),
            d->driver[0] ? d->driver : "surucu yok");
    return d;
fail:
    kprintf("[usb] port %d.%d: tanimlayici okunamadi\n", root, pport);
    return d;
}

static struct usb_dev *port_attach(struct xhci *h, int port) {
    volatile uint8_t *pr = h->op + 0x400 + (port - 1) * 0x10;
    uint32_t sc = r32(pr, 0);
    if (!(sc & PORT_CCS)) return 0;
    if (!(sc & PORT_PED)) {                         /* USB 2 portu: sifirla */
        w32(pr, 0, (sc & PORT_KEEP) | PORT_PR);
        for (int i = 0; i < 100 && !(r32(pr, 0) & PORT_PRC); i++) usb_delay_ms(5);
        sc = r32(pr, 0);
        w32(pr, 0, (sc & PORT_KEEP) | PORT_PRC);
        usb_delay_ms(10);
        sc = r32(pr, 0);
        if (!(sc & PORT_PED)) return 0;
    }
    return enumerate(h, (sc >> 10) & 0xF, port, 0, 0);
}

static void notify_attach(struct usb_dev *d) {
    if (!d || d->is_hub) return;
    if (!booted && d->hc_type == 0) return;
    char b[96];
    ksnprintf(b, sizeof b, "%s (%s)", d->product, d->driver[0] ? d->driver : "sürücü yok");
    wm_notify("USB aygıtı takıldı", b, d->cls == 8 ? ICON_DISK : -1);
}

/* aygiti (hub ise altindakilerle birlikte) kaldir */
static void detach_dev(struct usb_dev *d) {
    if (!d->present) return;
    for (int i = 0; i < USB_MAX_DEV; i++)
        if (devs[i].used && devs[i].present && devs[i].parent == d) detach_dev(&devs[i]);
    struct xhci *h = d->hc;
    d->present = false;
    command(h, 0, (TRB_DISABLE_SLOT << 10) | (uint32_t)d->slot << 24, 0);
    h->slots[d->slot] = 0;
    h->dcbaa[d->slot] = 0;
    kprintf("[usb] %s cikarildi\n", d->product);
    if (!d->is_hub) {
        char b[96];
        ksnprintf(b, sizeof b, "%s çıkarıldı.", d->product);
        wm_notify("USB aygıtı çıkarıldı", b, d->cls == 8 ? ICON_DISK : -1);
    }
    usb_bt_gone(d);
    if (d->cls == 8) usb_msc_gone(d);               /* blk aygiti kayitli kalir */
    else d->used = false;
}

static void port_detach(struct xhci *h, int port) {
    for (int i = 0; i < USB_MAX_DEV; i++)
        if (devs[i].used && devs[i].present && devs[i].hc == h && !devs[i].parent && devs[i].port == port)
            detach_dev(&devs[i]);
}

/* ------------------------------------------------------------ hub */
static void hub_cb(struct usb_dev *d, int dci, uint8_t *data, int len) {
    (void)dci;
    for (int i = 0; i < len && i < 4; i++) d->hub_change |= (uint32_t)data[i] << (8 * i);
}

static void hub_port_check(struct usb_dev *hub, int p) {
    uint8_t st[4];
    if (usb_control(hub, 0xA3, 0, 0, (uint16_t)p, 4, st) < 0) return;
    uint16_t status = st[0] | st[1] << 8, change = st[2] | st[3] << 8;
    if (change & 1) usb_control(hub, 0x23, 1, 16, (uint16_t)p, 0, 0);      /* C_PORT_CONNECTION */
    struct usb_dev *child = 0;
    for (int i = 0; i < USB_MAX_DEV; i++)
        if (devs[i].used && devs[i].present && devs[i].parent == hub && devs[i].parent_port == p) child = &devs[i];
    if (!(status & 1)) { if (child) detach_dev(child); return; }
    if (child) return;
    usb_delay_ms(100);
    usb_control(hub, 0x23, 3, 4, (uint16_t)p, 0, 0);                       /* PORT_RESET */
    for (int i = 0; i < 50; i++) {
        usb_delay_ms(10);
        if (usb_control(hub, 0xA3, 0, 0, (uint16_t)p, 4, st) < 0) return;
        if ((st[2] | st[3] << 8) & 0x10) break;                             /* C_PORT_RESET */
    }
    usb_control(hub, 0x23, 1, 20, (uint16_t)p, 0, 0);
    status = st[0] | st[1] << 8;
    if (!(status & 2)) return;                                              /* etkin degil */
    usb_delay_ms(10);
    int speed = hub->speed == 4 ? 4 : (status & 0x200) ? 2 : (status & 0x400) ? 3 : 1;
    notify_attach(enumerate(hub->hc, speed, hub->port, hub, p));
}

static bool hub_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int len) {
    (void)ifd; (void)cfg; (void)len;
    int dci = 0;
    for (int k = 3; k < USB_MAX_EP; k += 2) if (d->ep[k].type == 7) { dci = k; break; }
    if (!dci || d->depth >= 4) return false;
    bool ss = d->speed == 4;
    uint8_t hd[12];
    if (usb_control(d, 0xA0, 6, ss ? 0x2A00 : 0x2900, 0, ss ? 12 : 9, hd) < 0) return false;
    if (ss) usb_control(d, 0x20, 12, (uint16_t)d->depth, 0, 0, 0);       /* SET_HUB_DEPTH */
    d->is_hub = true;
    d->hub_ports = hd[2] > 15 ? 15 : hd[2];
    memset(d->in_ctx, 0, PAGE_SIZE);                                        /* slot baglamini guncelle */
    ctx(d, 0)[1] = 1;
    slot_ctx(d, ctx(d, 1), d->max_dci);
    if (!ss) ctx(d, 1)[2] |= (uint32_t)((hd[3] >> 5) & 3) << 16;            /* TT dusunme suresi */
    command(d->hc, (uint64_t)d->in_ctx, (TRB_CONFIG_EP << 10) | (uint32_t)d->slot << 24, 0);
    for (int p = 1; p <= d->hub_ports; p++) usb_control(d, 0x23, 3, 8, (uint16_t)p, 0, 0);   /* PORT_POWER */
    usb_delay_ms(hd[5] * 2 + 50);
    strlcpy(d->driver, "hub", sizeof d->driver);
    for (int p = 1; p <= d->hub_ports; p++) hub_port_check(d, p);
    usb_intr_start(d, dci, 4, hub_cb);
    return true;
}

/* ------------------------------------------------------------ denetleyici */
static void hc_init(struct pci_dev *pd) {
    if (nhc >= (int)ARRAY_SIZE(hcs)) return;
    uint32_t bar0 = pci_bar(pd, 0);
    uint64_t base = bar0 & ~0xFULL;
    if ((bar0 & 6) == 4) base |= (uint64_t)pci_bar(pd, 1) << 32;
    if (!base || base >= 0x100000000ULL) { kprintf("[usb] xHCI MMIO 4 GB ustunde - atlandi\n"); return; }
    pci_enable_bus_master(pd);
    if (pd->vendor == 0x8086) {                     /* Intel: portlari xHCI'ye yonlendir */
        pci_write(pd->bus, pd->dev, pd->fn, 0xD8, pci_read(pd->bus, pd->dev, pd->fn, 0xDC));
        pci_write(pd->bus, pd->dev, pd->fn, 0xD0, pci_read(pd->bus, pd->dev, pd->fn, 0xD4));
    }
    struct xhci *h = &hcs[nhc];
    memset(h, 0, sizeof *h);
    h->vendor = pd->vendor;
    h->device = pd->device;
    h->cap = (volatile uint8_t *)base;
    h->op = h->cap + h->cap[0];
    h->rt = h->cap + (r32(h->cap, 0x18) & ~0x1Fu);
    h->db = h->cap + (r32(h->cap, 0x14) & ~0x3u);
    uint32_t hcs1 = r32(h->cap, 4), hcs2 = r32(h->cap, 8), hcc1 = r32(h->cap, 0x10);
    h->max_slots = (int)(hcs1 & 0xFF) > 32 ? 32 : (int)(hcs1 & 0xFF);
    h->max_ports = (int)(hcs1 >> 24) > 32 ? 32 : (int)(hcs1 >> 24);
    h->csz = (hcc1 & 4) ? 64 : 32;

    /* BIOS'tan sahipligi al */
    for (uint32_t off = (hcc1 >> 16) * 4; off;) {
        uint32_t v = r32(h->cap, (int)off);
        if ((v & 0xFF) == 1) {
            h->cap[off + 3] = 1;                                    /* OS sahibi */
            for (int i = 0; i < 200 && (r32(h->cap, (int)off) & (1u << 16)); i++) usb_delay_ms(5);
            uint32_t c = r32(h->cap, (int)off + 4);
            w32(h->cap, (int)off + 4, (c & ~(1u | 1u << 4 | 7u << 13)) | 7u << 29);   /* SMI'lari kapat */
        }
        uint32_t next = (v >> 8) & 0xFF;
        off = next ? off + next * 4 : 0;
    }

    w32(h->op, 0, r32(h->op, 0) & ~1u);                             /* dur */
    for (int i = 0; i < 100 && !(r32(h->op, 4) & 1); i++) usb_delay_ms(1);
    w32(h->op, 0, 2);                                               /* sifirla */
    for (int i = 0; i < 500 && ((r32(h->op, 0) & 2) || (r32(h->op, 4) & (1u << 11))); i++) usb_delay_ms(1);
    usb_delay_ms(5);

    w32(h->op, 0x38, (uint32_t)h->max_slots);
    h->dcbaa = usb_dma_page();
    uint32_t nsp = ((hcs2 >> 27) & 0x1F) | (((hcs2 >> 21) & 0x1F) << 5);
    if (nsp) {
        uint64_t *arr = usb_dma_page();
        for (uint32_t i = 0; i < nsp && i < 512; i++) arr[i] = (uint64_t)usb_dma_page();
        h->dcbaa[0] = (uint64_t)arr;
    }
    w64(h->op, 0x30, (uint64_t)h->dcbaa);
    ring_init(&h->cmd);
    w64(h->op, 0x18, (uint64_t)h->cmd.trb | 1);
    h->evt = usb_dma_page();
    h->erst = usb_dma_page();
    h->erst[0] = (uint64_t)h->evt;
    h->erst[1] = 256;
    h->evt_cycle = 1;
    w32(h->rt, 0x20 + 0x08, 1);                                     /* ERSTSZ */
    w64(h->rt, 0x20 + 0x18, (uint64_t)h->evt);                      /* ERDP */
    w64(h->rt, 0x20 + 0x10, (uint64_t)h->erst);                     /* ERSTBA */
    w32(h->op, 0, 1);                                               /* calistir */
    for (int i = 0; i < 100 && (r32(h->op, 4) & 1); i++) usb_delay_ms(1);
    nhc++;
    usb_delay_ms(60);                                               /* baglanti algilansin */

    for (int p = 1; p <= h->max_ports; p++) {
        if (r32(h->op, 0x400 + (p - 1) * 0x10) & PORT_CCS) port_attach(h, p);
        port_clear_changes(h, p);
    }
    h->port_change = 0;
}

void xhci_init(void) {
    struct pci_dev pd;
    for (int n = 0; pci_find(-1, -1, 0x0C, 0x03, n, &pd); n++)
        if (pd.prog_if == 0x30) hc_init(&pd);
    booted = true;
}

/* ------------------------------------------------------------ usb gorevi */
static void handle_port_changes(void) {
    for (int i = 0; i < nhc; i++) {
        struct xhci *h = &hcs[i];
        uint64_t f = irq_save();
        uint32_t ch = h->port_change;
        h->port_change = 0;
        irq_restore(f);
        for (int p = 1; p <= h->max_ports; p++) {
            if (!(ch & (1u << (p - 1)))) continue;
            uint32_t sc = r32(h->op, 0x400 + (p - 1) * 0x10);
            port_clear_changes(h, p);
            bool have = false;
            for (int k = 0; k < USB_MAX_DEV; k++)
                if (devs[k].used && devs[k].present && devs[k].hc == h && !devs[k].parent && devs[k].port == p) have = true;
            if ((sc & PORT_CCS) && !have) {
                usb_delay_ms(100);                  /* baglanti otursun */
                notify_attach(port_attach(h, p));
            } else if (!(sc & PORT_CCS) && have) {
                port_detach(h, p);
            }
        }
    }
}

static int usb_main(void *arg) {
    (void)arg;
    int last_blk = blk_count();
    for (;;) {
        usb_poll();
        ehci_poll();
        handle_port_changes();
        for (int i = 0; i < USB_MAX_DEV; i++) {     /* hata veren kesme uc noktalarini kurtar */
            struct usb_dev *d = &devs[i];
            if (!d->used || !d->present) continue;
            for (int k = 2; k < USB_MAX_EP; k++)
                if (d->ep[k].cb && d->ep[k].dead) {
                    usb_reset_ep(d, k);
                    usb_intr_start(d, k, d->ep[k].len, d->ep[k].cb);
                }
        }
        for (int i = 0; i < USB_MAX_DEV; i++) {     /* hub portlarinda degisiklik */
            struct usb_dev *d = &devs[i];
            if (!d->used || !d->present || !d->is_hub || !d->hub_change) continue;
            uint64_t f = irq_save();
            uint32_t ch = d->hub_change;
            d->hub_change = 0;
            irq_restore(f);
            for (int p = 1; p <= d->hub_ports; p++) if (ch & (1u << p)) hub_port_check(d, p);
        }
        if (blk_count() != last_blk) { last_blk = blk_count(); blk_scan_partitions(); }
        usb_hid_tick();
        usb_bt_tick();
        task_block_timeout(&usb_chan, 8);
    }
    return 0;
}

void usb_start_task(void) {
    if (nhc || ehci_present()) task_create_kernel("usb", usb_main, 0);
}
