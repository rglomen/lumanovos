/* =============================================================================
 *  LumanovOS libc - Linux arka ucu
 *
 *  system/libc/syscall.c'nin Linux cekirdegi uzerinde calisan karsiligi. Ayni
 *  API (lum.h): pencere sunucusu ve uygulamalar degismeden derlenir.
 *    dosya/surec      -> dogrudan Linux sistem cagrilari (syscall komutu)
 *    mesaj kapilari   -> AF_UNIX datagram soketleri, soyut ad "\0lum/<id>";
 *                        gonderen pid/uid SO_PASSCRED ile cekirdekten gelir
 *    adli kapilar     -> /run/lumport/<ad> dosyasi (kapi kimligi)
 *    paylasilan bellek-> /dev/shm/lum-<id> + mmap
 *    ekran            -> /dev/fb0 (VESA/EFI ya da DRM fbdev), konsol KD_GRAPHICS
 *    girdi            -> /dev/input/event* (evdev); Turkce Q cevirisi burada
 *                        yapilir ve KMSG_INPUT mesaji olarak port_recv'e karisir
 *    surec cikislari  -> signalfd(SIGCHLD) + waitpid: KMSG_PROC_EXIT
 * ============================================================================= */
#include "lum.h"

extern int main(int argc, char **argv);

static size_t strlcpy(char *d, const char *s, size_t n) {
    size_t l = strlen(s);
    if (n) { size_t c = l < n - 1 ? l : n - 1; memcpy(d, s, c); d[c] = 0; }
    return l;
}
static char **environ_;

/* ------------------------------------------------------------ ham sistem cagrisi */
static inline long sys6(long n, long a, long b, long c, long d, long e, long f) {
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return r;
}
#define S0(n)             sys6(n, 0, 0, 0, 0, 0, 0)
#define S1(n, a)          sys6(n, (long)(a), 0, 0, 0, 0, 0)
#define S2(n, a, b)       sys6(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define S3(n, a, b, c)    sys6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define S4(n, a, b, c, d) sys6(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0)

enum {
    L_read = 0, L_write = 1, L_open = 2, L_close = 3, L_stat = 4, L_fstat = 5, L_poll = 7, L_lseek = 8,
    L_mmap = 9, L_munmap = 11, L_brk = 12, L_sigaction = 13, L_sigprocmask = 14, L_ioctl = 16,
    L_dup2 = 33, L_nanosleep = 35, L_getpid = 39, L_socket = 41, L_connect = 42, L_accept = 43,
    L_sendto = 44, L_recvfrom = 45, L_sendmsg = 46, L_recvmsg = 47, L_bind = 49, L_listen = 50,
    L_setsockopt = 54, L_fork = 57, L_execve = 59, L_exit = 60, L_wait4 = 61, L_kill = 62,
    L_fcntl = 72, L_ftruncate = 77, L_getcwd = 79, L_chdir = 80, L_rename = 82, L_mkdir = 83,
    L_rmdir = 84, L_unlink = 87, L_chmod = 90, L_chown = 92, L_getuid = 102, L_setuid = 105,
    L_setgid = 106, L_setsid = 112, L_setgroups = 116, L_statfs = 137, L_reboot = 169, L_sync = 162,
    L_getdents64 = 217, L_clock_gettime = 228, L_exit_group = 231, L_signalfd4 = 289, L_pipe2 = 293,
    L_getrandom = 318,
};
#define L_O_CLOEXEC  0x80000
#define L_O_DIRECTORY 0x10000
#define AF_UNIX_ 1
#define AF_INET_ 2
#define SOCK_STREAM_ 1
#define SOCK_DGRAM_ 2
#define SOCK_NONBLOCK_ 0x800
#define SOCK_CLOEXEC_ 0x80000

struct lpollfd { int fd; short events, revents; };
struct ltimespec { long sec, nsec; };
struct lsockaddr_un { uint16_t family; char path[108]; };

/* ------------------------------------------------------------ baslangic, temel */
#ifdef LUM_SEGV_DEBUG
static void hexw(const char *t, uint64_t v) {
    char b[40]; int k = 0;
    while (*t) b[k++] = *t++;
    for (int i = 60; i >= 0; i -= 4) b[k++] = "0123456789abcdef"[(v >> i) & 15];
    b[k++] = '\n';
    S3(L_write, 2, b, k);
}
static void segv(int sig, void *info, void *uc) {
    (void)sig; (void)info;
    uint64_t *g = (uint64_t *)((char *)uc + 40);        /* ucontext.uc_mcontext.gregs */
    hexw("rip ", g[16]); hexw("rsp ", g[15]); hexw("rbp ", g[10]);
    for (int i = 0; i < 6; i++) hexw("  s ", ((uint64_t *)g[15])[i]);
    for (int i = 0; i < 2; i++) hexw("  f ", ((uint64_t *)g[10])[i]);
    S1(L_exit_group, 139);
}
static void restorer(void) { sys6(15 /* rt_sigreturn */, 0, 0, 0, 0, 0, 0); }
#endif

__attribute__((noreturn)) void __libc_start_linux(int argc, char **argv, char **envp) {
    environ_ = envp;
#ifdef LUM_SEGV_DEBUG
    struct { void *h; unsigned long flags; void *rest; uint64_t mask; } sa = {(void *)segv, 0x04000000 | 4, (void *)restorer, 0};
    S4(L_sigaction, 11, &sa, 0, 8);
#endif
    exit(main(argc, argv));
}

__attribute__((noreturn)) void exit(int code) {
    S1(L_exit_group, code);
    for (;;) {}
}

long write(int fd, const void *buf, size_t len) { return S3(L_write, fd, buf, len); }
long read(int fd, void *buf, size_t len)        { return S3(L_read, fd, buf, len); }
int  close(int fd)                              { return (int)S1(L_close, fd); }
int  dup2(int oldfd, int newfd)                 { return (int)S2(L_dup2, oldfd, newfd); }
void sync(void)                                 { S0(L_sync); }
long seek(int fd, long off, int whence)         { return S3(L_lseek, fd, off, whence); }
int  getpid(void)                               { return (int)S0(L_getpid); }
int  getuid(void)                               { return (int)S0(L_getuid); }
int  setuid(int uid)                            { return (int)S1(L_setuid, uid); }
int  chdir(const char *p)                       { return (int)S1(L_chdir, p); }
int  getcwd(char *buf, size_t len)              { long r = S2(L_getcwd, buf, len); return r < 0 ? (int)r : 0; }
int  rename(const char *s, const char *d)       { return (int)S2(L_rename, s, d); }
int  mkdir(const char *p)                       { return (int)S2(L_mkdir, p, 0755); }
int  chmod(const char *p, int mode)             { return (int)S2(L_chmod, p, mode); }
int  chown(const char *p, int uid)              { return (int)S3(L_chown, p, uid, -1); }
int  getrandom(void *buf, size_t len)           { return (int)S3(L_getrandom, buf, len, 0); }
void clear_screen(void)                         { write(1, "\033[H\033[2J", 7); }
int  kill(int pid)                              { return (int)S2(L_kill, pid, 15); }

