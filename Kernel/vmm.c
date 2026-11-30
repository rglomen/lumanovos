/* Sanal Bellek Yoneticisi (VMM) - 4 seviyeli x86_64 sayfa tablolari.
 * Kernel kendi tablolarini kurar (bootloader'inkiler birakilir):
 *   - ilk 4 GB fiziksel bellek birebir eslenir, sadece ring 0 erisebilir
 *   - 0. sayfa eslenmez: NULL isaretci erisimi #PF ile yakalanir
 * Her kullanici sureci kendi PML4'une sahiptir; PML4[0] (kernel) paylasilir. */
#include "mm.h"
#include "arch.h"
#include "lib.h"

#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static uint64_t *kernel_pml4;

static inline void write_cr3(uint64_t v) { __asm__ volatile("mov %0, %%cr3" :: "r"(v) : "memory"); }
static inline uint64_t read_cr3_raw(void) { uint64_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }

static uint64_t *alloc_table(void) {
    uint64_t *t = pmm_alloc_page();
    if (t) memset(t, 0, PAGE_SIZE);
    return t;
}

void vmm_init(void) {
    kernel_pml4 = alloc_table();
    uint64_t *pdpt = alloc_table();
    if (!kernel_pml4 || !pdpt) panic("vmm: sayfa tablosu ayrilamadi");
    kernel_pml4[0] = (uint64_t)pdpt | PTE_P | PTE_W;

    for (uint64_t g = 0; g < 4; g++) {
        uint64_t *pd = alloc_table();
        if (!pd) panic("vmm: PD ayrilamadi");
        pdpt[g] = (uint64_t)pd | PTE_P | PTE_W;
        for (uint64_t i = 0; i < 512; i++) {
            uint64_t addr = (g << 30) | (i << 21);
            if (addr == 0) {
                /* ilk 2 MB'i 4 KB sayfalara bol, 0. sayfayi bos birak */
                uint64_t *pt = alloc_table();
                if (!pt) panic("vmm: PT ayrilamadi");
                for (uint64_t j = 1; j < 512; j++) pt[j] = (j * PAGE_SIZE) | PTE_P | PTE_W;
                pd[i] = (uint64_t)pt | PTE_P | PTE_W;
            } else {
                pd[i] = addr | PTE_P | PTE_W | PTE_PS;   /* 2 MB sayfa */
            }
        }
    }
    write_cr3((uint64_t)kernel_pml4);
}

uint64_t vmm_kernel_cr3(void) { return (uint64_t)kernel_pml4; }

/* 2 MB'lik birebir sayfalara PWT biti koy (PAT girdisi 1'i secer; fb.c onu WC yapar) */
void vmm_set_pwt(uint64_t phys, uint64_t size) {
    uint64_t *pdpt = (uint64_t *)(kernel_pml4[0] & ADDR_MASK);
    for (uint64_t a = ALIGN_DOWN(phys, 0x200000); a < phys + size && a < 0x100000000ULL; a += 0x200000) {
        uint64_t *pd = (uint64_t *)(pdpt[a >> 30] & ADDR_MASK);
        uint64_t *e = &pd[(a >> 21) & 511];
        if (*e & PTE_PS) *e |= 0x08;
    }
    write_cr3(read_cr3_raw());
}

void vmm_set_uc(uint64_t phys, uint64_t size) {
    uint64_t *pdpt = (uint64_t *)(kernel_pml4[0] & ADDR_MASK);
    for (uint64_t a = ALIGN_DOWN(phys, 0x200000); a < phys + size && a < 0x100000000ULL; a += 0x200000) {
        uint64_t *pd = (uint64_t *)(pdpt[a >> 30] & ADDR_MASK);
        uint64_t *e = &pd[(a >> 21) & 511];
        if (*e & PTE_PS) *e |= PTE_PCD;
    }
    write_cr3(read_cr3_raw());
}

uint64_t vmm_create_space(void) {
    uint64_t *pml4 = alloc_table();
    if (!pml4) return 0;
    pml4[0] = kernel_pml4[0];
    return (uint64_t)pml4;
}

