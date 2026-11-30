/* USB HID: klavye, fare ve tablet.
 *  - Klavye: "boot" protokolu (8 bayt). HID kullanim kodlari PS/2 set 1
 *    tarama kodlarina cevrilip keyboard_scancode()'a verilir; boylece Turkce Q
 *    duzeni, AltGr, Caps Lock ve Ctrl+C ayni yoldan calisir. Tus tekrari
 *    yazilimla yapilir (500 ms bekle, sonra ~30/sn).
 *  - Fare / tablet: rapor tanimlayicisi ayristirilir (X, Y, tekerlek, 5 tus,
 *    rapor kimlikleri, 8/12/16 bitlik alanlar). Mutlak eksenli aygitlar tablet
 *    sayilir: sanal makinelerde imlec host fareyle birebir hareket eder. */
#include "usb.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"
#include "wm.h"

struct field { int off, size, rid; int32_t lmin, lmax; bool used; };

struct hid {
    int kind;                       /* 1 klavye, 2 fare, 3 tablet */
    bool ids;
    struct field x, y, wheel, btn[5];
    bool abs;
    uint8_t prev[8];
};

/* HID kullanim kodu (0x04..0x67) -> set 1; 0xE0xx = genisletilmis */
static const uint16_t hid2sc[0x68] = {
    0, 0, 0, 0, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,       /* 00-0F */
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C, 0x02, 0x03, /* 10-1F */
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, /* 20-2F */
    0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, /* 30-3F */
    0x41, 0x42, 0x43, 0x44, 0x57, 0x58, 0, 0x46, 0, 0xE052, 0xE047, 0xE049, 0xE053, 0xE04F, 0xE051, 0xE04D, /* 40-4F */
    0xE04B, 0xE050, 0xE048, 0x45, 0xE035, 0x37, 0x4A, 0x4E, 0xE01C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, /* 50-5F */
    0x48, 0x49, 0x52, 0x53, 0x56, 0, 0, 0,                                                       /* 60-67 */
};
/* boot raporunun 0. baytindaki degistirici bitleri: LCtrl LShift LAlt LGUI RCtrl RShift RAlt(AltGr) RGUI */
static const uint16_t mod2sc[8] = {0x1D, 0x2A, 0x38, 0, 0xE01D, 0x36, 0xE038, 0};

static uint8_t rep_usage;           /* tekrarlanan tus */
static int rep_delay = 50, rep_iv = 3;   /* tik (10 ms) */

void usb_hid_set_repeat(int delay_ms, int rate_cps) {
    rep_delay = delay_ms / 10 > 0 ? delay_ms / 10 : 1;
    rep_iv = rate_cps > 0 ? 100 / rate_cps : 3;
    if (rep_iv < 1) rep_iv = 1;
}
static uint64_t rep_next;

static void send(uint16_t sc, bool down) {
    if (!sc) return;
    if (sc & 0xE000) keyboard_scancode(0xE0);
    keyboard_scancode((uint8_t)((sc & 0x7F) | (down ? 0 : 0x80)));
}

static bool has(const uint8_t *keys, uint8_t k) {
    for (int i = 2; i < 8; i++) if (keys[i] == k) return true;
    return false;
}

static void kbd_report(struct usb_dev *d, int dci, uint8_t *r, int len) {
    struct hid *h = d->ep[dci].ctx;
    if (len < 8 || r[2] == 1) return;               /* 1 = cok tus (rollover) hatasi */
    uint8_t ch = r[0] ^ h->prev[0];
    for (int b = 0; b < 8; b++) if (ch & (1 << b)) send(mod2sc[b], r[0] & (1 << b));
    for (int i = 2; i < 8; i++) {
        uint8_t k = h->prev[i];
        if (k >= 4 && k < 0x68 && !has(r, k)) { send(hid2sc[k], false); if (k == rep_usage) rep_usage = 0; }
    }
    for (int i = 2; i < 8; i++) {
        uint8_t k = r[i];
        if (k >= 4 && k < 0x68 && !has(h->prev, k)) {
            send(hid2sc[k], true);
            if (k != 0x39 && k != 0x53) { rep_usage = k; rep_next = pit_ticks() + (uint64_t)rep_delay; }
        }
    }
    memcpy(h->prev, r, 8);
}

