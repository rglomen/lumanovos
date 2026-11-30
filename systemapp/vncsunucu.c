/* =============================================================================
 *  vncsunucu - Ekran Paylasimi (RFB 3.3/3.7/3.8 VNC sunucusu)
 *
 *  Pencere sunucusu (root) tarafindan /etc/ekranpaylasimi'da "acik=1" ise
 *  baslatilir. Ekrani salt-okunur esler (FB_MAP_RO), 64x64'luk karolarla
 *  degisen bolgeleri bulup Raw kodlamayla gonderir; fare/klavye olaylarini
 *  INPUT_INJECT ile sanki donanimdan gelmis gibi pencere sunucusuna verir.
 *
 *  Guvenlik: VNC parola dogrulamasi (DES ile 16 baytlik meydan okuma).
 *  Not: VNC protokolu goruntuyu SIFRELEMEZ; yalnizca guvendigin yerel agda
 *  ya da SSH/VPN tuneli icinden kullan.
 *  Desteklenenler: istemcinin piksel bicimi (8/16/32 bit), DesktopSize.
 * ============================================================================= */
#include "lum.h"

#define TILE 64
#define CONF "/etc/ekranpaylasimi"

/* ------------------------------------------------------------ DES (yalnizca sifreleme) */
static const uint8_t PC1[56] = {57,49,41,33,25,17,9,1,58,50,42,34,26,18,10,2,59,51,43,35,27,19,11,3,60,52,44,36,
                                63,55,47,39,31,23,15,7,62,54,46,38,30,22,14,6,61,53,45,37,29,21,13,5,28,20,12,4};
static const uint8_t PC2[48] = {14,17,11,24,1,5,3,28,15,6,21,10,23,19,12,4,26,8,16,7,27,20,13,2,
                                41,52,31,37,47,55,30,40,51,45,33,48,44,49,39,56,34,53,46,42,50,36,29,32};
static const uint8_t IP[64] = {58,50,42,34,26,18,10,2,60,52,44,36,28,20,12,4,62,54,46,38,30,22,14,6,64,56,48,40,32,24,16,8,
                               57,49,41,33,25,17,9,1,59,51,43,35,27,19,11,3,61,53,45,37,29,21,13,5,63,55,47,39,31,23,15,7};
static const uint8_t FP[64] = {40,8,48,16,56,24,64,32,39,7,47,15,55,23,63,31,38,6,46,14,54,22,62,30,37,5,45,13,53,21,61,29,
                               36,4,44,12,52,20,60,28,35,3,43,11,51,19,59,27,34,2,42,10,50,18,58,26,33,1,41,9,49,17,57,25};
static const uint8_t E[48] = {32,1,2,3,4,5,4,5,6,7,8,9,8,9,10,11,12,13,12,13,14,15,16,17,
                              16,17,18,19,20,21,20,21,22,23,24,25,24,25,26,27,28,29,28,29,30,31,32,1};
