/* http - HTTP/HTTPS GET istemcisi (X.509 Kok CA sertifika dogrulamali)
 *   http https://ornek.com/yol          govdeyi ekrana yazar
 *   http https://ornek.com/ -o dosya    dosyaya kaydeder
 *   http -b ...                         durum/tur/sifreleme ve CA bilgisini gosterir
 *   http -k ...                         sertifika dogrulamasini atla */
#include "lum.h"
#include "tls.h"

int main(int argc, char **argv) {
    const char *url = 0, *out = 0;
    bool info = false, insecure = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-b")) info = true;
        else if (!strcmp(argv[i], "-k")) insecure = true;
        else url = argv[i];
    }
    if (!url) { printf("kullanim: http [-b] [-k] <http(s)://sunucu[:port]/yol> [-o dosya]\n"); return 1; }
    char full[512];
    if (!strstr(url, "://")) { snprintf(full, sizeof full, "https://%s", url); url = full; }
    struct http_resp r;
    int rc = insecure ? http_get_insecure(url, &r, 32L << 20, 0, 0) : http_get(url, &r, 32L << 20, 0, 0);
    if (rc < 0) { printf("http: %s\n", r.err); return 1; }
    if (info || out) {
        printf("HTTP %d  %s  %ld bayt%s%s%s\n  %s\n", r.status, r.type, r.len,
               r.secure ? "  [" : "", r.secure ? r.cipher : "", r.secure ? "]" : "", r.url);
        if (r.secure) {
            if (r.verified)
                printf("  Sertifika: DOGRULANDI (Veren: %s, Kok CA: %s)\n", r.issuer, r.root_ca);
            else
                printf("  Sertifika: dogrulama atlandi (-k)\n");
        }
    }
    if (out) {
        int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0) { printf("http: %s acilamadi (%s)\n", out, strerror(fd)); http_free(&r); return 1; }
        write(fd, r.body, (size_t)r.len);
        close(fd);
        printf("%ld bayt -> %s\n", r.len, out);
    } else write(1, r.body, (size_t)r.len);
    http_free(&r);
    return r.status >= 400;
}
