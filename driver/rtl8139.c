/* Realtek RTL8139 (10EC:8139) Fast Ethernet PCI surucusu.
 * QEMU (-nic model=rtl8139), eski anakartlar ve endustriyel PC'ler.
 * 8 KB + 16 + 1500 baytlik surekli RX halkasi ve 4 adet TX tanimlayicisi. */
#include "net.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define R_MAC0    0x00
#define R_TSD0    0x10
#define R_TSAD0   0x20
#define R_RBSTART 0x30
#define R_CR      0x37
#define R_CAPR    0x38
#define R_IMR     0x3C
#define R_ISR     0x3E
#define R_TCR     0x40
#define R_RCR     0x44
#define R_CONFIG1 0x52
#define R_MSR     0x58

#define RX_RING_LEN 8192u

static uint16_t io;
static uint8_t *rx_ring;
static uint8_t *tx_buf[4];
static uint32_t rx_off;
static int tx_cur;
static struct nic nic = {.name = "Realtek RTL8139"};

static bool r39_link(void) {
    return !(inb(io + R_MSR) & (1u << 2));      /* LinkB: 0 = hat aktif */
}

static int r39_send(const void *frame, int len) {
    if (len <= 0 || len > 1514) return -1;
    uint16_t tsd_port = (uint16_t)(io + R_TSD0 + tx_cur * 4);
    uint16_t tsa_port = (uint16_t)(io + R_TSAD0 + tx_cur * 4);
    /* onceki aktarimin tamamlanmasini bekle (OWN biti = 13) */
    for (int i = 0; i < 50000; i++) {
        uint32_t st = inl(tsd_port);
        if ((st & (1u << 13)) || (st & (1u << 15)) || !(st & 0x1FFFu)) break;
        io_wait();
    }
    int plen = len < 60 ? 60 : len;
    memcpy(tx_buf[tx_cur], frame, (size_t)len);
    if (plen > len) memset(tx_buf[tx_cur] + len, 0, (size_t)(plen - len));
    __asm__ volatile("" ::: "memory");
    outl(tsa_port, (uint32_t)(uint64_t)tx_buf[tx_cur]);
    outl(tsd_port, (uint32_t)plen);             /* OWN=0 baslatir, esik = 0 */
    tx_cur = (tx_cur + 1) & 3;
    return 0;
}

static int r39_recv(void *buf) {
    if (inb(io + R_CR) & 1u) return 0;          /* BUFE: RX halkasi bos */
    const uint8_t *p = rx_ring + rx_off;
    uint16_t status = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
    uint16_t pkt_len = (uint16_t)(p[2] | ((uint16_t)p[3] << 8));
    if (!(status & 1u) || pkt_len < 4 || pkt_len > 1522) {
        /* bozuk cerceve: aliciyi sifirla */
        uint8_t cr = inb(io + R_CR);
        outb(io + R_CR, cr & ~0x08u);
        rx_off = 0;
        outw(io + R_CAPR, 0xFFF0u);
        outb(io + R_CR, cr | 0x08u);
        outl(io + R_RCR, 0x0000008Fu);
        return 0;
    }
    int frame_len = (int)pkt_len - 4;           /* sondaki 4 baytlik CRC haric */
    /* WRAP=1 oldugu icin paket halka sonunu asarsa dogrudan devamindan okunur */
    if (frame_len <= 1518) memcpy(buf, p + 4, (size_t)frame_len);
    rx_off = ((rx_off + (uint32_t)pkt_len + 4u + 3u) & ~3u) % RX_RING_LEN;
    outw(io + R_CAPR, (uint16_t)(rx_off - 16u));
    outw(io + R_ISR, 0x0015u);
    return frame_len <= 1518 ? frame_len : 0;
}

void rtl8139_init(void) {
    if (net_present()) return;
    struct pci_dev pd;
    if (!pci_find(0x10EC, 0x8139, 0, 0, 0, &pd)) return;
    uint32_t b0 = pci_bar(&pd, 0);
    if (!(b0 & 1u)) return;
    io = (uint16_t)(b0 & ~3u);
    uint32_t cmd = pci_read(pd.bus, pd.dev, pd.fn, 4);
    pci_write(pd.bus, pd.dev, pd.fn, 4, cmd | 5u);  /* I/O + Bus Master */

    outb(io + R_CONFIG1, 0x00);                     /* LWAKE + PMEn ac */
    outb(io + R_CR, 0x10);                          /* yazilimsal sifirla */
    for (int i = 0; i < 1000 && (inb(io + R_CR) & 0x10); i++) pit_sleep_ms(1);

    for (int i = 0; i < 6; i++) nic.mac[i] = inb((uint16_t)(io + R_MAC0 + i));

    rx_ring = pmm_alloc_pages(3);                   /* 12 KB >= 8192 + 16 + 1500 */
    uint8_t *txp = pmm_alloc_pages(2);              /* 4 x 2 KB */
    if (!rx_ring || !txp) return;
    memset(rx_ring, 0, 3 * PAGE_SIZE);
    memset(txp, 0, 2 * PAGE_SIZE);
    for (int i = 0; i < 4; i++) tx_buf[i] = txp + i * 2048;

    rx_off = 0;
    tx_cur = 0;
    outw(io + R_IMR, 0x0000);
    outw(io + R_ISR, 0xFFFF);
    outl(io + R_RBSTART, (uint32_t)(uint64_t)rx_ring);
    outw(io + R_CAPR, 0xFFF0u);
    outb(io + R_CR, 0x0C);                          /* RE | TE */
    outl(io + R_TCR, 0x03000700u);                  /* IFG + 2048 bayt DMA */
    outl(io + R_RCR, 0x0000008Fu);                  /* AAP|APM|AM|AB + WRAP (8 KB) */

    nic.link = r39_link;
    nic.send = r39_send;
    nic.recv = r39_recv;
    net_register_nic(&nic);
}
