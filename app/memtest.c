/* memtest - malloc/free ve sbrk testi */
#include "lum.h"

int main(void) {
    enum { N = 200 };
    static char *p[N];
    size_t total = 0;
    for (int i = 0; i < N; i++) {
        size_t sz = 64 + (size_t)i * 97;
        p[i] = malloc(sz);
        if (!p[i]) { printf("malloc basarisiz (%d)\n", i); return 1; }
        memset(p[i], i & 0xFF, sz);
        total += sz;
    }
    for (int i = 0; i < N; i++) {
        size_t sz = 64 + (size_t)i * 97;
        for (size_t j = 0; j < sz; j++)
            if ((unsigned char)p[i][j] != (i & 0xFF)) { printf("bozulma: blok %d\n", i); return 1; }
    }
    for (int i = 0; i < N; i += 2) free(p[i]);
    for (int i = 1; i < N; i += 2) free(p[i]);
    char *big = malloc(4 * 1024 * 1024);
    if (!big) { printf("4 MB ayrilamadi\n"); return 1; }
    memset(big, 0xAB, 4 * 1024 * 1024);
    free(big);
    printf("memtest: %d blok (%lu KB) + 4 MB tek blok - hepsi dogru\n", N, total / 1024);
    return 0;
}
