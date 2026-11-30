/* Sistem cagrilari (int 0x80). Kullanici isaretcileri kullanici bolgesinde
 * mi diye kontrol edilir; eslenmemis bir adrese erisim #PF ile sureci oldurur. */
#include "task.h"
#include "net.h"
#include "ipc.h"
#include "sound.h"
#include "arch.h"
#include "drivers.h"
#include "fs.h"
#include "blk.h"
#include "io.h"
#include "lib.h"
#include "usb.h"
#include "mm.h"
#include "wm.h"

#define ARG_POOL 8192

static struct file console = { .kind = F_CONSOLE, .refs = 1 };

struct file *console_file_get(void) { return &console; }

void file_close(struct file *f) {
    if (!f || f == &console) return;
    if (--f->refs > 0) return;
    if (f->kind == F_PIPE_R || f->kind == F_PIPE_W) pipe_release(f);
    else if (f->kind == F_SOCKPAIR) {
        struct file tr = { .kind = F_PIPE_R, .pipe = f->pipe };
        struct file tw = { .kind = F_PIPE_W, .pipe = f->pipe_w };
        if (f->pipe) pipe_release(&tr);
        if (f->pipe_w) pipe_release(&tw);
    }
    else if (f->kind == F_SOCK_TCP) net_k_tcp_close((int)f->ino);
    else if (f->kind == F_SOCK_UDP) net_k_udp_close((int)f->ino);
    else if (f->kind >= F_EPOLL && f->kind <= F_SHMFILE) lx_file_release(f);
    if (f->membuf) kfree(f->membuf);
    kfree(f);
}

static int fd_alloc(struct file *f) {
    for (int i = 0; i < MAX_FDS; i++)
        if (!current->fds[i]) { current->fds[i] = f; return i; }
    return -E_NFILE;
}

static struct file *fd_get(int64_t fd) {
    if (fd < 0 || fd >= MAX_FDS) return 0;
    return current->fds[fd];
}

static bool uok(uint64_t p, uint64_t len) {
    return p >= USER_BASE && p <= USER_END && len <= USER_END - p;
}

static int64_t ustr(uint64_t p, char *out, size_t max) {
    for (size_t i = 0; i < max; i++) {
        if (!uok(p + i, 1)) return -E_FAULT;
        out[i] = *(const char *)(p + i);
        if (!out[i]) return (int64_t)i;
    }
    return -E_NAMETOOLONG;
}

static int64_t upath(uint64_t p, char *abs) {
    char tmp[PATH_MAX];
    int64_t r = ustr(p, tmp, sizeof tmp);
    if (r < 0) return r;
    if (!tmp[0]) return -E_NOENT;
    return path_normalize(current->cwd, tmp, abs, PATH_MAX) < 0 ? -E_NAMETOOLONG : 0;
}

/* ------------------------------------------------------------ izinler
 * Unix'teki gibi: sahip icin rwx (mode >> 6), digerleri icin rwx (mode & 7).
 * root (uid 0) her seye erisir. want: 4 okuma, 2 yazma. */
static int access_ino(uint32_t ino, int want) {
    if (current->uid == 0) return 0;
    int uid, mode;
    if (fs_getattr(ino, &uid, &mode) < 0) return -E_IO;
    int bits = uid == current->uid ? mode >> 6 : mode;
    return (bits & want) == want ? 0 : -E_PERM;
}

static int access_path(const char *p, int want) {
    uint32_t ino;
    int r = fs_resolve(p, &ino);
    return r < 0 ? r : access_ino(ino, want);
}

static int access_parent(const char *p) {
    char dir[PATH_MAX];
    strlcpy(dir, p, sizeof dir);
    char *s = strrchr(dir, '/');
    if (!s) return -E_INVAL;
    if (s == dir) s[1] = '\0'; else *s = '\0';
    return access_path(dir, 2);
}

static void own_new(const char *p, int mode) {
    uint32_t ino;
    if (fs_resolve(p, &ino) == 0) fs_setattr(ino, current->uid, mode);
}

/* ------------------------------------------------------------------------ */

