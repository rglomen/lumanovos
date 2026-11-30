/* Intel 8254x/8257x (e1000) Ethernet surucusu.
 * QEMU'nun, VirtualBox'in ve VMware'in varsayilan sanal ag karti; ayni
 * zamanda pek cok gercek Intel kart. Eski tip tanimlayicilar, 32'lik halkalar,
 * yoklama (kesme yok). */
#include "net.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define CTRL   0x0000
#define STATUS 0x0008
#define EERD   0x0014
#define IMC    0x00D8
#define RCTL   0x0100
#define TCTL   0x0400
#define TIPG   0x0410
#define RDBAL  0x2800
#define RDBAH  0x2804
#define RDLEN  0x2808
#define RDH    0x2810
#define RDT    0x2818
#define TDBAL  0x3800
#define TDBAH  0x3804
#define TDLEN  0x3808
#define TDH    0x3810
#define TDT    0x3818
#define MTA    0x5200
#define RAL    0x5400
#define RAH    0x5404

#define NDESC 32

struct rxd { uint64_t addr; uint16_t len, csum; uint8_t status, err; uint16_t special; } __attribute__((packed));
struct txd { uint64_t addr; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; } __attribute__((packed));

static volatile uint8_t *mm;
static struct rxd *rx;
static struct txd *tx;
static uint8_t *rxb[NDESC], *txb[NDESC];
static uint32_t rx_cur, tx_cur;
static struct nic nic = {.name = "Intel e1000"};

static inline uint32_t rd(int o) { return *(volatile uint32_t *)(mm + o); }
static inline void wr(int o, uint32_t v) { *(volatile uint32_t *)(mm + o) = v; }

static bool e_link(void) { return rd(STATUS) & 2; }

static int e_send(const void *f, int len) {
    if (len > 1514) return -1;
    struct txd *d = &tx[tx_cur];
    for (int i = 0; i < 100000 && !(d->status & 1); i++) io_wait();
    if (!(d->status & 1)) return -1;
    memcpy(txb[tx_cur], f, (size_t)len);
    d->addr = (uint64_t)txb[tx_cur];
    d->len = (uint16_t)len;
    d->cmd = 0x01 | 0x02 | 0x08;                /* EOP | FCS ekle | durum bildir */
    d->status = 0;
    __asm__ volatile("" ::: "memory");
    tx_cur = (tx_cur + 1) % NDESC;
    wr(TDT, tx_cur);
    return 0;
}

static int e_recv(void *buf) {
    volatile struct rxd *d = &rx[rx_cur];
    if (!(d->status & 1)) return 0;
    int len = d->len;
    bool ok = (d->status & 2) && !d->err && len <= 1518;
    if (ok) memcpy(buf, rxb[rx_cur], (size_t)len);
    d->status = 0;
    wr(RDT, rx_cur);
    rx_cur = (rx_cur + 1) % NDESC;
    return ok ? len : 0;
}

static uint16_t eeprom(int a) {
    wr(EERD, (uint32_t)a << 8 | 1);
    for (int i = 0; i < 10000; i++) { uint32_t v = rd(EERD); if (v & 0x10) return (uint16_t)(v >> 16); }
    wr(EERD, (uint32_t)a << 2 | 1);             /* yeni modeller */
    for (int i = 0; i < 10000; i++) { uint32_t v = rd(EERD); if (v & 0x02) return (uint16_t)(v >> 16); }
    return 0;
}

void e1000_init(void) {
    static const uint16_t ids[] = {0x100E, 0x100F, 0x1004, 0x1026, 0x1076, 0x107C, 0x10D3, 0x1019, 0x101E, 0x100C, 0x1015};
    struct pci_dev pd;
    bool found = false;
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0] && !found; i++) found = pci_find(0x8086, ids[i], 0, 0, 0, &pd);
    if (!found) return;
    uint32_t bar = pci_bar(&pd, 0);
    if (bar & 1) return;                        /* G/C portu: desteklenmiyor */
    uint64_t base = bar & ~0xFULL;
    if ((bar & 6) == 4) base |= (uint64_t)pci_bar(&pd, 1) << 32;
    if (!base || base >= 0x100000000ULL) return;
    pci_enable_bus_master(&pd);
    mm = (volatile uint8_t *)base;

    wr(IMC, 0xFFFFFFFF);
    wr(CTRL, rd(CTRL) | (1u << 26));            /* sifirla */
    pit_sleep_ms(10);
    for (int i = 0; i < 1000 && (rd(CTRL) & (1u << 26)); i++) pit_sleep_ms(1);
    wr(IMC, 0xFFFFFFFF);
    wr(CTRL, (rd(CTRL) | (1u << 6) | (1u << 5)) & ~((1u << 3) | (1u << 7) | (1u << 30) | (1u << 31)));

    uint32_t lo = rd(RAL), hi = rd(RAH);
    if (!lo) {
        uint16_t w0 = eeprom(0), w1 = eeprom(1), w2 = eeprom(2);
        lo = w0 | (uint32_t)w1 << 16;
        hi = w2;
        wr(RAL, lo);
        wr(RAH, hi | (1u << 31));
    }
    for (int i = 0; i < 4; i++) nic.mac[i] = (uint8_t)(lo >> (8 * i));
    nic.mac[4] = (uint8_t)hi;
    nic.mac[5] = (uint8_t)(hi >> 8);
    for (int i = 0; i < 128; i++) wr(MTA + i * 4, 0);

    rx = pmm_alloc_page();
    tx = pmm_alloc_page();
    if (!rx || !tx) return;
    memset(rx, 0, PAGE_SIZE);
    memset(tx, 0, PAGE_SIZE);
    for (int i = 0; i < NDESC; i += 2) {
        uint8_t *p = pmm_alloc_page(), *q = pmm_alloc_page();
        if (!p || !q) return;
        rxb[i] = p; rxb[i + 1] = p + 2048;
        txb[i] = q; txb[i + 1] = q + 2048;
    }
    for (int i = 0; i < NDESC; i++) { rx[i].addr = (uint64_t)rxb[i]; tx[i].status = 1; }
    wr(RDBAL, (uint32_t)(uint64_t)rx); wr(RDBAH, 0);
    wr(RDLEN, NDESC * 16);
    wr(RDH, 0); wr(RDT, NDESC - 1);
    wr(RCTL, (1u << 1) | (1u << 15) | (1u << 26));          /* EN | yayin | CRC'yi at, 2 KB tampon */
    wr(TDBAL, (uint32_t)(uint64_t)tx); wr(TDBAH, 0);
    wr(TDLEN, NDESC * 16);
    wr(TDH, 0); wr(TDT, 0);
    wr(TCTL, (1u << 1) | (1u << 3) | (15u << 4) | (64u << 12));
    wr(TIPG, 0x0060200A);

    nic.link = e_link;
    nic.send = e_send;
    nic.recv = e_recv;
    net_register_nic(&nic);
}
