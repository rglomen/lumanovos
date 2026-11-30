/* =============================================================================
 *  LumanovOS Linux x86_64 Sistem Cagrisi (Syscall) Uyumluluk Katmani
 *
 *  Standart Linux x86_64 ELF64 (ET_DYN PIE + ld-musl-x86_64.so.1 ve statik)
 *  ikili paketlerinin degistirilmeden dogrudan LumanovOS uzerinde calismasini
 *  saglar:
 *   - Bellek   : mmap (anonim, dosya destekli, MAP_FIXED), munmap, mprotect,
 *                mremap, brk, arch_prctl (ARCH_SET_FS / TLS)
 *   - Dosya/VFS: open/openat, read/write, pread64/pwrite64, readv/writev,
 *                stat/fstat/lstat/newfstatat, getdents64, fcntl, ioctl,
 *                pipe/pipe2, dup/dup2/dup3, sanal /dev aygitlari ve /etc/resolv.conf
 *   - Ag/Olay  : socket (AF_INET TCP/UDP + AF_UNIX socketpair), connect,
 *                sendto/recvfrom, sendmsg/recvmsg, poll/ppoll, select/pselect6,
 *                WindowServer koprusu icin `/dev/lumport:<id>` olayi yoklama
 *   - Surec    : fork/vfork/clone, wait4, exit/exit_group, clock_gettime,
 *                nanosleep, futex, rt_sigaction/rt_sigprocmask, uname, getrandom
 * ============================================================================= */
#include "task.h"
#include "arch.h"
#include "drivers.h"
#include "fs.h"
#include "io.h"
#include "ipc.h"
#include "lib.h"
#include "mm.h"
#include "net.h"
#include "smp.h"

/* is parcacigi grubu: dosyalar, calisma dizini ve bellek alani liderde */
#define LT (current->tgl)

/* Linux hata kodlari */
#define L_EPERM        1
#define L_ENOENT       2
#define L_ESRCH        3
#define L_EINTR        4
#define L_EIO          5
#define L_EBADF        9
#define L_ECHILD      10
#define L_EAGAIN      11
#define L_ENOMEM      12
#define L_EACCES      13
#define L_EFAULT      14
#define L_EEXIST      17
#define L_ENOTDIR     20
#define L_EISDIR      21
#define L_EINVAL      22
#define L_ENFILE      23
#define L_ENOTTY      25
#define L_ENOSPC      28
#define L_ESPIPE      29
#define L_EPIPE       32
#define L_ERANGE      34
#define L_ENAMETOOLONG 36
#define L_ENOSYS      38
#define L_ENOTEMPTY   39
#define L_EAFNOSUPPORT 97
#define L_ECONNREFUSED 111

#define AT_FDCWD       (-100)
#define AT_EMPTY_PATH  0x1000

#define PROT_WRITE     0x2
#define PROT_EXEC      0x4
#define MAP_FIXED      0x10
#define MAP_ANONYMOUS  0x20

#define POLLIN         0x0001
#define POLLOUT        0x0004
#define POLLERR        0x0008
#define POLLHUP        0x0010
#define POLLNVAL       0x0020

struct linux_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    int64_t  st_atime_sec;
    int64_t  st_atime_nsec;
    int64_t  st_mtime_sec;
    int64_t  st_mtime_nsec;
    int64_t  st_ctime_sec;
    int64_t  st_ctime_nsec;
    int64_t  __unused[3];
};
_Static_assert(sizeof(struct linux_stat) == 144, "x86_64 Linux struct stat boyutu 144 bayt olmali");

struct linux_iovec {
    uint64_t iov_base;
    uint64_t iov_len;
};

struct linux_timespec {
    int64_t tv_sec;
    int64_t tv_nsec;
};

struct linux_timeval {
    int64_t tv_sec;
    int64_t tv_usec;
};

struct linux_pollfd {
    int32_t fd;
    int16_t events;
    int16_t revents;
};

struct linux_sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;      /* ag sirasi (big-endian) */
    uint32_t sin_addr;      /* ag sirasi (big-endian) */
    uint8_t  sin_zero[8];
};

struct linux_msghdr {
    uint64_t msg_name;
    uint32_t msg_namelen;
    uint32_t __pad1;
    uint64_t msg_iov;
    uint64_t msg_iovlen;
    uint64_t msg_control;
    uint64_t msg_controllen;
    uint32_t msg_flags;
    uint32_t __pad2;
};

extern void console_write(const char *s, size_t len);

static bool luok(uint64_t p, uint64_t len) {
    return p >= USER_BASE && p <= USER_END && len <= USER_END - p;
}

static int64_t lustr(uint64_t p, char *out, size_t max) {
    for (size_t i = 0; i < max; i++) {
        if (!luok(p + i, 1)) return -L_EFAULT;
        out[i] = *(const char *)(p + i);
        if (!out[i]) return (int64_t)i;
    }
    return -L_ENAMETOOLONG;
}

static struct file *lfd_get(int64_t fd) {
    fd = (int32_t)fd;
    if (fd < 0 || fd >= MAX_FDS) return 0;
    return LT->fds[fd];
}

static int lfd_alloc_from(struct file *f, int min_fd) {
    if (min_fd < 0) min_fd = 0;
    for (int i = min_fd; i < MAX_FDS; i++)
        if (!LT->fds[i]) { LT->fds[i] = f; return i; }
    return -L_ENFILE;
}

static int64_t resolve_at(int64_t dirfd, uint64_t upath_p, char *abs) {
    dirfd = (int32_t)dirfd;
    char tmp[PATH_MAX];
    int64_t r = lustr(upath_p, tmp, sizeof tmp);
    if (r < 0) return r;
    if (!tmp[0]) return -L_ENOENT;
    const char *base = LT->cwd;
    if (tmp[0] != '/' && dirfd != AT_FDCWD) {
        struct file *df = lfd_get(dirfd);
        if (!df || df->kind != F_DIR || !df->membuf) return -L_EBADF;
        base = df->membuf;
    }
    return path_normalize(base, tmp, abs, PATH_MAX) < 0 ? -L_ENAMETOOLONG : 0;
}

static uint16_t bswap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t bswap32(uint32_t v) {
    return ((v >> 24) & 0xFFu) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | ((v << 24) & 0xFF000000u);
}

static void fill_stat_from_lum(const struct lum_stat *st, struct linux_stat *lst) {
    memset(lst, 0, sizeof *lst);
    lst->st_dev     = 1;
    lst->st_ino     = st->ino ? st->ino : 1;
    lst->st_nlink   = 1;
    uint32_t perm   = st->mode ? (st->mode & 0777u) : (st->type == FT_DIR ? 0755u : 0644u);
    lst->st_mode    = (st->type == FT_DIR ? 0040000u : 0100000u) | perm;
    lst->st_uid     = st->uid;
    lst->st_gid     = st->uid;
    lst->st_size    = (int64_t)st->size;
    lst->st_blksize = 4096;
    lst->st_blocks  = (int64_t)((st->size + 511) / 512);
    lst->st_atime_sec = (int64_t)st->mtime;
    lst->st_mtime_sec = (int64_t)st->mtime;
    lst->st_ctime_sec = (int64_t)st->ctime;
}

struct shmfile {
    uint64_t  size;
    uint64_t  cap_pages;
    uint64_t *pages;
    int       refs;             /* acik dosyalar + /dev/shm adi + eslemeler */
    char      name[64];         /* /dev/shm/<ad> (bos: memfd ya da silinmis) */
    struct shmfile *next;
};
static struct shmfile *shm_named;

static void shm_put(struct shmfile *sf) {
    if (--sf->refs > 0) return;
    for (uint64_t i = 0; i < sf->cap_pages; i++)
        if (sf->pages[i]) pmm_free_page((void *)sf->pages[i]);
    if (sf->pages) kfree(sf->pages);
    kfree(sf);
}
static struct shmfile *shm_find(const char *name) {
    for (struct shmfile *s = shm_named; s; s = s->next) if (!strcmp(s->name, name)) return s;
    return 0;
}
static void shm_unname(struct shmfile *sf) {
    for (struct shmfile **pp = &shm_named; *pp; pp = &(*pp)->next)
        if (*pp == sf) { *pp = sf->next; sf->next = 0; sf->name[0] = 0; shm_put(sf); return; }
}

/* Paylasilan bellek eslemeleri: sayfalar son esleme de kalkana kadar serbest birakilmaz */
struct shmmap { uint64_t cr3, base, len; struct shmfile *sf; };
#define MAX_SHMMAPS 1024
static struct shmmap shm_maps[MAX_SHMMAPS];
static void shm_map_add(uint64_t cr3, uint64_t base, uint64_t len, struct shmfile *sf) {
    for (int i = 0; i < MAX_SHMMAPS; i++)
        if (!shm_maps[i].sf) {
            shm_maps[i] = (struct shmmap){cr3, base, len, sf};
            sf->refs++;
            return;
        }
    sf->refs++;                 /* tablo dolu: sizdir (serbest birakmaktan guvenli) */
}
/* [base, base+len) araligina tamamen giren eslemeleri birak */
static void shm_map_drop(uint64_t cr3, uint64_t base, uint64_t len) {
    for (int i = 0; i < MAX_SHMMAPS; i++) {
        struct shmmap *m = &shm_maps[i];
        if (m->sf && m->cr3 == cr3 && m->base >= base && m->base + m->len <= base + len) {
            struct shmfile *sf = m->sf;
            m->sf = 0;
            shm_put(sf);
        }
    }
}
/* surec cikisi / execve: bu adres alanindaki tum eslemeler */
static void sysv_sweep(void);
static void fmap_drop(uint64_t cr3, uint64_t base, uint64_t len);
static void fmap_fork(uint64_t pcr3, uint64_t ccr3);
void lx_shm_space_gone(uint64_t cr3) { shm_map_drop(cr3, 0, ~0ULL >> 1); fmap_drop(cr3, 0, ~0ULL >> 1); sysv_sweep(); }
/* fork: cocuk ayni sayfalari esler */
void lx_shm_space_fork(uint64_t pcr3, uint64_t ccr3) {
    fmap_fork(pcr3, ccr3);
    for (int i = 0; i < MAX_SHMMAPS; i++)
        if (shm_maps[i].sf && shm_maps[i].cr3 == pcr3)
            shm_map_add(ccr3, shm_maps[i].base, shm_maps[i].len, shm_maps[i].sf);
}

static int shmfile_resize(struct shmfile *sf, uint64_t new_size) {
    uint64_t need = (new_size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (need > sf->cap_pages) {
        uint64_t ncap = sf->cap_pages ? sf->cap_pages * 2 : 64;
        while (ncap < need) ncap *= 2;
        uint64_t *np = kcalloc(ncap, sizeof(uint64_t));
        if (!np) return -L_ENOMEM;
        if (sf->pages) {
            memcpy(np, sf->pages, sf->cap_pages * sizeof(uint64_t));
            kfree(sf->pages);
        }
        sf->pages = np;
        sf->cap_pages = ncap;
    }
    for (uint64_t i = 0; i < need; i++) {
        if (!sf->pages[i]) {
            void *pg = pmm_alloc_page();
            if (!pg) return -L_ENOMEM;
            memset(pg, 0, PAGE_SIZE);
            sf->pages[i] = (uint64_t)pg;
        }
    }
    sf->size = new_size;
    return 0;
}

static int shmfile_fd(struct shmfile *sf, int flags) {
    struct file *f = kcalloc(1, sizeof *f);
    if (!f) return -L_ENOMEM;
    f->kind = F_SHMFILE;
    f->refs = 1;
    f->flags = (flags & 3) | (flags & O_NONBLOCK);
    f->priv = sf;
    sf->refs++;
    int fd = lfd_alloc_from(f, 0);
    if (fd < 0) { sf->refs--; kfree(f); }
    return fd;
}

static int new_shmfile_fd(int flags) {
    struct shmfile *sf = kcalloc(1, sizeof *sf);
    if (!sf) return -L_ENOMEM;
    sf->refs = 1;
    int fd = shmfile_fd(sf, O_RDWR | (flags & O_NONBLOCK));
    shm_put(sf);
    return fd;
}

/* /dev/shm/<ad>: shm_open semantigi (O_CREAT/O_EXCL/O_TRUNC) */
static int open_dev_shm(const char *name, int flags) {
    if (!name[0] || strlen(name) >= 64 || strrchr(name, '/')) return -L_EINVAL;
    struct shmfile *sf = shm_find(name);
    if (sf) {
        if ((flags & O_CREAT) && (flags & 0x80 /* O_EXCL */)) return -L_EEXIST;
        if ((flags & O_TRUNC) && (flags & 3)) {
            for (uint64_t i = 0; i < sf->cap_pages; i++)
                if (sf->pages[i]) memset((void *)sf->pages[i], 0, PAGE_SIZE);
            sf->size = 0;
        }
        return shmfile_fd(sf, flags);
    }
    if (!(flags & O_CREAT)) return -L_ENOENT;
    sf = kcalloc(1, sizeof *sf);
    if (!sf) return -L_ENOMEM;
    sf->refs = 1;                                  /* ad referansi */
    strlcpy(sf->name, name, sizeof sf->name);
    sf->next = shm_named;
    shm_named = sf;
    return shmfile_fd(sf, flags);
}

static void fill_stat_special(const struct file *f, struct linux_stat *lst) {
    memset(lst, 0, sizeof *lst);
    lst->st_dev     = 2;
    lst->st_ino     = (uint64_t)(uintptr_t)f & 0xFFFFFFu;
    lst->st_nlink   = 1;
    lst->st_blksize = 4096;
    if (f->kind == F_SHMFILE && f->priv) {
        lst->st_mode = 0100600u;
        lst->st_size = (int64_t)((const struct shmfile *)f->priv)->size;
        return;
    }
    if (f->kind == F_DIR) {
        struct lum_stat st;
        if (fs_stat_ino(f->ino, &st) == 0) { fill_stat_from_lum(&st, lst); return; }
        lst->st_mode = 0040755u;
    } else if (f->kind == F_FILE) {
        struct lum_stat st;
        if (fs_stat_ino(f->ino, &st) == 0) { fill_stat_from_lum(&st, lst); return; }
        lst->st_mode = 0100644u;
    } else if (f->kind == F_MEMBUF) {
        lst->st_mode = 0100644u;
        lst->st_size = f->memlen;
    } else if (f->kind == F_PIPE_R || f->kind == F_PIPE_W || f->kind == F_LUMPORT) {
        lst->st_mode = 0010600u;    /* S_IFIFO */
    } else if (f->kind == F_SOCK_TCP || f->kind == F_SOCK_UDP || f->kind == F_SOCKPAIR) {
        lst->st_mode = 0140666u;    /* S_IFSOCK */
    } else {
        lst->st_mode = 0020666u;    /* S_IFCHR */
    }
}

static int make_membuf_fd(const char *content) {
    size_t len = strlen(content);
    char *copy = kmalloc(len + 1);
    if (!copy) return -L_ENOMEM;
    memcpy(copy, content, len + 1);
    struct file *f = kcalloc(1, sizeof *f);
    if (!f) { kfree(copy); return -L_ENOMEM; }
    f->kind   = F_MEMBUF;
    f->refs   = 1;
    f->membuf = copy;
    f->memlen = (uint32_t)len;
    int fd = lfd_alloc_from(f, 0);
    if (fd < 0) { kfree(copy); kfree(f); }
    return fd;
}

static int64_t lsys_openat(int64_t dirfd, uint64_t upath_p, int64_t flags, int64_t mode) {
    (void)mode;
    char path[PATH_MAX];
    int64_t r = resolve_at(dirfd, upath_p, path);
    if (r < 0) return r;

    /* Sanal aygit ve ag yapilandirma dosyalari */
    if (!strcmp(path, "/dev/null")) {
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) return -L_ENOMEM;
        f->kind = F_DEV_NULL; f->refs = 1; f->flags = (int)flags;
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) kfree(f);
        return fd;
    }
    if (!strcmp(path, "/dev/zero")) {
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) return -L_ENOMEM;
        f->kind = F_DEV_ZERO; f->refs = 1; f->flags = (int)flags;
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) kfree(f);
        return fd;
    }
    if (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")) {
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) return -L_ENOMEM;
        f->kind = F_DEV_URANDOM; f->refs = 1; f->flags = (int)flags;
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) kfree(f);
        return fd;
    }
    if (!strncmp(path, "/dev/lumport:", 13)) {
        int pid_port = 0;
        for (const char *p = path + 13; *p >= '0' && *p <= '9'; p++)
            pid_port = pid_port * 10 + (*p - '0');
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) return -L_ENOMEM;
        f->kind = F_LUMPORT; f->refs = 1; f->ino = (uint32_t)pid_port; f->flags = O_RDONLY | O_NONBLOCK;
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) kfree(f);
        return fd;
    }
    if (!strncmp(path, "/dev/shm/", 9))
        return open_dev_shm(path + 9, (int)flags);
    /* /proc/self/fd/N: ayni nesneye yeni tanitici (Firefox salt-okunur memfd kopyasi) */
    if (!strncmp(path, "/proc/self/fd/", 14)) {
        int n = 0;
        for (const char *p = path + 14; *p >= '0' && *p <= '9'; p++) n = n * 10 + (*p - '0');
        struct file *of = lfd_get(n);
        if (!of) return -L_ENOENT;
        if (of->kind == F_SHMFILE && of->priv) return shmfile_fd(of->priv, (int)flags);
        if (of->kind == F_FILE && of->membuf) { strlcpy(path, of->membuf, sizeof path); goto regular; }
        of->refs++;
        int fd = lfd_alloc_from(of, 0);
        if (fd < 0) of->refs--;
        return fd;
    }
