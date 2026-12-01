/* Kullanici veritabani ve SHA-256.
 *   /etc/kullanicilar (herkes okur):  ad:uid:ev:tam ad:yonetici
 *   /etc/parolalar    (sadece root):  ad:tuz:sha256(tuz + parola) (onaltilik)
 * Parola bossa "ad::" (giris icin Enter yeterli). */
#include "lum.h"

/* ------------------------------------------------------------ SHA-256 */
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256(const void *data, size_t len, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *p = data;
    size_t n = len;
    while (n >= 64) { block(h, p); p += 64; n -= 64; }
    uint8_t last[128];
    memset(last, 0, sizeof last);
    memcpy(last, p, n);
    last[n] = 0x80;
    size_t tot = n + 9 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) last[tot - 1 - i] = (uint8_t)(bits >> (8 * i));
    block(h, last);
    if (tot == 128) block(h, last + 64);
    for (int i = 0; i < 8; i++) { out[i * 4] = (uint8_t)(h[i] >> 24); out[i * 4 + 1] = (uint8_t)(h[i] >> 16); out[i * 4 + 2] = (uint8_t)(h[i] >> 8); out[i * 4 + 3] = (uint8_t)h[i]; }
}

#ifndef LUM_LINUX     /* Linux tabani: linux/users_linux.c (passwd/group/shadow) */
/* ------------------------------------------------------------ kullanicilar */
static int read_file(const char *path, char *buf, int max) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return fd;
    long n = read(fd, buf, (size_t)max - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = '\0';
    return (int)n;
}

/* ':' ile ayrilmis alanlara bol */
static int fields(char *line, char **f, int max) {
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < max; p++) if (*p == ':') { *p = '\0'; f[n++] = p + 1; }
    return n;
}

int user_list(struct user *out, int max) {
    char buf[2048];
    if (read_file("/etc/kullanicilar", buf, sizeof buf) < 0) return 0;
    int n = 0;
    for (char *l = buf; *l && n < max;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        char *f[5];
        if (*l && *l != '#' && fields(l, f, 5) == 5) {
            struct user *u = &out[n++];
            memset(u, 0, sizeof *u);
            snprintf(u->name, sizeof u->name, "%s", f[0]);
            u->uid = atoi(f[1]);
            snprintf(u->home, sizeof u->home, "%s", f[2]);
            snprintf(u->full, sizeof u->full, "%s", f[3]);
            u->admin = atoi(f[4]);
            u->gid = u->uid;
            strcpy(u->shell, "/bin/sh");
        }
        if (!e) break;
        l = e + 1;
    }
    return n;
}

int user_by_uid(int uid, struct user *u) {
    struct user all[16];
    int n = user_list(all, 16);
    for (int i = 0; i < n; i++) if (all[i].uid == uid) { *u = all[i]; return 0; }
    if (uid == 0) {
        memset(u, 0, sizeof *u);
        strcpy(u->name, "root"); strcpy(u->home, "/"); strcpy(u->full, "Sistem"); u->admin = 1;
        return 0;
    }
    return -E_NOENT;
}

int user_by_name(const char *name, struct user *u) {
    struct user all[16];
    int n = user_list(all, 16);
    for (int i = 0; i < n; i++) if (!strcmp(all[i].name, name)) { *u = all[i]; return 0; }
    return -E_NOENT;
}

const char *home_dir(void) {
    static char home[64];
    struct user u;
    if (!home[0]) snprintf(home, sizeof home, "%s", user_by_uid(getuid(), &u) == 0 ? u.home : "/");
    return home;
}

static void hex(const uint8_t *d, int n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) { out[i * 2] = hx[d[i] >> 4]; out[i * 2 + 1] = hx[d[i] & 15]; }
    out[n * 2] = '\0';
}

static void hash_pw(const char *salt, const char *pw, char out[65]) {
    char buf[160];
    int n = snprintf(buf, sizeof buf, "%s%s", salt, pw);
    uint8_t d[32];
    sha256(buf, (size_t)n, d);
    hex(d, 32, out);
}

int user_check_password(const char *name, const char *pw) {
    char buf[2048];
    if (read_file("/etc/parolalar", buf, sizeof buf) < 0) return 0;
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        char *f[3];
        if (fields(l, f, 3) == 3 && !strcmp(f[0], name)) {
            if (!f[2][0]) return 1;                     /* parolasiz */
            char h[65];
            hash_pw(f[1], pw, h);
            return !strcmp(h, f[2]);
        }
        if (!e) break;
        l = e + 1;
    }
    return 0;
}

