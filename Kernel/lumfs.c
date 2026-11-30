/* =============================================================================
 *  LumFS - LumanovOS dosya sistemi (APFS benzeri copy-on-write klonlama)
 *
 *  Disk duzeni (blok = 4 KB):
 *    [0] superblock | [ref tablosu] | [inode tablosu] | [veri bloklari...]
 *
 *  Her blogun 16-bit bir referans sayaci vardir (0 = bos). Bu sayede:
 *    - KOPYALA (cp): yeni inode olusur, ayni veri bloklarini gosterir,
 *      sayaclar +1 olur. Veri kopyalanmaz -> aninda biter, yer kaplamaz.
 *    - TASI (mv): sadece dizin girdisi yer degistirir; inode ve veri ayni.
 *    - YAZ: paylasilan (ref > 1) bir bloga yazilacaksa once o blok
 *      kopyalanir (copy-on-write), sadece degisen bloklar ayrisir.
 *    - Dolayli (indirect) bloklar da tembel paylasilir: bir tablo kopyalanirken
 *      icindeki cocuklarin sayaci artirilir (btrfs tarzi).
 *
 *  Inode: 12 dogrudan + 1 dolayli + 1 cift dolayli blok (maks ~4 GB dosya).
 *  Dizin: 64 byte'lik girdilerden olusan bir dosya.
 * ============================================================================= */
#include "fs.h"
#include "blk.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"

#define BS          4096
#define SPB         (BS / 512)
#define NDIRECT     12
#define PER_BLOCK   (BS / 4)
#define REF_MAX     0xFFFE
#define NAME_MAX    LUM_NAME_MAX
#define PATH_MAX_FS LUM_PATH_MAX

struct super {
    char     magic[8];
    uint32_t version, block_size, total_blocks;
    uint32_t ref_start, ref_blocks;
    uint32_t inode_start, inode_blocks, inode_count;
    uint32_t data_start, root_inode;
    uint32_t free_blocks, free_inodes;
    char     label[32];
    uint32_t hwm;               /* kullanilmis en yuksek blok + 1 (stage2 sadece bu kadarini RAM'e okur) */
} __attribute__((packed));

struct dinode {
    uint16_t type, flags;
    uint32_t links;
    uint64_t size, ctime, mtime;
    uint32_t direct[NDIRECT];
    uint32_t indirect, dindirect;
    uint16_t uid, mode;         /* sahibi, izinler (0 = eski imaj: root 0755) */
    uint8_t  pad[36];
};
_Static_assert(sizeof(struct dinode) == 128, "inode 128 byte olmali");

struct ddirent {
    uint32_t ino;
    uint8_t  type;
    uint8_t  name_len;
    char     name[58];
} __attribute__((packed));
_Static_assert(sizeof(struct ddirent) == 64, "dizin girdisi 64 byte olmali");

#define IPB (BS / sizeof(struct dinode))
#define DPB (BS / sizeof(struct ddirent))

static struct blkdev *dev;
static struct super sb;
static uint16_t *refs;
static uint8_t *ref_dirty;
static bool sb_dirty;
static bool mounted;
static uint32_t alloc_hint;
static uint8_t ibuf[BS];

/* ---------------- blok onbellegi (write-through, LRU) ---------------- */
#define CACHE_N 64
static struct { uint32_t blk; bool valid; uint64_t stamp; uint8_t *data; } cache[CACHE_N];
static uint64_t cache_clock;

static int cache_find(uint32_t b) {
    for (int i = 0; i < CACHE_N; i++) if (cache[i].valid && cache[i].blk == b) return i;
    return -1;
}

static int cache_victim(void) {
    int v = 0;
    for (int i = 0; i < CACHE_N; i++) {
        if (!cache[i].valid) return i;
        if (cache[i].stamp < cache[v].stamp) v = i;
    }
    return v;
}

