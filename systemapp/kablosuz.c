/* kablosuz - kablosuz ag kartlari ve Bluetooth
 *   kablosuz        durum ve bilinen aygitlar
 *   kablosuz tara   Bluetooth taramasi (klasik + BLE, ~12 sn) */
#include "lum.h"

static struct lum_radio r[64];

static void show(void) {
    int n = radio_list(r, 64);
    if (n < 0) { printf("kablosuz: %s\n", strerror(n)); return; }
    int wifi = 0, bt = 0, devs = 0;
    for (int i = 0; i < n; i++) {
        if (r[i].type == RADIO_WIFI) {
            if (!wifi++) printf("Kablosuz ag kartlari:\n");
            printf("  %-34s %-16s %s\n", r[i].name, r[i].addr, r[i].info);
        }
    }
    if (!wifi) printf("Kablosuz ag karti bulunamadi.\n");
    for (int i = 0; i < n; i++) {
        if (r[i].type == RADIO_BT_ADAPTER) {
            bt++;
            printf("\nBluetooth adaptoru: %s  [%s]\n  durum: %s\n", r[i].name, r[i].addr, r[i].info);
        } else if (r[i].type == RADIO_BT_DEVICE) {
            if (!devs++) printf("  Yakindaki aygitlar:\n");
            if (r[i].rssi) printf("    %-17s %-28s %-34s %d dBm\n", r[i].addr, r[i].name, r[i].info, r[i].rssi);
            else printf("    %-17s %-28s %s\n", r[i].addr, r[i].name, r[i].info);
        }
    }
    if (!bt) printf("\nBluetooth adaptoru bulunamadi (USB Bluetooth adaptoru takin).\n");
    else if (!devs) printf("  (aygit listesi bos - 'kablosuz tara' ile tarayin)\n");
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "tara")) {
        if (radio_scan() < 0) { printf("Bluetooth adaptoru hazir degil.\n"); show(); return 1; }
        printf("Bluetooth taraniyor (12 sn)...\n");
        sleep_ms(12500);
        /* adsiz aygitlarin adlari sorulur */
        sleep_ms(1500);
    }
    show();
    return 0;
}
