/* lsdev - donanim listesi: PCI, USB ve diskler, hangi suruculerin bagli oldugu */
#include "lum.h"

static struct lum_devinfo d[128];

int main(void) {
    int n = devlist(d, 128);
    if (n < 0) { printf("lsdev: %s\n", strerror(n)); return 1; }
    printf("%-5s %-20s %-36s %s\n", "YOL", "TUR", "AYGIT", "SURUCU");
    for (int i = 0; i < n; i++) printf("%-5s %-20s %-36s %s\n", d[i].bus, d[i].kind, d[i].name, d[i].driver);
    return 0;
}