static int bread(uint32_t b, void *buf) {
    int i = cache_find(b);
    if (i < 0) {
        i = cache_victim();
        cache[i].valid = false;
        if (blk_read(dev, (uint64_t)b * SPB, SPB, cache[i].data) < 0) return -E_IO;
        cache[i].blk = b;
        cache[i].valid = true;
    }
    cache[i].stamp = ++cache_clock;
    memcpy(buf, cache[i].data, BS);
    return 0;
}

static int bwrite(uint32_t b, const void *buf) {
    if (blk_write(dev, (uint64_t)b * SPB, SPB, buf) < 0) return -E_IO;
    int i = cache_find(b);
    if (i < 0) i = cache_victim();
    memcpy(cache[i].data, buf, BS);
    cache[i].blk = b;
    cache[i].valid = true;
    cache[i].stamp = ++cache_clock;
    return 0;
}

/* ---------------- referans sayaclari ---------------- */
static void ref_set(uint32_t b, uint16_t v) {
    refs[b] = v;
    ref_dirty[(b * 2) / BS] = 1;
}

static void meta_sync(void) {
    for (uint32_t i = 0; i < sb.ref_blocks; i++) {
        if (!ref_dirty[i]) continue;
        bwrite(sb.ref_start + i, (uint8_t *)refs + (uint64_t)i * BS);
        ref_dirty[i] = 0;
    }
    if (sb_dirty) {
        uint8_t *buf = kcalloc(1, BS);
        if (buf) {
            memcpy(buf, &sb, sizeof sb);
            bwrite(0, buf);
            kfree(buf);
            sb_dirty = false;
        }
    }
}

void fs_sync(void) { if (mounted) meta_sync(); }

static uint32_t block_alloc(void) {
    if (!sb.free_blocks) return 0;
    uint32_t n = sb.total_blocks - sb.data_start;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t b = sb.data_start + (alloc_hint + k) % n;
        if (refs[b] == 0) {
            ref_set(b, 1);
            sb.free_blocks--;
            sb_dirty = true;
            alloc_hint = (b - sb.data_start + 1) % n;
            if (b >= sb.hwm) sb.hwm = b + 1;
            return b;
        }
    }
    return 0;
}

static void block_ref_inc(uint32_t b) {
    if (b >= sb.data_start && b < sb.total_blocks && refs[b] && refs[b] < REF_MAX)
        ref_set(b, refs[b] + 1);
}

/* Sayaci azalt; sifirlanirsa blok bosalir, tablo ise cocuklari da birakilir */
static void block_release(uint32_t b, int level) {
    if (b < sb.data_start || b >= sb.total_blocks) return;
    if (refs[b] == 0) { kprintf("[lumfs] UYARI: bos blok birakildi %u\n", b); return; }
    ref_set(b, refs[b] - 1);
    if (refs[b]) return;
    sb.free_blocks++;
    sb_dirty = true;
    if (level > 0) {
        uint32_t *t = kmalloc(BS);
        if (!t) return;
        if (bread(b, t) == 0)
            for (int i = 0; i < PER_BLOCK; i++) if (t[i]) block_release(t[i], level - 1);
        kfree(t);
    }
}

/* ---------------- inode'lar ---------------- */
static int iget(uint32_t ino, struct dinode *out) {
    if (ino == 0 || ino >= sb.inode_count) return -E_INVAL;
    if (bread(sb.inode_start + ino / IPB, ibuf) < 0) return -E_IO;
    memcpy(out, ibuf + (ino % IPB) * sizeof *out, sizeof *out);
    return 0;
}

static int iput(uint32_t ino, const struct dinode *in) {
    if (ino == 0 || ino >= sb.inode_count) return -E_INVAL;
    uint32_t blk = sb.inode_start + ino / IPB;
    if (bread(blk, ibuf) < 0) return -E_IO;
    memcpy(ibuf + (ino % IPB) * sizeof *in, in, sizeof *in);
    return bwrite(blk, ibuf);
}

