/* about - sistem bilgisi */
#include "lum.h"

int main(void) {
    struct lum_sysinfo si;
    struct lum_fsinfo fi;
    sysinfo(&si);
    fsinfo(&fi);
    char mt[16], mu[16], dt[16], du[16];
    format_size(si.mem_total, mt, sizeof mt);
    format_size(si.mem_total - si.mem_free, mu, sizeof mu);
    format_size(fi.total_blocks * fi.block_size, dt, sizeof dt);
    format_size((fi.total_blocks - fi.free_blocks) * fi.block_size, du, sizeof du);
    uint64_t s = si.uptime_ms / 1000;
    printf("   _                     lumanov@lumanovos\n");
    printf("  | |   _   _ _ __ ___   -----------------\n");
    printf("  | |  | | | | '_ ` _ \\  Sistem : LumanovOS " LUM_VERSION " (x86_64)\n");
    printf("  | |__| |_| | | | | | | Kernel : Lumanov monolitik cekirdek\n");
    printf("  |_____\\__,_|_| |_| |_| CPU    : %s (%u MHz)\n", si.cpu_brand, si.cpu_mhz);
    printf("                         Bellek : %s / %s\n", mu, mt);
    printf("                         Disk   : %s / %s (LumFS, CoW)\n", du, dt);
    printf("                         Surec  : %u\n", si.tasks);
    printf("                         Acik   : %lu dk %lu sn\n", s / 60, s % 60);
    return 0;
}
