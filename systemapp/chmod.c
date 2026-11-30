/* chmod izin yol... - dosya izinlerini degistir (sekizlik: 644, 755, 700 ...)
 * Sadece dosyanin sahibi ya da root degistirebilir. */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 3) { printf("kullanim: chmod <sekizlik izin> yol...\n  orn: chmod 600 gizli.txt\n"); return 1; }
    int mode = 0;
    for (const char *p = argv[1]; *p; p++) {
        if (*p < '0' || *p > '7') { printf("chmod: gecersiz izin: %s\n", argv[1]); return 1; }
        mode = mode * 8 + (*p - '0');
    }
    int rc = 0;
    for (int i = 2; i < argc; i++) {
        int r = chmod(argv[i], mode & 0777);
        if (r < 0) { printf("chmod: %s: %s\n", argv[i], strerror(r)); rc = 1; }
    }
    return rc;
}