static uint32_t ialloc(uint16_t type) {
    if (!sb.free_inodes) return 0;
    for (uint32_t blk = 0; blk < sb.inode_blocks; blk++) {
        if (bread(sb.inode_start + blk, ibuf) < 0) return 0;
        struct dinode *arr = (struct dinode *)ibuf;
        for (uint32_t j = 0; j < IPB; j++) {
            uint32_t ino = blk * IPB + j;
            if (ino == 0 || ino >= sb.inode_count || arr[j].type != 0) continue;
            memset(&arr[j], 0, sizeof arr[j]);
            arr[j].type = type;
            arr[j].links = 1;
            arr[j].ctime = arr[j].mtime = time_now();
            if (bwrite(sb.inode_start + blk, ibuf) < 0) return 0;
            sb.free_inodes--;
            sb_dirty = true;
            return ino;
        }
    }
    return 0;
}

static void release_all(struct dinode *in) {
    for (int i = 0; i < NDIRECT; i++) { if (in->direct[i]) block_release(in->direct[i], 0); in->direct[i] = 0; }
    if (in->indirect) block_release(in->indirect, 1);
    if (in->dindirect) block_release(in->dindirect, 2);
    in->indirect = in->dindirect = 0;
    in->size = 0;
}

extern void pcache_invalidate(uint32_t ino);
static void ifree(uint32_t ino) {
    pcache_invalidate(ino);
    struct dinode z;
    memset(&z, 0, sizeof z);
    iput(ino, &z);
    sb.free_inodes++;
    sb_dirty = true;
}

/* ---------------- copy-on-write blok esleme ---------------- */

/* *ptr'nin isaret ettigi blogu bu dosyaya ozel yap.
 * Donus: <0 hata, 1 = isaretci degisti, 0 = degismedi */
static int ensure_excl(uint32_t *ptr, int level, bool *fresh) {
    if (*ptr == 0) {
        uint32_t nb = block_alloc();
        if (!nb) return -E_NOSPC;
        if (level > 0) {
            uint8_t *z = kcalloc(1, BS);
            if (!z) return -E_NOMEM;
            bwrite(nb, z);
            kfree(z);
        }
        *ptr = nb;
        if (fresh) *fresh = true;
        return 1;
    }
    if (refs[*ptr] > 1) {
        uint32_t nb = block_alloc();
        if (!nb) return -E_NOSPC;
        uint8_t *buf = kmalloc(BS);
        if (!buf) return -E_NOMEM;
        bread(*ptr, buf);
        if (level > 0) {
            uint32_t *t = (uint32_t *)buf;
            for (int i = 0; i < PER_BLOCK; i++) if (t[i]) block_ref_inc(t[i]);
        }
        bwrite(nb, buf);
        kfree(buf);
        ref_set(*ptr, refs[*ptr] - 1);
        *ptr = nb;
        return 1;
    }
    return 0;
}

static int64_t read_slot(uint32_t tb, uint32_t i) {
    uint32_t *t = kmalloc(BS);
    if (!t) return -E_NOMEM;
    int r = bread(tb, t);
    uint32_t v = t[i];
    kfree(t);
    return r < 0 ? r : (int64_t)v;
}

/* Ozel (exclusive) tablo blogu tb'nin i. girdisini ozel hale getir */
static int64_t table_slot(uint32_t tb, uint32_t i, int level, bool *fresh) {
    uint32_t *t = kmalloc(BS);
    if (!t) return -E_NOMEM;
    if (bread(tb, t) < 0) { kfree(t); return -E_IO; }
    uint32_t v = t[i];
    int r = ensure_excl(&v, level, fresh);
    if (r > 0) { t[i] = v; bwrite(tb, t); }
    kfree(t);
    return r < 0 ? r : (int64_t)v;
}

