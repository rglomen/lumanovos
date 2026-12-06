/* =============================================================================
 *  Kullanici veritabani - Linux tabani: standart Linux dosyalari
 *
 *    /etc/passwd  (herkes okur)   ad:x:uid:gid:tam ad,,,:ev:kabuk
 *    /etc/group   (herkes okur)   grup:x:gid:uye1,uye2
 *    /etc/shadow  (root, 0640)    ad:$6$tuz$ozet:gun:0:99999:7:::
 *
 *  - Yonetici = "sudo" grubunun uyesi (Debian/Ubuntu). root (uid 0) ayri bir
 *    hesaptir ve varsayilan olarak kilitlidir ("*"); Ayarlar'dan parola
 *    verilerek etkinlestirilebilir.
 *  - Parolalar SHA-512 crypt ($6$, glibc/busybox ile uyumlu; su, login vb.
 *    ayni dosyayi kullanir). Bos ozet = parolasiz, "!" / "*" = kilitli.
 *  - Eski LumanovOS kurulumlarindan tasinan ozetler "$lum$tuz$sha256" bicimindedir;
 *    dogrulanir ve ilk parola degisikliginde $6$'ya cevrilir.
 * ============================================================================= */
#include "lum.h"

#define PASSWD "/etc/passwd"
#define GROUP  "/etc/group"
#define SHADOW "/etc/shadow"
#define DBMAX  16384

static size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = '\0'; }
    return l;
}

/* ------------------------------------------------------------ SHA-512 */
struct s512 { uint64_t h[8]; uint8_t buf[128]; uint64_t len; };

static const uint64_t K5[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};
#define R64(x, n) ((x) >> (n) | (x) << (64 - (n)))

