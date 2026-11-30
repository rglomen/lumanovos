/* HTTP/1.1 + HTTPS istemcisi: http_get (yonlendirme, chunked, Content-Length) */
#include "lum.h"
#include "tls.h"

struct conn { int sock; tls_t *tls; };

static long c_send(struct conn *c, const void *b, long n) { return c->tls ? tls_write(c->tls, b, n) : tcp_send(c->sock, b, n); }
static long c_recv(struct conn *c, void *b, long n) { return c->tls ? tls_read(c->tls, b, n) : tcp_recv(c->sock, b, n); }
static void c_close(struct conn *c) { if (c->tls) tls_close(c->tls); tcp_close(c->sock); }

static int lower(int ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; }
static bool hdr_is(const char *line, const char *name) {
    while (*name) if (lower(*line++) != *name++) return false;
    return *line == ':';
}
static const char *hdr_val(const char *line) {
    while (*line && *line != ':') line++;
    if (*line) line++;
    while (*line == ' ') line++;
    return line;
}


/* ------------------------------------------------------------ cerez kavanozu (bellekte, surec omru) */
#define MAX_COOKIES 160
struct cookie { char domain[64], path[48], name[48], value[256]; bool secure, hostonly; };
static struct cookie jar[MAX_COOKIES];
static int njar;
static bool g_cookies = true;

void http_set_cookies(bool on) { g_cookies = on; if (!on) njar = 0; }
int  http_cookie_count(void) { return njar; }
void http_clear_cookies(void) { njar = 0; }

static bool ieq(const char *a, const char *b) { while (*a && lower(*a) == lower(*b)) { a++; b++; } return !*a && !*b; }

static bool domain_match(const char *host, const struct cookie *ck) {
    if (ck->hostonly) return ieq(host, ck->domain);
    int hl = (int)strlen(host), dl = (int)strlen(ck->domain);
    if (hl < dl) return false;
    if (!ieq(host + hl - dl, ck->domain)) return false;
    return hl == dl || host[hl - dl - 1] == '.';
}

static void cookie_set(const char *host, const char *path, const char *v) {
    struct cookie ck;
    memset(&ck, 0, sizeof ck);
    const char *eq = strchr(v, '='), *semi = strchr(v, ';');
    if (!eq || (semi && semi < eq)) return;
    int nl = (int)(eq - v);
    while (nl > 0 && v[nl - 1] == ' ') nl--;
    if (nl <= 0 || nl >= (int)sizeof ck.name) return;
    memcpy(ck.name, v, (size_t)nl);
    const char *val = eq + 1, *ve = semi ? semi : val + strlen(val);
    if (ve - val >= (int)sizeof ck.value) return;
    memcpy(ck.value, val, (size_t)(ve - val));
    snprintf(ck.domain, sizeof ck.domain, "%s", host);
    ck.hostonly = true;
    /* varsayilan yol: istek yolunun dizini */
    const char *ls = strrchr(path, '/');
    int pl = ls && ls != path ? (int)(ls - path) : 1;
    if (pl >= (int)sizeof ck.path) pl = 1;
    memcpy(ck.path, path, (size_t)pl); ck.path[pl] = 0;
    bool del = false;
    for (const char *a = semi; a && *a;) {
        a++;
        while (*a == ' ') a++;
        const char *ae = strchr(a, ';');
        int al = ae ? (int)(ae - a) : (int)strlen(a);
        char at[128];
        if (al >= (int)sizeof at) al = sizeof at - 1;
        memcpy(at, a, (size_t)al); at[al] = 0;
        char *ev = strchr(at, '=');
        if (ev) *ev++ = 0;
        if (ieq(at, "domain") && ev && *ev) {
            if (*ev == '.') ev++;
            int hl = (int)strlen(host), dl = (int)strlen(ev);
            /* yalnizca kendi alanina veya ust alanina (en az bir nokta) */
            if (dl > hl || !ieq(host + hl - dl, ev) || (hl != dl && host[hl - dl - 1] != '.') || !strchr(ev, '.')) return;
            snprintf(ck.domain, sizeof ck.domain, "%s", ev);
            ck.hostonly = false;
        } else if (ieq(at, "path") && ev && *ev == '/') snprintf(ck.path, sizeof ck.path, "%s", ev);
        else if (ieq(at, "secure")) ck.secure = true;
        else if (ieq(at, "max-age") && ev && atol(ev) <= 0) del = true;
        else if (ieq(at, "expires") && ev && (strstr(ev, "1970") || strstr(ev, "1969"))) del = true;
        a = ae;
    }
    for (int i = 0; i < njar; i++)
        if (!strcmp(jar[i].name, ck.name) && ieq(jar[i].domain, ck.domain) && !strcmp(jar[i].path, ck.path)) {
            if (del) { jar[i] = jar[--njar]; return; }
            jar[i] = ck;
            return;
        }
    if (del) return;
    if (njar == MAX_COOKIES) { memmove(jar, jar + 1, sizeof jar[0] * (MAX_COOKIES - 1)); njar--; }
    jar[njar++] = ck;
}