/* Dosyanin idx. blogu. write=true ise blok ayrilir/ozellestirilir. 0 = delik */
static int64_t bmap(struct dinode *in, uint64_t idx, bool write, bool *fresh) {
    if (fresh) *fresh = false;
    int r;
    if (idx < NDIRECT) {
        if (!write) return in->direct[idx];
        if ((r = ensure_excl(&in->direct[idx], 0, fresh)) < 0) return r;
        return in->direct[idx];
    }
    idx -= NDIRECT;
    if (idx < PER_BLOCK) {
        if (!write) return in->indirect ? read_slot(in->indirect, (uint32_t)idx) : 0;
        if ((r = ensure_excl(&in->indirect, 1, 0)) < 0) return r;
        return table_slot(in->indirect, (uint32_t)idx, 0, fresh);
    }
    idx -= PER_BLOCK;
    if (idx < (uint64_t)PER_BLOCK * PER_BLOCK) {
        uint32_t i1 = (uint32_t)(idx / PER_BLOCK), i2 = (uint32_t)(idx % PER_BLOCK);
        if (!write) {
            if (!in->dindirect) return 0;
            int64_t l1 = read_slot(in->dindirect, i1);
            if (l1 <= 0) return l1;
            return read_slot((uint32_t)l1, i2);
        }
        if ((r = ensure_excl(&in->dindirect, 2, 0)) < 0) return r;
        int64_t l1 = table_slot(in->dindirect, i1, 1, 0);
        if (l1 < 0) return l1;
        return table_slot((uint32_t)l1, i2, 0, fresh);
    }
    return -E_NOSPC;
}

static int64_t inode_read_data(struct dinode *in, uint64_t off, void *buf, uint64_t len) {
    if (off >= in->size) return 0;
    len = MIN(len, in->size - off);
    uint8_t *blk = kmalloc(BS);
    if (!blk) return -E_NOMEM;
    uint64_t done = 0;
    while (done < len) {
        uint64_t pos = off + done, bo = pos % BS;
        uint64_t n = MIN(BS - bo, len - done);
        int64_t b = bmap(in, pos / BS, false, 0);
        if (b < 0) { kfree(blk); return b; }
        if (b == 0) memset((uint8_t *)buf + done, 0, n);
        else {
            if (bread((uint32_t)b, blk) < 0) { kfree(blk); return -E_IO; }
            memcpy((uint8_t *)buf + done, blk + bo, n);
        }
        done += n;
    }
    kfree(blk);
    return (int64_t)done;
}

static int64_t inode_write_data(uint32_t ino, struct dinode *in, uint64_t off, const void *buf, uint64_t len) {
    uint8_t *blk = kmalloc(BS);
    if (!blk) return -E_NOMEM;
    uint64_t done = 0;
    int64_t err = 0;
    while (done < len) {
        uint64_t pos = off + done, bo = pos % BS;
        uint64_t n = MIN(BS - bo, len - done);
        bool fresh;
        int64_t b = bmap(in, pos / BS, true, &fresh);
        if (b < 0) { err = b; break; }
        if (n == BS) {
            memcpy(blk, (const uint8_t *)buf + done, BS);
        } else {
            if (fresh) memset(blk, 0, BS);
            else if (bread((uint32_t)b, blk) < 0) { err = -E_IO; break; }
            memcpy(blk + bo, (const uint8_t *)buf + done, n);
        }
        if (bwrite((uint32_t)b, blk) < 0) { err = -E_IO; break; }
        done += n;
    }
    kfree(blk);
    if (off + done > in->size) in->size = off + done;
    in->mtime = time_now();
    iput(ino, in);
    meta_sync();
    return done ? (int64_t)done : err;
}

/* ---------------- dizinler ---------------- */
static int dir_find(uint32_t dino, const char *name, uint32_t *ino_out, uint64_t *off_out) {
    struct dinode d;
    int r = iget(dino, &d);
    if (r < 0) return r;
    if (d.type != FT_DIR) return -E_NOTDIR;
    size_t nl = strlen(name);
    uint8_t *buf = kmalloc(BS);
    if (!buf) return -E_NOMEM;
    for (uint64_t off = 0; off < d.size; off += BS) {
        int64_t n = inode_read_data(&d, off, buf, BS);
        for (int64_t k = 0; k + 64 <= n; k += 64) {
            struct ddirent *e = (struct ddirent *)(buf + k);
            if (e->ino && e->name_len == nl && memcmp(e->name, name, nl) == 0) {
                if (ino_out) *ino_out = e->ino;
                if (off_out) *off_out = off + (uint64_t)k;
                kfree(buf);
                return 0;
            }
        }
    }
    kfree(buf);
    return -E_NOENT;
}