static void s512_block(uint64_t h[8], const uint8_t *p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int k = 0; k < 8; k++) v = v << 8 | p[i * 8 + k];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = R64(w[i - 15], 1) ^ R64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = R64(w[i - 2], 19) ^ R64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t t1 = hh + (R64(e, 14) ^ R64(e, 18) ^ R64(e, 41)) + ((e & f) ^ (~e & g)) + K5[i] + w[i];
        uint64_t t2 = (R64(a, 28) ^ R64(a, 34) ^ R64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void s512_init(struct s512 *c) {
    static const uint64_t iv[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                   0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    memcpy(c->h, iv, sizeof iv);
    c->len = 0;
}

static void s512_add(struct s512 *c, const void *data, size_t n) {
    const uint8_t *p = data;
    while (n--) {
        c->buf[c->len++ % 128] = *p++;
        if (c->len % 128 == 0) s512_block(c->h, c->buf);
    }
}

static void s512_end(struct s512 *c, uint8_t out[64]) {
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80, z = 0;
    s512_add(c, &pad, 1);
    while (c->len % 128 != 112) s512_add(c, &z, 1);
    for (int i = 0; i < 8; i++) s512_add(c, &z, 1);              /* uzunlugun ust 64 biti */
    for (int i = 7; i >= 0; i--) { uint8_t b = (uint8_t)(bits >> (i * 8)); s512_add(c, &b, 1); }
    for (int i = 0; i < 8; i++) for (int k = 0; k < 8; k++) out[i * 8 + k] = (uint8_t)(c->h[i] >> (56 - k * 8));
}

/* ------------------------------------------------------------ SHA-512 crypt ($6$) */
static const char B64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

/* setting: "$6$tuz" ya da "$6$rounds=N$tuz" (sonrasinda "$ozet" olabilir). out >= 128 */
static bool crypt6(const char *pw, const char *setting, char *out, size_t outn) {
    if (strncmp(setting, "$6$", 3)) return false;
    const char *s = setting + 3;
    long rounds = 5000;
    bool custom = false;
    if (!strncmp(s, "rounds=", 7)) {
        rounds = 0;
        s += 7;
        while (*s >= '0' && *s <= '9') rounds = rounds * 10 + (*s++ - '0');
        if (*s != '$') return false;
        s++;
        if (rounds < 1000) rounds = 1000;
        if (rounds > 999999999) rounds = 999999999;
        custom = true;
    }
    size_t sl = 0;
    while (s[sl] && s[sl] != '$' && sl < 16) sl++;
    size_t pl = strlen(pw);
    uint8_t a[64], b[64], dp[64], ds[64];
    struct s512 c;

    s512_init(&c); s512_add(&c, pw, pl); s512_add(&c, s, sl); s512_add(&c, pw, pl); s512_end(&c, b);
    s512_init(&c); s512_add(&c, pw, pl); s512_add(&c, s, sl);
    size_t k;
    for (k = pl; k > 64; k -= 64) s512_add(&c, b, 64);
    s512_add(&c, b, k);
    for (k = pl; k > 0; k >>= 1) { if (k & 1) s512_add(&c, b, 64); else s512_add(&c, pw, pl); }
    s512_end(&c, a);

    s512_init(&c); for (k = 0; k < pl; k++) s512_add(&c, pw, pl); s512_end(&c, dp);
    uint8_t *p = malloc(pl + 1);
    if (!p) return false;
    for (k = 0; k < pl; k++) p[k] = dp[k % 64];
    s512_init(&c); for (k = 0; k < 16u + a[0]; k++) s512_add(&c, s, sl); s512_end(&c, ds);
    uint8_t sb[16];
    for (k = 0; k < sl; k++) sb[k] = ds[k];

    for (long r = 0; r < rounds; r++) {
        s512_init(&c);
        if (r & 1) s512_add(&c, p, pl); else s512_add(&c, a, 64);
        if (r % 3) s512_add(&c, sb, sl);
        if (r % 7) s512_add(&c, p, pl);
        if (r & 1) s512_add(&c, a, 64); else s512_add(&c, p, pl);
        s512_end(&c, a);
    }
    memset(p, 0, pl);
    free(p);

    static const uint8_t ord[21][3] = {{0, 21, 42}, {22, 43, 1}, {44, 2, 23}, {3, 24, 45}, {25, 46, 4}, {47, 5, 26},
        {6, 27, 48}, {28, 49, 7}, {50, 8, 29}, {9, 30, 51}, {31, 52, 10}, {53, 11, 32}, {12, 33, 54}, {34, 55, 13},
        {56, 14, 35}, {15, 36, 57}, {37, 58, 16}, {59, 17, 38}, {18, 39, 60}, {40, 61, 19}, {62, 20, 41}};
    int o = custom ? snprintf(out, outn, "$6$rounds=%ld$%.*s$", rounds, (int)sl, s)
                   : snprintf(out, outn, "$6$%.*s$", (int)sl, s);
    if (o < 0 || (size_t)o + 90 > outn) return false;
    for (int i = 0; i < 21; i++) {
        uint32_t w = (uint32_t)a[ord[i][0]] << 16 | (uint32_t)a[ord[i][1]] << 8 | a[ord[i][2]];
        for (int j = 0; j < 4; j++) { out[o++] = B64[w & 63]; w >>= 6; }
    }
    uint32_t w = a[63];
    for (int j = 0; j < 2; j++) { out[o++] = B64[w & 63]; w >>= 6; }
    out[o] = '\0';
    memset(a, 0, sizeof a);
    return true;
}

/* sabit zamanli karsilastirma */
static bool same(const char *x, const char *y) {
    size_t a = strlen(x), b = strlen(y);
    uint8_t d = (uint8_t)(a != b);
    for (size_t i = 0; i < a && i < b; i++) d |= (uint8_t)(x[i] ^ y[i]);
    return d == 0;
}

/* ------------------------------------------------------------ dosya yardimcilari */
static int slurp(const char *path, char *buf, int max) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { buf[0] = 0; return fd; }
    int n = 0;
    long r;
    while (n < max - 1 && (r = read(fd, buf + n, (size_t)(max - 1 - n))) > 0) n += (int)r;
    close(fd);
    buf[n] = '\0';
    return n;
}

/* ayni dizinde gecici dosyaya yaz, sonra yerine koy (yarim kalmis veritabani olmaz) */
static int store(const char *path, const char *data, int n, int mode, int gid) {
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s+", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return fd;
    long w = write(fd, data, (size_t)n);
    close(fd);
    if (w != n) { unlink(tmp); return -E_IO; }
    chmod(tmp, mode);
    lx_chown_gid(tmp, 0, gid);
    return rename(tmp, path);
}

static int split(char *line, char **f, int max) {
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < max; p++) if (*p == ':') { *p = '\0'; f[n++] = p + 1; }
    return n;
}