static int64_t sys_write(int64_t fd, uint64_t buf, uint64_t len) {
    struct file *f = fd_get(fd);
    if (!f) return -E_BADF;
    if (!uok(buf, len)) return -E_FAULT;
    const char *s = (const char *)buf;
    if (f->kind == F_CONSOLE) {
        console_write(s, len);
        return (int64_t)len;
    }
    if (f->kind == F_PIPE_W) return pipe_write(f, s, len);
    if (f->kind == F_PIPE_R) return -E_BADF;
    if ((f->flags & O_ACCMODE) == O_RDONLY) return -E_BADF;
    if (f->flags & O_APPEND) {
        struct lum_stat st;
        fs_stat_ino(f->ino, &st);
        f->off = st.size;
    }
    int64_t n = fs_write(f->ino, f->off, s, len);
    if (n > 0) f->off += n;
    return n;
}

static int64_t sys_read(int64_t fd, uint64_t buf, uint64_t len) {
    struct file *f = fd_get(fd);
    if (!f) return -E_BADF;
    if (!uok(buf, len)) return -E_FAULT;
    char *b = (char *)buf;
    if (f->kind == F_CONSOLE) {
        if (!len) return 0;
        for (;;) {
            uint64_t n = 0;
            char c;
            while (n < len && input_try_getchar(&c)) b[n++] = c;
            if (n) return (int64_t)n;
            if (current->killed) return -E_INTR;
            task_block(input_chan());
        }
    }
    if (f->kind == F_PIPE_R) return pipe_read(f, b, len);
    if (f->kind == F_PIPE_W) return -E_BADF;
    if ((f->flags & O_ACCMODE) == O_WRONLY) return -E_BADF;
    int64_t n = fs_read(f->ino, f->off, b, len);
    if (n > 0) f->off += n;
    return n;
}

static int64_t sys_open(uint64_t upath_p, int64_t flags) {
    char path[PATH_MAX];
    int64_t r = upath(upath_p, path);
    if (r < 0) return r;
    uint32_t ino;
    r = fs_resolve(path, &ino);
    bool wr = (flags & O_ACCMODE) != O_RDONLY || (flags & (O_TRUNC | O_APPEND));
    if (r == 0) {
        int a = access_ino(ino, (wr ? 2 : 0) | ((flags & O_ACCMODE) != O_WRONLY ? 4 : 0));
        if (a < 0) return a;
    } else if (r == -E_NOENT && (flags & O_CREAT)) {
        if ((r = access_parent(path)) < 0) return r;
        r = fs_create(path, FT_FILE, &ino);
        if (r == 0) fs_setattr(ino, current->uid, 0644);
    }
    if (r < 0) return r;
    struct lum_stat st;
    fs_stat_ino(ino, &st);
    if (st.type == FT_DIR) return -E_ISDIR;
    if ((flags & O_TRUNC) && (flags & O_ACCMODE) != O_RDONLY) fs_truncate(ino);

    struct file *f = kcalloc(1, sizeof *f);
    if (!f) return -E_NOMEM;
    f->kind = F_FILE;
    f->flags = (int)flags;
    f->refs = 1;
    f->ino = ino;
    int fd = fd_alloc(f);
    if (fd < 0) kfree(f);
    return fd;
}

static int64_t sys_close(int64_t fd) {
    struct file *f = fd_get(fd);
    if (!f) return -E_BADF;
    current->fds[fd] = 0;
    file_close(f);
    return 0;
}

static int64_t sys_dup2(int64_t oldfd, int64_t newfd) {
    struct file *f = fd_get(oldfd);
    if (!f || newfd < 0 || newfd >= MAX_FDS) return -E_BADF;
    if (oldfd == newfd) return newfd;
    if (current->fds[newfd]) {
        file_close(current->fds[newfd]);
        current->fds[newfd] = 0;
    }
    f->refs++;
    current->fds[newfd] = f;
    return newfd;
}

static int64_t sys_seek(int64_t fd, int64_t off, int64_t whence) {
    struct file *f = fd_get(fd);
    if (!f || f->kind != F_FILE) return -E_BADF;
    struct lum_stat st;
    fs_stat_ino(f->ino, &st);
    int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (int64_t)f->off : (int64_t)st.size;
    if (base + off < 0) return -E_INVAL;
    f->off = (uint64_t)(base + off);
    return (int64_t)f->off;
}