static int dir_add(uint32_t dino, const char *name, uint32_t ino, uint8_t type) {
    size_t nl = strlen(name);
    if (nl == 0) return -E_INVAL;
    if (nl > NAME_MAX) return -E_NAMETOOLONG;
    struct dinode d;
    int r = iget(dino, &d);
    if (r < 0) return r;
    if (d.type != FT_DIR) return -E_NOTDIR;

    uint64_t slot = d.size;
    uint8_t *buf = kmalloc(BS);
    if (!buf) return -E_NOMEM;
    for (uint64_t off = 0; off < d.size && slot == d.size; off += BS) {
        int64_t n = inode_read_data(&d, off, buf, BS);
        for (int64_t k = 0; k + 64 <= n; k += 64)
            if (((struct ddirent *)(buf + k))->ino == 0) { slot = off + (uint64_t)k; break; }
    }
    kfree(buf);

    struct ddirent e;
    memset(&e, 0, sizeof e);
    e.ino = ino;
    e.type = type;
    e.name_len = (uint8_t)nl;
    memcpy(e.name, name, nl);
    int64_t w = inode_write_data(dino, &d, slot, &e, sizeof e);
    return w == sizeof e ? 0 : (w < 0 ? (int)w : -E_IO);
}

static int dir_remove(uint32_t dino, const char *name) {
    uint64_t off;
    int r = dir_find(dino, name, 0, &off);
    if (r < 0) return r;
    struct dinode d;
    iget(dino, &d);
    struct ddirent z;
    memset(&z, 0, sizeof z);
    int64_t w = inode_write_data(dino, &d, off, &z, sizeof z);
    return w == sizeof z ? 0 : -E_IO;
}

static bool dir_empty(uint32_t dino) {
    struct lum_dirent e;
    return fs_readdir(dino, 0, &e) == 0;
}

/* ---------------- yol islemleri ---------------- */
int fs_resolve(const char *path, uint32_t *ino) {
    if (!mounted) return -E_NOENT;
    if (path[0] != '/') return -E_INVAL;
    uint32_t cur = sb.root_inode;
    const char *p = path;
    char comp[NAME_MAX + 1];
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        size_t n = 0;
        while (p[n] && p[n] != '/') n++;
        if (n > NAME_MAX) return -E_NAMETOOLONG;
        memcpy(comp, p, n);
        comp[n] = '\0';
        p += n;
        uint32_t next;
        int r = dir_find(cur, comp, &next, 0);
        if (r < 0) return r;
        cur = next;
    }
    *ino = cur;
    return 0;
}

static int split_path(const char *path, char *parent, char *name) {
    const char *slash = strrchr(path, '/');
    if (!slash || !slash[1]) return -E_INVAL;
    size_t plen = (size_t)(slash - path);
    if (plen == 0) strlcpy(parent, "/", PATH_MAX_FS);
    else { memcpy(parent, path, plen); parent[plen] = '\0'; }
    if (strlen(slash + 1) > NAME_MAX) return -E_NAMETOOLONG;
    strlcpy(name, slash + 1, NAME_MAX + 1);
    return 0;
}

static int resolve_dir(const char *path, uint32_t *ino) {
    int r = fs_resolve(path, ino);
    if (r < 0) return r;
    struct dinode d;
    if ((r = iget(*ino, &d)) < 0) return r;
    return d.type == FT_DIR ? 0 : -E_NOTDIR;
}

/* b, a'nin icinde mi? ("/x" icinde "/x/y") */
static bool is_inside(const char *a, const char *b) {
    size_t n = strlen(a);
    if (n == 1) return true;            /* kok */
    return strncmp(a, b, n) == 0 && b[n] == '/';
}

