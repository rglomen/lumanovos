/* PCI yapilandirma alani (port 0xCF8/0xCFC, "mekanizma 1")
 * Ilk taramada bulunan aygitlar onbellege alinir; yalnizca gercek PCI kopruleri
 * (06:04) varsa ikincil veri yollari taranir (HVF/KVM altinda ~250x hizlanma). */
#include "drivers.h"
#include "io.h"

#define MAX_PCI_CACHE 128

static struct pci_dev cache[MAX_PCI_CACHE];
static int ncache;
static bool scanned;
static uint8_t bus_seen[256];

static uint32_t addr(int bus, int dev, int fn, int off) {
    return 0x80000000u | (uint32_t)bus << 16 | (uint32_t)dev << 11 | (uint32_t)fn << 8 | (off & 0xFC);
}

uint32_t pci_read(int bus, int dev, int fn, int off) {
    outl(0xCF8, addr(bus, dev, fn, off));
    return inl(0xCFC);
}

void pci_write(int bus, int dev, int fn, int off, uint32_t v) {
    outl(0xCF8, addr(bus, dev, fn, off));
    outl(0xCFC, v);
}

static void scan_bus(int bus) {
    if (bus < 0 || bus >= 256 || bus_seen[bus]) return;
    bus_seen[bus] = 1;
    for (int dev = 0; dev < 32; dev++) {
        int fns = 1;
        for (int fn = 0; fn < fns; fn++) {
            uint32_t id = pci_read(bus, dev, fn, 0);
            if ((id & 0xFFFFu) == 0xFFFFu) continue;
            uint32_t hdr = pci_read(bus, dev, fn, 0x0C);
            if (fn == 0 && ((hdr >> 16) & 0x80u)) fns = 8;
            uint32_t cc = pci_read(bus, dev, fn, 0x08);
            uint8_t cls = (uint8_t)(cc >> 24), sub = (uint8_t)(cc >> 16), pif = (uint8_t)(cc >> 8);
            if (ncache < MAX_PCI_CACHE) {
                struct pci_dev *d = &cache[ncache++];
                d->bus = bus; d->dev = dev; d->fn = fn;
                d->vendor = (uint16_t)(id & 0xFFFFu);
                d->device = (uint16_t)(id >> 16);
                d->cls = cls; d->sub = sub; d->prog_if = pif;
            }
            if (cls == 0x06 && sub == 0x04) {
                uint32_t buses = pci_read(bus, dev, fn, 0x18);
                int sec = (int)((buses >> 8) & 0xFFu);
                int subb = (int)((buses >> 16) & 0xFFu);
                for (int b = sec; b <= subb && b < 256; b++) scan_bus(b);
            }
        }
    }
}

static void ensure_scan(void) {
    if (scanned) return;
    scanned = true;
    uint32_t h0 = pci_read(0, 0, 0, 0x0C);
    if ((h0 >> 16) & 0x80u) {
        for (int fn = 0; fn < 8; fn++) {
            if ((pci_read(0, 0, fn, 0) & 0xFFFFu) != 0xFFFFu) scan_bus(fn);
        }
    } else {
        scan_bus(0);
    }
}

int pci_count(void) {
    ensure_scan();
    return ncache;
}

const struct pci_dev *pci_get(int idx) {
    ensure_scan();
    return (idx >= 0 && idx < ncache) ? &cache[idx] : 0;
}

bool pci_find(int vendor, int device, int cls, int sub, int n, struct pci_dev *out) {
    ensure_scan();
    for (int i = 0; i < ncache; i++) {
        const struct pci_dev *d = &cache[i];
        bool match = vendor >= 0 ? ((int)d->vendor == vendor && (int)d->device == device)
                                 : ((int)d->cls == cls && (int)d->sub == sub);
        if (!match || n-- > 0) continue;
        *out = *d;
        return true;
    }
    return false;
}

uint32_t pci_bar(struct pci_dev *d, int i) { return pci_read(d->bus, d->dev, d->fn, 0x10 + i * 4); }

void pci_enable_bus_master(struct pci_dev *d) {
    uint32_t c = pci_read(d->bus, d->dev, d->fn, 0x04);
    pci_write(d->bus, d->dev, d->fn, 0x04, c | 0x06);       /* bellek alani + bus master */
}
