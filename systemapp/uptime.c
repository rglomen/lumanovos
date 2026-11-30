/* uptime - calisma suresi */
#include "lum.h"

int main(void) {
    struct lum_sysinfo si;
    sysinfo(&si);
    uint64_t s = si.uptime_ms / 1000;
    printf("Calisma suresi: %lu sa %lu dk %lu sn, %u surec\n", s / 3600, s / 60 % 60, s % 60, si.tasks);
    return 0;
}