static const uint8_t P[32] = {16,7,20,21,29,12,28,17,1,15,23,26,5,18,31,10,2,8,24,14,32,27,3,9,19,13,30,6,22,11,4,25};
static const uint8_t SHIFTS[16] = {1,1,2,2,2,2,2,2,1,2,2,2,2,2,2,1};
static const uint8_t SB[8][64] = {
    {14,4,13,1,2,15,11,8,3,10,6,12,5,9,0,7,0,15,7,4,14,2,13,1,10,6,12,11,9,5,3,8,4,1,14,8,13,6,2,11,15,12,9,7,3,10,5,0,15,12,8,2,4,9,1,7,5,11,3,14,10,0,6,13},
    {15,1,8,14,6,11,3,4,9,7,2,13,12,0,5,10,3,13,4,7,15,2,8,14,12,0,1,10,6,9,11,5,0,14,7,11,10,4,13,1,5,8,12,6,9,3,2,15,13,8,10,1,3,15,4,2,11,6,7,12,0,5,14,9},
    {10,0,9,14,6,3,15,5,1,13,12,7,11,4,2,8,13,7,0,9,3,4,6,10,2,8,5,14,12,11,15,1,13,6,4,9,8,15,3,0,11,1,2,12,5,10,14,7,1,10,13,0,6,9,8,7,4,15,14,3,11,5,2,12},
    {7,13,14,3,0,6,9,10,1,2,8,5,11,12,4,15,13,8,11,5,6,15,0,3,4,7,2,12,1,10,14,9,10,6,9,0,12,11,7,13,15,1,3,14,5,2,8,4,3,15,0,6,10,1,13,8,9,4,5,11,12,7,2,14},
    {2,12,4,1,7,10,11,6,8,5,3,15,13,0,14,9,14,11,2,12,4,7,13,1,5,0,15,10,3,9,8,6,4,2,1,11,10,13,7,8,15,9,12,5,6,3,0,14,11,8,12,7,1,14,2,13,6,15,0,9,10,4,5,3},
    {12,1,10,15,9,2,6,8,0,13,3,4,14,7,5,11,10,15,4,2,7,12,9,5,6,1,13,14,0,11,3,8,9,14,15,5,2,8,12,3,7,0,4,10,1,13,11,6,4,3,2,12,9,5,15,10,11,14,1,7,6,0,8,13},
    {4,11,2,14,15,0,8,13,3,12,9,7,5,10,6,1,13,0,11,7,4,9,1,10,14,3,5,12,2,15,8,6,1,4,11,13,12,3,7,14,10,15,6,8,0,5,9,2,6,11,13,8,1,4,10,7,9,5,0,15,14,2,3,12},
    {13,2,8,4,6,15,11,1,10,9,3,14,5,0,12,7,1,15,13,8,10,3,7,4,12,5,6,11,0,14,9,2,7,11,4,1,9,12,14,2,0,6,10,13,15,3,5,8,2,1,14,7,4,10,8,13,15,12,9,0,3,5,6,11},
};

/* bit dizisi: in'in (1'den numarali, MSB ilk) secilen bitleri */
static uint64_t permute(uint64_t in, int in_bits, const uint8_t *tab, int n) {
    uint64_t out = 0;
    for (int i = 0; i < n; i++) out = out << 1 | ((in >> (in_bits - tab[i])) & 1);
    return out;
}

static void des_encrypt(const uint8_t key[8], const uint8_t in[8], uint8_t out[8]) {
    uint64_t k = 0, b = 0;
    for (int i = 0; i < 8; i++) { k = k << 8 | key[i]; b = b << 8 | in[i]; }
    uint64_t cd = permute(k, 64, PC1, 56);
    uint32_t c = (uint32_t)(cd >> 28), d = (uint32_t)(cd & 0xFFFFFFF);
    uint64_t sub[16];
    for (int r = 0; r < 16; r++) {
        for (int s = 0; s < SHIFTS[r]; s++) {
            c = ((c << 1) | (c >> 27)) & 0xFFFFFFF;
            d = ((d << 1) | (d >> 27)) & 0xFFFFFFF;
        }
        sub[r] = permute((uint64_t)c << 28 | d, 56, PC2, 48);
    }
    b = permute(b, 64, IP, 64);
    uint32_t l = (uint32_t)(b >> 32), rr = (uint32_t)b;
    for (int r = 0; r < 16; r++) {
        uint64_t x = permute(rr, 32, E, 48) ^ sub[r];
        uint32_t f = 0;
        for (int s = 0; s < 8; s++) {
            int six = (int)(x >> (42 - 6 * s)) & 63;
            int row = (six & 32) >> 4 | (six & 1), col = (six >> 1) & 15;
            f = f << 4 | SB[s][row * 16 + col];
        }
        f = (uint32_t)permute(f, 32, P, 32);
        uint32_t t = rr;
        rr = l ^ f;
        l = t;
    }
    b = permute((uint64_t)rr << 32 | l, 64, FP, 64);
    for (int i = 7; i >= 0; i--) { out[i] = (uint8_t)b; b >>= 8; }
}

/* VNC: anahtar = parolanin ilk 8 bayti, her baytin bitleri ters sirada */
static void vnc_encrypt(const char *pw, const uint8_t chal[16], uint8_t resp[16]) {
    uint8_t key[8] = {0};
    for (int i = 0; i < 8 && pw[i]; i++) {
        uint8_t v = (uint8_t)pw[i], r = 0;
        for (int j = 0; j < 8; j++) if (v & (1 << j)) r |= (uint8_t)(0x80 >> j);
        key[i] = r;
    }
    des_encrypt(key, chal, resp);
    des_encrypt(key, chal + 8, resp + 8);
}

