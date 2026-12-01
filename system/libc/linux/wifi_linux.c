/* =============================================================================
 *  Wi-Fi - Linux tabani: wpa_supplicant denetim arayuzu
 *
 *  /etc/wifi.sh her kablosuz kart icin wpa_supplicant'i baslatir; denetim
 *  soketi /run/wpa_supplicant/<arayuz> ("netdev" grubu kullanabilir). Burada
 *  wpa_ctrl protokolu konusulur (AF_UNIX datagram, metin komutlar):
 *    SCAN, SCAN_RESULTS, STATUS, LIST_NETWORKS, ADD_NETWORK, SET_NETWORK,
 *    SELECT_NETWORK, REMOVE_NETWORK, DISCONNECT, SAVE_CONFIG
 *  Ag adlari SET_NETWORK'e onaltilik verilir (tirnak / ozel karakter sorunu olmaz).
 * ============================================================================= */
#include "lum.h"

static inline long sc6(long n, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
enum { X_socket = 41, X_sendto = 44, X_recvfrom = 45, X_bind = 49, X_poll = 7, X_getpid = 39 };
#define CTRL_DIR "/run/wpa_supplicant"

struct sun { uint16_t family; char path[108]; };

static char ifname[32];

/* kablosuz arayuz: wpa_supplicant'in yonettigi (denetim soketi olan) once, yoksa adca ilk */
int wifi_arayuz(char *out, int n) {
    struct lum_dirent e;
    char best[32] = "";
    int best_score = -1;
    for (int i = 0; readdir("/sys/class/net", i, &e) > 0; i++) {
        char p[96];
        struct lum_stat st;
        snprintf(p, sizeof p, "/sys/class/net/%s/wireless", e.name);
        if (e.name[0] == '.' || stat(p, &st) < 0) continue;
        snprintf(p, sizeof p, CTRL_DIR "/%s", e.name);
        int score = stat(p, &st) == 0 ? 2 : 1;
        if (score > best_score || (score == best_score && strcmp(e.name, best) < 0)) {
            best_score = score;
            snprintf(best, sizeof best, "%s", e.name);
        }
    }
    if (!best[0]) return -E_NOENT;
    snprintf(ifname, sizeof ifname, "%s", best);
    if (out) snprintf(out, (size_t)n, "%s", best);
    return 0;
}

/* tek komut gonder, yaniti al (olay mesajlari "<" ile baslar: atlanir) */
static long ctrl(const char *cmd, char *reply, long max) {
    if (wifi_arayuz(0, 0) < 0) return -E_NOENT;
    int fd = (int)sc6(X_socket, 1 /* AF_UNIX */, 2 /* DGRAM */ | 0x80000 /* CLOEXEC */, 0, 0, 0, 0);
    if (fd < 0) return fd;
    static int seq;
    struct sun me = {1, ""};
    int ml = snprintf(me.path + 1, sizeof me.path - 1, "lumwifi-%ld-%d", sc6(X_getpid, 0, 0, 0, 0, 0, 0), seq++) + 1 + 2;
    if (sc6(X_bind, fd, (long)&me, ml, 0, 0, 0) < 0) { close(fd); return -E_IO; }
    struct sun to = {1, ""};
    snprintf(to.path, sizeof to.path, CTRL_DIR "/%s", ifname);
    long r = sc6(X_sendto, fd, (long)cmd, (long)strlen(cmd), 0, (long)&to, (long)(2 + strlen(to.path) + 1));
    if (r < 0) { close(fd); return r == -2 || r == -111 ? -E_NOENT : r; }   /* wpa_supplicant calismiyor */
    for (int tries = 0; tries < 20; tries++) {
        struct { int fd; short ev, rev; } p = {fd, 1, 0};
        if (sc6(X_poll, (long)&p, 1, 1500, 0, 0, 0) <= 0) { close(fd); return -E_AGAIN; }
        r = sc6(X_recvfrom, fd, (long)reply, max - 1, 0, 0, 0);
        if (r < 0) { close(fd); return r; }
        reply[r] = 0;
        if (reply[0] != '<') break;                     /* olay degil: yanit */
    }
    close(fd);
    return r;
}

static bool ok(const char *cmd) {
    char b[64];
    return ctrl(cmd, b, sizeof b) > 0 && !strncmp(b, "OK", 2);
}

/* wpa_supplicant printf_encode cozumu: \xNN, \\, \", \e, \n ... */
static void decode(const char *s, char *out, size_t n) {
    size_t o = 0;
    while (*s && o + 1 < n) {
        if (*s == '\\' && s[1]) {
            s++;
            if (*s == 'x' && s[1] && s[2]) {
                char h[3] = {s[1], s[2], 0};
                out[o++] = (char)strtol(h, 0, 16);
                s += 3;
                continue;
            }
            out[o++] = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'e' ? 27 : *s;
            s++;
        } else out[o++] = *s++;
    }
    out[o] = 0;
}

static void hexstr(const char *s, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (; *s; s++) { *out++ = hx[(uint8_t)*s >> 4]; *out++ = hx[(uint8_t)*s & 15]; }
    *out = 0;
}

static void field(const char *buf, const char *key, char *out, size_t n) {
    out[0] = 0;
    size_t kl = strlen(key);
    for (const char *l = buf; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
        if (!strncmp(l, key, kl) && l[kl] == '=') {
            const char *v = l + kl + 1;
            size_t k = 0;
            while (v[k] && v[k] != '\n' && k + 1 < n) { out[k] = v[k]; k++; }
            out[k] = 0;
            return;
        }
}

int wifi_durum(struct lum_wifi_durum *d) {
    memset(d, 0, sizeof *d);
    if (wifi_arayuz(d->arayuz, sizeof d->arayuz) < 0) return -E_NOENT;
    static char b[2048];
    long r = ctrl("STATUS", b, sizeof b);
    if (r < 0) return (int)r;
    char st[32], raw[96];
    field(b, "wpa_state", st, sizeof st);
    field(b, "ssid", raw, sizeof raw);
    decode(raw, d->ssid, sizeof d->ssid);
    field(b, "ip_address", d->ip, sizeof d->ip);
    d->durum = !strcmp(st, "COMPLETED") ? WIFI_BAGLI :
               (!strcmp(st, "ASSOCIATING") || !strcmp(st, "ASSOCIATED") || !strcmp(st, "AUTHENTICATING") ||
                !strncmp(st, "4WAY", 4) || !strcmp(st, "GROUP_HANDSHAKE")) ? WIFI_BAGLANIYOR :
               !strcmp(st, "SCANNING") ? WIFI_TARANIYOR : !strcmp(st, "INTERFACE_DISABLED") ? WIFI_KAPALI : WIFI_BAGLI_DEGIL;
    if (d->durum != WIFI_BAGLI && d->durum != WIFI_BAGLANIYOR) d->ssid[0] = 0;
    return 0;
}

int wifi_tara(void) { return ok("SCAN") ? 0 : -E_AGAIN; }

/* kayitli aglarin id'si: LIST_NETWORKS "id / ssid / bssid / flags" */
static int saved_id(const char *ssid) {
    static char b[4096];
    if (ctrl("LIST_NETWORKS", b, sizeof b) <= 0) return -1;
    char *l = strchr(b, '\n');
    while (l && *++l) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        char *t1 = strchr(l, '\t');
        if (t1) {
            char *t2 = strchr(t1 + 1, '\t');
            if (t2) *t2 = 0;
            char name[64];
            decode(t1 + 1, name, sizeof name);
            if (!strcmp(name, ssid)) return atoi(l);
        }
        if (!e) break;
        l = e;
    }
    return -1;
}

int wifi_liste(struct lum_wifi_ag *out, int max) {
    static char b[16384];
    long r = ctrl("SCAN_RESULTS", b, sizeof b);
    if (r < 0) return (int)r;
    struct lum_wifi_durum d;
    wifi_durum(&d);
    int n = 0;
    char *l = strchr(b, '\n');                          /* baslik satiri atlanir */
    while (l && *++l && n < max) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        /* bssid \t frekans \t sinyal \t bayraklar \t ssid */
        char *f[5] = {l, 0, 0, 0, 0};
        int k = 1;
        for (char *p = l; *p && k < 5; p++) if (*p == '\t') { *p = 0; f[k++] = p + 1; }
        if (k == 5 && f[4][0]) {
            char ssid[64];
            decode(f[4], ssid, sizeof ssid);
            int sig = atoi(f[2]);
            int dup = -1;
            for (int i = 0; i < n; i++) if (!strcmp(out[i].ssid, ssid)) dup = i;   /* ayni ag (birden cok erisim noktasi) */
            if (dup >= 0) { if (sig > out[dup].sinyal) out[dup].sinyal = sig; }
            else {
                struct lum_wifi_ag *a = &out[n++];
                memset(a, 0, sizeof *a);
                snprintf(a->ssid, sizeof a->ssid, "%s", ssid);
                snprintf(a->bssid, sizeof a->bssid, "%s", f[0]);
                a->sinyal = sig;
                a->frekans = atoi(f[1]);
                const char *fl = f[3];
                a->guvenlik = strstr(fl, "EAP") ? WIFI_KURUMSAL : strstr(fl, "SAE") && !strstr(fl, "PSK") ? WIFI_WPA3 :
                              strstr(fl, "WPA") || strstr(fl, "RSN") ? WIFI_WPA : strstr(fl, "WEP") ? WIFI_WEP : WIFI_ACIK;
                a->bagli = d.durum == WIFI_BAGLI && !strcmp(d.ssid, ssid);
            }
        }
        if (!e) break;
        l = e;
    }
    for (int i = 0; i < n; i++) out[i].kayitli = saved_id(out[i].ssid) >= 0;
    for (int i = 1; i < n; i++)                          /* bagli olan once, sonra sinyale gore */
        for (int j = i; j > 0; j--) {
            struct lum_wifi_ag *x = &out[j - 1], *y = &out[j];
            bool sw = y->bagli > x->bagli || (y->bagli == x->bagli && y->sinyal > x->sinyal);
            if (!sw) break;
            struct lum_wifi_ag t = *x; *x = *y; *y = t;
        }
    return n;
}

