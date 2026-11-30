/* ELF64 yukleyici:
 *  - LumanovOS yerel statik ET_EXEC ikilileri (USER_BASE = 0x8000000000)
 *  - Linux x86_64 ET_DYN PIE ikilileri ve PT_INTERP (/lib/ld-musl-x86_64.so.1)
 *    dinamik baglayicisi */
#include "abi.h"
#include "fs.h"
#include "lib.h"
#include "mm.h"

struct elf64_ehdr {
    uint8_t  ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed));

struct elf64_phdr {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} __attribute__((packed));

#define PT_LOAD   1
#define PT_INTERP 3
#define PT_NOTE   4
#define PT_PHDR   6
#define PF_X      1
#define PF_W      2

#define INTERP_BASE 0x0000008040000000ULL

static int load_elf_segments(uint64_t cr3, uint32_t ino, uint64_t size, uint64_t bias,
                             struct elf64_ehdr *eh_out, struct elf64_phdr *phs_out,
                             uint64_t *max_end_out, char *interp_path, size_t interp_max) {
    struct elf64_ehdr eh;
    if (size < sizeof eh) return -E_NOEXEC;
    if (fs_read(ino, 0, &eh, sizeof eh) != (int64_t)sizeof eh) return -E_IO;
    if (eh.ident[0] != 0x7F || eh.ident[1] != 'E' || eh.ident[2] != 'L' || eh.ident[3] != 'F')
        return -E_NOEXEC;
    if (eh.ident[4] != 2 || eh.ident[5] != 1 || eh.machine != 0x3E || (eh.type != 2 && eh.type != 3))
        return -E_NOEXEC;
    if (eh.phnum == 0 || eh.phnum > 32 || eh.phentsize != sizeof(struct elf64_phdr) ||
        eh.phoff + (uint64_t)eh.phnum * sizeof(struct elf64_phdr) > size)
        return -E_NOEXEC;

    struct elf64_phdr phs[32];
    size_t ph_bytes = (size_t)eh.phnum * sizeof(struct elf64_phdr);
    if (fs_read(ino, eh.phoff, phs, ph_bytes) != (int64_t)ph_bytes) return -E_IO;

    uint64_t eff_bias = (eh.type == 3) ? bias : 0;

    if (interp_path && interp_max > 0) {
        interp_path[0] = '\0';
        for (int i = 0; i < eh.phnum; i++) {
            if (phs[i].type == PT_INTERP && phs[i].filesz > 0 && phs[i].filesz < interp_max &&
                phs[i].offset + phs[i].filesz <= size) {
                if (fs_read(ino, phs[i].offset, interp_path, phs[i].filesz) != (int64_t)phs[i].filesz)
                    return -E_IO;
                interp_path[phs[i].filesz] = '\0';
            }
        }
    }

    uint8_t *buf = kmalloc(PAGE_SIZE);
    if (!buf) return -E_NOMEM;

    uint64_t max_end = 0;
    int rc = 0;
    for (int i = 0; i < eh.phnum; i++) {
        const struct elf64_phdr *ph = &phs[i];
        if (ph->type != PT_LOAD || ph->memsz == 0) continue;
        if (ph->filesz > ph->memsz || ph->offset + ph->filesz > size) { rc = -E_NOEXEC; goto out; }
        uint64_t va_start = eff_bias + ph->vaddr;
        if (va_start < USER_BASE || va_start + ph->memsz > USER_HEAP_MAX) { rc = -E_NOEXEC; goto out; }

        uint64_t pte_flags = PTE_U | ((ph->flags & PF_W) ? PTE_W : 0) | ((ph->flags & PF_X) ? 0 : PTE_NX);
        for (uint64_t pg = ALIGN_DOWN(va_start, PAGE_SIZE); pg < va_start + ph->memsz; pg += PAGE_SIZE)
            if (vmm_alloc_page_flags(cr3, pg, pte_flags) < 0) { rc = -E_NOMEM; goto out; }

        uint64_t rem = ph->filesz, foff = ph->offset, va = va_start;
        while (rem > 0) {
            uint64_t chunk = rem < PAGE_SIZE ? rem : PAGE_SIZE;
            if (fs_read(ino, foff, buf, chunk) != (int64_t)chunk) { rc = -E_IO; goto out; }
            if (vmm_copy_to(cr3, va, buf, chunk) < 0) { rc = -E_NOMEM; goto out; }
            foff += chunk; va += chunk; rem -= chunk;
        }
        if (va_start + ph->memsz > max_end) max_end = va_start + ph->memsz;
    }
    if (!max_end || eff_bias + eh.entry < USER_BASE) { rc = -E_NOEXEC; goto out; }

    if (eh_out) *eh_out = eh;
    if (phs_out) memcpy(phs_out, phs, ph_bytes);
    if (max_end_out) *max_end_out = max_end;
out:
    kfree(buf);
    return rc;
}

int elf_load_ino_ex(uint64_t cr3, uint32_t ino, uint64_t size, struct elf_load_info *out) {
    memset(out, 0, sizeof *out);
    struct elf64_ehdr eh;
    struct elf64_phdr phs[32];
    uint64_t max_end = 0;
    char interp[128];

    int rc = load_elf_segments(cr3, ino, size, USER_BASE, &eh, phs, &max_end, interp, sizeof interp);
    if (rc < 0) return rc;

    uint64_t bias = (eh.type == 3) ? USER_BASE : 0;
    out->prog_entry = bias + eh.entry;
    out->entry      = out->prog_entry;
    out->phent      = eh.phentsize;
    out->phnum      = eh.phnum;
    out->phdr_vaddr = bias + eh.phoff;
    for (int i = 0; i < eh.phnum; i++) {
        if (phs[i].type == PT_PHDR) out->phdr_vaddr = bias + phs[i].vaddr;
        if (phs[i].type == PT_NOTE) out->is_linux = true;
    }
    if (eh.type == 3 || eh.ident[7] == 3 || interp[0])
        out->is_linux = true;

    out->brk = ALIGN_UP(max_end, PAGE_SIZE);
    if (out->is_linux) out->brk += 0x10000;

    if (interp[0]) {
        uint32_t i_ino;
        int r = fs_resolve(interp, &i_ino);
        if (r < 0) return r;
        struct lum_stat ist;
        if ((r = fs_stat_ino(i_ino, &ist)) < 0) return r;
        struct elf64_ehdr ieh;
        uint64_t imax = 0;
        if ((r = load_elf_segments(cr3, i_ino, ist.size, INTERP_BASE, &ieh, 0, &imax, 0, 0)) < 0)
            return r;
        uint64_t ibias = (ieh.type == 3) ? INTERP_BASE : 0;
        out->interp_base = ibias;
        out->entry       = ibias + ieh.entry;
    }
    return 0;
}

int elf_load_ino(uint64_t cr3, uint32_t ino, uint64_t size, uint64_t *entry, uint64_t *brk) {
    struct elf_load_info info;
    int r = elf_load_ino_ex(cr3, ino, size, &info);
    if (r < 0) return r;
    *entry = info.entry;
    *brk   = info.brk;
    return 0;
}
