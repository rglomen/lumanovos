/* mem - bellek kullanimi */
#include "lum.h"

int main(void) {
    struct lum_sysinfo si;
    sysinfo(&si);
    char t[16], u[16], f[16], ht[16], hu[16];
    format_size(si.mem_total, t, sizeof t);
    format_size(si.mem_total - si.mem_free, u, sizeof u);
    format_size(si.mem_free, f, sizeof f);
    format_size(si.heap_total, ht, sizeof ht);
    format_size(si.heap_used, hu, sizeof hu);
    printf("            Toplam      Kullanilan  Bos\n");
    printf("RAM:        %-11s %-11s %s\n", t, u, f);
#ifndef LUM_LINUX
    printf("Kernel heap: %-10s %s\n", ht, hu);
#else
    (void)ht; (void)hu;
#endif
    printf("Surec sayisi: %u\n", si.tasks);
    return 0;
}
