/* LumanovOS kernel kabugu - acil durum/hata ayiklama kabugu.
 * Normalde /bin/sh (kullanici modu) calisir; disk yoksa bu devreye girer. */
#include "arch.h"
#include "boot.h"
#include "drivers.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

#define LINE_MAX 128

static void readline(char *buf, size_t max) {
    size_t len = 0;
    for (;;) {
        char c = input_getchar();
        if (c == '\n') { kputc('\n'); buf[len] = 0; return; }
        if (c == '\b') { if (len) { len--; kputc('\b'); } continue; }
        if (c >= 32 && c < 127 && len < max - 1) { buf[len++] = c; kputc(c); }
    }
}

static void cmd_help(const char *a);

static void cmd_clear(const char *a) { (void)a; vga_clear(); }

static void cmd_echo(const char *a) { kprintf("%s\n", a); }

static void cmd_mem(const char *a) {
    (void)a;
    uint64_t total = pmm_total_pages(), used = pmm_used_pages();
    kprintf("Kullanilabilir RAM (E820): %lu MB\n", pmm_usable_bytes() / (1024 * 1024));
    kprintf("Sayfalar: toplam %lu, dolu %lu, bos %lu  (sayfa = 4 KB)\n", total, used, total - used);
    kprintf("Bos bellek: %lu KB\n", (total - used) * 4);
    size_t ht, hu, hb;
    heap_stats(&ht, &hu, &hb);
    kprintf("Heap: %lu KB / %lu KB kullanimda, %lu blok\n", hu / 1024, ht / 1024, hb);
}

static void cmd_memmap(const char *a) {
    (void)a;
    static const char *types[] = {"?", "Kullanilabilir", "Ayrilmis", "ACPI", "ACPI NVS", "Bozuk"};
    struct boot_info *bi = g_boot_info;
    for (uint32_t i = 0; i < bi->mmap_count; i++) {
        struct e820_entry *e = &bi->mmap[i];
        const char *t = e->type < ARRAY_SIZE(types) ? types[e->type] : "?";
        kprintf("%016lx - %016lx  %s\n", e->base, e->base + e->length - 1, t);
    }
}

static void cmd_cpu(const char *a) { (void)a; cpu_print_info(); }

static void cmd_uptime(const char *a) {
    (void)a;
    uint64_t t = pit_ticks(), hz = pit_hz();
    uint64_t s = t / hz;
    kprintf("Calisma suresi: %lu sa %lu dk %lu sn (%lu tick)\n", s / 3600, (s / 60) % 60, s % 60, t);
}

static void cmd_heaptest(const char *a) {
    (void)a;
    void *p[8];
    for (int i = 0; i < 8; i++) {
        p[i] = kmalloc(64u << i);
        kprintf("kmalloc(%u) -> %p\n", 64u << i, p[i]);
    }
    for (int i = 0; i < 8; i += 2) kfree(p[i]);
    for (int i = 1; i < 8; i += 2) kfree(p[i]);
    size_t ht, hu, hb;
    heap_stats(&ht, &hu, &hb);
    kprintf("Hepsi serbest: kullanim %lu byte, %lu blok (1 olmali)\n", hu, hb);
}

static void cmd_pagetest(const char *a) {
    (void)a;
    uint64_t before = pmm_used_pages();
    void *x = pmm_alloc_page();
    void *y = pmm_alloc_pages(4);
    kprintf("1 sayfa -> %p, 4 ardisik sayfa -> %p\n", x, y);
    pmm_free_page(x);
    pmm_free_pages(y, 4);
    kprintf("Serbest birakildi, dolu sayfa: %lu -> %lu\n", before, pmm_used_pages());
}

static void cmd_sleep(const char *a) {
    uint64_t ms = 0;
    while (*a >= '0' && *a <= '9') ms = ms * 10 + (uint64_t)(*a++ - '0');
    if (!ms) ms = 1000;
    kprintf("%lu ms bekleniyor...\n", ms);
    task_sleep_ms(ms);
    kprintf("tamam.\n");
}

static void cmd_int3(const char *a) { (void)a; __asm__ volatile("int3"); }

static void cmd_ark(const char *a) {
    (void)a;
    kprintf("ARK: Sistem yonetici yapay zeka ajani.\n");
    kprintf("Durum: henuz uykuda - kullanici modu ve ag/IPC katmani geldikten sonra uyanacak.\n");
}

static void cmd_reboot(const char *a) {
    (void)a;
    kprintf("Yeniden baslatiliyor...\n");
    while (inb(0x64) & 2) {}
    outb(0x64, 0xFE);                   /* klavye denetleyicisi ile CPU reset */
    for (;;) cpu_hlt();
}

static const struct {
    const char *name;
    void (*fn)(const char *);
    const char *help;
} commands[] = {
    {"help",     cmd_help,     "komutlari listele"},
    {"clear",    cmd_clear,    "ekrani temizle"},
    {"echo",     cmd_echo,     "metni yazdir"},
    {"mem",      cmd_mem,      "bellek kullanimi"},
    {"memmap",   cmd_memmap,   "BIOS E820 bellek haritasi"},
    {"cpu",      cmd_cpu,      "islemci bilgisi"},
    {"uptime",   cmd_uptime,   "calisma suresi"},
    {"sleep",    cmd_sleep,    "sleep <ms> - zamanlayici testi"},
    {"heaptest", cmd_heaptest, "kmalloc/kfree testi"},
    {"pagetest", cmd_pagetest, "fiziksel sayfa ayirma testi"},
    {"int3",     cmd_int3,     "breakpoint istisnasi tetikle"},
    {"ark",      cmd_ark,      "ARK yapay zeka ajani durumu"},
    {"reboot",   cmd_reboot,   "yeniden baslat"},
};

static void cmd_help(const char *a) {
    (void)a;
    for (size_t i = 0; i < ARRAY_SIZE(commands); i++) {
        kprintf("  %s", commands[i].name);
        for (size_t n = strlen(commands[i].name); n < 10; n++) kputc(' ');
        kprintf("%s\n", commands[i].help);
    }
}

void kshell_run(void) {
    char line[LINE_MAX];
    for (;;) {
        vga_set_color(VGA_LIGHT_GREEN, VGA_BLACK);
        kputs("lumanov");
        vga_set_color(VGA_LIGHT_GREY, VGA_BLACK);
        kputs("> ");
        readline(line, sizeof line);

        char *cmd = line;
        while (*cmd == ' ') cmd++;
        if (!*cmd) continue;
        char *args = cmd;
        while (*args && *args != ' ') args++;
        if (*args) { *args++ = 0; while (*args == ' ') args++; }

        bool found = false;
        for (size_t i = 0; i < ARRAY_SIZE(commands); i++) {
            if (strcmp(cmd, commands[i].name) == 0) {
                commands[i].fn(args);
                found = true;
                break;
            }
        }
        if (!found) kprintf("Bilinmeyen komut: '%s' (help yaz)\n", cmd);
    }
}
