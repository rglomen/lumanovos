/* ATA (IDE) disk surucusu - birincil (0x1F0) ve ikincil (0x170) kanal,
 * her kanalda master/slave: en fazla 4 disk. Kesme kullanmaz (yoklama),
 * 28-bit LBA. Her disk "ataN" adiyla blok aygit olarak kaydedilir.
 * PCI IDE denetleyicisi bus-master destekliyorsa veri DMA ile aktarilir
 * (64 KB sicrama tamponu + tek PRD girdisi); hata olursa PIO'ya duser.
 * Sanal makinelerde PIO her kelime icin VM cikisi demektir: DMA cok daha hizli. */
#include "blk.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define REG_DATA   0
#define REG_COUNT  2
#define REG_LBA0   3
#define REG_LBA1   4
#define REG_LBA2   5
#define REG_DRIVE  6
#define REG_CMD    7
#define REG_STATUS 7

#define SR_BSY 0x80
#define SR_DF  0x20
#define SR_DRQ 0x08
#define SR_ERR 0x01

struct ata { uint16_t io, ctrl, bm; int slave; bool dma; struct blkdev dev; };
#define DMA_SECT 128                       /* tek DMA aktarimi: 64 KB */
static uint32_t *prdt;                     /* fiziksel = sanal (kimlik eslemesi), 4 GB alti */
static uint8_t *dma_buf;
static struct ata drives[4];
static const uint16_t io_base[2] = {0x1F0, 0x170}, ctrl_base[2] = {0x3F6, 0x376};

static void delay400(struct ata *a) { for (int i = 0; i < 4; i++) inb(a->ctrl); }

static int wait_bsy(struct ata *a) {
    for (int i = 0; i < 2000000; i++) if (!(inb(a->io + REG_STATUS) & SR_BSY)) return 0;
    return -1;
}

static int wait_drq(struct ata *a) {
    for (int i = 0; i < 2000000; i++) {
        uint8_t s = inb(a->io + REG_STATUS);
        if (s & (SR_ERR | SR_DF)) return -1;
        if (!(s & SR_BSY) && (s & SR_DRQ)) return 0;
    }
    return -1;
}

static int setup(struct ata *a, uint32_t lba, uint8_t count, uint8_t cmd) {
    if (wait_bsy(a) < 0) return -1;
    outb(a->io + REG_DRIVE, 0xE0 | (a->slave << 4) | ((lba >> 24) & 0x0F));
    delay400(a);
    outb(a->io + REG_COUNT, count);
    outb(a->io + REG_LBA0, lba & 0xFF);
    outb(a->io + REG_LBA1, (lba >> 8) & 0xFF);
    outb(a->io + REG_LBA2, (lba >> 16) & 0xFF);
    outb(a->io + REG_CMD, cmd);
    return 0;
}

/* bus-master DMA ile en fazla DMA_SECT sektor; 0 = tamam */
static int dma_xfer(struct ata *a, uint32_t lba, uint32_t c, bool write) {
    prdt[0] = (uint32_t)(uintptr_t)dma_buf;
    prdt[1] = (c * 512 == 65536 ? 0 : c * 512) | 0x80000000u;    /* son girdi */
    outb(a->bm, 0);                                              /* dur */
    outl(a->bm + 4, (uint32_t)(uintptr_t)prdt);
    outb(a->bm + 2, inb(a->bm + 2) | 0x06);                      /* kesme + hata bitlerini temizle */
    outb(a->bm, write ? 0 : 0x08);                               /* yon: 8 = aygittan bellege */
    if (setup(a, lba, (uint8_t)(c == 256 ? 0 : c), write ? 0xCA : 0xC8) < 0) return -1;
    outb(a->bm, write ? 0x01 : 0x09);                            /* basla */
    int ok = -1;
    for (int i = 0; i < 20000000; i++) {
        uint8_t bs = inb(a->bm + 2);
        if (bs & 0x02) break;                                    /* DMA hatasi */
        if (!(bs & 0x01)) {                                      /* aktarim bitti */
            uint8_t st = inb(a->io + REG_STATUS);
            if (st & SR_BSY) continue;
            ok = (st & (SR_ERR | SR_DF)) ? -1 : 0;
            break;
        }
    }
    outb(a->bm, 0);
    outb(a->bm + 2, inb(a->bm + 2) | 0x06);
    return ok;
}

static int ata_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) {
    struct ata *a = d->priv;
    uint16_t *p = buf;
    if (a->dma) {
        uint8_t *dst = buf;
        while (n) {
            uint32_t c = n > DMA_SECT ? DMA_SECT : n;
            if (dma_xfer(a, (uint32_t)lba, c, false) < 0) { a->dma = false; kprintf("[ata] DMA hatasi, PIO'ya geciliyor\n"); break; }
            memcpy(dst, dma_buf, (size_t)c * 512);
            dst += (size_t)c * 512; lba += c; n -= c;
        }
        if (!n) return 0;
        p = (uint16_t *)dst;
    }
    while (n) {
        uint8_t c = n > 128 ? 128 : (uint8_t)n;
        if (setup(a, (uint32_t)lba, c, 0x20) < 0) return -1;
        for (int s = 0; s < c; s++) {
            delay400(a);
            if (wait_drq(a) < 0) return -1;
            uint64_t k = 256;
            __asm__ volatile("rep insw" : "+D"(p), "+c"(k) : "d"((uint16_t)(a->io + REG_DATA)) : "memory");
        }
        lba += c;
        n -= c;
    }
    return 0;
}

