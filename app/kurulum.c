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
#define WIN_W 780
#define WIN_H 540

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

enum { S_WELCOME, S_REGION, S_DISK, S_USER, S_SUMMARY, S_COPY, S_DONE, S_FAIL, S_DENIED };
static int state;
static int lang;                        /* diller[] indeksi (sihirbaz dili + kurulu sistemin dili) */
static struct dil_bilgi diller[8];
static int ndil;
#ifdef LUM_LINUX
/* dil kodundan POSIX yerel ayari: tr -> tr_TR.UTF-8, en -> en_US.UTF-8, de -> de_DE.UTF-8 */
static const char *locale_of(const char *kod) {
    static char b[32];
    if (!strcmp(kod, "en")) return "en_US.UTF-8";
    char up[8];
    int k = 0;
    for (; kod[k] && k < 7; k++) up[k] = kod[k] >= 'a' && kod[k] <= 'z' ? (char)(kod[k] - 32) : kod[k];
    up[k] = 0;
    snprintf(b, sizeof b, "%s_%s.UTF-8", kod, up);
    return b;
}
#endif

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
    if (mb >= 1024) snprintf(out, n, _("%lu,%lu GB"), mb / 1024, (mb % 1024) * 10 / 1024);
    else snprintf(out, n, _("%lu MB"), mb);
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
    if (bio(0, src, 0, 8, sec) < 0) return fail(_("Kaynak okunamadı."));
    memcpy(&ssb, sec, sizeof ssb);
    uint64_t ps = d->sectors - LUMFS_LBA;
    if (ps > (uint64_t)MAX_BLOCKS * SPB) ps = (uint64_t)MAX_BLOCKS * SPB;
    part_sectors = (uint32_t)(ps / SPB * SPB);
    new_total = part_sectors / SPB;
    if (new_total < ssb.total_blocks) return fail(_("Hedef disk çok küçük."));
    buf = malloc(CHUNK * 4096);
    if (!buf) return fail(_("Bellek yetersiz."));
    /* eski MBR'yi sil: kurulum yarida kalirsa disk acilmaya calismasin */
    memset(buf, 0, 512);
    if (bio(1, cand[sel], 0, 1, buf) < 0) return fail(_("Diske yazılamadı (sektör 0)."));
    cur_blk = 1;                                       /* superblok en sonda */
    phase = 0;
    state = S_COPY;
    return true;
}

