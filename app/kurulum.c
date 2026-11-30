/* =============================================================================
 *  kurulum - LumanovOS Kurulum sihirbazi
 *
 *  Canli moddan (ISO / CD) calisan sistemi bir sabit diske kurar:
 *    1. Hedef disk secilir (bagli sistem diski ve bolumler listelenmez)
 *    2. LumFS sistem bolumu RAM kopyasindan (ram0) diske kopyalanir
 *       (yalnizca kullanilan bloklar: superblok hwm'ye kadar)
 *    3. Dosya sistemi diskin boyutuna buyutulur: ref tablosu bolumun sonuna
 *       tasinir, yeni bloklar bos sayilir (en fazla 16 GB)
 *    4. Onyukleme alani (/sistem/onyukleme.bin: MBR + stage2 + kernel) yazilir;
 *       MBR'deki 2. bolumun boyutu diske gore duzeltilir. MBR en son yazilir:
 *       yarim kalan kurulum diski acilabilir hale getirmez.
 *  Ham disk erisimi SYS_BLK ile yapilir (kernel yalnizca canli modda ya da
 *  root'a izin verir, calisan sistemin diskine yazdirmaz).
 * ============================================================================= */
#include "ui.h"

#define LUMFS_LBA   4096u               /* bolum baslangici (Makefile ile ayni) */
#define SPB         8u                  /* blok basina sektor */
#define MAX_BLOCKS  (4u << 20)          /* 16 GB ust sinir (ref tablosu kernel yiginina sigsin) */
#define CHUNK       256u                /* kopya: 256 blok = 1 MB */
#define WIN_W 600
#define WIN_H 420

struct super {
    char     magic[8];
    uint32_t version, block_size, total_blocks;
    uint32_t ref_start, ref_blocks;
    uint32_t inode_start, inode_blocks, inode_count;
    uint32_t data_start, root_inode;
    uint32_t free_blocks, free_inodes;
    char     label[32];
    uint32_t hwm;
} __attribute__((packed));

enum { S_WELCOME, S_DISK, S_CONFIRM, S_COPY, S_DONE, S_FAIL, S_DENIED };
static int state;
static struct lum_blkinfo devs[32];
static int ndev, src = -1;              /* src: canli sistemin RAM diski */
static int cand[32], ncand, sel = -1;   /* uygun hedef diskler */
#ifndef LUM_LINUX
static struct super ssb;                /* kaynak superblok */
#endif
static char err[160];

static int bio(int write, int dev, uint64_t lba, uint32_t n, void *p) {
    struct lum_blkio io = {dev, n, lba, p};
    return blk_io(write, &io);
}

static void fmt_size(uint64_t sectors, char *out, size_t n) {
    uint64_t mb = sectors / 2048;
    if (mb >= 1024) snprintf(out, n, "%lu,%lu GB", mb / 1024, (mb % 1024) * 10 / 1024);
    else snprintf(out, n, "%lu MB", mb);
}

#ifndef LUM_LINUX
/* kopyalama durumu */
static uint32_t cur_blk, new_total, part_sectors;
static uint8_t *buf;
static int phase;                       /* 0 bloklar, 1 ref tablosu, 2 superblok + MBR, 3 dogrulama */

static void scan(void) {
    ndev = blk_list(devs, 32);
    src = -1; ncand = 0;
    if (ndev < 0) { state = S_DENIED; return; }
    for (int i = 0; i < ndev; i++)
        if (devs[i].kind == 3 && devs[i].is_root) src = i;
    if (src < 0) return;
    uint8_t sec[4096];
    if (bio(0, src, 0, 8, sec) < 0) { src = -1; return; }
    memcpy(&ssb, sec, sizeof ssb);
    if (memcmp(ssb.magic, "LUMFS01", 7) || !ssb.hwm) { src = -1; return; }
    uint64_t need = LUMFS_LBA + (uint64_t)ssb.total_blocks * SPB;
    for (int i = 0; i < ndev; i++) {
        struct lum_blkinfo *d = &devs[i];
        if (!d->kind || d->kind == 3 || d->is_part || d->is_root) continue;
        if (d->sectors < need) continue;
        cand[ncand++] = i;
    }
    if (sel >= ncand) sel = -1;
    if (ncand == 1) sel = 0;
}

/* ---------------------------------------------------------------- kurulum adimlari */
static bool fail(const char *m) { snprintf(err, sizeof err, "%s", m); state = S_FAIL; return false; }

