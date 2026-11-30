/* ls [-l] [yol] - dizin icerigini listele */
#include "lum.h"

/* -l: tur + izinler (rwxr-xr-x) + sahip + boyut + tarih */
static void print_long(const char *dir, const char *name, uint32_t type, uint64_t size, uint64_t mtime) {
    char full[LUM_PATH_MAX], perm[11] = "----------", owner[32] = "?";
    struct lum_stat st;
    if (dir) snprintf(full, sizeof full, "%s/%s", dir, name);
    else snprintf(full, sizeof full, "%s", name);
    if (stat(full, &st) == 0) {
        static const char rwx[] = "rwx";
        for (int i = 0; i < 9; i++) if (st.mode & (0400 >> i)) perm[1 + i] = rwx[i % 3];
        struct user u;
        if (user_by_uid((int)st.uid, &u) == 0) snprintf(owner, sizeof owner, "%s", u.name);
        else snprintf(owner, sizeof owner, "%u", st.uid);
    }
    perm[0] = type == FT_DIR ? 'd' : '-';
    struct tm_lite tm;
    time_to_tm(mtime + TZ_OFFSET, &tm);
    char sz[16];
    format_size(size, sz, sizeof sz);
    printf("%s %-8s %9s  %04d-%02d-%02d %02d:%02d  %s%s\n", perm, owner, sz,
           tm.year, tm.mon, tm.day, tm.hour, tm.min, name, type == FT_DIR ? "/" : "");
}

int main(int argc, char **argv) {
    bool lng = false;
    const char *path = ".";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) lng = true;
        else path = argv[i];
    }
    struct lum_stat st;
    int r = stat(path, &st);
    if (r < 0) { printf("ls: %s: %s\n", path, strerror(r)); return 1; }
    if (st.type == FT_FILE) {
        if (lng) print_long(0, path, st.type, st.size, st.mtime);
        else printf("%s\n", path);
        return 0;
    }
    struct lum_dirent e;
    int n = 0;
    int rr = readdir(path, 0, &e);
    if (rr < 0) { printf("ls: %s: %s\n", path, strerror(rr)); return 1; }
    for (int i = 0; readdir(path, i, &e) > 0; i++, n++) {
        if (lng) print_long(path, e.name, e.type, e.size, e.mtime);
        else printf("%s%s  ", e.name, e.type == FT_DIR ? "/" : "");
    }
    if (!lng && n) printf("\n");
    return 0;
}
