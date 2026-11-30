#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>

#define ALIGN_UP(x, a)   (((x) + ((a) - 1)) & ~((uint64_t)(a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((uint64_t)(a) - 1))
#define ARRAY_SIZE(a)    (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b)        ((a) < (b) ? (a) : (b))
#define MAX(a, b)        ((a) > (b) ? (a) : (b))

void  *memset(void *dst, int c, size_t n);
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
size_t strlcpy(char *dst, const char *src, size_t size);
char  *strrchr(const char *s, int c);

/* cwd + girdi -> mutlak, ".", ".." ve "//" temizlenmis yol */
int path_normalize(const char *cwd, const char *in, char *out, size_t size);

typedef void (*putc_fn)(char c, void *ctx);
void kvformat(putc_fn out, void *ctx, const char *fmt, va_list ap);
int  ksnprintf(char *buf, size_t size, const char *fmt, ...);

/* console.c */
void kprintf(const char *fmt, ...);
void kvprintf(const char *fmt, va_list ap);
void kputc(char c);
void kputs(const char *s);
void console_write(const char *s, size_t len);   /* basit ANSI destekli */

__attribute__((noreturn)) void panic(const char *fmt, ...);
