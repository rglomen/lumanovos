/* Kullanici malloc: sbrk ile buyuyen, first-fit, birlestirmeli serbest liste */
#include "lum.h"

#define MAGIC 0x4D414C4Cu
#define GROW  (64 * 1024)

typedef struct block {
    size_t size;
    struct block *next;
    uint32_t free, magic;
    uint64_t pad;
} block_t;

static block_t *head, *tail;

static block_t *grow(size_t need) {
    size_t sz = need + sizeof(block_t);
    if (sz < GROW) sz = GROW;
    sz = (sz + 4095) & ~(size_t)4095;
    void *p = sbrk((long)sz);
    if ((long)p < 0) return 0;
    block_t *b = p;
    b->size = sz - sizeof(block_t);
    b->next = 0;
    b->free = 1;
    b->magic = MAGIC;
    /* son blok bos ve bitisikse birlestir */
    if (tail && tail->free && (char *)(tail + 1) + tail->size == (char *)b) {
        tail->size += sizeof(block_t) + b->size;
        return tail;
    }
    if (tail) tail->next = b; else head = b;
    tail = b;
    return b;
}

void *malloc(size_t n) {
    if (!n) return 0;
    n = (n + 15) & ~(size_t)15;
    block_t *b;
    for (b = head; b; b = b->next) if (b->free && b->size >= n) break;
    if (!b && !(b = grow(n))) return 0;
    if (b->size >= n + sizeof(block_t) + 16) {
        block_t *nb = (block_t *)((char *)(b + 1) + n);
        nb->size = b->size - n - sizeof(block_t);
        nb->next = b->next;
        nb->free = 1;
        nb->magic = MAGIC;
        b->next = nb;
        b->size = n;
        if (tail == b) tail = nb;
    }
    b->free = 0;
    return b + 1;
}

void free(void *p) {
    if (!p) return;
    block_t *b = (block_t *)p - 1;
    if (b->magic != MAGIC || b->free) return;
    b->free = 1;
    for (block_t *c = head; c && c->next;) {
        if (c->free && c->next->free && (char *)(c + 1) + c->size == (char *)c->next) {
            if (tail == c->next) tail = c;
            c->size += sizeof(block_t) + c->next->size;
            c->next = c->next->next;
        } else {
            c = c->next;
        }
    }
}

void *calloc(size_t n, size_t size) {
    void *p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    block_t *b = (block_t *)p - 1;
    if (b->size >= n) return p;
    void *q = malloc(n);
    if (q) { memcpy(q, p, b->size); free(p); }
    return q;
}
