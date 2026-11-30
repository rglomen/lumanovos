/* VirtIO-Blk (1AF4:1001) sanal blok diski surucusu.
 * KVM, Proxmox, UTM ve QEMU (-drive if=virtio) ortamlarinda yuksek hizli
 * yari-sanallastirilmis blok depolama saglar. */
#include "blk.h"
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
#define VIO_BLK_CAP    0x14

#define VRING_F_NEXT   1u
#define VRING_F_WRITE  2u
#define MAX_VBLK       4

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

struct vblk_req_hdr {
    uint32_t type;              /* 0 = okuma, 1 = yazma */
    uint32_t ioprio;
    uint64_t sector;
} __attribute__((packed));

struct vblk_ctrl {
    uint16_t io;
    uint16_t qsz;
    uint16_t last_used;
    volatile struct vring_desc  *desc;
    volatile struct vring_avail *avail;
    volatile struct vring_used  *used;
    struct vblk_req_hdr *hdr;
    volatile uint8_t    *status;
    uint8_t             *bounce;        /* 4 KB DMA ara tamponu (8 sektor) */
    struct blkdev        dev;
};

static struct vblk_ctrl ctrls[MAX_VBLK];
static int nvblk;

static int vblk_xfer(struct vblk_ctrl *c, bool wr, uint64_t lba, uint32_t n, void *buf) {
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        uint32_t chunk = n > 7 ? 7 : n;         /* bounce tamponunda hdr+status disinda 3.5 KB */
        uint32_t bytes = chunk * 512u;
        if (wr) memcpy(c->bounce, p, bytes);

        c->hdr->type   = wr ? 1u : 0u;
        c->hdr->ioprio = 0;
        c->hdr->sector = lba;
        *c->status     = 0xFF;

        c->desc[0].addr  = (uint64_t)c->hdr;
        c->desc[0].len   = sizeof(*c->hdr);
        c->desc[0].flags = VRING_F_NEXT;
        c->desc[0].next  = 1;

        c->desc[1].addr  = (uint64_t)c->bounce;
        c->desc[1].len   = bytes;
        c->desc[1].flags = VRING_F_NEXT | (wr ? 0 : VRING_F_WRITE);
        c->desc[1].next  = 2;

        c->desc[2].addr  = (uint64_t)c->status;
        c->desc[2].len   = 1;
        c->desc[2].flags = VRING_F_WRITE;
        c->desc[2].next  = 0;

        uint16_t aidx = c->avail->idx;
        c->avail->ring[aidx % c->qsz] = 0;
        __asm__ volatile("" ::: "memory");
        c->avail->idx = (uint16_t)(aidx + 1);
        __asm__ volatile("" ::: "memory");
        outw(c->io + VIO_QNOTIFY, 0);

        for (int i = 0; i < 500000 && c->used->idx == c->last_used; i++) io_wait();
        if (c->used->idx == c->last_used) return -1;
        c->last_used = c->used->idx;
        (void)inb(c->io + VIO_ISR);
        if (*c->status != 0) return -1;
        if (!wr) memcpy(p, c->bounce, bytes);

        lba += chunk;
        n   -= chunk;
        p   += bytes;
    }
    return 0;
}

static int vblk_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) {
    return vblk_xfer((struct vblk_ctrl *)d->priv, false, lba, n, buf);
}

static int vblk_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    return vblk_xfer((struct vblk_ctrl *)d->priv, true, lba, n, (void *)buf);
}

static void vblk_init_one(struct pci_dev *pd) {
    if (nvblk >= MAX_VBLK) return;
    uint32_t b0 = pci_bar(pd, 0);
    if (!(b0 & 1u)) return;
    uint16_t io = (uint16_t)(b0 & ~3u);
    uint32_t cmd = pci_read(pd->bus, pd->dev, pd->fn, 4);
    pci_write(pd->bus, pd->dev, pd->fn, 4, cmd | 5u);

    outb(io + VIO_STATUS, 0);
    outb(io + VIO_STATUS, 1 | 2);
    (void)inl(io + VIO_HOST_FEAT);
    outl(io + VIO_GUEST_FEAT, 0);

    outw(io + VIO_QSEL, 0);
    uint16_t qsz = inw(io + VIO_QSIZE);
    if (qsz < 4 || qsz > 1024) { outb(io + VIO_STATUS, 0x80); return; }

    size_t part1 = ALIGN_UP((size_t)qsz * 16 + 6 + (size_t)qsz * 2, PAGE_SIZE);
    size_t part2 = ALIGN_UP(6 + (size_t)qsz * 8, PAGE_SIZE);
    size_t pages = (part1 + part2) / PAGE_SIZE;
    uint8_t *vq_mem = pmm_alloc_pages(pages);
    uint8_t *io_pg  = pmm_alloc_page();
    if (!vq_mem || !io_pg) { outb(io + VIO_STATUS, 0x80); return; }
    memset(vq_mem, 0, pages * PAGE_SIZE);
    memset(io_pg, 0, PAGE_SIZE);

    outl(io + VIO_QADDR, (uint32_t)((uint64_t)vq_mem >> 12));
    uint64_t cap = (uint64_t)inl(io + VIO_BLK_CAP) | ((uint64_t)inl(io + VIO_BLK_CAP + 4) << 32);
    outb(io + VIO_STATUS, 1 | 2 | 4);
    if (!cap) return;

    struct vblk_ctrl *c = &ctrls[nvblk];
    memset(c, 0, sizeof *c);
    c->io        = io;
    c->qsz       = qsz;
    c->desc      = (volatile struct vring_desc *)vq_mem;
    c->avail     = (volatile struct vring_avail *)(vq_mem + (size_t)qsz * 16);
    c->used      = (volatile struct vring_used *)(vq_mem + part1);
    c->hdr       = (struct vblk_req_hdr *)io_pg;
    c->status    = io_pg + 32;
    c->bounce    = io_pg + 512;

    ksnprintf(c->dev.name, sizeof c->dev.name, "vd%c", 'a' + nvblk);
    strlcpy(c->dev.model, "VirtIO Blok Disk", sizeof c->dev.model);
    c->dev.kind    = BLK_VIRTIO;
    c->dev.sectors = cap;
    c->dev.read    = vblk_read;
    c->dev.write   = vblk_write;
    c->dev.priv    = c;
    nvblk++;
    blk_register(&c->dev);
}

void virtio_blk_init(void) {
    struct pci_dev pd;
    for (int n = 0; pci_find(0x1AF4, 0x1001, 0, 0, n, &pd); n++)
        vblk_init_one(&pd);
}
