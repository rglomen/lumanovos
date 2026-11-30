/* AC'97 ses surucusu (Intel ICH ve uyumlular): VirtualBox'in varsayilan ses
 * karti, QEMU -device AC97 ve eski anakartlar. G/C portlari, 32'lik BDL. */
#include "sound.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"

static uint16_t nam, nabm;
static uint32_t *bdl;
static struct snd_drv drv = {.name = "AC'97 ses"};

static void ac_stop(void) {
    outb(nabm + 0x1B, 0);
    outb(nabm + 0x1B, 2);                       /* PCM cikisini sifirla */
    for (int i = 0; i < 1000 && (inb(nabm + 0x1B) & 2); i++) io_wait();
}

static int ac_start(void *buf, uint32_t bytes) {
    ac_stop();
    uint32_t samples = bytes / 2, n = 0;
    uint64_t a = (uint64_t)buf;
    while (samples && n < 32) {
        uint32_t c = samples > 0xFFFE ? 0xFFFE : samples;
        bdl[n * 2] = (uint32_t)a;
        bdl[n * 2 + 1] = c | (samples == c ? 1u << 30 : 0);     /* son girdide BUP: sessizlik */
        a += c * 2;
        samples -= c;
        n++;
    }
    outl(nabm + 0x10, (uint32_t)(uint64_t)bdl);
    outb(nabm + 0x15, (uint8_t)(n - 1));                        /* LVI */
    outb(nabm + 0x1B, 1);                                       /* calistir */
    return 0;
}

void ac97_init(void) {
    struct pci_dev pd;
    if (!pci_find(-1, -1, 0x04, 0x01, 0, &pd)) return;
    uint32_t b0 = pci_bar(&pd, 0), b1 = pci_bar(&pd, 1);
    if (!(b0 & 1) || !(b1 & 1)) return;                         /* MMIO kipli yeni ICH'ler: atla */
    nam = (uint16_t)(b0 & ~3u);
    nabm = (uint16_t)(b1 & ~3u);
    uint32_t c = pci_read(pd.bus, pd.dev, pd.fn, 4);
    pci_write(pd.bus, pd.dev, pd.fn, 4, c | 5);                 /* G/C + bus master */
    outl(nabm + 0x2C, 2);                                       /* soguk sifirlamayi birak */
    pit_sleep_ms(20);
    outw(nam + 0x00, 1);                                        /* karistiriciyi sifirla */
    pit_sleep_ms(5);
    outw(nam + 0x02, 0x0000);                                   /* ana ses: en yuksek, acik */
    outw(nam + 0x04, 0x0000);                                   /* kulaklik */
    outw(nam + 0x18, 0x0808);                                   /* PCM: 0 dB */
    if (inw(nam + 0x28) & 1) {                                  /* degisken hiz */
        outw(nam + 0x2A, inw(nam + 0x2A) | 1);
        outw(nam + 0x2C, 48000);
    }
    bdl = pmm_alloc_page();
    if (!bdl) return;
    memset(bdl, 0, PAGE_SIZE);
    drv.start = ac_start;
    drv.stop = ac_stop;
    snd_register(&drv);
}
