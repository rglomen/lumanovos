/* =============================================================================
 *  Kablosuz ag kartlari: tanima (PCI + USB). Gercek baglanti icin karta ozel
 *  urun yazilimi (firmware) ve WPA2 yigini gerekir; bu surum karti tanir,
 *  modelini ve gereken surucu ailesini bildirir.
 * ============================================================================= */
#include "abi.h"
#include "drivers.h"
#include "lib.h"
#include "usb.h"

struct wid { uint16_t ven, dev; const char *name, *family; };
static const struct wid pci_ids[] = {
    {0x8086, 0x2723, "Intel Wi-Fi 6 AX200", "iwlwifi"}, {0x8086, 0x2725, "Intel Wi-Fi 6E AX210", "iwlwifi"},
    {0x8086, 0x51F0, "Intel Wi-Fi 6E AX211", "iwlwifi"}, {0x8086, 0x51F1, "Intel Wi-Fi 6E AX211", "iwlwifi"},
    {0x8086, 0x54F0, "Intel Wi-Fi 6E AX211", "iwlwifi"}, {0x8086, 0x7AF0, "Intel Wi-Fi 6E AX211", "iwlwifi"},
    {0x8086, 0x7A70, "Intel Wi-Fi 6E AX211", "iwlwifi"}, {0x8086, 0x272B, "Intel Wi-Fi 7 BE200", "iwlwifi"},
    {0x8086, 0xA0F0, "Intel Wi-Fi 6 AX201", "iwlwifi"}, {0x8086, 0x02F0, "Intel Wi-Fi 6 AX201", "iwlwifi"},
    {0x8086, 0x06F0, "Intel Wi-Fi 6 AX201", "iwlwifi"}, {0x8086, 0x34F0, "Intel Wi-Fi 6 AX201", "iwlwifi"},
    {0x8086, 0x43F0, "Intel Wi-Fi 6 AX201", "iwlwifi"}, {0x8086, 0x4DF0, "Intel Wi-Fi 6 AX201", "iwlwifi"},
    {0x8086, 0x2526, "Intel Wireless-AC 9260", "iwlwifi"}, {0x8086, 0x9DF0, "Intel Wireless-AC 9560", "iwlwifi"},
    {0x8086, 0xA370, "Intel Wireless-AC 9560", "iwlwifi"}, {0x8086, 0x31DC, "Intel Wireless-AC 9560", "iwlwifi"},
    {0x8086, 0x30DC, "Intel Wireless-AC 9560", "iwlwifi"}, {0x8086, 0x24FD, "Intel Wireless-AC 8265", "iwlwifi"},
    {0x8086, 0x24F3, "Intel Wireless-AC 8260", "iwlwifi"}, {0x8086, 0x24FB, "Intel Wireless-AC 3168", "iwlwifi"},
    {0x8086, 0x095A, "Intel Wireless-AC 7265", "iwlwifi"}, {0x8086, 0x095B, "Intel Wireless-AC 7265", "iwlwifi"},
    {0x8086, 0x08B1, "Intel Wireless-AC 7260", "iwlwifi"}, {0x8086, 0x08B2, "Intel Wireless-AC 7260", "iwlwifi"},
    {0x8086, 0x3165, "Intel Wireless-AC 3165", "iwlwifi"}, {0x8086, 0x3166, "Intel Wireless-AC 3165", "iwlwifi"},
    {0x8086, 0x0085, "Intel Centrino 6205", "iwlwifi"}, {0x8086, 0x0082, "Intel Centrino 6205", "iwlwifi"},
    {0x8086, 0x422B, "Intel Centrino 6300", "iwlwifi"}, {0x8086, 0x4238, "Intel Centrino 6300", "iwlwifi"},
    {0x8086, 0x0887, "Intel Centrino 2230", "iwlwifi"}, {0x8086, 0x0890, "Intel Centrino 2200", "iwlwifi"},
    {0x10EC, 0xC821, "Realtek RTL8821CE", "rtw88"}, {0x10EC, 0xC822, "Realtek RTL8822CE", "rtw88"},
    {0x10EC, 0xB822, "Realtek RTL8822BE", "rtw88"}, {0x10EC, 0xD723, "Realtek RTL8723DE", "rtw88"},
    {0x10EC, 0xB723, "Realtek RTL8723BE", "rtl8723be"}, {0x10EC, 0x8852, "Realtek RTL8852AE", "rtw89"},
    {0x10EC, 0xB852, "Realtek RTL8852BE", "rtw89"}, {0x10EC, 0xC852, "Realtek RTL8852CE", "rtw89"},
    {0x10EC, 0x818B, "Realtek RTL8192EE", "rtl8192ee"}, {0x10EC, 0x8179, "Realtek RTL8188EE", "rtl8188ee"},
    {0x10EC, 0x8176, "Realtek RTL8188CE", "rtl8192ce"}, {0x10EC, 0x8178, "Realtek RTL8192CE", "rtl8192ce"},
    {0x168C, 0x003E, "Qualcomm Atheros QCA6174", "ath10k"}, {0x168C, 0x0042, "Qualcomm Atheros QCA9377", "ath10k"},
    {0x168C, 0x0040, "Qualcomm Atheros QCA9880", "ath10k"}, {0x168C, 0x0036, "Qualcomm Atheros QCA9565", "ath9k"},
    {0x168C, 0x0034, "Qualcomm Atheros AR9462", "ath9k"}, {0x168C, 0x0032, "Qualcomm Atheros AR9485", "ath9k"},
    {0x168C, 0x0030, "Qualcomm Atheros AR93xx", "ath9k"}, {0x168C, 0x002B, "Qualcomm Atheros AR9285", "ath9k"},
    {0x168C, 0x002A, "Qualcomm Atheros AR928X", "ath9k"}, {0x168C, 0x001C, "Qualcomm Atheros AR242x", "ath5k"},
    {0x17CB, 0x1101, "Qualcomm QCA6390", "ath11k"}, {0x17CB, 0x1103, "Qualcomm WCN6855", "ath11k"},
    {0x17CB, 0x1107, "Qualcomm WCN7850", "ath12k"},
    {0x14E4, 0x43A0, "Broadcom BCM4360", "brcmfmac/wl"}, {0x14E4, 0x43B1, "Broadcom BCM4352", "wl"},
    {0x14E4, 0x43BA, "Broadcom BCM43602", "brcmfmac"}, {0x14E4, 0x4331, "Broadcom BCM4331", "b43"},
    {0x14E4, 0x4353, "Broadcom BCM43224", "brcmsmac"}, {0x14E4, 0x4357, "Broadcom BCM43225", "brcmsmac"},
    {0x14E4, 0x4727, "Broadcom BCM4313", "brcmsmac"}, {0x14E4, 0x43A3, "Broadcom BCM4350", "brcmfmac"},
    {0x14E4, 0x43DC, "Broadcom BCM4355", "brcmfmac"}, {0x14E4, 0x4464, "Broadcom BCM4364", "brcmfmac"},
    {0x14E4, 0x43B2, "Broadcom BCM4352", "wl"}, {0x14E4, 0x4365, "Broadcom BCM43142", "wl"},
    {0x14C3, 0x7961, "MediaTek MT7921", "mt7921e"}, {0x14C3, 0x0608, "MediaTek MT7921K", "mt7921e"},
    {0x14C3, 0x0616, "MediaTek MT7922", "mt7921e"}, {0x14C3, 0x7663, "MediaTek MT7663", "mt7615e"},
    {0x14C3, 0x7615, "MediaTek MT7615", "mt7615e"}, {0x14C3, 0x7925, "MediaTek MT7925", "mt7925e"},
    {0x1814, 0x3290, "Ralink RT3290", "rt2800pci"}, {0x1814, 0x5392, "Ralink RT5392", "rt2800pci"},
    {0, 0, 0, 0}
};

