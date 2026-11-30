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
static struct super ssb;                /* kaynak superblok */
static char err[160];

/* kopyalama durumu */
static uint32_t cur_blk, new_total, part_sectors;
static uint8_t *buf;
static int phase;                       /* 0 bloklar, 1 ref tablosu, 2 superblok + MBR, 3 dogrulama */

static int bio(int write, int dev, uint64_t lba, uint32_t n, void *p) {
    struct lum_blkio io = {dev, n, lba, p};
    return blk_io(write, &io);
}

static void fmt_size(uint64_t sectors, char *out, size_t n) {
    uint64_t mb = sectors / 2048;
    if (mb >= 1024) snprintf(out, n, "%lu,%lu GB", mb / 1024, (mb % 1024) * 10 / 1024);
    else snprintf(out, n, "%lu MB", mb);
}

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
        para(c, 250, "Gereken: en az 512 MB disk. Disk ne kadar büyükse (16 GB'a kadar) o kadar boş yer kalır.", UI_DIM);
        if (src < 0) para(c, 300, "Canlı sistem diski bulunamadı: kurulum yapılamaz.", UI_RED);
        ui_button(c, btn_back(), "Denemeye Devam", false);
        ui_button(c, btn_next(), "Kur", true);
        break;
    case S_DISK:
        heading(c, "Disk Seç", "LumanovOS hangi diske kurulsun?");
        if (!ncand) para(c, 150, "Uygun disk bulunamadı. Sanal makineye en az 512 MB'lık boş bir disk ekleyip "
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
        uint64_t mb = (d->sectors - LUMFS_LBA) / 2048;
        if (mb > 16384) mb = 16384;
        snprintf(t, sizeof t, "Sistem bölümü: %lu MB (LumFS). Kopyalanacak: %lu MB.", mb, (uint64_t)ssb.hwm * 4096 / 1048576);
        para(c, 210, t, UI_DIM);
        ui_button(c, btn_back(), "Geri", false);
        ui_button(c, btn_next(), "Sil ve Kur", true);
        break;
    }
    case S_COPY:
        heading(c, "Kuruluyor…", devs[cand[sel]].name);
        snprintf(t, sizeof t, phase == 0 ? "Sistem dosyaları kopyalanıyor (%u / %u MB)" :
                              phase == 1 ? "Dosya sistemi diske göre büyütülüyor" :
                              phase == 2 ? "Önyükleyici yazılıyor" : "Doğrulanıyor",
                 cur_blk / 256, ssb.hwm / 256);
        para(c, 150, t, UI_TEXT);
        ui_bar(c, rect_make(32, 190, WIN_W - 64, 10), percent(), UI_ACCENT);
        snprintf(t, sizeof t, "%%%d", percent());
        gfx_text(c, 32, 210, t, UI_DIM);
        para(c, 260, "Lütfen bilgisayarı kapatma.", UI_DIM);
        break;
    case S_DONE:
        heading(c, "Kurulum Tamamlandı", "LumanovOS diske kuruldu");
        para(c, 130, "Yeniden başlatmadan önce ISO'yu (sanal CD) çıkar. VirtualBox: Aygıtlar > Optik Sürücüler > "
                     "Diski sanal sürücüden çıkar. ISO takılı kalırsa sistem yine de diske kurulu LumanovOS'u açar.", UI_TEXT);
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
