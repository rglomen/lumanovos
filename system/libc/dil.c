/* =============================================================================
 *  Dil (ceviri) sistemi
 *
 *  Kaynak dil Turkcedir: koddaki metinler _("...") ile isaretlenir ve Turkce
 *  metnin kendisi anahtar olur. Ceviriler duz metin dosyalarindadir:
 *
 *      /usr/share/lumanov/dil/<kod>.dil       (or. en.dil, de.dil, az.dil)
 *
 *      # yorum
 *      @kod: en
 *      @ad: English
 *      Dosyalar => Files
 *      %d öğe seçildi => %d items selected
 *      Satır\nikinci satır => Line\nsecond line
 *
 *  Yeni dil eklemek icin dosya eklemek yeter (derleme gerekmez); sablon ve
 *  eksik listesi: tools/dil.py. Ceviri bulunamazsa Turkce metin gosterilir.
 *
 *  Etkin dil sirasi: dil_yukle() ile secilen > ~/.ayarlar "dil=" >
 *  /etc/sistem.conf "dil=" > LANG ortam degiskeni (Linux) > "tr".
 * ============================================================================= */
#include "lum.h"

#define DIL_DIZIN "/usr/share/lumanov/dil"

static char cur_code[16];
static bool inited;
static char *blob;                      /* dosya icerigi (anahtar/deger isaretcileri buraya bakar) */
static struct { const char *k, *v; uint32_t h; } *tab;
static uint32_t tab_n;                  /* 2'nin kuvveti */

static uint32_t hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h ? h : 1;
}

static void unescape(char *s) {
    char *d = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            *d++ = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s;
        } else *d++ = *s;
    }
    *d = 0;
}

static void clear(void) {
    free(blob);
    free(tab);
    blob = 0;
    tab = 0;
    tab_n = 0;
}

static void put(const char *k, const char *v) {
    uint32_t h = hash(k), i = h & (tab_n - 1);
    while (tab[i].k) {
        if (tab[i].h == h && !strcmp(tab[i].k, k)) { tab[i].v = v; return; }
        i = (i + 1) & (tab_n - 1);
    }
    tab[i].k = k;
    tab[i].v = v;
    tab[i].h = h;
}

static long read_all(const char *path, char **out) {
    struct lum_stat st;
    if (stat(path, &st) < 0 || st.size > 4 * 1024 * 1024) return -1;
    char *b = malloc((size_t)st.size + 1);
    if (!b) return -1;
    int fd = open(path, O_RDONLY);
    long n = 0, r;
    while (fd >= 0 && n < (long)st.size && (r = read(fd, b + n, (size_t)st.size - (size_t)n)) > 0) n += r;
    if (fd >= 0) close(fd);
    b[n] = 0;
    *out = b;
    return n;
}

/* katalogu yukle; "tr" (kaynak dil) ya da dosyasi olmayan dil: ceviri yok */
int dil_yukle(const char *code) {
    inited = true;
    clear();
    snprintf(cur_code, sizeof cur_code, "%s", code && code[0] ? code : "tr");
    if (!strcmp(cur_code, "tr")) return 0;
    char path[96];
    snprintf(path, sizeof path, DIL_DIZIN "/%s.dil", cur_code);
    if (read_all(path, &blob) < 0) return -E_NOENT;
    uint32_t lines = 1;
    for (char *p = blob; *p; p++) if (*p == '\n') lines++;
    tab_n = 64;
    while (tab_n < lines * 2) tab_n <<= 1;
    tab = calloc(tab_n, sizeof *tab);
    if (!tab) { clear(); return -E_NOMEM; }
    for (char *l = blob; l && *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (e && e > l && e[-1] == '\r') e[-1] = 0;
        char *sep = *l && *l != '#' ? strstr(l, " => ") : 0;      /* "@kod:" gibi baslik satirlarinda "=>" yok */
        if (sep) {
            *sep = 0;
            char *v = sep + 4;
            unescape(l);
            unescape(v);
            if (*v) put(l, v);
        }
        l = e ? e + 1 : 0;
    }
    return 0;
}

/* "anahtar=deger" dosyasindan bir deger */
static bool conf_value(const char *path, const char *key, char *out, size_t n) {
    char *b;
    if (read_all(path, &b) < 0) return false;
    bool found = false;
    size_t kl = strlen(key);
    for (char *l = b; l && *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (!strncmp(l, key, kl) && l[kl] == '=') { snprintf(out, n, "%s", l + kl + 1); found = true; }
        l = e ? e + 1 : 0;
    }
    free(b);
    return found;
}

/* etkin dili belirle (yuklemeden) */
void dil_tercih(char *out, size_t n) {
    char v[16] = "";
    char p[96];
    snprintf(p, sizeof p, "%s/.ayarlar", home_dir());
    if (!(conf_value(p, "dil", v, sizeof v) && v[0]) && !(conf_value("/etc/sistem.conf", "dil", v, sizeof v) && v[0])) {
#ifdef LUM_LINUX
        char **env = lx_environ();
        for (char **e = env; e && *e; e++)
            if (!strncmp(*e, "LANG=", 5) && (*e)[5] && strncmp(*e + 5, "C", 2) && strncmp(*e + 5, "POSIX", 5)) {
                int k = 0;
                for (const char *s = *e + 5; *s && *s != '_' && *s != '.' && k < 15; s++) v[k++] = *s;
                v[k] = 0;
            }
#endif
    }
    snprintf(out, n, "%s", v[0] ? v : "tr");
}

const char *dil_kodu(void) {
    if (!inited) { char c[16]; dil_tercih(c, sizeof c); dil_yukle(c); }
    return cur_code;
}

const char *dil_cevir(const char *s) {
    if (!inited) dil_kodu();
    if (!tab || !s || !*s) return s;
    uint32_t h = hash(s), i = h & (tab_n - 1);
    while (tab[i].k) {
        if (tab[i].h == h && !strcmp(tab[i].k, s)) return tab[i].v;
        i = (i + 1) & (tab_n - 1);
    }
    return s;
}

/* kurulu diller: dosya basligindaki @kod ve @ad; Turkce her zaman ilk */
int dil_listesi(struct dil_bilgi *out, int max) {
    int n = 0;
    if (max > 0) { snprintf(out[0].kod, sizeof out[0].kod, "tr"); snprintf(out[0].ad, sizeof out[0].ad, "Türkçe"); n = 1; }
    struct lum_dirent e;
    char names[32][64];
    int nn = 0;
    for (int i = 0; nn < 32 && readdir(DIL_DIZIN, i, &e) > 0; i++) {
        size_t l = strlen(e.name);
        if (l > 4 && !strcmp(e.name + l - 4, ".dil") && strcmp(e.name, "sablon.dil")) snprintf(names[nn++], 64, "%s", e.name);
    }
    for (int k = 0; k < nn && n < max; k++) {
        char path[128], buf[512];
        snprintf(path, sizeof path, DIL_DIZIN "/%s", names[k]);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        long r = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (r <= 0) continue;
        buf[r] = 0;
        struct dil_bilgi *d = &out[n];
        snprintf(d->kod, sizeof d->kod, "%.*s", (int)(strlen(names[k]) - 4), names[k]);
        snprintf(d->ad, sizeof d->ad, "%s", d->kod);
        for (char *l = buf; l && *l;) {
            char *le = strchr(l, '\n');
            if (le) *le = 0;
            if (!strncmp(l, "@ad:", 4)) { const char *v = l + 4; while (*v == ' ') v++; snprintf(d->ad, sizeof d->ad, "%s", v); }
            l = le ? le + 1 : 0;
        }
        n++;
    }
    return n;
}