uint64_t vmm_clone_space(uint64_t src_cr3) {
    uint64_t dst_cr3 = vmm_create_space();
    if (!dst_cr3) return 0;
    uint64_t *spml4 = (uint64_t *)src_cr3;
    for (uint64_t i = 1; i < 512; i++) {
        if (!(spml4[i] & PTE_P)) continue;
        uint64_t *spdpt = (uint64_t *)(spml4[i] & ADDR_MASK);
        for (uint64_t j = 0; j < 512; j++) {
            if (!(spdpt[j] & PTE_P)) continue;
            uint64_t *spd = (uint64_t *)(spdpt[j] & ADDR_MASK);
            for (uint64_t k = 0; k < 512; k++) {
                if (!(spd[k] & PTE_P) || (spd[k] & PTE_PS)) continue;
                uint64_t *spt = (uint64_t *)(spd[k] & ADDR_MASK);
                for (uint64_t l = 0; l < 512; l++) {
                    uint64_t pte = spt[l];
                    uint64_t va = (i << 39) | (j << 30) | (k << 21) | (l << 12);
                    if (i >= 256) va |= 0xFFFF000000000000ULL;
                    if (!(pte & PTE_P)) {
                        if (pte & PTE_LAZY) vmm_map_lazy(dst_cr3, va, pte & (PTE_W | PTE_U | PTE_NX | PTE_FILE));
                        continue;
                    }
                    uint64_t fl = pte & (PTE_W | PTE_U | PTE_NOFREE | PTE_PCACHE | PTE_NX);
                    if (pte & PTE_NOFREE) {
                        if (vmm_map(dst_cr3, va, pte & ADDR_MASK, fl) < 0) {
                            vmm_free_space(dst_cr3);
                            return 0;
                        }
                    } else {
                        void *np = pmm_alloc_page();
                        if (!np) { vmm_free_space(dst_cr3); return 0; }
                        memcpy(np, (const void *)(pte & ADDR_MASK), PAGE_SIZE);
                        if (vmm_map(dst_cr3, va, (uint64_t)np, fl) < 0) {
                            pmm_free_page(np);
                            vmm_free_space(dst_cr3);
                            return 0;
                        }
                    }
                }
            }
        }
    }
    return dst_cr3;
}

static uint64_t *next_level(uint64_t *table, uint64_t idx, bool create) {
    if (table[idx] & PTE_P) return (uint64_t *)(table[idx] & ADDR_MASK);
    if (!create) return 0;
    uint64_t *t = alloc_table();
    if (!t) return 0;
    table[idx] = (uint64_t)t | PTE_P | PTE_W | PTE_U;
    return t;
}

int vmm_map(uint64_t cr3, uint64_t virt, uint64_t phys, uint64_t flags) {
    if ((virt >> 39 & 511) == 0) return -1;          /* kernel bolgesine dokunma */
    if (!cpu_has_nx()) flags &= ~PTE_NX;
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, true);
    if (!pdpt) return -1;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, true);
    if (!pd) return -1;
    uint64_t *pt = next_level(pd, (virt >> 21) & 511, true);
    if (!pt) return -1;
    pt[(virt >> 12) & 511] = (phys & ADDR_MASK) | flags | PTE_P;
    return 0;
}

uint64_t vmm_translate(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return 0;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd) return 0;
    uint64_t pde = pd[(virt >> 21) & 511];
    if (!(pde & PTE_P)) return 0;
    if (pde & PTE_PS) return (pde & ~0x1FFFFFULL & ADDR_MASK) + (virt & 0x1FFFFF);
    uint64_t pte = ((uint64_t *)(pde & ADDR_MASK))[(virt >> 12) & 511];
    if (!(pte & PTE_P)) return 0;
    return (pte & ADDR_MASK) + (virt & 0xFFF);
}

void vmm_unmap(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P) || (pd[(virt >> 21) & 511] & PTE_PS)) return;
    uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
    pt[(virt >> 12) & 511] = 0;
    __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
}

void vmm_unmap_free(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P) || (pd[(virt >> 21) & 511] & PTE_PS)) return;
    uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
    uint64_t pte = pt[(virt >> 12) & 511];
    if (pte & PTE_P) {
        pt[(virt >> 12) & 511] = 0;
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
        if (!(pte & PTE_NOFREE)) pmm_free_page((void *)(pte & ADDR_MASK));
    }
}

