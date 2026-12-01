#include "lum.h"

void *memset(void *d, int c, size_t n) {
    void *r = d;
    uint64_t pat = (uint8_t)c * 0x0101010101010101ULL;
    size_t q = n >> 3, rem = n & 7;
    __asm__ volatile("rep stosq" : "+D"(d), "+c"(q) : "a"(pat) : "memory");
    if (rem) __asm__ volatile("rep stosb" : "+D"(d), "+c"(rem) : "a"(c) : "memory");
    return r;
}

void *memcpy(void *d, const void *s, size_t n) {
    void *r = d;
    size_t q = n >> 3, rem = n & 7;
    __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(q) :: "memory");
    if (rem) __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(rem) :: "memory");
    return r;
}

void *memmove(void *d, const void *s, size_t n) {
    if (d <= s || (const char *)d >= (const char *)s + n) return memcpy(d, s, n);
    char *dp = (char *)d + n - 1;
    const char *sp = (const char *)s + n - 1;
    __asm__ volatile("std; rep movsb; cld" : "+D"(dp), "+S"(sp), "+c"(n) :: "memory");
    return d;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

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

char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }

char *strchr(const char *s, int c) {
    for (; *s; s++) if (*s == (char)c) return (char *)s;
    return (char)c ? 0 : (char *)s;
}

char *strrchr(const char *s, int c) {
    const char *last = 0;
    for (; *s; s++) if (*s == (char)c) last = s;
    return (char)c ? (char *)last : (char *)s;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

int atoi(const char *s) {
    int neg = 0, v = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

long strtol(const char *s, char **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
    if (base == 0) base = 10;
    long v = 0;
    for (;; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 10 : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : 99;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}

long atol(const char *s) { return strtol(s, 0, 10); }

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return 0;
}

char *strstr(const char *h, const char *n) {
    size_t nl = strlen(n);
    if (!nl) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, nl)) return (char *)h;
    return 0;
}

const char *strerror(int e) {
    if (e < 0) e = -e;
    switch (e) {
    case E_PERM:        return "izin yok";
    case E_NOENT:       return "boyle bir dosya ya da dizin yok";
    case E_SRCH:        return "boyle bir surec yok";
    case E_INTR:        return "kesildi";
    case E_IO:          return "G/C hatasi";
    case E_NOEXEC:      return "calistirilabilir degil";
    case E_BADF:        return "gecersiz dosya tanimlayici";
    case E_CHILD:       return "cocuk surec yok";
    case E_AGAIN:       return "kaynak gecici olarak yok";
    case E_NOMEM:       return "bellek yetersiz";
    case E_FAULT:       return "gecersiz adres";
    case E_EXIST:       return "zaten var";
    case E_NOTDIR:      return "dizin degil";
    case E_ISDIR:       return "bir dizin";
    case E_INVAL:       return "gecersiz arguman";
    case E_NFILE:       return "cok fazla acik dosya";
    case E_NOSPC:       return "diskte yer yok";
    case E_NAMETOOLONG: return "isim cok uzun";
    case E_NOSYS:       return "sistem cagrisi yok";
    case E_NOTEMPTY:    return "dizin bos degil";
    case 13:            return "erisim izni yok";
    case 18:            return "farkli diskler arasinda tasinamaz";
    case 30:            return "salt okunur dosya sistemi";
    case 40:            return "cok fazla sembolik baglanti";
    case 95:            return "desteklenmiyor";
    default:            return "bilinmeyen hata";
    }
}

/* unix zamani -> takvim (Hinnant) */
void time_to_tm(uint64_t t, struct tm_lite *tm) {
    int64_t days = (int64_t)(t / 86400);
    uint64_t rem = t % 86400;
    tm->hour = (int)(rem / 3600);
    tm->min = (int)(rem / 60 % 60);
    tm->sec = (int)(rem % 60);
    tm->wday = (int)((days + 4) % 7);          /* 1970-01-01 persembe */
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t doe = days - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    tm->day = (int)(doy - (153 * mp + 2) / 5 + 1);
    tm->mon = (int)(mp < 10 ? mp + 3 : mp - 9);
    tm->year = (int)(y + (tm->mon <= 2));
}

void format_size(uint64_t b, char *out, size_t size) {
    if (b < 1024) snprintf(out, size, "%lu B", b);
    else if (b < 1024 * 1024) snprintf(out, size, "%lu.%lu KB", b / 1024, (b % 1024) * 10 / 1024);
    else snprintf(out, size, "%lu.%lu MB", b >> 20, (b & 0xFFFFF) * 10 >> 20);
}

long tz_offset(void) {
    struct lum_sysinfo si;
    if (sysinfo(&si) < 0) return 3 * 3600;
    return si.tz_offset;
}

void ip_to_str(uint32_t ip, char *out) {
    snprintf(out, 16, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}
