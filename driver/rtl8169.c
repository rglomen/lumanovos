/* Realtek RTL8111/8168/8169/8136 PCIe Gigabit Ethernet surucusu.
 * Cogu gercek masaustu/dizustu anakartindaki yerlesik Ethernet yongasi.
 * C+ kipinde 64 girdilik 256-bayt hizali RX/TX tanimlayici halkalari kullanir. */
#include "net.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define R_MAC0    0x00
#define R_TNPDS   0x20
#define R_CR      0x37
#define R_TPPOLL  0x38
#define R_IMR     0x3C
#define R_ISR     0x3E
#define R_TCR     0x40
#define R_RCR     0x44
#define R_9346CR  0x50
#define R_PHYSTS  0x6C
#define R_RMS     0xDA
#define R_CPCR    0xE0
#define R_RDSAR   0xE4
#define R_MTPS    0xEC

#define NRING 64
#define OWN   (1u << 31)
#define EOR   (1u << 30)
#define FS    (1u << 29)
#define LS    (1u << 28)

struct r69_desc {
    uint32_t opts1;
    uint32_t opts2;
    uint64_t addr;
} __attribute__((packed));

static volatile uint8_t *mm;
static volatile struct r69_desc *rx, *tx;
static uint8_t *rxb[NRING], *txb[NRING];
static uint32_t rx_cur, tx_cur;
static struct nic nic = {.name = "Realtek RTL8168/8169"};

static inline uint8_t  r8(int o)  { return mm[o]; }
static inline uint16_t r16(int o) { return *(volatile uint16_t *)(mm + o); }
static inline uint32_t r32(int o) { return *(volatile uint32_t *)(mm + o); }
static inline void w8(int o, uint8_t v)   { mm[o] = v; }
static inline void w16(int o, uint16_t v) { *(volatile uint16_t *)(mm + o) = v; }
static inline void w32(int o, uint32_t v) { *(volatile uint32_t *)(mm + o) = v; }

static bool r69_link(void) { return (r8(R_PHYSTS) & 2u) != 0; }

static int r69_send(const void *frame, int len) {
    if (len <= 0 || len > 1514) return -1;
    volatile struct r69_desc *d = &tx[tx_cur];
    for (int i = 0; i < 100000 && (d->opts1 & OWN); i++) io_wait();
    if (d->opts1 & OWN) return -1;
    int plen = len < 60 ? 60 : len;
    memcpy(txb[tx_cur], frame, (size_t)len);
    if (plen > len) memset(txb[tx_cur] + len, 0, (size_t)(plen - len));
    d->addr = (uint64_t)txb[tx_cur];
    d->opts2 = 0;
    __asm__ volatile("" ::: "memory");
    d->opts1 = OWN | (tx_cur == NRING - 1 ? EOR : 0) | FS | LS | (uint32_t)plen;
    tx_cur = (tx_cur + 1) % NRING;
    w8(R_TPPOLL, 0x40);                         /* NPQ: normal oncelikli kuyrugu baslat */
    return 0;
}

static int r69_recv(void *buf) {
    volatile struct r69_desc *d = &rx[rx_cur];
    uint32_t o1 = d->opts1;
    if (o1 & OWN) return 0;
    int len = (int)(o1 & 0x3FFFu) - 4;          /* CRC haric */
    bool ok = !(o1 & (1u << 21)) && (o1 & FS) && (o1 & LS) && len > 0 && len <= 1518;
    if (ok) memcpy(buf, rxb[rx_cur], (size_t)len);
    d->addr = (uint64_t)rxb[rx_cur];
    d->opts2 = 0;
    __asm__ volatile("" ::: "memory");
    d->opts1 = OWN | (rx_cur == NRING - 1 ? EOR : 0) | 1536u;
    rx_cur = (rx_cur + 1) % NRING;
    w16(R_ISR, 0xFFFF);
    return ok ? len : 0;
}

void rtl8169_init(void) {
    if (net_present()) return;
    static const uint16_t ids[] = {0x8168, 0x8169, 0x8136, 0x8161, 0x8167, 0x2502, 0x2600};
    struct pci_dev pd;
    bool found = false;
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0] && !found; i++)
        found = pci_find(0x10EC, ids[i], 0, 0, 0, &pd);
    if (!found) return;

    /* MMIO BAR bul (PCIe 8168'de genelde BAR2, PCI 8169'da BAR1) */
    uint64_t base = 0;
    for (int bi = 0; bi < 6; bi++) {
        uint32_t b = pci_bar(&pd, bi);
        if (!b || (b & 1u)) continue;
        uint64_t addr = b & ~0xFULL;
        if ((b & 6u) == 4u) {
            addr |= (uint64_t)pci_bar(&pd, bi + 1) << 32;
            bi++;
        }
        if (addr && addr < 0x100000000ULL) { base = addr; break; }
    }
    if (!base) return;

    pci_enable_bus_master(&pd);
    mm = (volatile uint8_t *)base;

    w8(R_CR, 0x10);
    for (int i = 0; i < 1000 && (r8(R_CR) & 0x10); i++) pit_sleep_ms(1);
    for (int i = 0; i < 6; i++) nic.mac[i] = r8(R_MAC0 + i);

    rx = pmm_alloc_page();
    tx = pmm_alloc_page();
    if (!rx || !tx) return;
    memset((void *)rx, 0, PAGE_SIZE);
    memset((void *)tx, 0, PAGE_SIZE);
    for (int i = 0; i < NRING; i += 2) {
        uint8_t *p = pmm_alloc_page(), *q = pmm_alloc_page();
        if (!p || !q) return;
        rxb[i] = p; rxb[i + 1] = p + 2048;
        txb[i] = q; txb[i + 1] = q + 2048;
    }
    for (int i = 0; i < NRING; i++) {
        rx[i].addr = (uint64_t)rxb[i];
        rx[i].opts1 = OWN | (i == NRING - 1 ? EOR : 0) | 1536u;
        tx[i].addr = (uint64_t)txb[i];
        tx[i].opts1 = (i == NRING - 1 ? EOR : 0);
    }

    w8(R_9346CR, 0xC0);                         /* yapilandirma kilidini ac */
    w16(R_IMR, 0x0000);
    w16(R_ISR, 0xFFFF);
    w16(R_CPCR, r16(R_CPCR) | 0x0003u);         /* C+ RX/TX etkin */
    w16(R_RMS, 1536u);
    w8(R_MTPS, 0x3Bu);
    w32(R_TNPDS, (uint32_t)(uint64_t)tx);
    w32(R_TNPDS + 4, 0);
    w32(R_RDSAR, (uint32_t)(uint64_t)rx);
    w32(R_RDSAR + 4, 0);
    w8(R_CR, 0x0Cu);                            /* RE | TE */
    w32(R_TCR, 0x03000700u);
    w32(R_RCR, 0x0000E70Fu);                    /* tum adres + yayin + sinirsiz FIFO */
    w8(R_9346CR, 0x00);                         /* yapilandirma kilitle */
    (void)r32(R_TCR);

    rx_cur = tx_cur = 0;
    nic.link = r69_link;
    nic.send = r69_send;
    nic.recv = r69_recv;
    net_register_nic(&nic);
}
