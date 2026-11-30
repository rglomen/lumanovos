/* CPU tanima: CPUID ile uretici/model/ozellikler, PIT ile TSC frekansi */
#include <stdbool.h>
#include "arch.h"
#include "drivers.h"
#include "lib.h"
#include "smp.h"

extern void linux_syscall_entry(void);

static void setup_syscall_msrs(int cpu_id) {
    /* IA32_EFER.SCE (bit 0) etkinlestir */
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
    lo |= 1u;
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000080u));

    /* IA32_STAR: kernel CS=0x08, user base=0x10 (sysret CS=0x23, SS=0x1B) */
    uint64_t star = (0x0010ULL << 48) | (0x0008ULL << 32);
    __asm__ volatile("wrmsr" :: "a"((uint32_t)star), "d"((uint32_t)(star >> 32)), "c"(0xC0000081u));

    /* IA32_LSTAR: 64-bit syscall giris adresi */
    uint64_t lstar = (uint64_t)linux_syscall_entry;
    __asm__ volatile("wrmsr" :: "a"((uint32_t)lstar), "d"((uint32_t)(lstar >> 32)), "c"(0xC0000082u));

    /* IA32_FMASK: IF | TF | DF | NT temizle */
    __asm__ volatile("wrmsr" :: "a"(0x4700u), "d"(0u), "c"(0xC0000084u));

    /* MSR_KERNEL_GS_BASE (0xC0000102): swapgs ile erisilen cpu_local adresi */
    uint64_t kgs = (uint64_t)&cpus[cpu_id];
    __asm__ volatile("wrmsr" :: "a"((uint32_t)kgs), "d"((uint32_t)(kgs >> 32)), "c"(0xC0000102u));
}

static struct cpu_info info;
static bool nx_enabled;
static uint64_t rng_state = 0x853C49E6748FEA9BULL;

bool cpu_has_nx(void) { return nx_enabled; }
bool cpu_has_rdrand(void) { return (info.feat_ecx & (1u << 30)) != 0; }

uint64_t cpu_random64(void) {
    uint64_t hw = 0;
    if (cpu_has_rdrand()) {
        uint8_t ok = 0;
        for (int i = 0; i < 8 && !ok; i++)
            __asm__ volatile("rdrand %0; setc %1" : "=r"(hw), "=qm"(ok));
    }
    rng_state ^= rdtsc() ^ (pit_ticks() * 0x9E3779B97F4A7C15ULL) ^ hw;
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return (z ^ (z >> 31)) ^ hw;
}

static inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t measure_tsc_mhz(void) {
    uint64_t t = pit_ticks();
    while (pit_ticks() == t) __asm__ volatile("hlt");   /* tick sinirina hizala */
    uint64_t start_tick = pit_ticks();
    uint64_t start_tsc = rdtsc();
    uint32_t wait = pit_hz() / 10;                      /* 100 ms */
    while (pit_ticks() - start_tick < wait) __asm__ volatile("hlt");
    uint64_t delta = rdtsc() - start_tsc;
    return delta / 100000;                              /* 100 ms -> MHz */
}

void cpu_init(void) {
    uint32_t a, b, c, d;
    cpuid(0, 0, &a, &b, &c, &d);
    uint32_t max_leaf = a;
    memcpy(info.vendor + 0, &b, 4);
    memcpy(info.vendor + 4, &d, 4);
    memcpy(info.vendor + 8, &c, 4);
    info.vendor[12] = 0;

    if (max_leaf >= 1) {
        cpuid(1, 0, &a, &b, &c, &d);
        info.stepping = a & 0xF;
        info.model    = (a >> 4) & 0xF;
        info.family   = (a >> 8) & 0xF;
        if (info.family == 0xF) info.family += (a >> 20) & 0xFF;
        if (info.family == 0x6 || info.family >= 0xF) info.model |= ((a >> 16) & 0xF) << 4;
        info.feat_ecx = c;
        info.feat_edx = d;
    }

    cpuid(0x80000000, 0, &a, &b, &c, &d);
    uint32_t max_ext = a;
    if (max_ext >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        info.ext_ecx = c;
        info.ext_edx = d;
    }
    if (max_ext >= 0x80000004) {
        uint32_t *p = (uint32_t *)info.brand;
        for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; leaf++, p += 4)
            cpuid(leaf, 0, &p[0], &p[1], &p[2], &p[3]);
        info.brand[48] = 0;
        /* bastaki bosluklari kirp */
        char *s = info.brand;
        while (*s == ' ') s++;
        if (s != info.brand) memmove(info.brand, s, strlen(s) + 1);
    } else {
        memcpy(info.brand, "Bilinmeyen CPU", 15);
    }

    /* x87 FPU + SSE/SSE2 etkinlestir (kullanici programlarinda kayan nokta ve SIMD icin) */
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 = (cr0 & ~(1ULL << 2)) | (1ULL << 1);       /* EM=0, MP=1 */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10);              /* OSFXSR | OSXMMEXCPT */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    __asm__ volatile("fninit");

    /* NX (No-Execute) bitini destekliyorsa EFER.NXE ac */
    if (info.ext_edx & (1u << 20)) {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
        lo |= (1u << 11);
        __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000080u));
        nx_enabled = true;
    }

    setup_syscall_msrs(0);

    if (info.feat_edx & (1u << 4))
        info.tsc_mhz = measure_tsc_mhz();
}

void cpu_init_ap(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 = (cr0 & ~(1ULL << 2)) | (1ULL << 1);
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10);
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    __asm__ volatile("fninit");

    if (nx_enabled) {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
        lo |= (1u << 11);
        __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000080u));
    }
}

void cpu_setup_ap_syscalls(int cpu_id) {
    setup_syscall_msrs(cpu_id);
}

const struct cpu_info *cpu_get_info(void) { return &info; }

void cpu_print_info(void) {
    kprintf("Uretici : %s\n", info.vendor);
    kprintf("Model   : %s\n", info.brand);
    kprintf("Aile/Model/Step: %u / %u / %u\n", info.family, info.model, info.stepping);
    if (info.tsc_mhz) kprintf("Frekans : ~%lu MHz (TSC)\n", info.tsc_mhz);

    struct { const char *name; uint32_t *reg; int bit; } feats[] = {
        {"FPU", &info.feat_edx, 0},  {"TSC", &info.feat_edx, 4},   {"PAE", &info.feat_edx, 6},
        {"APIC", &info.feat_edx, 9}, {"MMX", &info.feat_edx, 23},  {"SSE", &info.feat_edx, 25},
        {"SSE2", &info.feat_edx, 26},{"HTT", &info.feat_edx, 28},  {"SSE3", &info.feat_ecx, 0},
        {"SSSE3", &info.feat_ecx, 9},{"SSE4.1", &info.feat_ecx, 19},{"SSE4.2", &info.feat_ecx, 20},
        {"POPCNT", &info.feat_ecx, 23},{"AES", &info.feat_ecx, 25},{"AVX", &info.feat_ecx, 28},
        {"HYPERVISOR", &info.feat_ecx, 31},{"NX", &info.ext_edx, 20},{"x86_64", &info.ext_edx, 29},
    };
    kprintf("Ozellikler:");
    for (size_t i = 0; i < ARRAY_SIZE(feats); i++)
        if (*feats[i].reg & (1u << feats[i].bit)) kprintf(" %s", feats[i].name);
    kprintf("\n");
}
