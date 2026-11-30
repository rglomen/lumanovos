/* Kernel heap: PMM'den ardisik bir bolge alir, ustunde first-fit
 * kmalloc/kfree calistirir. Bloklar bolunur (split) ve bosaltilinca
 * komsu bos bloklarla birlestirilir (coalesce). */
#include "mm.h"
#include "lib.h"
#include "smp.h"

#define HEAP_MAGIC 0x4C4D4F53u
#define MIN_SPLIT  16

typedef struct block {
    size_t        size;     /* veri kismi (baslik haric) */
    struct block *next;
    uint32_t      free;
    uint32_t      magic;
    uint64_t      _pad;     /* basligi 32 byte yap -> 16 byte hizalama */
} block_t;

static spinlock_t heap_lock;
static block_t *heap_head;
static size_t   heap_total;

void heap_init(size_t pages) {
    void *mem = pmm_alloc_pages(pages);
    if (!mem) panic("heap icin %u sayfa ayrilamadi", (unsigned)pages);
    heap_total = pages * PAGE_SIZE;
    heap_head = mem;
    heap_head->size  = heap_total - sizeof(block_t);
    heap_head->next  = 0;
    heap_head->free  = 1;
    heap_head->magic = HEAP_MAGIC;
}

void *kmalloc(size_t size) {
    if (size == 0) return 0;
    size = ALIGN_UP(size, 16);
    uint64_t f = spin_lock_irqsave(&heap_lock);
    for (block_t *b = heap_head; b; b = b->next) {
        if (!b->free || b->size < size) continue;
        if (b->size >= size + sizeof(block_t) + MIN_SPLIT) {
            block_t *nb = (block_t *)((char *)(b + 1) + size);
            nb->size  = b->size - size - sizeof(block_t);
            nb->next  = b->next;
            nb->free  = 1;
            nb->magic = HEAP_MAGIC;
            b->size = size;
            b->next = nb;
        }
        b->free = 0;
        spin_unlock_irqrestore(&heap_lock, f);
        return b + 1;
    }
    spin_unlock_irqrestore(&heap_lock, f);
    return 0;
}

void *kcalloc(size_t n, size_t size) {
    void *p = kmalloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void kfree(void *ptr) {
    if (!ptr) return;
    uint64_t f = spin_lock_irqsave(&heap_lock);
    block_t *b = (block_t *)ptr - 1;
    if (b->magic != HEAP_MAGIC || b->free) {
        spin_unlock_irqrestore(&heap_lock, f);
        kprintf("[heap] UYARI: gecersiz/cift kfree %p\n", ptr);
        return;
    }
    b->free = 1;
    for (block_t *c = heap_head; c && c->next;) {
        if (c->free && c->next->free) {
            c->size += sizeof(block_t) + c->next->size;
            c->next  = c->next->next;
        } else {
            c = c->next;
        }
    }
    spin_unlock_irqrestore(&heap_lock, f);
}

void heap_stats(size_t *total, size_t *used, size_t *blocks) {
    uint64_t f = spin_lock_irqsave(&heap_lock);
    size_t u = 0, n = 0;
    for (block_t *b = heap_head; b; b = b->next) {
        n++;
        if (!b->free) u += b->size + sizeof(block_t);
    }
    spin_unlock_irqrestore(&heap_lock, f);
    if (total)  *total = heap_total;
    if (used)   *used = u;
    if (blocks) *blocks = n;
}
