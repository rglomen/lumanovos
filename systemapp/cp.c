/* cp kaynak hedef - APFS tarzi aninda kopya (klon).
 * Veri kopyalanmaz: yeni dosya ayni bloklari paylasir, sadece degisen
 * bloklar ayrisir (copy-on-write). Dizinler de klonlanabilir. */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 3) { printf("kullanim: cp kaynak... hedef\n"); return 1; }
    int rc = 0;
    for (int i = 1; i < argc - 1; i++) {
        int r = clone(argv[i], argv[argc - 1]);
        if (r < 0) { printf("cp: %s -> %s: %s\n", argv[i], argv[argc - 1], strerror(r)); rc = 1; }
    }
    return rc;
}
