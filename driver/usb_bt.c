/* =============================================================================
 *  USB Bluetooth (HCI, sinif E0/01/01) - tum standart USB adaptorler.
 *    Komutlar denetim ucundan (bmRequestType 0x20), olaylar kesme IN ucundan.
 *    Baslatma: Reset, BD_ADDR, surum, yerel ad, genisletilmis sorgu kipi.
 *    Tarama: klasik sorgu (Inquiry, ~10 s) + BLE etkin tarama; adsiz klasik
 *    aygitlara Remote Name Request. Baglanti/eslestirme (L2CAP) yok.
 *  Not: bazi Intel/Realtek adaptorler urun yazilimi yuklenmeden yalnizca
 *  temel komutlara yanit verir; hata durumu listede gosterilir.
 * ============================================================================= */
#include "abi.h"
#include "drivers.h"
#include "lib.h"
#include "usb.h"
#include "wm.h"

#define BT_MAXDEV 40
struct btdev { uint8_t addr[6]; char name[48]; int rssi; uint32_t cod; bool le, named, name_tried; };

static struct bt {
    struct usb_dev *d;
    int iface, dci;
    bool up;
    int state;                       /* 0 reset gonder, 1 reset bekle, 2 hazir */
    uint64_t t;
    uint8_t ev[300];
    int evlen;
    uint8_t addr[6];
    char name[48];
    char ver[40];
    char status[64];
    bool scan_req, scanning, naming;
    uint64_t scan_end, name_end;
    int name_idx;
    struct btdev devs[BT_MAXDEV];
    int ndev;
    uint16_t last_cc;
} bt;

static uint64_t now_ms(void) { return pit_ticks() * 1000 / pit_hz(); }

static int hci_cmd(uint16_t op, const void *p, int plen) {
    uint8_t b[64];
    if (!bt.d || plen > 60) return -1;
    b[0] = (uint8_t)op; b[1] = (uint8_t)(op >> 8); b[2] = (uint8_t)plen;
    if (plen) memcpy(b + 3, p, (size_t)plen);
    return usb_control(bt.d, 0x20, 0, 0, (uint16_t)bt.iface, (uint16_t)(3 + plen), b);
}

static struct btdev *dev_for(const uint8_t *a) {
    for (int i = 0; i < bt.ndev; i++) if (!memcmp(bt.devs[i].addr, a, 6)) return &bt.devs[i];
    if (bt.ndev >= BT_MAXDEV) return 0;
    struct btdev *x = &bt.devs[bt.ndev++];
    memset(x, 0, sizeof *x);
    memcpy(x->addr, a, 6);
    return x;
}

static void set_name(struct btdev *x, const uint8_t *s, int n) {
    if (n <= 0) return;
    if (n > 47) n = 47;
    int k = 0;
    for (int i = 0; i < n && s[i]; i++) x->name[k++] = (char)s[i];
    x->name[k] = 0;
    if (k) x->named = true;
}

/* EIR / reklam verisi: ad alanlari (0x08 kisa, 0x09 tam) */
static void parse_ad(struct btdev *x, const uint8_t *p, int n) {
    for (int i = 0; i + 1 < n;) {
        int l = p[i];
        if (!l || i + 1 + l > n) break;
        int t = p[i + 1];
        if (t == 0x09 || (t == 0x08 && !x->named)) set_name(x, p + i + 2, l - 1);
        i += 1 + l;
    }
}