static int cookie_header(const char *host, const char *path, bool tls, char *out, int max) {
    int n = 0;
    for (int i = 0; i < njar; i++) {
        const struct cookie *ck = &jar[i];
        if (ck->secure && !tls) continue;
        if (!domain_match(host, ck)) continue;
        int pl = (int)strlen(ck->path);
        if (strncmp(path, ck->path, (size_t)pl) || (pl > 1 && path[pl] && path[pl] != '/' && path[pl] != '?' && ck->path[pl - 1] != '/')) continue;
        int need = (int)(strlen(ck->name) + strlen(ck->value) + 3);
        if (n + need + 12 >= max) break;
        n += snprintf(out + n, (size_t)(max - n), "%s%s=%s", n ? "; " : "Cookie: ", ck->name, ck->value);
    }
    if (n) n += snprintf(out + n, (size_t)(max - n), "\r\n");
    return n;
}

static int parse_url(const char *url, bool *tls, char *host, int hmax, int *port, char *path, int pmax);
/* document.cookie: istek basligi bicimi olmadan "a=1; b=2" */
void http_cookie_get(const char *url, char *out, int max) {
    bool tls; char host[128], path[1024]; int port;
    out[0] = 0;
    if (parse_url(url, &tls, host, sizeof host, &port, path, sizeof path) < 0) return;
    static char tmp[8192];
    int n = cookie_header(host, path, tls, tmp, sizeof tmp);
    if (n > 10) { tmp[n - 2] = 0; snprintf(out, (size_t)max, "%s", tmp + 8); }
}
void http_cookie_set(const char *url, const char *v) {
    bool tls; char host[128], path[1024]; int port;
    if (!g_cookies || parse_url(url, &tls, host, sizeof host, &port, path, sizeof path) < 0) return;
    cookie_set(host, path, v);
}

/* url -> sema, sunucu, port, yol */
static int parse_url(const char *url, bool *tls, char *host, int hmax, int *port, char *path, int pmax) {
    *tls = false;
    *port = 80;
    if (!strncmp(url, "https://", 8)) { url += 8; *tls = true; *port = 443; }
    else if (!strncmp(url, "http://", 7)) url += 7;
    else if (strstr(url, "://")) return -1;
    int k = 0;
    while (*url && *url != '/' && *url != ':' && *url != '?' && k < hmax - 1) host[k++] = *url++;
    host[k] = 0;
    if (!k) return -1;
    if (*url == ':') { url++; *port = atoi(url); while (*url >= '0' && *url <= '9') url++; }
    if (*url == '?') snprintf(path, (size_t)pmax, "/%s", url);
    else snprintf(path, (size_t)pmax, "%s", *url ? url : "/");
    return 0;
}

/* tampon: basliklar ve govde okumasi icin */
struct rd { struct conn *c; char buf[8192]; int h, t; bool eof; };

static int rd_byte(struct rd *r) {
    if (r->h == r->t) {
        if (r->eof) return -1;
        long n = c_recv(r->c, r->buf, sizeof r->buf);
        if (n <= 0) { r->eof = true; return -1; }
        r->h = 0; r->t = (int)n;
    }
    return (unsigned char)r->buf[r->h++];
}
static int rd_line(struct rd *r, char *out, int max) {
    int n = 0, ch;
    while ((ch = rd_byte(r)) >= 0 && ch != '\n') if (ch != '\r' && n < max - 1) out[n++] = (char)ch;
    out[n] = 0;
    return ch < 0 && n == 0 ? -1 : n;
}

