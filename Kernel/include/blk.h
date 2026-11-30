#pragma once
/* Blok aygit katmani: ATA, AHCI (SATA), RAM disk ve MBR bolumleri ayni
 * arayuzle (512 byte'lik sektorler) gorunur. LumFS bunun ustunde calisir. */
#include <stdint.h>
#include <stdbool.h>

enum { BLK_ATA = 1, BLK_AHCI, BLK_RAM, BLK_PART, BLK_USB, BLK_NVME, BLK_VIRTIO };

struct blkdev {
    char     name[16];
    char     model[41];
    int      kind;
    uint64_t sectors;
    int    (*read)(struct blkdev *d, uint64_t lba, uint32_t n, void *buf);
    int    (*write)(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf);
    void    *priv;
    struct blkdev *parent;          /* bolumler icin */
    uint64_t base;                  /* bolumun ust aygittaki baslangici */
    bool     scanned;               /* bolum tablosu okundu */
    bool     gone;                  /* aygit cikarildi (USB) */
};

void           blk_register(struct blkdev *d);
int            blk_count(void);
struct blkdev *blk_get(int i);
int            blk_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf);
int            blk_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf);
void           blk_scan_partitions(void);

/* suruculer */
void ata_init(void);
void ahci_init(void);
void nvme_init(void);
void virtio_blk_init(void);
void ramdisk_init(uint64_t addr, uint64_t size);
void ramdisk_release(void);         /* gerekmiyorsa bellegi geri ver */