static int64_t sys_spawn(uint64_t upath_p, uint64_t uargv, int64_t flags, uint64_t ufds) {
    char path[PATH_MAX];
    int64_t r = upath(upath_p, path);
    if (r < 0) return r;
    if ((r = access_path(path, 4)) < 0) return r;
    if ((flags & SPAWN_AS_UID) && current->uid != 0) return -E_PERM;
    char *pool = kmalloc(ARG_POOL);
    if (!pool) return -E_NOMEM;
    char *argv[MAX_ARGS];
    int argc = 0;
    size_t used = 0;
    if (uargv) {
        for (;;) {
            if (!uok(uargv + argc * 8, 8)) { r = -E_FAULT; goto out; }
            uint64_t s = ((uint64_t *)uargv)[argc];
            if (!s) break;
            if (argc >= MAX_ARGS) { r = -E_INVAL; goto out; }
            int64_t len = ustr(s, pool + used, ARG_POOL - used);
            if (len < 0) { r = len; goto out; }
            argv[argc++] = pool + used;
            used += (size_t)len + 1;
        }
    }
    if (argc == 0) argv[argc++] = path;
    struct file *stdio[3], **sp = 0;
    if (ufds) {                                 /* cocugun stdin/stdout/stderr'i */
        if (!uok(ufds, 3 * sizeof(int))) { r = -E_FAULT; goto out; }
        for (int i = 0; i < 3; i++) {
            stdio[i] = fd_get(((int *)ufds)[i]);
            if (!stdio[i]) { r = -E_BADF; goto out; }
        }
        sp = stdio;
    }
    r = task_spawn(path, argc, argv, (int)flags, sp);
out:
    kfree(pool);
    return r;
}

static int64_t sys_sbrk(int64_t incr) {
    uint64_t old = current->brk;
    if (incr == 0) return (int64_t)old;
    uint64_t nb = old + (uint64_t)incr;
    if (incr < 0) {
        if (nb < current->brk_start) return -E_INVAL;
        current->brk = nb;
        return (int64_t)old;
    }
    if (nb > USER_HEAP_MAX) return -E_NOMEM;
    for (uint64_t pg = ALIGN_UP(old, PAGE_SIZE); pg < ALIGN_UP(nb, PAGE_SIZE); pg += PAGE_SIZE)
        if (vmm_alloc_page(current->cr3, pg) < 0) return -E_NOMEM;
    current->brk = nb;
    return (int64_t)old;
}

static int64_t sys_readdir(uint64_t up, uint64_t index, uint64_t uent) {
    char path[PATH_MAX];
    int64_t r = upath(up, path);
    if (r < 0) return r;
    if (!uok(uent, sizeof(struct lum_dirent))) return -E_FAULT;
    uint32_t ino;
    if ((r = fs_resolve(path, &ino)) < 0) return r;
    if ((r = access_ino(ino, 4)) < 0) return r;
    return fs_readdir(ino, (uint32_t)index, (struct lum_dirent *)uent);
}

static int64_t sys_stat(uint64_t up, uint64_t ust) {
    char path[PATH_MAX];
    int64_t r = upath(up, path);
    if (r < 0) return r;
    if (!uok(ust, sizeof(struct lum_stat))) return -E_FAULT;
    uint32_t ino;
    if ((r = fs_resolve(path, &ino)) < 0) return r;
    return fs_stat_ino(ino, (struct lum_stat *)ust);
}

static int64_t sys_two_paths(uint64_t a, uint64_t b, int (*fn)(const char *, const char *)) {
    char p1[PATH_MAX], p2[PATH_MAX];
    int64_t r = upath(a, p1);
    if (r < 0) return r;
    if ((r = upath(b, p2)) < 0) return r;
    if (fn == fs_clone && (r = access_path(p1, 4)) < 0) return r;
    if (fn == fs_rename && (r = access_parent(p1)) < 0) return r;
    if ((r = access_parent(p2)) < 0) return r;
    r = fn(p1, p2);
    if (r == 0 && fn == fs_clone) {             /* kopyanin sahibi kopyalayan */
        uint32_t ino;
        if (fs_resolve(p2, &ino) == 0) fs_setattr(ino, current->uid, -1);
    }
    return r;
}