static bool start_install(void) {
    struct lum_blkinfo *d = &devs[cand[sel]];
    sync();                                            /* canli sistemin bekleyen yazmalari */
    uint8_t sec[4096];
    if (bio(0, src, 0, 8, sec) < 0) return fail("Kaynak okunamadı.");
    memcpy(&ssb, sec, sizeof ssb);
    uint64_t ps = d->sectors - LUMFS_LBA;
    if (ps > (uint64_t)MAX_BLOCKS * SPB) ps = (uint64_t)MAX_BLOCKS * SPB;
    part_sectors = (uint32_t)(ps / SPB * SPB);
    new_total = part_sectors / SPB;
    if (new_total < ssb.total_blocks) return fail("Hedef disk çok küçük.");
    buf = malloc(CHUNK * 4096);
    if (!buf) return fail("Bellek yetersiz.");
    /* eski MBR'yi sil: kurulum yarida kalirsa disk acilmaya calismasin */
    memset(buf, 0, 512);
    if (bio(1, cand[sel], 0, 1, buf) < 0) return fail("Diske yazılamadı (sektör 0).");
    cur_blk = 1;                                       /* superblok en sonda */
    phase = 0;
    state = S_COPY;
    return true;
}

static bool write_reftable(void) {
    if (new_total == ssb.total_blocks) return true;
    uint32_t nrb = (new_total * 2 + 4095) / 4096;
    uint32_t nstart = new_total - nrb;
    if (nstart < ssb.hwm) return fail("Ref tablosu için yer yok.");
    uint16_t *refs = calloc((size_t)nrb * 4096, 1);
    if (!refs) return fail("Bellek yetersiz (ref tablosu).");
    for (uint32_t i = 0; i < ssb.ref_blocks; i++)
        if (bio(0, src, (uint64_t)(ssb.ref_start + i) * SPB, SPB, (uint8_t *)refs + (size_t)i * 4096) < 0) {
            free(refs); return fail("Kaynak ref tablosu okunamadı.");
        }
    for (uint32_t b = ssb.total_blocks; b < new_total; b++) refs[b] = 0;
    for (uint32_t b = nstart; b < new_total; b++) refs[b] = 0xFFFF;      /* yeni tablonun kendisi */
    for (uint32_t i = 0; i < nrb; i += CHUNK) {
        uint32_t n = nrb - i < CHUNK ? nrb - i : CHUNK;
        if (bio(1, cand[sel], LUMFS_LBA + (uint64_t)(nstart + i) * SPB, n * SPB, (uint8_t *)refs + (size_t)i * 4096) < 0) {
            free(refs); return fail("Ref tablosu yazılamadı.");
        }
    }
    free(refs);
    ssb.free_blocks += new_total - ssb.total_blocks - nrb;
    ssb.ref_start = nstart;
    ssb.ref_blocks = nrb;
    ssb.total_blocks = new_total;
    return true;
}

static bool write_boot(void) {
    int dev = cand[sel];
    /* superblok */
    uint8_t sec[4096];
    if (bio(0, src, 0, 8, sec) < 0) return fail("Kaynak süperblok okunamadı.");
    struct super nsb;
    memcpy(&nsb, sec, sizeof nsb);
    nsb.total_blocks = ssb.total_blocks; nsb.ref_start = ssb.ref_start; nsb.ref_blocks = ssb.ref_blocks;
    nsb.free_blocks = ssb.free_blocks;
    memcpy(sec, &nsb, sizeof nsb);
    if (bio(1, dev, LUMFS_LBA, 8, sec) < 0) return fail("Süperblok yazılamadı.");
    /* onyukleme alani */
    int fd = open("/sistem/onyukleme.bin", O_RDONLY);
    if (fd < 0) return fail("/sistem/onyukleme.bin bulunamadı.");
    uint8_t *boot = malloc(LUMFS_LBA * 512);
    long got = 0, r;
    while (boot && got < (long)LUMFS_LBA * 512 && (r = read(fd, boot + got, LUMFS_LBA * 512 - got)) > 0) got += r;
    close(fd);
    if (!boot || got != (long)LUMFS_LBA * 512 || boot[510] != 0x55 || boot[511] != 0xAA) { free(boot); return fail("Önyükleme dosyası bozuk."); }
    uint8_t *p2 = boot + 446 + 16;                     /* 2. bolum: LumFS */
    uint32_t lba = LUMFS_LBA;
    memcpy(p2 + 8, &lba, 4);
    memcpy(p2 + 12, &part_sectors, 4);
    for (uint32_t s = 1; s < LUMFS_LBA; s += 2048) {
        uint32_t n = LUMFS_LBA - s < 2048 ? LUMFS_LBA - s : 2048;
        if (bio(1, dev, s, n, boot + (size_t)s * 512) < 0) { free(boot); return fail("Önyükleme alanı yazılamadı."); }
    }
    if (bio(1, dev, 0, 1, boot) < 0) { free(boot); return fail("MBR yazılamadı."); }   /* en son */
    free(boot);
    return true;
}

