/* NVMe SSD surucusu (yeni dizustu/masaustu bilgisayarlarin M.2 diskleri).
 * Yonetim kuyrugu + tek G/C kuyrugu (64 girdi), yoklama ile. 1. ad alani
 * "nvmeN" blok aygiti olarak kaydedilir. Aktarimlar 4 KB'lik DMA sayfasi
 * uzerinden (tek PRP girdisi yeterli). */
#include "blk.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

#define QSIZE 64

struct nvme {
    volatile uint8_t *r;
    uint32_t dstrd;
    uint32_t *asq, *acq, *iosq, *iocq;
    uint16_t asq_tail, acq_head, iosq_tail, iocq_head;
    uint8_t  aphase, iophase;
    uint16_t cid;
    uint32_t lba_size;
    uint8_t *bounce;
    struct blkdev blk;
};

static int ncount;

static inline uint32_t r32(volatile uint8_t *b, int o) { return *(volatile uint32_t *)(b + o); }
static inline void w32(volatile uint8_t *b, int o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline uint64_t r64(volatile uint8_t *b, int o) { return r32(b, o) | (uint64_t)r32(b, o + 4) << 32; }
static inline void w64(volatile uint8_t *b, int o, uint64_t v) { w32(b, o, (uint32_t)v); w32(b, o + 4, (uint32_t)(v >> 32)); }

static void *page(void) { void *p = pmm_alloc_page(); if (p) memset(p, 0, PAGE_SIZE); return p; }

/* komutu kuyruga koy, tamamlanmayi yokla. q: 0 = yonetim, 1 = G/C */
static int submit(struct nvme *n, int q, uint32_t *cmd) {
    uint32_t *sq = q ? n->iosq : n->asq, *cq = q ? n->iocq : n->acq;
    uint16_t *tail = q ? &n->iosq_tail : &n->asq_tail, *head = q ? &n->iocq_head : &n->acq_head;
    uint8_t *phase = q ? &n->iophase : &n->aphase;
    uint16_t cid = ++n->cid;
    cmd[0] = (cmd[0] & 0xFFFF) | (uint32_t)cid << 16;
    memcpy(sq + *tail * 16, cmd, 64);
    *tail = (uint16_t)((*tail + 1) % QSIZE);
    __asm__ volatile("" ::: "memory");
    w32(n->r, 0x1000 + (2 * q) * (4 << n->dstrd), *tail);
    for (long i = 0; i < 5000000; i++) {
        volatile uint32_t *e = cq + *head * 4;
        if (((e[3] >> 16) & 1) == *phase) {
            uint16_t status = (uint16_t)(e[3] >> 17);
            *head = (uint16_t)((*head + 1) % QSIZE);
            if (!*head) *phase ^= 1;
            w32(n->r, 0x1000 + (2 * q + 1) * (4 << n->dstrd), *head);
            return status & 0x7FF ? -1 : 0;
        }
        io_wait();
    }
    return -1;
}

static int rw(struct blkdev *b, uint64_t lba, uint32_t cnt, void *buf, bool write) {
    struct nvme *n = b->priv;
    uint32_t per = PAGE_SIZE / n->lba_size;
    uint8_t *p = buf;
    while (cnt) {
        uint32_t c = cnt > per ? per : cnt;
        if (write) memcpy(n->bounce, p, c * n->lba_size);
        uint32_t cmd[16] = {0};
        cmd[0] = write ? 0x01 : 0x02;
        cmd[1] = 1;                                     /* ad alani 1 */
        cmd[6] = (uint32_t)(uint64_t)n->bounce;
        cmd[7] = (uint32_t)((uint64_t)n->bounce >> 32);
        cmd[10] = (uint32_t)lba;
        cmd[11] = (uint32_t)(lba >> 32);
        cmd[12] = c - 1;
        if (submit(n, 1, cmd) < 0) return -1;
        if (!write) memcpy(p, n->bounce, c * n->lba_size);
        p += c * n->lba_size;
        lba += c;
        cnt -= c;
    }
    return 0;
}

static int nv_read(struct blkdev *b, uint64_t lba, uint32_t c, void *buf) { return rw(b, lba, c, buf, false); }
static int nv_write(struct blkdev *b, uint64_t lba, uint32_t c, const void *buf) { return rw(b, lba, c, (void *)buf, true); }

static void probe(struct pci_dev *pd) {
    uint32_t bar0 = pci_bar(pd, 0);
    uint64_t base = bar0 & ~0xFULL;
    if ((bar0 & 6) == 4) base |= (uint64_t)pci_bar(pd, 1) << 32;
    if (!base || base >= 0x100000000ULL) return;
    pci_enable_bus_master(pd);
    struct nvme *n = kcalloc(1, sizeof *n);
    if (!n) return;
    n->r = (volatile uint8_t *)base;
    uint64_t cap = r64(n->r, 0);
    n->dstrd = (uint32_t)(cap >> 32) & 0xF;
    int to = (int)((cap >> 24) & 0xFF) * 500 + 500;    /* ms */

    w32(n->r, 0x14, r32(n->r, 0x14) & ~1u);            /* devre disi */
    for (int i = 0; i < to && (r32(n->r, 0x1C) & 1); i++) pit_sleep_ms(1);
    n->asq = page(); n->acq = page(); n->iosq = page(); n->iocq = page();
    n->bounce = page();
    if (!n->asq || !n->acq || !n->iosq || !n->iocq || !n->bounce) return;
    n->aphase = n->iophase = 1;
    w32(n->r, 0x24, (QSIZE - 1) << 16 | (QSIZE - 1)); /* AQA */
    w64(n->r, 0x28, (uint64_t)n->asq);
    w64(n->r, 0x30, (uint64_t)n->acq);
    w32(n->r, 0x14, 1u | 4u << 20 | 6u << 16);          /* EN, CQ 16 B, SQ 64 B, 4 KB sayfa */
    for (int i = 0; i < to && !(r32(n->r, 0x1C) & 1); i++) pit_sleep_ms(1);
    if (!(r32(n->r, 0x1C) & 1)) { kprintf("[nvme] denetleyici hazir olmadi\n"); return; }

    uint8_t *id = n->bounce;
    uint32_t cmd[16] = {0};
    cmd[0] = 0x06; cmd[6] = (uint32_t)(uint64_t)id; cmd[10] = 1;          /* Identify denetleyici */
    if (submit(n, 0, cmd) < 0) return;
    char model[41];
    memcpy(model, id + 24, 40);
    model[40] = '\0';
    for (int i = 39; i >= 0 && model[i] == ' '; i--) model[i] = '\0';

    memset(cmd, 0, sizeof cmd);
    cmd[0] = 0x06; cmd[1] = 1; cmd[6] = (uint32_t)(uint64_t)id; cmd[10] = 0;   /* Identify ad alani 1 */
    if (submit(n, 0, cmd) < 0) return;
    uint64_t nsze = *(uint64_t *)id;
    uint8_t fmt = id[26] & 0xF;
    uint32_t lbads = id[128 + fmt * 4 + 2];
    n->lba_size = 1u << lbads;
    if (n->lba_size != 512 || !nsze) { kprintf("[nvme] %u baytlik sektor desteklenmiyor\n", n->lba_size); return; }

    memset(cmd, 0, sizeof cmd);                         /* G/C tamamlama kuyrugu */
    cmd[0] = 0x05; cmd[6] = (uint32_t)(uint64_t)n->iocq; cmd[10] = (QSIZE - 1) << 16 | 1; cmd[11] = 1;
    if (submit(n, 0, cmd) < 0) return;
    memset(cmd, 0, sizeof cmd);                         /* G/C gonderme kuyrugu */
    cmd[0] = 0x01; cmd[6] = (uint32_t)(uint64_t)n->iosq; cmd[10] = (QSIZE - 1) << 16 | 1; cmd[11] = 1u << 16 | 1;
    if (submit(n, 0, cmd) < 0) return;

    struct blkdev *b = &n->blk;
    ksnprintf(b->name, sizeof b->name, "nvme%d", ncount++);
    strlcpy(b->model, model, sizeof b->model);
    b->kind = BLK_NVME;
    b->sectors = nsze;
    b->read = nv_read;
    b->write = nv_write;
    b->priv = n;
    blk_register(b);
}

void nvme_init(void) {
    struct pci_dev pd;
    for (int i = 0; pci_find(-1, -1, 0x01, 0x08, i, &pd); i++)
        if (pd.prog_if == 0x02) probe(&pd);
}