/* ------------------------------------------------------------ ag yardimcilari */
static int sock = -1;
static uint8_t obuf[65536];
static int olen;

static bool flush_out(void) {
    if (olen && tcp_send(sock, obuf, olen) != olen) return false;
    olen = 0;
    return true;
}
static bool put(const void *d, int n) {
    const uint8_t *p = d;
    while (n > 0) {
        int k = (int)sizeof obuf - olen < n ? (int)sizeof obuf - olen : n;
        memcpy(obuf + olen, p, (size_t)k);
        olen += k; p += k; n -= k;
        if (olen == (int)sizeof obuf && !flush_out()) return false;
    }
    return true;
}
static bool put8(int v) { uint8_t b = (uint8_t)v; return put(&b, 1); }
static bool put16(int v) { uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v}; return put(b, 2); }
static bool put32(uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; return put(b, 4); }

static bool get(void *d, int n) {                    /* en cok 30 sn bekler */
    uint8_t *p = d;
    int tries = 0;
    while (n > 0) {
        long r = tcp_recv(sock, p, n);
        if (r == -E_AGAIN && ++tries < 3) continue;
        if (r <= 0) return false;
        p += r; n -= (int)r;
    }
    return true;
}
static uint16_t rd16(const uint8_t *b) { return (uint16_t)(b[0] << 8 | b[1]); }
static uint32_t rd32(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }

/* ------------------------------------------------------------ ekran */
static struct lum_fbinfo fbi;
static const uint8_t *fb;
static long fb_pages;
static int W, H;
static uint32_t *cur, *prev;                         /* son ekran ve istemcinin bildigi ekran */

static bool map_screen(void) {
    if (fb_info(&fbi) < 0) return false;
    const void *m = fb_map_ro(fb_pages);
    if (!m) return false;
    fb = m;
    fb_pages = ((long)fbi.pitch * fbi.height + 4095) / 4096;
    if (fbi.width != W || fbi.height != H) {
        W = fbi.width; H = fbi.height;
        free(cur); free(prev);
        cur = malloc((size_t)W * H * 4);
        prev = malloc((size_t)W * H * 4);
        if (!cur || !prev) return false;
        memset(prev, 0, (size_t)W * H * 4);
    }
    return true;
}

static void snapshot(void) {
    for (int y = 0; y < H; y++) {
        const uint8_t *s = fb + (size_t)y * fbi.pitch;
        uint32_t *d = cur + (size_t)y * W;
        if (fbi.bpp == 32) memcpy(d, s, (size_t)W * 4);
        else if (fbi.bpp == 24) for (int x = 0; x < W; x++) d[x] = (uint32_t)s[x * 3] | (uint32_t)s[x * 3 + 1] << 8 | (uint32_t)s[x * 3 + 2] << 16;
        else for (int x = 0; x < W; x++) {           /* 16 bit 565 */
            uint16_t v = (uint16_t)(s[x * 2] | s[x * 2 + 1] << 8);
            d[x] = (uint32_t)((v >> 11) * 255 / 31) << 16 | (uint32_t)(((v >> 5) & 63) * 255 / 63) << 8 | (uint32_t)((v & 31) * 255 / 31);
        }
    }
}

/* istemcinin piksel bicimi */
static struct { int bpp, big, rmax, gmax, bmax, rsh, gsh, bsh; } pf = {32, 0, 255, 255, 255, 16, 8, 0};
static bool native_pf(void) { return pf.bpp == 32 && !pf.big && pf.rmax == 255 && pf.gmax == 255 && pf.bmax == 255 && pf.rsh == 16 && pf.gsh == 8 && !pf.bsh; }

