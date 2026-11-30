/* LumanovOS - temel C kutuphanesi (libc yok, her seyi biz yaziyoruz) */
#include "lib.h"

void *memset(void *dst, int c, size_t n) {
    void *ret = dst;
    uint64_t pat = (uint8_t)c * 0x0101010101010101ULL;
    size_t q = n >> 3, rem = n & 7;
    __asm__ volatile("rep stosq" : "+D"(dst), "+c"(q) : "a"(pat) : "memory");
    if (rem) __asm__ volatile("rep stosb" : "+D"(dst), "+c"(rem) : "a"(c) : "memory");
    return ret;
}

void *memcpy(void *dst, const void *src, size_t n) {
    void *ret = dst;
    size_t q = n >> 3, rem = n & 7;
    __asm__ volatile("rep movsq" : "+D"(dst), "+S"(src), "+c"(q) :: "memory");
    if (rem) __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(rem) :: "memory");
    return ret;
}

void *memmove(void *dst, const void *src, size_t n) {
    if (dst <= src || (const char *)dst >= (const char *)src + n)
        return memcpy(dst, src, n);
    /* cakisan bolge: sondan basa kopyala */
    char *d = (char *)dst + n - 1;
    const char *s = (const char *)src + n - 1;
    __asm__ volatile("std; rep movsb; cld" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}

/* ---------------- printf benzeri bicimlendirici ---------------- */

static void put_num(putc_fn out, void *ctx, uint64_t v, unsigned base, bool upper,
                    int width, char pad, bool neg) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char buf[32];
    int i = 0;
    if (v == 0) buf[i++] = '0';
    while (v) { buf[i++] = digits[v % base]; v /= base; }
    if (neg) {
        if (pad == '0') { out('-', ctx); width--; }
        else buf[i++] = '-';
    }
    while (width-- > i) out(pad, ctx);
    while (i) out(buf[--i], ctx);
}

/* Destek: %c %s %d %i %u %x %X %p %% ; genislik (%08x), uzunluk (l, ll, z) */
void kvformat(putc_fn out, void *ctx, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { out(*fmt, ctx); continue; }
        fmt++;
        char pad = ' ';
        int width = 0, lng = 0;
        if (*fmt == '0') { pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l') { lng++; fmt++; }
        if (*fmt == 'z') { lng = 2; fmt++; }

        switch (*fmt) {
        case 'c': out((char)va_arg(ap, int), ctx); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = (int)strlen(s);
            while (width-- > len) out(' ', ctx);
            while (*s) out(*s++, ctx);
            break;
        }
        case 'd': case 'i': {
            int64_t v = lng ? va_arg(ap, int64_t) : va_arg(ap, int);
            put_num(out, ctx, v < 0 ? -(uint64_t)v : (uint64_t)v, 10, false, width, pad, v < 0);
            break;
        }
        case 'u': {
            uint64_t v = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            put_num(out, ctx, v, 10, false, width, pad, false);
            break;
        }
        case 'x': case 'X': {
            uint64_t v = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            put_num(out, ctx, v, 16, *fmt == 'X', width, pad, false);
            break;
        }
        case 'p':
            out('0', ctx); out('x', ctx);
            put_num(out, ctx, (uint64_t)va_arg(ap, void *), 16, false, 16, '0', false);
            break;
        case '%': out('%', ctx); break;
        case '\0': return;
        default: out('%', ctx); out(*fmt, ctx); break;
        }
    }
}

struct sbuf { char *buf; size_t size, pos; };

static void sbuf_putc(char c, void *ctx) {
    struct sbuf *b = ctx;
    if (b->pos + 1 < b->size) b->buf[b->pos] = c;
    b->pos++;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...) {
    struct sbuf b = { buf, size, 0 };
    va_list ap;
    va_start(ap, fmt);
    kvformat(sbuf_putc, &b, fmt, ap);
    va_end(ap);
    if (size) buf[b.pos < size ? b.pos : size - 1] = '\0';
    return (int)b.pos;
}

size_t strlcpy(char *dst, const char *src, size_t size) {
    size_t n = strlen(src);
    if (size) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(dst, src, c);
        dst[c] = '\0';
    }
    return n;
}

char *strrchr(const char *s, int c) {
    const char *last = 0;
    for (; *s; s++) if (*s == (char)c) last = s;
    if ((char)c == '\0') return (char *)s;
    return (char *)last;
}

/* "/home/a" + "../b/./c" -> "/home/b/c" */
int path_normalize(const char *cwd, const char *in, char *out, size_t size) {
    char buf[512];
    if (in[0] == '/') {
        if (strlcpy(buf, in, sizeof buf) >= sizeof buf) return -36;
    } else {
        if ((size_t)ksnprintf(buf, sizeof buf, "%s/%s", cwd, in) >= sizeof buf) return -36;
    }
    char *comps[64];
    int n = 0;
    char *p = buf;
    while (*p) {
        while (*p == '/') *p++ = '\0';
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = '\0';
        if (strcmp(start, ".") == 0) continue;
        if (strcmp(start, "..") == 0) { if (n) n--; continue; }
        if (n >= 64) return -36;
        comps[n++] = start;
    }
    size_t pos = 0;
    if (n == 0) {
        if (size < 2) return -36;
        out[0] = '/'; out[1] = '\0';
        return 0;
    }
    for (int i = 0; i < n; i++) {
        size_t l = strlen(comps[i]);
        if (pos + 1 + l + 1 > size) return -36;
        out[pos++] = '/';
        memcpy(out + pos, comps[i], l);
        pos += l;
    }
    out[pos] = '\0';
    return 0;
}
