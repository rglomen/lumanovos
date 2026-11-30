/* Blok aygit kaydi, MBR bolum tarayici ve RAM disk */
#include "blk.h"
#include "lib.h"
#include "mm.h"

#define MAX_BLK 16
#define PART_TYPE 0x7F              /* LumanovOS bolum tipi */

static struct blkdev *devs[MAX_BLK];
static int ndev;

void blk_register(struct blkdev *d) { if (ndev < MAX_BLK) devs[ndev++] = d; }
int blk_count(void) { return ndev; }
struct blkdev *blk_get(int i) { return i >= 0 && i < ndev ? devs[i] : 0; }

int blk_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) {
    if (lba + n > d->sectors || d->gone) return -1;
    return d->read(d, lba, n, buf);
}

int blk_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    if (lba + n > d->sectors || d->gone) return -1;
    return d->write(d, lba, n, buf);
}

/* ---- bolumler */
static int part_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) {
    if (d->parent->gone) d->gone = true;
    return blk_read(d->parent, d->base + lba, n, buf);
}
static int part_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    return blk_write(d->parent, d->base + lba, n, buf);
}

struct mbr_part { uint8_t boot, chs1[3], type, chs2[3]; uint32_t lba, count; } __attribute__((packed));

void blk_scan_partitions(void) {
    uint8_t *mbr = kmalloc(512);
    if (!mbr) return;
    int n = ndev;
    for (int i = 0; i < n; i++) {
        struct blkdev *d = devs[i];
        if (d->kind == BLK_PART || d->kind == BLK_RAM || d->scanned) continue;
        d->scanned = true;
        if (blk_read(d, 0, 1, mbr) < 0 || mbr[510] != 0x55 || mbr[511] != 0xAA) continue;
        struct mbr_part *pt = (struct mbr_part *)(mbr + 446);
        for (int k = 0; k < 4; k++) {
            if (pt[k].type != PART_TYPE || !pt[k].count || pt[k].lba + (uint64_t)pt[k].count > d->sectors) continue;
            struct blkdev *p = kcalloc(1, sizeof *p);
            if (!p) break;
            ksnprintf(p->name, sizeof p->name, "%sp%d", d->name, k + 1);
            strlcpy(p->model, d->model, sizeof p->model);
            p->kind = BLK_PART;
            p->parent = d;
            p->base = pt[k].lba;
            p->sectors = pt[k].count;
            p->read = part_read;
            p->write = part_write;
            blk_register(p);
        }
    }
    kfree(mbr);
}

/* ---- RAM disk: stage2'nin BIOS ile okudugu LumFS bolumu kopyasi */
static struct blkdev ram;
static uint8_t *ram_base;
static uint64_t ram_size;

static int ram_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) {
    (void)d;
    memcpy(buf, ram_base + lba * 512, (size_t)n * 512);
    return 0;
}
static int ram_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    (void)d;
    memcpy(ram_base + lba * 512, buf, (size_t)n * 512);
    return 0;
}

void ramdisk_init(uint64_t addr, uint64_t size) {
    if (!addr || size < 512) return;
    ram_base = (uint8_t *)addr;
    ram_size = size;
    strlcpy(ram.name, "ram0", sizeof ram.name);
    strlcpy(ram.model, "Canli kopya (RAM)", sizeof ram.model);
    ram.kind = BLK_RAM;
    ram.sectors = size / 512;
    ram.read = ram_read;
    ram.write = ram_write;
    blk_register(&ram);
}

void ramdisk_release(void) {
    if (!ram_base) return;
    pmm_free_pages(ram_base, ALIGN_UP(ram_size, PAGE_SIZE) / PAGE_SIZE);
    ram_base = 0;
    ram.sectors = 0;
}