int unlink(const char *p) {
    long r = S1(L_unlink, p);
    if (r == -21 /* EISDIR */ || r == -1 /* EPERM: dizin */) r = S1(L_rmdir, p);
    return (int)r;
}

int open(const char *path, int flags) {
    /* bayrak degerleri Linux ile ayni (O_CREAT 0x40, O_TRUNC 0x200, O_APPEND 0x400, O_NONBLOCK 0x800) */
    return (int)S3(L_open, path, flags | L_O_CLOEXEC, 0644);
}

static uint64_t now_ns(int clock) {
    struct ltimespec t;
    S2(L_clock_gettime, clock, &t);
    return (uint64_t)t.sec * 1000000000ULL + (uint64_t)t.nsec;
}
uint64_t uptime_ms(void) { return now_ns(1 /* CLOCK_MONOTONIC */) / 1000000ULL; }
uint64_t time(void)      { return now_ns(0) / 1000000000ULL; }
void sleep_ms(uint64_t ms) {
    struct ltimespec t = {(long)(ms / 1000), (long)(ms % 1000) * 1000000L};
    S2(L_nanosleep, &t, 0);
}

static uint64_t cur_brk;
void *sbrk(long incr) {
    if (!cur_brk) cur_brk = (uint64_t)S1(L_brk, 0);
    uint64_t old = cur_brk;
    if (incr) {
        uint64_t nb = (uint64_t)S1(L_brk, old + (uint64_t)incr);
        if (nb != old + (uint64_t)incr) return (void *)-1;
        cur_brk = nb;
    }
    return (void *)old;
}

/* ------------------------------------------------------------ dosya bilgisi */
struct lstat_ {                 /* x86_64 struct stat */
    uint64_t dev, ino, nlink;
    uint32_t mode, uid, gid, pad0;
    uint64_t rdev;
    int64_t  size, blksize, blocks;
    uint64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
    int64_t  unused[3];
};

static void conv_stat(const struct lstat_ *l, struct lum_stat *st) {
    memset(st, 0, sizeof *st);
    st->ino = (uint32_t)l->ino;
    st->type = (l->mode & 0170000) == 0040000 ? FT_DIR : FT_FILE;
    st->size = (uint64_t)l->size;
    st->blocks = (uint64_t)l->blocks / 8;
    st->ctime = l->ctime;
    st->mtime = l->mtime;
    st->uid = l->uid;
    st->mode = l->mode & 07777;
}

int stat(const char *p, struct lum_stat *st) {
    struct lstat_ l;
    long r = S2(L_stat, p, &l);
    if (r < 0) return (int)r;
    conv_stat(&l, st);
    return 0;
}