static int64_t sys_chmod(uint64_t up, int64_t mode, bool own) {
    char path[PATH_MAX];
    int64_t r = upath(up, path);
    if (r < 0) return r;
    uint32_t ino;
    if ((r = fs_resolve(path, &ino)) < 0) return r;
    int uid, m;
    fs_getattr(ino, &uid, &m);
    if (own) return current->uid == 0 ? fs_setattr(ino, (int)mode, -1) : -E_PERM;
    if (current->uid != 0 && current->uid != uid) return -E_PERM;
    return fs_setattr(ino, -1, (int)mode);
}

static int64_t sys_chdir(uint64_t up) {
    char path[PATH_MAX];
    int64_t r = upath(up, path);
    if (r < 0) return r;
    uint32_t ino;
    if ((r = fs_resolve(path, &ino)) < 0) return r;
    struct lum_stat st;
    fs_stat_ino(ino, &st);
    if (st.type != FT_DIR) return -E_NOTDIR;
    if ((r = access_ino(ino, 4)) < 0) return r;
    strlcpy(current->cwd, path, PATH_MAX);
    return 0;
}

static int64_t sys_getcwd(uint64_t ubuf, uint64_t len) {
    size_t n = strlen(current->cwd) + 1;
    if (!uok(ubuf, len)) return -E_FAULT;
    if (len < n) return -E_INVAL;
    memcpy((void *)ubuf, current->cwd, n);
    return (int64_t)n;
}

static int64_t sys_sysinfo(uint64_t up) {
    if (!uok(up, sizeof(struct lum_sysinfo))) return -E_FAULT;
    struct lum_sysinfo *si = (void *)up;
    memset(si, 0, sizeof *si);
    si->mem_total = pmm_total_pages() * PAGE_SIZE;
    si->mem_free = (pmm_total_pages() - pmm_used_pages()) * PAGE_SIZE;
    size_t ht, hu;
    heap_stats(&ht, &hu, 0);
    si->heap_total = ht;
    si->heap_used = hu;
    si->uptime_ms = pit_ticks() * 1000 / pit_hz();
    si->boot_time = time_boot();
    si->tasks = (uint32_t)task_count();
    const struct cpu_info *ci = cpu_get_info();
    si->cpu_mhz = (uint32_t)ci->tsc_mhz;
    strlcpy(si->cpu_brand, ci->brand, sizeof si->cpu_brand);
    strlcpy(si->cpu_vendor, ci->vendor, sizeof si->cpu_vendor);
    si->idle_ticks = task_idle_ticks();
    uint64_t tot = pit_ticks();
    for (int i = 1; i < MAX_CPUS; i++)
        if (cpus[i].online) tot += cpus[i].total_ticks;
    si->total_ticks = tot;
    si->tz_offset = time_tz();
    si->cpu_cores = acpi_cpu_count();
    si->cpu_online = smp_online_cpus();
    if (si->cpu_online > si->cpu_cores) si->cpu_cores = si->cpu_online;
    si->lapic_ok = acpi_lapic_ok() ? 1u : 0u;
    si->rdrand_ok = cpu_has_rdrand() ? 1u : 0u;
    acpi_battery_info(&si->bat_present, &si->bat_percent, &si->bat_charging);
    for (int i = 0; i < 16 && i < MAX_CPUS; i++) {
        si->core_idle_ticks[i] = task_core_idle_ticks(i);
        si->core_total_ticks[i] = (i == 0) ? pit_ticks() : cpus[i].total_ticks;
    }
    return 0;
}

static int64_t sys_ps(uint64_t up, int64_t max) {
    if (max <= 0) return -E_INVAL;
    if (!uok(up, (uint64_t)max * sizeof(struct lum_procinfo))) return -E_FAULT;
    return task_list((struct lum_procinfo *)up, (int)max);
}