static bool verify(void) {
    uint8_t sec[4096];
    if (bio(0, cand[sel], 0, 1, sec) < 0 || sec[510] != 0x55 || sec[511] != 0xAA) return fail("Doğrulama: MBR okunamadı.");
    if (bio(0, cand[sel], LUMFS_LBA, 8, sec) < 0 || memcmp(sec, "LUMFS01", 7)) return fail("Doğrulama: dosya sistemi bulunamadı.");
    struct super v;
    memcpy(&v, sec, sizeof v);
    if (v.total_blocks != ssb.total_blocks) return fail("Doğrulama: boyut tutmuyor.");
    return true;
}

/* her cagrida bir parca is; arayuz bu arada guncellenir */
static void step(void) {
    if (phase == 0) {
        uint32_t n = ssb.hwm - cur_blk < CHUNK ? ssb.hwm - cur_blk : CHUNK;
        if (n == 0) { phase = 1; return; }
        if (bio(0, src, (uint64_t)cur_blk * SPB, n * SPB, buf) < 0) { fail("Kaynak okunamadı."); return; }
        if (bio(1, cand[sel], LUMFS_LBA + (uint64_t)cur_blk * SPB, n * SPB, buf) < 0) { fail("Diske yazılamadı."); return; }
        cur_blk += n;
    } else if (phase == 1) {
        if (write_reftable()) phase = 2;
    } else if (phase == 2) {
        if (write_boot()) phase = 3;
    } else if (phase == 3) {
        if (verify()) { state = S_DONE; free(buf); buf = 0; }
    }
}

static int percent(void) {
    if (state == S_DONE) return 100;
    if (phase == 0) return (int)((uint64_t)cur_blk * 94 / (ssb.hwm ? ssb.hwm : 1));
    return 94 + phase * 2;
}


static void confirm_text(char *t, size_t n) {
    uint64_t mb = (devs[cand[sel]].sectors - LUMFS_LBA) / 2048;
    if (mb > 16384) mb = 16384;
    snprintf(t, n, "Sistem bölümü: %lu MB (LumFS). Kopyalanacak: %lu MB.", mb, (uint64_t)ssb.hwm * 4096 / 1048576);
}
static void copy_text(char *t, size_t n) {
    snprintf(t, n, phase == 0 ? "Sistem dosyaları kopyalanıyor (%u / %u MB)" :
                   phase == 1 ? "Dosya sistemi diske göre büyütülüyor" :
                   phase == 2 ? "Önyükleyici yazılıyor" : "Doğrulanıyor",
             cur_blk / 256, ssb.hwm / 256);
}
#else
/* ---------------------------------------------------------------- Linux tabani
 *  Disk duzeni (MBR):
 *    1. bolum  FAT32, ESP (0xEF, etkin), 1 GB: Limine, cekirdek, initrd, sistem/ (Firefox, kutuphaneler)
 *    2. bolum  ext2 "LUMANOV-VERI": kalici /home, /etc degisiklikleri (init baglar)
 *  Kaynak: acilis ortami (/media/sistem: CD ya da USB). Dosyalar parca parca kopyalanir. */
#define ORTAM "/media/sistem"
#define HEDEF "/mnt/hedef"
#define HEDEF_VERI "/mnt/veri"              /* sistem/usr (kutuphaneler, Firefox) ext2'ye: overlayfs FAT'i kabul etmez */
static struct { char path[160]; uint64_t size; bool dir; } *flist;
static int nfiles, cur_file, phase;
static uint64_t total_bytes, done_bytes, cur_off;
static int in_fd = -1, out_fd = -1;
static uint32_t p1_start = 2048, p1_size, p2_start, p2_size;
static char hedef_dev[32], part1[40], part2[40];
static uint8_t *buf;

static int run(char *const argv[]) {
    int pid = spawn(argv[0], argv, 0);
    return pid < 0 ? pid : wait(pid);
}

static void walk(const char *rel) {
    char full[256];
    snprintf(full, sizeof full, ORTAM "/%s", rel);
    struct lum_dirent e;
    for (int i = 0; readdir(full, i, &e) > 0; i++) {
        if (nfiles % 256 == 0) flist = realloc(flist, (size_t)(nfiles + 256) * sizeof *flist);
        snprintf(flist[nfiles].path, sizeof flist[0].path, "%s%s%s", rel, rel[0] ? "/" : "", e.name);
        flist[nfiles].dir = e.type == FT_DIR;
        flist[nfiles].size = e.size;
        if (!flist[nfiles].dir) total_bytes += e.size;
        nfiles++;
        if (e.type == FT_DIR) walk(flist[nfiles - 1].path);
    }
}