static bool send_rect(int x, int y, int w, int h) {
    if (!put16(x) || !put16(y) || !put16(w) || !put16(h) || !put32(0)) return false;   /* Raw */
    static uint8_t line[2560 * 4];
    int bpp = pf.bpp / 8;
    for (int r = 0; r < h; r++) {
        const uint32_t *s = cur + (size_t)(y + r) * W + x;
        if (native_pf()) { if (!put(s, w * 4)) return false; continue; }
        for (int i = 0; i < w; i++) {
            uint32_t p = s[i], R = p >> 16 & 255, G = p >> 8 & 255, B = p & 255;
            uint32_t v = (R * (uint32_t)pf.rmax / 255) << pf.rsh | (G * (uint32_t)pf.gmax / 255) << pf.gsh | (B * (uint32_t)pf.bmax / 255) << pf.bsh;
            uint8_t *o = line + i * bpp;
            for (int k = 0; k < bpp; k++) o[k] = (uint8_t)(pf.big ? v >> (8 * (bpp - 1 - k)) : v >> (8 * k));
        }
        if (!put(line, w * bpp)) return false;
    }
    return true;
}

/* degisen karolari bul ve gonder (full: hepsi). gonderilen dikdortgen sayisi ya da -1 */
static int send_update(bool full, bool resized) {
    snapshot();
    static struct vrect { uint16_t x, y, w, h; } rects[2048];
    int n = 0;
    for (int ty = 0; ty < H; ty += TILE) {
        int th = H - ty < TILE ? H - ty : TILE;
        int run_x = -1;
        for (int tx = 0; tx <= W; tx += TILE) {
            bool ch = false;
            if (tx < W) {
                int tw = W - tx < TILE ? W - tx : TILE;
                if (full) ch = true;
                else for (int r = 0; r < th && !ch; r++)
                    ch = memcmp(cur + (size_t)(ty + r) * W + tx, prev + (size_t)(ty + r) * W + tx, (size_t)tw * 4) != 0;
            }
            if (ch && run_x < 0) run_x = tx;
            if (!ch && run_x >= 0) {                 /* yatay komsu karolari birlestir */
                int end = tx < W ? tx : W;
                if (n < 2048) rects[n++] = (struct vrect){(uint16_t)run_x, (uint16_t)ty, (uint16_t)(end - run_x), (uint16_t)th};
                run_x = -1;
            }
        }
    }
    if (!n && !resized) return 0;
    put8(0); put8(0);
    put16(n + (resized ? 1 : 0));
    if (resized) { put16(0); put16(0); put16(W); put16(H); put32((uint32_t)-223); }   /* DesktopSize */
    for (int i = 0; i < n; i++)
        if (!send_rect(rects[i].x, rects[i].y, rects[i].w, rects[i].h)) return -1;
    if (!flush_out()) return -1;
    memcpy(prev, cur, (size_t)W * H * 4);
    return n;
}

/* ------------------------------------------------------------ girdi */
static int mods, last_mask, last_x, last_y;

static uint32_t keysym_to_unicode(uint32_t k) {
    if (k >= 0x20 && k <= 0x7E) return k;
    if (k >= 0xA0 && k <= 0xFF) return k;           /* Latin-1 = Unicode */
    if ((k & 0xFF000000) == 0x01000000) return k & 0xFFFFFF;
    switch (k) {                                     /* Turkce (Latin-3/9) */
    case 0x2bb: return 0x11F; case 0x2ab: return 0x11E;  /* gG breve */
    case 0x1ba: return 0x15F; case 0x1aa: return 0x15E;  /* sS cedilla */
    case 0x2b9: return 0x131; case 0x2a9: return 0x130;  /* noktasiz i, noktali I */
    case 0x20ac: case 0x13a4: return 0x20AC;
    }
    return 0;
}

static void key_event(int down, uint32_t k) {
    int m = 0;
    if (k == 0xffe1 || k == 0xffe2) m = MOD_SHIFT;
    else if (k == 0xffe3 || k == 0xffe4) m = MOD_CTRL;
    else if (k == 0xffe9 || k == 0xffea || k == 0xffe7 || k == 0xffe8 || k == 0xffeb || k == 0xffec) m = MOD_ALT;
    if (m) { mods = down ? mods | m : mods & ~m; return; }
    if (!down) return;
    struct lum_input e = {KMSG_INPUT, IN_KEY, 0, 0, (uint32_t)mods, 0, 0, 0, 0};
    switch (k) {
    case 0xff0d: case 0xff8d: e.key = KEY_ENTER; break;
    case 0xff08: e.key = KEY_BACKSPACE; break;
    case 0xff09: e.key = KEY_TAB; break;
    case 0xff1b: e.key = KEY_ESC; break;
    case 0xff51: e.key = KEY_LEFT; break;
    case 0xff52: e.key = KEY_UP; break;
    case 0xff53: e.key = KEY_RIGHT; break;
    case 0xff54: e.key = KEY_DOWN; break;
    case 0xffff: case 0xff9f: e.key = KEY_DELETE; break;
    case 0xff50: e.key = KEY_HOME; break;
    case 0xff57: e.key = KEY_END; break;
    default: {
        uint32_t u = keysym_to_unicode(k);
        if (!u) return;
        e.key = KEY_CHAR;
        e.ch = u;
        if (u == ' ') e.ch = ' ';
    }
    }
    input_inject(&e);
}