static int64_t sys_clear(void) {
    vga_clear();
    const char *esc = "\033[2J\033[H";
    while (*esc) serial_putc(*esc++);
    return 0;
}

static int64_t sys_pipe(uint64_t ufds, int64_t flags) {
    if (!uok(ufds, 2 * sizeof(int))) return -E_FAULT;
    struct file *r, *w;
    int64_t e = pipe_create(&r, &w, flags & O_NONBLOCK);
    if (e < 0) return e;
    int fr = fd_alloc(r);
    if (fr < 0) { file_close(r); file_close(w); return fr; }
    int fw = fd_alloc(w);
    if (fw < 0) { current->fds[fr] = 0; file_close(r); file_close(w); return fw; }
    ((int *)ufds)[0] = fr;
    ((int *)ufds)[1] = fw;
    return 0;
}


/* ham disk erisimi: kurulum (canli mod) ve root */
static int64_t sys_blk(uint64_t op, uint64_t a, uint64_t b) {
    extern struct blkdev *fs_device(void);
    if (current->uid != 0 && !fs_is_live()) return -E_PERM;
    struct blkdev *root = fs_device();
    struct blkdev *rootdisk = root && root->parent ? root->parent : root;
    if (op == BLK_OP_LIST) {
        int max = (int)b, n = 0;
        if (max <= 0 || max > 64 || !uok(a, (uint64_t)max * sizeof(struct lum_blkinfo))) return -E_FAULT;
        struct lum_blkinfo *out = (struct lum_blkinfo *)a;
        for (int i = 0; i < blk_count() && n < max; i++) {     /* dizin = blk_get sirasi */
            struct blkdev *d = blk_get(i);
            struct lum_blkinfo *o = &out[n++];
            memset(o, 0, sizeof *o);
            if (!d || d->gone) continue;                     /* kind 0: cikarilmis */
            strlcpy(o->name, d->name, sizeof o->name);
            strlcpy(o->model, d->model, sizeof o->model);
            o->kind = (uint8_t)d->kind;
            o->is_part = d->kind == BLK_PART;
            o->is_root = d == root || d == rootdisk || (d->parent && d->parent == rootdisk);
            o->sectors = d->sectors;
        }
        return n;
    }
    if (op != BLK_OP_READ && op != BLK_OP_WRITE) return -E_INVAL;
    if (!uok(a, sizeof(struct lum_blkio))) return -E_FAULT;
    struct lum_blkio io = *(struct lum_blkio *)a;
    struct blkdev *d = io.dev >= 0 && io.dev < blk_count() ? blk_get(io.dev) : 0;
    if (!d || d->gone) return -E_NOENT;
    if (io.n == 0 || io.n > 2048 || !uok((uint64_t)io.buf, (uint64_t)io.n * 512)) return -E_FAULT;
    if (io.lba + io.n > d->sectors) return -E_INVAL;
    /* surucular (AHCI/NVMe DMA) fiziksel = sanal kernel tamponu bekler: ara tampon */
    void *kb = kmalloc((size_t)io.n * 512);
    if (!kb) return -E_NOMEM;
    int rc;
    if (op == BLK_OP_WRITE) {
        /* calisan sistemin diskine (ve bolumlerine) yazma yok */
        if (d == root || d == rootdisk || (d->parent && d->parent == rootdisk)) { kfree(kb); return -E_PERM; }
        memcpy(kb, io.buf, (size_t)io.n * 512);
        rc = blk_write(d, io.lba, io.n, kb) < 0 ? -E_IO : 0;
    } else {
        rc = blk_read(d, io.lba, io.n, kb) < 0 ? -E_IO : 0;
        if (rc == 0) memcpy(io.buf, kb, (size_t)io.n * 512);
    }
    kfree(kb);
    return rc;
}

static int64_t sys_reboot(void) {
    if (current->uid != 0) return -E_PERM;          /* kullanicilar masaustu (pencere sunucusu) uzerinden */
    fs_sync();
    kprintf("Yeniden baslatiliyor...\n");
    acpi_reboot();
    return 0;
}

int devlist(struct lum_devinfo *out, int max);