static void handle_event(const uint8_t *e, int len) {
    int code = e[0], pl = e[1];
    const uint8_t *p = e + 2;
    if (pl + 2 > len) return;
    switch (code) {
    case 0x0E: {                                       /* Command Complete */
        if (pl < 4) return;
        uint16_t op = (uint16_t)(p[1] | p[2] << 8);
        int st = p[3];
        bt.last_cc = op;
        if (op == 0x0C03) { if (st) ksnprintf(bt.status, sizeof bt.status, "Reset hatasi %d", st); else bt.up = true; }
        else if (op == 0x1009 && !st && pl >= 10) memcpy(bt.addr, p + 4, 6);
        else if (op == 0x0C14 && !st) { int k = 0; for (int i = 4; i < pl && k < 47 && p[i]; i++) bt.name[k++] = (char)p[i]; bt.name[k] = 0; }
        else if (op == 0x1001 && !st && pl >= 12) {
            static const char *const v[] = {"1.0b", "1.1", "1.2", "2.0", "2.1", "3.0", "4.0", "4.1", "4.2", "5.0", "5.1", "5.2", "5.3", "5.4", "6.0"};
            int hv = p[4];
            ksnprintf(bt.ver, sizeof bt.ver, "Bluetooth %s, uretici %d", hv < 15 ? v[hv] : "?", p[8] | p[9] << 8);
        }
        break;
    }
    case 0x0F:                                         /* Command Status */
        if (pl >= 4 && p[0]) {
            uint16_t op = (uint16_t)(p[2] | p[3] << 8);
            ksnprintf(bt.status, sizeof bt.status, "komut %04x reddedildi (hata %d)", op, p[0]);
            if (op == 0x0401) bt.scanning = false;
        }
        break;
    case 0x02: {                                       /* Inquiry Result */
        int n = p[0];
        for (int i = 0; i < n && 1 + 14 * n <= pl; i++) {
            struct btdev *x = dev_for(p + 1 + 6 * i);
            if (x) { const uint8_t *c = p + 1 + 9 * n + 3 * i; x->cod = (uint32_t)(c[0] | c[1] << 8 | c[2] << 16); }
        }
        break;
    }
    case 0x22: {                                       /* Inquiry Result with RSSI */
        int n = p[0];
        for (int i = 0; i < n && 1 + 14 * n <= pl; i++) {
            struct btdev *x = dev_for(p + 1 + 6 * i);
            if (!x) continue;
            const uint8_t *c = p + 1 + 8 * n + 3 * i;
            x->cod = (uint32_t)(c[0] | c[1] << 8 | c[2] << 16);
            x->rssi = (int8_t)p[1 + 13 * n + i];
        }
        break;
    }
    case 0x2F: {                                       /* Extended Inquiry Result */
        if (pl < 15) return;
        struct btdev *x = dev_for(p + 1);
        if (!x) return;
        x->cod = (uint32_t)(p[9] | p[10] << 8 | p[11] << 16);
        x->rssi = (int8_t)p[14];
        parse_ad(x, p + 15, pl - 15);
        break;
    }
    case 0x01:                                         /* Inquiry Complete */
        bt.scan_end = now_ms();
        break;
    case 0x07: {                                       /* Remote Name Request Complete */
        if (pl < 7) return;
        if (!p[0]) { struct btdev *x = dev_for(p + 1); if (x) set_name(x, p + 7, pl - 7); }
        bt.name_end = now_ms();
        break;
    }
    case 0x3E:                                         /* LE Meta */
        if (pl >= 2 && p[0] == 0x02) {                 /* Advertising Report */
            int n = p[1], o = 2;
            for (int i = 0; i < n && o + 9 <= pl; i++) {
                const uint8_t *r = p + o;
                int dl = r[8];
                if (o + 9 + dl + 1 > pl) break;
                struct btdev *x = dev_for(r + 2);
                if (x) {
                    x->le = true;
                    parse_ad(x, r + 9, dl);
                    x->rssi = (int8_t)r[9 + dl];
                }
                o += 10 + dl;
            }
        }
        break;
    }
}

static void bt_intr(struct usb_dev *d, int dci, uint8_t *data, int len) {
    (void)d; (void)dci;
    if (len <= 0) return;
    if (bt.evlen + len > (int)sizeof bt.ev) bt.evlen = 0;
    memcpy(bt.ev + bt.evlen, data, (size_t)len);
    bt.evlen += len;
    while (bt.evlen >= 2 && bt.evlen >= 2 + bt.ev[1]) {
        int el = 2 + bt.ev[1];
        handle_event(bt.ev, el);
        memmove(bt.ev, bt.ev + el, (size_t)(bt.evlen - el));
        bt.evlen -= el;
    }
}

