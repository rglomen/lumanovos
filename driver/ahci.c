/* AHCI (SATA) disk surucusu - gercek PC'lerin ve VirtualBox'in varsayilan
 * disk denetleyicisi. Yoklama (polling) ile, her portta tek komut yuvasi;
 * READ/WRITE DMA EXT (48-bit LBA). Her disk "sataN" olarak kaydedilir. */
#include "blk.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"

#define HBA_CAP   0x00
#define HBA_GHC   0x04
#define HBA_IS    0x08
#define HBA_PI    0x0C
#define HBA_CAP2  0x24
#define HBA_BOHC  0x28

#define P_CLB   0x00
#define P_CLBU  0x04
#define P_FB    0x08
#define P_FBU   0x0C
#define P_IS    0x10
#define P_IE    0x14
#define P_CMD   0x18
#define P_TFD   0x20
#define P_SIG   0x24
#define P_SSTS  0x28
#define P_SERR  0x30
#define P_CI    0x38

#define CMD_ST  (1u << 0)
#define CMD_FRE (1u << 4)
#define CMD_FR  (1u << 14)
#define CMD_CR  (1u << 15)

struct cmd_hdr { uint32_t flags, prdbc, ctba, ctbau, rsv[4]; };
struct prd     { uint32_t dba, dbau, rsv, dbc; };
struct cmd_tbl { uint8_t cfis[64], acmd[16], rsv[48]; struct prd prdt[1]; };

struct aport {
    volatile uint8_t *r;
    struct cmd_hdr   *clb;
    struct cmd_tbl   *tbl;
    struct blkdev     dev;
};

#define MAX_PORTS 8
static struct aport ports[MAX_PORTS];
static int nports;

static inline uint32_t rd(volatile uint8_t *b, int off) { return *(volatile uint32_t *)(b + off); }
static inline void wr(volatile uint8_t *b, int off, uint32_t v) { *(volatile uint32_t *)(b + off) = v; }

static bool wait_clear(volatile uint8_t *b, int off, uint32_t mask) {
    for (int i = 0; i < 1000000; i++) if (!(rd(b, off) & mask)) return true;
    return false;
}

static void port_stop(volatile uint8_t *p) {
    wr(p, P_CMD, rd(p, P_CMD) & ~CMD_ST);
    wait_clear(p, P_CMD, CMD_CR);
    wr(p, P_CMD, rd(p, P_CMD) & ~CMD_FRE);
    wait_clear(p, P_CMD, CMD_FR);
}

static void port_start(volatile uint8_t *p) {
    wait_clear(p, P_CMD, CMD_CR);
    wr(p, P_CMD, rd(p, P_CMD) | CMD_FRE);
    wr(p, P_CMD, rd(p, P_CMD) | CMD_ST);
}

static int command(struct aport *a, uint8_t cmd, uint64_t lba, uint32_t count, void *buf, bool write) {
    volatile uint8_t *p = a->r;
    if (!wait_clear(p, P_TFD, 0x88)) return -1;          /* BSY | DRQ */
    struct cmd_hdr *h = &a->clb[0];
    h->flags = 5 | (write ? 1u << 6 : 0) | (1u << 16);   /* CFL=5 dword, PRDTL=1 */
    h->prdbc = 0;
    struct cmd_tbl *t = a->tbl;
    memset(t, 0, sizeof *t);
    uint8_t *f = t->cfis;
    f[0] = 0x27;                                         /* Host -> Device FIS */
    f[1] = 0x80;                                         /* komut */
    f[2] = cmd;
    f[4] = (uint8_t)lba;
    f[5] = (uint8_t)(lba >> 8);
    f[6] = (uint8_t)(lba >> 16);
    f[7] = 0x40;                                         /* LBA kipi */
    f[8] = (uint8_t)(lba >> 24);
    f[9] = (uint8_t)(lba >> 32);
    f[10] = (uint8_t)(lba >> 40);
    f[12] = (uint8_t)count;
    f[13] = (uint8_t)(count >> 8);
    t->prdt[0].dba = (uint32_t)(uint64_t)buf;
    t->prdt[0].dbau = (uint32_t)((uint64_t)buf >> 32);
    t->prdt[0].dbc = (count ? count * 512 : 512) - 1;
    __asm__ volatile("" ::: "memory");
    wr(p, P_IS, 0xFFFFFFFF);
    wr(p, P_CI, 1);
    for (int i = 0; i < 20000000; i++) {
        if (!(rd(p, P_CI) & 1)) break;
        if (rd(p, P_IS) & (1u << 30)) return -1;         /* gorev dosyasi hatasi */
    }
    if (rd(p, P_CI) & 1) return -1;
    if (rd(p, P_TFD) & 0x01) return -1;
    return 0;
}