static void pointer_event(int mask, int x, int y) {
    if (x >= W) x = W - 1;
    if (y >= H) y = H - 1;
    /* RFB: 1 sol, 2 orta, 4 sag, 8/16 tekerlek; LumanovOS: bit0 sol, bit1 sag, bit2 orta */
    int btn = (mask & 1) | (mask & 4 ? 2 : 0) | (mask & 2 ? 4 : 0);
    int dz = 0;
    if ((mask & 8) && !(last_mask & 8)) dz = -1;
    if ((mask & 16) && !(last_mask & 16)) dz = 1;
    if (x != last_x || y != last_y || (mask & 7) != (last_mask & 7) || dz) {
        struct lum_input e = {KMSG_INPUT, IN_MOUSE_ABS, 0, 0, 0,
                              (int32_t)(((int64_t)x * 32768 + W - 1) / W), (int32_t)(((int64_t)y * 32768 + H - 1) / H), dz, (uint32_t)btn};
        input_inject(&e);
    }
    last_mask = mask; last_x = x; last_y = y;
}

/* ------------------------------------------------------------ oturum */
static char password[64], host_name[48] = "LumanovOS";
static int port = 5900;

static void load_conf(bool *enabled) {
    *enabled = false;
    password[0] = 0;
    char buf[512];
    int fd = open(CONF, O_RDONLY);
    if (fd < 0) return;
    long n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (!strncmp(l, "acik=", 5)) *enabled = atoi(l + 5) == 1;
        else if (!strncmp(l, "parola=", 7)) snprintf(password, sizeof password, "%s", l + 7);
        else if (!strncmp(l, "port=", 5)) port = atoi(l + 5);
        if (!e) break;
        l = e + 1;
    }
    fd = open("/etc/sistem.conf", O_RDONLY);
    if (fd >= 0) {
        n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n > 0) {
            buf[n] = 0;
            char *h = strstr(buf, "bilgisayar=");
            if (h) { h += 11; int k = 0; while (h[k] && h[k] != '\n' && k < 46) { host_name[k] = h[k]; k++; } host_name[k] = 0; }
        }
    }
}

static bool handshake(void) {
    uint8_t b[32];
    if (!put("RFB 003.008\n", 12) || !flush_out() || !get(b, 12)) return false;
    int minor = (b[8] - '0') * 100 + (b[9] - '0') * 10 + (b[10] - '0');
    if (memcmp(b, "RFB 003.", 8)) return false;
    if (minor < 7) {                                 /* 3.3: sunucu tur secer */
        put32(2);
    } else {
        put8(1); put8(2);                            /* tek secenek: VNC parola dogrulamasi */
        if (!flush_out() || !get(b, 1) || b[0] != 2) return false;
    }
    uint8_t chal[16], resp[16], exp[16];
    getrandom(chal, 16);
    put(chal, 16);
    if (!flush_out() || !get(resp, 16)) return false;
    vnc_encrypt(password, chal, exp);
    if (memcmp(resp, exp, 16)) {
        put32(1);
        if (minor >= 8) { const char *m = "Parola yanlis"; put32((uint32_t)strlen(m)); put(m, (int)strlen(m)); }
        flush_out();
        sleep_ms(1500);                              /* kaba kuvvet denemelerini yavaslat */
        return false;
    }
    put32(0);
    if (!flush_out() || !get(b, 1)) return false;    /* ClientInit: paylasimli bayragi */
    /* ServerInit */
    char name[96];
    snprintf(name, sizeof name, "%s (LumanovOS " LUM_VERSION ")", host_name);
    put16(W); put16(H);
    uint8_t spf[16] = {32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0, 0, 0, 0};
    put(spf, 16);
    put32((uint32_t)strlen(name));
    put(name, (int)strlen(name));
    return flush_out();
}