/* satir satir gez: cb 0 donerse durur */
#define FOR_LINES(buf, l) for (char *l = (buf), *l##_e; l && *l; l = l##_e ? l##_e + 1 : 0) \
    if ((l##_e = strchr(l, '\n')) ? (*l##_e = '\0', 1) : 1)

static bool in_csv(const char *list, const char *name) {
    size_t nl = strlen(name);
    for (const char *p = list; *p;) {
        const char *e = strchr(p, ',');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == nl && !strncmp(p, name, nl)) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}

bool user_in_group(const char *name, const char *group) {
    static char b[DBMAX];
    if (slurp(GROUP, b, sizeof b) < 0) return false;
    FOR_LINES(b, l) {
        char *f[4];
        if (split(l, f, 4) == 4 && !strcmp(f[0], group) && in_csv(f[3], name)) return true;
    }
    return false;
}

static bool is_admin_name(const char *name) {
    return user_in_group(name, "sudo") || user_in_group(name, "wheel") || user_in_group(name, "admin");
}

static void fill(struct user *u, char **f) {
    memset(u, 0, sizeof *u);
    strlcpy(u->name, f[0], sizeof u->name);
    u->uid = atoi(f[2]);
    u->gid = atoi(f[3]);
    char full[64];
    strlcpy(full, f[4], sizeof full);
    char *c = strchr(full, ',');                 /* GECOS: ilk alan tam ad */
    if (c) *c = '\0';
    strlcpy(u->full, full[0] ? full : f[0], sizeof u->full);
    strlcpy(u->home, f[5], sizeof u->home);
    strlcpy(u->shell, f[6], sizeof u->shell);
    u->admin = u->uid == 0 || is_admin_name(u->name);
}

static bool login_shell(const char *sh) {
    size_t l = strlen(sh);
    return l && !(l >= 7 && !strcmp(sh + l - 7, "nologin")) && !(l >= 5 && !strcmp(sh + l - 5, "false"));
}

/* ------------------------------------------------------------ sorgular */
int user_list(struct user *out, int max) {
    static char b[DBMAX];
    if (slurp(PASSWD, b, sizeof b) < 0) return 0;
    int n = 0;
    FOR_LINES(b, l) {
        char *f[7];
        if (n < max && *l != '#' && split(l, f, 7) == 7) {
            int uid = atoi(f[2]);
            if (uid >= 1000 && uid < 60000 && login_shell(f[6])) fill(&out[n++], f);
        }
    }
    return n;
}

static int find_user(const char *name, int uid, struct user *u) {
    static char b[DBMAX];
    if (slurp(PASSWD, b, sizeof b) < 0) b[0] = 0;
    FOR_LINES(b, l) {
        char *f[7];
        if (split(l, f, 7) == 7 && (name ? !strcmp(f[0], name) : atoi(f[2]) == uid)) { fill(u, f); return 0; }
    }
    if ((name && !strcmp(name, "root")) || (!name && uid == 0)) {      /* passwd yoksa bile root */
        memset(u, 0, sizeof *u);
        strcpy(u->name, "root"); strcpy(u->home, "/root"); strcpy(u->full, "root"); strcpy(u->shell, "/bin/sh");
        u->admin = 1;
        return 0;
    }
    return -E_NOENT;
}

int user_by_uid(int uid, struct user *u) { return find_user(0, uid, u); }
int user_by_name(const char *name, struct user *u) { return find_user(name, 0, u); }

const char *home_dir(void) {
    static char home[64];
    struct user u;
    if (!home[0]) strlcpy(home, user_by_uid(getuid(), &u) == 0 ? u.home : "/", sizeof home);
    return home;
}

/* ek gruplar (giris yapan kullanicinin sureclerine verilir) */
int user_groups(const char *name, int primary, int *gids, int max) {
    static char b[DBMAX];
    int n = 0;
    if (max > 0) gids[n++] = primary;
    if (slurp(GROUP, b, sizeof b) < 0) return n;
    FOR_LINES(b, l) {
        char *f[4];
        if (n < max && split(l, f, 4) == 4 && in_csv(f[3], name)) {
            int g = atoi(f[2]);
            if (g != primary) gids[n++] = g;
        }
    }
    return n;
}

/* ------------------------------------------------------------ parolalar */
static int shadow_hash(const char *name, char *hash, size_t n) {
    static char b[DBMAX];
    if (slurp(SHADOW, b, sizeof b) < 0) return -E_PERM;
    FOR_LINES(b, l) {
        char *f[3];
        if (split(l, f, 3) >= 2 && !strcmp(f[0], name)) { strlcpy(hash, f[1], n); return 0; }
    }
    return -E_NOENT;
}

int user_check_password(const char *name, const char *pw) {
    char h[160];
    if (shadow_hash(name, h, sizeof h) < 0) return 0;
    if (!h[0]) return 1;                                       /* parolasiz */
    if (h[0] == '!' || h[0] == '*') return 0;                  /* kilitli */
    if (!strncmp(h, "$6$", 3)) {
        char out[160];
        return crypt6(pw, h, out, sizeof out) && same(out, h);
    }
    if (!strncmp(h, "$lum$", 5)) {                             /* eski LumanovOS: sha256(tuz + parola) */
        char *salt = h + 5, *d = strchr(salt, '$');
        if (!d) return 0;
        *d++ = '\0';
        char buf[200];
        int n = snprintf(buf, sizeof buf, "%s%s", salt, pw);
        uint8_t dg[32];
        sha256(buf, (size_t)n, dg);
        char hx[65];
        for (int i = 0; i < 32; i++) { hx[i * 2] = "0123456789abcdef"[dg[i] >> 4]; hx[i * 2 + 1] = "0123456789abcdef"[dg[i] & 15]; }
        hx[64] = '\0';
        return same(hx, d);
    }
    return 0;
}

int user_locked(const char *name) {
    char h[160];
    if (shadow_hash(name, h, sizeof h) < 0) return 1;
    return h[0] == '!' || h[0] == '*';
}

static long days_now(void) { return (long)(time() / 86400); }

/* shadow'da bir kullanicinin ozetini degistir (yoksa ekler) */
static int shadow_put(const char *name, const char *hash) {
    static char b[DBMAX], out[DBMAX];
    if (slurp(SHADOW, b, sizeof b) < 0) b[0] = 0;
    int o = 0;
    bool done = false;
    FOR_LINES(b, l) {
        if (!*l) continue;
        char key[40];
        snprintf(key, sizeof key, "%s:", name);
        if (!strncmp(l, key, strlen(key))) {
            char *f[9] = {0};
            int nf = split(l, f, 9);
            o += snprintf(out + o, sizeof out - (size_t)o, "%s:%s:%ld", name, hash, days_now());
            for (int i = 3; i < 9; i++) o += snprintf(out + o, sizeof out - (size_t)o, ":%s", i < nf ? f[i] : "");
            o += snprintf(out + o, sizeof out - (size_t)o, "\n");
            done = true;
        } else o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
        if (o >= (int)sizeof out - 256) return -E_NOSPC;
    }
    if (!done) o += snprintf(out + o, sizeof out - (size_t)o, "%s:%s:%ld:0:99999:7:::\n", name, hash, days_now());
    return store(SHADOW, out, o, 0640, 42 /* shadow */);
}

/* yeni tuzla $6$ ozeti (kurulum sihirbazi da kullanir) */
int user_hash_password(const char *pw, char *hash, size_t n) {
    if (!pw[0]) { if (n) hash[0] = 0; return 0; }
    uint8_t r[12];
    getrandom(r, sizeof r);
    char setting[40] = "$6$";
    for (int i = 0; i < 4; i++) {                       /* 12 rastgele bayt -> 16 karakterlik tuz */
        uint32_t w = (uint32_t)r[i * 3] << 16 | (uint32_t)r[i * 3 + 1] << 8 | r[i * 3 + 2];
        for (int j = 0; j < 4; j++) setting[3 + i * 4 + j] = B64[(w >> (18 - 6 * j)) & 63];
    }
    setting[19] = '\0';
    return crypt6(pw, setting, hash, n) ? 0 : -E_INVAL;
}

int user_set_password(const char *name, const char *pw) {
    char hash[160];
    int r = user_hash_password(pw, hash, sizeof hash);
    return r < 0 ? r : shadow_put(name, hash);
}

int user_lock(const char *name) { return shadow_put(name, "*"); }

/* ------------------------------------------------------------ hesap yonetimi (root) */
/* /etc/group'ta bir grubun uye listesine ekle/cikar (grup yoksa olusturur) */
static int group_member(const char *group, int gid, const char *name, bool add) {
    static char b[DBMAX], out[DBMAX];
    if (slurp(GROUP, b, sizeof b) < 0) b[0] = 0;
    int o = 0;
    bool found = false;
    FOR_LINES(b, l) {
        if (!*l) continue;
        char *f[4];
        char copy[512];
        strlcpy(copy, l, sizeof copy);
        if (split(copy, f, 4) == 4 && !strcmp(f[0], group)) {
            found = true;
            char list[400] = "";
            int k = 0;
            for (char *p = f[3]; *p;) {                 /* mevcut uyeler (kendisi haric) */
                char *e = strchr(p, ',');
                if (e) *e = '\0';
                if (*p && strcmp(p, name)) k += snprintf(list + k, sizeof list - (size_t)k, "%s%s", k ? "," : "", p);
                if (!e) break;
                p = e + 1;
            }
            if (add) k += snprintf(list + k, sizeof list - (size_t)k, "%s%s", k ? "," : "", name);
            o += snprintf(out + o, sizeof out - (size_t)o, "%s:%s:%s:%s\n", f[0], f[1], f[2], list);
        } else o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
        if (o >= (int)sizeof out - 512) return -E_NOSPC;
    }
    if (!found && add && gid >= 0) o += snprintf(out + o, sizeof out - (size_t)o, "%s:x:%d:%s\n", group, gid, name);
    return store(GROUP, out, o, 0644, 0);
}

/* dosyadan "ad:" ile baslayan satiri sil */
static int drop_line(const char *path, const char *name, int mode, int gid) {
    static char b[DBMAX], out[DBMAX];
    if (slurp(path, b, sizeof b) < 0) return 0;
    char key[40];
    snprintf(key, sizeof key, "%s:", name);
    int o = 0;
    FOR_LINES(b, l) {
        if (*l && strncmp(l, key, strlen(key))) o += snprintf(out + o, sizeof out - (size_t)o, "%s\n", l);
    }
    return store(path, out, o, mode, gid);
}

static int append(const char *path, const char *line, int mode, int gid) {
    static char b[DBMAX];
    int n = slurp(path, b, sizeof b - 256);
    if (n < 0) n = 0;
    if (n && b[n - 1] != '\n') b[n++] = '\n';
    n += snprintf(b + n, sizeof b - (size_t)n, "%s\n", line);
    return store(path, b, n, mode, gid);
}

static const char *const std_groups[] = {"audio", "video", "plugdev", "users", "netdev", "render", "input"};
static const int std_gids[] = {29, 44, 46, 100, 108, 109, 110};   /* grup yoksa (Debian'da hepsi var) */

/* yeni kullanici: uid/gid >= 1000, kendi grubu, standart gruplar, yoneticiyse sudo */
int user_create(const char *name, const char *full, const char *pw, int admin) {
    if (!name[0] || strlen(name) > 31) return -E_INVAL;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || ((*p == '-' || *p == '_') && p != name))) return -E_INVAL;
    if (name[0] >= '0' && name[0] <= '9') return -E_INVAL;
    for (const char *p = full; *p; p++) if (*p == ':' || *p == ',' || *p == '\n') return -E_INVAL;
    struct user u;
    if (user_by_name(name, &u) == 0) return -E_EXIST;
    /* bos uid: passwd ve group'ta kullanilmayan ilk >= 1000 */
    static char pb[DBMAX], gb[DBMAX];
    slurp(PASSWD, pb, sizeof pb);
    slurp(GROUP, gb, sizeof gb);
    int uid = 1000;
    for (bool clash = true; clash && uid < 60000;) {
        clash = false;
        char key[16];
        snprintf(key, sizeof key, ":%d:", uid);
        if (strstr(pb, key) || strstr(gb, key)) { clash = true; uid++; }
    }
    char line[256];
    snprintf(line, sizeof line, "%s:x:%d:%d:%s,,,:/home/%s:/bin/bash", name, uid, uid, full[0] ? full : name, name);
    int r = append(PASSWD, line, 0644, 0);
    if (r < 0) return r;
    snprintf(line, sizeof line, "%s:x:%d:", name, uid);
    append(GROUP, line, 0644, 0);
    for (unsigned i = 0; i < sizeof std_groups / sizeof std_groups[0]; i++) group_member(std_groups[i], std_gids[i], name, true);
    if (admin) group_member("sudo", 27, name, true);
    r = user_set_password(name, pw ? pw : "");
    return r < 0 ? r : uid;
}

int user_remove(const char *name) {
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_NOENT;
    if (u.uid < 1000) return -E_PERM;                          /* root / sistem hesaplari silinmez */
    drop_line(PASSWD, name, 0644, 0);
    drop_line(SHADOW, name, 0640, 42);
    static char b[DBMAX];                                      /* tum gruplardan cikar, kendi grubunu sil */
    slurp(GROUP, b, sizeof b);
    char names[32][32];
    int nn = 0;
    FOR_LINES(b, l) {
        char *f[4];
        if (nn < 32 && split(l, f, 4) == 4 && in_csv(f[3], name)) strlcpy(names[nn++], f[0], 32);
    }
    for (int i = 0; i < nn; i++) group_member(names[i], -1, name, false);
    drop_line(GROUP, name, 0644, 0);
    return 0;
}

int user_set_admin(const char *name, int admin) {
    struct user u;
    if (user_by_name(name, &u) < 0) return -E_NOENT;
    if (u.uid == 0) return admin ? 0 : -E_PERM;
    return group_member("sudo", 27, name, admin != 0);
}
