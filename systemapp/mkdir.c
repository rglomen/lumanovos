/* mkdir [-p] dizin... */
#include "lum.h"

static int mkdir_p(const char *path) {
    char buf[LUM_PATH_MAX];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = '\0';
        int r = mkdir(buf);
        if (r < 0 && r != -E_EXIST) return r;
        *p = '/';
    }
    int r = mkdir(buf);
    return r == -E_EXIST ? 0 : r;
}

int main(int argc, char **argv) {
    bool parents = false;
    int rc = 0, n = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p")) { parents = true; continue; }
        n++;
        int r = parents ? mkdir_p(argv[i]) : mkdir(argv[i]);
        if (r < 0) { printf("mkdir: %s: %s\n", argv[i], strerror(r)); rc = 1; }
    }
    if (!n) { printf("kullanim: mkdir [-p] dizin...\n"); return 1; }
    return rc;
}
