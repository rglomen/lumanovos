/* Donanim listesi (lsdev): PCI aygitlari, USB aygitlari ve diskler */
#include "abi.h"
#include "blk.h"
#include "drivers.h"
#include "lib.h"
#include "usb.h"
#include "net.h"

static const char *pci_kind(uint8_t c, uint8_t s, uint8_t pi, const char **drv) {
    *drv = "-";
    switch (c) {
    case 0x01:
        if (s == 0x01) { *drv = "ata"; return "IDE denetleyici"; }
        if (s == 0x06) { *drv = pi == 1 ? "ahci" : "-"; return "SATA denetleyici"; }
        if (s == 0x08) { *drv = pi == 2 ? "nvme" : "-"; return "NVMe denetleyici"; }
        return "Depolama denetleyici";
    case 0x02: return s == 0x00 ? "Ethernet" : s == 0x80 ? "Ag denetleyici" : "Ag";
    /* e1000 surucusu asagida aygit kimligine gore isaretlenir */
    case 0x03: *drv = "vesa"; return "Ekran karti";
    case 0x04: *drv = s == 0x03 ? "hda" : s == 0x01 ? "ac97" : "-"; return s == 0x03 ? "Ses (HD Audio)" : s == 0x01 ? "Ses (AC97)" : "Cokluortam";
    case 0x06: return s == 0x00 ? "Ana kopru" : s == 0x01 ? "ISA kopru" : s == 0x04 ? "PCI kopru" : "Kopru";
    case 0x0C:
        if (s == 0x03) {
            if (pi == 0x30) { *drv = "xhci"; return "USB 3 (xHCI)"; }
            if (pi == 0x20) { *drv = ehci_present() ? "ehci" : "-"; return "USB 2 (EHCI)"; }
            return pi == 0x10 ? "USB 1 (OHCI)" : "USB 1 (UHCI)";
        }
        if (s == 0x05) return "SMBus";
        return "Seri veri yolu";
    case 0x08: return "Sistem aygiti";
    case 0x0D: return "Kablosuz";
    }
    return "Diger";
}

static const char *pci_name(uint16_t v, uint16_t d) {
    static char buf[24];
    switch (v) {
    case 0x8086: ksnprintf(buf, sizeof buf, "Intel %04x", d); break;
    case 0x1022: ksnprintf(buf, sizeof buf, "AMD %04x", d); break;
    case 0x10DE: ksnprintf(buf, sizeof buf, "NVIDIA %04x", d); break;
    case 0x10EC: ksnprintf(buf, sizeof buf, "Realtek %04x", d); break;
    case 0x1234: ksnprintf(buf, sizeof buf, "QEMU/Bochs %04x", d); break;
    case 0x1B36: ksnprintf(buf, sizeof buf, "QEMU %04x", d); break;
    case 0x1AF4: ksnprintf(buf, sizeof buf, "VirtIO %04x", d); break;
    case 0x80EE: ksnprintf(buf, sizeof buf, "VirtualBox %04x", d); break;
    case 0x15AD: ksnprintf(buf, sizeof buf, "VMware %04x", d); break;
    case 0x1013: ksnprintf(buf, sizeof buf, "Cirrus %04x", d); break;
    default:     ksnprintf(buf, sizeof buf, "%04x:%04x", v, d); break;
    }
    return buf;
}

