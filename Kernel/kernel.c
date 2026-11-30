/* LumanovOS kernel ana fonksiyonu */
#include "arch.h"
#include "blk.h"
#include "boot.h"
#include "usb.h"
#include "net.h"
#include "sound.h"
#include "drivers.h"
#include "fs.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "task.h"
#include "wm.h"

struct boot_info *g_boot_info;
void kshell_run(void);

static void ok(const char *fmt, ...) {
    kputs("[ ");
    vga_set_color(VGA_LIGHT_GREEN, VGA_BLACK);
    kputs("OK");
    vga_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kputs(" ] ");
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
    kputc('\n');
}

static void warn(const char *msg) {
    kputs("[");
    vga_set_color(VGA_YELLOW, VGA_BLACK);
    kputs("UYARI");
    vga_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kputs("] ");
    kputs(msg);
    kputc('\n');
}

/* Oturum yoneticisi: /etc/oturum'daki "masaustu=" programini (varsayilan
 * /bin/windowserver) root olarak baslatir; cokerse yeniden baslatir, ust uste
 * 3 kez kisa surede coker ya da dosya yoksa metin konsolunda kalinir.
 * Masaustu degistirilebilir (baska bir program yazilabilir) ya da "yok"
 * denerek tamamen kaldirilabilir. */
static int session_main(void *arg) {
    (void)arg;
    char prog[64] = "/bin/windowserver";
    uint32_t ino;
    char buf[256];
    if (fs_resolve("/etc/oturum", &ino) == 0) {
        int64_t n = fs_read(ino, 0, buf, sizeof buf - 1);
        buf[n > 0 ? n : 0] = '\0';
        for (char *l = buf; *l;) {
            char *e = l;
            while (*e && *e != '\n') e++;
            char sv = *e;
            *e = '\0';
            if (!strncmp(l, "masaustu=", 9)) strlcpy(prog, l + 9, sizeof prog);
            if (!sv) break;
            l = e + 1;
        }
    }
    if (!strcmp(prog, "yok") || !wm_available()) { kprintf("[oturum] masaustu yok - metin konsolu\n"); return 0; }
    int fails = 0;
    while (fails < 3) {
        char *argv[] = {prog, 0};
        uint64_t t0 = pit_ticks();
        int pid = task_spawn(prog, 1, argv, 0, 0);
        if (pid < 0) { kprintf("[oturum] %s baslatilamadi (%d) - metin konsolu\n", prog, pid); return 0; }
        int code = task_wait(pid);
        kprintf("[oturum] masaustu kapandi (kod %d)\n", code);
        if (code == 0) return 0;                            /* istenerek kapatildi */
        fails = pit_ticks() - t0 < 30 * pit_hz() ? fails + 1 : 0;
    }
    kprintf("[oturum] masaustu tekrar tekrar coktu - metin konsolunda kalindi\n");
    return 0;
}

/* pid 1: konsolda giris (kullanici adi + parola) -> kabuk; oturum yoneticisi */
static int init_main(void *arg) {
    (void)arg;
    if (!fs_mounted()) {
        warn("Dosya sistemi yok - kernel kabuguna dusuluyor");
        kshell_run();
    }
    task_create_kernel("oturum", session_main, 0);
    for (;;) {
        uint32_t ino;
        bool login = fs_resolve("/bin/giris", &ino) == 0;
        char *argv[] = {login ? "giris" : "sh", 0};
        int pid = task_spawn(login ? "/bin/giris" : "/bin/sh", 1, argv, 0, 0);
        if (pid < 0) {
            kprintf("[init] /bin/sh baslatilamadi (hata %d) - kernel kabugu\n", pid);
            kshell_run();
        }
        int code = task_wait(pid);
        kprintf("[init] kabuk kapandi (kod %d), yeniden baslatiliyor...\n", code);
    }
}

/* Sistem bolumunu bul: once gercek diskler (kalici), yoksa stage2'nin
 * RAM'e kopyaladigi bolum (canli mod: USB bellek, CD, taninmayan denetleyici) */