static bool grow(struct http_resp *r, long *cap, long need, long maxbytes) {
    if (need + 1 <= *cap) return true;
    if (need > maxbytes) return false;
    long nc = *cap ? *cap * 2 : 65536;
    while (nc < need + 1) nc *= 2;
    if (nc > maxbytes + 1) nc = maxbytes + 1;
    char *nb = realloc(r->body, (size_t)nc);
    if (!nb) return false;
    r->body = nb;
    *cap = nc;
    return true;
}

static bool g_tls_verify = true;

/* ---- kalici baglanti havuzu (HTTP/1.1 keep-alive): ayni sunucuya ardisik istekler
 *      yeni TCP + TLS el sikismasi + sertifika dogrulamasi yapmaz */
struct pooled {
    bool used, tls, verify, verified;
    int port;
    char host[128], cipher[40], issuer[64], root_ca[64];
    struct conn c;
};
static struct pooled pool[4];

static int pool_take(const char *host, int port, bool tls, bool verify, struct pooled *out) {
    for (int i = 0; i < 4; i++)
        if (pool[i].used && pool[i].port == port && pool[i].tls == tls && pool[i].verify == verify && !strcmp(pool[i].host, host)) {
            *out = pool[i];
            pool[i].used = false;
            return 1;
        }
    return 0;
}

static void pool_put(const struct pooled *p) {
    int slot = -1;
    for (int i = 0; i < 4 && slot < 0; i++) if (!pool[i].used) slot = i;
    if (slot < 0) { c_close(&pool[0].c); slot = 0; }      /* en eskiyi kapat */
    pool[slot] = *p;
    pool[slot].used = true;
}