regular:
    if (!strcmp(path, "/etc/machine-id") || !strcmp(path, "/var/lib/dbus/machine-id"))
        return make_membuf_fd("4c756d616e6f764f5330393030303031\n");
    if (!strcmp(path, "/proc/cpuinfo")) {
        char cbuf[512];
        int o = 0;
        uint32_t nc = smp_online_cpus();
        if (!nc) nc = 1;
        for (uint32_t i = 0; i < nc && o < 460; i++)
            o += ksnprintf(cbuf + o, sizeof(cbuf) - (size_t)o,
                           "processor\t: %u\nvendor_id\t: GenuineIntel\nmodel name\t: LumanovOS x86_64\ncpu MHz\t\t: 3000.000\n\n", i);
        return make_membuf_fd(cbuf);
    }
    if (!strcmp(path, "/proc/meminfo")) {
        uint64_t tot_kb = pmm_total_pages() * 4, free_kb = (pmm_total_pages() - pmm_used_pages()) * 4;
        char mbuf[256];
        ksnprintf(mbuf, sizeof mbuf,
                  "MemTotal:       %lu kB\nMemFree:        %lu kB\nMemAvailable:   %lu kB\nSwapTotal:            0 kB\nSwapFree:             0 kB\n",
                  tot_kb, free_kb, free_kb);
        return make_membuf_fd(mbuf);
    }
    if (!strcmp(path, "/proc/self/maps")) {
        char sbuf[256];
        ksnprintf(sbuf, sizeof sbuf,
                  "%012lx-%012lx rw-p 00000000 00:00 0 [heap]\n%012lx-%012lx rw-p 00000000 00:00 0 [stack]\n",
                  LT->brk_start, LT->brk, USER_STACK_TOP - 512 * PAGE_SIZE, USER_STACK_TOP);
        return make_membuf_fd(sbuf);
    }
    if (!strcmp(path, "/proc/self/stat")) {
        char stbuf[160];
        ksnprintf(stbuf, sizeof stbuf, "%d (%s) R %d %d %d 0 -1 0 0 0 0 0 1 1 0 0 20 0 %d 0 1 1000000 1000 18446744073709551615 0 0 %lu 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0\n",
                  current->tgl->pid, current->name, current->tgl->ppid, current->tgl->pid, current->tgl->pid,
                  current->tgl->nthreads + 1, USER_STACK_TOP);
        return make_membuf_fd(stbuf);
    }
    if (!strcmp(path, "/etc/resolv.conf")) {
        uint32_t dns = net_dns_ip();
        char rbuf[128];
        ksnprintf(rbuf, sizeof rbuf, "nameserver %u.%u.%u.%u\noptions timeout:2 attempts:2\n",
                  (dns >> 24) & 0xFF, (dns >> 16) & 0xFF, (dns >> 8) & 0xFF, dns & 0xFF);
        return make_membuf_fd(rbuf);
    }
    if (!strcmp(path, "/etc/hosts"))
        return make_membuf_fd("127.0.0.1 localhost LumanovPC\n");
    if (!strcmp(path, "/etc/nsswitch.conf"))
        return make_membuf_fd("hosts: files dns\n");
    if (!strcmp(path, "/etc/passwd"))
        return make_membuf_fd("root:x:0:0:root:/root:/bin/sh\nlumanov:x:1000:1000:Lumanov:/home/lumanov:/bin/sh\n");
    if (!strcmp(path, "/etc/group"))
        return make_membuf_fd("root:x:0:\nlumanov:x:1000:\n");

    uint32_t ino;
    r = fs_resolve(path, &ino);
    if (r == 0 && (flags & O_CREAT) && (flags & 0x80 /* O_EXCL */))
        return -L_EEXIST;
    if (r == -E_NOENT && (flags & O_CREAT)) {
        r = fs_create(path, FT_FILE, &ino);
        if (r == 0) fs_setattr(ino, current->uid, 0644);
    }
    if (r < 0) return r;

    struct lum_stat st;
    if (fs_stat_ino(ino, &st) < 0) return -L_EIO;

    if (st.type == FT_DIR) {
        if ((flags & O_ACCMODE) != O_RDONLY) return -L_EISDIR;
        char *dpath = kmalloc(strlen(path) + 1);
        if (!dpath) return -L_ENOMEM;
        memcpy(dpath, path, strlen(path) + 1);
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) { kfree(dpath); return -L_ENOMEM; }
        f->kind = F_DIR; f->refs = 1; f->ino = ino; f->flags = (int)flags; f->membuf = dpath;
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) { kfree(dpath); kfree(f); }
        return fd;
    }

    if (flags & 0x10000 /* O_DIRECTORY */) return -L_ENOTDIR;
    if ((flags & O_TRUNC) && (flags & O_ACCMODE) != O_RDONLY) fs_truncate(ino);

    char *fpath = kmalloc(strlen(path) + 1);
    if (!fpath) return -L_ENOMEM;
    memcpy(fpath, path, strlen(path) + 1);
    struct file *f = kcalloc(1, sizeof *f);
    if (!f) { kfree(fpath); return -L_ENOMEM; }
    f->kind = F_FILE; f->flags = (int)flags; f->refs = 1; f->ino = ino; f->membuf = fpath;
    int fd = lfd_alloc_from(f, 0);
    if (fd < 0) { kfree(fpath); kfree(f); }
    return fd;
}

static int64_t ev_read(struct file *f, void *dst, uint64_t len);
static int64_t ev_write(struct file *f, const void *src, uint64_t len);
static int64_t lsys_read_fd(struct file *f, void *dst, uint64_t len, bool use_off, uint64_t explicit_off) {
    if (!f) return -L_EBADF;
    if (len == 0) return 0;
    if (f->kind >= F_EPOLL && f->kind <= F_USOCK_LISTEN) return ev_read(f, dst, len);
    switch (f->kind) {
    case F_CONSOLE: {
        char *b = dst;
        for (;;) {
            uint64_t n = 0;
            char c;
            while (n < len && input_try_getchar(&c)) b[n++] = c;
            if (n) return (int64_t)n;
            if (f->flags & O_NONBLOCK) return -L_EAGAIN;
            if (current->killed) return -L_EINTR;
            task_block(input_chan());
        }
    }
    case F_DEV_NULL:
        return 0;
    case F_DEV_ZERO:
        memset(dst, 0, (size_t)len);
        return (int64_t)len;
    case F_DEV_URANDOM: {
        uint8_t *p = dst;
        uint64_t rem = len;
        while (rem >= 8) { *(uint64_t *)p = cpu_random64(); p += 8; rem -= 8; }
        if (rem) {
            uint64_t v = cpu_random64();
            for (uint64_t i = 0; i < rem; i++) p[i] = (uint8_t)(v >> (i * 8));
        }
        return (int64_t)len;
    }
    case F_SHMFILE: {
        struct shmfile *sf = f->priv;
        uint64_t pos = use_off ? explicit_off : f->off;
        if (!sf || pos >= sf->size) return 0;
        uint64_t n = len < sf->size - pos ? len : sf->size - pos;
        uint64_t done = 0;
        while (done < n) {
            uint64_t idx = (pos + done) / PAGE_SIZE, bo = (pos + done) % PAGE_SIZE;
            uint64_t ch = PAGE_SIZE - bo < n - done ? PAGE_SIZE - bo : n - done;
            if (idx < sf->cap_pages && sf->pages[idx])
                memcpy((uint8_t *)dst + done, (const uint8_t *)sf->pages[idx] + bo, (size_t)ch);
            else
                memset((uint8_t *)dst + done, 0, (size_t)ch);
            done += ch;
        }
        if (!use_off) f->off += done;
        return (int64_t)done;
    }
    case F_MEMBUF: {
        uint64_t pos = use_off ? explicit_off : f->off;
        if (pos >= f->memlen) return 0;
        uint64_t n = len < f->memlen - pos ? len : f->memlen - pos;
        memcpy(dst, f->membuf + pos, (size_t)n);
        if (!use_off) f->off += n;
        return (int64_t)n;
    }
    case F_PIPE_R:
        return pipe_read(f, dst, len);
    case F_SOCKPAIR: {
        struct file tr = { .kind = F_PIPE_R, .flags = f->flags, .pipe = f->pipe };
        return pipe_read(&tr, dst, len);
    }
    case F_SOCK_TCP:
        return net_k_tcp_recv((int)f->ino, dst, len, (f->flags & O_NONBLOCK) != 0);
    case F_SOCK_UDP:
        return net_k_udp_recvfrom((int)f->ino, dst, (int)len, 0, 0, (f->flags & O_NONBLOCK) != 0);
    case F_LUMPORT:
        return port_has_msg((int)f->ino) ? 1 : -L_EAGAIN;
    case F_FILE: {
        if ((f->flags & O_ACCMODE) == O_WRONLY) return -L_EBADF;
        uint64_t pos = use_off ? explicit_off : f->off;
        int64_t n = fs_read(f->ino, pos, dst, len);
        if (n > 0 && !use_off) f->off += (uint64_t)n;
        return n;
    }
    default:
        return -L_EBADF;
    }
}

static int64_t lsys_write_fd(struct file *f, const void *src, uint64_t len, bool use_off, uint64_t explicit_off) {
    if (!f) return -L_EBADF;
    if (len == 0) return 0;
    if (f->kind >= F_EPOLL && f->kind <= F_USOCK_LISTEN) return ev_write(f, src, len);
    switch (f->kind) {
    case F_CONSOLE:
        console_write(src, (size_t)len);
        return (int64_t)len;
    case F_DEV_NULL:
    case F_DEV_ZERO:
    case F_DEV_URANDOM:
        return (int64_t)len;
    case F_PIPE_W:
        return pipe_write(f, src, len);
    case F_SOCKPAIR: {
        struct file tw = { .kind = F_PIPE_W, .flags = f->flags, .pipe = f->pipe_w };
        return pipe_write(&tw, src, len);
    }
    case F_SOCK_TCP:
        return net_k_tcp_send((int)f->ino, src, len);
    case F_SOCK_UDP:
        return net_k_udp_sendto((int)f->ino, 0, 0, src, (int)len);
    case F_SHMFILE: {
        struct shmfile *sf = f->priv;
        if (!sf) return -L_EBADF;
        uint64_t pos = use_off ? explicit_off : f->off;
        if (pos + len > sf->size && shmfile_resize(sf, pos + len) < 0) return -L_ENOMEM;
        uint64_t done = 0;
        while (done < len) {
            uint64_t idx = (pos + done) / PAGE_SIZE, bo = (pos + done) % PAGE_SIZE;
            uint64_t ch = PAGE_SIZE - bo < len - done ? PAGE_SIZE - bo : len - done;
            memcpy((uint8_t *)sf->pages[idx] + bo, (const uint8_t *)src + done, (size_t)ch);
            done += ch;
        }
        if (!use_off) f->off = pos + done;
        return (int64_t)done;
    }
    case F_FILE: {
        if ((f->flags & O_ACCMODE) == O_RDONLY) return -L_EBADF;
        uint64_t pos = use_off ? explicit_off : f->off;
        if (!use_off && (f->flags & O_APPEND)) {
            struct lum_stat st;
            fs_stat_ino(f->ino, &st);
            pos = st.size;
        }
        int64_t n = fs_write(f->ino, pos, src, len);
        if (n > 0 && !use_off) f->off = pos + (uint64_t)n;
        return n;
    }
    default:
        return -L_EBADF;
    }
}

/* Sayfa onbellegi: dosya (ino) basina fiziksel sayfa dizisi. Sayfalar hic serbest
 * birakilmaz (eslenmis olabilirler); dosya degisince kayit dusurulur. */
struct pcache { uint32_t ino; uint64_t npages; uint64_t *pages; struct pcache *next; };
static struct pcache *pc_head;
static uint64_t pc_total;
static struct pcache *pc_get(uint32_t ino, uint64_t fsize) {
    for (struct pcache *c = pc_head; c; c = c->next) if (c->ino == ino) return c;
    struct pcache *c = kcalloc(1, sizeof *c);
    if (!c) return 0;
    c->ino = ino;
    c->npages = (fsize + PAGE_SIZE - 1) / PAGE_SIZE;
    c->pages = c->npages ? kcalloc(c->npages, sizeof(uint64_t)) : 0;
    if (c->npages && !c->pages) { kfree(c); return 0; }
    c->next = pc_head;
    pc_head = c;
    return c;
}
static uint64_t pc_page(struct pcache *c, uint64_t idx) {
    if (idx >= c->npages) return 0;
    if (!c->pages[idx]) {
        void *pg = pmm_alloc_page();
        if (!pg) return 0;
        memset(pg, 0, PAGE_SIZE);
        if (fs_read(c->ino, idx * PAGE_SIZE, pg, PAGE_SIZE) < 0) { pmm_free_page(pg); return 0; }
        c->pages[idx] = (uint64_t)pg;
        pc_total++;
    }
    return c->pages[idx];
}
void pcache_invalidate(uint32_t ino) {
    for (struct pcache **pp = &pc_head; *pp; pp = &(*pp)->next)
        if ((*pp)->ino == ino) {
            struct pcache *c = *pp;
            *pp = c->next;
            kfree(c->pages);                 /* sayfalar eslenmis olabilir: sizdir */
            kfree(c);
            return;
        }
}

