#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot.h"

#define PAGE_SIZE 4096ULL

/* ---- Fiziksel bellek yoneticisi (bitmap, 4 KB sayfa) ---- */
void     pmm_init(struct boot_info *bi);
void    *pmm_alloc_page(void);
void    *pmm_alloc_pages(size_t count);          /* fiziksel olarak ardisik */
void     pmm_free_page(void *addr);
void     pmm_free_pages(void *addr, size_t count);
uint64_t pmm_total_pages(void);
uint64_t pmm_used_pages(void);
uint64_t pmm_usable_bytes(void);

/* ---- Sanal bellek ----
 * PML4[0]     : kernel - fiziksel RAM'in ilk 4 GB'i birebir (sadece ring 0)
 * PML4[1..255]: her surecin kendi kullanici alani                        */
#define USER_BASE        0x0000008000000000ULL   /* programlar buraya linklenir */
#define USER_HEAP_MAX    0x0000700000000000ULL
#define USER_STACK_TOP   0x00007FFFFFFFF000ULL
#define USER_STACK_PAGES 16                      /* baslangic: 64 KB */
#define USER_STACK_MAX   1024                    /* otomatik buyume siniri: 4 MB */
#define USER_END         0x0000800000000000ULL

#define PTE_P  0x001ULL
#define PTE_W  0x002ULL
#define PTE_U  0x004ULL
#define PTE_PCD 0x010ULL
#define PTE_PS 0x080ULL
#define PTE_NOFREE 0x200ULL     /* surec olunce serbest birakma (pencere tamponu) */
#define PTE_PCACHE 0x800ULL     /* paylasilan dosya sayfa onbellegi (yazilinca kopyala) */
#define PTE_LAZY   0x400ULL     /* talep uzerine sifirli sayfa ayir (#PF'de) */
#define PTE_NX (1ULL << 63)
#define PTE_FILE (1ULL << 52)   /* (P=0, LAZY) dosya eslemesi: #PF'de sayfa onbellekten doldurulur */

void     vmm_init(void);
uint64_t vmm_kernel_cr3(void);
uint64_t vmm_create_space(void);
uint64_t vmm_clone_space(uint64_t src_cr3);
void     vmm_free_space(uint64_t cr3);
int      vmm_map(uint64_t cr3, uint64_t virt, uint64_t phys, uint64_t flags);
void     vmm_unmap(uint64_t cr3, uint64_t virt);
void     vmm_unmap_free(uint64_t cr3, uint64_t virt);
int      vmm_protect(uint64_t cr3, uint64_t virt, uint64_t flags);
int      vmm_protect_none(uint64_t cr3, uint64_t virt);
int      vmm_map_lazy(uint64_t cr3, uint64_t virt, uint64_t flags);
void     vmm_decommit_lazy(uint64_t cr3, uint64_t virt);
bool     vmm_is_mapped(uint64_t cr3, uint64_t virt);
int      vmm_handle_lazy_fault(uint64_t cr3, uint64_t virt);
int      vmm_alloc_page(uint64_t cr3, uint64_t virt);     /* sifirli kullanici sayfasi */
int      vmm_alloc_page_flags(uint64_t cr3, uint64_t virt, uint64_t flags);
uint64_t vmm_translate(uint64_t cr3, uint64_t virt);
int      vmm_copy_to(uint64_t cr3, uint64_t virt, const void *src, uint64_t len);
uint64_t vmm_count_user_pages(uint64_t cr3);
void     vmm_set_pwt(uint64_t phys, uint64_t size);           /* kernel eslemesinde onbellek turu (PAT) */
void     vmm_set_uc(uint64_t phys, uint64_t size);            /* MMIO (LAPIC/IOAPIC) icin onbellek kapali */

/* ---- ELF yukleyici ---- */
struct elf_load_info {
    uint64_t entry;
    uint64_t prog_entry;
    uint64_t phdr_vaddr;
    uint16_t phent;
    uint16_t phnum;
    uint64_t interp_base;
    uint64_t brk;
    bool     is_linux;
};
int elf_load_ino(uint64_t cr3, uint32_t ino, uint64_t size, uint64_t *entry, uint64_t *brk);
int elf_load_ino_ex(uint64_t cr3, uint32_t ino, uint64_t size, struct elf_load_info *out);

/* ---- Kernel heap (kmalloc/kfree) ---- */
void  heap_init(size_t pages);
void *kmalloc(size_t size);
void *kcalloc(size_t n, size_t size);
void  kfree(void *ptr);
void  heap_stats(size_t *total, size_t *used, size_t *blocks);