static int fetch_once(const char *method, const char *url, const char *body, long blen, const char *ctype,
                      struct http_resp *r, long maxbytes, char *location,
                      void (*progress)(long, long, void *), void *ctx) {
    bool use_tls;
    char host[128], path[1024];
    int port;
    if (parse_url(url, &use_tls, host, sizeof host, &port, path, sizeof path) < 0) {
        snprintf(r->err, sizeof r->err, "gecersiz adres");
        return -1;
    }
    struct pooled pc;
    memset(&pc, 0, sizeof pc);
    bool reused = false;
    int attempt = 0;
again:
    reused = attempt == 0 && pool_take(host, port, use_tls, g_tls_verify, &pc);
    struct conn c;
    if (reused) {
        c = pc.c;
    } else {
        uint32_t ip;
        int e = net_resolve(host, &ip);
        if (e < 0) { snprintf(r->err, sizeof r->err, "%s bulunamadi (DNS)", host); return -1; }
        c.sock = tcp_open(ip, port);
        c.tls = 0;
        if (c.sock < 0) { snprintf(r->err, sizeof r->err, "%s:%d baglanilamadi", host, port); return -1; }
        memset(&pc, 0, sizeof pc);
        snprintf(pc.host, sizeof pc.host, "%s", host);
        pc.port = port;
        pc.tls = use_tls;
        pc.verify = g_tls_verify;
        if (use_tls) {
            char terr[80];
            c.tls = tls_connect_ex(c.sock, host, g_tls_verify, terr, sizeof terr);
            if (!c.tls) { snprintf(r->err, sizeof r->err, "TLS: %s", terr); tcp_close(c.sock); return -1; }
            pc.verified = tls_is_verified(c.tls);
            snprintf(pc.cipher, sizeof pc.cipher, "%s", tls_cipher_name(c.tls));
            snprintf(pc.issuer, sizeof pc.issuer, "%s", tls_cert_issuer(c.tls));
            snprintf(pc.root_ca, sizeof pc.root_ca, "%s", tls_cert_root(c.tls));
        }
    }
    pc.c = c;
    if (use_tls) {
        r->secure = true;
        r->verified = pc.verified;
        snprintf(r->cipher, sizeof r->cipher, "%s", pc.cipher);
        snprintf(r->issuer, sizeof r->issuer, "%s", pc.issuer);
        snprintf(r->root_ca, sizeof r->root_ca, "%s", pc.root_ca);
    } else {
        r->secure = false;
        r->verified = false;
        r->cipher[0] = 0;
        r->issuer[0] = 0;
        r->root_ca[0] = 0;
    }
    static char req[8192];
    int n = snprintf(req, sizeof req,
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (LumanovOS " LUM_VERSION "; x86_64) LumanovBrowser/" LUM_VERSION "\r\n"
                     "Accept: text/html,application/xhtml+xml,image/*,*/*;q=0.8\r\nAccept-Language: tr-TR,tr;q=0.9,en;q=0.7\r\n"
                     "Accept-Encoding: identity\r\nConnection: keep-alive\r\n", method, path, host);
    if (g_cookies) n += cookie_header(host, path, use_tls, req + n, (int)sizeof req - n - 512);
    if (body) n += snprintf(req + n, sizeof req - (size_t)n, "Content-Type: %s\r\nContent-Length: %ld\r\n",
                            ctype ? ctype : "application/x-www-form-urlencoded", blen);
    n += snprintf(req + n, sizeof req - (size_t)n, "\r\n");
    if (c_send(&c, req, n) < 0 || (body && blen && c_send(&c, body, blen) < 0)) {
        c_close(&c);
        if (reused) { attempt++; goto again; }             /* sunucu bosta kapatmis: yeniden bagla */
        snprintf(r->err, sizeof r->err, "istek gonderilemedi");
        return -1;
    }

    static struct rd rd;
    memset(&rd, 0, sizeof rd);
    rd.c = &c;
    static char line[4096];
    if (rd_line(&rd, line, sizeof line) < 0 || strncmp(line, "HTTP/", 5)) {
        c_close(&c);
        if (reused) { attempt++; goto again; }
        snprintf(r->err, sizeof r->err, "gecersiz HTTP yaniti");
        return -1;
    }
    char *sp = strchr(line, ' ');
    r->status = sp ? atoi(sp + 1) : 0;
    long clen = -1;
    bool chunked = false, conn_close = false;
    location[0] = 0;
    r->type[0] = 0;
    r->disp[0] = 0;
    while (rd_line(&rd, line, sizeof line) > 0) {
        if (hdr_is(line, "content-length")) clen = atol(hdr_val(line));
        else if (hdr_is(line, "transfer-encoding") && strstr(hdr_val(line), "chunked")) chunked = true;
        else if (hdr_is(line, "content-type")) snprintf(r->type, sizeof r->type, "%s", hdr_val(line));
        else if (hdr_is(line, "location")) snprintf(location, 1024, "%s", hdr_val(line));
        else if (hdr_is(line, "set-cookie") && g_cookies) cookie_set(host, path, hdr_val(line));
        else if (hdr_is(line, "content-disposition")) snprintf(r->disp, sizeof r->disp, "%s", hdr_val(line));
        else if (hdr_is(line, "connection") && (strstr(hdr_val(line), "close") || strstr(hdr_val(line), "Close"))) conn_close = true;
    }
    if (r->status >= 300 && r->status < 400 && location[0]) {
        /* yonlendirme govdesi kucuktur: Content-Length biliniyorsa atla ve baglantiyi koru */
        bool keep = false;
        if (!conn_close && !chunked && clen >= 0 && clen < 65536) {
            long left = clen;
            while (left > 0) {
                if (rd.h == rd.t) { long k = c_recv(&c, rd.buf, sizeof rd.buf); if (k <= 0) break; rd.h = 0; rd.t = (int)k; }
                long k = rd.t - rd.h < left ? rd.t - rd.h : left;
                rd.h += (int)k; left -= k;
            }
            keep = left == 0 && rd.h == rd.t;
        }
        if (keep) pool_put(&pc); else c_close(&c);
        return 1;
    }

    long cap = 0, got = 0;
    r->body = 0;
    bool too_big = false, framed_ok = false;
    for (;;) {
        long want;
        if (chunked) {
            if (rd_line(&rd, line, sizeof line) < 0) break;
            want = strtol(line, 0, 16);
            if (want <= 0) {                                /* son parca: trailer satirlari */
                int k;
                while ((k = rd_line(&rd, line, sizeof line)) > 0) {}
                framed_ok = k == 0;
                break;
            }
        } else want = clen >= 0 ? clen - got : 1L << 40;
        long left = want;
        while (left > 0) {
            if (!grow(r, &cap, got + 1, maxbytes)) { too_big = true; break; }
            if (rd.h == rd.t) {
                if (rd.eof) break;
                long k = c_recv(&c, rd.buf, sizeof rd.buf);
                if (k <= 0) { rd.eof = true; break; }
                rd.h = 0; rd.t = (int)k;
            }
            long k = rd.t - rd.h;
            if (k > left) k = left;
            if (!grow(r, &cap, got + k, maxbytes)) { too_big = true; break; }
            memcpy(r->body + got, rd.buf + rd.h, (size_t)k);
            rd.h += (int)k;
            got += k;
            left -= k;
            if (progress) progress(got, chunked ? -1 : clen, ctx);
        }
        if (too_big || !chunked) { if (!chunked && clen >= 0 && got == clen) framed_ok = true; break; }
        rd_line(&rd, line, sizeof line);                    /* parca sonu CRLF */
        if (rd.eof) break;
    }
    if (framed_ok && !conn_close && !too_big && rd.h == rd.t && !rd.eof) pool_put(&pc);   /* sonraki istek icin acik tut */
    else c_close(&c);
    if (too_big) { snprintf(r->err, sizeof r->err, "yanit cok buyuk (> %ld KB)", maxbytes / 1024); free(r->body); r->body = 0; return -1; }
    if (!r->body) { r->body = malloc(1); }
    r->body[got] = 0;
    r->len = got;
    return 0;
}