int fs_create(const char *path, int type, uint32_t *ino) {
    if (!mounted) return -E_NOENT;
    char parent[PATH_MAX_FS], name[NAME_MAX + 1];
    int r = split_path(path, parent, name);
    if (r < 0) return r;
    uint32_t pino;
    if ((r = resolve_dir(parent, &pino)) < 0) return r;
    if (dir_find(pino, name, 0, 0) == 0) return -E_EXIST;
    uint32_t n = ialloc((uint16_t)type);
    if (!n) return -E_NOSPC;
    if ((r = dir_add(pino, name, n, (uint8_t)type)) < 0) { ifree(n); meta_sync(); return r; }
    meta_sync();
    if (ino) *ino = n;
    return 0;
}

int fs_unlink(const char *path) {
    if (!mounted) return -E_NOENT;
    if (strcmp(path, "/") == 0) return -E_PERM;
    char parent[PATH_MAX_FS], name[NAME_MAX + 1];
    int r = split_path(path, parent, name);
    if (r < 0) return r;
    uint32_t pino, ino;
    if ((r = resolve_dir(parent, &pino)) < 0) return r;
    if ((r = dir_find(pino, name, &ino, 0)) < 0) return r;
    struct dinode in;
    iget(ino, &in);
    if (in.type == FT_DIR && !dir_empty(ino)) return -E_NOTEMPTY;
    release_all(&in);
    ifree(ino);
    dir_remove(pino, name);
    meta_sync();
    return 0;
}

/* Hedef var olan bir dizinse icine kaynak adiyla koy; var olan dosyayi sil */
static int prepare_target(const char *src, uint32_t sino, const char *dst, char *out) {
    strlcpy(out, dst, PATH_MAX_FS);
    uint32_t dino;
    if (fs_resolve(out, &dino) == 0) {
        struct dinode d;
        iget(dino, &d);
        if (d.type == FT_DIR && dino != sino) {
            const char *base = strrchr(src, '/') + 1;
            size_t l = strlen(out);
            if (l + 1 + strlen(base) + 1 > PATH_MAX_FS) return -E_NAMETOOLONG;
            if (strcmp(out, "/") != 0) out[l++] = '/';
            strlcpy(out + l, base, PATH_MAX_FS - l);
            if (fs_resolve(out, &dino) != 0) return 0;
            iget(dino, &d);
        }
        if (dino == sino) return 1;             /* ayni sey */
        if (d.type == FT_DIR) return -E_EXIST;
        return fs_unlink(out);
    }
    return 0;
}

static int clone_inode(uint32_t sino, uint32_t *out) {
    struct dinode s;
    int r = iget(sino, &s);
    if (r < 0) return r;
    uint32_t n = ialloc(s.type);
    if (!n) return -E_NOSPC;
    if (s.type == FT_FILE) {
        struct dinode c = s;
        c.ctime = time_now();
        c.links = 1;
        for (int i = 0; i < NDIRECT; i++) block_ref_inc(c.direct[i]);
        block_ref_inc(c.indirect);
        block_ref_inc(c.dindirect);
        iput(n, &c);
    } else {
        uint8_t *buf = kmalloc(BS);
        if (!buf) return -E_NOMEM;
        for (uint64_t off = 0; off < s.size; off += BS) {
            int64_t got = inode_read_data(&s, off, buf, BS);
            for (int64_t k = 0; k + 64 <= got; k += 64) {
                struct ddirent *e = (struct ddirent *)(buf + k);
                if (!e->ino) continue;
                char nm[NAME_MAX + 1];
                memcpy(nm, e->name, e->name_len);
                nm[e->name_len] = '\0';
                uint32_t child;
                if ((r = clone_inode(e->ino, &child)) < 0) { kfree(buf); return r; }
                if ((r = dir_add(n, nm, child, e->type)) < 0) { kfree(buf); return r; }
            }
        }
        kfree(buf);
    }
    *out = n;
    return 0;
}

