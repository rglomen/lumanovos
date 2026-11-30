/* mv kaynak hedef - tasi/yeniden adlandir (sadece yol degisir, veri yerinde kalir) */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 3) { printf("kullanim: mv kaynak... hedef\n"); return 1; }
    int rc = 0;
    for (int i = 1; i < argc - 1; i++) {
        int r = rename(argv[i], argv[argc - 1]);
        if (r < 0) { printf("mv: %s -> %s: %s\n", argv[i], argv[argc - 1], strerror(r)); rc = 1; }
    }
    return rc;
}