static bool write_reftable(void) {
    if (new_total == ssb.total_blocks) return true;
    uint32_t nrb = (new_total * 2 + 4095) / 4096;
    uint32_t nstart = new_total - nrb;
    if (nstart < ssb.hwm) return fail(_("Ref tablosu için yer yok."));
    uint16_t *refs = calloc((size_t)nrb * 4096, 1);
    if (!refs) return fail(_("Bellek yetersiz (ref tablosu)."));
    for (uint32_t i = 0; i < ssb.ref_blocks; i++)
        if (bio(0, src, (uint64_t)(ssb.ref_start + i) * SPB, SPB, (uint8_t *)refs + (size_t)i * 4096) < 0) {
            free(refs); return fail(_("Kaynak ref tablosu okunamadı."));
        }
    for (uint32_t b = ssb.total_blocks; b < new_total; b++) refs[b] = 0;
    for (uint32_t b = nstart; b < new_total; b++) refs[b] = 0xFFFF;      /* yeni tablonun kendisi */
    for (uint32_t i = 0; i < nrb; i += CHUNK) {
        uint32_t n = nrb - i < CHUNK ? nrb - i : CHUNK;
        if (bio(1, cand[sel], LUMFS_LBA + (uint64_t)(nstart + i) * SPB, n * SPB, (uint8_t *)refs + (size_t)i * 4096) < 0) {
            free(refs); return fail(_("Ref tablosu yazılamadı."));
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
    if (bio(0, src, 0, 8, sec) < 0) return fail(_("Kaynak süperblok okunamadı."));
    struct super nsb;
    memcpy(&nsb, sec, sizeof nsb);
    nsb.total_blocks = ssb.total_blocks; nsb.ref_start = ssb.ref_start; nsb.ref_blocks = ssb.ref_blocks;
    nsb.free_blocks = ssb.free_blocks;
    memcpy(sec, &nsb, sizeof nsb);
    if (bio(1, dev, LUMFS_LBA, 8, sec) < 0) return fail(_("Süperblok yazılamadı."));
    /* onyukleme alani */
    int fd = open("/sistem/onyukleme.bin", O_RDONLY);
    if (fd < 0) return fail("/sistem/onyukleme.bin bulunamadı.");
    uint8_t *boot = malloc(LUMFS_LBA * 512);
    long got = 0, r;
    while (boot && got < (long)LUMFS_LBA * 512 && (r = read(fd, boot + got, LUMFS_LBA * 512 - got)) > 0) got += r;
    close(fd);
    if (!boot || got != (long)LUMFS_LBA * 512 || boot[510] != 0x55 || boot[511] != 0xAA) { free(boot); return fail(_("Önyükleme dosyası bozuk.")); }
    uint8_t *p2 = boot + 446 + 16;                     /* 2. bolum: LumFS */
    uint32_t lba = LUMFS_LBA;
    memcpy(p2 + 8, &lba, 4);
    memcpy(p2 + 12, &part_sectors, 4);
    for (uint32_t s = 1; s < LUMFS_LBA; s += 2048) {
        uint32_t n = LUMFS_LBA - s < 2048 ? LUMFS_LBA - s : 2048;
        if (bio(1, dev, s, n, boot + (size_t)s * 512) < 0) { free(boot); return fail(_("Önyükleme alanı yazılamadı.")); }
    }
    if (bio(1, dev, 0, 1, boot) < 0) { free(boot); return fail(_("MBR yazılamadı.")); }   /* en son */
    free(boot);
    return true;
}

static bool verify(void) {
    uint8_t sec[4096];
    if (bio(0, cand[sel], 0, 1, sec) < 0 || sec[510] != 0x55 || sec[511] != 0xAA) return fail(_("Doğrulama: MBR okunamadı."));
    if (bio(0, cand[sel], LUMFS_LBA, 8, sec) < 0 || memcmp(sec, "LUMFS01", 7)) return fail(_("Doğrulama: dosya sistemi bulunamadı."));
    struct super v;
    memcpy(&v, sec, sizeof v);
    if (v.total_blocks != ssb.total_blocks) return fail(_("Doğrulama: boyut tutmuyor."));
    return true;
}

/* her cagrida bir parca is; arayuz bu arada guncellenir */
static void step(void) {
    if (phase == 0) {
        uint32_t n = ssb.hwm - cur_blk < CHUNK ? ssb.hwm - cur_blk : CHUNK;
        if (n == 0) { phase = 1; return; }
        if (bio(0, src, (uint64_t)cur_blk * SPB, n * SPB, buf) < 0) { fail(_("Kaynak okunamadı.")); return; }
        if (bio(1, cand[sel], LUMFS_LBA + (uint64_t)cur_blk * SPB, n * SPB, buf) < 0) { fail(_("Diske yazılamadı.")); return; }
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
    snprintf(t, n, _("Sistem bölümü: %lu MB (LumFS). Kopyalanacak: %lu MB."), mb, (uint64_t)ssb.hwm * 4096 / 1048576);
}
static void copy_text(char *t, size_t n) {
    snprintf(t, n, phase == 0 ? _("Sistem dosyaları kopyalanıyor (%u / %u MB)") :
                   phase == 1 ? _("Dosya sistemi diske göre büyütülüyor") :
                   phase == 2 ? _("Önyükleyici yazılıyor") : _("Doğrulanıyor"),
             cur_blk / 256, ssb.hwm / 256);
}
#else
/* ---------------------------------------------------------------- Linux tabani
 *  Disk duzeni (MBR):
 *    1. bolum  FAT32, ESP (0xEF, etkin), 512 MB - 2 GB: Limine, cekirdek, initrd
 *    2. bolum  ext4 "LUMANOV-VERI": sistem/lumanov.sfs (Debian kok sistemi), kok/ust (apt ile kurulanlar,
 *              /etc degisiklikleri: overlay ust katmani) ve /home
 *    3. bolum  (istege bagli) takas "LUMANOV-TAKAS", diskin sonunda
 *  Kaynak: acilis ortami (/media/sistem: CD ya da USB). Dosyalar parca parca kopyalanir.
 *  Secilen dil, bolge ve kullanici kurulu sistemin kalici /etc'sine (/veri/kok/ust/etc) ve
 *  /home'una (/veri/home) yazilir: ilk acilista hazirdir. */
#define ORTAM "/media/sistem"
#define HEDEF "/mnt/hedef"
#define HEDEF_VERI "/mnt/veri"              /* sistem/ ve ust katman ext4'e: overlayfs FAT'i kabul etmez */
static struct { char path[160]; uint64_t size; bool dir; } *flist;
static int nfiles, cur_file, phase;
static uint64_t total_bytes, done_bytes, cur_off;
static int in_fd = -1, out_fd = -1;
static uint32_t p1_start = 2048, p1_size, p2_start, p2_size, p3_start, p3_size;
static char hedef_dev[32], part1[40], part2[40], part3[40];
static uint8_t *buf;

/* kullanici secimleri */
static const int sys_mb_opts[] = {512, 1024, 2048};
static const int swap_mb_opts[] = {0, 1024, 2048, 4096};
static int sys_opt = 1, swap_opt = 1;
struct tz { const char *zone, *ad; int min; };
static const struct tz tzs[] = {
    {"Europe/Istanbul", N_("İstanbul (Türkiye)"), 180},
    {"Asia/Baku", N_("Bakü (Azerbaycan)"), 240},
    {"Asia/Tashkent", N_("Taşkent (Özbekistan)"), 300},
    {"Asia/Almaty", N_("Almatı (Kazakistan)"), 300},
    {"Asia/Bishkek", N_("Bişkek (Kırgızistan)"), 360},
    {"Asia/Ashgabat", N_("Aşkabat (Türkmenistan)"), 300},
    {"Europe/London", N_("Londra (Birleşik Krallık)"), 0},
    {"Europe/Berlin", N_("Berlin (Almanya)"), 60},
    {"Europe/Amsterdam", N_("Amsterdam (Hollanda)"), 60},
    {"Europe/Paris", N_("Paris (Fransa)"), 60},
    {"Europe/Athens", N_("Atina (Yunanistan)"), 120},
    {"Europe/Moscow", N_("Moskova (Rusya)"), 180},
    {"Asia/Dubai", N_("Dubai (BAE)"), 240},
    {"Asia/Tehran", N_("Tahran (İran)"), 210},
    {"Asia/Kolkata", N_("Yeni Delhi (Hindistan)"), 330},
    {"Asia/Shanghai", N_("Pekin (Çin)"), 480},
    {"Asia/Tokyo", N_("Tokyo (Japonya)"), 540},
    {"Australia/Sydney", N_("Sidney (Avustralya)"), 600},
    {"America/New_York", N_("New York (ABD Doğu)"), -300},
    {"America/Chicago", N_("Chicago (ABD Orta)"), -360},
    {"America/Los_Angeles", N_("Los Angeles (ABD Batı)"), -480},
    {"America/Sao_Paulo", N_("São Paulo (Brezilya)"), -180},
    {"Africa/Cairo", N_("Kahire (Mısır)"), 120},
    {"Etc/UTC", N_("UTC (Koordineli Evrensel Saat)"), 0},
};
#define NTZ ((int)(sizeof tzs / sizeof tzs[0]))
static int tz_sel, tz_scroll, kbd_us, clock24 = 1;
static ui_field_t f_full, f_user, f_pw, f_pw2, f_host;
static bool user_edited, host_edited, autologin;

static uint64_t sys_secs(void)  { return (uint64_t)sys_mb_opts[sys_opt] * 2048; }
static uint64_t swap_secs(void) { return (uint64_t)swap_mb_opts[swap_opt] * 2048; }
static uint64_t min_secs(void)  { return 2048 + sys_secs() + swap_secs() + (uint64_t)2048 * 2048; }   /* veri en az 2 GB */

static int run(char *const argv[]) {
    int pid = spawn(argv[0], argv, 0);
    return pid < 0 ? pid : wait(pid);
}

static void walk(const char *rel) {
    char full[256];
    snprintf(full, sizeof full, ORTAM "/%s", rel);
    struct lum_dirent e;
    static char names[512][64];
    int n = 0;
    uint32_t types[512];
    uint64_t sizes[512];
    for (int i = 0; n < 512 && readdir(full, i, &e) > 0; i++) {   /* once ad listesi: readdir ic ice bozulmasin */
        snprintf(names[n], 64, "%s", e.name);
        types[n] = e.type;
        sizes[n++] = e.size;
    }
    char (*mine)[64] = malloc((size_t)n * 64);
    if (!mine) return;
    memcpy(mine, names, (size_t)n * 64);
    for (int k = 0; k < n; k++) {
        if (nfiles % 256 == 0) flist = realloc(flist, (size_t)(nfiles + 256) * sizeof *flist);
        snprintf(flist[nfiles].path, sizeof flist[0].path, "%s%s%s", rel, rel[0] ? "/" : "", mine[k]);
        flist[nfiles].dir = types[k] == FT_DIR;
        flist[nfiles].size = sizes[k];
        if (!flist[nfiles].dir) total_bytes += sizes[k];
        nfiles++;
        if (types[k] == FT_DIR) { char sub[160]; snprintf(sub, sizeof sub, "%s", flist[nfiles - 1].path); walk(sub); }
    }
    free(mine);
}

static bool is_medium(const char *name) {
    static char mb[4096];
    int fd = open("/proc/mounts", O_RDONLY);
    if (fd < 0) return false;
    long n = read(fd, mb, sizeof mb - 1);
    close(fd);
    if (n <= 0) return false;
    mb[n] = 0;
    char pat[48];
    snprintf(pat, sizeof pat, "/dev/%s", name);
    for (char *l = mb; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
        if (!strncmp(l, pat, strlen(pat)) && strstr(l, ORTAM)) return true;
    return false;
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
        if (d->sectors < (uint64_t)8 * 1024 * 2048) continue;    /* en az 8 GB (sistem ~1 GB + uygulamalar) */
        if (is_medium(d->name)) continue;                        /* acilis ortaminin diski listelenmez */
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

static void mbr_entry(uint8_t *e, bool boot, uint8_t type, uint32_t start, uint32_t size) {
    e[0] = boot ? 0x80 : 0; e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF; e[4] = type; e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    memcpy(e + 8, &start, 4);
    memcpy(e + 12, &size, 4);
}

static bool start_install(void) {
    struct lum_blkinfo *d = &devs[cand[sel]];
    snprintf(hedef_dev, sizeof hedef_dev, "/dev/%s", d->name);
    bool num = d->name[strlen(d->name) - 1] >= '0' && d->name[strlen(d->name) - 1] <= '9';
    snprintf(part1, sizeof part1, "%s%s1", hedef_dev, num ? "p" : "");
    snprintf(part2, sizeof part2, "%s%s2", hedef_dev, num ? "p" : "");
    snprintf(part3, sizeof part3, "%s%s3", hedef_dev, num ? "p" : "");
    uint64_t secs = d->sectors > 0xFFFFFFFFull ? 0xFFFFFFFFull : d->sectors;   /* MBR siniri: 2 TB */
    p1_size = (uint32_t)sys_secs();
    p2_start = p1_start + p1_size;
    p3_size = (uint32_t)swap_secs();
    p3_start = p3_size ? (uint32_t)((secs - p3_size) & ~2047ull) : 0;   /* 1 MB hizali, diskin sonunda */
    p2_size = (p3_size ? p3_start : (uint32_t)secs) - p2_start;
    if (!buf) buf = malloc(4 << 20);
    if (!buf) return fail(_("Bellek yetersiz."));
    memset(buf, 0, 2048 * 512);                                 /* ilk 1 MB temizlenir, sonra MBR */
    for (int i = 0; i < 2048; i += 256)
        if (bio(1, cand[sel], (uint64_t)i, 256, buf + (size_t)i * 512) < 0)
            return fail(_("Diske yazılamadı (yetki ya da disk hatası)."));
    uint8_t *mbr = buf;
    mbr_entry(mbr + 446, true, 0xEF, p1_start, p1_size);
    mbr_entry(mbr + 462, false, 0x83, p2_start, p2_size);
    if (p3_size) mbr_entry(mbr + 478, false, 0x82, p3_start, p3_size);
    uint32_t sig;
    getrandom(&sig, 4);
    memcpy(mbr + 440, &sig, 4);
    mbr[510] = 0x55; mbr[511] = 0xAA;
    if (bio(1, cand[sel], 0, 1, mbr) < 0) return fail(_("Bölüm tablosu yazılamadı."));
    memset(buf, 0, 2048 * 512);                                 /* eski dosya sistemi izleri */
    bio(1, cand[sel], p1_start, 2048, buf);
    bio(1, cand[sel], p2_start, 2048, buf);
    if (p3_size) bio(1, cand[sel], p3_start, 2048, buf);
    char *rr[] = {"/usr/sbin/blockdev", "--rereadpt", hedef_dev, 0};
    run(rr);
    sleep_ms(1500);                                             /* cekirdek yeni bolumleri olustursun */
    char *mk1[] = {"/usr/sbin/mkfs.fat", "-F", "32", "-n", "LUMANOV", part1, 0};
    if (run(mk1) != 0) return fail(_("FAT32 bölümü biçimlendirilemedi."));
    char *mk2[] = {"/usr/sbin/mkfs.ext4", "-q", "-F", "-L", "LUMANOV-VERI", part2, 0};
    if (run(mk2) != 0) return fail(_("Veri bölümü (ext4) biçimlendirilemedi."));
    if (p3_size) {
        char *mk3[] = {"/usr/sbin/mkswap", "-L", "LUMANOV-TAKAS", part3, 0};
        if (run(mk3) != 0) return fail(_("Takas alanı hazırlanamadı."));
    }
    mkdir("/mnt");
    mkdir(HEDEF);
    char *mt[] = {"/usr/bin/mount", "-t", "vfat", part1, HEDEF, 0};
    if (run(mt) != 0) return fail(_("Sistem bölümü bağlanamadı."));
    mkdir(HEDEF_VERI);
    char *mt2[] = {"/usr/bin/mount", "-t", "ext4", part2, HEDEF_VERI, 0};
    if (run(mt2) != 0) return fail(_("Veri bölümü bağlanamadı."));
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
        /* sistem/ (Debian kok sistemi lumanov.sfs) -> veri bolumu (ext4), digerleri (cekirdek, Limine) -> FAT */
        if (!strncmp(flist[cur_file].path, "sistem", 6)) snprintf(dst, sizeof dst, HEDEF_VERI "/%s", flist[cur_file].path);
        else snprintf(dst, sizeof dst, HEDEF "/%s", flist[cur_file].path);
        if (flist[cur_file].dir) { mkdir(dst); cur_file++; continue; }
        if (in_fd < 0) {
            in_fd = open(src2, O_RDONLY);
            out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC);
            if (in_fd < 0 || out_fd < 0) {
                char m[200];
                snprintf(m, sizeof m, _("Dosya kopyalanamadı: %s"), flist[cur_file].path);
                return fail(m);
            }
            cur_off = 0;
        }
        long n = read(in_fd, buf, budget < (4u << 20) ? budget : (4u << 20));
        if (n < 0) return fail(_("Okuma hatası (ortam)."));
        if (n > 0 && write(out_fd, buf, (size_t)n) != n) return fail(_("Yazma hatası: hedef disk dolu olabilir."));
        cur_off += (uint64_t)n;
        done_bytes += (uint64_t)n;
        budget -= (uint64_t)n < budget ? (uint64_t)n : budget;
        if (n == 0) {
            close(in_fd); close(out_fd); in_fd = out_fd = -1;
            struct lum_stat st;                                 /* calistirma izni korunur */
            if (stat(src2, &st) == 0 && (st.mode & 0111)) chmod(dst, (int)(st.mode & 0777));
            cur_file++;
        }
    }
    return true;
}

/* ---- kurulu sistemin ayarlari: kalici /etc (etc-ust) ve /home */
static bool put_file(const char *path, const char *data, int mode, int uid, int gid) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return false;
    long w = write(fd, data, strlen(data));
    close(fd);
    chmod(path, mode);
    lx_chown_gid(path, uid, gid);
    return w == (long)strlen(data);
}

/* canli sistemin hesap dosyasini kurulu sisteme uyarla: canli "lumanov" kullanicisi cikar,
 * yeni kullanici eklenir ve yonetici gruplarina girer (Debian sistem hesaplari korunur) */
static const char *const user_groups_[] = {"sudo", "audio", "video", "plugdev", "netdev", "render", "input", "users", 0};
static bool in_groups(const char *g, size_t n) {
    for (int i = 0; user_groups_[i]; i++) if (strlen(user_groups_[i]) == n && !strncmp(user_groups_[i], g, n)) return true;
    return false;
}
static bool adapt_file(const char *src, const char *dst, int kind, const char *u, const char *extra, int mode, int gid) {
    /* kind: 0 passwd/shadow (satir eleme), 1 group, 2 gshadow (uye alani 4.) */
    static char in[32768], out[40960];
    int fd = open(src, O_RDONLY);
    if (fd < 0) return false;
    long n = read(fd, in, sizeof in - 1);
    close(fd);
    if (n <= 0) return false;
    in[n] = 0;
    size_t o = 0;
    for (char *l = in; l && *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        bool drop = !strncmp(l, "lumanov:", 8) || (!strncmp(l, u, strlen(u)) && l[strlen(u)] == ':');
        if (!drop && *l) {
            if (kind == 0) o += (size_t)snprintf(out + o, sizeof out - o, "%s\n", l);
            else {
                /* uye listesi: son alan; "lumanov" cikar, gerekirse yeni kullanici eklenir */
                char *last = strrchr(l, ':');
                size_t gl = (size_t)(strchr(l, ':') - l);
                o += (size_t)snprintf(out + o, sizeof out - o, "%.*s", (int)(last - l + 1), l);
                bool first = true;
                for (char *m = last + 1; *m;) {
                    char *c = strchr(m, ',');
                    size_t ml = c ? (size_t)(c - m) : strlen(m);
                    if (ml && !(ml == 7 && !strncmp(m, "lumanov", 7)) && !(ml == strlen(u) && !strncmp(m, u, ml))) {
                        o += (size_t)snprintf(out + o, sizeof out - o, "%s%.*s", first ? "" : ",", (int)ml, m);
                        first = false;
                    }
                    m = c ? c + 1 : m + ml;
                }
                if (in_groups(l, gl)) o += (size_t)snprintf(out + o, sizeof out - o, "%s%s", first ? "" : ",", u);
                o += (size_t)snprintf(out + o, sizeof out - o, "\n");
            }
        }
        if (o >= sizeof out - 256) return false;
        l = e ? e + 1 : 0;
    }
    o += (size_t)snprintf(out + o, sizeof out - o, "%s", extra);
    out[o] = 0;
    bool ok = put_file(dst, out, mode, 0, gid);
    memset(in, 0, sizeof in);
    memset(out, 0, sizeof out);
    return ok;
}

static bool write_config(void) {
    static char b[8192];
    const char *u = f_user.text, *full = f_full.text[0] ? f_full.text : f_user.text;
    /* kurulu sistemin kok dosya sistemi: lumanov.sfs (salt okunur) + /veri/kok/ust (degisiklikler, apt ile kurulanlar) */
    const char *E = HEDEF_VERI "/kok/ust/etc";
    char p[200];
    mkdir(HEDEF_VERI "/kok");
    mkdir(HEDEF_VERI "/kok/ust");
    mkdir(HEDEF_VERI "/kok/is");
    mkdir(E);
    chmod(E, 0755);
    mkdir(HEDEF_VERI "/home");
    /* hesaplar: root kilitli, yeni kullanici yonetici (sudo) ve standart gruplarda */
    snprintf(b, sizeof b, "%s:x:1000:1000:%s,,,:/home/%s:/bin/bash\n", u, full, u);
    snprintf(p, sizeof p, "%s/passwd", E);
    if (!adapt_file("/etc/passwd", p, 0, u, b, 0644, 0)) return fail(_("Kullanıcı hesabı yazılamadı."));
    snprintf(b, sizeof b, "%s:x:1000:\n", u);
    snprintf(p, sizeof p, "%s/group", E);
    if (!adapt_file("/etc/group", p, 1, u, b, 0644, 0)) return fail(_("Kullanıcı hesabı yazılamadı."));
    snprintf(b, sizeof b, "%s:!::\n", u);
    snprintf(p, sizeof p, "%s/gshadow", E);
    adapt_file("/etc/gshadow", p, 2, u, b, 0640, 42);
    char hash[160];
    if (user_hash_password(f_pw.text, hash, sizeof hash) < 0) return fail(_("Parola şifrelenemedi."));
    long days = (long)(time() / 86400);
    snprintf(b, sizeof b, "%s:%s:%ld:0:99999:7:::\n", u, hash, days);
    memset(hash, 0, sizeof hash);
    snprintf(p, sizeof p, "%s/shadow", E);
    if (!adapt_file("/etc/shadow", p, 0, u, b, 0640, 42)) { memset(b, 0, sizeof b); return fail(_("Parola yazılamadı.")); }
    memset(b, 0, sizeof b);
    mkdir(HEDEF_VERI "/kok/ust/etc/default");
    snprintf(b, sizeof b, "LANG=%s\n", locale_of(diller[lang].kod));
    snprintf(p, sizeof p, "%s/default/locale", E);
    put_file(p, b, 0644, 0, 0);
    {   /* saat dilimi: Debian /etc/localtime baglantisi */
        char zt[160];
        snprintf(zt, sizeof zt, "/usr/share/zoneinfo/%s", tzs[tz_sel].zone);
        snprintf(p, sizeof p, "%s/localtime", E);
        char *ln[] = {"/usr/bin/ln", "-sf", zt, p, 0};
        run(ln);
    }
    /* bilgisayar adi, dil, bolge, klavye */
    snprintf(b, sizeof b, "%s\n", f_host.text);
    snprintf(p, sizeof p, "%s/hostname", E);
    put_file(p, b, 0644, 0, 0);
    snprintf(b, sizeof b, "127.0.0.1\tlocalhost\n127.0.1.1\t%s\n::1\t\tlocalhost ip6-localhost ip6-loopback\n", f_host.text);
    snprintf(p, sizeof p, "%s/hosts", E);
    put_file(p, b, 0644, 0, 0);
    snprintf(b, sizeof b, "LANG=%s\n", locale_of(diller[lang].kod));
    snprintf(p, sizeof p, "%s/locale.conf", E);
    put_file(p, b, 0644, 0, 0);
    snprintf(b, sizeof b, "%s\n", tzs[tz_sel].zone);
    snprintf(p, sizeof p, "%s/timezone", E);
    put_file(p, b, 0644, 0, 0);
    snprintf(b, sizeof b, "dil=%s\nsaat_dilimi=%d\nklavye_us=%d\nsaat24=%d\nbilgisayar=%s\n%s%s%s", diller[lang].kod, tzs[tz_sel].min,
             kbd_us, clock24, f_host.text, autologin ? "otomatik_giris=" : "", autologin ? u : "", autologin ? "\n" : "");
    snprintf(p, sizeof p, "%s/sistem.conf", E);
    put_file(p, b, 0644, 0, 0);
    /* ev dizini: standart klasorler + hosgeldin belgesi */
    char home[160];
    snprintf(home, sizeof home, HEDEF_VERI "/home/%s", u);
    mkdir(home);
    static const char *sub[] = {N_("Belgeler"), N_("Resimler"), N_("Videolar"), N_("Masaüstü"), N_("İndirilenler"), ".cop"};
    for (unsigned i = 0; i < sizeof sub / sizeof sub[0]; i++) {
        snprintf(p, sizeof p, "%s/%s", home, sub[i]);
        mkdir(p);
        chmod(p, 0755);
        lx_chown_gid(p, 1000, 1000);
    }
    snprintf(p, sizeof p, "%s/hosgeldin.txt", home);
    clone("/home/lumanov/hosgeldin.txt", p);
    lx_chown_gid(p, 1000, 1000);
    /* uygulama varsayilanlari (VS Code: sistem pencere cercevesi, telemetri kapali) */
    static const char *const cfgd[] = {"/.config", "/.config/Code", "/.config/Code/User", 0};
    for (int i = 0; cfgd[i]; i++) {
        snprintf(p, sizeof p, "%s%s", home, cfgd[i]);
        mkdir(p);
        lx_chown_gid(p, 1000, 1000);
    }
    snprintf(p, sizeof p, "%s/.config/Code/User/settings.json", home);
    clone("/home/lumanov/.config/Code/User/settings.json", p);
    lx_chown_gid(p, 1000, 1000);
    snprintf(b, sizeof b, "duvarkagidi=1\nsaat24=%d\nklavye_us=%d\n", clock24, kbd_us);
    snprintf(p, sizeof p, "%s/.ayarlar", home);
    put_file(p, b, 0600, 1000, 1000);
    chmod(home, 0700);
    lx_chown_gid(home, 1000, 1000);
    return true;
}

static bool finish(void) {
    if (!write_config()) return false;
    /* diskten acilis yapilandirmasi */
    static const char conf[] =
        "# LumanovOS - Limine onyukleyici (diske kurulu)\n# menu icin acilirken (2 sn icinde) bir tusa bas\n"
        "timeout: 2\nquiet: yes\ninterface_branding: LumanovOS\n\n"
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
    if (fd < 0) return fail(_("Önyükleyici ayarı yazılamadı."));
    write(fd, conf2, strlen(conf2));
    close(fd);
    sync();
    char *um[] = {"/usr/bin/umount", HEDEF, 0};
    if (run(um) != 0) return fail(_("Sistem bölümü ayrılamadı."));
    char *um2[] = {"/usr/bin/umount", HEDEF_VERI, 0};
    run(um2);
    /* Limine BIOS kodu: MBR + MBR sonrasi bosluk (bolum tablosu korunur) */
    fd = open(ORTAM "/boot/limine/limine-bios-hdd.bin", O_RDONLY);
    if (fd < 0) return fail(_("limine-bios-hdd.bin bulunamadı."));
    long n = read(fd, buf + 512 * 1024, 512 * 1024);
    close(fd);
    if (n < 1024 || n > 512 * 1024) return fail(_("Limine BIOS imajı bozuk."));
    uint8_t *img = buf + 512 * 1024;
    uint8_t *mbr = buf;
    if (bio(0, cand[sel], 0, 1, mbr) < 0) return fail(_("MBR okunamadı."));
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
    if (bio(1, cand[sel], 1, s2, buf + 512) < 0) return fail(_("Önyükleyici yazılamadı."));
    if (bio(1, cand[sel], 0, 1, mbr) < 0) return fail(_("MBR yazılamadı."));
    return true;
}

static bool verify(void) {
    uint8_t sec[512];
    if (bio(0, cand[sel], 0, 1, sec) < 0 || sec[510] != 0x55 || sec[511] != 0xAA || sec[446 + 4] != 0xEF)
        return fail(_("Doğrulama: bölüm tablosu okunamadı."));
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

static void fmt_mb(int mb, char *o, size_t n);
static void confirm_text(char *t, size_t n) {
    uint64_t data_mb = (devs[cand[sel]].sectors - 2048 - sys_secs() - swap_secs()) / 2048;
    char a[16], b[16], c2[16];
    fmt_mb(sys_mb_opts[sys_opt], a, sizeof a);
    fmt_mb((int)(data_mb >= 1024 ? data_mb / 1024 * 1024 : data_mb), b, sizeof b);
    fmt_mb(swap_mb_opts[swap_opt], c2, sizeof c2);
    if (swap_mb_opts[swap_opt]) snprintf(t, n, _("%s sistem + %s veri + %s takas"), a, b, c2);
    else snprintf(t, n, _("%s sistem + %s veri, takas yok"), a, b);
}
static void copy_text(char *t, size_t n) {
    snprintf(t, n, phase == 0 ? _("Sistem dosyaları kopyalanıyor (%lu / %lu MB)") :
                   phase == 1 ? _("Ayarlar ve önyükleyici yazılıyor") : _("Doğrulanıyor"),
             (unsigned long)(done_bytes >> 20), (unsigned long)(total_bytes >> 20));
}
#endif

/* ================================================================ arayuz
 *  Solda adimlar, sagda icerik, altta Geri / Devam. */
#define SIDE 200
#define CX0 (SIDE + 28)
#define CW (WIN_W - SIDE - 56)

#ifdef LUM_LINUX
static const int steps[] = {S_WELCOME, S_REGION, S_DISK, S_USER, S_SUMMARY, S_COPY, S_DONE};
#else
static const int steps[] = {S_WELCOME, S_DISK, S_SUMMARY, S_COPY, S_DONE};
#endif
#define NSTEP ((int)(sizeof steps / sizeof steps[0]))
static const char *step_name(int s) {
    switch (s) {
    case S_WELCOME: return _("Hoş Geldin");
    case S_REGION:  return _("Dil ve Bölge");
    case S_DISK:    return _("Disk");
    case S_USER:    return _("Kullanıcı");
    case S_SUMMARY: return _("Özet");
    case S_COPY:    return _("Kurulum");
    default:        return _("Bitti");
    }
}
static int step_index(int s) {
    if (s == S_FAIL) s = S_COPY;
    for (int i = 0; i < NSTEP; i++) if (steps[i] == s) return i;
    return 0;
}

static rect_t btn_next(void)  { return rect_make(WIN_W - 160, WIN_H - 54, 136, 34); }
static rect_t btn_back(void)  { return rect_make(WIN_W - 306, WIN_H - 54, 136, 34); }
static rect_t disk_row(int i) { return rect_make(CX0, 118 + i * 56, CW, 48); }
#ifdef LUM_LINUX
static rect_t lang_card(int i) { int w = (CW - 12) / 3; return rect_make(CX0 + (i % 3) * (w + 6), 226 + (i / 3) * 76, w, 68); }
#endif

static void heading(canvas_t *c, const char *t, const char *sub) {
    gfx_text_scaled(c, CX0, 30, t, UI_TEXT, 2);
    if (sub) gfx_text(c, CX0, 66, sub, UI_DIM);
}

static int para(canvas_t *c, int x0, int y, int maxw, const char *s, uint32_t col) {
    char line[160];
    while (*s) {
        int n = 0, last_sp = -1;
        while (s[n] && s[n] != '\n' && n < 158) {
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
    return y;
}

static void draw_steps(canvas_t *c) {
    gfx_fill(c, 0, 0, SIDE, WIN_H, UI_SIDEBAR);
    gfx_fill(c, SIDE - 1, 0, 1, WIN_H, UI_LINE);
    gfx_icon(c, 24, 24, 40, ICON_ABOUT);
    gfx_text_bold(c, 74, 28, _("LumanovOS"), UI_TEXT);
    gfx_text(c, 74, 46, _("Kurulum"), UI_DIM);
    int cur = step_index(state);
    for (int i = 0; i < NSTEP; i++) {
        int y = 104 + i * 40;
        bool done = i < cur || state == S_DONE, now = i == cur && state != S_DONE;
        if (i < NSTEP - 1) gfx_fill(c, 35, y + 22, 2, 18, done ? UI_ACCENT : UI_LINE);
        gfx_circle(c, 36, y + 11, 11, done || now ? UI_ACCENT : UI_LINE);
        if (!done && !now) gfx_circle(c, 36, y + 11, 9, UI_SIDEBAR);
        char num[4];
        snprintf(num, sizeof num, "%d", i + 1);
        if (done) {                                     /* onay isareti */
            for (int k = 0; k < 4; k++) gfx_fill(c, 30 + k, y + 10 + k, 2, 2, RGB(255, 255, 255));
            for (int k = 0; k < 7; k++) gfx_fill(c, 33 + k, y + 13 - k, 2, 2, RGB(255, 255, 255));
        } else gfx_text_bold(c, 36 - gfx_text_width_bold(num) / 2, y + 3, num, now ? RGB(255, 255, 255) : UI_DIM);
        if (now) gfx_text_bold(c, 58, y + 3, step_name(steps[i]), UI_TEXT);
        else gfx_text(c, 58, y + 3, step_name(steps[i]), done ? UI_TEXT : UI_DIM);
    }
}

#ifdef LUM_LINUX
/* ---- metin alanlari */
static ui_field_t *focus_f;
static rect_t fld_rect[5];
static ui_field_t *fld_ptr[5];
static int nfld;

static void field(canvas_t *c, int x, int y, int w, const char *label, ui_field_t *f, bool secret, const char *hint) {
    gfx_text(c, x, y, label, UI_DIM);
    rect_t r = rect_make(x, y + 20, w, 32);
    bool foc = focus_f == f;
    gfx_round(c, r.x, r.y, r.w, r.h, 8, foc ? UI_ACCENT : UI_LINE);
    gfx_round(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 7, UI_WHITE);
    char shown[170];
    int k = 0;
    if (secret) for (int i = 0, n = utf8_len(f->text); i < n && k < 160; i++) k += utf8_encode(0x2022, shown + k);
    else k = snprintf(shown, sizeof shown, "%s", f->text);
    shown[k] = 0;
    rect_t o = c->clip;
    gfx_clip(c, rect_intersect(o, rect_make(r.x + 8, r.y, r.w - 16, r.h)));
    if (shown[0]) {
        int tw = gfx_text(c, r.x + 12, r.y + 8, shown, UI_TEXT);
        if (foc) gfx_fill(c, r.x + 13 + tw, r.y + 7, 1, 18, UI_ACCENT);
    } else {
        if (foc) gfx_fill(c, r.x + 12, r.y + 7, 1, 18, UI_ACCENT);
        gfx_text(c, r.x + 14, r.y + 8, hint, UI_DIM);
    }
    c->clip = o;
    if (nfld < 5) { fld_rect[nfld] = r; fld_ptr[nfld++] = f; }
}

/* ad soyaddan kullanici adi: "Ali Yılmaz" -> "ali" ; Turkce harfler sadelesir */
static void suggest_user(void) {
    if (user_edited) return;
    char out[32];
    int k = 0;
    for (const char *p = f_full.text; *p && k < 20;) {
        uint32_t cp = utf8_next(&p);
        if (cp == ' ' && k) break;
        char ch = 0;
        if (cp >= 'A' && cp <= 'Z') ch = (char)(cp + 32);
        else if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9' && k)) ch = (char)cp;
        else switch (cp) {
            case 0xE7: case 0xC7: ch = 'c'; break;   case 0x11F: case 0x11E: ch = 'g'; break;
            case 0x131: case 0x130: ch = 'i'; break; case 0xF6: case 0xD6: ch = 'o'; break;
            case 0x15F: case 0x15E: ch = 's'; break; case 0xFC: case 0xDC: ch = 'u'; break;
        }
        if (ch) out[k++] = ch;
    }
    out[k] = 0;
    snprintf(f_user.text, sizeof f_user.text, "%s", out);
    f_user.len = k;
    if (!host_edited) {
        snprintf(f_host.text, sizeof f_host.text, "%s-pc", k ? out : "lumanov");
        f_host.len = (int)strlen(f_host.text);
    }
}

static const char *user_error(void) {
    const char *u = f_user.text;
    if (!f_full.text[0]) return _("Adını yaz.");
    if (!u[0]) return _("Kullanıcı adı boş olamaz.");
    if (!(u[0] >= 'a' && u[0] <= 'z')) return _("Kullanıcı adı küçük harfle başlamalı.");
    for (const char *p = u; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return _("Kullanıcı adında yalnızca a-z, 0-9, - ve _ olabilir.");
    if (!strcmp(u, "root") || !strcmp(u, "nobody")) return _("Bu kullanıcı adı sisteme ayrılmış.");
    if (strchr(f_full.text, ':') || strchr(f_full.text, ',')) return _("Ad ':' ya da ',' içeremez.");
    if (strlen(f_pw.text) < 4) return _("Parola en az 4 karakter olmalı.");
    if (strcmp(f_pw.text, f_pw2.text)) return _("Parolalar eşleşmiyor.");
    if (!f_host.text[0]) return _("Bilgisayar adı boş olamaz.");
    for (const char *p = f_host.text; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-'))
            return _("Bilgisayar adında yalnızca a-z, 0-9 ve - olabilir.");
    return 0;
}

static rect_t tz_row(int i) { return rect_make(CX0, 118 + i * 30, CW, 28); }
#define TZ_ROWS 8
static rect_t kbd_rect(int i) { return rect_make(CX0 + i * (CW / 2 + 6), 400, CW / 2 - 6, 34); }
static rect_t opt_rect(int row, int i, int n) { int w = (CW - 160) / n; return rect_make(CX0 + 160 + i * w, 296 + row * 44, w - 6, 32); }
static rect_t check_rect(void) { return rect_make(CX0, 404, 22, 22); }

static void seg(canvas_t *c, rect_t r, const char *label, bool on) {
    gfx_round(c, r.x, r.y, r.w, r.h, 8, on ? UI_ACCENT : UI_LINE);
    gfx_round(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 7, on ? UI_ACCENT : UI_WHITE);
    gfx_text(c, r.x + (r.w - gfx_text_width(label)) / 2, r.y + (r.h - 16) / 2, label, on ? RGB(255, 255, 255) : UI_TEXT);
}

static void fmt_mb(int mb, char *o, size_t n) {
    if (!mb) snprintf(o, n, "%s", _("Yok"));
    else if (mb >= 1024) snprintf(o, n, _("%d GB"), mb / 1024);
    else snprintf(o, n, _("%d MB"), mb);
}

/* bolum duzeni cubugu */
static void layout_bar(canvas_t *c, int y) {
    if (sel < 0) return;
    uint64_t tot = devs[cand[sel]].sectors;
    rect_t r = rect_make(CX0, y, CW, 26);
    int w1 = (int)((uint64_t)r.w * sys_secs() / tot), w3 = (int)((uint64_t)r.w * swap_secs() / tot);
    if (w1 < 8) w1 = 8;
    if (swap_secs() && w3 < 8) w3 = 8;
    int w2 = r.w - w1 - w3;
    gfx_round(c, r.x, r.y, r.w, r.h, 6, UI_LINE);
    gfx_fill(c, r.x, r.y, w1, r.h, RGB(255, 149, 0));
    gfx_fill(c, r.x + w1, r.y, w2, r.h, UI_ACCENT);
    if (w3) gfx_fill(c, r.x + w1 + w2, r.y, w3, r.h, RGB(142, 142, 147));
    char a[24], b2[40];
    uint64_t data_mb = (tot - 2048 - sys_secs() - swap_secs()) / 2048;
    fmt_mb(sys_mb_opts[sys_opt], a, sizeof a);
    int ly = y + 34;
    gfx_round(c, r.x, ly + 3, 10, 10, 2, RGB(255, 149, 0));
    snprintf(b2, sizeof b2, "%s %s", _("Sistem"), a);
    gfx_text(c, r.x + 16, ly, b2, UI_DIM);
    gfx_round(c, r.x + 170, ly + 3, 10, 10, 2, UI_ACCENT);
    snprintf(b2, sizeof b2, _("%s %lu GB"), _("Veri ve ev"), (unsigned long)(data_mb / 1024));
    gfx_text(c, r.x + 186, ly, b2, UI_DIM);
    if (w3) {
        fmt_mb(swap_mb_opts[swap_opt], a, sizeof a);
        gfx_round(c, r.x + 370, ly + 3, 10, 10, 2, RGB(142, 142, 147));
        snprintf(b2, sizeof b2, "%s %s", _("Takas"), a);
        gfx_text(c, r.x + 386, ly, b2, UI_DIM);
    }
}
#endif

static char note[160];

static void draw(window_t *w) {
    canvas_t *c = &w->c;
    gfx_fill(c, 0, 0, w->w, w->h, UI_BG);
    draw_steps(c);
    gfx_fill(c, SIDE, WIN_H - 72, w->w - SIDE, 1, UI_LINE);
#ifdef LUM_LINUX
    nfld = 0;
#endif
    char t[200], sz[32];
    switch (state) {
    case S_DENIED:
        heading(c, _("LumanovOS Kurulum"), _("Yetki yok"));
        para(c, CX0, 120, CW, _("Kurulum yalnızca canlı modda (ISO / CD'den açılışta) ya da yönetici (root) olarak çalışır. "
                               "Bu sistem zaten diske kurulu görünüyor."), UI_TEXT);
        ui_button(c, btn_next(), _("Kapat"), true);
        break;
    case S_WELCOME:
        snprintf(t, sizeof t, _("Sürüm %s - canlı sistem"), LUM_VERSION);
        heading(c, _("LumanovOS'a Hoş Geldin"), t);
        para(c, CX0, 110, CW, _("Şu an LumanovOS'u RAM'den deniyorsun: değişiklikler kapatınca kaybolur. Kurulum, sistemi "
                               "bilgisayarın diskine kopyalar; sonra USB bellek ya da ISO olmadan, kalıcı olarak açılır."), UI_TEXT);
#ifdef LUM_LINUX
        gfx_text_bold(c, CX0, 204, _("Dil"), UI_TEXT);
        for (int i = 0; i < ndil && i < 6; i++) {          /* kurulu dil dosyalarindan (rootfs/usr/share/lumanov/dil) */
            rect_t r = lang_card(i);
            bool on = lang == i;
            gfx_round(c, r.x, r.y, r.w, r.h, 12, on ? UI_ACCENT : UI_LINE);
            gfx_round(c, r.x + 2, r.y + 2, r.w - 4, r.h - 4, 10, on ? gfx_mix(UI_WHITE, UI_ACCENT, 30) : UI_WHITE);
            gfx_text_scaled(c, r.x + 16, r.y + 12, diller[i].ad, UI_TEXT, 2);
            gfx_text(c, r.x + 16, r.y + 48, locale_of(diller[i].kod), UI_DIM);
        }
        para(c, CX0, 380, CW, _("Seçilen dil kurulum boyunca ve kurulu sistemde (masaüstü, uygulamalar, Brave) kullanılır; "
                               "sonra Sistem Ayarları > Genel'den değiştirilebilir."), UI_DIM);
#else
        para(c, CX0, 220, CW, _("Gereken: en az 512 MB disk. Disk ne kadar büyükse (16 GB'a kadar) o kadar boş yer kalır."), UI_DIM);
#endif
        if (src < 0) para(c, CX0, 400, CW, _("Canlı sistem ortamı bulunamadı: kurulum yapılamaz."), UI_RED);
        ui_button(c, btn_back(), _("Denemeye Devam"), false);
        ui_button(c, btn_next(), _("Devam"), src >= 0);
        break;
#ifdef LUM_LINUX
    case S_REGION: {
        heading(c, _("Bölge ve Klavye"), _("Saat dilimini ve klavye düzenini seç"));
        gfx_text_bold(c, CX0, 96, _("Saat dilimi"), UI_TEXT);
        ui_card(c, rect_make(CX0 - 4, 114, CW + 8, TZ_ROWS * 30 + 6));
        for (int i = 0; i < TZ_ROWS && tz_scroll + i < NTZ; i++) {
            int k = tz_scroll + i;
            rect_t r = tz_row(i);
            if (k == tz_sel) gfx_round(c, r.x, r.y, r.w, r.h, 6, UI_ACCENT);
            uint32_t col = k == tz_sel ? RGB(255, 255, 255) : UI_TEXT;
            gfx_text(c, r.x + 12, r.y + 6, _(tzs[k].ad), col);
            int m = tzs[k].min, am = m < 0 ? -m : m;
            snprintf(t, sizeof t, "UTC%c%02d:%02d", m < 0 ? '-' : '+', am / 60, am % 60);
            gfx_text(c, r.x + r.w - gfx_text_width(t) - 12, r.y + 6, t, k == tz_sel ? RGB(255, 255, 255) : UI_DIM);
        }
        if (NTZ > TZ_ROWS) {
            int bh = TZ_ROWS * 30 * TZ_ROWS / NTZ, by = 118 + (TZ_ROWS * 30 - bh) * tz_scroll / (NTZ - TZ_ROWS);
            gfx_round(c, CX0 + CW - 2, by, 4, bh, 2, UI_LINE);
        }
        gfx_text_bold(c, CX0, 376, _("Klavye düzeni"), UI_TEXT);
        seg(c, kbd_rect(0), _("Türkçe Q"), !kbd_us);
        seg(c, kbd_rect(1), _("İngilizce (ABD)"), kbd_us);
        ui_button(c, btn_back(), _("Geri"), false);
        ui_button(c, btn_next(), _("Devam"), true);
        break;
    }
#endif
    case S_DISK:
        heading(c, _("Disk"), _("LumanovOS hangi diske kurulsun?"));
        if (!ncand) para(c, CX0, 120, CW, _("Uygun disk bulunamadı. En az 8 GB'lık bir disk takıp (sanal makinede SATA ya da IDE disk ekleyip) yeniden dene."), UI_RED);
        for (int i = 0; i < ncand && i < 3; i++) {
            struct lum_blkinfo *d = &devs[cand[i]];
            rect_t r = disk_row(i);
            gfx_round(c, r.x, r.y, r.w, r.h, 10, i == sel ? UI_ACCENT : UI_LINE);
            gfx_round(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 9, i == sel ? UI_SELECT : UI_WHITE);
            gfx_icon(c, r.x + 12, r.y + 8, 32, ICON_DISK);
            fmt_size(d->sectors, sz, sizeof sz);
            snprintf(t, sizeof t, "%s  —  %s", d->model[0] ? d->model : "disk", sz);
            gfx_text_bold(c, r.x + 56, r.y + 7, t, UI_TEXT);
            snprintf(t, sizeof t, "/dev/%s", d->name);
            gfx_text(c, r.x + 56, r.y + 26, t, UI_DIM);
        }
#ifdef LUM_LINUX
        if (sel >= 0) {
            gfx_text(c, CX0, 303, _("Sistem bölümü"), UI_TEXT);
            for (int i = 0; i < 3; i++) { fmt_mb(sys_mb_opts[i], sz, sizeof sz); seg(c, opt_rect(0, i, 3), sz, sys_opt == i); }
            gfx_text(c, CX0, 347, _("Takas alanı"), UI_TEXT);
            for (int i = 0; i < 4; i++) { fmt_mb(swap_mb_opts[i], sz, sizeof sz); seg(c, opt_rect(1, i, 4), sz, swap_opt == i); }
            layout_bar(c, 392);
            if (devs[cand[sel]].sectors < min_secs())
                para(c, CX0, 448, CW, _("Bu seçimlerle disk küçük kalıyor: takası azalt."), UI_RED);
            else para(c, CX0, 448, CW, _("Seçilen diskin tamamı silinir. Takas, bellek dolunca yardımcı olur; 2 GB RAM'de 1-2 GB önerilir."), UI_DIM);
        }
#endif
        ui_button(c, btn_back(), _("Geri"), false);
        ui_button(c, btn_next(), _("Devam"), sel >= 0);
        break;
#ifdef LUM_LINUX
    case S_USER:
        if (!focus_f) focus_f = &f_full;                /* klavyeyle hemen yazmaya baslanabilsin */
        heading(c, _("Kullanıcı Hesabı"), _("Bu bilgisayarı kullanacak yönetici hesabını oluştur"));
        field(c, CX0, 96, CW / 2 - 8, _("Adın ve soyadın"), &f_full, false, _("örn: Ali Yılmaz"));
        field(c, CX0 + CW / 2 + 8, 96, CW / 2 - 8, _("Kullanıcı adı"), &f_user, false, "ali");
        field(c, CX0, 166, CW / 2 - 8, _("Parola"), &f_pw, true, _("en az 4 karakter"));
        field(c, CX0 + CW / 2 + 8, 166, CW / 2 - 8, _("Parola (tekrar)"), &f_pw2, true, "");
        field(c, CX0, 236, CW / 2 - 8, _("Bilgisayar adı"), &f_host, false, "ali-pc");
        {
            rect_t cb = check_rect();
            gfx_round(c, cb.x, cb.y, cb.w, cb.h, 5, autologin ? UI_ACCENT : UI_LINE);
            gfx_round(c, cb.x + 1, cb.y + 1, cb.w - 2, cb.h - 2, 4, autologin ? UI_ACCENT : UI_WHITE);
            if (autologin) {
                for (int k = 0; k < 4; k++) gfx_fill(c, cb.x + 5 + k, cb.y + 10 + k, 2, 2, RGB(255, 255, 255));
                for (int k = 0; k < 8; k++) gfx_fill(c, cb.x + 8 + k, cb.y + 13 - k, 2, 2, RGB(255, 255, 255));
            }
            gfx_text(c, cb.x + 32, cb.y + 2, _("Parola sormadan otomatik giriş yap"), UI_TEXT);
        }
        para(c, CX0, 312, CW, _("Bu hesap yönetici olur (sudo grubu): sistem ayarlarını değiştirebilir, Terminal'de sudo kullanabilir. "
                               "root hesabı kapalı kalır; gerekirse sonra Ayarlar > Kullanıcılar'dan açılır."), UI_DIM);
        if (note[0]) para(c, CX0, 440, CW, note, UI_RED);
        ui_button(c, btn_back(), _("Geri"), false);
        ui_button(c, btn_next(), _("Devam"), !user_error());
        break;
#endif
    case S_SUMMARY: {
        struct lum_blkinfo *d = &devs[cand[sel]];
        fmt_size(d->sectors, sz, sizeof sz);
        heading(c, _("Özet"), _("Kurulumdan önce son kez kontrol et"));
        int y = 104;
        ui_card(c, rect_make(CX0 - 4, y - 8, CW + 8, 232));
        static const char *lbl[] = {N_("Disk"), N_("Bölümler"), N_("Dil"), N_("Saat dilimi"), N_("Klavye"), N_("Kullanıcı"), N_("Bilgisayar")};
        char val[7][160];
        snprintf(val[0], 160, _("%s (%s, /dev/%s)"), d->model[0] ? d->model : "disk", sz, d->name);
        confirm_text(val[1], 160);
        int nrow = 2;
#ifdef LUM_LINUX
        snprintf(val[2], 160, "%s (%s)", diller[lang].ad, locale_of(diller[lang].kod));
        snprintf(val[3], 160, "%s", _(tzs[tz_sel].ad));
        snprintf(val[4], 160, "%s", kbd_us ? _("İngilizce (ABD)") : _("Türkçe Q"));
        snprintf(val[5], 160, "%s (@%s)%s", f_full.text, f_user.text, autologin ? _(", otomatik giriş") : "");
        snprintf(val[6], 160, "%s", f_host.text);
        nrow = 7;
#endif
        for (int i = 0; i < nrow; i++) {
            gfx_text(c, CX0 + 8, y + i * 31, _(lbl[i]), UI_DIM);
            ui_text_clip(c, CX0 + 130, y + i * 31, CW - 140, val[i], UI_TEXT);
        }
        snprintf(t, sizeof t, _("%s diskindeki TÜM veriler silinecek. Bu işlem geri alınamaz."),
                 d->model[0] ? d->model : d->name);
        para(c, CX0, 352, CW, t, UI_RED);
        ui_button(c, btn_back(), _("Geri"), false);
        ui_button(c, btn_next(), _("Sil ve Kur"), true);
        break;
    }
    case S_COPY: {
        heading(c, _("Kuruluyor…"), devs[cand[sel]].name);
        copy_text(t, sizeof t);
        para(c, CX0, 120, CW, t, UI_TEXT);
        ui_bar(c, rect_make(CX0, 156, CW, 10), percent(), UI_ACCENT);
        snprintf(t, sizeof t, "%%%d", percent());
        gfx_text(c, CX0, 176, t, UI_DIM);
        static const char *tips[] = {
            N_("İpucu: Dock'taki renkli ızgara (ya da Alt+A) tüm uygulamaları gösterir."),
            N_("İpucu: Alt+Boşluk ile uygulama arayabilirsin."),
            N_("İpucu: Dosyalar'da Ctrl+C / Ctrl+V ile pencereler arasında kopyalayabilirsin."),
            N_("İpucu: Terminal'de yönetici işleri için 'sudo komut' kullan."),
            N_("İpucu: Sistem Ayarları > Ekran'dan çözünürlüğü anında değiştirebilirsin."),
        };
        int ti = (int)(uptime_ms() / 6000 % 5);
        ui_card(c, rect_make(CX0 - 4, 236, CW + 8, 64));
        para(c, CX0 + 10, 252, CW - 20, _(tips[ti]), UI_TEXT);
        para(c, CX0, 330, CW, _("Lütfen bilgisayarı kapatma."), UI_DIM);
        break;
    }
    case S_DONE:
        heading(c, _("Kurulum Tamamlandı"), _("LumanovOS diske kuruldu"));
#ifdef LUM_LINUX
        para(c, CX0, 110, CW, _("Yeniden başlatmadan önce USB belleği ya da ISO'yu (sanal CD) çıkar. VirtualBox: Aygıtlar > "
                               "Optik Sürücüler > Diski sanal sürücüden çıkar."), UI_TEXT);
        snprintf(t, sizeof t, _("İlk açılışta '%s' kullanıcısı ve belirlediğin parolayla giriş yap."), f_user.text);
        para(c, CX0, 200, CW, t, UI_DIM);
#else
        para(c, CX0, 110, CW, _("Yeniden başlatmadan önce ISO'yu (sanal CD) çıkar. ISO takılı kalırsa sistem yine de diske kurulu LumanovOS'u açar."), UI_TEXT);
#endif
        ui_button(c, btn_back(), _("Kapat"), false);
        ui_button(c, btn_next(), _("Yeniden Başlat"), true);
        break;
    case S_FAIL:
        heading(c, _("Kurulum Başarısız"), 0);
        para(c, CX0, 110, CW, err, UI_RED);
        para(c, CX0, 180, CW, _("Disk değiştirilmiş olabilir; tekrar denemek için Geri'ye bas."), UI_DIM);
        ui_button(c, btn_back(), _("Kapat"), false);
        ui_button(c, btn_next(), _("Geri"), true);
        break;
    }
    ui_flush(w);
}

/* ---------------------------------------------------------------- olaylar */
static int next_state(int s) {
    for (int i = 0; i < NSTEP - 1; i++) if (steps[i] == s) return steps[i + 1];
    return s;
}
static int prev_state(int s) {
    for (int i = 1; i < NSTEP; i++) if (steps[i] == s) return steps[i - 1];
    return s;
}

static bool can_next(void) {
    switch (state) {
    case S_WELCOME: return src >= 0;
    case S_DISK:
#ifdef LUM_LINUX
        return sel >= 0 && devs[cand[sel]].sectors >= min_secs();
#else
        return sel >= 0;
#endif
#ifdef LUM_LINUX
    case S_USER: {
        const char *e = user_error();
        snprintf(note, sizeof note, "%s", e ? e : "");
        return !e;
    }
#endif
    default: return true;
    }
}

int main(void) {
    ndil = dil_listesi(diller, 8);
    for (int i = 0; i < ndil; i++) if (!strcmp(diller[i].kod, dil_kodu())) lang = i;
    window_t *w = ui_open(_("LumanovOS Kurulum"), WIN_W, WIN_H);
    if (!w) return 1;
    scan();
    if (state != S_DENIED && src < 0 && getuid() != 0) {
        struct lum_fsinfo fi;
        if (fsinfo(&fi) == 0 && !fi.live) state = S_DENIED;
    }
#ifdef LUM_LINUX
    snprintf(f_host.text, sizeof f_host.text, "lumanov-pc");
    f_host.len = (int)strlen(f_host.text);
#endif
    for (;;) {
        draw(w);
        struct gui_event e;
        int r = ui_event(w, &e, state == S_COPY ? 0 : 1000);
        if (state == S_COPY) { step(); if (r <= 0) continue; }
        if (r <= 0) continue;
        if (e.type == EV_CLOSE) { if (state == S_COPY) continue; break; }
        bool next = false, back = false;
        if (e.type == EV_MOUSE_DOWN) {
            next = ui_hit(btn_next(), e.x, e.y);
            back = ui_hit(btn_back(), e.x, e.y);
            if (state == S_DISK)
                for (int i = 0; i < ncand && i < 3; i++) if (ui_hit(disk_row(i), e.x, e.y)) sel = i;
#ifdef LUM_LINUX
            if (state == S_WELCOME)
                for (int i = 0; i < ndil && i < 6; i++) if (ui_hit(lang_card(i), e.x, e.y)) { lang = i; dil_yukle(diller[i].kod); ui_title(w, _("LumanovOS Kurulum")); }
            if (state == S_REGION) {
                for (int i = 0; i < TZ_ROWS; i++) if (ui_hit(tz_row(i), e.x, e.y) && tz_scroll + i < NTZ) tz_sel = tz_scroll + i;
                for (int i = 0; i < 2; i++) if (ui_hit(kbd_rect(i), e.x, e.y)) kbd_us = i;
            }
            if (state == S_DISK && sel >= 0) {
                for (int i = 0; i < 3; i++) if (ui_hit(opt_rect(0, i, 3), e.x, e.y)) sys_opt = i;
                for (int i = 0; i < 4; i++) if (ui_hit(opt_rect(1, i, 4), e.x, e.y)) swap_opt = i;
            }
            if (state == S_USER) {
                focus_f = 0;
                for (int i = 0; i < nfld; i++) if (ui_hit(fld_rect[i], e.x, e.y)) focus_f = fld_ptr[i];
                if (ui_hit(rect_make(check_rect().x, check_rect().y, 360, 22), e.x, e.y)) autologin = !autologin;
            }
#endif
        }
#ifdef LUM_LINUX
        if (e.type == EV_SCROLL && state == S_REGION) {
            tz_scroll += e.y;
            if (tz_scroll > NTZ - TZ_ROWS) tz_scroll = NTZ - TZ_ROWS;
            if (tz_scroll < 0) tz_scroll = 0;
        }
        if (e.type == EV_KEY && state == S_USER && focus_f && e.key != KEY_ENTER && e.key != KEY_ESC) {
            if (e.key == KEY_TAB) {                     /* sonraki alan */
                for (int i = 0; i < nfld; i++) if (fld_ptr[i] == focus_f) { focus_f = fld_ptr[(i + 1) % nfld]; break; }
                continue;
            }
            if (ui_field_key(focus_f, &e)) {
                if (focus_f == &f_full) suggest_user();
                if (focus_f == &f_user) user_edited = true;
                if (focus_f == &f_host) host_edited = true;
                note[0] = 0;
            }
            continue;
        }
        if (e.type == EV_KEY && state == S_REGION) {
            if (e.key == KEY_DOWN && tz_sel + 1 < NTZ) tz_sel++;
            if (e.key == KEY_UP && tz_sel > 0) tz_sel--;
            if (tz_sel < tz_scroll) tz_scroll = tz_sel;
            if (tz_sel >= tz_scroll + TZ_ROWS) tz_scroll = tz_sel - TZ_ROWS + 1;
        }
#endif
        if (e.type == EV_KEY && e.key == KEY_ENTER) next = true;
        if (e.type == EV_KEY && e.key == KEY_ESC) back = true;
        if (state == S_DISK && e.type == EV_KEY && e.key == KEY_DOWN && sel + 1 < ncand) sel++;
        if (state == S_DISK && e.type == EV_KEY && e.key == KEY_UP && sel > 0) sel--;
        switch (state) {
        case S_DENIED:  if (next) goto out; break;
        case S_WELCOME: if (back) goto out; if (next && can_next()) { scan(); state = next_state(state); } break;
        case S_SUMMARY: if (back) state = prev_state(state); else if (next) start_install(); break;
        case S_DONE:    if (back) goto out; if (next) wm_ctl(WMCTL_POWEROFF, 1); break;
        case S_FAIL:    if (back) goto out; if (next) { scan(); state = S_DISK; } break;
        case S_COPY:    break;
        default:
            if (back) { state = prev_state(state); note[0] = 0; }
            else if (next && can_next()) state = next_state(state);
            break;
        }
    }
out:
    ui_close(w);
    return 0;
}