int user_set_password(const char *name, const char *pw) {
    char buf[2048], out[2048];
    int n = read_file("/etc/parolalar", buf, sizeof buf);
    if (n < 0) n = 0;
    char line[160] = "";
    if (pw[0]) {
        char salt[17], h[65];
        uint8_t d[32];
        char seed[64];
        snprintf(seed, sizeof seed, "%s%lu%lu", name, uptime_ms(), time());
        sha256(seed, strlen(seed), d);
        hex(d, 8, salt);
        hash_pw(salt, pw, h);
        snprintf(line, sizeof line, "%s:%s:%s\n", name, salt, h);
    } else snprintf(line, sizeof line, "%s::\n", name);
    int o = 0;
    bool done = false;
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        char nm[40];
        snprintf(nm, sizeof nm, "%s:", name);
        if (!strncmp(l, nm, strlen(nm))) { o += snprintf(out + o, sizeof out - (size_t)o, "%s", line); done = true; }
        else if (*l) o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
        if (!e) break;
        l = e + 1;
    }
    if (!done) o += snprintf(out + o, sizeof out - (size_t)o, "%s", line);
    int fd = open("/etc/parolalar", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return fd;
    write(fd, out, (size_t)o);
    close(fd);
    chmod("/etc/parolalar", 0600);
    return 0;
}

/* ------------------------------------------------------------ hesap yonetimi (yerli: /etc/kullanicilar) */
static int rewrite_users(const char *name, const char *replace) {
    char buf[2048], out[2048];
    if (read_file("/etc/kullanicilar", buf, sizeof buf) < 0) return -E_NOENT;
    int o = 0;
    char key[40];
    snprintf(key, sizeof key, "%s:", name);
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = '\0';
        if (*l && !strncmp(l, key, strlen(key))) { if (replace) o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", replace); }
        else if (*l) o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
        if (!e) break;
        l = e + 1;
    }
    int fd = open("/etc/kullanicilar", O_WRONLY | O_TRUNC);
    if (fd < 0) return fd;
    write(fd, out, (size_t)o);
    close(fd);
    return 0;
}

int user_create(const char *name, const char *full, const char *pw, int admin) {
    if (!name[0]) return -E_INVAL;
    for (const char *p = name; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) return -E_INVAL;
    struct user u;
    if (user_by_name(name, &u) == 0) return -E_EXIST;
    struct user all[16];
    int cnt = user_list(all, 16), uid = 1000;
    for (int i = 0; i < cnt; i++) if (all[i].uid >= uid) uid = all[i].uid + 1;
    char line[160];
    snprintf(line, sizeof line, "%s:%d:/home/%s:%s:%d\n", name, uid, name, full[0] ? full : name, admin ? 1 : 0);
    int fd = open("/etc/kullanicilar", O_WRONLY | O_APPEND);
    if (fd < 0) return fd;
    write(fd, line, strlen(line));
    close(fd);
    user_set_password(name, pw ? pw : "");
    return uid;
}

int user_remove(const char *name) {
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_NOENT;
    rewrite_users(name, 0);
    user_set_password(name, "");
    return 0;
}

int user_set_admin(const char *name, int admin) {
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_NOENT;
    char line[160];
    snprintf(line, sizeof line, "%s:%d:%s:%s:%d", u.name, u.uid, u.home, u.full, admin ? 1 : 0);
    return rewrite_users(name, line);
}

int user_locked(const char *name) { (void)name; return 0; }
int user_hash_password(const char *pw, char *hash, size_t n) { (void)pw; if (n) hash[0] = 0; return -E_NOSYS; }
int user_lock(const char *name) { (void)name; return -E_NOSYS; }
bool user_in_group(const char *name, const char *group) {
    struct user u;
    return !strcmp(group, "sudo") && user_by_name(name, &u) == 0 && u.admin;
}
int user_groups(const char *name, int primary, int *gids, int max) { (void)name; if (max > 0) gids[0] = primary; return max > 0; }
int lx_chown_gid(const char *path, int uid, int gid) { (void)gid; return chown(path, uid); }
#endif
