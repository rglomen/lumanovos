/* crash - bellek korumasi testi: kernel bellegine yazmaya calisir */
#include "lum.h"

int main(void) {
    printf("Kernel bellegine (0x100000) yazmayi deniyorum...\n");
    volatile uint64_t *kernel = (uint64_t *)0x100000;
    *kernel = 0xDEAD;
    printf("Bunu gormemelisin!\n");
    return 0;
}
