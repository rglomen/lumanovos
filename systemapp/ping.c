/* ping - ICMP echo ile ulasilabilirlik testi */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: ping <adres|ad> [sayi]\n"); return 1; }
    int count = argc > 2 ? atoi(argv[2]) : 4;
    uint32_t ip;
    int r = net_resolve(argv[1], &ip);
    if (r < 0) { printf("ping: %s cozulemedi (%s)\n", argv[1], strerror(r)); return 1; }
    char s[16];
    ip_to_str(ip, s);
    printf("PING %s (%s)\n", argv[1], s);
    int ok = 0;
    for (int i = 0; i < count; i++) {
        long t = net_ping(ip, 2000);
        if (t >= 0) { printf("  %s: yanit, sure=%ld ms\n", s, t); ok++; }
        else printf("  %s: zaman asimi\n", s);
        if (i + 1 < count) sleep_ms(500);
    }
    printf("--- %d gonderildi, %d alindi, %%%d kayip\n", count, ok, (count - ok) * 100 / (count ? count : 1));
    return ok ? 0 : 1;
}