bool usb_bt_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int len) {
    if (ifd->cls != 0xE0 || ifd->sub != 0x01 || ifd->proto != 0x01) return false;
    if (bt.d) return false;                            /* tek adaptor */
    int dci = 0, mps = 16;
    for (int o = (int)((const uint8_t *)ifd - cfg) + ifd->len; o + 2 <= len && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) break;
        if (cfg[o + 1] == 5 && (cfg[o + 3] & 3) == 3 && (cfg[o + 2] & 0x80)) { dci = usb_dci(cfg[o + 2]); mps = cfg[o + 4] | cfg[o + 5] << 8; break; }
    }
    if (!dci) return false;
    memset(&bt, 0, sizeof bt);
    bt.d = d;
    bt.iface = ifd->num;
    bt.dci = dci;
    strlcpy(d->driver, "bluetooth", sizeof d->driver);
    if (usb_intr_start(d, dci, mps < 16 ? 16 : mps > 64 ? 64 : mps, bt_intr) != 0) { bt.d = 0; return false; }
    ksnprintf(bt.status, sizeof bt.status, "baslatiliyor");
    kprintf("[bt] %s: HCI adaptoru bulundu\n", d->product);
    return true;
}

void usb_bt_gone(struct usb_dev *d) {
    if (bt.d == d) { memset(&bt, 0, sizeof bt); kprintf("[bt] adaptor cikarildi\n"); }
}

/* usb gorevinden ~8 ms'de bir */
void usb_bt_tick(void) {
    if (!bt.d || !bt.d->present) return;
    uint64_t t = now_ms();
    if (bt.state == 0) {
        if (hci_cmd(0x0C03, 0, 0) < 0) { ksnprintf(bt.status, sizeof bt.status, "Reset gonderilemedi"); bt.state = 9; return; }
        bt.state = 1;
        bt.t = t;
        return;
    }
    if (bt.state == 1) {
        if (!bt.up && t - bt.t < 1500) return;
        if (!bt.up) ksnprintf(bt.status, sizeof bt.status, "Reset yanitsiz (urun yazilimi gerekebilir)");
        hci_cmd(0x1009, 0, 0);                         /* Read_BD_ADDR */
        hci_cmd(0x1001, 0, 0);                         /* Read_Local_Version */
        hci_cmd(0x0C14, 0, 0);                         /* Read_Local_Name */
        uint8_t m = 2;
        hci_cmd(0x0C45, &m, 1);                        /* Write_Inquiry_Mode: genisletilmis */
        static const uint8_t le_scan[7] = {1, 0x30, 0, 0x30, 0, 0, 0};   /* etkin, 30 ms */
        hci_cmd(0x200B, le_scan, 7);
        bt.state = 2;
        bt.t = t;
        return;
    }
    if (bt.state == 2 && t - bt.t > 500 && bt.t) {
        bt.t = 0;
        if (bt.up) {
            ksnprintf(bt.status, sizeof bt.status, "hazir");
            char b[64];
            ksnprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X %s", bt.addr[5], bt.addr[4], bt.addr[3], bt.addr[2], bt.addr[1], bt.addr[0], bt.name);
            wm_notify("Bluetooth hazır", b, -1);
        }
    }
    if (bt.state != 2) return;
    if (bt.scan_req && !bt.scanning && !bt.naming) {
        bt.scan_req = false;
        static const uint8_t inq[5] = {0x33, 0x8B, 0x9E, 8, 0};    /* GIAC, 8 x 1.28 s */
        static const uint8_t le_on[2] = {1, 1};
        bt.scanning = true;
        bt.scan_end = t + 11500;
        if (hci_cmd(0x0401, inq, 5) < 0) ksnprintf(bt.status, sizeof bt.status, "sorgu gonderilemedi");
        hci_cmd(0x200C, le_on, 2);
        ksnprintf(bt.status, sizeof bt.status, "taraniyor");
        return;
    }
    if (bt.scanning && t >= bt.scan_end) {
        static const uint8_t le_off[2] = {0, 0};
        hci_cmd(0x0402, 0, 0);                         /* Inquiry_Cancel (bitmisse zararsiz) */
        hci_cmd(0x200C, le_off, 2);
        bt.scanning = false;
        bt.naming = true;
        bt.name_idx = 0;
        bt.name_end = t;
    }
    if (bt.naming && t >= bt.name_end) {
        while (bt.name_idx < bt.ndev && (bt.devs[bt.name_idx].named || bt.devs[bt.name_idx].le || bt.devs[bt.name_idx].name_tried)) bt.name_idx++;
        if (bt.name_idx >= bt.ndev) { bt.naming = false; ksnprintf(bt.status, sizeof bt.status, "hazir (%d aygit bulundu)", bt.ndev); return; }
        struct btdev *x = &bt.devs[bt.name_idx];
        x->name_tried = true;
        uint8_t rq[10];
        memcpy(rq, x->addr, 6);
        rq[6] = 1; rq[7] = 0; rq[8] = 0; rq[9] = 0;
        hci_cmd(0x0419, rq, 10);
        bt.name_end = t + 5000;                        /* yanit ya da zaman asimi */
    }
}

