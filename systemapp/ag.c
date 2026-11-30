/* ag - ag arayuzu bilgisi (ifconfig benzeri). "ag yenile" DHCP'yi yeniler,
 * "ag saat" saati internetten (NTP) esitler. */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "yenile")) {
        printf("DHCP yenileniyor...\n");
        int r = net_dhcp();
        if (r < 0) { printf("ag: DHCP yaniti yok (%s)\n", strerror(r)); return 1; }
    }
    if (argc > 1 && !strcmp(argv[1], "saat")) {
        long t = net_ntp();
        if (t < 0) { printf("ag: NTP sunucusuna ulasilamadi (%s)\n", strerror((int)t)); return 1; }
        printf("Saat esitlendi (pool.ntp.org).\n");
        return 0;
    }
    struct lum_netinfo n;
    net_info(&n);
    if (!n.present) { printf("ag: ag karti bulunamadi\n"); return 1; }
    char a[16], m[16], g[16], d[16], rx[16], tx[16];
    ip_to_str(n.ip, a); ip_to_str(n.mask, m); ip_to_str(n.gw, g); ip_to_str(n.dns, d);
    format_size(n.rx_bytes, rx, sizeof rx);
    format_size(n.tx_bytes, tx, sizeof tx);
    printf("eth0: %s\n", n.driver);
    printf("  MAC       %02x:%02x:%02x:%02x:%02x:%02x\n", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    printf("  Baglanti  %s\n", n.link ? "kablo takili" : "kablo yok");
    if (n.configured) {
        printf("  IPv4      %s / %s\n", a, m);
        printf("  Ag gecidi %s\n", g);
        printf("  DNS       %s\n", d);
    } else {
        printf("  IPv4      adres alinamadi (DHCP)\n");
    }
    printf("  Alinan    %lu paket (%s)\n  Gonderilen %lu paket (%s)\n", n.rx_packets, rx, n.tx_packets, tx);
    return 0;
}