/* sistem ayarlari: pencere sunucusu (root) kullanicinin tercihlerini uygular */
static int64_t sys_sysctl(uint64_t op, int64_t v) {
    if (current->uid != 0) return -E_PERM;
    switch (op) {
    case SYSCTL_TZ:         time_set_tz((int32_t)v); return 0;
    case SYSCTL_KBD_LAYOUT: keyboard_set_layout((int)v); return 0;
    case SYSCTL_KBD_REPEAT: keyboard_set_repeat((int)(v >> 16), (int)(v & 0xFFFF)); return 0;
    case SYSCTL_VOLUME:     sound_set_volume((int)v); return 0;
    case SYSCTL_MUTE:       sound_set_mute(v != 0); return 0;
    case SYSCTL_POWER:      if (v) acpi_reboot(); acpi_poweroff();
    }
    return -E_INVAL;
}

void syscall_dispatch(struct regs *r) {
    uint64_t a1 = r->rdi, a2 = r->rsi, a3 = r->rdx;
    int64_t ret;
    char p1[PATH_MAX];

    switch (r->rax) {
    case SYS_EXIT:    task_exit((int)a1);
    case SYS_WRITE:   ret = sys_write((int64_t)a1, a2, a3); break;
    case SYS_READ:    ret = sys_read((int64_t)a1, a2, a3); break;
    case SYS_OPEN:    ret = sys_open(a1, (int64_t)a2); break;
    case SYS_CLOSE:   ret = sys_close((int64_t)a1); break;
    case SYS_SPAWN:   ret = sys_spawn(a1, a2, (int64_t)a3, r->r10); break;
    case SYS_WAIT:    ret = task_wait((int)a1); break;
    case SYS_GETPID:  ret = current->pid; break;
    case SYS_SLEEP:   task_sleep_ms(a1); ret = 0; break;
    case SYS_SBRK:    ret = sys_sbrk((int64_t)a1); break;
    case SYS_READDIR: ret = sys_readdir(a1, a2, a3); break;
    case SYS_MKDIR:
        ret = upath(a1, p1);
        if (ret == 0) ret = access_parent(p1);
        if (ret == 0) ret = fs_create(p1, FT_DIR, 0);
        if (ret == 0) own_new(p1, 0755);
        break;
    case SYS_UNLINK:
        ret = upath(a1, p1);
        if (ret == 0) ret = access_parent(p1);
        if (ret == 0) ret = fs_unlink(p1);
        break;
    case SYS_CLONE:   ret = sys_two_paths(a1, a2, fs_clone); break;
    case SYS_RENAME:  ret = sys_two_paths(a1, a2, fs_rename); break;
    case SYS_STAT:    ret = sys_stat(a1, a2); break;
    case SYS_CHDIR:   ret = sys_chdir(a1); break;
    case SYS_GETCWD:  ret = sys_getcwd(a1, a2); break;
    case SYS_SYSINFO: ret = sys_sysinfo(a1); break;
    case SYS_PS:      ret = sys_ps(a1, (int64_t)a2); break;
    case SYS_SEEK:    ret = sys_seek((int64_t)a1, (int64_t)a2, (int64_t)a3); break;
    case SYS_CLEAR:   ret = sys_clear(); break;
    case SYS_REBOOT:  ret = sys_reboot(); break;
    case SYS_KILL: {
        int owner = task_owner_uid((int)a1);
        if (owner < 0) ret = -E_SRCH;
        else if (current->uid != 0 && current->uid != owner) ret = -E_PERM;
        else ret = task_kill((int)a1);
        break;
    }
    case SYS_TIME:    ret = (int64_t)time_now(); break;
    case SYS_FSINFO:
        if (!uok(a1, sizeof(struct lum_fsinfo))) { ret = -E_FAULT; break; }
        fs_info((struct lum_fsinfo *)a1);
        ret = 0;
        break;
    case SYS_PIPE:    ret = sys_pipe(a1, (int64_t)a2); break;
    case SYS_FONT:
        if (!uok(a1, 4096)) { ret = -E_FAULT; break; }
        if (!wm_available()) { ret = -E_NOSYS; break; }
        memcpy((void *)a1, wm_font(), 4096);
        ret = 0;
        break;
    case SYS_SOUND:   ret = sound_syscall(a1, a2); break;
    case SYS_NET:     ret = net_syscall(a1, a2, a3, r->r10); break;
    case SYS_DEVLIST:
        if ((int64_t)a2 <= 0 || (int64_t)a2 > 256 || !uok(a1, a2 * sizeof(struct lum_devinfo))) { ret = -E_FAULT; break; }
        ret = devlist((struct lum_devinfo *)a1, (int)a2);
        break;
    case SYS_SHM:     ret = shm_syscall(a1, a2, a3); break;
    case SYS_PORT:    ret = port_syscall(a1, a2, a3, r->r10); break;
    case SYS_FB:      ret = fb_syscall(a1, a2, a3); break;
    case SYS_INPUT:   ret = input_syscall(a1, a2); break;
    case SYS_SYSCTL:  ret = sys_sysctl(a1, (int64_t)a2); break;
    case SYS_GETUID:  ret = current->uid; break;
    case SYS_SETUID:  ret = current->uid == 0 ? (current->uid = (int)a1, 0) : -E_PERM; break;
    case SYS_CHMOD:   ret = sys_chmod(a1, (int64_t)a2, false); break;
    case SYS_CHOWN:   ret = sys_chmod(a1, (int64_t)a2, true); break;
    case SYS_UPTIME:  ret = (int64_t)(pit_ticks() * 1000 / pit_hz()); break;
    case SYS_DUP2:    ret = sys_dup2((int64_t)a1, (int64_t)a2); break;
    case SYS_SYNC:    fs_sync(); ret = 0; break;
    case SYS_BLK:     ret = sys_blk(a1, a2, a3); break;
    case SYS_USOCK: {
        if (a1 == USOCK_LISTEN) {
            char nm[112];
            if (!uok(a2, 1)) { ret = -E_FAULT; break; }
            strlcpy(nm, (const char *)a2, sizeof nm);
            struct file *f = usock_listen(nm);
            if (!f) { ret = -E_EXIST; break; }
            ret = fd_alloc(f);
            if (ret < 0) file_close(f);
        } else if (a1 == USOCK_ACCEPT) {
            struct file *s2 = usock_accept(fd_get((int64_t)a2));
            if (!s2) { ret = -E_AGAIN; break; }
            ret = fd_alloc(s2);
            if (ret < 0) file_close(s2);
        } else if (a1 == USOCK_READ || a1 == USOCK_WRITE) {
            struct file *f = fd_get((int64_t)a2);
            uint64_t len = r->r10;
            if (!f || f->kind != F_SOCKPAIR) { ret = -E_BADF; break; }
            if (!uok(a3, len)) { ret = -E_FAULT; break; }
            if (a1 == USOCK_READ) {
                struct file tr = { .kind = F_PIPE_R, .flags = O_NONBLOCK, .pipe = f->pipe };
                ret = pipe_read(&tr, (char *)a3, len);
            } else {
                struct file tw = { .kind = F_PIPE_W, .flags = O_NONBLOCK, .pipe = f->pipe_w };
                ret = pipe_write(&tw, (const char *)a3, len);
            }
        } else if (a1 == USOCK_WAIT) {
            task_block_timeout(&usock_activity, a2 ? a2 : 1);
            ret = 0;
        } else ret = -E_INVAL;
        break;
    }
    case SYS_RADIO: {
        if (a1 == 1) { ret = bt_scan(); break; }
        int max = (int)a3;
        if (max < 0 || max > 64 || !uok(a2, (uint64_t)max * sizeof(struct lum_radio))) { ret = -E_FAULT; break; }
        struct lum_radio *o = (struct lum_radio *)a2;
        int n = wifi_list(o, max);
        n += bt_list(o + n, max - n);
        ret = n;
        break;
    }
    case SYS_GETRANDOM: {
        if (!uok(a1, a2)) { ret = -E_FAULT; break; }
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
    default:          ret = -E_NOSYS; break;
    }
    r->rax = (uint64_t)ret;
}