static void mount_root(void) {
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < blk_count(); i++) {
            struct blkdev *d = blk_get(i);
            if ((d->kind == BLK_RAM) != (pass == 1)) continue;
            if (fs_mount(d) == 0) {
                struct lum_fsinfo fi;
                fs_info(&fi);
                ok("LumFS baglandi: %s '%s', %lu/%lu blok bos", d->name, fi.label, fi.free_blocks, fi.total_blocks);
                if (d->kind == BLK_RAM)
                    warn(g_boot_info->flags & BOOT_FLAG_CD ? "Canli mod: CD/DVD'den calisiyor, degisiklikler kalici degil"
                                                           : "Canli mod: disk denetleyicisi taninmadi, degisiklikler kalici degil");
                else ramdisk_release();
                return;
            }
        }
    ramdisk_release();
    warn("LumFS baglanamadi (sistem bolumu bulunamadi)");
}

void kmain(struct boot_info *bi) {
    g_boot_info = bi;
    smp_early_init();
    serial_init();
    vga_init();

    vga_set_color(VGA_LIGHT_CYAN, VGA_BLACK);
    kputs("  _                                      ___  ____  \n");
    kputs(" | |   _   _ _ __ ___   __ _ _ __   ___ / _ \\/ ___| \n");
    kputs(" | |  | | | | '_ ` _ \\ / _` | '_ \\ / _ \\ | | \\___ \\ \n");
    kputs(" | |__| |_| | | | | | | (_| | | | | (_) | |_| |___) |\n");
    kputs(" |_____\\__,_|_| |_| |_|\\__,_|_| |_|\\___/ \\___/|____/ \n");
    vga_set_color(VGA_LIGHT_GREY, VGA_BLACK);
    kputs("            Yerli isletim sistemi - v" LUM_VERSION " (x86_64)\n\n");

    if (bi->magic != BOOT_MAGIC)
        panic("gecersiz boot_info (magic=%x)", bi->magic);

    gdt_init();
    idt_init();
    pic_init();
    pit_init(250);
    keyboard_init();
    serial_enable_irq();
    cpu_sti();
    ok("CPU: %sGDT+TSS, IDT, PIC, PIT 250 Hz, klavye, seri port",
       (bi->flags & BOOT_FLAG_UEFI) ? "UEFI x86_64, " : "");

    pmm_init(bi);
    acpi_init();                        /* sayfa 0 (BDA) henuz esliyken */
    vmm_init();
    heap_init(8192);
    ok("Bellek: %lu MB bos, sanal bellek aktif, 8 MB kernel heap",
       (pmm_total_pages() - pmm_used_pages()) * PAGE_SIZE / (1024 * 1024));

    display_init(bi->font_addr ? (const uint8_t *)bi->font_addr : 0);
    mouse_init();
    cpu_init();
    rtc_init();
    ok("%s (~%lu MHz)", cpu_get_info()->brand, cpu_get_info()->tsc_mhz);

    if (acpi_available()) ok("ACPI: guc yonetimi hazir (%u cekirdek%s)", acpi_cpu_count(), acpi_lapic_ok() ? ", APIC" : "");

    ata_init();
    ahci_init();
    nvme_init();
    virtio_blk_init();
    if (bi->flags & BOOT_FLAG_NOUSB) warn("USB surucusu kapali (acilis menusu)");
    else {
        xhci_init();
        ehci_init();
    }
    if (usb_count() || ehci_dev_count()) ok("USB: %d aygit surucude, %d EHCI aygiti surucusuz", usb_count(), ehci_dev_count());
    ramdisk_init(bi->ramdisk_addr, bi->ramdisk_size);
    blk_scan_partitions();
    for (int i = 0; i < blk_count(); i++) {
        struct blkdev *d = blk_get(i);
        if (d->kind != BLK_PART) ok("Disk %s: %s, %lu MB", d->name, d->model, d->sectors / 2048);
    }
    mount_root();

    hda_init();
    ac97_init();
    e1000_init();
    rtl8169_init();
    rtl8139_init();
    virtio_net_init();
    if (net_present()) ok("Ag karti: %s (DHCP arka planda)", net_driver_name());

    sched_init();
    smp_init();
    if (!task_create_kernel("init", init_main, 0)) panic("init gorevi olusturulamadi");
    usb_start_task();
    net_start();
    sound_start();
    ok("Zamanlayici basladi (%u/%u cekirdek aktif, SMP)", smp_online_cpus(), acpi_cpu_count());

    if (wm_available()) ok("Ekran: %s - masaustu aciliyor...\n", "grafik mod");
    else kputs("\n");

    /* Bu noktadan sonra kmain = BSP idle gorevi (pid 0) */
    for (;;) {
        if (this_cpu()->need_resched) schedule();
        __asm__ volatile("sti; hlt");
    }
}