void usb_hid_tick(void) {
    if (!rep_usage || pit_ticks() < rep_next) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f));
    send(hid2sc[rep_usage], true);
    rep_next = pit_ticks() + (uint64_t)rep_iv;
    if (f & 0x200) __asm__ volatile("sti");
}

/* ------------------------------------------------------------ fare / tablet */
static int32_t get(const uint8_t *r, int len, struct field *f) {
    if (!f->used || f->off + f->size > len * 8) return 0;
    uint32_t v = 0;
    for (int i = 0; i < f->size; i++) {
        int bit = f->off + i;
        if (r[bit / 8] & (1 << (bit % 8))) v |= 1u << i;
    }
    if (f->lmin < 0 && f->size < 32 && (v & (1u << (f->size - 1)))) v |= ~0u << f->size;   /* isaret */
    return (int32_t)v;
}

static void ptr_report(struct usb_dev *d, int dci, uint8_t *r, int len) {
    struct hid *h = d->ep[dci].ctx;
    if (h->ids) {
        if (len < 1 || r[0] != h->x.rid) return;
        r++;
        len--;
    }
    int buttons = 0;
    for (int i = 0; i < 5; i++) if (get(r, len, &h->btn[i])) buttons |= 1 << i;
    buttons &= 7;
    int x = get(r, len, &h->x), y = get(r, len, &h->y), w = get(r, len, &h->wheel);
    if (h->abs) {
        int64_t rx = h->x.lmax - h->x.lmin + 1, ry = h->y.lmax - h->y.lmin + 1;
        if (rx <= 0 || ry <= 0) return;
        int nx = (int)((int64_t)(x - h->x.lmin) * 32768 / rx), ny = (int)((int64_t)(y - h->y.lmin) * 32768 / ry);
        wm_mouse_abs(nx, ny, buttons, -w);
    } else {
        wm_mouse_event(x, y, buttons, -w);          /* HID: y asagi +, tekerlek yukari + */
    }
}

/* Rapor tanimlayicisi: sadece Input alanlarini konumlariyla cikarir */
static bool parse(const uint8_t *p, int n, struct hid *h) {
    uint32_t page = 0, rsize = 0, rcount = 0, usages[16], umin = 0, umax = 0;
    int32_t lmin = 0, lmax = 0;
    int rid = 0, nu = 0, rids[8] = {0}, pos[8] = {0}, nrid = 1;
    bool range = false;
    for (int i = 0; i < n;) {
        uint8_t b = p[i];
        if (b == 0xFE) { if (i + 1 >= n) break; i += 3 + p[i + 1]; continue; }
        int sz = b & 3;
        if (sz == 3) sz = 4;
        if (i + sz >= n) break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) v |= (uint32_t)p[i + 1 + k] << (8 * k);
        int32_t sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        int type = (b >> 2) & 3, tag = b >> 4;
        i += 1 + sz;
        if (type == 1) {
            switch (tag) {
            case 0: page = v; break;
            case 1: lmin = sv; break;
            case 2: lmax = lmin < 0 ? sv : (int32_t)v; break;
            case 7: rsize = v; break;
            case 8: rid = (int)v; h->ids = true; break;
            case 9: rcount = v; break;
            }
        } else if (type == 2) {
            uint32_t u = sz == 4 ? v : (page << 16 | v);
            if (tag == 0 && nu < 16) usages[nu++] = u;
            else if (tag == 1) { umin = u; range = true; }
            else if (tag == 2) umax = u;
        } else if (type == 0) {
            if (tag == 8) {                             /* Input */
                int slot = 0;
                while (slot < nrid && rids[slot] != rid) slot++;
                if (slot == nrid && nrid < 8) { rids[nrid] = rid; pos[nrid] = 0; nrid++; }
                if (slot >= 8) slot = 7;
                if (!(v & 1) && (v & 2)) {              /* veri + degisken */
                    for (uint32_t k = 0; k < rcount && rsize; k++) {
                        uint32_t u = k < (uint32_t)nu ? usages[k] : range ? umin + k : nu ? usages[nu - 1] : 0;
                        if (range && umax && u > umax) u = umax;
                        struct field f = {pos[slot] + (int)(k * rsize), (int)rsize, rid, lmin, lmax, true};
                        if (u == 0x10030) { h->x = f; h->abs = !(v & 4); }
                        else if (u == 0x10031) h->y = f;
                        else if (u == 0x10038) h->wheel = f;
                        else if ((u >> 16) == 9 && (u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 5) h->btn[(u & 0xFFFF) - 1] = f;
                    }
                }
                pos[slot] += (int)(rsize * rcount);
            }
            nu = 0;
            range = false;
            umin = umax = 0;
        }
    }
    return h->x.used && h->y.used && h->x.size && h->y.size;
}