int fs_clone(const char *src, const char *dst) {
    if (!mounted) return -E_NOENT;
    uint32_t sino;
    int r = fs_resolve(src, &sino);
    if (r < 0) return r;
    if (strcmp(src, "/") == 0) return -E_INVAL;
    char target[PATH_MAX_FS];
    if ((r = prepare_target(src, sino, dst, target)) != 0) return r > 0 ? -E_EXIST : r;
    if (is_inside(src, target)) return -E_INVAL;

    char parent[PATH_MAX_FS], name[NAME_MAX + 1];
    if ((r = split_path(target, parent, name)) < 0) return r;
    uint32_t pino, nino;
    if ((r = resolve_dir(parent, &pino)) < 0) return r;
    struct dinode s;
    iget(sino, &s);
    r = clone_inode(sino, &nino);
    if (r == 0) r = dir_add(pino, name, nino, (uint8_t)s.type);
    meta_sync();
    return r;
}

int fs_rename(const char *src, const char *dst) {
    if (!mounted) return -E_NOENT;
    if (strcmp(src, "/") == 0) return -E_PERM;
    uint32_t sino;
    int r = fs_resolve(src, &sino);
    if (r < 0) return r;
    char target[PATH_MAX_FS];
    if ((r = prepare_target(src, sino, dst, target)) != 0) return r > 0 ? 0 : r;
    if (strcmp(src, target) == 0) return 0;
    if (is_inside(src, target)) return -E_INVAL;

    char sparent[PATH_MAX_FS], sname[NAME_MAX + 1], dparent[PATH_MAX_FS], dname[NAME_MAX + 1];
    if ((r = split_path(src, sparent, sname)) < 0) return r;
    if ((r = split_path(target, dparent, dname)) < 0) return r;
    uint32_t spino, dpino;
    if ((r = resolve_dir(sparent, &spino)) < 0) return r;
    if ((r = resolve_dir(dparent, &dpino)) < 0) return r;
    struct dinode s;
    iget(sino, &s);
    if ((r = dir_add(dpino, dname, sino, (uint8_t)s.type)) < 0) return r;
    r = dir_remove(spino, sname);
    meta_sync();
    return r;
}

/* ---------------- genel arayuz ---------------- */
int fs_readdir(uint32_t dino, uint32_t index, struct lum_dirent *out) {
    struct dinode d;
    int r = iget(dino, &d);
    if (r < 0) return r;
    if (d.type != FT_DIR) return -E_NOTDIR;
    uint8_t *buf = kmalloc(BS);
    if (!buf) return -E_NOMEM;
    uint32_t seen = 0;
    for (uint64_t off = 0; off < d.size; off += BS) {
        int64_t n = inode_read_data(&d, off, buf, BS);
        for (int64_t k = 0; k + 64 <= n; k += 64) {
            struct ddirent *e = (struct ddirent *)(buf + k);
            if (!e->ino) continue;
            if (seen++ != index) continue;
            struct dinode c;
            iget(e->ino, &c);
            memset(out, 0, sizeof *out);
            out->ino = e->ino;
            out->type = e->type;
            out->size = c.size;
            out->mtime = c.mtime;
            memcpy(out->name, e->name, e->name_len);
            kfree(buf);
            return 1;
        }
    }
    kfree(buf);
    return 0;
}

static void count_blocks(uint32_t b, int level, bool shared, uint64_t *blocks, uint64_t *sh) {
    if (!b) return;
    shared = shared || refs[b] > 1;
    if (level == 0) { (*blocks)++; if (shared) (*sh)++; return; }
    uint32_t *t = kmalloc(BS);
    if (!t) return;
    if (bread(b, t) == 0)
        for (int i = 0; i < PER_BLOCK; i++) count_blocks(t[i], level - 1, shared, blocks, sh);
    kfree(t);
}

int fs_stat_ino(uint32_t ino, struct lum_stat *st) {
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    memset(st, 0, sizeof *st);
    st->ino = ino;
    st->type = in.type;
    st->size = in.size;
    st->ctime = in.ctime;
    st->mtime = in.mtime;
    st->uid = in.uid;
    st->mode = in.mode ? in.mode : 0755;
    for (int i = 0; i < NDIRECT; i++) count_blocks(in.direct[i], 0, false, &st->blocks, &st->shared_blocks);
    count_blocks(in.indirect, 1, false, &st->blocks, &st->shared_blocks);
    count_blocks(in.dindirect, 2, false, &st->blocks, &st->shared_blocks);
    return 0;
}