int vmm_protect(uint64_t cr3, uint64_t virt, uint64_t flags) {
    if (!cpu_has_nx()) flags &= ~PTE_NX;
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, true);
    if (!pdpt) return -1;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, true);
    if (!pd) return -1;
    if (pd[(virt >> 21) & 511] & PTE_PS) return -1;
    uint64_t *pt = next_level(pd, (virt >> 21) & 511, true);
    if (!pt) return -1;
    uint64_t *pte = &pt[(virt >> 12) & 511];
    if ((*pte & PTE_P) && (*pte & PTE_PCACHE) && (flags & PTE_W)) {
        /* paylasilan onbellek sayfasi yazilabilir oluyor: ozel kopya */
        void *np = pmm_alloc_page();
        if (!np) return -1;
        memcpy(np, (const void *)(*pte & ADDR_MASK), PAGE_SIZE);
        *pte = (uint64_t)np | (flags & (PTE_W | PTE_U | PTE_NX)) | PTE_P | PTE_U;
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    } else if (*pte & PTE_P) {
        uint64_t keep = *pte & (ADDR_MASK | PTE_NOFREE | PTE_PCACHE);
        *pte = keep | (flags & (PTE_W | PTE_U | PTE_NX)) | PTE_P | PTE_U;
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    } else {
        uint64_t keepf = (*pte & PTE_LAZY) ? (*pte & PTE_FILE) : 0;   /* dosya eslemesi kalir */
        *pte = (flags & (PTE_W | PTE_U | PTE_NX)) | PTE_U | PTE_LAZY | keepf;
    }
    return 0;
}

int vmm_protect_none(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return 0;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P) || (pd[(virt >> 21) & 511] & PTE_PS)) return 0;
    uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
    uint64_t *pte = &pt[(virt >> 12) & 511];
    if (*pte & PTE_P) {
        if (!(*pte & PTE_NOFREE)) pmm_free_page((void *)(*pte & ADDR_MASK));
        *pte = 0;
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    } else {
        *pte = 0;
    }
    return 0;
}

int vmm_map_lazy(uint64_t cr3, uint64_t virt, uint64_t flags) {
    if ((virt >> 39 & 511) == 0) return -1;
    if (!cpu_has_nx()) flags &= ~PTE_NX;
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, true);
    if (!pdpt) return -1;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, true);
    if (!pd || (pd[(virt >> 21) & 511] & PTE_PS)) return -1;
    uint64_t *pt = next_level(pd, (virt >> 21) & 511, true);
    if (!pt) return -1;
    uint64_t *pte = &pt[(virt >> 12) & 511];
    if (!(*pte & PTE_P))
        *pte = (flags & (PTE_W | PTE_U | PTE_NX | PTE_FILE)) | PTE_U | PTE_LAZY;
    return 0;
}

void vmm_decommit_lazy(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P) || (pd[(virt >> 21) & 511] & PTE_PS)) return;
    uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
    uint64_t *pte = &pt[(virt >> 12) & 511];
    if ((*pte & PTE_P) && !(*pte & PTE_NOFREE)) {
        uint64_t fl = *pte & (PTE_W | PTE_U | PTE_NX);
        pmm_free_page((void *)(*pte & ADDR_MASK));
        *pte = fl | PTE_U | PTE_LAZY;
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    }
}

bool vmm_is_mapped(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return false;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P)) return false;
    if (pd[(virt >> 21) & 511] & PTE_PS) return true;
    uint64_t pte = ((uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK))[(virt >> 12) & 511];
    return (pte & (PTE_P | PTE_LAZY)) != 0;
}

int vmm_handle_lazy_fault(uint64_t cr3, uint64_t virt) {
    uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
    if (!pdpt) return -1;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 511, false);
    if (!pd || !(pd[(virt >> 21) & 511] & PTE_P) || (pd[(virt >> 21) & 511] & PTE_PS)) return -1;
    uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
    uint64_t *pte = &pt[(virt >> 12) & 511];
    if ((*pte & PTE_P) || !(*pte & PTE_LAZY)) return -1;
    if (*pte & PTE_FILE) {                     /* Linux dosya eslemesi (linux_abi.c) */
        extern int lx_file_fault(uint64_t cr3, uint64_t virt, uint64_t fl);
        return lx_file_fault(cr3, ALIGN_DOWN(virt, PAGE_SIZE), *pte & (PTE_W | PTE_U | PTE_NX));
    }
    void *frame = pmm_alloc_page();
    if (!frame) return -1;
    memset(frame, 0, PAGE_SIZE);
    *pte = ((uint64_t)frame & ADDR_MASK) | (*pte & (PTE_W | PTE_U | PTE_NX)) | PTE_P | PTE_U;
    __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    return 0;
}