static void set_driver(struct usb_dev *d, const char *name) {
    if (d->driver[0]) strlcpy(d->driver + strlen(d->driver), "+", sizeof d->driver - strlen(d->driver));
    strlcpy(d->driver + strlen(d->driver), name, sizeof d->driver - strlen(d->driver));
}

bool usb_hid_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int len) {
    int dci = 0, mps = 8, rlen = 0;
    const uint8_t *start = (const uint8_t *)ifd;
    for (int o = (int)(start - cfg) + ifd->len; o + 2 <= len && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) break;                                     /* sonraki arayuz */
        if (cfg[o + 1] == 0x21 && cfg[o] >= 9) rlen = cfg[o + 7] | cfg[o + 8] << 8;
        if (cfg[o + 1] == 5 && (cfg[o + 2] & 0x80) && (cfg[o + 3] & 3) == 3 && !dci) {
            dci = usb_dci(cfg[o + 2]);
            mps = (cfg[o + 4] | cfg[o + 5] << 8) & 0x7FF;
        }
    }
    if (!dci) return false;
    struct hid *h = kcalloc(1, sizeof *h);
    if (!h) return false;
    usb_control(d, 0x21, 0x0A, 0, ifd->num, 0, 0);                     /* SET_IDLE(0) */

    if (ifd->sub == 1 && ifd->proto == 1) {                            /* boot klavye */
        usb_control(d, 0x21, 0x0B, 0, ifd->num, 0, 0);                 /* SET_PROTOCOL(boot) */
        h->kind = 1;
        d->ep[dci].ctx = h;
        set_driver(d, "klavye");
        return usb_intr_start(d, dci, 8, kbd_report) == 0;
    }
    bool ok = false;
    if (rlen > 0 && rlen <= 1024) {
        uint8_t *rd = kmalloc((size_t)rlen);
        if (rd && usb_control(d, 0x81, 6, 0x2200, ifd->num, (uint16_t)rlen, rd) == 0) ok = parse(rd, rlen, h);
        kfree(rd);
    }
    if (!ok && ifd->sub == 1 && ifd->proto == 2) {                     /* yedek: boot fare */
        memset(h, 0, sizeof *h);
        usb_control(d, 0x21, 0x0B, 0, ifd->num, 0, 0);
        for (int i = 0; i < 3; i++) h->btn[i] = (struct field){i, 1, 0, 0, 1, true};
        h->x = (struct field){8, 8, 0, -127, 127, true};
        h->y = (struct field){16, 8, 0, -127, 127, true};
        ok = true;
    }
    if (!ok) { kfree(h); return false; }
    h->kind = h->abs ? 3 : 2;
    d->ep[dci].ctx = h;
    set_driver(d, h->abs ? "tablet" : "fare");
    return usb_intr_start(d, dci, mps < 8 ? 8 : mps, ptr_report) == 0;
}