int devlist(struct lum_devinfo *out, int max) {
    int n = 0;
    for (int i = 0; i < pci_count() && n < max; i++) {
        const struct pci_dev *pd = pci_get(i);
        if (!pd) continue;
        const char *drv;
        struct lum_devinfo *o = &out[n++];
        memset(o, 0, sizeof *o);
        strlcpy(o->bus, "PCI", sizeof o->bus);
        strlcpy(o->kind, pci_kind(pd->cls, pd->sub, pd->prog_if, &drv), sizeof o->kind);
        uint16_t ven = pd->vendor, did = pd->device;
        ksnprintf(o->name, sizeof o->name, "%02x:%02x.%d %s", pd->bus, pd->dev, pd->fn, pci_name(ven, did));
        const char *wn, *wf;
        if (wifi_identify(ven, did, pd->cls, pd->sub, &wn, &wf)) {
            strlcpy(o->kind, "Kablosuz ag", sizeof o->kind);
            ksnprintf(o->name, sizeof o->name, "%02x:%02x.%d %s", pd->bus, pd->dev, pd->fn, wn);
            ksnprintf(o->driver, sizeof o->driver, "- (%s)", wf);
            continue;
        }
        if (pd->cls == 0x02 && net_present()) {
            if (ven == 0x8086) drv = "e1000";
            else if (ven == 0x10EC && did == 0x8139) drv = "rtl8139";
            else if (ven == 0x10EC) drv = "rtl8169";
            else if (ven == 0x1AF4 && did == 0x1000) drv = "virtio-net";
        } else if (ven == 0x1AF4 && did == 0x1001) {
            drv = "virtio-blk";
            strlcpy(o->kind, "VirtIO blok", sizeof o->kind);
        } else if (pd->cls == 0x03) {
            if (ven == 0x15AD && did == 0x0405) drv = "vmware-svga";
            else if ((ven == 0x1234 && did == 0x1111) || (ven == 0x80EE && did == 0xBEEF)) drv = "bochs-bga";
        }
        strlcpy(o->driver, drv, sizeof o->driver);
    }
    for (int i = 0; i < ehci_dev_count() && n < max; i++) {
        const struct ehci_dev_info *ed = ehci_get_dev(i);
        if (!ed || !ed->present) continue;
        struct lum_devinfo *o = &out[n++];
        memset(o, 0, sizeof *o);
        strlcpy(o->bus, "USB2", sizeof o->bus);
        strlcpy(o->kind, ed->kind, sizeof o->kind);
        ksnprintf(o->name, sizeof o->name, "%d %s", ed->port, ed->product);
        strlcpy(o->driver, "ehci", sizeof o->driver);
    }
    for (int i = 0; n < max; i++) {
        struct usb_dev *d = usb_get(i);
        if (!d) break;
        if (!d->present) continue;
        struct lum_devinfo *o = &out[n++];
        memset(o, 0, sizeof *o);
        strlcpy(o->bus, "USB", sizeof o->bus);
        strlcpy(o->kind, d->driver[0] ? d->driver : "aygit", sizeof o->kind);
        if (d->parent) ksnprintf(o->name, sizeof o->name, "%d.%d %s", d->port, d->parent_port, d->product);
        else ksnprintf(o->name, sizeof o->name, "%d %s", d->port, d->product);
        strlcpy(o->driver, d->driver[0] ? "usb" : "-", sizeof o->driver);
    }
    for (int i = 0; i < blk_count() && n < max; i++) {
        struct blkdev *b = blk_get(i);
        if (b->gone || (b->kind == BLK_RAM && !b->sectors)) continue;
        struct lum_devinfo *o = &out[n++];
        memset(o, 0, sizeof *o);
        strlcpy(o->bus, "Disk", sizeof o->bus);
        ksnprintf(o->kind, sizeof o->kind, "%s %lu MB", b->name, b->sectors / 2048);
        strlcpy(o->name, b->kind == BLK_PART ? "LumanovOS bolumu" : b->model, sizeof o->name);
        strlcpy(o->driver, b->kind == BLK_ATA ? "ata" : b->kind == BLK_AHCI ? "ahci" : b->kind == BLK_USB ? "usb-depolama"
                           : b->kind == BLK_NVME ? "nvme" : b->kind == BLK_VIRTIO ? "virtio-blk"
                           : b->kind == BLK_RAM ? "ramdisk" : "mbr", sizeof o->driver);
    }
    return n;
}
