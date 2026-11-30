/* VirtIO-Net (1AF4:1000) sanal ag karti surucusu.
 * KVM, Proxmox, QEMU (-device virtio-net-pci) ve bulut sunuculari icin
 * yuksek verimli yari-sanallastirilmis (paravirtual) Ethernet surucusu. */
#include "net.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define VIO_HOST_FEAT  0x00
#define VIO_GUEST_FEAT 0x04
#define VIO_QADDR      0x08
#define VIO_QSIZE      0x0C
#define VIO_QSEL       0x0E
#define VIO_QNOTIFY    0x10
#define VIO_STATUS     0x12
#define VIO_ISR        0x13
#define VIO_MAC        0x14
#define VIO_NET_STATUS 0x1A

#define VRING_F_WRITE  2u
#define RX_BUFS        32
#define HDR_LEN        10

struct vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

struct vring_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[];
} __attribute__((packed));

struct vring_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed));

struct vring_used {
    uint16_t flags;
    uint16_t idx;
    struct vring_used_elem ring[];
} __attribute__((packed));

struct virtq {
    uint16_t sz;
    uint16_t last_used;
    volatile struct vring_desc  *desc;
    volatile struct vring_avail *avail;
    volatile struct vring_used  *used;
};

static uint16_t io;
static bool has_status_feat;
static struct virtq rxq, txq;
static uint8_t *rx_bufs[RX_BUFS];
static uint8_t *tx_pkt;
static struct nic nic = {.name = "VirtIO-Net"};

static bool setup_vq(uint16_t idx, struct virtq *q) {
    outw(io + VIO_QSEL, idx);
    uint16_t sz = inw(io + VIO_QSIZE);
    if (!sz || sz > 1024) return false;
    size_t part1 = ALIGN_UP((size_t)sz * 16 + 6 + (size_t)sz * 2, PAGE_SIZE);
    size_t part2 = ALIGN_UP(6 + (size_t)sz * 8, PAGE_SIZE);
    size_t pages = (part1 + part2) / PAGE_SIZE;
    uint8_t *mem = pmm_alloc_pages(pages);
    if (!mem) return false;
    memset(mem, 0, pages * PAGE_SIZE);
    q->sz = sz;
    q->last_used = 0;
    q->desc  = (volatile struct vring_desc *)mem;
    q->avail = (volatile struct vring_avail *)(mem + (size_t)sz * 16);
    q->used  = (volatile struct vring_used *)(mem + part1);
    outl(io + VIO_QADDR, (uint32_t)((uint64_t)mem >> 12));
    return true;
}

static bool vnet_link(void) {
    if (has_status_feat) return (inw(io + VIO_NET_STATUS) & 1u) != 0;
    return true;
}

static int vnet_send(const void *frame, int len) {
    if (len <= 0 || len > 1514) return -1;
    memset(tx_pkt, 0, HDR_LEN);
    memcpy(tx_pkt + HDR_LEN, frame, (size_t)len);
    txq.desc[0].addr  = (uint64_t)tx_pkt;
    txq.desc[0].len   = (uint32_t)(HDR_LEN + len);
    txq.desc[0].flags = 0;
    txq.desc[0].next  = 0;
    uint16_t aidx = txq.avail->idx;
    txq.avail->ring[aidx % txq.sz] = 0;
    __asm__ volatile("" ::: "memory");
    txq.avail->idx = (uint16_t)(aidx + 1);
    __asm__ volatile("" ::: "memory");
    outw(io + VIO_QNOTIFY, 1);
    for (int i = 0; i < 100000 && txq.used->idx == txq.last_used; i++) io_wait();
    if (txq.used->idx == txq.last_used) return -1;
    txq.last_used = txq.used->idx;
    return 0;
}

static int vnet_recv(void *buf) {
    if (rxq.last_used == rxq.used->idx) return 0;
    uint16_t uidx = rxq.last_used % rxq.sz;
    uint32_t id   = rxq.used->ring[uidx].id;
    uint32_t tlen = rxq.used->ring[uidx].len;
    rxq.last_used++;
    int flen = 0;
    if (id < RX_BUFS && tlen > HDR_LEN && tlen <= HDR_LEN + 1518) {
        flen = (int)(tlen - HDR_LEN);
        memcpy(buf, rx_bufs[id] + HDR_LEN, (size_t)flen);
    }
    if (id < RX_BUFS) {
        rxq.desc[id].addr  = (uint64_t)rx_bufs[id];
        rxq.desc[id].len   = 2048;
        rxq.desc[id].flags = VRING_F_WRITE;
        uint16_t aidx = rxq.avail->idx;
        rxq.avail->ring[aidx % rxq.sz] = (uint16_t)id;
        __asm__ volatile("" ::: "memory");
        rxq.avail->idx = (uint16_t)(aidx + 1);
        outw(io + VIO_QNOTIFY, 0);
    }
    (void)inb(io + VIO_ISR);
    return flen;
}

void virtio_net_init(void) {
    if (net_present()) return;
    struct pci_dev pd;
    if (!pci_find(0x1AF4, 0x1000, 0, 0, 0, &pd)) return;
    uint32_t b0 = pci_bar(&pd, 0);
    if (!(b0 & 1u)) return;
    io = (uint16_t)(b0 & ~3u);
    uint32_t cmd = pci_read(pd.bus, pd.dev, pd.fn, 4);
    pci_write(pd.bus, pd.dev, pd.fn, 4, cmd | 5u);

    outb(io + VIO_STATUS, 0);
    outb(io + VIO_STATUS, 1 | 2);                   /* ACKNOWLEDGE | DRIVER */
    uint32_t hf = inl(io + VIO_HOST_FEAT);
    uint32_t gf = hf & ((1u << 5) | (1u << 16));    /* MAC | STATUS */
    outl(io + VIO_GUEST_FEAT, gf);
    has_status_feat = (gf & (1u << 16)) != 0;

    if (gf & (1u << 5)) {
        for (int i = 0; i < 6; i++) nic.mac[i] = inb((uint16_t)(io + VIO_MAC + i));
    } else {
        static const uint8_t def[6] = {0x52, 0x54, 0x00, 0x4C, 0x55, 0x4D};
        memcpy(nic.mac, def, 6);
    }

    if (!setup_vq(0, &rxq) || !setup_vq(1, &txq)) { outb(io + VIO_STATUS, 0x80); return; }
    tx_pkt = pmm_alloc_page();
    if (!tx_pkt) { outb(io + VIO_STATUS, 0x80); return; }

    int cnt = RX_BUFS < rxq.sz ? RX_BUFS : rxq.sz;
    for (int i = 0; i < cnt; i += 2) {
        uint8_t *p = pmm_alloc_page();
        if (!p) { outb(io + VIO_STATUS, 0x80); return; }
        rx_bufs[i] = p;
        if (i + 1 < cnt) rx_bufs[i + 1] = p + 2048;
    }
    for (int i = 0; i < cnt; i++) {
        rxq.desc[i].addr  = (uint64_t)rx_bufs[i];
        rxq.desc[i].len   = 2048;
        rxq.desc[i].flags = VRING_F_WRITE;
        rxq.avail->ring[i] = (uint16_t)i;
    }
    __asm__ volatile("" ::: "memory");
    rxq.avail->idx = (uint16_t)cnt;
    outb(io + VIO_STATUS, 1 | 2 | 4);               /* DRIVER_OK */
    outw(io + VIO_QNOTIFY, 0);

    nic.link = vnet_link;
    nic.send = vnet_send;
    nic.recv = vnet_recv;
    net_register_nic(&nic);
}