int http_request(const char *method, const char *url, const char *body, long blen, const char *ctype,
                 struct http_resp *r, long maxbytes, void (*progress)(long, long, void *), void *ctx) {
    memset(r, 0, sizeof *r);
    snprintf(r->url, sizeof r->url, "%s", url);
    static char loc[1024];
    for (int hop = 0; hop < 6; hop++) {
        int k = fetch_once(method, r->url, body, blen, ctype, r, maxbytes, loc, progress, ctx);
        if (k < 0) { r->status = r->status ? r->status : -1; return -1; }
        if (k == 0) return 0;
        /* yonlendirme: mutlak, kok-goreli ya da goreli */
        char next[1024];
        if (strstr(loc, "://")) snprintf(next, sizeof next, "%s", loc);
        else {
            const char *s = strstr(r->url, "://");
            const char *hs = s ? s + 3 : r->url;
            const char *pe = hs;
            while (*pe && *pe != '/' && *pe != '?') pe++;
            int base = (int)(pe - r->url);
            if (loc[0] == '/' && loc[1] == '/') snprintf(next, sizeof next, "%.*s%s", (int)(hs - r->url) - 2, r->url, loc);
            else if (loc[0] == '/') snprintf(next, sizeof next, "%.*s%s", base, r->url, loc);
            else snprintf(next, sizeof next, "%.*s/%s", base, r->url, loc);
        }
        snprintf(r->url, sizeof r->url, "%s", next);
        if (r->status != 307 && r->status != 308) { method = "GET"; body = 0; blen = 0; }   /* 301/302/303: GET'e don */
    }
    snprintf(r->err, sizeof r->err, "cok fazla yonlendirme");
    return -1;
}

int http_get(const char *url, struct http_resp *r, long maxbytes,
             void (*progress)(long, long, void *), void *ctx) {
    g_tls_verify = true;
    return http_request("GET", url, 0, 0, 0, r, maxbytes, progress, ctx);
}

int http_get_insecure(const char *url, struct http_resp *r, long maxbytes,
                      void (*progress)(long, long, void *), void *ctx) {
    g_tls_verify = false;
    int rc = http_request("GET", url, 0, 0, 0, r, maxbytes, progress, ctx);
    g_tls_verify = true;
    return rc;
}

void http_free(struct http_resp *r) {
    free(r->body);
    r->body = 0;
}
