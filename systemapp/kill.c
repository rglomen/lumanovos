/* kill pid... */
#include "lum.h"

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: kill pid...\n"); return 1; }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        int r = kill(atoi(argv[i]));
        if (r < 0) { printf("kill: %s: %s\n", argv[i], strerror(r)); rc = 1; }
    }
    return rc;
}
