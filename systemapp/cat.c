/* cat dosya... - dosya icerigini yazdir */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: cat dosya...\n"); return 1; }
    char buf[1024];
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) { printf("cat: %s: %s\n", argv[i], strerror(fd)); rc = 1; continue; }
        long n;
        while ((n = read(fd, buf, sizeof buf)) > 0) write(1, buf, (size_t)n);
        close(fd);
    }
    return rc;
}