/* Talep uzerine dosya eslemeleri: PTE'de PTE_FILE|PTE_LAZY, kayit burada.
 * Ayni adreste yeni esleme eskisini gizler (en yeni kayit once aranir). */
struct fmap { uint64_t cr3, base, len, fpage, fsize; uint32_t ino; struct fmap *next; };
static struct fmap *fmap_head;
static bool fmap_add(uint64_t cr3, uint64_t base, uint64_t len, uint32_t ino, uint64_t fpage, uint64_t fsize) {
    struct fmap *m = kmalloc(sizeof *m);
    if (!m) return false;
    *m = (struct fmap){cr3, base, len, fpage, fsize, ino, fmap_head};
    fmap_head = m;
    return true;
}
/* [base, base+len) icine tamamen giren kayitlari sil */
static void fmap_drop(uint64_t cr3, uint64_t base, uint64_t len) {
    for (struct fmap **pp = &fmap_head; *pp;) {
        struct fmap *m = *pp;
        if (m->cr3 == cr3 && m->base >= base && m->base + m->len <= base + len) { *pp = m->next; kfree(m); }
        else pp = &m->next;
    }
}
static void fmap_fork(uint64_t pcr3, uint64_t ccr3) {
    struct fmap *list = 0, **tail = &list;
    for (struct fmap *m = fmap_head; m; m = m->next)
        if (m->cr3 == pcr3) {
            struct fmap *c = kmalloc(sizeof *c);
            if (!c) break;
            *c = *m; c->cr3 = ccr3; c->next = 0;
            *tail = c; tail = &c->next;            /* sira korunur */
        }
    *tail = fmap_head;
    fmap_head = list ? list : fmap_head;
}
int lx_file_fault(uint64_t cr3, uint64_t virt, uint64_t fl) {
    for (struct fmap *m = fmap_head; m; m = m->next) {
        if (m->cr3 != cr3 || virt < m->base || virt >= m->base + m->len) continue;
        struct pcache *pc = pc_get(m->ino, m->fsize);
        if (!pc) return -1;
        uint64_t idx = m->fpage + (virt - m->base) / PAGE_SIZE;
        uint64_t src = idx < pc->npages ? pc_page(pc, idx) : 0;
        if (src && !(fl & PTE_W))
            return vmm_map(cr3, virt, src, fl | PTE_U | PTE_NOFREE | PTE_PCACHE);
        void *np = pmm_alloc_page();
        if (!np) return -1;
        if (src) memcpy(np, (const void *)src, PAGE_SIZE);
        else memset(np, 0, PAGE_SIZE);
        if (vmm_map(cr3, virt, (uint64_t)np, fl | PTE_U) < 0) { pmm_free_page(np); return -1; }
        return 0;
    }
    return -1;
}

/* Hata ayiklama: dosya eslemeleri kaydi (cokme adresini kutuphane+ofset olarak yazmak icin) */
struct lx_maprec { uint64_t cr3, base, len, off; char name[40]; };
static struct lx_maprec lx_maps[1024];
static int lx_maps_next;
static void lx_map_record(uint64_t base, uint64_t len, uint64_t off, const char *path) {
    struct lx_maprec *m = &lx_maps[lx_maps_next++ % 1024];
    m->cr3 = current->cr3; m->base = base; m->len = len; m->off = off;
    const char *b = path ? strrchr(path, '/') : 0;
    strlcpy(m->name, b ? b + 1 : (path ? path : "?"), sizeof m->name);
}
void lx_describe_addr(uint64_t cr3, uint64_t a) {
    struct lx_maprec *best = 0;
    for (int i = 0; i < 1024; i++) {
        struct lx_maprec *m = &lx_maps[i];
        if (m->len && m->cr3 == cr3 && a >= m->base && a < m->base + m->len) best = m;
    }
    if (best) kprintf("[kernel]   %016lx = %s+0x%lx (dosya ofseti 0x%lx)\n", a, best->name,
                      a - best->base + best->off, best->off);
}


/* =============================================================================
 *  System V paylasilan bellek (shmget/shmat/shmdt/shmctl) - MIT-SHM icin.
 *  Bolge bir shmfile'dir; X sunucusu (yerel surec) ayni sayfalari
 *  SHM_MAP_LX ile esler (lx_sysv_get / lx_sysv_put).
 * ============================================================================= */
struct sysvseg { int id, key, uid, cpid; uint64_t size; bool rmid; struct shmfile *sf; };
#define MAX_SYSV 128
static struct sysvseg sysv[MAX_SYSV];
static int sysv_seq = 1;
static void sysv_sweep(void) {
    for (int i = 0; i < MAX_SYSV; i++)
        if (sysv[i].sf && sysv[i].rmid && sysv[i].sf->refs <= 1) {
            shm_put(sysv[i].sf);
            memset(&sysv[i], 0, sizeof sysv[i]);
        }
}
static struct sysvseg *sysv_find(int id) {
    for (int i = 0; i < MAX_SYSV; i++) if (sysv[i].sf && sysv[i].id == id) return &sysv[i];
    return 0;
}
static int64_t lsys_shmget(int key, uint64_t size, int flg) {
    sysv_sweep();
    if (key != 0) {
        for (int i = 0; i < MAX_SYSV; i++)
            if (sysv[i].sf && !sysv[i].rmid && sysv[i].key == key) {
                if ((flg & 01000) && (flg & 02000)) return -L_EEXIST;
                if (size > sysv[i].size) return -L_EINVAL;
                return sysv[i].id;
            }
        if (!(flg & 01000 /* IPC_CREAT */)) return -L_ENOENT;
    }
    if (size == 0 || size > (256ULL << 20)) return -L_EINVAL;
    struct sysvseg *g = 0;
    for (int i = 0; i < MAX_SYSV; i++) if (!sysv[i].sf) { g = &sysv[i]; break; }
    if (!g) return -L_ENOSPC;
    struct shmfile *sf = kcalloc(1, sizeof *sf);
    if (!sf) return -L_ENOMEM;
    sf->refs = 1;
    if (shmfile_resize(sf, ALIGN_UP(size, PAGE_SIZE)) < 0) { shm_put(sf); return -L_ENOMEM; }
    g->sf = sf;
    g->key = key;
    g->size = size;
    g->uid = current->uid;
    g->cpid = LT->pid;
    g->rmid = false;
    g->id = (sysv_seq++ << 7) | (int)(g - sysv);
    if (sysv_seq > 0xFFFFF) sysv_seq = 1;
    return g->id;
}
static int64_t lsys_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int64_t fd, uint64_t off);
static int64_t lsys_shmat(int id, uint64_t addr, int flg) {
    struct sysvseg *g = sysv_find(id);
    if (!g) return -L_EINVAL;
    if (g->uid != current->uid && current->uid != 0) return -L_EACCES;
    if (addr && (flg & 020000 /* SHM_RND */)) addr = ALIGN_DOWN(addr, 4096);
    int fd = shmfile_fd(g->sf, O_RDWR);
    if (fd < 0) return fd;
    int64_t r = lsys_mmap(addr, g->size, (flg & 010000) ? 1 : (1 | PROT_WRITE),
                          0x01 /* MAP_SHARED */ | (addr ? MAP_FIXED : 0), fd, 0);
    struct file *f = LT->fds[fd];
    LT->fds[fd] = 0;
    file_close(f);
    return r;
}
static int64_t lsys_shmdt(uint64_t addr) {
    for (int i = 0; i < MAX_SHMMAPS; i++) {
        struct shmmap *m = &shm_maps[i];
        if (!m->sf || m->cr3 != current->cr3 || m->base != addr) continue;
        bool sysv_seg = false;
        for (int k = 0; k < MAX_SYSV; k++) if (sysv[k].sf == m->sf) sysv_seg = true;
        if (!sysv_seg) continue;
        for (uint64_t pg = 0; pg < m->len; pg += PAGE_SIZE) vmm_unmap_free(current->cr3, addr + pg);
        shm_map_drop(current->cr3, addr, m->len);
        sysv_sweep();
        return 0;
    }
    return -L_EINVAL;
}
static int64_t lsys_shmctl(int id, int cmd, uint64_t buf) {
    struct sysvseg *g = sysv_find(id);
    if (cmd == 3 /* IPC_INFO */ || cmd == 14 /* SHM_INFO */) return 0;
    if (!g) return -L_EINVAL;
    if (g->uid != current->uid && current->uid != 0) return -L_EPERM;
    if (cmd == 0) {                                  /* IPC_RMID: son esleme kalkinca silinir */
        g->rmid = true;
        sysv_sweep();
        return 0;
    }
    if (cmd == 2 || cmd == 13) {                     /* IPC_STAT / SHM_STAT */
        if (!luok(buf, 112)) return -L_EFAULT;
        uint8_t *b = (uint8_t *)buf;
        memset(b, 0, 112);
        *(int32_t *)(b + 0) = g->key;
        *(uint32_t *)(b + 4) = (uint32_t)g->uid; *(uint32_t *)(b + 8) = (uint32_t)g->uid;
        *(uint32_t *)(b + 12) = (uint32_t)g->uid; *(uint32_t *)(b + 16) = (uint32_t)g->uid;
        *(uint16_t *)(b + 20) = 0600 | (g->rmid ? 01000 : 0);
        *(uint64_t *)(b + 48) = g->size;
        *(int32_t *)(b + 80) = g->cpid;
        *(uint64_t *)(b + 88) = (uint64_t)(g->sf->refs > 1 ? g->sf->refs - 1 : 0);
        return 0;
    }
    if (cmd == 1) return 0;                          /* IPC_SET */
    return -L_EINVAL;
}
/* yerel X sunucusu icin: bolgenin sayfalarini ver (referans alir) */
int lx_sysv_get(int id, uint64_t **pages, uint32_t *npages, void **cookie) {
    struct sysvseg *g = sysv_find(id);
    if (!g) return -1;
    if (g->uid != current->uid && current->uid != 0) return -2;
    g->sf->refs++;
    *pages = g->sf->pages;
    *npages = (uint32_t)(ALIGN_UP(g->size, PAGE_SIZE) / PAGE_SIZE);
    *cookie = g->sf;
    return 0;
}
void lx_sysv_put(void *cookie) {
    shm_put((struct shmfile *)cookie);
    sysv_sweep();
}

static int64_t lsys_mmap(uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int64_t fd, uint64_t off) {
    if (len == 0) return -L_EINVAL;
    uint64_t aligned_len = ALIGN_UP(len + (addr & (PAGE_SIZE - 1)), PAGE_SIZE);
    uint64_t base;

    if (flags & MAP_FIXED) {
        base = ALIGN_DOWN(addr, PAGE_SIZE);
        if (base < USER_BASE || base + aligned_len > USER_HEAP_MAX) return -L_EINVAL;
    } else {
        if (LT->mmap_next < 0x0000200000000000ULL)
            LT->mmap_next = 0x0000200000000000ULL;
        base = LT->mmap_next;
        LT->mmap_next = ALIGN_UP(base + aligned_len + PAGE_SIZE, PAGE_SIZE);
    }

    struct file *f = 0;
    if (!(flags & MAP_ANONYMOUS)) {
        f = lfd_get(fd);
        if (!f) return -L_EBADF;
    }

    uint64_t final_fl = PTE_U | ((prot & PROT_WRITE) ? PTE_W : 0) | ((prot & PROT_EXEC) ? 0 : PTE_NX);

    /* PROT_NONE sanal adres ayirma (SpiderMonkey Wasm/GC kafesleri vb.): 0 fiziksel RAM */
    if (prot == 0 && !f) {
        if (flags & MAP_FIXED) {
            for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE)
                vmm_protect_none(current->cr3, base + pg);
        }
        return (int64_t)base;
    }

    /* Tembel (demand-paged) anonim bellek eslemesi */
    if (!f) {
        for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE) {
            if (flags & MAP_FIXED)
                vmm_unmap_free(current->cr3, base + pg);
            if (vmm_map_lazy(current->cr3, base + pg, final_fl) < 0)
                return -L_ENOMEM;
        }
        return (int64_t)base;
    }

    /* memfd / /dev/shm paylasilan bellek sayfalarini dogrudan esle */
    if (f->kind == F_SHMFILE && f->priv) {
        struct shmfile *sf = f->priv;
        uint64_t foff = ALIGN_DOWN(off, PAGE_SIZE);
        if (foff + aligned_len > sf->size && shmfile_resize(sf, foff + aligned_len) < 0)
            return -L_ENOMEM;
        for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE) {
            if (flags & MAP_FIXED)
                vmm_unmap_free(current->cr3, base + pg);
            uint64_t idx = (foff + pg) / PAGE_SIZE;
            if (vmm_map(current->cr3, base + pg, sf->pages[idx], final_fl | PTE_NOFREE) < 0)
                return -L_ENOMEM;
        }
        shm_map_add(current->cr3, base, aligned_len, sf);
        return (int64_t)base;
    }

    /* Normal dosya: paylasilan sayfa onbellegi. Salt okunur eslemeler ayni fiziksel
     * sayfalari kullanir; yazilabilir (ozel) eslemeler onbellekten kopyalanir. */
    if (f->kind == F_FILE) {
        struct lum_stat st;
        if (fs_stat_ino(f->ino, &st) < 0) return -L_EBADF;
        /* talep uzerine: sayfalar ilk erisimde (#PF) onbellekten eslenir */
        if (!fmap_add(current->cr3, base, aligned_len, f->ino, ALIGN_DOWN(off, PAGE_SIZE) / PAGE_SIZE, st.size))
            return -L_ENOMEM;
        for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE) {
            if (flags & MAP_FIXED)
                vmm_unmap_free(current->cr3, base + pg);
            vmm_unmap(current->cr3, base + pg);        /* onceki tembel girdi */
            if (vmm_map_lazy(current->cr3, base + pg, final_fl | PTE_FILE) < 0) return -L_ENOMEM;
        }
        lx_map_record(base, aligned_len, ALIGN_DOWN(off, PAGE_SIZE), f->membuf);
        return (int64_t)base;
    }

    for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE) {
        if (flags & MAP_FIXED)
            vmm_unmap_free(current->cr3, base + pg);
        if (vmm_alloc_page_flags(current->cr3, base + pg, PTE_U | PTE_W) < 0)
            return -L_ENOMEM;
    }

    {
        const size_t BSZ = 65536;
        uint8_t *tmp = kmalloc(BSZ);
        if (!tmp) return -L_ENOMEM;
        uint64_t file_off = ALIGN_DOWN(off, PAGE_SIZE);
        uint64_t rem = len + (addr & (PAGE_SIZE - 1));
        uint64_t dst = base;
        while (rem > 0) {
            uint64_t chunk = rem < BSZ ? rem : BSZ;
            int64_t got = 0;
            if (f->kind == F_FILE) got = fs_read(f->ino, file_off, tmp, chunk);
            else if (f->kind == F_MEMBUF && file_off < f->memlen) {
                got = (int64_t)(chunk < f->memlen - file_off ? chunk : f->memlen - file_off);
                memcpy(tmp, f->membuf + file_off, (size_t)got);
            }
            if (got <= 0) break;
            vmm_copy_to(current->cr3, dst, tmp, (uint64_t)got);
            if ((uint64_t)got < chunk) break;
            file_off += chunk;
            dst += chunk;
            rem -= chunk;
        }
        kfree(tmp);
    }

    for (uint64_t pg = 0; pg < aligned_len; pg += PAGE_SIZE)
        vmm_protect(current->cr3, base + pg, final_fl);
    if (f->kind == F_FILE) lx_map_record(base, aligned_len, ALIGN_DOWN(off, PAGE_SIZE), f->membuf);

    return (int64_t)base;
}