static int ata_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    struct ata *a = d->priv;
    const uint16_t *p = buf;
    if (a->dma) {
        const uint8_t *src = buf;
        while (n) {
            uint32_t c = n > DMA_SECT ? DMA_SECT : n;
            memcpy(dma_buf, src, (size_t)c * 512);
            if (dma_xfer(a, (uint32_t)lba, c, true) < 0) { a->dma = false; kprintf("[ata] DMA hatasi, PIO'ya geciliyor\n"); break; }
            src += (size_t)c * 512; lba += c; n -= c;
        }
        if (!n) { outb(a->io + REG_CMD, 0xE7); return wait_bsy(a); }
        p = (const uint16_t *)src;
    }
    while (n) {
        uint8_t c = n > 128 ? 128 : (uint8_t)n;
        if (setup(a, (uint32_t)lba, c, 0x30) < 0) return -1;
        for (int s = 0; s < c; s++) {
            delay400(a);
            if (wait_drq(a) < 0) return -1;
            for (int i = 0; i < 256; i++) outw(a->io + REG_DATA, *p++);
        }
        lba += c;
        n -= c;
    }
    outb(a->io + REG_CMD, 0xE7);            /* onbellegi diske yaz */
    return wait_bsy(a);
}

static void identify(struct ata *a, int idx) {
    outb(a->io + REG_DRIVE, 0xA0 | (a->slave << 4));
    delay400(a);
    outb(a->io + REG_COUNT, 0);
    outb(a->io + REG_LBA0, 0);
    outb(a->io + REG_LBA1, 0);
    outb(a->io + REG_LBA2, 0);
    outb(a->io + REG_CMD, 0xEC);            /* IDENTIFY */
    uint8_t s = inb(a->io + REG_STATUS);
    if (s == 0 || s == 0xFF) return;
    if (wait_bsy(a) < 0) return;
    if (inb(a->io + REG_LBA1) || inb(a->io + REG_LBA2)) return;   /* ATAPI (CD) vb. */
    if (wait_drq(a) < 0) return;
    uint16_t id[256];
    for (int i = 0; i < 256; i++) id[i] = inw(a->io + REG_DATA);
    struct blkdev *d = &a->dev;
    ksnprintf(d->name, sizeof d->name, "ata%d", idx);
    d->kind = BLK_ATA;
    d->sectors = id[60] | ((uint32_t)id[61] << 16);
    for (int i = 0; i < 20; i++) {
        d->model[i * 2] = (char)(id[27 + i] >> 8);
        d->model[i * 2 + 1] = (char)(id[27 + i] & 0xFF);
    }
    d->model[40] = '\0';
    for (int i = 39; i >= 0 && d->model[i] == ' '; i--) d->model[i] = '\0';
    a->dma = a->bm && (id[49] & 0x100);                 /* DMA destekli */
    d->read = ata_read;
    d->write = ata_write;
    d->priv = a;
    if (d->sectors) blk_register(d);
}

void ata_init(void) {
    /* PCI IDE (sinif 01:01) uyumluluk kipinde ve bus-master destekli mi? */
    uint16_t bm = 0;
    struct pci_dev pd;
    if (pci_find(-1, -1, 0x01, 0x01, 0, &pd) && (pd.prog_if & 0x80) && !(pd.prog_if & 0x05)) {
        uint32_t bar4 = pci_bar(&pd, 4);
        if ((bar4 & 1) && (bar4 & ~3u)) {
            prdt = pmm_alloc_page();
            dma_buf = pmm_alloc_pages(DMA_SECT * 512 / PAGE_SIZE);
            if (prdt && dma_buf && (uintptr_t)dma_buf + DMA_SECT * 512 <= 0x100000000ULL) {
                uint32_t c = pci_read(pd.bus, pd.dev, pd.fn, 0x04);
                pci_write(pd.bus, pd.dev, pd.fn, 0x04, c | 0x05);    /* G/C alani + bus master */
                bm = (uint16_t)(bar4 & ~3u);
            }
        }
    }
    for (int ch = 0; ch < 2; ch++) {
        if (inb(io_base[ch] + REG_STATUS) == 0xFF) continue;     /* kanal yok */
        outb(ctrl_base[ch], 0x02);                               /* nIEN: kesmeler kapali */
        for (int sl = 0; sl < 2; sl++) {
            struct ata *a = &drives[ch * 2 + sl];
            a->io = io_base[ch];
            a->ctrl = ctrl_base[ch];
            a->slave = sl;
            a->bm = bm ? (uint16_t)(bm + ch * 8) : 0;
            identify(a, ch * 2 + sl);
        }
    }
}