static void scan(void) {
    ndev = blk_list(devs, 32);
    src = -1; ncand = 0;
    if (ndev < 0) { state = S_DENIED; return; }
    struct lum_stat st;
    if (stat(ORTAM "/sistem/LUMANOVOS", &st) == 0) src = 0;      /* acilis ortami var */
    for (int i = 0; i < ndev; i++) {
        struct lum_blkinfo *d = &devs[i];
        if (!d->kind || d->is_part || d->is_root) continue;
        if (d->sectors < (uint64_t)3 * 1024 * 2048) continue;    /* en az 3 GB */
        /* acilis ortaminin bulundugu disk listelenmez */
        bool medium = false;
        int fd = open("/proc/mounts", O_RDONLY);
        if (fd >= 0) {
            static char mb[4096];
            long n = read(fd, mb, sizeof mb - 1);
            close(fd);
            if (n > 0) {
                mb[n] = 0;
                char pat[48];
                snprintf(pat, sizeof pat, "/dev/%s", d->name);
                for (char *l = mb; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
                    if (!strncmp(l, pat, strlen(pat)) && strstr(l, ORTAM)) medium = true;
            }
        }
        if (medium) continue;
        cand[ncand++] = i;
    }
    if (sel >= ncand) sel = -1;
    if (ncand == 1) sel = 0;
}

static bool fail(const char *m) {
    snprintf(err, sizeof err, "%s", m);
    if (in_fd >= 0) close(in_fd);
    if (out_fd >= 0) close(out_fd);
    in_fd = out_fd = -1;
    char *um[] = {"/usr/bin/umount", HEDEF, 0};
    run(um);
    char *um2[] = {"/usr/bin/umount", HEDEF_VERI, 0};
    run(um2);
    state = S_FAIL;
    return false;
}

static bool start_install(void) {
    struct lum_blkinfo *d = &devs[cand[sel]];
    snprintf(hedef_dev, sizeof hedef_dev, "/dev/%s", d->name);
    bool num = d->name[strlen(d->name) - 1] >= '0' && d->name[strlen(d->name) - 1] <= '9';
    snprintf(part1, sizeof part1, "%s%s1", hedef_dev, num ? "p" : "");
    snprintf(part2, sizeof part2, "%s%s2", hedef_dev, num ? "p" : "");
    uint64_t secs = d->sectors > 0xFFFFFFFFull ? 0xFFFFFFFFull : d->sectors;   /* MBR siniri: 2 TB */
    p1_size = 1024u * 2048u;                                    /* 1 GB */
    p2_start = p1_start + p1_size;
    p2_size = (uint32_t)(secs - p2_start);
    if (!buf) buf = malloc(4 << 20);
    if (!buf) return fail("Bellek yetersiz.");
    /* bolum tablosu: ilk 1 MB temizlenir, sonra MBR */
    memset(buf, 0, 2048 * 512);
    for (int i = 0; i < 2048; i += 256) if (bio(1, cand[sel], (uint64_t)i, 256, buf + (size_t)i * 512) < 0) return fail("Diske yazılamadı (yetki ya da disk hatası).");
    uint8_t *mbr = buf;
    uint8_t *e1 = mbr + 446, *e2 = mbr + 462;
    e1[0] = 0x80; e1[1] = 0xFE; e1[2] = 0xFF; e1[3] = 0xFF; e1[4] = 0xEF; e1[5] = 0xFE; e1[6] = 0xFF; e1[7] = 0xFF;
    memcpy(e1 + 8, &p1_start, 4); memcpy(e1 + 12, &p1_size, 4);
    e2[0] = 0x00; e2[1] = 0xFE; e2[2] = 0xFF; e2[3] = 0xFF; e2[4] = 0x83; e2[5] = 0xFE; e2[6] = 0xFF; e2[7] = 0xFF;
    memcpy(e2 + 8, &p2_start, 4); memcpy(e2 + 12, &p2_size, 4);
    uint32_t sig;
    getrandom(&sig, 4);
    memcpy(mbr + 440, &sig, 4);
    mbr[510] = 0x55; mbr[511] = 0xAA;
    if (bio(1, cand[sel], 0, 1, mbr) < 0) return fail("Bölüm tablosu yazılamadı.");
    /* eski dosya sistemi izleri: bolum baslarini sifirla */
    memset(buf, 0, 2048 * 512);
    bio(1, cand[sel], p1_start, 2048, buf);
    bio(1, cand[sel], p2_start, 2048, buf);
    char *rr[] = {"/usr/bin/blockdev", "--rereadpt", hedef_dev, 0};
    run(rr);
    sleep_ms(1500);                                             /* cekirdek yeni bolumleri olustursun */
    char *mk1[] = {"/sbin/mkdosfs", "-F", "32", "-n", "LUMANOV", part1, 0};
    if (run(mk1) != 0) return fail("FAT32 bölümü biçimlendirilemedi.");
    char *mk2[] = {"/sbin/mke2fs", "-q", "-L", "LUMANOV-VERI", part2, 0};
    if (run(mk2) != 0) return fail("Veri bölümü (ext2) biçimlendirilemedi.");
    mkdir("/mnt");
    mkdir(HEDEF);
    char *mt[] = {"/usr/bin/mount", "-t", "vfat", part1, HEDEF, 0};
    if (run(mt) != 0) return fail("Sistem bölümü bağlanamadı.");
    mkdir(HEDEF_VERI);
    char *mt2[] = {"/usr/bin/mount", "-t", "ext4", part2, HEDEF_VERI, 0};
    if (run(mt2) != 0) return fail("Veri bölümü bağlanamadı.");
    mkdir(HEDEF_VERI "/sistem");
    nfiles = 0; total_bytes = 0; done_bytes = 0; cur_file = 0; cur_off = 0;
    walk("");
    phase = 0;
    state = S_COPY;
    return true;
}

static bool copy_some(void) {
    uint64_t budget = 4 << 20;                                  /* adim basina en fazla 4 MB */
    while (budget && cur_file < nfiles) {
        char src2[256], dst[256];
        snprintf(src2, sizeof src2, ORTAM "/%s", flist[cur_file].path);
        /* sistem/usr/... -> veri bolumu, digerleri -> FAT sistem bolumu */
        if (!strncmp(flist[cur_file].path, "sistem/usr", 10)) snprintf(dst, sizeof dst, HEDEF_VERI "/%s", flist[cur_file].path);
        else snprintf(dst, sizeof dst, HEDEF "/%s", flist[cur_file].path);
        if (flist[cur_file].dir) { mkdir(dst); cur_file++; continue; }
        if (in_fd < 0) {
            in_fd = open(src2, O_RDONLY);
            out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC);
            if (in_fd < 0 || out_fd < 0) {
                char m[200];
                snprintf(m, sizeof m, "Dosya kopyalanamadı: %s", flist[cur_file].path);
                return fail(m);
            }
            cur_off = 0;
        }
        long n = read(in_fd, buf, budget < (4u << 20) ? budget : (4u << 20));
        if (n < 0) return fail("Okuma hatası (ortam).");
        if (n > 0 && write(out_fd, buf, (size_t)n) != n) return fail("Yazma hatası: hedef disk dolu olabilir.");
        cur_off += (uint64_t)n;
        done_bytes += (uint64_t)n;
        budget -= (uint64_t)n < budget ? (uint64_t)n : budget;
        if (n == 0) {
            close(in_fd); close(out_fd); in_fd = out_fd = -1;
            struct lum_stat st;                                 /* calistirma izni korunur (Firefox, kutuphaneler) */
            if (stat(src2, &st) == 0 && (st.mode & 0111)) chmod(dst, (int)(st.mode & 0777));
            cur_file++;
        }
    }
    return true;
}