static int64_t lsys_mremap(uint64_t old_addr, uint64_t old_size, uint64_t new_size, uint64_t flags) {
    if (old_addr & (PAGE_SIZE - 1)) return -L_EINVAL;
    old_size = ALIGN_UP(old_size, PAGE_SIZE);
    new_size = ALIGN_UP(new_size, PAGE_SIZE);
    if (new_size == 0) return -L_EINVAL;
    if (!vmm_is_mapped(current->cr3, old_addr)) return -L_EFAULT;
    if (new_size <= old_size) {
        for (uint64_t pg = new_size; pg < old_size; pg += PAGE_SIZE)
            vmm_unmap_free(current->cr3, old_addr + pg);
        return (int64_t)old_addr;
    }
    if (!(flags & 1 /* MREMAP_MAYMOVE */)) return -L_ENOMEM;
    int64_t na = lsys_mmap(0, new_size, PROT_WRITE, MAP_ANONYMOUS, -1, 0);
    if (na < 0) return na;
    for (uint64_t pg = 0; pg < old_size; pg += PAGE_SIZE) {
        uint64_t sp = vmm_translate(current->cr3, old_addr + pg);
        if (sp) {
            if (vmm_alloc_page(current->cr3, (uint64_t)na + pg) == 0) {
                uint64_t dp = vmm_translate(current->cr3, (uint64_t)na + pg);
                if (dp) memcpy((void *)dp, (const void *)sp, PAGE_SIZE);
            }
        }
        vmm_unmap_free(current->cr3, old_addr + pg);
    }
    return na;
}

static int16_t check_fd_events(struct file *f, int16_t events) {
    if (!f) return POLLNVAL;
    int16_t rev = 0;
    switch (f->kind) {
    case F_SHMFILE:
        if (events & POLLIN)  rev |= POLLIN;
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    case F_FILE:
    case F_MEMBUF:
    case F_DEV_NULL:
    case F_DEV_ZERO:
    case F_DEV_URANDOM:
        if (events & POLLIN)  rev |= POLLIN;
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    case F_CONSOLE:
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    case F_PIPE_R:
        if (pipe_readable(f)) rev |= (events & POLLIN) ? POLLIN : POLLHUP;
        break;
    case F_PIPE_W:
        if (events & POLLOUT) { if (pipe_writable(f)) rev |= POLLOUT; }
        break;
    case F_SOCKPAIR: {
        struct file tr = { .kind = F_PIPE_R, .pipe = f->pipe };
        struct file tw = { .kind = F_PIPE_W, .pipe = f->pipe_w };
        if ((events & POLLIN) && pipe_readable(&tr)) rev |= POLLIN;
        if ((events & POLLOUT) && pipe_writable(&tw)) rev |= POLLOUT;
        break;
    }
    case F_SOCK_TCP: {
        int64_t pr = net_k_tcp_poll((int)f->ino);
        if (pr > 0 && (events & POLLIN)) rev |= POLLIN;
        else if (pr < 0) rev |= (events & POLLIN) | POLLHUP;
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    }
    case F_SOCK_UDP:
        if ((events & POLLIN) && net_k_udp_readable((int)f->ino)) rev |= POLLIN;
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    case F_EVENTFD: case F_TIMERFD: case F_EPOLL: case F_USOCK_LISTEN: case F_USOCK: {
        extern int16_t lx_ev_check(struct file *f, int16_t events);
        rev = lx_ev_check(f, events);
        break;
    }
    case F_LUMPORT:
        if ((events & POLLIN) && port_has_msg((int)f->ino)) rev |= POLLIN;
        break;
    }
    return rev;
}

static int64_t lsys_poll_common(struct linux_pollfd *fds, uint64_t nfds, int64_t timeout_ms) {
    uint64_t deadline = timeout_ms < 0 ? 0 : pit_ticks() + ((uint64_t)timeout_ms * pit_hz() + 999) / 1000;
    for (;;) {
        int ready = 0;
        void *single_chan = 0;
        int nchans = 0;
        for (uint64_t i = 0; i < nfds; i++) {
            if (fds[i].fd < 0) { fds[i].revents = 0; continue; }
            struct file *f = lfd_get(fds[i].fd);
            int16_t rev = check_fd_events(f, fds[i].events);
            fds[i].revents = rev;
            if (rev) ready++;
            else if (f) {
                void *ch = 0;
                if (f->kind == F_LUMPORT) ch = port_wait_chan((int)f->ino);
                else if (f->kind == F_SOCK_TCP || f->kind == F_SOCK_UDP) ch = net_wait_chan();
                else if (f->kind == F_PIPE_R || f->kind == F_SOCKPAIR) ch = f->pipe;
                else if (f->kind >= F_EPOLL && f->kind <= F_USOCK_LISTEN) ch = &usock_activity;
                if (ch && ch != single_chan) { single_chan = ch; nchans++; }
            }
        }
        if (ready > 0 || timeout_ms == 0) return ready;
        if (current->killed) return -L_EINTR;
        uint64_t wait_ms = 8;
        if (timeout_ms > 0) {
            uint64_t now = pit_ticks();
            if (now >= deadline) return 0;
            uint64_t rem = (deadline - now) * 1000 / pit_hz();
            if (rem < wait_ms) wait_ms = rem ? rem : 1;
        }
        task_block_timeout(nchans == 1 && single_chan ? single_chan : net_wait_chan(), wait_ms);
    }
}

static int64_t lsys_getdents64(int64_t fd, uint64_t ubuf, uint64_t count) {
    struct file *f = lfd_get(fd);
    if (!f || f->kind != F_DIR) return -L_EBADF;
    if (!luok(ubuf, count)) return -L_EFAULT;

    uint8_t *dst = (uint8_t *)ubuf;
    uint64_t written = 0;
    struct lum_dirent ent;
    while (fs_readdir(f->ino, (uint32_t)f->off, &ent) > 0) {
        size_t nlen = strlen(ent.name);
        uint16_t reclen = (uint16_t)ALIGN_UP(19 + nlen + 1, 8);
        if (written + reclen > count) {
            if (written == 0) return -L_EINVAL;
            break;
        }
        *(uint64_t *)(dst + written + 0)  = ent.ino ? ent.ino : 1;
        *(int64_t  *)(dst + written + 8)  = (int64_t)(f->off + 1);
        *(uint16_t *)(dst + written + 16) = reclen;
        dst[written + 18] = ent.type == FT_DIR ? 4 /* DT_DIR */ : 8 /* DT_REG */;
        memcpy(dst + written + 19, ent.name, nlen + 1);
        if (reclen > 19 + nlen + 1)
            memset(dst + written + 19 + nlen + 1, 0, reclen - (19 + nlen + 1));
        written += reclen;
        f->off++;
    }
    return (int64_t)written;
}

static bool is_virtual_etc(const char *path) {
    return !strcmp(path, "/etc/resolv.conf") || !strcmp(path, "/etc/hosts") ||
           !strcmp(path, "/etc/nsswitch.conf") || !strcmp(path, "/etc/passwd") ||
           !strcmp(path, "/etc/group") || !strcmp(path, "/etc/machine-id") ||
           !strcmp(path, "/var/lib/dbus/machine-id") || !strcmp(path, "/proc/cpuinfo") ||
           !strcmp(path, "/proc/meminfo") || !strcmp(path, "/proc/self/maps") ||
           !strcmp(path, "/proc/self/stat");
}

static int64_t lsys_execve(struct regs *r, uint64_t upath_p, uint64_t uargv_p, uint64_t uenvp_p) {
    char path[PATH_MAX];
    int64_t rc = resolve_at(AT_FDCWD, upath_p, path);
    if (rc < 0) return rc;

    uint32_t ino;
    if ((rc = fs_resolve(path, &ino)) < 0) return rc;
    struct lum_stat st;
    if ((rc = fs_stat_ino(ino, &st)) < 0) return rc;
    if (st.type != FT_FILE || st.size == 0 || st.size > 64 * 1024 * 1024) return -L_EINVAL;

    char *kargv[MAX_ARGS];
    char *kenvp[32];
    int argc = 0, envc = 0;

    if (uargv_p) {
        while (argc < MAX_ARGS) {
            if (!luok(uargv_p + (uint64_t)argc * 8, 8)) { rc = -L_EFAULT; goto fail_copy; }
            uint64_t ap = *(const uint64_t *)(uargv_p + (uint64_t)argc * 8);
            if (!ap) break;
            char *buf = kmalloc(1024);
            if (!buf) { rc = -L_ENOMEM; goto fail_copy; }
            if (lustr(ap, buf, 1024) < 0) { kfree(buf); rc = -L_EFAULT; goto fail_copy; }
            kargv[argc++] = buf;
        }
    }
    if (argc == 0) {
        char *buf = kmalloc(strlen(path) + 1);
        if (!buf) return -L_ENOMEM;
        memcpy(buf, path, strlen(path) + 1);
        kargv[argc++] = buf;
    }

    if (uenvp_p) {
        while (envc < 24) {
            if (!luok(uenvp_p + (uint64_t)envc * 8, 8)) break;
            uint64_t ep = *(const uint64_t *)(uenvp_p + (uint64_t)envc * 8);
            if (!ep) break;
            char *buf = kmalloc(1024);
            if (!buf) break;
            if (lustr(ep, buf, 1024) < 0) { kfree(buf); break; }
            kenvp[envc++] = buf;
        }
    }

    const char *defs[] = {
        "PATH=/usr/bin:/bin",
        current->uid == 0 ? "HOME=/root" : "HOME=/home/lumanov",
        "LD_LIBRARY_PATH=/lib:/usr/lib:/usr/lib/firefox-esr",
        "DISPLAY=:0",
        "SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt",
        "FONTCONFIG_FILE=/etc/fonts/fonts.conf",
        "FONTCONFIG_PATH=/etc/fonts",
        "GDK_BACKEND=x11",
        "NO_AT_BRIDGE=1",
        "MOZ_FORCE_DISABLE_E10S=1",
        "MOZ_DISABLE_CONTENT_SANDBOX=1",
        "MOZ_X11_EGL=0",
        "XDG_RUNTIME_DIR=/tmp",
        "XDG_CACHE_HOME=/tmp",
        "LANG=tr_TR.UTF-8",
    };
    for (size_t d = 0; d < sizeof(defs) / sizeof(defs[0]) && envc < 31; d++) {
        size_t klen = 0;
        while (defs[d][klen] && defs[d][klen] != '=') klen++;
        if (defs[d][klen] == '=') klen++;
        bool found = false;
        for (int i = 0; i < envc; i++)
            if (!strncmp(kenvp[i], defs[d], klen)) { found = true; break; }
        if (!found) {
            size_t dl = strlen(defs[d]) + 1;
            char *buf = kmalloc(dl);
            if (buf) { memcpy(buf, defs[d], dl); kenvp[envc++] = buf; }
        }
    }

    uint64_t ncr3 = vmm_create_space();
    if (!ncr3) { rc = -L_ENOMEM; goto fail_copy; }
    struct elf_load_info eli;
    if ((rc = elf_load_ino_ex(ncr3, ino, st.size, &eli)) < 0) {
        vmm_free_space(ncr3);
        goto fail_copy;
    }

    int spages = eli.is_linux ? 64 : USER_STACK_PAGES;
    for (int i = 0; i < spages; i++) {
        if (vmm_alloc_page(ncr3, USER_STACK_TOP - (uint64_t)(i + 1) * PAGE_SIZE) < 0) {
            vmm_free_space(ncr3);
            rc = -L_ENOMEM;
            goto fail_copy;
        }
    }
    if (eli.is_linux) {
        for (int i = 64; i < 512; i++)
            vmm_map_lazy(ncr3, USER_STACK_TOP - (uint64_t)(i + 1) * PAGE_SIZE, PTE_U | PTE_W | PTE_NX);
    }

    uint64_t sp = USER_STACK_TOP;
    uint64_t uargv[MAX_ARGS + 1];
    uint64_t uenvp[32];

    if (!eli.is_linux) {
        for (int i = argc - 1; i >= 0; i--) {
            size_t len = strlen(kargv[i]) + 1;
            sp -= len;
            vmm_copy_to(ncr3, sp, kargv[i], len);
            uargv[i] = sp;
        }
        uargv[argc] = 0;
        sp = ALIGN_DOWN(sp, 16) - (uint64_t)(argc + 1) * 8;
        sp = ALIGN_DOWN(sp, 16);
        vmm_copy_to(ncr3, sp, uargv, (uint64_t)(argc + 1) * 8);
        r->rdi = (uint64_t)argc;
        r->rsi = sp;
    } else {
        uint64_t rnd_vals[2] = { cpu_random64(), cpu_random64() };
        sp -= 16;
        vmm_copy_to(ncr3, sp, rnd_vals, 16);
        uint64_t at_random_ptr = sp;

        for (int i = envc - 1; i >= 0; i--) {
            size_t len = strlen(kenvp[i]) + 1;
            sp -= len;
            vmm_copy_to(ncr3, sp, kenvp[i], len);
            uenvp[i] = sp;
        }
        uenvp[envc] = 0;

        for (int i = argc - 1; i >= 0; i--) {
            size_t len = strlen(kargv[i]) + 1;
            sp -= len;
            vmm_copy_to(ncr3, sp, kargv[i], len);
            uargv[i] = sp;
        }
        uargv[argc] = 0;

        uint64_t uid_v = (uint64_t)current->uid;
        uint64_t auxv[] = {
            3, eli.phdr_vaddr, 4, eli.phent, 5, eli.phnum, 6, PAGE_SIZE,
            7, eli.interp_base, 8, 0, 9, eli.prog_entry,
            11, uid_v, 12, uid_v, 13, uid_v, 14, uid_v,
            23, 0, 25, at_random_ptr, 0, 0
        };
        uint64_t total_qwords = 1 + (uint64_t)(argc + 1) + (uint64_t)(envc + 1) + sizeof(auxv) / 8;
        sp = ALIGN_DOWN(sp, 16);
        if (total_qwords & 1) sp -= 8;
        sp -= total_qwords * 8;

        uint64_t cur_sp = sp, argc64 = (uint64_t)argc;
        vmm_copy_to(ncr3, cur_sp, &argc64, 8); cur_sp += 8;
        vmm_copy_to(ncr3, cur_sp, uargv, (uint64_t)(argc + 1) * 8); cur_sp += (uint64_t)(argc + 1) * 8;
        vmm_copy_to(ncr3, cur_sp, uenvp, (uint64_t)(envc + 1) * 8); cur_sp += (uint64_t)(envc + 1) * 8;
        vmm_copy_to(ncr3, cur_sp, auxv, sizeof auxv);
        r->rdi = 0;
        r->rsi = 0;
    }

    for (int i = 0; i < argc; i++) kfree(kargv[i]);
    for (int i = 0; i < envc; i++) kfree(kenvp[i]);

    uint64_t old_cr3 = current->cr3;
    current->cr3 = ncr3;
    __asm__ volatile("mov %0, %%cr3" :: "r"(ncr3) : "memory");
    if (current->borrowed_cr3) task_vfork_release(current);   /* vfork: alan ebeveynin */
    else { lx_shm_space_gone(old_cr3); vmm_free_space(old_cr3); }

    const char *base = strrchr(path, '/');
    strlcpy(current->name, base ? base + 1 : path, sizeof current->name);
    strlcpy(current->exe_path, path, sizeof current->exe_path);
    current->is_linux  = eli.is_linux;
    current->brk_start = current->brk = eli.brk;
    current->mmap_next = 0x0000200000000000ULL;
    current->fs_base   = 0;
    current->clear_tid = 0;
    __asm__ volatile("wrmsr" :: "a"(0), "d"(0), "c"(0xC0000100u));

    r->rbx = r->rcx = r->rdx = r->rbp = 0;
    r->r8 = r->r9 = r->r10 = r->r11 = r->r12 = r->r13 = r->r14 = r->r15 = 0;
    r->rip = eli.entry;
    r->rsp = sp;
    r->rflags = 0x202;
    r->cs = 0x23;
    r->ss = 0x1B;
    return 0;

fail_copy:
    for (int i = 0; i < argc; i++) kfree(kargv[i]);
    for (int i = 0; i < envc; i++) kfree(kenvp[i]);
    return rc;
}