static int ahci_rw(struct blkdev *d, uint64_t lba, uint32_t n, void *buf, bool write) {
    struct aport *a = d->priv;
    uint8_t *b = buf;
    while (n) {
        uint32_t c = n > 128 ? 128 : n;
        if (command(a, write ? 0x35 : 0x25, lba, c, b, write) < 0) return -1;
        lba += c;
        n -= c;
        b += c * 512;
    }
    return 0;
}

static int ahci_read(struct blkdev *d, uint64_t lba, uint32_t n, void *buf) { return ahci_rw(d, lba, n, buf, false); }
static int ahci_write(struct blkdev *d, uint64_t lba, uint32_t n, const void *buf) {
    return ahci_rw(d, lba, n, (void *)buf, true);
}

static void probe_port(volatile uint8_t *p) {
    uint32_t ssts = rd(p, P_SSTS);
    if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) return;   /* aygit yok / uyuyor */
    if (rd(p, P_SIG) != 0x00000101) return;                      /* SATA disk degil (ATAPI vb.) */
    if (nports >= MAX_PORTS) return;
    uint8_t *mem = pmm_alloc_page();                             /* 1 KB liste + 256 B FIS + tablo */
    uint16_t *id = kmalloc(512);
    if (!mem || !id) return;
    memset(mem, 0, PAGE_SIZE);
    struct aport *a = &ports[nports];
    a->r = p;
    a->clb = (struct cmd_hdr *)mem;
    a->tbl = (struct cmd_tbl *)(mem + 2048);
    port_stop(p);
    wr(p, P_CLB, (uint32_t)(uint64_t)mem);
    wr(p, P_CLBU, 0);
    wr(p, P_FB, (uint32_t)(uint64_t)(mem + 1024));
    wr(p, P_FBU, 0);
    a->clb[0].ctba = (uint32_t)(uint64_t)a->tbl;
    a->clb[0].ctbau = 0;
    wr(p, P_SERR, 0xFFFFFFFF);
    wr(p, P_IS, 0xFFFFFFFF);
    wr(p, P_IE, 0);
    port_start(p);

    if (command(a, 0xEC, 0, 0, id, false) < 0) { kfree(id); return; }   /* IDENTIFY */
    struct blkdev *d = &a->dev;
    ksnprintf(d->name, sizeof d->name, "sata%d", nports);
    d->kind = BLK_AHCI;
    if (id[83] & (1 << 10))
        d->sectors = id[100] | (uint64_t)id[101] << 16 | (uint64_t)id[102] << 32 | (uint64_t)id[103] << 48;
    else
        d->sectors = id[60] | ((uint32_t)id[61] << 16);
    for (int i = 0; i < 20; i++) {
        d->model[i * 2] = (char)(id[27 + i] >> 8);
        d->model[i * 2 + 1] = (char)(id[27 + i] & 0xFF);
    }
    d->model[40] = '\0';
    for (int i = 39; i >= 0 && d->model[i] == ' '; i--) d->model[i] = '\0';
    kfree(id);
    d->read = ahci_read;
    d->write = ahci_write;
    d->priv = a;
    nports++;
    if (d->sectors) blk_register(d);
}

void ahci_init(void) {
    struct pci_dev pd;
    for (int n = 0; pci_find(-1, -1, 0x01, 0x06, n, &pd); n++) {
        if (pd.prog_if != 0x01) continue;
        uint32_t bar = pci_bar(&pd, 5) & ~0xFFFu;
        if (!bar) continue;
        pci_enable_bus_master(&pd);
        volatile uint8_t *hba = (volatile uint8_t *)(uint64_t)bar;
        /* BIOS'tan sahipligi devral */
        if (rd(hba, HBA_CAP2) & 1) {
            wr(hba, HBA_BOHC, rd(hba, HBA_BOHC) | 2);
            for (int i = 0; i < 1000000 && (rd(hba, HBA_BOHC) & 1); i++) {}
        }
        wr(hba, HBA_GHC, rd(hba, HBA_GHC) | (1u << 31));     /* AHCI kipi */
        uint32_t pi = rd(hba, HBA_PI);
        for (int i = 0; i < 32; i++)
            if (pi & (1u << i)) probe_port(hba + 0x100 + i * 0x80);
    }
}
