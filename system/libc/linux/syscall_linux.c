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

static long read_file(const char *path, char *buf, long max);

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
int  geteuid(void)                              { return (int)S0(107 /* geteuid */); }
char **lx_environ(void)                         { return environ_; }
/* ortam degiskeni ekle/degistir ("AD=deger"); sonraki spawn'lar devralir */
int  lx_setenv(const char *kv) {
    static char *env[96];
    static char store[48][128];
    static int nstore;
    const char *eq = strchr(kv, '=');
    if (!eq || nstore >= 48) return -22;
    size_t kl = (size_t)(eq - kv) + 1;
    int n = 0;
    if (environ_ != env) { for (char **e = environ_; e && *e && n < 94; e++) env[n++] = *e; env[n] = 0; environ_ = env; }
    else while (env[n]) n++;
    snprintf(store[nstore], sizeof store[0], "%s", kv);
    for (int i = 0; i < n; i++) if (!strncmp(env[i], kv, kl)) { env[i] = store[nstore++]; return 0; }
    if (n >= 95) return -12;
    env[n++] = store[nstore++];
    env[n] = 0;
    return 0;
}
int  lx_execve(const char *p, char *const argv[], char *const envp[]) { return (int)S3(L_execve, p, argv, envp); }
int  lx_set_ids(int uid, int gid, int ngroups, const int *groups) {
    long r = S2(L_setgroups, ngroups, groups);
    if (r >= 0) r = S1(L_setgid, gid);
    if (r >= 0) r = S1(L_setuid, uid);
    return (int)r;
}
/* uç birimde yankiyi ac/kapat (parola girisi); uç birim degilse -ENOTTY */
int  lx_echo(int fd, int on) {
    uint32_t t[16];                                 /* struct termios: iflag oflag cflag lflag ... */
    long r = S3(L_ioctl, fd, 0x5401 /* TCGETS */, t);
    if (r < 0) return (int)r;
    if (on) t[3] |= 0x8; else t[3] &= ~0x8u;        /* ECHO */
    return (int)S3(L_ioctl, fd, 0x5402 /* TCSETS */, t);
}
/* sahte uc birim: /dev/ptmx -> /dev/pts/N; cocuk yeni oturumda, N denetim uc birimi (bash, apt, nano) */
int lx_pty_resize(int m, int cols, int rows) {
    uint16_t ws[4] = {(uint16_t)rows, (uint16_t)cols, 0, 0};
    return (int)S3(L_ioctl, m, 0x5414 /* TIOCSWINSZ */, ws);
}
int lx_pty_spawn(const char *p, char *const argv[], int cols, int rows, int *master) {
    int m = (int)S3(L_open, "/dev/ptmx", 2 /* O_RDWR */ | 0x100 /* O_NOCTTY */ | L_O_CLOEXEC | 0x800 /* O_NONBLOCK */, 0);
    if (m < 0) return m;
    int unlock = 0, n = -1;
    if (S3(L_ioctl, m, 0x40045431 /* TIOCSPTLCK */, &unlock) < 0 || S3(L_ioctl, m, 0x80045430 /* TIOCGPTN */, &n) < 0) {
        S1(L_close, m);
        return -5;
    }
    lx_pty_resize(m, cols, rows);
    char slave[32];
    snprintf(slave, sizeof slave, "/dev/pts/%d", n);
    long pid = S0(L_fork);
    if (pid < 0) { S1(L_close, m); return (int)pid; }
    if (pid == 0) {
        S0(L_setsid);
        int s = (int)S3(L_open, slave, 2 /* O_RDWR */, 0);
        if (s < 0) S1(L_exit_group, 126);
        S3(L_ioctl, s, 0x540E /* TIOCSCTTY */, 0);
        for (int i = 0; i < 3; i++) S2(L_dup2, s, i);
        if (s > 2) S1(L_close, s);
        uint64_t mask = 0;
        S4(L_sigprocmask, 2, &mask, 0, 8);
        S3(L_execve, p, argv, environ_);
        S1(L_exit_group, 127);
    }
    *master = m;
    return (int)pid;
}
int  setuid(int uid)                            { return (int)S1(L_setuid, uid); }
int  chdir(const char *p)                       { return (int)S1(L_chdir, p); }
int  getcwd(char *buf, size_t len)              { long r = S2(L_getcwd, buf, len); return r < 0 ? (int)r : 0; }
static void rd_close(void);                     /* dizin degisince readdir onbellegi bosalir */
int  rename(const char *s, const char *d)       { rd_close(); return (int)S2(L_rename, s, d); }
int  mkdir(const char *p)                       { rd_close(); return (int)S2(L_mkdir, p, 0755); }
int  chmod(const char *p, int mode)             { return (int)S2(L_chmod, p, mode); }
int  chown(const char *p, int uid)              { return (int)S3(L_chown, p, uid, -1); }
int  lx_chown_gid(const char *p, int uid, int gid) { return (int)S3(L_chown, p, uid, gid); }
int  getrandom(void *buf, size_t len)           { return (int)S3(L_getrandom, buf, len, 0); }
void clear_screen(void)                         { write(1, "\033[H\033[2J", 7); }
int  kill(int pid)                              { return (int)S2(L_kill, pid, 15); }