/* i. girdi ("." ve ".." haric); her cagrida dizin bastan okunur */
int readdir(const char *p, int i, struct lum_dirent *e) {
    int fd = (int)S3(L_open, p, L_O_DIRECTORY | L_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    static char buf[8192];
    int idx = 0, found = 0;
    for (;;) {
        long n = S3(L_getdents64, fd, buf, sizeof buf);
        if (n <= 0) break;
        for (long off = 0; off < n;) {
            uint16_t reclen = *(uint16_t *)(buf + off + 16);
            const char *name = buf + off + 19;
            off += reclen;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            if (idx++ != i) continue;
            memset(e, 0, sizeof *e);
            strlcpy(e->name, name, sizeof e->name);
            char full[512];
            snprintf(full, sizeof full, "%s/%s", strcmp(p, "/") ? p : "", name);
            struct lstat_ l;
            if (S2(L_stat, full, &l) == 0) {
                e->ino = (uint32_t)l.ino;
                e->type = (l.mode & 0170000) == 0040000 ? FT_DIR : FT_FILE;
                e->size = (uint64_t)l.size;
                e->mtime = l.mtime;
            } else e->type = FT_FILE;
            found = 1;
            break;
        }
        if (found) break;
    }
    close(fd);
    return found;
}

/* LumFS'nin aninda kopyasi yerine: gercek kopya */
int clone(const char *s, const char *d) {
    int in = open(s, O_RDONLY);
    if (in < 0) return in;
    int out = open(d, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) { close(in); return out; }
    static char b[65536];
    long n;
    while ((n = read(in, b, sizeof b)) > 0)
        if (write(out, b, (size_t)n) != n) { n = -5; break; }
    close(in); close(out);
    return n < 0 ? (int)n : 0;
}

int fsinfo(struct lum_fsinfo *fi) {
    uint64_t sf[15];
    memset(fi, 0, sizeof *fi);
    if (S2(L_statfs, "/", sf) < 0) return -1;
    fi->block_size = sf[1];
    fi->total_blocks = sf[2];
    fi->free_blocks = sf[4];
    fi->total_inodes = sf[5];
    fi->free_inodes = sf[6];
    strlcpy(fi->label, "LumanovOS", sizeof fi->label);
    strlcpy(fi->device, "linux", sizeof fi->device);
    return 0;
}

/* ------------------------------------------------------------ surecler */
int pipe(int fds[2], int flags) { return (int)S2(L_pipe2, fds, (flags & O_NONBLOCK) | L_O_CLOEXEC); }

static bool watching;            /* port_watch cagrildi: cocuklar signalfd ile toplanir */

int spawn_io(const char *p, char *const argv[], int flags, const int fds[3]) {
    long pid = S0(L_fork);
    if (pid < 0) return (int)pid;
    if (pid == 0) {
        if (fds) for (int i = 0; i < 3; i++) if (fds[i] >= 0 && fds[i] != i) S2(L_dup2, fds[i], i);
        if (flags & SPAWN_DETACH) S0(L_setsid);
        if (flags & SPAWN_AS_UID) {
            int uid = (flags >> 16) & 0xFFFF;
            S2(L_setgroups, 0, 0);
            S1(L_setgid, uid);
            S1(L_setuid, uid);
        }
        uint64_t mask = 0;                      /* engellenen sinyaller devralinmasin */
        S4(L_sigprocmask, 2 /* SIG_SETMASK */, &mask, 0, 8);
        S3(L_execve, p, argv, environ_);
        S1(L_exit_group, 127);
    }
    return (int)pid;
}
int spawn(const char *p, char *const argv[], int flags) { return spawn_io(p, argv, flags, 0); }

int wait(int pid) {
    int st = 0;
    long r;
    do r = S4(L_wait4, pid, &st, 0, 0); while (r == -4 /* EINTR */);
    if (r < 0) return (int)r;
    return (st & 0x7F) ? 128 + (st & 0x7F) : (st >> 8) & 0xFF;
}

static long read_file(const char *path, char *buf, long max) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return fd;
    long n = read(fd, buf, (size_t)(max - 1));
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

static long num_after(const char *s, const char *key) {
    const char *p = strstr(s, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    long v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    return v;
}

int ps(struct lum_procinfo *b, int max) {
    int fd = (int)S3(L_open, "/proc", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    if (fd < 0) return 0;
    static char dbuf[8192];
    char path[64], st[512];
    int n = 0;
    long got;
    while (n < max && (got = S3(L_getdents64, fd, dbuf, sizeof dbuf)) > 0) {
        for (long off = 0; off < got && n < max;) {
            uint16_t reclen = *(uint16_t *)(dbuf + off + 16);
            const char *name = dbuf + off + 19;
            off += reclen;
            if (name[0] < '1' || name[0] > '9') continue;
            snprintf(path, sizeof path, "/proc/%s/stat", name);
            if (read_file(path, st, sizeof st) <= 0) continue;
            struct lum_procinfo *pi = &b[n];
            memset(pi, 0, sizeof *pi);
            pi->pid = (int)atoi(name);
            char *lp = strchr(st, '('), *rp = strrchr(st, ')');
            if (!lp || !rp) continue;
            int nl = (int)(rp - lp - 1);
            if (nl > 31) nl = 31;
            memcpy(pi->name, lp + 1, (size_t)nl);
            char state = rp[2];
            pi->state = state == 'R' ? PS_RUNNING : state == 'Z' ? PS_ZOMBIE : PS_SLEEPING;
            /* ")" sonrasi alanlar: 1 durum, 2 ppid ... 12 utime, 13 stime, 22 rss */
            long fields[24] = {0};
            char *q = rp + 2;
            for (int k = 0; k < 24 && *q; k++) {
                while (*q == ' ') q++;
                long v = 0; bool neg = *q == '-';
                if (neg) q++;
                while (*q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
                while (*q && *q != ' ') q++;
                fields[k] = neg ? -v : v;
            }
            pi->ppid = (int)fields[1];
            pi->ticks = (uint64_t)(fields[11] + fields[12]) * 4 / 10;   /* 100 Hz -> 250 Hz tik */
            pi->mem_pages = (uint64_t)fields[21];
            if (pi->pid == 2 || pi->ppid == 2) continue;  /* cekirdek is parcaciklari (kthreadd) listelenmez */
            pi->user = 1;
            snprintf(path, sizeof path, "/proc/%s/status", name);
            static char sb[2048];
            if (read_file(path, sb, sizeof sb) > 0) pi->uid = (int)num_after(sb, "Uid:");
            n++;
        }
    }
    close(fd);
    return n;
}

int sysinfo(struct lum_sysinfo *si) {
    static char b[4096];
    memset(si, 0, sizeof *si);
    if (read_file("/proc/meminfo", b, sizeof b) > 0) {
        si->mem_total = (uint64_t)num_after(b, "MemTotal") * 1024;
        si->mem_free = (uint64_t)num_after(b, "MemAvailable") * 1024;
    }
    si->uptime_ms = uptime_ms();
    si->boot_time = time() - si->uptime_ms / 1000;
    if (read_file("/proc/stat", b, sizeof b) > 0) {
        /* cpu  user nice system idle iowait irq softirq */
        long v[8] = {0};
        char *q = b + 3;
        for (int k = 0; k < 8; k++) {
            while (*q == ' ') q++;
            while (*q >= '0' && *q <= '9') v[k] = v[k] * 10 + (*q++ - '0');
        }
        uint64_t tot = 0;
        for (int k = 0; k < 8; k++) tot += (uint64_t)v[k];
        si->idle_ticks = (uint64_t)(v[3] + v[4]);
        si->total_ticks = tot;
        si->cpu_cores = si->cpu_online = 0;
        for (char *c = b; (c = strstr(c, "\ncpu")) != 0; c += 4) if (c[4] >= '0' && c[4] <= '9') si->cpu_online++;
        si->cpu_cores = si->cpu_online;
        si->tasks = (uint32_t)num_after(b, "procs_running");
    }
    if (read_file("/proc/cpuinfo", b, sizeof b) > 0) {
        char *m = strstr(b, "model name");
        if (m && (m = strchr(m, ':'))) {
            m += 2;
            int k = 0;
            while (m[k] && m[k] != '\n' && k < 47) { si->cpu_brand[k] = m[k]; k++; }
        }
        si->cpu_mhz = (uint32_t)num_after(b, "cpu MHz");
        char *v = strstr(b, "vendor_id");
        if (v && (v = strchr(v, ':'))) { v += 2; int k = 0; while (v[k] && v[k] != '\n' && k < 15) { si->cpu_vendor[k] = v[k]; k++; } }
    }
    if (read_file("/sys/class/power_supply/BAT0/capacity", b, 16) > 0) {
        si->bat_present = 1;
        si->bat_percent = (uint32_t)atoi(b);
        if (read_file("/sys/class/power_supply/BAT0/status", b, 32) > 0) si->bat_charging = b[0] == 'C' || b[0] == 'F';
    }
    return 0;
}

static int tz_sec;
int sysctl(int op, long v) {
    switch (op) {
    case SYSCTL_TZ: tz_sec = (int)v; return 0;
    case SYSCTL_POWER:
        S0(L_sync);
        S4(L_reboot, 0xfee1dead, 672274793, v ? 0x01234567 /* RESTART */ : 0x4321FEDC /* POWER_OFF */, 0);
        return -1;
    case SYSCTL_KBD_LAYOUT: {
        extern void lx_kbd_layout(int us);
        lx_kbd_layout((int)v);
        return 0;
    }
    }
    return 0;                               /* ses: henuz yok (ALSA) */
}
int reboot(void) { return sysctl(SYSCTL_POWER, 1); }

/* ------------------------------------------------------------ paylasilan bellek */
#define MAXMAP 256
static struct { void *addr; uint64_t size; long id; } maps[MAXMAP];

static void shm_path(long id, char *out) { snprintf(out, 64, "/dev/shm/lum-%lx", id); }

long shm_create(uint64_t size) {
    long id;
    getrandom(&id, sizeof id);
    id = (id & 0x7FFFFFFF) | 0x10000;
    char p[64];
    shm_path(id, p);
    int fd = (int)S3(L_open, p, O_RDWR | O_CREAT | 0x80 /* O_EXCL */ | L_O_CLOEXEC, 0600);
    if (fd < 0) return fd;
    long r = S2(L_ftruncate, fd, size);
    close(fd);
    return r < 0 ? r : id;
}

void *shm_map(long id) {
    char p[64];
    shm_path(id, p);
    int fd = open(p, O_RDWR);
    if (fd < 0) return 0;
    struct lstat_ l;
    S2(L_fstat, fd, &l);
    long a = sys6(L_mmap, 0, l.size, 3 /* R|W */, 1 /* SHARED */, fd, 0);
    close(fd);
    if (a < 0 && a > -4096) return 0;
    for (int i = 0; i < MAXMAP; i++)
        if (!maps[i].addr) { maps[i].addr = (void *)a; maps[i].size = (uint64_t)l.size; maps[i].id = id; break; }
    return (void *)a;
}

int shm_unmap(void *addr) {
    for (int i = 0; i < MAXMAP; i++)
        if (maps[i].addr == addr) { S2(L_munmap, addr, maps[i].size); maps[i].addr = 0; return 0; }
    return -22;
}

int shm_free(long id) { char p[64]; shm_path(id, p); return (int)S1(L_unlink, p); }

/* izin: bolgeyi o surecin kullanicisina ver */
int shm_grant(long id, int pid) {
    char p[64], st[64];
    static char sb[2048];
    snprintf(st, sizeof st, "/proc/%d/status", pid);
    if (read_file(st, sb, sizeof sb) <= 0) return -3;
    shm_path(id, p);
    return (int)S3(L_chown, p, num_after(sb, "Uid:"), -1);
}
void *shm_map_linux_sz(long shmid, unsigned long *size) { (void)shmid; (void)size; return 0; }

/* ------------------------------------------------------------ girdi (evdev) */
#define MAXIN 16
static struct { int fd, num; int absx_min, absx_max, absy_min, absy_max; bool abs; } inputs[MAXIN];
static int ninputs, input_port = -1;
static uint64_t input_scan_ms;
static bool k_shift, k_ctrl, k_alt, k_altgr, k_caps, k_us;
static int m_dx, m_dy, m_dz, m_buttons, a_x, a_y;
static bool m_moved, a_moved;
#define INQ 64
static struct lum_input inq[INQ];
static int inq_h, inq_t;

void lx_kbd_layout(int us) { k_us = us != 0; }

static void in_push(struct lum_input *e) {
    int nx = (inq_t + 1) % INQ;
    if (nx == inq_h) return;
    inq[inq_t] = *e;
    inq_t = nx;
}

static void input_scan(void) {
    char p[32];
    for (int i = 0; i < 32 && ninputs < MAXIN; i++) {
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        bool have = false;
        for (int k = 0; k < ninputs; k++) if (inputs[k].num == i) have = true;
        if (have) continue;
        int fd = (int)S3(L_open, p, O_RDONLY | O_NONBLOCK | L_O_CLOEXEC, 0);
        if (fd < 0) continue;
        int idx = ninputs++;
        inputs[idx].fd = fd;
        inputs[idx].num = i;
        inputs[idx].abs = false;
        int32_t ai[6];
        /* EVIOCGABS(ABS_X / ABS_Y) = _IOR('E', 0x40 + abs, struct input_absinfo[24 B]) */
        if (S3(L_ioctl, fd, 0x80184540, ai) == 0 && ai[2] > ai[1]) {
            inputs[idx].abs = true;
            inputs[idx].absx_min = ai[1]; inputs[idx].absx_max = ai[2];
            if (S3(L_ioctl, fd, 0x80184541, ai) == 0) { inputs[idx].absy_min = ai[1]; inputs[idx].absy_max = ai[2]; }
        }
    }
}

static bool is_letter(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == 0x131 || c == 0x130 ||
           c == 0x11F || c == 0x11E || c == 0xFC || c == 0xDC || c == 0x15F || c == 0x15E ||
           c == 0xF6 || c == 0xD6 || c == 0xE7 || c == 0xC7;
}

static const char us_map[58] = {
    0, 27, '1','2','3','4','5','6','7','8','9','0','-','=', 0, 0,
    'q','w','e','r','t','y','u','i','o','p','[',']', 0, 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
    'z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ',
};
static const char us_shift[58] = {
    0, 27, '!','@','#','$','%','^','&','*','(',')','_','+', 0, 0,
    'Q','W','E','R','T','Y','U','I','O','P','{','}', 0, 0,
    'A','S','D','F','G','H','J','K','L',':','"','~', 0, '|',
    'Z','X','C','V','B','N','M','<','>','?', 0, '*', 0, ' ',
};
static const uint16_t tr_map[58] = {
    0, 0, '1','2','3','4','5','6','7','8','9','0','*','-', 0, 0,
    'q','w','e','r','t','y','u',0x131,'o','p',0x11F,0xFC, 0, 0,
    'a','s','d','f','g','h','j','k','l',0x15F,'i','"', 0, ',',
    'z','x','c','v','b','n','m',0xF6,0xE7,'.', 0, '*', 0, ' ',
};
static const uint16_t tr_shift[58] = {
    0, 0, '!','\'','^','+','%','&','/','(',')','=','?','_', 0, 0,
    'Q','W','E','R','T','Y','U','I','O','P',0x11E,0xDC, 0, 0,
    'A','S','D','F','G','H','J','K','L',0x15E,0x130,0xE9, 0, ';',
    'Z','X','C','V','B','N','M',0xD6,0xC7,':', 0, '*', 0, ' ',
};
static uint16_t tr_altgr(int code) {
    switch (code) {
    case 0x10: return '@'; case 0x04: return '#'; case 0x05: return '$';
    case 0x08: return '{'; case 0x09: return '['; case 0x0A: return ']';
    case 0x0B: return '}'; case 0x0C: return '\\'; case 0x0D: return '|';
    case 0x1B: return '~'; case 0x56: return '|';
    default: return 0;
    }
}

static void key_event(int code, int value) {
    bool down = value != 0;
    switch (code) {
    case 42: case 54: k_shift = down; return;           /* KEY_LEFTSHIFT / RIGHTSHIFT */
    case 29: case 97: k_ctrl = down; return;            /* CTRL */
    case 56: k_alt = down; return;                      /* LEFTALT */
    case 100: k_altgr = down; return;                   /* RIGHTALT = AltGr */
    case 58: if (value == 1) k_caps = !k_caps; return;  /* CAPSLOCK */
    }
    if (!down) return;
    if (code >= 0x110 && code < 0x120) return;          /* fare dugmeleri */
    struct lum_input e = {KMSG_INPUT, IN_KEY, 0, 0, 0, 0, 0, 0, 0};
    e.mods = (k_shift ? MOD_SHIFT : 0) | (k_ctrl ? MOD_CTRL : 0) | (k_alt ? MOD_ALT : 0);
    switch (code) {
    case 1: e.key = KEY_ESC; break;
    case 14: e.key = KEY_BACKSPACE; break;
    case 15: e.key = KEY_TAB; break;
    case 28: case 96: e.key = KEY_ENTER; break;
    case 103: e.key = KEY_UP; break;
    case 108: e.key = KEY_DOWN; break;
    case 105: e.key = KEY_LEFT; break;
    case 106: e.key = KEY_RIGHT; break;
    case 111: e.key = KEY_DELETE; break;
    case 102: e.key = KEY_HOME; break;
    case 107: e.key = KEY_END; break;
    case 98: e.key = KEY_CHAR; e.ch = '/'; break;       /* KPSLASH */
    }
    if (!e.key) {
        uint32_t ch = 0;
        if (k_us) {
            if (code < 58) {
                char c = k_shift ? us_shift[code] : us_map[code];
                if (k_caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c ^= 0x20;
                if (c >= 32) ch = (uint32_t)c;
            } else if (code == 86) ch = k_shift ? '|' : '\\';
        } else if (k_altgr) ch = tr_altgr(code);
        else if (code == 86) ch = k_shift ? '>' : '<';  /* KEY_102ND */
        else if (code < 58) {
            uint32_t base = tr_map[code];
            bool up = k_shift;
            if (k_caps && is_letter(base)) up = !up;
            ch = up ? tr_shift[code] : base;
        }
        if (!ch) return;
        e.key = KEY_CHAR;
        e.ch = ch;
    }
    in_push(&e);
}

struct levent { long sec, usec; uint16_t type, code; int32_t value; };

static void input_read(int idx) {
    struct levent ev[64];
    long n;
    while ((n = read(inputs[idx].fd, ev, sizeof ev)) > 0) {
        for (int i = 0; i < (int)(n / (long)sizeof ev[0]); i++) {
            struct levent *e = &ev[i];
            if (e->type == 1) {                                         /* EV_KEY */
                if (e->code == 0x110 || e->code == 0x111 || e->code == 0x112) {
                    int bit = e->code == 0x110 ? 1 : e->code == 0x111 ? 2 : 4;
                    m_buttons = e->value ? (m_buttons | bit) : (m_buttons & ~bit);
                    if (inputs[idx].abs) a_moved = true; else m_moved = true;
                } else if (e->code == 0x14A) {                          /* BTN_TOUCH */
                    m_buttons = e->value ? (m_buttons | 1) : (m_buttons & ~1);
                    a_moved = true;
                } else key_event(e->code, e->value);
            } else if (e->type == 2) {                                  /* EV_REL */
                if (e->code == 0) m_dx += e->value;
                else if (e->code == 1) m_dy += e->value;
                else if (e->code == 8) m_dz -= e->value;                /* tekerlek: + asagi */
                m_moved = true;
            } else if (e->type == 3) {                                  /* EV_ABS */
                int lo = e->code == 0 ? inputs[idx].absx_min : inputs[idx].absy_min;
                int hi = e->code == 0 ? inputs[idx].absx_max : inputs[idx].absy_max;
                if (hi > lo && e->code <= 1) {
                    int v = (int)((int64_t)(e->value - lo) * 32767 / (hi - lo));
                    if (e->code == 0) a_x = v; else a_y = v;
                    a_moved = true;
                }
            } else if (e->type == 0 && e->code == 0) {                  /* SYN_REPORT */
                if (m_moved) {
                    struct lum_input m = {KMSG_INPUT, IN_MOUSE, 0, 0, 0, m_dx, m_dy, m_dz, (uint32_t)m_buttons};
                    in_push(&m);
                    m_dx = m_dy = m_dz = 0;
                    m_moved = false;
                }
                if (a_moved) {
                    struct lum_input m = {KMSG_INPUT, IN_MOUSE_ABS, 0, 0, 0, a_x, a_y, m_dz, (uint32_t)m_buttons};
                    in_push(&m);
                    m_dz = 0;
                    a_moved = false;
                }
            }
        }
    }
    if (n == -19 /* ENODEV: aygit cikarildi */) {
        close(inputs[idx].fd);
        inputs[idx].fd = -1;                    /* poll negatif fd'yi yok sayar */
        inputs[idx].num = -1;
    }
}

int input_claim(int port) {
    input_port = port;
    input_scan();
    input_scan_ms = uptime_ms();
    return 0;
}
int input_inject(const struct lum_input *e) { in_push((struct lum_input *)e); return 0; }

/* ------------------------------------------------------------ mesaj kapilari */
#define MAXPORT 16
static struct { int id, fd; } ports[MAXPORT];
static int send_fd = -1, sig_fd = -1, watch_port = -1;
static int next_local;

static void port_addr(int id, struct lsockaddr_un *a, int *len) {
    memset(a, 0, sizeof *a);
    a->family = AF_UNIX_;
    int n = snprintf(a->path + 1, sizeof a->path - 1, "lum/%d", id);
    *len = 2 + 1 + n;
}

static int port_fd(int id) {
    for (int i = 0; i < MAXPORT; i++) if (ports[i].fd > 0 && ports[i].id == id) return ports[i].fd;
    return -1;
}

int port_create(const char *name) {
    char np[160];
    if (name) {
        snprintf(np, sizeof np, "/run/lumport/%s", name);
        struct lstat_ l;
        if (S2(L_stat, np, &l) == 0) {
            int old = port_lookup(name);                 /* sahibi yasiyor mu? */
            if (old > 0) {
                struct lsockaddr_un a; int al;
                port_addr(old, &a, &al);
                int t = (int)S3(L_socket, AF_UNIX_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
                long r = S3(L_connect, t, &a, al);
                close(t);
                if (r == 0) return -17;                  /* E_EXIST */
            }
        }
    }
    int id = getpid() * 16 + (next_local++ & 15);
    int fd = (int)S3(L_socket, AF_UNIX_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
    if (fd < 0) return fd;
    int one = 1, big = 1 << 20;
    sys6(L_setsockopt, fd, 1 /* SOL_SOCKET */, 16 /* SO_PASSCRED */, (long)&one, 4, 0);
    sys6(L_setsockopt, fd, 1, 8 /* SO_RCVBUF */, (long)&big, 4, 0);
    struct lsockaddr_un a; int al;
    port_addr(id, &a, &al);
    if (S3(L_bind, fd, &a, al) < 0) { close(fd); return -11; }
    for (int i = 0; i < MAXPORT; i++) if (ports[i].fd <= 0) { ports[i].id = id; ports[i].fd = fd; break; }
    if (name) {
        S2(L_mkdir, "/run/lumport", 0755);
        int f = (int)S3(L_open, np, O_WRONLY | O_CREAT | O_TRUNC | L_O_CLOEXEC, 0644);
        if (f >= 0) { char b[16]; int n = snprintf(b, sizeof b, "%d", id); write(f, b, (size_t)n); close(f); }
    }
    return id;
}

int port_lookup(const char *name) {
    char np[160], b[16];
    snprintf(np, sizeof np, "/run/lumport/%s", name);
    if (read_file(np, b, sizeof b) <= 0) return -2;
    return atoi(b);
}

int port_send(int port, struct lum_msg *m) {
    if (m->len < 0 || m->len > MSG_MAX) return -22;
    if (send_fd < 0) {
        send_fd = (int)S3(L_socket, AF_UNIX_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
        long tmo[2] = {0, 300000};                       /* dolu kuyrukta en cok 300 ms bekle */
        sys6(L_setsockopt, send_fd, 1, 21 /* SO_SNDTIMEO */, (long)tmo, sizeof tmo, 0);
    }
    struct lsockaddr_un a; int al;
    port_addr(port, &a, &al);
    long r = sys6(L_sendto, send_fd, (long)m, 16 + m->len, 0, (long)&a, al);
    if (r == -111 /* ECONNREFUSED */ || r == -2) return -2;
    return r < 0 ? (int)r : 0;
}

int port_destroy(int port) {
    for (int i = 0; i < MAXPORT; i++)
        if (ports[i].fd > 0 && ports[i].id == port) { close(ports[i].fd); ports[i].fd = 0; return 0; }
    return -2;
}

int port_watch(int port) {
    uint64_t mask = 1ULL << (17 - 1);                    /* SIGCHLD */
    S4(L_sigprocmask, 0 /* SIG_BLOCK */, &mask, 0, 8);
    sig_fd = (int)S4(L_signalfd4, -1, &mask, 8, 0x800 | L_O_CLOEXEC);
    watch_port = port;
    watching = true;
    return sig_fd < 0 ? sig_fd : 0;
}

static bool reap_one(struct lum_msg *m) {
    int st = 0;
    long pid = S4(L_wait4, -1, &st, 1 /* WNOHANG */, 0);
    if (pid <= 0) return false;
    struct lum_procexit e = {KMSG_PROC_EXIT, (int)pid, (st & 0x7F) ? 128 + (st & 0x7F) : (st >> 8) & 0xFF};
    m->sender = 0; m->uid = 0; m->reply = 0; m->len = sizeof e;
    memcpy(m->data, &e, sizeof e);
    return true;
}

static bool pop_input(struct lum_msg *m) {
    if (inq_h == inq_t) return false;
    m->sender = 0; m->uid = 0; m->reply = 0; m->len = sizeof(struct lum_input);
    memcpy(m->data, &inq[inq_h], sizeof(struct lum_input));
    inq_h = (inq_h + 1) % INQ;
    return true;
}

int port_recv(int port, struct lum_msg *m, long timeout_ms) {
    int fd = port_fd(port);
    if (fd < 0) return -1;
    bool in = port == input_port, wt = port == watch_port;
    uint64_t end = timeout_ms > 0 ? uptime_ms() + (uint64_t)timeout_ms : 0;
    for (;;) {
        if (in && pop_input(m)) return m->len;
        struct lpollfd pf[2 + MAXIN];
        int np = 0;
        pf[np++] = (struct lpollfd){fd, 1, 0};
        if (wt && sig_fd >= 0) pf[np++] = (struct lpollfd){sig_fd, 1, 0};
        int first_in = np;
        if (in) for (int i = 0; i < ninputs; i++) pf[np++] = (struct lpollfd){inputs[i].fd, 1, 0};
        long wait = timeout_ms < 0 ? -1 : timeout_ms == 0 ? 0 : (long)(end > uptime_ms() ? end - uptime_ms() : 0);
        if (in && (wait < 0 || wait > 2000)) wait = 2000;   /* yeni takilan girdi aygitlari icin tarama */
        long r = S3(L_poll, pf, np, wait);
        if (r < 0 && r != -4) return (int)r;
        if (in && uptime_ms() - input_scan_ms > 2000) { input_scan(); input_scan_ms = uptime_ms(); }
        if (r > 0) {
            if (wt && sig_fd >= 0 && (pf[1].revents & 1)) {
                char sb[128];
                read(sig_fd, sb, sizeof sb);
            }
            if (wt && reap_one(m)) return m->len;
            if (in) for (int i = first_in; i < np; i++) if (pf[i].revents) input_read(i - first_in);
            if (in && pop_input(m)) return m->len;
            if (pf[0].revents & 1) {
                char cbuf[64];
                struct { void *base; long len; } iov = {m, sizeof *m};
                struct { void *name; int namelen; void *iov; long iovlen; void *ctl; long ctllen; int flags; } mh =
                    {0, 0, &iov, 1, cbuf, sizeof cbuf, 0};
                long n = S3(L_recvmsg, fd, &mh, 0x40 /* MSG_DONTWAIT */);
                if (n >= 16) {
                    /* SCM_CREDENTIALS: cmsg { len(8) level(4) type(4) | pid uid gid } */
                    if (mh.ctllen >= 28 && *(int *)(cbuf + 8) == 1 && *(int *)(cbuf + 12) == 2) {
                        m->sender = *(int *)(cbuf + 16);
                        m->uid = *(int *)(cbuf + 20);
                    }
                    if (m->len < 0 || m->len > MSG_MAX) m->len = 0;
                    return m->len > 0 ? m->len : 1;
                }
            }
        } else if (wt && reap_one(m)) return m->len;
        if (timeout_ms == 0) return 0;
        if (timeout_ms > 0 && uptime_ms() >= end) return 0;
    }
}

/* ------------------------------------------------------------ ekran */
static int fb_fd = -1;
static struct lum_fbinfo fbi;

int fb_info(struct lum_fbinfo *i) {
    if (fb_fd < 0) fb_fd = (int)S3(L_open, "/dev/fb0", O_RDWR | L_O_CLOEXEC, 0);
    if (fb_fd < 0) return fb_fd;
    uint32_t v[40];                                     /* fb_var_screeninfo */
    uint8_t f[80];                                      /* fb_fix_screeninfo */
    if (S3(L_ioctl, fb_fd, 0x4600, v) < 0 || S3(L_ioctl, fb_fd, 0x4602, f) < 0) return -5;
    memset(&fbi, 0, sizeof fbi);
    fbi.width = (int)v[0];
    fbi.height = (int)v[1];
    fbi.bpp = (int)v[6];
    fbi.pitch = (int)*(uint32_t *)(f + 48);             /* line_length */
    fbi.nmodes = 1;
    fbi.modes[0].w = (int16_t)fbi.width;
    fbi.modes[0].h = (int16_t)fbi.height;
    memcpy(fbi.driver, f, 15);                          /* id */
    *i = fbi;
    return 0;
}

void *fb_map(void) {
    struct lum_fbinfo t;
    if (fb_info(&t) < 0) return 0;
    /* metin konsolunu grafik kipine al: imlec ve cekirdek yazilari ekrani bozmasin */
    int tty = (int)S3(L_open, "/dev/tty0", O_RDWR | L_O_CLOEXEC, 0);
    if (tty >= 0) { S3(L_ioctl, tty, 0x4B3A /* KDSETMODE */, 1 /* KD_GRAPHICS */); close(tty); }
    long a = sys6(L_mmap, 0, (long)fbi.pitch * fbi.height, 3, 1, fb_fd, 0);
    return a < 0 && a > -4096 ? 0 : (void *)a;
}
int fb_setmode(int w, int h) { return w == fbi.width && h == fbi.height ? 0 : -22; }
int fb_release(void) {
    int tty = (int)S3(L_open, "/dev/tty0", O_RDWR | L_O_CLOEXEC, 0);
    if (tty >= 0) { S3(L_ioctl, tty, 0x4B3A, 0 /* KD_TEXT */); close(tty); }
    return 0;
}
const void *fb_map_ro(long old_pages) { (void)old_pages; return 0; }

/* 8x16 yedek bitmap yazi tipi (asil yazilar /etc/sistem.luf) */
int get_font(void *buf4096) {
    int fd = open("/usr/share/lumanov/vgafont.bin", O_RDONLY);
    if (fd < 0) { memset(buf4096, 0, 4096); return 0; }  /* yalnizca yedek: asil yazilar sistem.luf */
    read(fd, buf4096, 4096);
    close(fd);
    return 0;
}

/* ------------------------------------------------------------ ag (Linux soketleri) */
struct lsockaddr_in { uint16_t family, port; uint32_t addr; uint8_t zero[8]; };
static uint16_t be16(uint16_t v) { return (uint16_t)(v << 8 | v >> 8); }
static uint32_t be32(uint32_t v) { return __builtin_bswap32(v); }

int tcp_open(uint32_t ip, int port) {
    int fd = (int)S3(L_socket, AF_INET_, SOCK_STREAM_ | SOCK_CLOEXEC_, 0);
    if (fd < 0) return fd;
    struct lsockaddr_in a = {AF_INET_, be16((uint16_t)port), be32(ip), {0}};
    long r = S3(L_connect, fd, &a, sizeof a);
    if (r < 0) { close(fd); return (int)r; }
    return fd;
}
long tcp_send(int s, const void *b, long n) { return sys6(L_sendto, s, (long)b, n, 0x4000 /* NOSIGNAL */, 0, 0); }
long tcp_recv(int s, void *b, long n)       { return S3(L_read, s, b, n); }
int  tcp_close(int s)                       { return close(s); }
int  tcp_listen(int port) {
    int fd = (int)S3(L_socket, AF_INET_, SOCK_STREAM_ | SOCK_CLOEXEC_, 0);
    int one = 1;
    sys6(L_setsockopt, fd, 1, 2 /* SO_REUSEADDR */, (long)&one, 4, 0);
    struct lsockaddr_in a = {AF_INET_, be16((uint16_t)port), 0, {0}};
    if (S3(L_bind, fd, &a, sizeof a) < 0 || S2(L_listen, fd, 4) < 0) { close(fd); return -98; }
    return fd;
}
int tcp_accept(int s, long timeout_ms) {
    struct lpollfd p = {s, 1, 0};
    if (S3(L_poll, &p, 1, timeout_ms) <= 0) return -11;
    return (int)S3(L_accept, s, 0, 0);
}
long tcp_poll(int s) {
    struct lpollfd p = {s, 1, 0};
    long r = S3(L_poll, &p, 1, 0);
    if (r <= 0) return 0;
    return (p.revents & 0x18) ? -1 : 1;
}

static uint32_t dns_server(void) {
    char b[512];
    if (read_file("/etc/resolv.conf", b, sizeof b) <= 0) return 0;
    char *p = strstr(b, "nameserver");
    if (!p) return 0;
    p += 10;
    while (*p == ' ') p++;
    uint32_t ip = 0;
    for (int k = 0; k < 4; k++) { ip = ip << 8 | (uint32_t)atoi(p); while (*p && *p != '.' && *p != '\n') p++; if (*p == '.') p++; }
    return ip;
}

int net_resolve(const char *n, uint32_t *ip) {
    /* sayisal adres */
    uint32_t v = 0; int parts = 0; const char *p = n;
    while (*p) {
        if (*p < '0' || *p > '9') break;
        uint32_t o = 0;
        while (*p >= '0' && *p <= '9') o = o * 10 + (uint32_t)(*p++ - '0');
        v = v << 8 | o; parts++;
        if (*p == '.') p++;
    }
    if (!*p && parts == 4) { *ip = v; return 0; }
    uint32_t ns = dns_server();
    if (!ns) return -2;
    uint8_t q[512];
    int len = 12;
    uint16_t qid;
    getrandom(&qid, 2);
    memset(q, 0, 12);
    q[0] = (uint8_t)(qid >> 8); q[1] = (uint8_t)qid; q[2] = 1; q[5] = 1;
    for (const char *s = n; *s;) {
        const char *d = strchr(s, '.');
        int l = d ? (int)(d - s) : (int)strlen(s);
        if (l > 63 || len + l + 6 > (int)sizeof q) return -22;
        q[len++] = (uint8_t)l;
        memcpy(q + len, s, (size_t)l); len += l;
        s += l; if (*s == '.') s++;
    }
    q[len++] = 0; q[len++] = 0; q[len++] = 1; q[len++] = 0; q[len++] = 1;
    int fd = (int)S3(L_socket, AF_INET_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
    struct lsockaddr_in a = {AF_INET_, be16(53), be32(ns), {0}};
    for (int tries = 0; tries < 3; tries++) {
        sys6(L_sendto, fd, (long)q, len, 0, (long)&a, sizeof a);
        struct lpollfd pf = {fd, 1, 0};
        if (S3(L_poll, &pf, 1, 2000) <= 0) continue;
        uint8_t r[512];
        long n2 = S3(L_read, fd, r, sizeof r);
        if (n2 < 12 || r[0] != q[0] || r[1] != q[1]) continue;
        int an = r[6] << 8 | r[7], off = len;
        for (int i = 0; i < an && off + 12 <= n2; i++) {
            if ((r[off] & 0xC0) == 0xC0) off += 2;
            else { while (off < n2 && r[off]) off += r[off] + 1; off++; }
            int type = r[off] << 8 | r[off + 1], rdl = r[off + 8] << 8 | r[off + 9];
            off += 10;
            if (type == 1 && rdl == 4 && off + 4 <= n2) {
                *ip = (uint32_t)r[off] << 24 | (uint32_t)r[off + 1] << 16 | (uint32_t)r[off + 2] << 8 | r[off + 3];
                close(fd);
                return 0;
            }
            off += rdl;
        }
    }
    close(fd);
    return -2;
}

long net_call(long op, long a, long b, long c) { (void)op; (void)a; (void)b; (void)c; return -38; }
int  net_info(struct lum_netinfo *n) {
    memset(n, 0, sizeof *n);
    char b[256];
    n->present = read_file("/sys/class/net/eth0/address", b, sizeof b) > 0;
    if (n->present) {
        for (int i = 0; i < 6; i++) n->mac[i] = (uint8_t)strtol(b + i * 3, 0, 16);
        n->link = read_file("/sys/class/net/eth0/operstate", b, sizeof b) > 0 && b[0] == 'u';
        n->configured = n->link;
        n->dns = dns_server();
        strlcpy(n->driver, "linux", sizeof n->driver);
    }
    return 0;
}
int  net_dhcp(void)                         { return 0; }
long net_ping(uint32_t ip, long timeout)    { (void)ip; (void)timeout; return -38; }
long net_ntp(void)                          { return -38; }

/* ------------------------------------------------------------ Unix soketleri (X11 sunucusu) */
int usock_listen(const char *name) {
    int fd = (int)S3(L_socket, AF_UNIX_, SOCK_STREAM_ | SOCK_NONBLOCK_ | SOCK_CLOEXEC_, 0);
    struct lsockaddr_un a;
    memset(&a, 0, sizeof a);
    a.family = AF_UNIX_;
    int al;
    if (name[0] == '@') { strlcpy(a.path + 1, name + 1, sizeof a.path - 1); al = 2 + 1 + (int)strlen(name + 1); }
    else { S1(L_unlink, name); strlcpy(a.path, name, sizeof a.path); al = 2 + (int)strlen(name) + 1; }
    if (S3(L_bind, fd, &a, al) < 0 || S2(L_listen, fd, 16) < 0) { close(fd); return -17; }
    if (name[0] != '@') S2(L_chmod, name, 0777);
    return fd;
}
int usock_accept(int fd) { long r = sys6(288 /* accept4 */, fd, 0, 0, SOCK_NONBLOCK_ | SOCK_CLOEXEC_, 0, 0); return (int)r; }
long usock_read(int fd, void *buf, long len) { return S3(L_read, fd, buf, len); }
long usock_write(int fd, const void *buf, long len) { return sys6(L_sendto, fd, (long)buf, len, 0x4040, 0, 0); }
void usock_wait(long ms) { sleep_ms(ms > 4 ? 4 : (uint64_t)ms); }

/* ------------------------------------------------------------ henuz Linux karsiligi olmayanlar */
long sound_call(long op, long a)            { (void)op; (void)a; return -38; }
int  sound_play_pcm(const void *data, uint32_t bytes, uint32_t rate, int channels, int bits) {
    (void)data; (void)bytes; (void)rate; (void)channels; (void)bits; return -38;
}
void sound_stop(void)                       {}
long sound_status_ms(void)                  { return 0; }
int  radio_list(struct lum_radio *r, int max) { (void)r; (void)max; return 0; }
int  radio_scan(void)                       { return -38; }
int  devlist(struct lum_devinfo *d, int max) { (void)d; (void)max; return 0; }
int  blk_list(struct lum_blkinfo *b, int max) { (void)b; (void)max; return -38; }
int  blk_io(int write, struct lum_blkio *io) { (void)write; (void)io; return -38; }
