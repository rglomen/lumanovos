/* USB toplu depolama (Mass Storage, Bulk-Only Transport + SCSI komutlari).
 * USB bellek "usbN" blok aygiti olarak kaydedilir; uzerindeki LumanovOS
 * bolumu bulunursa sistem USB'den KALICI olarak calisir (canli mod gerekmez).
 * Aktarimlar 4 KB'lik DMA tamponu uzerinden, en fazla 8 sektorluk parcalarla. */
#include "usb.h"
#include "blk.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"

struct msc {
    struct usb_dev *d;
    int in, out;
    uint32_t tag;
    uint8_t *cbw, *csw, *buf;
    struct blkdev blk;
};

static int nmsc;

static int bulk(struct msc *m, int dci, void *buf, uint32_t len, uint32_t *act) {
    int r = usb_bulk(m->d, dci, buf, len, act);
    if (r == -6) usb_reset_ep(m->d, dci);               /* STALL: uc noktayi kurtar */
    return r;
}

/* tek SCSI komutu: CBW -> (veri) -> CSW */
static int scsi(struct msc *m, const uint8_t *cb, int cblen, uint32_t len, bool in) {
    if (!m->d->present) return -1;
    memset(m->cbw, 0, 31);
    uint32_t *w = (uint32_t *)m->cbw;
    w[0] = 0x43425355;                                  /* "USBC" */
    w[1] = ++m->tag;
    w[2] = len;
    m->cbw[12] = in ? 0x80 : 0;
    m->cbw[14] = (uint8_t)cblen;
    memcpy(m->cbw + 15, cb, (size_t)cblen);
    if (bulk(m, m->out, m->cbw, 31, 0) < 0) return -1;
    if (len) bulk(m, in ? m->in : m->out, m->buf, len, 0);  /* takilirsa da CSW okunur */
    uint32_t act = 0;
    if (bulk(m, m->in, m->csw, 13, &act) < 0 && bulk(m, m->in, m->csw, 13, &act) < 0) return -1;
    uint32_t *s = (uint32_t *)m->csw;
    if (s[0] != 0x53425355 || m->csw[12] != 0) return -1;
    return 0;
}

static int rw(struct blkdev *b, uint64_t lba, uint32_t n, void *buf, bool write) {
    struct msc *m = b->priv;
    uint8_t *p = buf;
    while (n) {
        uint32_t c = n > 8 ? 8 : n;
        uint8_t cb[10] = {write ? 0x2A : 0x28, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8),
                          (uint8_t)lba, 0, (uint8_t)(c >> 8), (uint8_t)c, 0};
        if (write) memcpy(m->buf, p, c * 512);
        int r = -1;
        for (int t = 0; t < 3 && r < 0; t++) r = scsi(m, cb, 10, c * 512, !write);
        if (r < 0) return -1;
        if (!write) memcpy(p, m->buf, c * 512);
        lba += c;
        n -= c;
        p += c * 512;
    }
    return 0;
}

static int msc_read(struct blkdev *b, uint64_t lba, uint32_t n, void *buf) { return rw(b, lba, n, buf, false); }
static int msc_write(struct blkdev *b, uint64_t lba, uint32_t n, const void *buf) { return rw(b, lba, n, (void *)buf, true); }

bool usb_msc_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int len) {
    int in = 0, out = 0;
    for (int o = (int)((const uint8_t *)ifd - cfg) + ifd->len; o + 2 <= len && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) break;
        if (cfg[o + 1] == 5 && (cfg[o + 3] & 3) == 2) {
            if (cfg[o + 2] & 0x80) { if (!in) in = usb_dci(cfg[o + 2]); }
            else if (!out) out = usb_dci(cfg[o + 2]);
        }
    }
    if (!in || !out) return false;
    struct msc *m = kcalloc(1, sizeof *m);
    if (!m) return false;
    m->d = d;
    m->in = in;
    m->out = out;
    uint8_t *page = usb_dma_page();
    m->buf = usb_dma_page();
    if (!page || !m->buf) return false;
    m->cbw = page;
    m->csw = page + 64;

    static const uint8_t inquiry[6] = {0x12, 0, 0, 0, 36, 0};
    char model[41] = "USB bellek";
    if (scsi(m, inquiry, 6, 36, true) == 0) {
        char v[9], pr[17];
        memcpy(v, m->buf + 8, 8); v[8] = '\0';
        memcpy(pr, m->buf + 16, 16); pr[16] = '\0';
        for (int i = 7; i >= 0 && v[i] == ' '; i--) v[i] = '\0';
        for (int i = 15; i >= 0 && pr[i] == ' '; i--) pr[i] = '\0';
        ksnprintf(model, sizeof model, "%s %s", v, pr);
    }
    static const uint8_t tur[6] = {0}, sense[6] = {0x03, 0, 0, 0, 18, 0};
    for (int t = 0; t < 5; t++) {                       /* ortam hazir mi */
        if (scsi(m, tur, 6, 0, true) == 0) break;
        scsi(m, sense, 6, 18, true);
        usb_delay_ms(100);
    }
    static const uint8_t cap10[10] = {0x25};
    if (scsi(m, cap10, 10, 8, true) < 0) { kprintf("[usb] depolama: kapasite okunamadi\n"); return false; }
    uint32_t last = (uint32_t)m->buf[0] << 24 | m->buf[1] << 16 | m->buf[2] << 8 | m->buf[3];
    uint32_t bs = (uint32_t)m->buf[4] << 24 | m->buf[5] << 16 | m->buf[6] << 8 | m->buf[7];
    if (bs != 512) { kprintf("[usb] depolama: %u baytlik sektor desteklenmiyor\n", bs); return false; }

    struct blkdev *b = &m->blk;
    ksnprintf(b->name, sizeof b->name, "usb%d", nmsc++);
    strlcpy(b->model, model, sizeof b->model);
    b->kind = BLK_USB;
    b->sectors = (uint64_t)last + 1;
    b->read = msc_read;
    b->write = msc_write;
    b->priv = m;
    d->class_data = m;
    blk_register(b);
    strlcpy(d->driver + strlen(d->driver), d->driver[0] ? "+depolama" : "depolama", sizeof d->driver - strlen(d->driver));
    return true;
}

/* cikarilan USB bellegin blok aygitini isaretle */
void usb_msc_gone(struct usb_dev *d) {
    struct msc *m = d->class_data;
    if (m) m->blk.gone = true;
}
