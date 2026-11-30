/* rm [-r] yol... - dosya/dizin sil */
#include "lum.h"

static int rm_rec(const char *path) {
    struct lum_stat st;
    int r = stat(path, &st);
    if (r < 0) return r;
    if (st.type == FT_DIR) {
        struct lum_dirent e;
        char child[LUM_PATH_MAX];
        while (readdir(path, 0, &e) > 0) {
            snprintf(child, sizeof child, "%s/%s", path, e.name);
            if ((r = rm_rec(child)) < 0) return r;
        }
    }
    return unlink(path);
}

int main(int argc, char **argv) {
    bool rec = false;
    int rc = 0, n = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r")) { rec = true; continue; }
        n++;
        struct lum_stat st;
        int r = stat(argv[i], &st);
        if (r == 0 && st.type == FT_DIR && !rec) r = -E_ISDIR;
        else if (r == 0) r = rec ? rm_rec(argv[i]) : unlink(argv[i]);
        if (r < 0) {
            printf("rm: %s: %s%s\n", argv[i], strerror(r), r == -E_ISDIR ? " (silmek icin -r)" : "");
            rc = 1;
        }
    }
    if (!n) { printf("kullanim: rm [-r] yol...\n"); return 1; }
    return rc;
}