#include "linux_ev.inc"
int16_t lx_ev_check(struct file *f, int16_t events) { return ev_check(f, events); }

void linux_syscall_dispatch(struct regs *r) {
    uint64_t nr = r->rax;
    uint64_t a1 = r->rdi, a2 = r->rsi, a3 = r->rdx, a4 = r->r10, a5 = r->r8, a6 = r->r9;
    int64_t ret = -L_ENOSYS;

    switch (nr) {
    case 0: /* read */
        if (!luok(a2, a3)) ret = -L_EFAULT;
        else ret = lsys_read_fd(lfd_get((int64_t)a1), (void *)a2, a3, false, 0);
        break;
    case 1: /* write */
        if (!luok(a2, a3)) ret = -L_EFAULT;
        else ret = lsys_write_fd(lfd_get((int64_t)a1), (const void *)a2, a3, false, 0);
        break;
    case 2: /* open */
        ret = lsys_openat(AT_FDCWD, a1, (int64_t)a2, (int64_t)a3);
        break;
    case 3: { /* close */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) ret = -L_EBADF;
        else { LT->fds[a1] = 0; file_close(f); ret = 0; }
        break;
    }
    case 4:   /* stat */
    case 6: { /* lstat */
        char path[PATH_MAX];
        if (!luok(a2, sizeof(struct linux_stat))) { ret = -L_EFAULT; break; }
        if ((ret = resolve_at(AT_FDCWD, a1, path)) < 0) break;
        if (is_virtual_etc(path)) {
            struct lum_stat dm = { .ino = 9999, .type = FT_FILE, .size = 96, .mode = 0644 };
            fill_stat_from_lum(&dm, (struct linux_stat *)a2);
            ret = 0;
            break;
        }
        uint32_t ino;
        if ((ret = fs_resolve(path, &ino)) < 0) break;
        struct lum_stat st;
        if ((ret = fs_stat_ino(ino, &st)) < 0) break;
        fill_stat_from_lum(&st, (struct linux_stat *)a2);
        ret = 0;
        break;
    }
    case 5: { /* fstat */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (!luok(a2, sizeof(struct linux_stat))) { ret = -L_EFAULT; break; }
        fill_stat_special(f, (struct linux_stat *)a2);
        ret = 0;
        break;
    }
    case 7:   /* poll */
    case 271: /* ppoll */ {
        if (a2 > 256 || (a2 > 0 && !luok(a1, a2 * sizeof(struct linux_pollfd)))) { ret = -L_EFAULT; break; }
        int64_t tmo = -1;
        if (nr == 7) {
            tmo = (int32_t)a3;
        } else if (a3) {
            if (!luok(a3, sizeof(struct linux_timespec))) { ret = -L_EFAULT; break; }
            const struct linux_timespec *ts = (const void *)a3;
            tmo = ts->tv_sec * 1000 + ts->tv_nsec / 1000000;
        }
        ret = lsys_poll_common((struct linux_pollfd *)a1, a2, tmo);
        break;
    }
    case 8: { /* lseek */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (f->kind != F_FILE && f->kind != F_MEMBUF && f->kind != F_DIR && f->kind != F_SHMFILE) { ret = -L_ESPIPE; break; }
        uint64_t sz = 0;
        if (f->kind == F_FILE) { struct lum_stat st; fs_stat_ino(f->ino, &st); sz = st.size; }
        else if (f->kind == F_MEMBUF) sz = f->memlen;
        else if (f->kind == F_SHMFILE && f->priv) sz = ((struct shmfile *)f->priv)->size;
        int64_t base = a3 == SEEK_SET ? 0 : a3 == SEEK_CUR ? (int64_t)f->off : (int64_t)sz;
        if (base + (int64_t)a2 < 0) { ret = -L_EINVAL; break; }
        f->off = (uint64_t)(base + (int64_t)a2);
        ret = (int64_t)f->off;
        break;
    }
    case 9: /* mmap */
        ret = lsys_mmap(a1, a2, a3, a4, (int64_t)a5, a6);
        break;
    case 29: ret = lsys_shmget((int)a1, a2, (int)a3); break;           /* shmget */
    case 30: ret = lsys_shmat((int)a1, a2, (int)a3); break;            /* shmat */
    case 31: ret = lsys_shmctl((int)a1, (int)a2 & ~0x100, a3); break;  /* shmctl (IPC_64 bayragi atilir) */
    case 67: ret = lsys_shmdt(a1); break;                              /* shmdt */
    case 10: { /* mprotect */
        uint64_t len = ALIGN_UP(a2, PAGE_SIZE);
        uint64_t fl = PTE_U | ((a3 & PROT_WRITE) ? PTE_W : 0) | ((a3 & PROT_EXEC) ? 0 : PTE_NX);
        for (uint64_t pg = ALIGN_DOWN(a1, PAGE_SIZE); pg < a1 + len; pg += PAGE_SIZE) {
            if (a3 == 0) vmm_protect_none(current->cr3, pg);
            else vmm_protect(current->cr3, pg, fl);
        }
        ret = 0;
        break;
    }
    case 11: { /* munmap */
        uint64_t len = ALIGN_UP(a2, PAGE_SIZE);
        for (uint64_t pg = ALIGN_DOWN(a1, PAGE_SIZE); pg < a1 + len; pg += PAGE_SIZE)
            if (pg >= USER_BASE && pg < 0x0000400000000000ULL)
                vmm_unmap_free(current->cr3, pg);
        shm_map_drop(current->cr3, ALIGN_DOWN(a1, PAGE_SIZE), len + PAGE_SIZE);
        fmap_drop(current->cr3, ALIGN_DOWN(a1, PAGE_SIZE), len + PAGE_SIZE);
        ret = 0;
        break;
    }
    case 12: { /* brk */
        if (a1 == 0 || a1 < LT->brk_start || a1 > USER_HEAP_MAX) {
            ret = (int64_t)LT->brk;
            break;
        }
        if (a1 > LT->brk) {
            for (uint64_t pg = ALIGN_UP(LT->brk, PAGE_SIZE); pg < ALIGN_UP(a1, PAGE_SIZE); pg += PAGE_SIZE)
                if (vmm_alloc_page(current->cr3, pg) < 0) { ret = (int64_t)LT->brk; goto done; }
        }
        LT->brk = a1;
        ret = (int64_t)LT->brk;
        break;
    }
    case 13: /* rt_sigaction */
        if (a3 && luok(a3, 32)) memset((void *)a3, 0, 32);
        ret = 0;
        break;
    case 14: /* rt_sigprocmask */
        if (a3 && luok(a3, 8)) *(uint64_t *)a3 = 0;
        ret = 0;
        break;
    case 16: { /* ioctl */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (a2 == 0x5413 /* TIOCGWINSZ */) {
            if (f->kind != F_CONSOLE) { ret = -L_ENOTTY; break; }
            if (!luok(a3, 8)) { ret = -L_EFAULT; break; }
            uint16_t *ws = (uint16_t *)a3;
            ws[0] = 30; ws[1] = 100; ws[2] = 800; ws[3] = 480;
            ret = 0;
        } else if (a2 == 0x5421 /* FIONBIO */) {
            if (!luok(a3, 4)) { ret = -L_EFAULT; break; }
            if (*(int32_t *)a3) f->flags |= O_NONBLOCK;
            else f->flags &= ~O_NONBLOCK;
            ret = 0;
        } else if (a2 == 0x541B /* FIONREAD */) {
            if (!luok(a3, 4)) { ret = -L_EFAULT; break; }
            int avail = 0;
            if (f->kind == F_SOCK_TCP) { int64_t p = net_k_tcp_poll((int)f->ino); if (p > 0) avail = (int)p; }
            *(int32_t *)a3 = avail;
            ret = 0;
        } else {
            ret = -L_ENOTTY;
        }
        break;
    }
    case 17: /* pread64 */
        if (!luok(a2, a3)) ret = -L_EFAULT;
        else ret = lsys_read_fd(lfd_get((int64_t)a1), (void *)a2, a3, true, a4);
        break;
    case 18: /* pwrite64 */
        if (!luok(a2, a3)) ret = -L_EFAULT;
        else ret = lsys_write_fd(lfd_get((int64_t)a1), (const void *)a2, a3, true, a4);
        break;
    case 19: /* readv */ {
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (a3 > 1024 || !luok(a2, a3 * sizeof(struct linux_iovec))) { ret = -L_EFAULT; break; }
        const struct linux_iovec *iov = (const void *)a2;
        int64_t total = 0;
        for (uint64_t i = 0; i < a3; i++) {
            if (!iov[i].iov_len) continue;
            if (!luok(iov[i].iov_base, iov[i].iov_len)) { ret = total ? total : -L_EFAULT; goto done; }
            int64_t n = lsys_read_fd(f, (void *)iov[i].iov_base, iov[i].iov_len, false, 0);
            if (n < 0) { ret = total ? total : n; goto done; }
            total += n;
            if ((uint64_t)n < iov[i].iov_len) break;
        }
        ret = total;
        break;
    }
    case 20: /* writev */ {
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (a3 > 1024 || !luok(a2, a3 * sizeof(struct linux_iovec))) { ret = -L_EFAULT; break; }
        const struct linux_iovec *iov = (const void *)a2;
        int64_t total = 0;
        for (uint64_t i = 0; i < a3; i++) {
            if (!iov[i].iov_len) continue;
            if (!luok(iov[i].iov_base, iov[i].iov_len)) { ret = total ? total : -L_EFAULT; goto done; }
            int64_t n = lsys_write_fd(f, (const void *)iov[i].iov_base, iov[i].iov_len, false, 0);
            if (n < 0) { ret = total ? total : n; goto done; }
            total += n;
        }
        ret = total;
        break;
    }
    case 21: /* access */
    case 269: /* faccessat */
    case 439: /* faccessat2 */ {
        char path[PATH_MAX];
        int64_t dfd = (nr == 21) ? AT_FDCWD : (int64_t)a1;
        uint64_t up = (nr == 21) ? a1 : a2;
        if ((ret = resolve_at(dfd, up, path)) < 0) break;
        if (is_virtual_etc(path) || !strcmp(path, "/dev/null") || !strcmp(path, "/dev/urandom")) {
            ret = 0; break;
        }
        uint32_t ino;
        ret = fs_resolve(path, &ino) == 0 ? 0 : -L_ENOENT;
        break;
    }
    case 22: /* pipe */
    case 293: /* pipe2 */ {
        if (!luok(a1, 8)) { ret = -L_EFAULT; break; }
        int64_t fl = (nr == 293) ? (int64_t)a2 : 0;
        struct file *rf, *wf;
        int64_t e = pipe_create(&rf, &wf, (fl & O_NONBLOCK) != 0);
        if (e < 0) { ret = e; break; }
        int fr = lfd_alloc_from(rf, 0);
        if (fr < 0) { file_close(rf); file_close(wf); ret = fr; break; }
        int fw = lfd_alloc_from(wf, 0);
        if (fw < 0) { LT->fds[fr] = 0; file_close(rf); file_close(wf); ret = fw; break; }
        ((int32_t *)a1)[0] = fr;
        ((int32_t *)a1)[1] = fw;
        ret = 0;
        break;
    }
    case 23:  /* select */
    case 270: /* pselect6 */ {
        int nfds = (int)a1;
        if (nfds < 0) { ret = -L_EINVAL; break; }
        if (nfds > MAX_FDS) nfds = MAX_FDS;
        size_t nwords = (size_t)((nfds + 63) / 64);
        uint64_t *rfds = a2 && luok(a2, nwords * 8) ? (uint64_t *)a2 : 0;
        uint64_t *wfds = a3 && luok(a3, nwords * 8) ? (uint64_t *)a3 : 0;
        uint64_t *efds = a4 && luok(a4, nwords * 8) ? (uint64_t *)a4 : 0;
        uint64_t r_in[8] = {0}, w_in[8] = {0}, r_out[8] = {0}, w_out[8] = {0};
        for (size_t w = 0; w < nwords && w < 8; w++) {
            if (rfds) r_in[w] = rfds[w];
            if (wfds) w_in[w] = wfds[w];
        }
        int64_t tmo = -1;
        if (a5) {
            if (nr == 23 && luok(a5, sizeof(struct linux_timeval))) {
                const struct linux_timeval *tv = (const void *)a5;
                tmo = tv->tv_sec * 1000 + tv->tv_usec / 1000;
            } else if (nr == 270 && luok(a5, sizeof(struct linux_timespec))) {
                const struct linux_timespec *ts = (const void *)a5;
                tmo = ts->tv_sec * 1000 + ts->tv_nsec / 1000000;
            }
        }
        struct linux_pollfd *pfds = kmalloc((size_t)(nfds ? nfds : 1) * sizeof(struct linux_pollfd));
        if (!pfds) { ret = -L_ENOMEM; break; }
        int np = 0;
        for (int fd = 0; fd < nfds; fd++) {
            int16_t ev = 0;
            if ((r_in[fd >> 6] >> (fd & 63)) & 1ULL) ev |= POLLIN;
            if ((w_in[fd >> 6] >> (fd & 63)) & 1ULL) ev |= POLLOUT;
            if (ev) { pfds[np].fd = fd; pfds[np].events = ev; pfds[np].revents = 0; np++; }
        }
        int64_t pr = lsys_poll_common(pfds, (uint64_t)np, tmo);
        if (pr < 0) { kfree(pfds); ret = pr; break; }
        int bits = 0;
        for (int i = 0; i < np; i++) {
            int fd = pfds[i].fd;
            if (((r_in[fd >> 6] >> (fd & 63)) & 1ULL) && (pfds[i].revents & (POLLIN | POLLHUP | POLLERR))) { r_out[fd >> 6] |= (1ULL << (fd & 63)); bits++; }
            if (((w_in[fd >> 6] >> (fd & 63)) & 1ULL) && (pfds[i].revents & (POLLOUT | POLLERR))) { w_out[fd >> 6] |= (1ULL << (fd & 63)); bits++; }
        }
        kfree(pfds);
        for (size_t w = 0; w < nwords && w < 8; w++) {
            if (rfds) rfds[w] = r_out[w];
            if (wfds) wfds[w] = w_out[w];
            if (efds) efds[w] = 0;
        }
        ret = bits;
        break;
    }
    case 24: /* sched_yield */
        schedule();
        ret = 0;
        break;
    case 25: /* mremap */
        ret = lsys_mremap(a1, a2, a3, a4);
        break;
    case 26: /* msync */
    case 27: /* mincore */
        ret = 0;
        break;
    case 28: { /* madvise */
        if (a3 == 4 /* MADV_DONTNEED */ && a1 >= USER_BASE && a1 + a2 <= USER_END) {
            uint64_t s = ALIGN_UP(a1, PAGE_SIZE), e = ALIGN_DOWN(a1 + a2, PAGE_SIZE);
            for (uint64_t pg = s; pg < e; pg += PAGE_SIZE)
                vmm_decommit_lazy(current->cr3, pg);
        }
        ret = 0;
        break;
    }
    case 32: { /* dup */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        int nfd = lfd_alloc_from(f, 0);
        if (nfd >= 0) f->refs++;
        ret = nfd;
        break;
    }
    case 33:  /* dup2 */
    case 292: /* dup3 */ {
        struct file *f = lfd_get((int64_t)a1);
        if (!f || (int64_t)a2 < 0 || (int64_t)a2 >= MAX_FDS) { ret = -L_EBADF; break; }
        if (a1 == a2) { ret = (nr == 292) ? -L_EINVAL : (int64_t)a2; break; }
        if (LT->fds[a2]) { file_close(LT->fds[a2]); LT->fds[a2] = 0; }
        f->refs++;
        LT->fds[a2] = f;
        ret = (int64_t)a2;
        break;
    }
    case 35:  /* nanosleep */
    case 230: /* clock_nanosleep */ {
        uint64_t tp = (nr == 35) ? a1 : a3;
        if (!luok(tp, sizeof(struct linux_timespec))) { ret = -L_EFAULT; break; }
        const struct linux_timespec *ts = (const void *)tp;
        uint64_t ms = (uint64_t)ts->tv_sec * 1000ULL + (uint64_t)(ts->tv_nsec + 999999) / 1000000ULL;
        if (ms > 0) task_sleep_ms(ms);
        ret = 0;
        break;
    }
    case 39:  /* getpid */
        ret = current->tgl->pid;
        break;
    case 186: /* gettid */
        ret = current->pid;
        break;
    case 41: { /* socket */
        int domain = (int)a1;
        int type   = (int)a2 & 0xFF;
        int fl     = ((a2 & 04000) ? O_NONBLOCK : 0) | O_RDWR;
        if (domain == 1 /* AF_UNIX */) {
            struct usock *u = kcalloc(1, sizeof *u);
            if (!u) { ret = -L_ENOMEM; break; }
            ret = new_evfile(F_USOCK, u, (a2 & 04000) != 0);
            break;
        }
        if (domain != 2 /* AF_INET */) { ret = -L_EAFNOSUPPORT; break; }
        struct file *f = kcalloc(1, sizeof *f);
        if (!f) { ret = -L_ENOMEM; break; }
        f->refs = 1;
        f->flags = fl;
        if (type == 1 /* SOCK_STREAM */) {
            f->kind = F_SOCK_TCP;
            f->ino  = 0xFFFFFFFFu;  /* henuz connect edilmedi */
        } else if (type == 2 /* SOCK_DGRAM */) {
            int u = net_k_udp_open();
            if (u < 0) { kfree(f); ret = u; break; }
            f->kind = F_SOCK_UDP;
            f->ino  = (uint32_t)u;
        } else {
            kfree(f);
            ret = -L_EINVAL;
            break;
        }
        int fd = lfd_alloc_from(f, 0);
        if (fd < 0) { file_close(f); }
        ret = fd;
        break;
    }
    case 42: { /* connect */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (f->kind == F_USOCK) {
            char nm[112];
            ret = un_name(a2, a3, nm, sizeof nm);
            if (ret == 0) ret = usock_connect(f, nm);
            break;
        }
        if (a3 < 16 || !luok(a2, 16)) { ret = -L_EFAULT; break; }
        const struct linux_sockaddr_in *sa = (const void *)a2;
        if (sa->sin_family != 2) { ret = -L_EAFNOSUPPORT; break; }
        uint32_t ip   = bswap32(sa->sin_addr);
        uint16_t port = bswap16(sa->sin_port);
        if (ip == 0x7F000001u && port == 53) ip = net_dns_ip();
        if (f->kind == F_SOCK_TCP && ip == 0x7F000001u) {
            char nm[32];
            ksnprintf(nm, sizeof nm, "@tcp:%u", port);
            ret = usock_connect(f, nm);
            if (ret == 0) f->ino = port;
            break;
        }
        if (f->kind == F_SOCK_TCP) {
            if (f->ino != 0xFFFFFFFFu) net_k_tcp_close((int)f->ino);
            int64_t s = net_k_tcp_connect(ip, port);
            if (s < 0) { ret = -L_ECONNREFUSED; break; }
            f->ino = (uint32_t)s;
            ret = 0;
        } else if (f->kind == F_SOCK_UDP) {
            ret = net_k_udp_connect((int)f->ino, ip, port);
        } else {
            ret = -L_EINVAL;
        }
        break;
    }
    case 44: { /* sendto */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (!luok(a2, a3)) { ret = -L_EFAULT; break; }
        if (f->kind == F_SOCK_UDP && a5 && a6 >= 16) {
            if (!luok(a5, 16)) { ret = -L_EFAULT; break; }
            const struct linux_sockaddr_in *sa = (const void *)a5;
            uint32_t ip = bswap32(sa->sin_addr);
            uint16_t port = bswap16(sa->sin_port);
            if (ip == 0x7F000001u && port == 53) ip = net_dns_ip();
            ret = net_k_udp_sendto((int)f->ino, ip, port, (const void *)a2, (int)a3);
        } else {
            ret = lsys_write_fd(f, (const void *)a2, a3, false, 0);
        }
        break;
    }
    case 45: { /* recvfrom */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (!luok(a2, a3)) { ret = -L_EFAULT; break; }
        if (f->kind == F_SOCK_UDP) {
            uint32_t sip = 0; uint16_t sport = 0;
            ret = net_k_udp_recvfrom((int)f->ino, (void *)a2, (int)a3, &sip, &sport, (f->flags & O_NONBLOCK) != 0);
            if (ret >= 0 && a5 && a6 && luok(a6, 4)) {
                uint32_t alen = *(uint32_t *)a6;
                if (alen >= 16 && luok(a5, 16)) {
                    struct linux_sockaddr_in *sa = (void *)a5;
                    memset(sa, 0, sizeof *sa);
                    sa->sin_family = 2;
                    sa->sin_port   = bswap16(sport);
                    sa->sin_addr   = bswap32(sip);
                }
                *(uint32_t *)a6 = 16;
            }
        } else {
            ret = lsys_read_fd(f, (void *)a2, a3, false, 0);
        }
        break;
    }
    case 46: { /* sendmsg */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || !luok(a2, sizeof(struct linux_msghdr))) { ret = -L_EFAULT; break; }
        const struct linux_msghdr *mh = (const void *)a2;
        if (mh->msg_iovlen > 64 || !luok(mh->msg_iov, mh->msg_iovlen * sizeof(struct linux_iovec))) { ret = -L_EFAULT; break; }
        const struct linux_iovec *iov = (const void *)mh->msg_iov;
        /* SCM_RIGHTS: tanitcilari karsi tarafin okuma borusuna bagla */
        if (f->kind == F_SOCKPAIR && f->pipe_w && mh->msg_control && mh->msg_controllen >= 16 &&
            luok(mh->msg_control, mh->msg_controllen)) {
            const uint8_t *cb = (const uint8_t *)mh->msg_control;
            uint64_t co = 0;
            while (co + 16 <= mh->msg_controllen) {
                uint64_t clen = *(const uint64_t *)(cb + co);
                int32_t lvl = *(const int32_t *)(cb + co + 8), typ = *(const int32_t *)(cb + co + 12);
                if (clen < 16 || co + clen > mh->msg_controllen) break;
                if (lvl == 1 /* SOL_SOCKET */ && typ == 1 /* SCM_RIGHTS */) {
                    int n = (int)((clen - 16) / 4);
                    for (int k = 0; k < n; k++) {
                        struct file *xf = lfd_get(*(const int32_t *)(cb + co + 16 + 4 * k));
                        if (!xf) { ret = -L_EBADF; goto done; }
                        xf->refs++;
                        if (pipe_fd_push(f->pipe_w, xf) < 0) { file_close(xf); ret = -L_ENOMEM; goto done; }
                    }
                }
                co += (clen + 7) & ~7ULL;
            }
        }
        uint8_t pkt[1460];
        size_t tot = 0;
        for (uint64_t i = 0; i < mh->msg_iovlen; i++) {
            if (!luok(iov[i].iov_base, iov[i].iov_len)) { ret = -L_EFAULT; goto done; }
            if (f->kind == F_SOCK_UDP) {
                size_t cp = iov[i].iov_len < sizeof(pkt) - tot ? iov[i].iov_len : sizeof(pkt) - tot;
                memcpy(pkt + tot, (const void *)iov[i].iov_base, cp);
                tot += cp;
            } else {
                int64_t w = lsys_write_fd(f, (const void *)iov[i].iov_base, iov[i].iov_len, false, 0);
                if (w < 0) { ret = tot ? (int64_t)tot : w; goto done; }
                tot += (size_t)w;
            }
        }
        if (f->kind == F_SOCK_UDP) {
            uint32_t ip = 0; uint16_t port = 0;
            if (mh->msg_name && mh->msg_namelen >= 16 && luok(mh->msg_name, 16)) {
                const struct linux_sockaddr_in *sa = (const void *)mh->msg_name;
                ip = bswap32(sa->sin_addr);
                port = bswap16(sa->sin_port);
                if (ip == 0x7F000001u && port == 53) ip = net_dns_ip();
            }
            ret = net_k_udp_sendto((int)f->ino, ip, port, pkt, (int)tot);
        } else {
            ret = (int64_t)tot;
        }
        break;
    }
    case 47: { /* recvmsg */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || !luok(a2, sizeof(struct linux_msghdr))) { ret = -L_EFAULT; break; }
        struct linux_msghdr *mh = (void *)a2;
        if (mh->msg_iovlen == 0 || !luok(mh->msg_iov, sizeof(struct linux_iovec))) { ret = 0; break; }
        const struct linux_iovec *iov = (const void *)mh->msg_iov;
        if (!luok(iov[0].iov_base, iov[0].iov_len)) { ret = -L_EFAULT; break; }
        if (f->kind == F_SOCK_UDP) {
            uint32_t sip = 0; uint16_t sport = 0;
            ret = net_k_udp_recvfrom((int)f->ino, (void *)iov[0].iov_base, (int)iov[0].iov_len,
                                     &sip, &sport, (f->flags & O_NONBLOCK) != 0);
            if (ret >= 0 && mh->msg_name && mh->msg_namelen >= 16 && luok(mh->msg_name, 16)) {
                struct linux_sockaddr_in *sa = (void *)mh->msg_name;
                memset(sa, 0, sizeof *sa);
                sa->sin_family = 2; sa->sin_port = bswap16(sport); sa->sin_addr = bswap32(sip);
                mh->msg_namelen = 16;
            }
        } else {
            mh->msg_flags = 0;
            ret = lsys_read_fd(f, (void *)iov[0].iov_base, iov[0].iov_len, false, 0);
            /* SCM_RIGHTS teslimi */
            uint64_t clen = 0;
            if (ret > 0 && f->kind == F_SOCKPAIR && f->pipe && pipe_fd_pending(f->pipe)) {
                uint64_t cap = (mh->msg_control && luok(mh->msg_control, mh->msg_controllen)) ? mh->msg_controllen : 0;
                uint8_t *cb = (uint8_t *)mh->msg_control;
                int n = 0, maxn = cap >= 20 ? (int)((cap - 16) / 4) : 0;
                struct file *xf;
                while (n < maxn && (xf = pipe_fd_take(f->pipe))) {
                    int nfd = lfd_alloc_from(xf, 0);
                    if (nfd < 0) { file_close(xf); break; }
                    *(int32_t *)(cb + 16 + 4 * n) = nfd;
                    n++;
                }
                while ((xf = pipe_fd_take(f->pipe))) { file_close(xf); mh->msg_flags |= 8; /* MSG_CTRUNC */ }
                if (n) {
                    *(uint64_t *)cb = 16 + 4 * (uint64_t)n;
                    *(int32_t *)(cb + 8) = 1;
                    *(int32_t *)(cb + 12) = 1;
                    clen = (16 + 4 * (uint64_t)n + 7) & ~7ULL;
                    if (clen > cap) clen = cap;
                }
            }
            mh->msg_controllen = clen;
        }
        break;
    }
    case 48: /* shutdown */
        ret = 0;
        break;
    case 49: { /* bind */
        struct file *f = lfd_get((int64_t)a1);
        if (f && f->kind == F_USOCK) {
            struct usock *u = f->priv;
            ret = un_name(a2, a3, u->name, sizeof u->name);
            if (ret == 0 && ul_find(u->name)) ret = -98;          /* EADDRINUSE */
            break;
        }
        if (f && f->kind == F_SOCK_TCP && a3 >= 16 && luok(a2, 16)) {
            const struct linux_sockaddr_in *sa = (const void *)a2;
            static uint16_t next_ephem = 42000;
            uint16_t port = bswap16(sa->sin_port);
            if (!port) port = ++next_ephem;
            char nm[32];
            ksnprintf(nm, sizeof nm, "@tcp:%u", port);
            if (ul_find(nm)) { ret = -98; break; }
            struct usock *u = kcalloc(1, sizeof *u);
            if (!u) { ret = -L_ENOMEM; break; }
            strlcpy(u->name, nm, sizeof u->name);
            f->kind = F_USOCK;
            f->priv = u;
            f->ino  = port;
            ret = 0;
            break;
        }
        ret = 0;
        break;
    }
    case 50: { /* listen */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (f->kind == F_USOCK_LISTEN) { ret = 0; break; }
        if (f->kind != F_USOCK || !((struct usock *)f->priv)->name[0]) { ret = -L_EINVAL; break; }
        struct file *lf = usock_listen(((struct usock *)f->priv)->name);
        if (!lf) { ret = -98; break; }
        /* dinleyiciyi ayni dosya nesnesine tasi (fd degismez) */
        kfree(f->priv);
        f->kind = F_USOCK_LISTEN;
        f->priv = lf->priv;
        lf->priv = 0;
        kfree(lf);
        ret = 0;
        break;
    }
    case 43:  /* accept */
    case 288: { /* accept4 */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || f->kind != F_USOCK_LISTEN) { ret = f ? -L_EINVAL : -L_EBADF; break; }
        for (;;) {
            struct file *s2 = usock_accept(f);
            if (s2) {
                s2->ino = f->ino;
                if (nr == 288 && (a4 & 04000)) s2->flags |= O_NONBLOCK;
                int fd = lfd_alloc_from(s2, 0);
                if (fd < 0) { file_close(s2); ret = fd; break; }
                if (f->ino && a2 && a3 && luok(a3, 4) && *(uint32_t *)a3 >= 16 && luok(a2, 16)) {
                    struct linux_sockaddr_in *sa = (void *)a2;
                    memset(sa, 0, sizeof *sa);
                    sa->sin_family = 2;
                    sa->sin_port   = bswap16((uint16_t)f->ino);
                    sa->sin_addr   = bswap32(0x7F000001u);
                    *(uint32_t *)a3 = 16;
                } else if (a2 && a3 && luok(a3, 4) && luok(a2, 2)) {
                    *(uint16_t *)a2 = 1; *(uint32_t *)a3 = 2;
                }
                ret = fd;
                break;
            }
            if (f->flags & O_NONBLOCK) { ret = -L_EAGAIN; break; }
            if (current->killed) { ret = -L_EINTR; break; }
            task_block_timeout(f->priv, 100);
        }
        break;
    }
    case 54: /* setsockopt */
        ret = 0;
        break;
    case 51: /* getsockname */
    case 52: /* getpeername */ {
        struct file *sf = lfd_get((int64_t)a1);
        if (sf && (sf->kind == F_SOCKPAIR || sf->kind >= F_USOCK)) {
            if (sf->ino && a2 && a3 && luok(a3, 4) && *(uint32_t *)a3 >= 16 && luok(a2, 16)) {
                struct linux_sockaddr_in *sa = (void *)a2;
                memset(sa, 0, sizeof *sa);
                sa->sin_family = 2;
                sa->sin_port   = bswap16((uint16_t)sf->ino);
                sa->sin_addr   = bswap32(0x7F000001u);
                *(uint32_t *)a3 = 16;
            } else if (a2 && a3 && luok(a3, 4) && luok(a2, 2)) {
                *(uint16_t *)a2 = 1; *(uint32_t *)a3 = 2;
            }
            ret = 0;
            break;
        }
        if (a2 && a3 && luok(a3, 4) && *(uint32_t *)a3 >= 16 && luok(a2, 16)) {
            struct linux_sockaddr_in *sa = (void *)a2;
            memset(sa, 0, sizeof *sa);
            sa->sin_family = 2;
            sa->sin_addr = bswap32(net_my_ip());
            *(uint32_t *)a3 = 16;
        }
        ret = 0;
        break;
    }
    case 53: { /* socketpair */
        if (!luok(a4, 8)) { ret = -L_EFAULT; break; }
        bool nb = (a2 & 04000) != 0;
        struct file *r1, *w1, *r2, *w2;
        if (pipe_create(&r1, &w1, nb) < 0) { ret = -L_ENOMEM; break; }
        if (pipe_create(&r2, &w2, nb) < 0) { file_close(r1); file_close(w1); ret = -L_ENOMEM; break; }
        struct file *s0 = kcalloc(1, sizeof *s0), *s1 = kcalloc(1, sizeof *s1);
        if (!s0 || !s1) {
            kfree(s0); kfree(s1); file_close(r1); file_close(w1); file_close(r2); file_close(w2);
            ret = -L_ENOMEM; break;
        }
        s0->kind = F_SOCKPAIR; s0->refs = 1; s0->flags = O_RDWR | (nb ? O_NONBLOCK : 0); s0->pipe = r1->pipe; s0->pipe_w = w2->pipe;
        s1->kind = F_SOCKPAIR; s1->refs = 1; s1->flags = O_RDWR | (nb ? O_NONBLOCK : 0); s1->pipe = r2->pipe; s1->pipe_w = w1->pipe;
        kfree(r1); kfree(w1); kfree(r2); kfree(w2);
        int fd0 = lfd_alloc_from(s0, 0);
        if (fd0 < 0) { file_close(s0); file_close(s1); ret = fd0; break; }
        int fd1 = lfd_alloc_from(s1, 0);
        if (fd1 < 0) { LT->fds[fd0] = 0; file_close(s0); file_close(s1); ret = fd1; break; }
        ((int32_t *)a4)[0] = fd0;
        ((int32_t *)a4)[1] = fd1;
        ret = 0;
        break;
    }
    case 55: { /* getsockopt */
        if (!a4 || !a5 || !luok(a5, 4) || *(uint32_t *)a5 < 4 || !luok(a4, *(uint32_t *)a5)) { ret = -L_EFAULT; break; }
        struct file *sf = lfd_get((int64_t)a1);
        if (!sf) { ret = -L_EBADF; break; }
        int32_t v = 0;
        if (a2 == 1 /* SOL_SOCKET */) {
            switch (a3) {
            case 3:  v = 1; break;                        /* SO_TYPE: SOCK_STREAM */
            case 7:  case 8: v = 212992; break;           /* SO_SNDBUF / SO_RCVBUF */
            case 39: v = (sf->kind == F_SOCK_TCP || sf->kind == F_SOCK_UDP) ? 2 : 1; break; /* SO_DOMAIN */
            case 17: {                                    /* SO_PEERCRED: struct ucred */
                if (*(uint32_t *)a5 < 12) { ret = -L_EINVAL; goto done; }
                int32_t *u = (int32_t *)a4;
                u[0] = current->tgl->pid; u[1] = current->uid; u[2] = current->uid;
                *(uint32_t *)a5 = 12;
                ret = 0;
                goto done;
            }
            default: v = 0; break;                        /* SO_ERROR vb. */
            }
        }
        *(int32_t *)a4 = v;
        *(uint32_t *)a5 = 4;
        ret = 0;
        break;
    }
    case 56: /* clone */
        /* CLONE_VM (+CLONE_THREAD): is parcacigi; vfork ve fork: kopya adres alani */
        if (a1 & 0x00000100 /* CLONE_VM */) {
            if (a1 & 0x00004000 /* CLONE_VFORK */) ret = task_vfork(r, a2);
            else ret = task_thread(r, a1, a2, a3, r->r10, r->r8);
        } else {
            ret = task_fork(r);
        }
        break;
    case 57: /* fork */
    case 58: /* vfork */
        ret = task_fork(r);
        break;
    case 59: /* execve */
        ret = lsys_execve(r, a1, a2, a3);
        break;
    case 60:  /* exit: yalnizca bu is parcacigi */
        task_exit((int)a1);
    case 231: /* exit_group */
        task_exit_group((int)a1);
    case 61: { /* wait4 */
        int code = 0;
        bool nohang = (a3 & 1 /* WNOHANG */) != 0;
        int wpid = task_wait_ex((int)(int32_t)a1, &code, nohang);
        if (wpid > 0 && a2 && luok(a2, 4))
            *(int32_t *)a2 = (code & 0xFF) << 8;
        ret = wpid;
        break;
    }
    case 62: /* kill */
        if (a2 == 0) {                                   /* sinyal 0: yalnizca varlik denetimi */
            ret = task_exists((int)a1) ? 0 : -L_ESRCH;
        } else if (a2 == 17 || a2 == 28 || a2 == 23 || a2 == 18) {
            ret = task_exists((int)a1) ? 0 : -L_ESRCH;   /* SIGCHLD/SIGWINCH/SIGURG/SIGCONT: yok say */
        } else {
            ret = task_kill((int)a1);
        }
        break;
    case 247: { /* waitid(idtype, id, siginfo, options) */
        int code = 0;
        bool nohang = (a4 & 1) != 0, nowait = (a4 & 0x01000000) != 0;
        int want = (a1 == 1 /* P_PID */) ? (int)a2 : -1;
        if (a1 != 0 && a1 != 1) { ret = -L_EINVAL; break; }
        int wpid = task_wait_flags(want, &code, nohang, nowait);
        if (wpid < 0) { ret = wpid == -E_CHILD ? -L_ECHILD : wpid == -E_INTR ? -L_EINTR : -L_EINVAL; break; }
        if (a3 && luok(a3, 128)) {
            int32_t *si = (int32_t *)a3;
            memset(si, 0, 128);
            if (wpid > 0) {
                bool sig = code == 139 || code == 130;
                si[0] = 17;                              /* SIGCHLD */
                si[2] = sig ? 2 /* CLD_KILLED */ : 1;     /* CLD_EXITED */
                si[4] = wpid;
                si[5] = current->uid;
                si[6] = sig ? (code == 139 ? 11 : 9) : (code & 0xFF);
            }
        }
        ret = 0;
        break;
    }
    case 63: { /* uname */
        if (!luok(a1, 6 * 65)) { ret = -L_EFAULT; break; }
        char *u = (char *)a1;
        memset(u, 0, 6 * 65);
        strlcpy(u + 0 * 65, "Linux", 65);
        strlcpy(u + 1 * 65, "LumanovPC", 65);
        strlcpy(u + 2 * 65, "6.6.0-lumanov-" LUM_VERSION, 65);
        strlcpy(u + 3 * 65, "#1 SMP LumanovOS", 65);
        strlcpy(u + 4 * 65, "x86_64", 65);
        strlcpy(u + 5 * 65, "localdomain", 65);
        ret = 0;
        break;
    }
    case 72: { /* fcntl */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (a2 == 0 /* F_DUPFD */ || a2 == 1030 /* F_DUPFD_CLOEXEC */) {
            int nfd = lfd_alloc_from(f, (int)a3);
            if (nfd >= 0) f->refs++;
            ret = nfd;
        } else if (a2 == 1 /* F_GETFD */ || a2 == 2 /* F_SETFD */) {
            ret = 0;
        } else if (a2 == 3 /* F_GETFL */) {
            ret = f->flags;
        } else if (a2 == 4 /* F_SETFL */) {
            f->flags = (f->flags & ~O_NONBLOCK) | ((int)a3 & O_NONBLOCK);
            ret = 0;
        } else if (a2 == 5 /* F_GETLK */) {
            if (a3 && luok(a3, 2)) *(int16_t *)a3 = 2; /* F_UNLCK */
            ret = 0;
        } else {
            ret = 0;
        }
        break;
    }
    case 73: /* flock */
        ret = 0;
        break;
    case 74: /* fsync */
    case 75: /* fdatasync */
        fs_sync();
        ret = 0;
        break;
    case 76: { /* truncate */
        char path[PATH_MAX];
        if ((ret = resolve_at(AT_FDCWD, a1, path)) < 0) break;
        uint32_t ino;
        if ((ret = fs_resolve(path, &ino)) < 0) break;
        ret = fs_resize(ino, a2);
        break;
    }
    case 77: { /* ftruncate */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        if (f->kind == F_SHMFILE && f->priv) ret = shmfile_resize(f->priv, a2);
        else if (f->kind == F_FILE) ret = fs_resize(f->ino, a2);
        else ret = -L_EINVAL;
        break;
    }
    case 285: { /* fallocate */
        struct file *f = lfd_get((int64_t)a1);
        if (!f) { ret = -L_EBADF; break; }
        uint64_t need = a3 + a4;
        if (f->kind == F_SHMFILE && f->priv) {
            struct shmfile *sf = f->priv;
            ret = need > sf->size ? shmfile_resize(sf, need) : 0;
        } else if (f->kind == F_FILE) {
            struct lum_stat st;
            if (fs_stat_ino(f->ino, &st) == 0 && need > st.size) ret = fs_resize(f->ino, need);
            else ret = 0;
        } else ret = 0;
        break;
    }
    case 79: { /* getcwd */
        size_t n = strlen(LT->cwd) + 1;
        if (!luok(a1, a2)) { ret = -L_EFAULT; break; }
        if (a2 < n) { ret = -L_ERANGE; break; }
        memcpy((void *)a1, LT->cwd, n);
        ret = (int64_t)n;
        break;
    }
    case 80: { /* chdir */
        char path[PATH_MAX];
        if ((ret = resolve_at(AT_FDCWD, a1, path)) < 0) break;
        uint32_t ino;
        if ((ret = fs_resolve(path, &ino)) < 0) break;
        struct lum_stat st;
        fs_stat_ino(ino, &st);
        if (st.type != FT_DIR) { ret = -L_ENOTDIR; break; }
        strlcpy(LT->cwd, path, PATH_MAX);
        ret = 0;
        break;
    }
    case 82:  /* rename */
    case 264: /* renameat */ {
        char p1[PATH_MAX], p2[PATH_MAX];
        if (nr == 82) {
            if ((ret = resolve_at(AT_FDCWD, a1, p1)) < 0) break;
            if ((ret = resolve_at(AT_FDCWD, a2, p2)) < 0) break;
        } else {
            if ((ret = resolve_at((int64_t)a1, a2, p1)) < 0) break;
            if ((ret = resolve_at((int64_t)a3, a4, p2)) < 0) break;
        }
        ret = fs_rename(p1, p2);
        break;
    }
    case 83:  /* mkdir */
    case 258: /* mkdirat */ {
        char path[PATH_MAX];
        int64_t dfd = (nr == 83) ? AT_FDCWD : (int64_t)a1;
        uint64_t up = (nr == 83) ? a1 : a2;
        if ((ret = resolve_at(dfd, up, path)) < 0) break;
        ret = fs_create(path, FT_DIR, 0);
        if (ret == 0) { uint32_t ino; if (fs_resolve(path, &ino) == 0) fs_setattr(ino, current->uid, 0755); }
        break;
    }
    case 86:  /* link */
    case 265: /* linkat */ {
        char p1[PATH_MAX], p2[PATH_MAX];
        if (nr == 86) {
            if ((ret = resolve_at(AT_FDCWD, a1, p1)) < 0) break;
            if ((ret = resolve_at(AT_FDCWD, a2, p2)) < 0) break;
        } else {
            if ((ret = resolve_at((int64_t)a1, a2, p1)) < 0) break;
            if ((ret = resolve_at((int64_t)a3, a4, p2)) < 0) break;
        }
        ret = fs_clone(p1, p2);
        break;
    }
    case 84:  /* rmdir */
    case 87:  /* unlink */
    case 263: /* unlinkat */ {
        char path[PATH_MAX];
        int64_t dfd = (nr == 263) ? (int64_t)a1 : AT_FDCWD;
        uint64_t up = (nr == 263) ? a2 : a1;
        if ((ret = resolve_at(dfd, up, path)) < 0) break;
        if (!strncmp(path, "/dev/shm/", 9)) {
            struct shmfile *sf = shm_find(path + 9);
            if (sf) { shm_unname(sf); ret = 0; } else ret = -L_ENOENT;
            break;
        }
        ret = fs_unlink(path);
        break;
    }
    case 89:  /* readlink */
    case 267: /* readlinkat */ {
        char path[PATH_MAX];
        int64_t dfd = (nr == 267) ? (int64_t)a1 : AT_FDCWD;
        uint64_t up = (nr == 267) ? a2 : a1;
        uint64_t ub = (nr == 267) ? a3 : a2;
        uint64_t sz = (nr == 267) ? a4 : a3;
        if ((ret = resolve_at(dfd, up, path)) < 0) break;
        const char *target = 0;
        if (!strcmp(path, "/proc/self/exe") && current->exe_path[0]) {
            target = current->exe_path;
        } else if (!strncmp(path, "/proc/self/fd/", 14)) {
            int fdnum = 0;
            const char *p = path + 14;
            if (*p >= '0' && *p <= '9') {
                while (*p >= '0' && *p <= '9') { fdnum = fdnum * 10 + (*p - '0'); p++; }
                if (!*p) {
                    struct file *tf = lfd_get(fdnum);
                    if (tf && (tf->kind == F_DIR || tf->kind == F_FILE) && tf->membuf)
                        target = tf->membuf;
                }
            }
        }
        if (target) {
            size_t l = strlen(target);
            if (l > sz) l = sz;
            if (!luok(ub, l)) { ret = -L_EFAULT; break; }
            memcpy((void *)ub, target, l);
            ret = (int64_t)l;
        } else {
            ret = -L_EINVAL;
        }
        break;
    }
    case 90:  /* chmod */
    case 91:  /* fchmod */
    case 95:  /* umask */
    case 268: /* fchmodat */
        ret = 0;
        break;
    case 96: { /* gettimeofday */
        if (a1 && luok(a1, sizeof(struct linux_timeval))) {
            struct linux_timeval *tv = (void *)a1;
            uint64_t ms = pit_ticks() * 1000 / pit_hz();
            tv->tv_sec  = (int64_t)(time_boot() + ms / 1000);
            tv->tv_usec = (int64_t)((ms % 1000) * 1000);
        }
        ret = 0;
        break;
    }
    case 97:  /* getrlimit */
    case 302: /* prlimit64 */ {
        uint64_t outp = (nr == 97) ? a2 : a4;
        int res = (int)(nr == 97 ? a1 : a2);
        if (outp && luok(outp, 16)) {
            uint64_t *rl = (uint64_t *)outp;
            if (res == 7 /* RLIMIT_NOFILE */) { rl[0] = MAX_FDS; rl[1] = MAX_FDS; }
            else if (res == 3 /* RLIMIT_STACK */) { rl[0] = 4ULL << 20; rl[1] = 4ULL << 20; }
            else { rl[0] = ~0ULL; rl[1] = ~0ULL; }
        }
        ret = 0;
        break;
    }
    case 98: { /* getrusage */
        if (a2 && luok(a2, 144)) memset((void *)a2, 0, 144);
        ret = 0;
        break;
    }
    case 99: { /* sysinfo */
        if (!luok(a1, 112)) { ret = -L_EFAULT; break; }
        uint8_t *si = (uint8_t *)a1;
        memset(si, 0, 112);
        *(int64_t *)(si + 0)   = (int64_t)(pit_ticks() / pit_hz());
        *(uint64_t *)(si + 32) = pmm_total_pages() * PAGE_SIZE;
        *(uint64_t *)(si + 40) = (pmm_total_pages() - pmm_used_pages()) * PAGE_SIZE;
        *(uint16_t *)(si + 80) = (uint16_t)task_count();
        *(uint32_t *)(si + 104) = 1; /* mem_unit = 1 */
        ret = 0;
        break;
    }
    case 102: /* getuid */
    case 104: /* getgid */
    case 107: /* geteuid */
    case 108: /* getegid */
        ret = current->uid;
        break;
    case 105: /* setuid */
    case 106: /* setgid */
    case 112: /* setsid */
    case 131: /* sigaltstack */
    case 140: /* getpriority */
    case 141: /* setpriority */
    case 142: /* sched_setparam */
    case 143: /* sched_getparam */
    case 144: /* sched_setscheduler */
    case 145: /* sched_getscheduler */
    case 149: /* mlock */
    case 150: /* munlock */
    case 157: /* prctl */
    case 160: /* setrlimit */
    case 200: /* tkill */
    case 203: /* sched_setaffinity */
    case 221: /* fadvise64 */
    case 234: /* tgkill */
    case 235: /* utimes */
    case 254: /* inotify_add_watch */
    case 255: /* inotify_rm_watch */
    case 273: /* set_robust_list */
    case 280: /* utimensat */
        ret = (nr == 254) ? 1 : 0;
        break;
    case 253: /* inotify_init */
    case 294: { /* inotify_init1 */
        struct evfd *e = kcalloc(1, sizeof *e);
        if (!e) { ret = -L_ENOMEM; break; }
        ret = new_evfile(F_EVENTFD, e, 1);
        break;
    }
    case 319: /* memfd_create */
        ret = new_shmfile_fd((a2 & 1) ? 0 : 0);
        break;
    case 137: /* statfs */
    case 138: /* fstatfs */ {
        if (!luok(a2, 120)) { ret = -L_EFAULT; break; }
        if (nr == 138 && !lfd_get((int64_t)a1)) { ret = -L_EBADF; break; }
        if (nr == 137) {
            char spath[PATH_MAX];
            if ((ret = resolve_at(AT_FDCWD, a1, spath)) < 0) break;
        }
        struct lum_fsinfo fi;
        fs_info(&fi);
        uint64_t *sfs = (uint64_t *)a2;
        memset(sfs, 0, 120);
        sfs[0] = 0xEF53ULL;             /* EXT4_SUPER_MAGIC (yerel disk dosya sistemi) */
        sfs[1] = 4096;                  /* f_bsize */
        sfs[2] = fi.total_blocks;       /* f_blocks */
        sfs[3] = fi.free_blocks;        /* f_bfree */
        sfs[4] = fi.free_blocks;        /* f_bavail */
        sfs[5] = fi.total_inodes;       /* f_files */
        sfs[6] = fi.free_inodes;        /* f_ffree */
        sfs[8] = 57;                    /* f_namelen */
        sfs[9] = 4096;                  /* f_frsize */
        ret = 0;
        break;
    }
    case 110: /* getppid */
        ret = current->tgl->ppid;
        break;
    case 111: /* getpgrp */
        ret = current->pid;
        break;
    case 158: /* arch_prctl */
        if (a1 == 0x1002 /* ARCH_SET_FS */) {
            current->fs_base = a2;
            uint32_t lo = (uint32_t)a2, hi = (uint32_t)(a2 >> 32);
            __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000100u));
            ret = 0;
        } else if (a1 == 0x1003 /* ARCH_GET_FS */) {
            if (!luok(a2, 8)) { ret = -L_EFAULT; break; }
            *(uint64_t *)a2 = current->fs_base;
            ret = 0;
        } else {
            ret = -L_EINVAL;
        }
        break;
    case 201: { /* time */
        uint64_t t = time_now();
        if (a1 && luok(a1, 8)) *(uint64_t *)a1 = t;
        ret = (int64_t)t;
        break;
    }
    case 202: { /* futex */
        int op = (int)a2 & 0x7F;
        if (!luok(a1, 4)) { ret = -L_EFAULT; break; }
        volatile uint32_t *ua = (volatile uint32_t *)a1;
        if (op == 0 /* WAIT */ || op == 9 /* WAIT_BITSET */) {
            if (*ua != (uint32_t)a3) { ret = -L_EAGAIN; break; }
            uint64_t ms = 1000;                         /* zaman asimsiz: 1 sn'de bir yeniden dene */
            bool has_to = false;
            if (r->r10 && luok(r->r10, sizeof(struct linux_timespec))) {
                const struct linux_timespec *ts = (const void *)r->r10;
                uint64_t t = (uint64_t)ts->tv_sec * 1000ULL + (uint64_t)(ts->tv_nsec + 999999) / 1000000ULL;
                if (op == 9) {                           /* mutlak zaman (CLOCK_MONOTONIC) */
                    uint64_t now = pit_ticks() * 1000 / pit_hz();
                    t = t > now ? t - now : 0;
                }
                ms = t;
                has_to = true;
            }
            if (!ms) { ret = -110 /* ETIMEDOUT */; break; }
            bool to = task_block_timeout((void *)a1, ms);
            ret = current->killed ? -L_EINTR : (to && has_to) ? -110 : 0;
        } else if (op == 1 /* WAKE */ || op == 10 /* WAKE_BITSET */) {
            task_wakeup((void *)a1);
            ret = (int64_t)(a3 ? 1 : 0);
        } else if (op == 3 /* REQUEUE */ || op == 4 /* CMP_REQUEUE */) {
            if (op == 4 && *ua != (uint32_t)r->r9) { ret = -L_EAGAIN; break; }
            task_wakeup((void *)a1);                     /* bekleyenler yeniden kontrol eder */
            if (r->r8) task_wakeup((void *)r->r8);
            ret = 1;
        } else if (op == 5 /* WAKE_OP */) {
            uint64_t u2 = r->r8;
            uint32_t v3 = (uint32_t)r->r9;
            if (!luok(u2, 4)) { ret = -L_EFAULT; break; }
            volatile uint32_t *p2 = (volatile uint32_t *)u2;
            int o = (v3 >> 28) & 7, cmp = (v3 >> 24) & 15;
            uint32_t oparg = (v3 >> 12) & 0xFFF, cmparg = v3 & 0xFFF;
            if (v3 & (8u << 28)) oparg = 1u << oparg;
            uint32_t old = *p2, nv = old;
            switch (o) { case 0: nv = oparg; break; case 1: nv = old + oparg; break; case 2: nv = old | oparg; break; case 3: nv = old & ~oparg; break; case 4: nv = old ^ oparg; break; }
            *p2 = nv;
            task_wakeup((void *)a1);
            bool c = cmp == 0 ? old == cmparg : cmp == 1 ? old != cmparg : cmp == 2 ? (int)old < (int)cmparg :
                     cmp == 3 ? (int)old <= (int)cmparg : cmp == 4 ? (int)old > (int)cmparg : (int)old >= (int)cmparg;
            if (c) task_wakeup((void *)u2);
            ret = 1;
        } else {
            ret = -L_ENOSYS;
        }
        break;
    }
    case 204: { /* sched_getaffinity */
        if (!luok(a3, a2) || a2 < 8) { ret = -L_EINVAL; break; }
        memset((void *)a3, 0, (size_t)a2);
        uint32_t nc = smp_online_cpus();
        *(uint64_t *)a3 = nc >= 64 ? ~0ULL : ((1ULL << nc) - 1ULL);
        ret = 8;
        break;
    }
    case 217: /* getdents64 */
        ret = lsys_getdents64((int64_t)a1, a2, a3);
        break;
    case 218: /* set_tid_address */
        current->clear_tid = luok(a1, 4) ? a1 : 0;
        ret = current->pid;
        break;
    case 228: { /* clock_gettime */
        if (!luok(a2, sizeof(struct linux_timespec))) { ret = -L_EFAULT; break; }
        struct linux_timespec *ts = (void *)a2;
        uint64_t ticks = pit_ticks(), hz = pit_hz();
        uint64_t up_sec  = ticks / hz;
        uint64_t up_nsec = ((ticks % hz) * 1000000000ULL) / hz;
        if (a1 == 0 || a1 == 5 /* CLOCK_REALTIME / COARSE */) {
            ts->tv_sec  = (int64_t)(time_boot() + up_sec);
            ts->tv_nsec = (int64_t)up_nsec;
        } else {
            ts->tv_sec  = (int64_t)up_sec;
            ts->tv_nsec = (int64_t)up_nsec;
        }
        ret = 0;
        break;
    }
    case 229: /* clock_getres */
        if (a2 && luok(a2, sizeof(struct linux_timespec))) {
            struct linux_timespec *ts = (void *)a2;
            ts->tv_sec = 0; ts->tv_nsec = 4000000;
        }
        ret = 0;
        break;
    case 257: /* openat */
        ret = lsys_openat((int64_t)a1, a2, (int64_t)a3, (int64_t)a4);
        break;
    case 262: { /* newfstatat */
        if (!luok(a3, sizeof(struct linux_stat))) { ret = -L_EFAULT; break; }
        if ((a4 & AT_EMPTY_PATH) && luok(a2, 1) && *(const char *)a2 == '\0') {
            struct file *f = lfd_get((int64_t)a1);
            if (!f) { ret = -L_EBADF; break; }
            fill_stat_special(f, (struct linux_stat *)a3);
            ret = 0;
            break;
        }
        char path[PATH_MAX];
        if ((ret = resolve_at((int64_t)a1, a2, path)) < 0) break;
        if (is_virtual_etc(path)) {
            struct lum_stat dm = { .ino = 9999, .type = FT_FILE, .size = 96, .mode = 0644 };
            fill_stat_from_lum(&dm, (struct linux_stat *)a3);
            ret = 0;
            break;
        }
        uint32_t ino;
        if ((ret = fs_resolve(path, &ino)) < 0) break;
        struct lum_stat st;
        if ((ret = fs_stat_ino(ino, &st)) < 0) break;
        fill_stat_from_lum(&st, (struct linux_stat *)a3);
        ret = 0;
        break;
    }
    case 318: { /* getrandom */
        if (!luok(a1, a2)) { ret = -L_EFAULT; break; }
        uint8_t *dst = (uint8_t *)a1;
        uint64_t rem = a2;
        while (rem >= 8) { *(uint64_t *)dst = cpu_random64(); dst += 8; rem -= 8; }
        if (rem) {
            uint64_t v = cpu_random64();
            for (uint64_t i = 0; i < rem; i++) dst[i] = (uint8_t)(v >> (i * 8));
        }
        ret = (int64_t)a2;
        break;
    }
    default:
        ret = ev_syscall(nr, a1, a2, a3, a4, a5);
        if (ret == -1000) ret = -L_ENOSYS;
        break;
    }

done:
    if (current->lxtrace && (ret < 0 || nr == 60 || nr == 231))
        kprintf("[lxtrace %d] nr %ld (%lx, %lx, %lx) = %ld\n", current->pid, (long)nr, a1, a2, a3, ret);
    r->rax = (uint64_t)ret;
}