int vmm_alloc_page_flags(uint64_t cr3, uint64_t virt, uint64_t flags) {
    virt = ALIGN_DOWN(virt, PAGE_SIZE);
    uint64_t existing = vmm_translate(cr3, virt);
    if (existing) {
        /* ayni sayfa birden fazla segment tarafindan paylasiliyorsa izinleri genislet */
        uint64_t *pdpt = next_level((uint64_t *)cr3, (virt >> 39) & 511, false);
        uint64_t *pd = pdpt ? next_level(pdpt, (virt >> 30) & 511, false) : 0;
        if (pd && (pd[(virt >> 21) & 511] & PTE_P)) {
            uint64_t *pt = (uint64_t *)(pd[(virt >> 21) & 511] & ADDR_MASK);
            uint64_t *pte = &pt[(virt >> 12) & 511];
            if (flags & PTE_W) *pte |= PTE_W;
            if (!(flags & PTE_NX)) *pte &= ~PTE_NX;
        }
        return 0;
    }
    void *frame = pmm_alloc_page();
    if (!frame) return -1;
    memset(frame, 0, PAGE_SIZE);
    if (vmm_map(cr3, virt, (uint64_t)frame, flags) < 0) {
        pmm_free_page(frame);
        return -1;
    }
    return 0;
}

int vmm_alloc_page(uint64_t cr3, uint64_t virt) {
    return vmm_alloc_page_flags(cr3, virt, PTE_W | PTE_U | PTE_NX);
}

int vmm_copy_to(uint64_t cr3, uint64_t virt, const void *src, uint64_t len) {
    const uint8_t *s = src;
    while (len) {
        uint64_t phys = vmm_translate(cr3, virt);
        if (!phys) return -1;
        uint64_t n = MIN(len, PAGE_SIZE - (virt & 0xFFF));
        memcpy((void *)phys, s, n);
        virt += n; s += n; len -= n;
    }
    return 0;
}

/* Kullanici bolgesindeki tum sayfalari ve tablolari serbest birak */
void vmm_free_space(uint64_t cr3) {
    uint64_t *pml4 = (uint64_t *)cr3;
    for (int i = 1; i < 512; i++) {
        if (!(pml4[i] & PTE_P)) continue;
        uint64_t *pdpt = (uint64_t *)(pml4[i] & ADDR_MASK);
        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PTE_P)) continue;
            uint64_t *pd = (uint64_t *)(pdpt[j] & ADDR_MASK);
            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PTE_P)) continue;
                uint64_t *pt = (uint64_t *)(pd[k] & ADDR_MASK);
                for (int l = 0; l < 512; l++)
                    if ((pt[l] & PTE_P) && !(pt[l] & PTE_NOFREE)) pmm_free_page((void *)(pt[l] & ADDR_MASK));
                pmm_free_page(pt);
            }
            pmm_free_page(pd);
        }
        pmm_free_page(pdpt);
    }
    pmm_free_page(pml4);
}

uint64_t vmm_count_user_pages(uint64_t cr3) {
    uint64_t *pml4 = (uint64_t *)cr3, n = 0;
    for (int i = 1; i < 512; i++) {
        if (!(pml4[i] & PTE_P)) continue;
        uint64_t *pdpt = (uint64_t *)(pml4[i] & ADDR_MASK);
        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PTE_P)) continue;
            uint64_t *pd = (uint64_t *)(pdpt[j] & ADDR_MASK);
            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PTE_P)) continue;
                uint64_t *pt = (uint64_t *)(pd[k] & ADDR_MASK);
                for (int l = 0; l < 512; l++) if (pt[l] & PTE_P) n++;
            }
        }
    }
    return n;
}