static bool finish(void) {
    /* diskten acilis yapilandirmasi */
    static const char conf[] =
        "# LumanovOS - Limine onyukleyici (diske kurulu)\ntimeout: 2\ninterface_branding: LumanovOS\n\n"
        "/LumanovOS\n    protocol: linux\n    path: boot():/boot/vmlinuz\n    module_path: boot():/boot/initrd.img\n"
        "    cmdline: quiet lumanov.ortam=disk\n\n"
        "/LumanovOS (metin modu, kurtarma kabugu)\n    protocol: linux\n    path: boot():/boot/vmlinuz\n"
        "    module_path: boot():/boot/initrd.img\n    cmdline: lumanov.kabuk lumanov.ortam=disk\n";
    /* canli sistemin "console=" parametreleri (seri konsol) kurulu sisteme de gecsin */
    char ek[128] = "", cl[512];
    int cf = open("/proc/cmdline", O_RDONLY);
    long cn = cf >= 0 ? read(cf, cl, sizeof cl - 1) : 0;
    if (cf >= 0) close(cf);
    if (cn > 0) {
        cl[cn] = 0;
        for (char *tok = cl; *tok;) {
            char *end = tok;
            while (*end && *end != ' ' && *end != '\n') end++;
            size_t el = strlen(ek), tl = (size_t)(end - tok);
            if (!strncmp(tok, "console=", 8) && el + tl + 2 < sizeof ek) {
                memcpy(ek + el, tok, tl);
                ek[el + tl] = ' ';
                ek[el + tl + 1] = 0;
            }
            tok = *end ? end + 1 : end;
        }
    }
    static char conf2[sizeof conf + 256];
    char *dst = conf2;
    for (const char *src = conf; *src;) {
        if (!strncmp(src, "cmdline: ", 9)) { memcpy(dst, "cmdline: ", 9); dst += 9; src += 9; memcpy(dst, ek, strlen(ek)); dst += strlen(ek); }
        else *dst++ = *src++;
    }
    *dst = 0;
    int fd = open(HEDEF "/boot/limine/limine.conf", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return fail("Önyükleyici ayarı yazılamadı.");
    write(fd, conf2, strlen(conf2));
    close(fd);
    sync();
    char *um[] = {"/usr/bin/umount", HEDEF, 0};
    if (run(um) != 0) return fail("Sistem bölümü ayrılamadı.");
    char *um2[] = {"/usr/bin/umount", HEDEF_VERI, 0};
    run(um2);
    /* Limine BIOS kodu: MBR + MBR sonrasi bosluk (bolum tablosu korunur) */
    fd = open(ORTAM "/boot/limine/limine-bios-hdd.bin", O_RDONLY);
    if (fd < 0) return fail("limine-bios-hdd.bin bulunamadı.");
    long n = read(fd, buf + 512 * 1024, 512 * 1024);
    close(fd);
    if (n < 1024 || n > 512 * 1024) return fail("Limine BIOS imajı bozuk.");
    uint8_t *img = buf + 512 * 1024;
    uint8_t *mbr = buf;
    if (bio(0, cand[sel], 0, 1, mbr) < 0) return fail("MBR okunamadı.");
    uint8_t ts[6], tbl[70];
    memcpy(ts, mbr + 218, 6);
    memcpy(tbl, mbr + 440, 70);
    memcpy(mbr, img, 512);
    uint64_t loc = 512;
    memcpy(mbr + 0x1A4, &loc, 8);
    memcpy(mbr + 218, ts, 6);
    memcpy(mbr + 440, tbl, 70);
    mbr[510] = 0x55; mbr[511] = 0xAA;
    uint32_t s2 = (uint32_t)((n - 512 + 511) / 512);
    memset(buf + 512, 0, (size_t)s2 * 512);
    memcpy(buf + 512, img + 512, (size_t)(n - 512));
    if (bio(1, cand[sel], 1, s2, buf + 512) < 0) return fail("Önyükleyici yazılamadı.");
    if (bio(1, cand[sel], 0, 1, mbr) < 0) return fail("MBR yazılamadı.");
    return true;
}

static bool verify(void) {
    uint8_t sec[512];
    if (bio(0, cand[sel], 0, 1, sec) < 0 || sec[510] != 0x55 || sec[511] != 0xAA || sec[446 + 4] != 0xEF)
        return fail("Doğrulama: bölüm tablosu okunamadı.");
    return true;
}

static void step(void) {
    if (phase == 0) { if (!copy_some()) return; if (cur_file >= nfiles) phase = 1; }
    else if (phase == 1) { if (finish()) phase = 2; }
    else if (phase == 2) { if (verify()) state = S_DONE; }
}

static int percent(void) {
    if (state == S_DONE) return 100;
    if (phase == 0) return total_bytes ? (int)(done_bytes * 95 / total_bytes) : 0;
    return 95 + phase * 2;
}

static void confirm_text(char *t, size_t n) {
    snprintf(t, n, "1 GB sistem bölümü (FAT32) + %lu MB kalıcı veri bölümü (ext2) oluşturulacak.",
             (unsigned long)((devs[cand[sel]].sectors - 2048 - 1024 * 2048) / 2048));
}
static void copy_text(char *t, size_t n) {
    snprintf(t, n, phase == 0 ? "Sistem dosyaları kopyalanıyor (%lu / %lu MB)" :
                   phase == 1 ? "Önyükleyici yazılıyor" : "Doğrulanıyor",
             (unsigned long)(done_bytes >> 20), (unsigned long)(total_bytes >> 20));
}
#endif

/* ---------------------------------------------------------------- arayuz */
static rect_t btn_next(void)  { return rect_make(WIN_W - 160, WIN_H - 56, 136, 34); }
static rect_t btn_back(void)  { return rect_make(WIN_W - 310, WIN_H - 56, 136, 34); }
static rect_t row_rect(int i) { return rect_make(32, 150 + i * 58, WIN_W - 64, 50); }

static void heading(canvas_t *c, const char *t, const char *sub) {
    gfx_icon(c, 32, 28, 56, ICON_DISK);
    gfx_text_scaled(c, 104, 34, t, UI_TEXT, 2);
    if (sub) gfx_text(c, 104, 70, sub, UI_DIM);
}

static void para(canvas_t *c, int y, const char *s, uint32_t col) {
    /* basit satir kirma */
    char line[128];
    int x0 = 32, maxw = WIN_W - 64;
    while (*s) {
        int n = 0, last_sp = -1;
        while (s[n] && s[n] != '\n' && n < 127) {
            line[n] = s[n]; line[n + 1] = 0;
            if (s[n] == ' ') last_sp = n;
            if (gfx_text_width(line) > maxw && last_sp > 0) { n = last_sp; break; }
            n++;
        }
        line[n] = 0;
        gfx_text(c, x0, y, line, col);
        y += 22;
        s += n;
        while (*s == ' ' || *s == '\n') s++;
    }
}

static void draw(window_t *w) {
    canvas_t *c = &w->c;
    gfx_fill(c, 0, 0, w->w, w->h, UI_BG);
    gfx_fill(c, 0, WIN_H - 76, w->w, 1, UI_LINE);
    char t[160], sz[32];
    switch (state) {
    case S_DENIED:
        heading(c, "LumanovOS Kurulum", "Yetki yok");
        para(c, 130, "Kurulum yalnızca canlı modda (ISO / CD'den açılışta) ya da yönetici (root) olarak çalışır. "
                     "Bu sistem zaten diske kurulu görünüyor.", UI_TEXT);
        ui_button(c, btn_next(), "Kapat", true);
        break;
    case S_WELCOME:
        heading(c, "LumanovOS'a Hoş Geldin", "Sürüm " LUM_VERSION " - canlı sistem");
        para(c, 130, "Şu an LumanovOS'u RAM'den deniyorsun: yaptığın değişiklikler kapatınca kaybolur. "
                     "Kurulum, sistemi bilgisayarın (ya da sanal makinenin) sabit diskine kopyalar; "
                     "sonra ISO olmadan, kalıcı olarak açılır.", UI_TEXT);
#ifdef LUM_LINUX
        para(c, 250, "Gereken: en az 3 GB disk. 1 GB sistem bölümü, kalanı belgelerin ve ayarların için kalıcı alan olur.", UI_DIM);
#else
        para(c, 250, "Gereken: en az 512 MB disk. Disk ne kadar büyükse (16 GB'a kadar) o kadar boş yer kalır.", UI_DIM);
#endif
        if (src < 0) para(c, 300, "Canlı sistem diski bulunamadı: kurulum yapılamaz.", UI_RED);
        ui_button(c, btn_back(), "Denemeye Devam", false);
        ui_button(c, btn_next(), "Kur", true);
        break;
    case S_DISK:
        heading(c, "Disk Seç", "LumanovOS hangi diske kurulsun?");
        if (!ncand) para(c, 150, "Uygun disk bulunamadı. Sanal makineye en az 3 GB'lık boş bir disk ekleyip "
                                 "(SATA ya da IDE) sistemi yeniden başlat.", UI_RED);
        for (int i = 0; i < ncand && i < 3; i++) {
            struct lum_blkinfo *d = &devs[cand[i]];
            rect_t r = row_rect(i);
            ui_card(c, r);
            if (i == sel) gfx_round(c, r.x, r.y, r.w, r.h, 10, UI_SELECT);
            gfx_icon(c, r.x + 12, r.y + 9, 32, ICON_DISK);
            fmt_size(d->sectors, sz, sizeof sz);
            gfx_text_bold(c, r.x + 56, r.y + 8, d->name, i == sel ? UI_ONACCENT : UI_TEXT);
            snprintf(t, sizeof t, "%s  -  %s", d->model[0] ? d->model : "disk", sz);
            gfx_text(c, r.x + 56, r.y + 27, t, i == sel ? UI_ONACCENT : UI_DIM);
        }
        ui_button(c, btn_back(), "Geri", false);
        ui_button(c, btn_next(), "Devam", sel >= 0);
        break;
    case S_CONFIRM: {
        struct lum_blkinfo *d = &devs[cand[sel]];
        fmt_size(d->sectors, sz, sizeof sz);
        heading(c, "Onayla", "Bu işlem geri alınamaz");
        snprintf(t, sizeof t, "%s (%s, %s) diskindeki TÜM veriler silinecek ve LumanovOS kurulacak.",
                 d->name, d->model[0] ? d->model : "disk", sz);
        para(c, 140, t, UI_RED);
        confirm_text(t, sizeof t);
        para(c, 210, t, UI_DIM);
        ui_button(c, btn_back(), "Geri", false);
        ui_button(c, btn_next(), "Sil ve Kur", true);
        break;
    }
    case S_COPY:
        heading(c, "Kuruluyor…", devs[cand[sel]].name);
        copy_text(t, sizeof t);
        para(c, 150, t, UI_TEXT);
        ui_bar(c, rect_make(32, 190, WIN_W - 64, 10), percent(), UI_ACCENT);
        snprintf(t, sizeof t, "%%%d", percent());
        gfx_text(c, 32, 210, t, UI_DIM);
        para(c, 260, "Lütfen bilgisayarı kapatma.", UI_DIM);
        break;
    case S_DONE:
        heading(c, "Kurulum Tamamlandı", "LumanovOS diske kuruldu");
#ifdef LUM_LINUX
        para(c, 130, "Yeniden başlatmadan önce ISO'yu (sanal CD) ya da USB belleği çıkar. VirtualBox: Aygıtlar > "
                     "Optik Sürücüler > Diski sanal sürücüden çıkar. Ardından LumanovOS diskten açılır.", UI_TEXT);
#else
        para(c, 130, "Yeniden başlatmadan önce ISO'yu (sanal CD) çıkar. VirtualBox: Aygıtlar > Optik Sürücüler > "
                     "Diski sanal sürücüden çıkar. ISO takılı kalırsa sistem yine de diske kurulu LumanovOS'u açar.", UI_TEXT);
#endif
        para(c, 240, "İlk açılışta aynı kullanıcı ve parola geçerlidir; Sistem Ayarları > Kullanıcılar'dan değiştirebilirsin.", UI_DIM);
        ui_button(c, btn_back(), "Kapat", false);
        ui_button(c, btn_next(), "Yeniden Başlat", true);
        break;
    case S_FAIL:
        heading(c, "Kurulum Başarısız", 0);
        para(c, 130, err, UI_RED);
        para(c, 200, "Disk değiştirilmiş olabilir; tekrar denemek için Geri'ye bas.", UI_DIM);
        ui_button(c, btn_back(), "Kapat", false);
        ui_button(c, btn_next(), "Geri", true);
        break;
    }
    ui_flush(w);
}

int main(void) {
    window_t *w = ui_open("LumanovOS Kurulum", WIN_W, WIN_H);
    if (!w) return 1;
    scan();
    if (state != S_DENIED && src < 0 && getuid() != 0) {
        struct lum_fsinfo fi;
        if (fsinfo(&fi) == 0 && !fi.live) state = S_DENIED;
    }
    for (;;) {
        draw(w);
        struct gui_event e;
        int r = ui_event(w, &e, state == S_COPY ? 0 : -1);
        if (state == S_COPY) {
            step();
            if (r <= 0) continue;
        }
        if (r <= 0) continue;
        if (e.type == EV_CLOSE) { if (state == S_COPY) continue; break; }
        bool next = false, back = false;
        if (e.type == EV_MOUSE_DOWN) {
            next = ui_hit(btn_next(), e.x, e.y);
            back = ui_hit(btn_back(), e.x, e.y);
            if (state == S_DISK)
                for (int i = 0; i < ncand && i < 3; i++) if (ui_hit(row_rect(i), e.x, e.y)) sel = i;
        }
        if (e.type == EV_KEY && e.key == KEY_ENTER) next = true;
        if (e.type == EV_KEY && e.key == KEY_ESC) back = true;
        if (state == S_DISK && e.type == EV_KEY && e.key == KEY_DOWN && sel + 1 < ncand) sel++;
        if (state == S_DISK && e.type == EV_KEY && e.key == KEY_UP && sel > 0) sel--;
        switch (state) {
        case S_DENIED:  if (next) goto out; break;
        case S_WELCOME: if (back) goto out; if (next && src >= 0) { scan(); state = S_DISK; } break;
        case S_DISK:    if (back) state = S_WELCOME; else if (next && sel >= 0) state = S_CONFIRM; break;
        case S_CONFIRM: if (back) state = S_DISK; else if (next) start_install(); break;
        case S_DONE:    if (back) goto out; if (next) wm_ctl(WMCTL_POWEROFF, 1); break;
        case S_FAIL:    if (back) goto out; if (next) { scan(); state = S_DISK; } break;
        }
    }
out:
    ui_close(w);
    return 0;
}
