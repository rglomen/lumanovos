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
#ifdef LUM_LINUX
    char kv[40] = "Linux";
    {
        char vb[160] = "";
        int fd = open("/proc/version", O_RDONLY);
        if (fd >= 0) { long n = read(fd, vb, sizeof vb - 1); if (n > 0) vb[n] = 0; close(fd); }
        char *v = strstr(vb, "version ");
        if (v) { v += 8; int k = 0; while (v[k] && v[k] != ' ' && k < 30) k++; snprintf(kv, sizeof kv, "Linux %.*s", k, v); }
    }
    printf("  | |__| |_| | | | | | | Kernel : %s\n", kv);
#else
    printf("  | |__| |_| | | | | | | Kernel : Lumanov monolitik cekirdek\n");
#endif
    printf("  |_____\\__,_|_| |_| |_| CPU    : %s (%u MHz)\n", si.cpu_brand, si.cpu_mhz);
    printf("                         Bellek : %s / %s\n", mu, mt);
#ifdef LUM_LINUX
    printf("                         Disk   : %s / %s (%s)\n", du, dt, fi.live ? "RAM, canli mod" : fi.device);
#else
    printf("                         Disk   : %s / %s (LumFS, CoW)\n", du, dt);
#endif
    printf("                         Surec  : %u\n", si.tasks);
    printf("                         Acik   : %lu dk %lu sn\n", s / 60, s % 60);
    return 0;
}