static void serve(void) {
    pf.bpp = 32; pf.big = 0; pf.rmax = pf.gmax = pf.bmax = 255; pf.rsh = 16; pf.gsh = 8; pf.bsh = 0;
    mods = last_mask = 0;
    if (!map_screen() || !handshake()) return;
    printf("[vnc] istemci baglandi\n");
    bool want = false, want_full = true, desk_size = false, resized = false;
    long last_check = 0;
    for (;;) {
        long av = tcp_poll(sock);
        if (av < 0) break;
        if (av > 0) {
            uint8_t t, b[20];
            if (!get(&t, 1)) break;
            if (t == 0) {                            /* SetPixelFormat */
                if (!get(b, 19)) break;
                const uint8_t *p = b + 3;
                if (p[0] != 8 && p[0] != 16 && p[0] != 32) break;
                pf.bpp = p[0]; pf.big = p[2];
                pf.rmax = rd16(p + 4); pf.gmax = rd16(p + 6); pf.bmax = rd16(p + 8);
                pf.rsh = p[10]; pf.gsh = p[11]; pf.bsh = p[12];
                want_full = true;
            } else if (t == 2) {                     /* SetEncodings */
                if (!get(b, 3)) break;
                int n = rd16(b + 1);
                desk_size = false;
                for (int i = 0; i < n; i++) {
                    if (!get(b, 4)) return;
                    if ((int32_t)rd32(b) == -223) desk_size = true;
                }
            } else if (t == 3) {                     /* FramebufferUpdateRequest */
                if (!get(b, 9)) break;
                want = true;
                if (!b[0]) want_full = true;
            } else if (t == 4) {                     /* KeyEvent */
                if (!get(b, 7)) break;
                key_event(b[0], rd32(b + 3));
            } else if (t == 5) {                     /* PointerEvent */
                if (!get(b, 5)) break;
                pointer_event(b[0], rd16(b + 1), rd16(b + 3));
            } else if (t == 6) {                     /* ClientCutText: pano yok, atla */
                if (!get(b, 7)) break;
                uint32_t len = rd32(b + 3);
                while (len) { uint8_t tmp[256]; int k = len > 256 ? 256 : (int)len; if (!get(tmp, k)) return; len -= (uint32_t)k; }
            } else break;                            /* bilinmeyen mesaj */
            continue;
        }
        /* cozunurluk degisti mi? (ayarlardan) */
        long now = (long)uptime_ms();
        if (now - last_check > 1000) {
            last_check = now;
            struct lum_fbinfo f;
            if (fb_info(&f) == 0 && (f.width != W || f.height != H)) {
                if (!desk_size) break;               /* istemci desteklemiyor: kopar, yeniden baglansin */
                if (!map_screen()) break;
                resized = want_full = true;
            }
        }
        if (want) {
            int r = send_update(want_full, resized);
            if (r < 0) break;
            if (r > 0 || want_full || resized) want = false;
            want_full = resized = false;
        }
        sleep_ms(want ? 40 : 15);
    }
    printf("[vnc] istemci ayrildi\n");
}

int main(void) {
    if (getuid() != 0) { printf("vncsunucu: root olarak calismali (Ayarlar > Genel > Ekran Paylasimi)\n"); return 1; }
    bool on;
    load_conf(&on);
    if (!on) { printf("vncsunucu: ekran paylasimi kapali (%s)\n", CONF); return 1; }
    if (strlen(password) < 4) { printf("vncsunucu: parola en az 4 karakter olmali\n"); return 1; }
    int l = -1;
    for (int i = 0; i < 30 && l < 0; i++) {         /* ag hazir olana kadar bekle */
        l = tcp_listen(port);
        if (l < 0) sleep_ms(1000);
    }
    if (l < 0) { printf("vncsunucu: %d portu dinlenemedi (%s)\n", port, strerror(l)); return 1; }
    printf("[vnc] ekran paylasimi: port %d\n", port);
    for (;;) {
        int c = tcp_accept(l, 2000);
        if (c < 0) continue;
        load_conf(&on);
        if (!on) { tcp_close(c); continue; }
        sock = c;
        olen = 0;
        serve();
        tcp_close(c);
        sock = -1;
    }
}
