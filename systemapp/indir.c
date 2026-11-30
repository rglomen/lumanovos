/* indir <adres> [dosya] - internetten dosya indir (HTTP/HTTPS, ilerleme cubugu) */
#include "lum.h"
#include "tls.h"

static long last_shown = -1;

static void bar(long got, long total, void *ctx) {
    (void)ctx;
    if (got - last_shown < 32768 && got != total) return;
    last_shown = got;
    char sz[16];
    format_size((uint64_t)got, sz, sizeof sz);
    if (total > 0) {
        int pct = (int)(got * 100 / total), n = pct / 5;
        printf("\r  [");
        for (int i = 0; i < 20; i++) printf(i < n ? "#" : ".");
        printf("] %3d%%  %s   ", pct, sz);
    } else printf("\r  %s alindi   ", sz);
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("kullanim: indir <http(s)://adres> [dosya]\n"); return 1; }
    char url[512], name[128];
    if (!strstr(argv[1], "://")) snprintf(url, sizeof url, "https://%s", argv[1]);
    else snprintf(url, sizeof url, "%s", argv[1]);
    if (argc >= 3) snprintf(name, sizeof name, "%s", argv[2]);
    else {
        /* adresin son parcasi ('?' oncesi), yoksa indirilen.dat */
        const char *p = strstr(url, "://") + 3, *slash = strrchr(p, '/');
        const char *b = slash ? slash + 1 : "";
        int n = 0;
        while (b[n] && b[n] != '?' && b[n] != '#' && n < 100) n++;
        if (n) snprintf(name, sizeof name, "%.*s", n, b);
        else snprintf(name, sizeof name, "indirilen.dat");
    }
    printf("%s indiriliyor...\n", url);
    struct http_resp r;
    long t0 = uptime_ms();
    if (http_get(url, &r, 64L << 20, bar, 0) < 0) { printf("\nindir: %s\n", r.err); return 1; }
    printf("\n");
    if (r.status != 200) { printf("indir: sunucu %d dondu\n", r.status); http_free(&r); return 1; }
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { printf("indir: %s yazilamadi (%s)\n", name, strerror(fd)); http_free(&r); return 1; }
    write(fd, r.body, (size_t)r.len);
    close(fd);
    long ms = uptime_ms() - t0;
    char sz[16];
    format_size((uint64_t)r.len, sz, sizeof sz);
    printf("%s -> %s  (%ld ms%s%s%s%s)\n", sz, name, ms,
           r.secure ? ", " : "", r.secure ? r.cipher : "",
           r.verified ? ", CA: " : "", r.verified ? r.root_ca : "");
    http_free(&r);
    return 0;
}