/* parola NULL/bos: acik ag ya da kayitli agi kullan */
int wifi_baglan(const char *ssid, const char *parola) {
    char cmd[256], b[64], hx[80];
    if (!ssid[0] || strlen(ssid) > 32) return -E_INVAL;
    int id = saved_id(ssid);
    bool has_pw = parola && parola[0];
    if (has_pw && (strlen(parola) < 8 || strlen(parola) > 63)) return -E_INVAL;     /* WPA parolasi 8-63 karakter */
    if (id < 0 || has_pw) {
        if (id < 0) {
            if (ctrl("ADD_NETWORK", b, sizeof b) <= 0) return -E_IO;
            id = atoi(b);
        }
        hexstr(ssid, hx);
        snprintf(cmd, sizeof cmd, "SET_NETWORK %d ssid %s", id, hx);
        if (!ok(cmd)) return -E_IO;
        if (has_pw) {
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt WPA-PSK WPA-PSK-SHA256 SAE", id);
            ok(cmd);
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d ieee80211w 1", id);         /* WPA3 icin yonetim cercevesi korumasi */
            ok(cmd);
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d psk \"%s\"", id, parola);
            bool pok = ok(cmd);
            memset(cmd, 0, sizeof cmd);
            if (!pok) return -E_INVAL;
        } else {
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt NONE", id);
            ok(cmd);
        }
    }
    snprintf(cmd, sizeof cmd, "SELECT_NETWORK %d", id);
    if (!ok(cmd)) return -E_IO;
    ok("SAVE_CONFIG");                                  /* kalici: bir dahaki acilista otomatik */
    return 0;
}

int wifi_kes(void) { return ok("DISCONNECT") ? 0 : -E_IO; }

int wifi_unut(const char *ssid) {
    int id = saved_id(ssid);
    if (id < 0) return -E_NOENT;
    char cmd[48];
    snprintf(cmd, sizeof cmd, "REMOVE_NETWORK %d", id);
    if (!ok(cmd)) return -E_IO;
    ok("SAVE_CONFIG");
    ok("REASSOCIATE");
    return 0;
}