static const char *cod_kind(uint32_t cod, bool le) {
    switch ((cod >> 8) & 0x1F) {
    case 1: return "bilgisayar";
    case 2: return "telefon";
    case 3: return "ag erisim noktasi";
    case 4: return "ses/goruntu (kulaklik, hoparlor)";
    case 5: return "cevre birimi (klavye/fare)";
    case 6: return "goruntuleme (yazici/kamera)";
    case 7: return "giyilebilir";
    case 8: return "oyuncak";
    case 9: return "saglik";
    }
    return le ? "BLE aygiti" : "aygit";
}

int bt_list(struct lum_radio *out, int max) {
    int n = 0;
    if (!bt.d || max <= 0) return 0;
    struct lum_radio *r = &out[n++];
    memset(r, 0, sizeof *r);
    r->type = RADIO_BT_ADAPTER;
    ksnprintf(r->name, sizeof r->name, "%s", bt.name[0] ? bt.name : bt.d->product);
    ksnprintf(r->addr, sizeof r->addr, "%02X:%02X:%02X:%02X:%02X:%02X", bt.addr[5], bt.addr[4], bt.addr[3], bt.addr[2], bt.addr[1], bt.addr[0]);
    ksnprintf(r->info, sizeof r->info, "%s%s%s", bt.status, bt.ver[0] ? " - " : "", bt.ver);
    for (int i = 0; i < bt.ndev && n < max; i++) {
        struct btdev *x = &bt.devs[i];
        r = &out[n++];
        memset(r, 0, sizeof *r);
        r->type = RADIO_BT_DEVICE;
        r->rssi = x->rssi;
        strlcpy(r->name, x->name[0] ? x->name : "(adsiz)", sizeof r->name);
        ksnprintf(r->addr, sizeof r->addr, "%02X:%02X:%02X:%02X:%02X:%02X", x->addr[5], x->addr[4], x->addr[3], x->addr[2], x->addr[1], x->addr[0]);
        ksnprintf(r->info, sizeof r->info, "%s%s", cod_kind(x->cod, x->le), x->le ? " (LE)" : "");
    }
    return n;
}

int bt_scan(void) {
    if (!bt.d || bt.state != 2) return -1;
    bt.scan_req = true;
    bt.ndev = 0;
    return 0;
}

bool bt_present(void) { return bt.d != 0; }