int64_t fs_read(uint32_t ino, uint64_t off, void *buf, uint64_t len) {
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    if (in.type != FT_FILE) return -E_ISDIR;
    return inode_read_data(&in, off, buf, len);
}

int64_t fs_write(uint32_t ino, uint64_t off, const void *buf, uint64_t len) {
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    if (in.type != FT_FILE) return -E_ISDIR;
    if (!len) return 0;
    pcache_invalidate(ino);
    return inode_write_data(ino, &in, off, buf, len);
}

int fs_truncate(uint32_t ino) {
    pcache_invalidate(ino);
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    release_all(&in);
    in.mtime = time_now();
    iput(ino, &in);
    meta_sync();
    return 0;
}

int fs_resize(uint32_t ino, uint64_t new_size) {
    if (new_size == 0) return fs_truncate(ino);
    pcache_invalidate(ino);
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    if (in.type != FT_FILE) return -E_ISDIR;
    in.size = new_size;
    in.mtime = time_now();
    iput(ino, &in);
    meta_sync();
    return 0;
}

void fs_info(struct lum_fsinfo *out) {
    memset(out, 0, sizeof *out);
    if (!mounted) return;
    out->total_blocks = sb.total_blocks - sb.data_start;
    out->free_blocks = sb.free_blocks;
    out->block_size = BS;
    out->total_inodes = sb.inode_count - 1;
    out->free_inodes = sb.free_inodes;
    memcpy(out->label, sb.label, sizeof out->label - 1);
    strlcpy(out->device, dev->name, sizeof out->device);
    out->live = dev->kind == BLK_RAM;
}

bool fs_mounted(void) { return mounted; }
int fs_getattr(uint32_t ino, int *uid, int *mode) {
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    *uid = in.uid;
    *mode = in.mode ? in.mode : 0755;
    return 0;
}

int fs_setattr(uint32_t ino, int uid, int mode) {
    struct dinode in;
    int r = iget(ino, &in);
    if (r < 0) return r;
    if (uid >= 0) in.uid = (uint16_t)uid;
    if (mode >= 0) in.mode = (uint16_t)(mode & 0777);
    return iput(ino, &in);
}

struct blkdev *fs_device(void) { return mounted ? dev : 0; }
bool fs_is_live(void) { return mounted && dev->kind == BLK_RAM; }

int fs_mount(struct blkdev *d) {
    if (!d || mounted) return -E_INVAL;
    dev = d;
    for (int i = 0; i < CACHE_N; i++) {
        if (!cache[i].data && !(cache[i].data = kmalloc(BS))) return -E_NOMEM;
        cache[i].valid = false;
    }
    uint8_t *buf = kmalloc(BS);
    if (!buf) return -E_NOMEM;
    if (bread(0, buf) < 0) { kfree(buf); return -E_IO; }
    memcpy(&sb, buf, sizeof sb);
    kfree(buf);
    if (memcmp(sb.magic, "LUMFS01", 8) != 0 || sb.version != 1 || sb.block_size != BS)
        return -E_INVAL;
    if (sb.total_blocks > d->sectors / SPB) return -E_INVAL;
    if (!sb.hwm || sb.hwm > sb.total_blocks) sb.hwm = sb.total_blocks;

    refs = kmalloc((size_t)sb.ref_blocks * BS);
    ref_dirty = kcalloc(sb.ref_blocks, 1);
    if (!refs || !ref_dirty) return -E_NOMEM;
    for (uint32_t i = 0; i < sb.ref_blocks; i++)
        if (bread(sb.ref_start + i, (uint8_t *)refs + (uint64_t)i * BS) < 0) return -E_IO;
    mounted = true;
    return 0;
}
