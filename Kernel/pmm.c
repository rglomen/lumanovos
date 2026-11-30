/* Fiziksel Bellek Yoneticisi (PMM)
 * RAM'i 4 KB'lik sayfalara boler, her sayfa icin 1 bit tutar (1 = dolu).
 * Bootloader'in verdigi E820 haritasindan hangi bolgelerin kullanilabilir
 * oldugunu ogreniriz. Simdilik bootloader ilk 4 GB'i birebir esledigi icin
 * 4 GB ustu RAM'i kullanmiyoruz (sanal bellek adiminda acilacak). */
#include "mm.h"
#include "lib.h"
#include "smp.h"

#define MAX_PHYS 0x100000000ULL     /* 4 GB */

extern char __kernel_start[];
extern char __kernel_end[];

static spinlock_t pmm_lock;
static uint64_t *bitmap;
static uint64_t bitmap_words;
static uint64_t total_pages;
static uint64_t used_pages;
static uint64_t usable_bytes;
static uint64_t hint;

static inline bool test_bit(uint64_t p) { return bitmap[p >> 6] & (1ULL << (p & 63)); }
static inline void set_bit(uint64_t p)  { bitmap[p >> 6] |= (1ULL << (p & 63)); }
static inline void clr_bit(uint64_t p)  { bitmap[p >> 6] &= ~(1ULL << (p & 63)); }

/* used=true: kismen ortulen sayfalar da dolu sayilir
 * used=false: sadece tamamen icerdeki sayfalar bosaltilir */
static void mark_range(uint64_t base, uint64_t len, bool used) {
    uint64_t start = used ? base / PAGE_SIZE : (base + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t end   = used ? (base + len + PAGE_SIZE - 1) / PAGE_SIZE : (base + len) / PAGE_SIZE;
    if (end > total_pages) end = total_pages;
    for (uint64_t p = start; p < end; p++) {
        if (used && !test_bit(p))      { set_bit(p); used_pages++; }
        else if (!used && test_bit(p)) { clr_bit(p); used_pages--; }
    }
}

void pmm_init(struct boot_info *bi) {
    uint64_t max_addr = 0;
    for (uint32_t i = 0; i < bi->mmap_count; i++) {
        struct e820_entry *e = &bi->mmap[i];
        if (e->type != E820_USABLE || e->length == 0) continue;
        uint64_t end = e->base + e->length;
        if (end > max_addr) max_addr = end;
        usable_bytes += e->length;
    }
    if (max_addr > MAX_PHYS) max_addr = MAX_PHYS;

    total_pages  = max_addr / PAGE_SIZE;
    bitmap_words = (total_pages + 63) / 64;
    bitmap       = (uint64_t *)ALIGN_UP((uint64_t)__kernel_end, PAGE_SIZE);

    /* Hepsini dolu say, sonra kullanilabilir olanlari bosalt */
    memset(bitmap, 0xFF, bitmap_words * 8);
    used_pages = total_pages;

    for (uint32_t i = 0; i < bi->mmap_count; i++) {
        struct e820_entry *e = &bi->mmap[i];
        if (e->type == E820_USABLE) mark_range(e->base, e->length, false);
    }
    /* Cakisan ayrilmis bolgeler her zaman kazanir */
    for (uint32_t i = 0; i < bi->mmap_count; i++) {
        struct e820_entry *e = &bi->mmap[i];
        if (e->type != E820_USABLE) mark_range(e->base, e->length, true);
    }

    /* Ilk 1 MB: BIOS, VGA, boot_info, sayfa tablolari */
    mark_range(0, 0x100000, true);
    /* Kernel + bitmap'in kendisi */
    uint64_t kstart = (uint64_t)__kernel_start;
    uint64_t kend   = (uint64_t)bitmap + bitmap_words * 8;
    mark_range(kstart, kend - kstart, true);
    /* stage2'nin RAM'e kopyaladigi sistem bolumu (canli mod) */
    if (bi->ramdisk_addr) mark_range(bi->ramdisk_addr, bi->ramdisk_size, true);
}

void *pmm_alloc_page(void) {
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    for (uint64_t i = 0; i < bitmap_words; i++) {
        uint64_t w = (hint + i) % bitmap_words;
        if (bitmap[w] == ~0ULL) continue;
        uint64_t p = w * 64 + (uint64_t)__builtin_ctzll(~bitmap[w]);
        if (p >= total_pages) continue;
        set_bit(p);
        used_pages++;
        hint = w;
        spin_unlock_irqrestore(&pmm_lock, f);
        return (void *)(p * PAGE_SIZE);
    }
    spin_unlock_irqrestore(&pmm_lock, f);
    return 0;
}

void *pmm_alloc_pages(size_t count) {
    if (count == 0) return 0;
    if (count == 1) return pmm_alloc_page();
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    uint64_t run = 0;
    for (uint64_t p = 0; p < total_pages; p++) {
        if (test_bit(p)) { run = 0; continue; }
        if (++run == count) {
            uint64_t first = p + 1 - count;
            for (uint64_t q = first; q <= p; q++) set_bit(q);
            used_pages += count;
            spin_unlock_irqrestore(&pmm_lock, f);
            return (void *)(first * PAGE_SIZE);
        }
    }
    spin_unlock_irqrestore(&pmm_lock, f);
    return 0;
}

void pmm_free_page(void *addr) {
    uint64_t p = (uint64_t)addr / PAGE_SIZE;
    uint64_t f = spin_lock_irqsave(&pmm_lock);
    if (p >= total_pages || !test_bit(p)) {
        spin_unlock_irqrestore(&pmm_lock, f);
        kprintf("[pmm] UYARI: gecersiz free %p\n", addr);
        return;
    }
    clr_bit(p);
    used_pages--;
    if (p / 64 < hint) hint = p / 64;
    spin_unlock_irqrestore(&pmm_lock, f);
}

void pmm_free_pages(void *addr, size_t count) {
    for (size_t i = 0; i < count; i++)
        pmm_free_page((char *)addr + i * PAGE_SIZE);
}

uint64_t pmm_total_pages(void)  { return total_pages; }
uint64_t pmm_used_pages(void)   { return used_pages; }
uint64_t pmm_usable_bytes(void) { return usable_bytes; }
