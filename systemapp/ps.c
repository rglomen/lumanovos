/* ps - calisan surecler */
#include "lum.h"

int main(void) {
    static const char *states[] = {"?", "hazir", "calisiyor", "uyuyor", "bekliyor", "zombi"};
    struct lum_procinfo p[64];
    int n = ps(p, 64);
    printf("  PID  PPID  DURUM       CPU(ms)  BELLEK    ISIM\n");
    for (int i = 0; i < n; i++) {
        char mem[16];
        if (p[i].user) format_size(p[i].mem_pages * 4096, mem, sizeof mem);
        else snprintf(mem, sizeof mem, "kernel");
        printf("%5d %5d  %-10s %8lu  %-9s %s\n", p[i].pid, p[i].ppid,
               p[i].state <= PS_ZOMBIE ? states[p[i].state] : "?", p[i].ticks * 10, mem, p[i].name);
    }
    return 0;
}
