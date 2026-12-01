/* stat yol - dosya ayrintilari (CoW paylasimi dahil) */
#include "lum.h"

static void show_time(const char *label, uint64_t t) {
    struct tm_lite tm;
    time_to_tm(t + TZ_OFFSET, &tm);
    printf("%s%04d-%02d-%02d %02d:%02d:%02d\n", label, tm.year, tm.mon, tm.day, tm.hour, tm.min, tm.sec);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: stat yol...\n"); return 1; }
    for (int i = 1; i < argc; i++) {
        struct lum_stat st;
        int r = stat(argv[i], &st);
        if (r < 0) { printf("stat: %s: %s\n", argv[i], strerror(r)); continue; }
        char sz[16];
        format_size(st.size, sz, sizeof sz);
        printf("  Dosya: %s\n", argv[i]);
        printf("    Tur: %s   Inode: %u\n", st.type == FT_DIR ? "dizin" : "dosya", st.ino);
        printf(" Boyut: %lu byte (%s)\n", st.size, sz);
#ifdef LUM_LINUX
        printf("  Blok: %lu (4 KB)\n", st.blocks);
#else
        printf("  Blok: %lu (4 KB), paylasilan: %lu, bu dosyaya ozel: %lu\n",
               st.blocks, st.shared_blocks, st.blocks - st.shared_blocks);
#endif
        char perm[10] = "---------", owner[32];
        for (int k = 0; k < 9; k++) if (st.mode & (0400 >> k)) perm[k] = "rwx"[k % 3];
        struct user u;
        if (user_by_uid((int)st.uid, &u) == 0) snprintf(owner, sizeof owner, "%s", u.name);
        else snprintf(owner, sizeof owner, "%u", st.uid);
        printf(" Izinler: %s (%03o)   Sahip: %s (uid %u)\n", perm, st.mode, owner, st.uid);
#ifdef LUM_LINUX
        show_time("Durum degisikligi: ", st.ctime);
#else
        show_time("Olusturma: ", st.ctime);
#endif
        show_time("Degisiklik: ", st.mtime);
    }
    return 0;
}
