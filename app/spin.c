/* spin [saniye] - CPU'yu mesgul eder (zamanlayici testi, Ctrl+C ile durdur) */
#include "lum.h"

int main(int argc, char **argv) {
    int secs = argc > 1 ? atoi(argv[1]) : 5;
    struct lum_sysinfo si;
    sysinfo(&si);
    uint64_t end = si.uptime_ms + (uint64_t)secs * 1000, loops = 0;
    volatile uint64_t x = 0;
    do {
        for (int i = 0; i < 1000000; i++) x += (uint64_t)i;
        loops++;
        sysinfo(&si);
    } while (si.uptime_ms < end);
    printf("[spin %d] %d sn bitti, %lu milyon dongu\n", getpid(), secs, loops);
    return 0;
}