static const struct { uint16_t vid; const char *maker; } usb_wifi_vendors[] = {
    {0x0BDA, "Realtek"}, {0x148F, "Ralink/MediaTek"}, {0x0E8D, "MediaTek"}, {0x0CF3, "Atheros"}, {0x2357, "TP-Link"},
    {0x7392, "Edimax"}, {0x2001, "D-Link"}, {0x0B05, "ASUS"}, {0x0846, "Netgear"}, {0x13B1, "Linksys"}, {0x2604, "Tenda"},
    {0x0BC2, 0}, {0, 0}
};

static const char *pci_vendor(uint16_t v) {
    switch (v) {
    case 0x8086: return "Intel";
    case 0x10EC: return "Realtek";
    case 0x168C: case 0x17CB: return "Qualcomm";
    case 0x14E4: return "Broadcom";
    case 0x14C3: return "MediaTek";
    case 0x1814: return "Ralink";
    }
    return 0;
}

/* PCI aygiti kablosuz kart mi: model adi ve surucu ailesi */
bool wifi_identify(uint16_t ven, uint16_t dev, uint8_t cls, uint8_t sub, const char **name, const char **family) {
    for (int i = 0; pci_ids[i].ven; i++)
        if (pci_ids[i].ven == ven && pci_ids[i].dev == dev) { *name = pci_ids[i].name; *family = pci_ids[i].family; return true; }
    if ((cls == 0x02 && sub == 0x80) || cls == 0x0D) {
        static char b[40];
        const char *v = pci_vendor(ven);
        ksnprintf(b, sizeof b, "%s kablosuz %04x", v ? v : "Bilinmeyen", dev);
        *name = b;
        *family = "?";
        return true;
    }
    return false;
}

int wifi_list(struct lum_radio *out, int max) {
    int n = 0;
    for (int i = 0; i < pci_count() && n < max; i++) {
        const struct pci_dev *pd = pci_get(i);
        const char *name, *fam;
        if (!pd || !wifi_identify(pd->vendor, pd->device, pd->cls, pd->sub, &name, &fam)) continue;
        struct lum_radio *r = &out[n++];
        memset(r, 0, sizeof *r);
        r->type = RADIO_WIFI;
        strlcpy(r->name, name, sizeof r->name);
        ksnprintf(r->addr, sizeof r->addr, "PCI %02x:%02x.%d", pd->bus, pd->dev, pd->fn);
        ksnprintf(r->info, sizeof r->info, "tanindi; surucu yok (gereken: %s + urun yazilimi)", fam);
    }
    for (int i = 0; n < max; i++) {
        struct usb_dev *d = usb_get(i);
        if (!d) break;
        if (!d->present || d->driver[0]) continue;
        for (int k = 0; usb_wifi_vendors[k].vid; k++)
            if (usb_wifi_vendors[k].vid == d->vid && usb_wifi_vendors[k].maker) {
                struct lum_radio *r = &out[n++];
                memset(r, 0, sizeof *r);
                r->type = RADIO_WIFI;
                ksnprintf(r->name, sizeof r->name, "%s", d->product[0] ? d->product : usb_wifi_vendors[k].maker);
                ksnprintf(r->addr, sizeof r->addr, "USB %04x:%04x", d->vid, d->pid);
                ksnprintf(r->info, sizeof r->info, "olasi USB kablosuz adaptor (%s); surucu yok", usb_wifi_vendors[k].maker);
                break;
            }
    }
    return n;
}