int unlink(const char *p) {
    rd_close();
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

/* i. girdi ("." ve ".." haric). Sirali okumada (0, 1, 2, ...) dizin acik tutulur ve
 * kaldigi yerden devam edilir; aksi halde bastan okunur. */
static struct { char path[512]; int fd, next; long pos, len; char buf[8192]; } rd = {.fd = -1};

static void rd_close(void) { if (rd.fd >= 0) close(rd.fd); rd.fd = -1; rd.path[0] = 0; }

int readdir(const char *p, int i, struct lum_dirent *e) {
    if (rd.fd < 0 || i != rd.next || strcmp(rd.path, p)) {
        rd_close();
        int fd = (int)S3(L_open, p, L_O_DIRECTORY | L_O_CLOEXEC, 0);
        if (fd < 0) return fd;
        rd.fd = fd; rd.next = 0; rd.pos = rd.len = 0;
        strlcpy(rd.path, p, sizeof rd.path);
    }
    for (;;) {
        if (rd.pos >= rd.len) {
            long n = S3(L_getdents64, rd.fd, rd.buf, sizeof rd.buf);
            if (n <= 0) { rd_close(); return 0; }
            rd.len = n; rd.pos = 0;
        }
        uint16_t reclen = *(uint16_t *)(rd.buf + rd.pos + 16);
        const char *name = rd.buf + rd.pos + 19;
        rd.pos += reclen;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (rd.next++ != i) continue;
        memset(e, 0, sizeof *e);
        strlcpy(e->name, name, sizeof e->name);
        char full[768];
        snprintf(full, sizeof full, "%s/%s", strcmp(p, "/") ? p : "", name);
        struct lstat_ l;
        if (S2(L_stat, full, &l) == 0) {
            e->ino = (uint32_t)l.ino;
            e->type = (l.mode & 0170000) == 0040000 ? FT_DIR : FT_FILE;
            e->size = (uint64_t)l.size;
            e->mtime = l.mtime;
        } else e->type = FT_FILE;
        return 1;
    }
}

/* LumFS'nin aninda kopyasi yerine gercek kopya: klasorler ic ice, izinler korunur;
 * yarida kalirsa yarim kopya silinir */
static int copy_file(const char *s, const char *d, uint32_t mode) {
    int in = (int)S3(L_open, s, O_RDONLY | L_O_CLOEXEC, 0);
    if (in < 0) return in;
    int out = (int)S3(L_open, d, O_WRONLY | O_CREAT | O_TRUNC | L_O_CLOEXEC, mode & 07777);
    if (out < 0) { close(in); return out; }
    static char b[65536];
    long n, r = 0;
    while ((n = read(in, b, sizeof b)) > 0) {
        long w = write(out, b, (size_t)n);
        if (w != n) { r = w < 0 ? w : -28 /* ENOSPC */; break; }
    }
    if (n < 0) r = n;
    close(in); close(out);
    if (r < 0) S1(L_unlink, d);
    else S2(L_chmod, d, mode & 07777);
    return (int)r;
}

static int copy_tree(const char *s, const char *d, int depth) {
    struct lstat_ l;
    long r = S2(L_stat, s, &l);
    if (r < 0) return (int)r;
    if ((l.mode & 0170000) != 0040000) return copy_file(s, d, l.mode);
    if (depth > 32) return -40;
    r = S2(L_mkdir, d, l.mode & 07777);
    if (r < 0) return (int)r;
    int fd = (int)S3(L_open, s, L_O_DIRECTORY | L_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    char *buf = malloc(8192);
    char *a = malloc(1024), *bpath = malloc(1024);
    int res = buf && a && bpath ? 0 : -12;
    long n;
    while (!res && (n = S3(L_getdents64, fd, buf, 8192)) > 0)
        for (long off = 0; off < n && !res;) {
            uint16_t reclen = *(uint16_t *)(buf + off + 16);
            const char *name = buf + off + 19;
            off += reclen;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            snprintf(a, 1024, "%s/%s", s, name);
            snprintf(bpath, 1024, "%s/%s", d, name);
            res = copy_tree(a, bpath, depth + 1);
        }
    close(fd);
    free(buf); free(a); free(bpath);
    return res;
}

int clone(const char *s, const char *d) {
    rd_close();
    struct lstat_ l;
    if (S2(L_stat, d, &l) == 0) return -17;               /* EEXIST */
    return copy_tree(s, d, 0);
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
    /* kok: Debian (squashfs) + ust katman. Ust katman veri bolumundeyse (/veri bagli) kurulu sistem,
     * RAM'deyse canli mod. Doluluk kurulu sistemde veri bolumunden okunur. */
    static char mi[16384];
    strlcpy(fi->device, "RAM", sizeof fi->device);
    fi->live = 1;
    if (S2(L_statfs, "/veri", sf) == 0 && read_file("/proc/self/mountinfo", mi, sizeof mi) > 0 && strstr(mi, " /veri ")) {
        fi->block_size = sf[1];
        fi->total_blocks = sf[2];
        fi->free_blocks = sf[4];
        fi->total_inodes = sf[5];
        fi->free_inodes = sf[6];
    }
    /* diske kurulu sistem: kok RAM'de ama /veri (kalici bolum) bagli -> canli degil */
    if (fi->live && read_file("/proc/self/mountinfo", mi, sizeof mi) > 0) {
        char *v = strstr(mi, " /veri ");
        if (v) {
            fi->live = 0;
            char *dash = strstr(v, " - ");
            if (dash) {
                char *src = strchr(dash + 3, ' ');
                if (src) {
                    src++;
                    char *e = strchr(src, ' ');
                    if (e) *e = 0;
                    const char *b2 = strrchr(src, '/');
                    strlcpy(fi->device, b2 ? b2 + 1 : src, sizeof fi->device);
                }
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------ surecler */
int pipe(int fds[2], int flags) { return (int)S2(L_pipe2, fds, (flags & O_NONBLOCK) | L_O_CLOEXEC); }

static bool watching;            /* port_watch cagrildi: cocuklar signalfd ile toplanir */

int spawn_io(const char *p, char *const argv[], int flags, const int fds[3]) {
    long acc = S2(21 /* access */, p, 1 /* X_OK */);
    if (acc < 0) return (int)(acc == -13 ? -8 /* ENOEXEC: calistirma izni yok */ : acc);
    long pid = S0(L_fork);
    if (pid < 0) return (int)pid;
    if (pid == 0) {
        if (fds) for (int i = 0; i < 3; i++) if (fds[i] >= 0 && fds[i] != i) S2(L_dup2, fds[i], i);
        if (flags & SPAWN_DETACH) S0(L_setsid);
        char **envp = environ_;
        static char *nenv[64];
        static char home[96], xdg_e[48], dbus_e[80], shell_e[48];
        if (flags & SPAWN_AS_UID) {
            int uid = (flags >> 16) & 0xFFFF;
            /* oturum ortami: HOME/USER/LOGNAME hedef kullanicinin; gruplar /etc/group'tan (initgroups) */
            static char user_e[48], logname_e[48];
            struct user u = {0};
            int gid = uid, gids[32], ng = 0;
            if (user_by_uid(uid, &u) == 0) {
                snprintf(home, sizeof home, "HOME=%s", u.home);
                snprintf(user_e, sizeof user_e, "USER=%s", u.name);
                snprintf(logname_e, sizeof logname_e, "LOGNAME=%s", u.name);
                gid = u.gid;
                ng = user_groups(u.name, gid, gids, 32);
            } else {
                snprintf(home, sizeof home, "HOME=/tmp");
                snprintf(user_e, sizeof user_e, "USER=%d", uid);
                snprintf(logname_e, sizeof logname_e, "LOGNAME=%d", uid);
                gids[ng++] = gid;
            }
            /* kullanicinin calisma dizini (XDG_RUNTIME_DIR) ve oturum D-Bus'i: /run/user/<uid> */
            char rd[32];
            snprintf(rd, sizeof rd, "/run/user/%d", uid);
            S2(L_mkdir, "/run/user", 0755);
            if (S2(L_mkdir, rd, 0700) == 0) S3(L_chown, rd, uid, gid);
            snprintf(xdg_e, sizeof xdg_e, "XDG_RUNTIME_DIR=%s", rd);
            snprintf(dbus_e, sizeof dbus_e, "DBUS_SESSION_BUS_ADDRESS=unix:path=%s/bus", rd);
            snprintf(shell_e, sizeof shell_e, "SHELL=%s", u.shell[0] == '/' ? u.shell : "/bin/bash");
            int k = 0;
            for (char **e = environ_; e && *e && k < 54; e++)
                if (strncmp(*e, "HOME=", 5) && strncmp(*e, "USER=", 5) && strncmp(*e, "LOGNAME=", 8) &&
                    strncmp(*e, "XDG_RUNTIME_DIR=", 16) && strncmp(*e, "DBUS_SESSION_BUS_ADDRESS=", 25) &&
                    strncmp(*e, "SHELL=", 6)) nenv[k++] = *e;
            nenv[k++] = home;
            nenv[k++] = user_e;
            nenv[k++] = logname_e;
            nenv[k++] = xdg_e;
            nenv[k++] = dbus_e;
            nenv[k++] = shell_e;
            nenv[k] = 0;
            envp = nenv;
            if (S2(L_setgroups, ng, gids) < 0 || S1(L_setgid, gid) < 0 || S1(L_setuid, uid) < 0)
                S1(L_exit_group, 126);                  /* kimlik degistirilemedi: root olarak calistirma */
        }
        uint64_t mask = 0;                      /* engellenen sinyaller devralinmasin */
        S4(L_sigprocmask, 2 /* SIG_SETMASK */, &mask, 0, 8);
        S3(L_execve, p, argv, envp);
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
            pi->ticks = (uint64_t)(fields[11] + fields[12]) * 5 / 2;   /* 100 Hz -> 250 Hz tik */
            pi->mem_pages = (uint64_t)fields[21];
            if (pi->pid == 2 || pi->ppid == 2) continue;  /* cekirdek is parcaciklari (kthreadd) listelenmez */
            pi->user = 1;
            snprintf(path, sizeof path, "/proc/%s/status", name);
            static char sb[2048];
            if (read_file(path, sb, sizeof sb) > 0) {
                pi->uid = (int)num_after(sb, "Uid:");
                long rss_kb = num_after(sb, "VmRSS:");      /* stat'taki rss yaklasik (kucuk sureclerde 0) */
                if (rss_kb > 0) pi->mem_pages = (uint64_t)rss_kb / 4;
            }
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
        si->tasks = 0;
        int pfd = (int)S3(L_open, "/proc", L_O_DIRECTORY | L_O_CLOEXEC, 0);
        if (pfd >= 0) {
            static char db[8192];
            long n;
            while ((n = S3(L_getdents64, pfd, db, sizeof db)) > 0)
                for (long off = 0; off < n; off += *(uint16_t *)(db + off + 16))
                    if (db[off + 19] >= '1' && db[off + 19] <= '9') si->tasks++;
            close(pfd);
        }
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
    case SYSCTL_KBD_REPEAT: {
        extern void lx_kbd_repeat(int delay_ms, int rate_cps);
        lx_kbd_repeat((int)(v >> 16), (int)(v & 0xFFFF));
        return 0;
    }
    case SYSCTL_VOLUME: return (int)sound_call(SND_SET_VOLUME, v);
    case SYSCTL_MUTE:   return (int)sound_call(SND_SET_MUTE, v);
    }
    return -22;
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

static int rep_delay = 500, rep_period = 33;
static void apply_repeat(int fd) {
    unsigned int r[2] = {(unsigned)rep_delay, (unsigned)rep_period};
    S3(L_ioctl, fd, 0x40084503 /* EVIOCSREP */, r);       /* klavye olmayan aygitlarda hata verir: sorun degil */
}
static int rep_delay_get(void) { return rep_delay; }
static int rep_period_get(void) { return rep_period; }
void lx_kbd_repeat(int delay_ms, int rate_cps) {
    rep_delay = delay_ms > 0 ? delay_ms : 500;
    rep_period = rate_cps > 0 ? 1000 / rate_cps : 33;
    for (int i = 0; i < ninputs; i++) if (inputs[i].fd >= 0) apply_repeat(inputs[i].fd);
}

static void in_push(struct lum_input *e) {
    int nx = (inq_t + 1) % INQ;
    if (nx == inq_h) return;
    inq[inq_t] = *e;
    inq_t = nx;
}

static int rep_delay_get(void);
static int rep_period_get(void);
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
        {   unsigned int r[2] = {(unsigned)rep_delay_get(), (unsigned)rep_period_get()};
            S3(L_ioctl, fd, 0x40084503, r); }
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
    case 104: e.key = KEY_PGUP; break;
    case 109: e.key = KEY_PGDN; break;
    case 87: e.key = KEY_F11; break;
    case 88: e.key = KEY_F12; break;
    default:
        if (code >= 59 && code <= 68) e.key = KEY_F1 + (uint32_t)(code - 59);   /* F1..F10 */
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
                    struct lum_input m = {KMSG_INPUT, IN_MOUSE, 0, 0, (uint32_t)((k_shift ? MOD_SHIFT : 0) | (k_ctrl ? MOD_CTRL : 0) | (k_alt ? MOD_ALT : 0)), m_dx, m_dy, m_dz, (uint32_t)m_buttons};
                    in_push(&m);
                    m_dx = m_dy = m_dz = 0;
                    m_moved = false;
                }
                if (a_moved) {
                    struct lum_input m = {KMSG_INPUT, IN_MOUSE_ABS, 0, 0, (uint32_t)((k_shift ? MOD_SHIFT : 0) | (k_ctrl ? MOD_CTRL : 0) | (k_alt ? MOD_ALT : 0)), a_x, a_y, m_dz, (uint32_t)m_buttons};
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
/* uzak masaustu (VNC, root): olayi pencere sunucusuna KMSG_INPUT olarak ilet */
int input_inject(const struct lum_input *e) {
    int ws = port_lookup("windowserver");
    if (ws < 0) return ws;
    struct lum_msg m;
    memset(&m, 0, sizeof m);
    m.len = sizeof *e;
    m.reply = KMSG_INJECT_REPLY;
    memcpy(m.data, e, sizeof *e);
    return port_send(ws, &m);
}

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

/* ------------------------------------------------------------ ekran
 * Oncelik DRM/KMS (/dev/dri/card0): gercek mod listesi (EDID), canli cozunurluk
 * degisimi, "dirty" bildirimi (virtio-gpu, vmwgfx/VirtualBox). Yoksa /dev/fb0
 * (VESA/EFI framebuffer, tek mod). */
struct drm_modeinfo {
    uint32_t clock;
    uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
    uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
    uint32_t vrefresh, flags, type;
    char name[32];
};
_Static_assert(sizeof(struct drm_modeinfo) == 68, "drm_modeinfo");
#define DRM_RES        0xC04064A0
#define DRM_GETCRTC    0xC06864A1
#define DRM_SETCRTC    0xC06864A2
#define DRM_GETENCODER 0xC01464A6
#define DRM_GETCONN    0xC05064A7
#define DRM_ADDFB      0xC01C64AE
#define DRM_RMFB       0xC00464AF
#define DRM_DIRTYFB    0xC01864B1
#define DRM_CREATE_DUMB 0xC02064B2
#define DRM_MAP_DUMB   0xC01064B3
#define DRM_DESTROY_DUMB 0xC00464B4
#define DRM_SET_MASTER 0x0000641E

static int fb_fd = -1, drm_fd = -1;
static struct lum_fbinfo fbi;
static struct drm_modeinfo drm_modes[64];
static int drm_nmodes, drm_cur = -1;
static uint32_t drm_conn, drm_crtc, drm_fb, drm_handle;
static void *drm_map;
static uint64_t drm_size;

static bool drm_probe(void) {
    if (drm_fd >= 0) return true;
    int fd = (int)S3(L_open, "/dev/dri/card0", O_RDWR | L_O_CLOEXEC, 0);
    if (fd < 0) return false;
    S3(L_ioctl, fd, DRM_SET_MASTER, 0);
    uint32_t crtcs[8] = {0}, conns[8] = {0}, encs[8] = {0};
    struct { uint64_t fbs, crtcs, conns, encs; uint32_t nfb, ncrtc, nconn, nenc, minw, maxw, minh, maxh; } res;
    memset(&res, 0, sizeof res);
    res.crtcs = (uint64_t)crtcs; res.conns = (uint64_t)conns; res.encs = (uint64_t)encs;
    res.ncrtc = res.nconn = res.nenc = 8;
    if (S3(L_ioctl, fd, DRM_RES, &res) < 0 || !res.nconn || !res.ncrtc) { close(fd); return false; }
    /* ilk bagli konnektor */
    for (uint32_t k = 0; k < res.nconn && k < 8; k++) {
        struct { uint64_t encs, modes, props, pvals; uint32_t nmodes, nprops, nenc, enc_id, conn_id, type, type_id,
                 connection, mmw, mmh, subpixel, pad; } c;
        memset(&c, 0, sizeof c);
        c.conn_id = conns[k];
        if (S3(L_ioctl, fd, DRM_GETCONN, &c) < 0) continue;     /* sayilari ogren */
        if (c.connection != 1 || !c.nmodes) continue;          /* 1 = bagli */
        uint32_t n = c.nmodes > 64 ? 64 : c.nmodes;
        static uint32_t encbuf[16];
        memset(&c, 0, sizeof c);
        c.conn_id = conns[k];
        c.modes = (uint64_t)drm_modes; c.nmodes = n;
        c.encs = (uint64_t)encbuf; c.nenc = 16;
        if (S3(L_ioctl, fd, DRM_GETCONN, &c) < 0) continue;
        drm_nmodes = (int)(c.nmodes > 64 ? 64 : c.nmodes);
        drm_conn = conns[k];
        /* CRTC: konnektorun su anki kodlayicisinin CRTC'si, yoksa ilki */
        drm_crtc = crtcs[0];
        if (c.enc_id) {
            struct { uint32_t id, type, crtc, possible, clones; } e = {c.enc_id, 0, 0, 0, 0};
            if (S3(L_ioctl, fd, DRM_GETENCODER, &e) == 0 && e.crtc) drm_crtc = e.crtc;
        }
        drm_fd = fd;
        return true;
    }
    close(fd);
    return false;
}

/* modlari WxH olarak tekillestir; tercih edilen (type & 8) en basta */
static void drm_fill_info(void) {
    memset(&fbi, 0, sizeof fbi);
    int pref = 0;
    for (int i = 0; i < drm_nmodes; i++) if (drm_modes[i].type & 8) { pref = i; break; }
    int order[64], no = 0;
    order[no++] = pref;
    for (int i = 0; i < drm_nmodes; i++) if (i != pref) order[no++] = i;
    for (int k = 0; k < no && fbi.nmodes < 24; k++) {
        struct drm_modeinfo *m = &drm_modes[order[k]];
        if (m->hdisplay < 640 || m->vdisplay < 480 || (m->flags & 0x10 /* interlace */)) continue;
        bool dup = false;
        for (int j = 0; j < fbi.nmodes; j++) if (fbi.modes[j].w == m->hdisplay && fbi.modes[j].h == m->vdisplay) dup = true;
        if (dup) continue;
        fbi.modes[fbi.nmodes].w = (int16_t)m->hdisplay;
        fbi.modes[fbi.nmodes].h = (int16_t)m->vdisplay;
        fbi.nmodes++;
    }
    fbi.can_switch = 1;
    strlcpy(fbi.driver, "DRM/KMS", sizeof fbi.driver);
    char b[64];
    if (read_file("/sys/class/drm/card0/device/driver/module/drivers", b, sizeof b) <= 0) {
        /* surucu adi: /sys/class/drm/card0/device/driver baglantisinin son parcasi */
    }
}

/* QEMU (bochs-drm), Mac'te HVF ile: ekran tamponunun guncellenen alani (pitch*(h-1) + w*4)
 * 4 KB'in kati degilse QEMU kendini kapatir (hvf-all.c do_hv_vm_protect). Bu durumda
 * satirlar biraz doldurulur: p*(h-1) + w = 0 (mod 1024). Diger suruculerde dokunulmaz. */
static int drm_pad_px(int w, int h) {
    static int bochs = -1;
    if (bochs < 0) {
        char b[128];
        long n = S3(89 /* readlink */, "/sys/class/drm/card0/device/driver", b, sizeof b - 1);
        if (n > 0) b[n] = 0;
        bochs = n > 0 && strstr(b, "bochs") != 0;
    }
    if (!bochs) return w;
    for (int p = (w + 7) & ~7; p < w + 1024; p += 8)            /* QEMU: sanal genislik 8'in kati */
        if (((long)p * (h - 1) + w) % 1024 == 0) return p;
    return w;
}

static int drm_set_px(int idx, int pw);
static int drm_set(int w, int h) {
    int idx = -1;
    for (int i = 0; i < drm_nmodes && idx < 0; i++) if (drm_modes[i].type & 8 && (!w || (drm_modes[i].hdisplay == w && drm_modes[i].vdisplay == h))) idx = i;
    for (int i = 0; i < drm_nmodes && idx < 0; i++) if (drm_modes[i].hdisplay == w && drm_modes[i].vdisplay == h) idx = i;
    if (idx < 0 && !w) idx = 0;
    if (idx < 0) return -22;
    struct drm_modeinfo *m = &drm_modes[idx];
    int pw = drm_pad_px(m->hdisplay, m->vdisplay);
    int r = drm_set_px(idx, pw);
    if (r < 0 && drm_fb) {
        /* ekran bellegi (bochs: 16 MB) eski + yeni tampona yetmiyor: once eskisini birak */
        struct { uint64_t conns; uint32_t nconn, crtc, fb, x, y, gamma, valid; struct drm_modeinfo mode; } off;
        memset(&off, 0, sizeof off);
        off.crtc = drm_crtc;
        S3(L_ioctl, drm_fd, DRM_SETCRTC, &off);
        if (drm_map) S2(L_munmap, drm_map, drm_size);
        S3(L_ioctl, drm_fd, DRM_RMFB, &drm_fb);
        S3(L_ioctl, drm_fd, DRM_DESTROY_DUMB, &drm_handle);
        drm_map = 0; drm_fb = drm_handle = 0;
        r = drm_set_px(idx, pw);
    }
    if (r < 0 && pw != m->hdisplay) r = drm_set_px(idx, m->hdisplay);   /* son care: doldurmasiz */
    if (r < 0 && !drm_fb && drm_cur >= 0) drm_set_px(drm_cur, drm_pad_px(drm_modes[drm_cur].hdisplay, drm_modes[drm_cur].vdisplay));
    return r;
}

static int drm_set_px(int idx, int pw) {
    struct drm_modeinfo *m = &drm_modes[idx];
    struct { uint32_t h, w, bpp, flags, handle, pitch; uint64_t size; } cd = {m->vdisplay, (uint32_t)pw, 32, 0, 0, 0, 0};
    if (S3(L_ioctl, drm_fd, DRM_CREATE_DUMB, &cd) < 0) return -12;
    struct { uint32_t fb_id, w, h, pitch, bpp, depth, handle; } af = {0, m->hdisplay, m->vdisplay, cd.pitch, 32, 24, cd.handle};
    if (S3(L_ioctl, drm_fd, DRM_ADDFB, &af) < 0) { S3(L_ioctl, drm_fd, DRM_DESTROY_DUMB, &cd.handle); return -5; }
    struct { uint32_t handle, pad; uint64_t offset; } md = {cd.handle, 0, 0};
    S3(L_ioctl, drm_fd, DRM_MAP_DUMB, &md);
    long a = sys6(L_mmap, 0, (long)cd.size, 3, 1, drm_fd, (long)md.offset);
    if (a < 0 && a > -4096) { S3(L_ioctl, drm_fd, DRM_RMFB, &af.fb_id); S3(L_ioctl, drm_fd, DRM_DESTROY_DUMB, &cd.handle); return -12; }
    memset((void *)a, 0, cd.size);
    struct { uint64_t conns; uint32_t nconn, crtc, fb, x, y, gamma, valid; struct drm_modeinfo mode; } sc;
    memset(&sc, 0, sizeof sc);
    sc.conns = (uint64_t)&drm_conn; sc.nconn = 1; sc.crtc = drm_crtc; sc.fb = af.fb_id; sc.valid = 1; sc.mode = *m;
    if (S3(L_ioctl, drm_fd, DRM_SETCRTC, &sc) < 0) {
        S2(L_munmap, a, cd.size);
        S3(L_ioctl, drm_fd, DRM_RMFB, &af.fb_id);
        S3(L_ioctl, drm_fd, DRM_DESTROY_DUMB, &cd.handle);
        return -5;
    }
    /* eski tamponu birak */
    if (drm_map) S2(L_munmap, drm_map, drm_size);
    if (drm_fb) S3(L_ioctl, drm_fd, DRM_RMFB, &drm_fb);
    if (drm_handle) S3(L_ioctl, drm_fd, DRM_DESTROY_DUMB, &drm_handle);
    drm_map = (void *)a; drm_size = cd.size; drm_fb = af.fb_id; drm_handle = cd.handle; drm_cur = idx;
    fbi.width = m->hdisplay; fbi.height = m->vdisplay; fbi.pitch = (int)cd.pitch; fbi.bpp = 32;
    return 0;
}

static void console_graphics(bool on) {
    int tty = (int)S3(L_open, "/dev/tty0", O_RDWR | L_O_CLOEXEC, 0);
    if (tty >= 0) { S3(L_ioctl, tty, 0x4B3A /* KDSETMODE */, on ? 1 : 0); close(tty); }
}

int fb_info(struct lum_fbinfo *i) {
    if (drm_probe()) {
        int w = fbi.width, h = fbi.height, p = fbi.pitch;
        drm_fill_info();
        if (drm_cur >= 0) { fbi.width = w; fbi.height = h; fbi.pitch = p; fbi.bpp = 32; }
        else {                                          /* henuz kurulmadi: tercih edilen mod */
            fbi.width = fbi.modes[0].w; fbi.height = fbi.modes[0].h; fbi.bpp = 32; fbi.pitch = fbi.width * 4;
        }
        *i = fbi;
        return 0;
    }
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
    console_graphics(true);
    if (drm_fd >= 0) {
        if (!drm_map && drm_set(0, 0) < 0) return 0;
        return drm_map;
    }
    long a = sys6(L_mmap, 0, (long)fbi.pitch * fbi.height, 3, 1, fb_fd, 0);
    return a < 0 && a > -4096 ? 0 : (void *)a;
}

int fb_setmode(int w, int h) {
    if (drm_fd >= 0) return drm_set(w, h);
    return w == fbi.width && h == fbi.height ? 0 : -22;
}

/* cizilen alani ekran kartina bildir (DRM "dirty"): bazi suruculer ancak boyle gunceller */
static uint8_t *mirror;                 /* VNC/ekran goruntusu kopyasi (/dev/shm/lum-ekran) */
static uint64_t mirror_size, mirror_check;
static void mirror_update(int x, int y, int w, int h) {
    uint64_t now = uptime_ms();
    if (!mirror && now - mirror_check > 1000) {         /* paylasim istendi mi? */
        mirror_check = now;
        int fd = open("/dev/shm/lum-ekran", O_RDWR);
        if (fd >= 0) {
            mirror_size = (uint64_t)fbi.pitch * fbi.height;
            S2(L_ftruncate, fd, mirror_size);
            long a = sys6(L_mmap, 0, (long)mirror_size, 3, 1, fd, 0);
            close(fd);
            if (!(a < 0 && a > -4096)) { mirror = (uint8_t *)a; x = 0; y = 0; w = fbi.width; h = fbi.height; }
        }
    }
    if (!mirror) return;
    struct lstat_ l;
    if (now - mirror_check > 1000) {                    /* paylasim bitti mi? */
        mirror_check = now;
        if (S2(L_stat, "/dev/shm/lum-ekran", &l) < 0) { S2(L_munmap, mirror, mirror_size); mirror = 0; return; }
    }
    const uint8_t *src = drm_map ? (const uint8_t *)drm_map : 0;
    if (!src) return;
    for (int r = y; r < y + h && r < fbi.height; r++)
        memcpy(mirror + (size_t)r * fbi.pitch + (size_t)x * 4, src + (size_t)r * fbi.pitch + (size_t)x * 4, (size_t)w * 4);
}

void fb_damage(int x, int y, int w, int h) {
    mirror_update(x, y, w, h);
    if (drm_fd < 0 || !drm_fb) return;
    struct { uint16_t x1, y1, x2, y2; } clip = {(uint16_t)x, (uint16_t)y, (uint16_t)(x + w), (uint16_t)(y + h)};
    struct { uint32_t fb, flags, color, nclips; uint64_t clips; } d = {drm_fb, 0, 0, 1, (uint64_t)&clip};
    S3(L_ioctl, drm_fd, DRM_DIRTYFB, &d);
}

int fb_release(void) { console_graphics(false); return 0; }

/* acilis animasyonu: DRM'e dokunmadan dogrudan /dev/fb0 (efifb/vesafb, sonra surucunun fbdev'i).
 * ident: tampon kimligi (fiziksel adres ^ boyut); degisirse yeniden eslenmeli. */
void *lx_fbdev_map(int *w, int *h, int *pitch, int *bpp, uint64_t *ident, uint64_t *size) {
    int fd = (int)S3(L_open, "/dev/fb0", O_RDWR | L_O_CLOEXEC, 0);
    if (fd < 0) return 0;
    uint32_t v[40];
    uint8_t f[80];
    if (S3(L_ioctl, fd, 0x4600, v) < 0 || S3(L_ioctl, fd, 0x4602, f) < 0) { close(fd); return 0; }
    *w = (int)v[0]; *h = (int)v[1]; *bpp = (int)v[6];
    *pitch = (int)*(uint32_t *)(f + 48);
    uint64_t start = *(uint64_t *)(f + 16), len = *(uint32_t *)(f + 24);
    *ident = start ^ (len << 32) ^ (uint64_t)*w << 16 ^ (uint64_t)*h;
    *size = (uint64_t)*pitch * (uint64_t)*h;
    long a = sys6(L_mmap, 0, (long)*size, 3, 1, fd, 0);
    close(fd);
    return a < 0 && a > -4096 ? 0 : (void *)a;
}
void lx_fbdev_unmap(void *p, uint64_t size) { if (p) S2(L_munmap, p, size); }
uint64_t lx_fbdev_ident(void) {
    int fd = (int)S3(L_open, "/dev/fb0", O_RDONLY | L_O_CLOEXEC, 0);
    if (fd < 0) return 0;
    uint32_t v[40];
    uint8_t f[80];
    uint64_t id = 0;
    if (S3(L_ioctl, fd, 0x4600, v) == 0 && S3(L_ioctl, fd, 0x4602, f) == 0)
        id = *(uint64_t *)(f + 16) ^ ((uint64_t)*(uint32_t *)(f + 24) << 32) ^ (uint64_t)v[0] << 16 ^ (uint64_t)v[1];
    close(fd);
    return id;
}
void lx_console_graphics(int on) { console_graphics(on != 0); }

/* ekran goruntusu / VNC (root): gosterilen tamponu salt okunur esle */
const void *fb_map_ro(long old_pages) {
    (void)old_pages;
    if (getuid() != 0) return 0;
    struct lum_fbinfo t;
    if (drm_probe()) {
        /* DRM tamponu baska surece eslenemez: pencere sunucusu /dev/shm/lum-ekran'a kopyalar */
        if (fb_info(&t) < 0) return 0;
        uint64_t sz = (uint64_t)fbi.modes[0].w * 4 * 4096;      /* en buyuk mod icin yeterli */
        int fd = (int)S3(L_open, "/dev/shm/lum-ekran", O_RDWR | O_CREAT | L_O_CLOEXEC, 0600);
        if (fd < 0) return 0;
        S2(L_ftruncate, fd, sz);
        long a = sys6(L_mmap, 0, (long)sz, 1, 1, fd, 0);
        close(fd);
        return a < 0 && a > -4096 ? 0 : (const void *)a;
    }
    if (fb_info(&t) < 0) return 0;
    long a = sys6(L_mmap, 0, (long)fbi.pitch * fbi.height, 1, 1, fb_fd, 0);
    return a < 0 && a > -4096 ? 0 : (const void *)a;
}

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

/* etkin ag arayuzu: kablolu once, sonra kablosuz; "lo" haric, bagli olan tercih edilir */
static bool net_iface(char *name, size_t n) {
    int fd = (int)S3(L_open, "/sys/class/net", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    if (fd < 0) return false;
    static char db[4096];
    char best[32] = "";
    int best_score = -1;
    long got;
    while ((got = S3(L_getdents64, fd, db, sizeof db)) > 0)
        for (long off = 0; off < got;) {
            uint16_t rl = *(uint16_t *)(db + off + 16);
            const char *nm = db + off + 19;
            off += rl;
            if (nm[0] == '.' || !strcmp(nm, "lo") || strlen(nm) >= sizeof best) continue;
            char p[96], b[16];
            snprintf(p, sizeof p, "/sys/class/net/%s/operstate", nm);
            int score = read_file(p, b, sizeof b) > 0 && b[0] == 'u' ? 2 : 0;
            snprintf(p, sizeof p, "/sys/class/net/%s/wireless", nm);
            struct lstat_ l;
            if (S2(L_stat, p, &l) != 0) score++;          /* kablolu */
            if (score > best_score) { best_score = score; strlcpy(best, nm, sizeof best); }
        }
    close(fd);
    if (!best[0]) return false;
    strlcpy(name, best, n);
    return true;
}

static uint32_t if_ioctl_addr(const char *ifn, unsigned long req) {
    int s = (int)S3(L_socket, AF_INET_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
    if (s < 0) return 0;
    struct { char name[16]; struct lsockaddr_in a; uint8_t pad[8]; } ifr;
    memset(&ifr, 0, sizeof ifr);
    strlcpy(ifr.name, ifn, sizeof ifr.name);
    long r = S3(L_ioctl, s, req, &ifr);
    close(s);
    return r < 0 ? 0 : be32(ifr.a.addr);
}

static uint64_t stat_num(const char *ifn, const char *f) {
    char p[128], b[32];
    snprintf(p, sizeof p, "/sys/class/net/%s/statistics/%s", ifn, f);
    return read_file(p, b, sizeof b) > 0 ? (uint64_t)strtol(b, 0, 10) : 0;
}

int net_info(struct lum_netinfo *n) {
    memset(n, 0, sizeof *n);
    char ifn[32], b[256], p[128];
    if (!net_iface(ifn, sizeof ifn)) return 0;
    n->present = 1;
    snprintf(p, sizeof p, "/sys/class/net/%s/address", ifn);
    if (read_file(p, b, sizeof b) > 0) for (int i = 0; i < 6; i++) n->mac[i] = (uint8_t)strtol(b + i * 3, 0, 16);
    snprintf(p, sizeof p, "/sys/class/net/%s/operstate", ifn);
    n->link = read_file(p, b, sizeof b) > 0 && b[0] == 'u';
    n->ip = if_ioctl_addr(ifn, 0x8915 /* SIOCGIFADDR */);
    n->mask = if_ioctl_addr(ifn, 0x891B /* SIOCGIFNETMASK */);
    n->configured = n->ip != 0;
    /* varsayilan yol: /proc/net/route, Destination 00000000 olan satirin Gateway'i (ag sirasi) */
    static char rt[2048];
    if (read_file("/proc/net/route", rt, sizeof rt) > 0)
        for (char *l = strchr(rt, '\n'); l && *++l;) {
            char dev[32] = "";
            int k = 0;
            while (l[k] && l[k] != '\t' && k < 31) { dev[k] = l[k]; k++; }
            dev[k] = 0;
            char *f = l + k + 1;
            if (!strncmp(f, "00000000", 8) && !strcmp(dev, ifn)) {
                n->gw = be32((uint32_t)strtol(f + 9, 0, 16));
                break;
            }
            l = strchr(l, '\n');
            if (!l) break;
        }
    n->dns = dns_server();
    n->rx_packets = stat_num(ifn, "rx_packets");
    n->tx_packets = stat_num(ifn, "tx_packets");
    n->rx_bytes = stat_num(ifn, "rx_bytes");
    n->tx_bytes = stat_num(ifn, "tx_bytes");
    /* surucu adi: /sys/class/net/<if>/device/driver -> .../<surucu> */
    snprintf(p, sizeof p, "/sys/class/net/%s/device/driver", ifn);
    long ln = S3(89 /* readlink */, p, b, sizeof b - 1);
    if (ln > 0) { b[ln] = 0; char *sl = strrchr(b, '/'); snprintf(n->driver, sizeof n->driver, "%s (%s)", sl ? sl + 1 : b, ifn); }
    else strlcpy(n->driver, ifn, sizeof n->driver);
    return 0;
}

static int run_wait(const char *path, char *const argv[]) {
    int pid = spawn(path, argv, 0);
    return pid < 0 ? pid : wait(pid);
}

int net_dhcp(void) {
    if (getuid() != 0) return (int)wm_ctl(WMCTL_ROOTOP, ROOTOP_DHCP);
    char ifn[32];
    if (!net_iface(ifn, sizeof ifn)) return -19;
    char *ip_up[] = {"ip", "link", "set", ifn, "up", 0};
    run_wait("/usr/bin/ip", ip_up);
    char *argv[] = {"udhcpc", "-q", "-n", "-t", "4", "-i", ifn, "-s", LUM_LIB "udhcpc.sh", 0};
    return run_wait(LUM_LIB "busybox", argv) == 0 ? 0 : -110;
}

static uint16_t csum(const uint8_t *d, int n) {
    uint32_t s = 0;
    for (int i = 0; i + 1 < n; i += 2) s += (uint32_t)(d[i] << 8 | d[i + 1]);
    if (n & 1) s += (uint32_t)d[n - 1] << 8;
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)~s;
}

/* ICMP yanki (ping) - ayricaliksiz "ping soketi" (net.ipv4.ping_group_range) */
long net_ping(uint32_t ip, long timeout) {
    int fd = (int)S3(L_socket, AF_INET_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 1 /* IPPROTO_ICMP */);
    if (fd < 0) return fd;
    uint8_t pkt[16] = {8, 0, 0, 0, 0x4C, 0x55, 0, 1, 'L', 'u', 'm', 'a', 'n', 'o', 'v', '!'};
    uint16_t c = csum(pkt, sizeof pkt);
    pkt[2] = (uint8_t)(c >> 8); pkt[3] = (uint8_t)c;
    struct lsockaddr_in a = {AF_INET_, 0, be32(ip), {0}};
    uint64_t t0 = uptime_ms();
    if (sys6(L_sendto, fd, (long)pkt, sizeof pkt, 0, (long)&a, sizeof a) < 0) { close(fd); return -101; }
    for (;;) {
        long left = timeout - (long)(uptime_ms() - t0);
        if (left <= 0) break;
        struct lpollfd pf = {fd, 1, 0};
        if (S3(L_poll, &pf, 1, left) <= 0) break;
        uint8_t r[128];
        long n = S3(L_read, fd, r, sizeof r);
        if (n >= 8 && r[0] == 0) { close(fd); long ms = (long)(uptime_ms() - t0); return ms ? ms : 1; }
    }
    close(fd);
    return -110;
}

/* SNTP: pool.ntp.org'dan saat; root ise sistem saati ayarlanir. Doner: unix zamani */
long net_ntp(void) {
    if (getuid() != 0) { long r = wm_ctl(WMCTL_ROOTOP, ROOTOP_NTP); return r; }
    uint32_t ip;
    if (net_resolve("pool.ntp.org", &ip) < 0) return -2;
    int fd = (int)S3(L_socket, AF_INET_, SOCK_DGRAM_ | SOCK_CLOEXEC_, 0);
    uint8_t q[48] = {0x1B};
    struct lsockaddr_in a = {AF_INET_, be16(123), be32(ip), {0}};
    for (int tries = 0; tries < 3; tries++) {
        sys6(L_sendto, fd, (long)q, sizeof q, 0, (long)&a, sizeof a);
        struct lpollfd pf = {fd, 1, 0};
        if (S3(L_poll, &pf, 1, 2000) <= 0) continue;
        uint8_t r[48];
        if (S3(L_read, fd, r, sizeof r) < 48) continue;
        uint32_t secs = (uint32_t)r[40] << 24 | (uint32_t)r[41] << 16 | (uint32_t)r[42] << 8 | r[43];
        close(fd);
        long unix = (long)secs - 2208988800L;
        struct ltimespec t = {unix, 0};
        S2(227 /* clock_settime */, 0, &t);
        return unix;
    }
    close(fd);
    return -110;
}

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
int  radio_scan(void)                       { return -38; }

/* ------------------------------------------------------------ donanim listesi (/sys) */
static const char *pci_vendor(uint32_t v) {
    switch (v) {
    case 0x8086: return "Intel";       case 0x1022: return "AMD";        case 0x1002: return "AMD/ATI";
    case 0x10DE: return "NVIDIA";      case 0x10EC: return "Realtek";    case 0x14E4: return "Broadcom";
    case 0x168C: return "Qualcomm Atheros"; case 0x17CB: return "Qualcomm"; case 0x14C3: return "MediaTek";
    case 0x1B4B: return "Marvell";     case 0x144D: return "Samsung";    case 0x15B7: return "SanDisk/WD";
    case 0x1987: return "Phison";      case 0x1C5C: return "SK hynix";   case 0x80EE: return "VirtualBox";
    case 0x15AD: return "VMware";      case 0x1AF4: return "Virtio";     case 0x1B36: return "QEMU";
    case 0x1234: return "QEMU";        case 0x1106: return "VIA";        case 0x1912: return "Renesas";
    default: return 0;
    }
}
static const char *pci_kind(uint32_t cls) {
    switch (cls >> 16) {
    case 0x01: return (cls >> 8 & 0xFF) == 0x08 ? "NVMe denetleyici" : (cls >> 8 & 0xFF) == 0x06 ? "SATA denetleyici" : "Depolama denetleyici";
    case 0x02: return (cls >> 8 & 0xFF) == 0x80 ? "Kablosuz ag" : "Ethernet";
    case 0x03: return "Ekran karti";
    case 0x04: return (cls >> 8 & 0xFF) == 0x03 ? "Ses (HD Audio)" : "Cokluortam";
    case 0x06: return "Kopru";
    case 0x0C: return (cls >> 8 & 0xFF) == 0x03 ? "USB denetleyici" : "Seri veriyolu";
    case 0x0D: return "Kablosuz";
    default: return "Aygit";
    }
}
static void link_base(const char *path, char *out, size_t n) {
    char b[256];
    long ln = S3(89 /* readlink */, path, b, sizeof b - 1);
    if (ln <= 0) { strlcpy(out, "-", n); return; }
    b[ln] = 0;
    char *sl = strrchr(b, '/');
    strlcpy(out, sl ? sl + 1 : b, n);
}

int devlist(struct lum_devinfo *d, int max) {
    int n = 0;
    static char db[8192];
    char p[160], b[64];
    int fd = (int)S3(L_open, "/sys/bus/pci/devices", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    long got;
    while (fd >= 0 && n < max && (got = S3(L_getdents64, fd, db, sizeof db)) > 0)
        for (long off = 0; off < got && n < max;) {
            uint16_t rl = *(uint16_t *)(db + off + 16);
            const char *nm = db + off + 19;
            off += rl;
            if (nm[0] == '.') continue;
            uint32_t ven = 0, dev = 0, cls = 0;
            snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/vendor", nm); if (read_file(p, b, sizeof b) > 0) ven = (uint32_t)strtol(b, 0, 16);
            snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/device", nm); if (read_file(p, b, sizeof b) > 0) dev = (uint32_t)strtol(b, 0, 16);
            snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/class", nm); if (read_file(p, b, sizeof b) > 0) cls = (uint32_t)strtol(b, 0, 16);
            if ((cls >> 16) == 0x06) continue;                      /* kopruleri gosterme */
            struct lum_devinfo *e = &d[n++];
            memset(e, 0, sizeof *e);
            strlcpy(e->bus, "PCI", sizeof e->bus);
            strlcpy(e->kind, pci_kind(cls), sizeof e->kind);
            const char *vn = pci_vendor(ven);
            if (vn) snprintf(e->name, sizeof e->name, "%s %04x", vn, dev);
            else snprintf(e->name, sizeof e->name, "%04x:%04x", ven, dev);
            snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/driver", nm);
            link_base(p, e->driver, sizeof e->driver);
        }
    if (fd >= 0) close(fd);
    fd = (int)S3(L_open, "/sys/bus/usb/devices", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    while (fd >= 0 && n < max && (got = S3(L_getdents64, fd, db, sizeof db)) > 0)
        for (long off = 0; off < got && n < max;) {
            uint16_t rl = *(uint16_t *)(db + off + 16);
            const char *nm = db + off + 19;
            off += rl;
            if (nm[0] == '.' || strchr(nm, ':') || !strncmp(nm, "usb", 3)) continue;   /* arayuzler, kok hub */
            snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/product", nm);
            char prod[48];
            if (read_file(p, prod, sizeof prod) <= 0) continue;
            char *nl = strchr(prod, '\n'); if (nl) *nl = 0;
            struct lum_devinfo *e = &d[n++];
            memset(e, 0, sizeof *e);
            strlcpy(e->bus, "USB", sizeof e->bus);
            snprintf(p, sizeof p, "/sys/bus/usb/devices/%s:1.0/bInterfaceClass", nm);
            int ic = read_file(p, b, sizeof b) > 0 ? (int)strtol(b, 0, 16) : 0;
            strlcpy(e->kind, ic == 3 ? "Klavye/fare (HID)" : ic == 8 ? "Depolama" : ic == 0xE0 ? "Bluetooth" :
                             ic == 1 ? "Ses" : ic == 0x0E ? "Kamera" : ic == 9 ? "USB hub" : "USB aygiti", sizeof e->kind);
            strlcpy(e->name, prod, sizeof e->name);
            snprintf(p, sizeof p, "/sys/bus/usb/devices/%s:1.0/driver", nm);
            link_base(p, e->driver, sizeof e->driver);
        }
    if (fd >= 0) close(fd);
    return n;
}

/* ------------------------------------------------------------ diskler (/sys/block) */
static char blk_names[32][16];
static int blk_count_;

static bool root_on(const char *dev) {
    static char mi[4096];
    if (read_file("/proc/self/mountinfo", mi, sizeof mi) <= 0) return false;
    for (char *l = mi; l && *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        /* "... / / ... - ext4 /dev/sda2 rw" : 5. alan baglama noktasi */
        char *f = l; int k = 0;
        while (f && k < 4) { f = strchr(f, ' '); if (f) f++; k++; }
        if (f && f[0] == '/' && f[1] == ' ') {
            char *dash = strstr(l, " - ");
            if (dash) {
                char *src = strchr(dash + 3, ' ');
                if (src && !strncmp(src + 1, "/dev/", 5) && !strncmp(src + 6, dev, strlen(dev))) return true;
            }
        }
        l = nl ? nl + 1 : 0;
    }
    return false;
}

int blk_list(struct lum_blkinfo *b, int max) {
    int n = 0;
    static char db[4096];
    char p[160], t[64];
    blk_count_ = 0;
    int fd = (int)S3(L_open, "/sys/block", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    long got;
    while (fd >= 0 && n < max && (got = S3(L_getdents64, fd, db, sizeof db)) > 0)
        for (long off = 0; off < got && n < max;) {
            uint16_t rl = *(uint16_t *)(db + off + 16);
            const char *nm = db + off + 19;
            off += rl;
            if (nm[0] == '.' || !strncmp(nm, "loop", 4) || !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4) ||
                !strncmp(nm, "sr", 2) || !strncmp(nm, "fd", 2)) continue;
            /* disk ve bolumleri */
            for (int part = 0; part < 16 && n < max; part++) {
                char pn[16];
                if (part == 0) strlcpy(pn, nm, sizeof pn);
                else snprintf(pn, sizeof pn, "%s%s%d", nm, (nm[strlen(nm) - 1] >= '0' && nm[strlen(nm) - 1] <= '9') ? "p" : "", part);
                if (part == 0) snprintf(p, sizeof p, "/sys/block/%s/size", nm);
                else snprintf(p, sizeof p, "/sys/block/%s/%s/size", nm, pn);
                if (read_file(p, t, sizeof t) <= 0) { if (part) continue; else break; }
                struct lum_blkinfo *e = &b[n];
                memset(e, 0, sizeof *e);
                strlcpy(e->name, pn, sizeof e->name);
                e->sectors = (uint64_t)strtol(t, 0, 10);
                e->is_part = part != 0;
                e->kind = part ? 4 : !strncmp(nm, "nvme", 4) ? 6 : !strncmp(nm, "vd", 2) ? 7 : 2;
                snprintf(p, sizeof p, "/sys/block/%s/device/model", nm);
                if (read_file(p, e->model, sizeof e->model) > 0) {
                    char *z = e->model + strlen(e->model);
                    while (z > e->model && (z[-1] == '\n' || z[-1] == ' ')) *--z = 0;
                }
                snprintf(p, sizeof p, "/sys/block/%s/removable", nm);
                if (read_file(p, t, sizeof t) > 0 && t[0] == '1' && !part) e->kind = 5;
                e->is_root = root_on(nm);
                if (blk_count_ < 32) strlcpy(blk_names[blk_count_++], pn, 16);
                n++;
            }
        }
    if (fd >= 0) close(fd);
    return n;
}

/* ham disk okuma/yazma (kurulum): root, calisan sistemin diskine yazma yok */
int blk_io(int write, struct lum_blkio *io) {
    if (getuid() != 0) return -1;
    if (blk_count_ == 0) { struct lum_blkinfo t[32]; blk_list(t, 32); }
    if (io->dev < 0 || io->dev >= blk_count_ || io->n == 0 || io->n > 2048) return -22;
    if (write && root_on(blk_names[io->dev])) return -1;
    char p[40];
    snprintf(p, sizeof p, "/dev/%s", blk_names[io->dev]);
    int fd = (int)S3(L_open, p, (write ? O_RDWR : O_RDONLY) | L_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    long r = sys6(write ? 18 /* pwrite64 */ : 17 /* pread64 */, fd, (long)io->buf, (long)io->n * 512, (long)io->lba * 512, 0, 0);
    if (write) S1(74 /* fsync */, fd);
    close(fd);
    return r == (long)io->n * 512 ? 0 : -5;
}

/* ------------------------------------------------------------ kablosuz */
int radio_list(struct lum_radio *r, int max) {
    int n = 0;
    static char db[4096];
    int fd = (int)S3(L_open, "/sys/class/net", L_O_DIRECTORY | L_O_CLOEXEC, 0);
    long got;
    while (fd >= 0 && n < max && (got = S3(L_getdents64, fd, db, sizeof db)) > 0)
        for (long off = 0; off < got && n < max;) {
            uint16_t rl = *(uint16_t *)(db + off + 16);
            const char *nm = db + off + 19;
            off += rl;
            char p[96];
            struct lstat_ l;
            snprintf(p, sizeof p, "/sys/class/net/%s/wireless", nm);
            if (nm[0] == '.' || S2(L_stat, p, &l) != 0) continue;
            memset(&r[n], 0, sizeof r[n]);
            r[n].type = RADIO_WIFI;
            snprintf(p, sizeof p, "/sys/class/net/%s/device/driver", nm);
            char drv[32];
            link_base(p, drv, sizeof drv);
            snprintf(r[n].name, sizeof r[n].name, "Wi-Fi %s", nm);
            snprintf(r[n].info, sizeof r[n].info, "surucu: %s", drv);
            n++;
        }
    if (fd >= 0) close(fd);
    return n;
}
