#include "lum.h"

typedef void (*putc_fn)(char c, void *ctx);

static void put_num(putc_fn out, void *ctx, uint64_t v, unsigned base, bool upper,
                    int width, char pad, bool neg, bool left) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char buf[32];
    int i = 0;
    if (v == 0) buf[i++] = '0';
    while (v) { buf[i++] = digits[v % base]; v /= base; }
    if (neg) {
        if (pad == '0') { out('-', ctx); width--; }
        else buf[i++] = '-';
    }
    int len = i;
    if (!left) while (width-- > len) out(pad, ctx);
    while (i) out(buf[--i], ctx);
    if (left) while (width-- > len) out(' ', ctx);
}

/* %c %s %d %i %u %x %X %o %p %% ; %-10s, %08x, %*d, %.*s, %.20s, l/ll/z/h */
static void vformat(putc_fn out, void *ctx, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { out(*fmt, ctx); continue; }
        fmt++;
        bool left = false;
        char pad = ' ';
        int width = 0, lng = 0, prec = -1;
        for (;; fmt++) {                            /* bayraklar */
            if (*fmt == '-') left = true;
            else if (*fmt == '0') pad = '0';
            else if (*fmt != '+' && *fmt != ' ' && *fmt != '#') break;
        }
        if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = true; width = -width; } fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {                          /* duyarlik: %.*s, %.20s */
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        while (*fmt == 'l') { lng++; fmt++; }
        while (*fmt == 'h') fmt++;
        if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') { lng = 2; fmt++; }
        switch (*fmt) {
        case 'c': out((char)va_arg(ap, int), ctx); break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = 0;
            while (s[len] && (prec < 0 || len < prec)) len++;
            if (!left) while (width-- > len) out(' ', ctx);
            for (int i = 0; i < len; i++) out(s[i], ctx);
            if (left) while (width-- > len) out(' ', ctx);
            break;
        }
        case 'd': case 'i': {
            int64_t v = lng ? va_arg(ap, int64_t) : va_arg(ap, int);
            put_num(out, ctx, v < 0 ? -(uint64_t)v : (uint64_t)v, 10, false, width, pad, v < 0, left);
            break;
        }
        case 'u': {
            uint64_t v = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            put_num(out, ctx, v, 10, false, width, pad, false, left);
            break;
        }
        case 'x': case 'X': {
            uint64_t v = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            put_num(out, ctx, v, 16, *fmt == 'X', width, pad, false, left);
            break;
        }
        case 'o': {                                 /* sekizlik (izinler: 755) */
            uint64_t v = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            put_num(out, ctx, v, 8, false, width, pad, false, left);
            break;
        }
        case 'p':
            out('0', ctx); out('x', ctx);
            put_num(out, ctx, (uint64_t)va_arg(ap, void *), 16, false, 0, ' ', false, false);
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

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    struct sbuf b = { buf, size, 0 };
    vformat(sbuf_putc, &b, fmt, ap);
    if (size) buf[b.pos < size ? b.pos : size - 1] = '\0';
    return (int)b.pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

/* fd'ye tamponlu yazma: her printf tek bir write cagrisi */
struct fdbuf { int fd; char buf[256]; size_t pos; int total; };

static void fd_flush(struct fdbuf *b) {
    if (b->pos) write(b->fd, b->buf, b->pos);
    b->pos = 0;
}

static void fd_putc(char c, void *ctx) {
    struct fdbuf *b = ctx;
    b->buf[b->pos++] = c;
    b->total++;
    if (b->pos == sizeof b->buf) fd_flush(b);
}

static int vdprintf(int fd, const char *fmt, va_list ap) {
    struct fdbuf b;
    b.fd = fd;
    b.pos = 0;
    b.total = 0;
    vformat(fd_putc, &b, fmt, ap);
    fd_flush(&b);
    return b.total;
}

int vprintf(const char *fmt, va_list ap) { return vdprintf(1, fmt, ap); }

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vdprintf(1, fmt, ap);
    va_end(ap);
    return n;
}

int dprintf(int fd, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vdprintf(fd, fmt, ap);
    va_end(ap);
    return n;
}

int putchar(int c) { char ch = (char)c; write(1, &ch, 1); return c; }

int puts(const char *s) {
    write(1, s, strlen(s));
    write(1, "\n", 1);
    return 0;
}

int getchar(void) {
    char c;
    return read(0, &c, 1) == 1 ? (unsigned char)c : -1;
}

int readline(char *buf, int max) {
    int len = 0;
    for (;;) {
        int c = getchar();
        if (c < 0) return -1;
        if (c == '\n' || c == '\r') { putchar('\n'); buf[len] = '\0'; return len; }
        if (c == '\b' || c == 127) {
            if (!len) continue;
            do len--; while (len && ((unsigned char)buf[len] & 0xC0) == 0x80);  /* UTF-8 karakterin tamami */
            putchar('\b');
            continue;
        }
        if (((c >= 32 && c < 127) || c >= 0x80) && len < max - 1) {
            buf[len++] = (char)c;
            char ch = (char)c;
            write(1, &ch, 1);
        }
    }
}
