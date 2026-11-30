#pragma once
/* USB yigini: xHCI denetleyici + aygit numaralandirma + sinif suruculeri
 * (HID klavye/fare/tablet, toplu depolama). Kesme yerine yoklama kullanilir:
 * "usb" kernel gorevi olay halkasini ~10 ms'de bir bosaltir; senkron
 * aktarimlar (depolama) beklerken olaylari kendileri isler. */
#include <stdbool.h>
#include <stdint.h>

#define USB_MAX_DEV   16
#define USB_MAX_EP    32            /* DCI 1..31 */

/* standart tanimlayicilar */
struct usb_dev_desc {
    uint8_t  len, type;
    uint16_t bcd_usb;
    uint8_t  cls, sub, proto, mps0;
    uint16_t vid, pid, bcd_dev;
    uint8_t  i_manuf, i_product, i_serial, n_configs;
} __attribute__((packed));

struct usb_cfg_desc {
    uint8_t  len, type;
    uint16_t total_len;
    uint8_t  n_ifaces, value, i_cfg, attr, max_power;
} __attribute__((packed));

struct usb_if_desc {
    uint8_t len, type, num, alt, n_eps, cls, sub, proto, i_if;
} __attribute__((packed));

struct usb_ep_desc {
    uint8_t  len, type, addr, attr;
    uint16_t mps;
    uint8_t  interval;
} __attribute__((packed));

struct usb_ring {
    uint32_t *trb;                  /* 256 x 16 bayt, son TRB = baglanti */
    uint32_t  idx, cycle;
};

struct usb_dev;
typedef void (*usb_intr_cb)(struct usb_dev *d, int dci, uint8_t *data, int len);

struct usb_ep {
    struct usb_ring ring;
    uint8_t  type;                  /* xHCI EP tipi */
    uint8_t  addr;                  /* USB uc nokta adresi (0x81 gibi) */
    uint16_t mps;
    uint64_t wait_trb;              /* beklenen TD'nin son TRB'si */
    bool     dead;
    void    *ctx;                   /* sinif surucusunun verisi */
    volatile bool done;
    volatile uint8_t code;
    volatile uint32_t residue;
    usb_intr_cb cb;                 /* kesme (interrupt) IN uc noktasi */
    uint8_t *buf;                   /* cb icin DMA tamponu */
    int len;
    void    *qh;                    /* EHCI: uc noktanin kuyruk basi */
    void    *tds;                   /* EHCI: qTD havuzu (64 adet) */
};

struct xhci;
struct ehci;
struct usb_dev {
    bool     used, present;
    uint8_t  hc_type;               /* 0 = xHCI, 1 = EHCI */
    struct ehci *ehc;
    uint8_t  usb_addr;              /* EHCI: USB aygit adresi */
    struct xhci *hc;
    int      slot, port, speed;     /* port = kok port */
    struct usb_dev *parent;         /* hub (kok porttaysa 0) */
    int      parent_port, depth, max_dci;
    uint32_t route;                 /* xHCI rota dizgisi */
    int      tt_slot, tt_port;      /* FS/LS aygit HS hub arkasinda */
    bool     is_hub;
    int      hub_ports;
    volatile uint32_t hub_change;
    uint16_t vid, pid;
    char     product[48];
    char     driver[24];            /* "klavye", "fare", "tablet", "depolama" */
    uint8_t  cls, sub, proto;       /* ilk desteklenen arayuz */
    uint8_t *dev_ctx, *in_ctx, *ctrl_buf;
    struct usb_ep ep[USB_MAX_EP];
    void    *class_data;
};

/* xhci.c */
void xhci_init(void);
void usb_start_task(void);          /* takip/cikar + HID yoklama gorevi */
void usb_poll(void);                /* olay halkasini bosalt */
int  usb_control(struct usb_dev *d, uint8_t rtype, uint8_t req, uint16_t val, uint16_t idx,
                 uint16_t len, void *buf);
int  usb_bulk(struct usb_dev *d, int dci, void *buf, uint32_t len, uint32_t *actual);
int  usb_intr_start(struct usb_dev *d, int dci, int len, usb_intr_cb cb);
int  usb_reset_ep(struct usb_dev *d, int dci);          /* takilma (stall) sonrasi */
int  usb_dci(uint8_t ep_addr);
int  usb_count(void);
struct usb_dev *usb_get(int i);
void *usb_dma_page(void);           /* sifirli, 4 KB hizali */
void usb_delay_ms(int ms);

/* xhci.c: denetleyiciden bagimsiz yardimcilar (EHCI de kullanir) */
struct usb_dev *usb_dev_alloc(void);
void usb_attach_classes(struct usb_dev *d, const uint8_t *cfg, int len);
void usb_notify_attach(struct usb_dev *d);

/* ehci.c: aktarim arka ucu */
int  ehci_control(struct usb_dev *d, uint8_t rtype, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *buf);
int  ehci_bulk(struct usb_dev *d, int dci, void *buf, uint32_t len, uint32_t *actual);
int  ehci_intr_start(struct usb_dev *d, int dci, int len, usb_intr_cb cb);
int  ehci_reset_ep(struct usb_dev *d, int dci);
void ehci_poll(void);               /* kesme uc noktalari + takma/cikarma */

/* sinif suruculeri: arayuz uygunsa true dondurur (uc noktalar zaten yapilandirilmis) */
bool usb_hid_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int cfg_len);
bool usb_msc_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int cfg_len);
void usb_hid_tick(void);            /* tus tekrari */
void usb_msc_gone(struct usb_dev *d);
bool usb_bt_attach(struct usb_dev *d, struct usb_if_desc *ifd, const uint8_t *cfg, int cfg_len);
void usb_bt_gone(struct usb_dev *d);
void usb_bt_tick(void);
struct lum_radio;
int  bt_list(struct lum_radio *out, int max);
int  bt_scan(void);
bool bt_present(void);
int  wifi_list(struct lum_radio *out, int max);
bool wifi_identify(uint16_t ven, uint16_t dev, uint8_t cls, uint8_t sub, const char **name, const char **family);

/* ehci.c (USB 2.0) */
struct ehci_dev_info {
    bool     present;
    int      port;
    uint16_t vid, pid;
    char     product[48];
    char     kind[24];
};
void ehci_init(void);
bool ehci_present(void);
int  ehci_dev_count(void);
const struct ehci_dev_info *ehci_get_dev(int i);
