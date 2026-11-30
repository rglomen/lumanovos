/* LumanovOS gorev yonetimi ve cok cekirdekli (SMP) zamanlayici
 *
 *  - Round-robin, kesintili (preemptive): tum aktif mantiksal cekirdeklerde
 *    kullanici surecleri paralel calisir ve her 5 tick'te (20 ms) sira degistirir.
 *  - `sched_lock` gorev tablosunu ve baglam degisimini (`on_cpu` el sikismasiyla)
 *    korur; `kernel_lock` alt sistemleri korurken surec uyudugunda serbest kalir. */
#include "task.h"
#include "net.h"
#include "ipc.h"
#include "drivers.h"
#include "fs.h"
#include "io.h"
#include "lib.h"
#include "mm.h"
#include "wm.h"

#define TIME_SLICE 5

extern void context_switch(uint64_t *old_rsp, uint64_t new_rsp);
extern void task_enter_user(void);
extern void task_enter_fork(void);
extern void lx_shm_space_gone(uint64_t cr3);
extern void lx_shm_space_fork(uint64_t pcr3, uint64_t ccr3);
extern void task_enter_kernel(void);

static spinlock_t sched_lock;
static struct task *tasks[MAX_TASKS];
static struct task idle_tasks[MAX_CPUS];
static int next_pid = 1;
static int fg_pid;
static volatile bool running;

static inline void write_cr3(uint64_t v) { __asm__ volatile("mov %0, %%cr3" :: "r"(v) : "memory"); }
static inline void write_fs_base(uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000100u));
}

uint64_t task_idle_ticks(void) {
    uint64_t sum = 0;
    for (int i = 0; i < MAX_CPUS; i++)
        if (cpus[i].online) sum += __atomic_load_n(&idle_tasks[i].ticks, __ATOMIC_RELAXED);
    return sum;
}

uint64_t task_core_idle_ticks(int cpu_id) {
    if (cpu_id < 0 || cpu_id >= MAX_CPUS) return 0;
    return __atomic_load_n(&idle_tasks[cpu_id].ticks, __ATOMIC_RELAXED);
}

bool sched_running(void) { return running; }

void sched_init(void) {
    memset(&idle_tasks[0], 0, sizeof idle_tasks[0]);
    strlcpy(idle_tasks[0].name, "idle", sizeof idle_tasks[0].name);
    strlcpy(idle_tasks[0].cwd, "/", PATH_MAX);
    idle_tasks[0].is_idle = true;
    idle_tasks[0].on_cpu = 1;
    idle_tasks[0].state = T_RUNNING;
    idle_tasks[0].cr3 = vmm_kernel_cr3();
    tasks[0] = &idle_tasks[0];
    cpus[0].idle = &idle_tasks[0];
    cpus[0].cur  = &idle_tasks[0];
    cpus[0].slice_left = TIME_SLICE;
    cpus[0].online = true;
    running = true;
}

uint64_t sched_init_ap(int cpu_id) {
    if (cpu_id <= 0 || cpu_id >= MAX_CPUS) return 0;
    void *stack = pmm_alloc_pages(KSTACK_PAGES);
    if (!stack) return 0;
    struct task *it = &idle_tasks[cpu_id];
    memset(it, 0, sizeof *it);
    ksnprintf(it->name, sizeof it->name, "idle/%d", cpu_id);
    strlcpy(it->cwd, "/", PATH_MAX);
    it->is_idle = true;
    it->on_cpu = 1;
    it->last_cpu = cpu_id;
    it->state = T_RUNNING;
    it->cr3 = vmm_kernel_cr3();
    it->kstack = (uint64_t)stack;
    it->kstack_top = it->kstack + KSTACK_PAGES * PAGE_SIZE;
    cpus[cpu_id].idle = it;
    cpus[cpu_id].cur  = it;
    cpus[cpu_id].slice_left = TIME_SLICE;
    return it->kstack_top;
}

void sched_post_switch(bool to_kernel_thread) {
    struct cpu_local *cpu = this_cpu();
    if (cpu->prev_task) {
        __atomic_store_n(&cpu->prev_task->on_cpu, 0u, __ATOMIC_RELEASE);
        cpu->prev_task = 0;
    }
    spin_unlock(&sched_lock);
    if (to_kernel_thread) kernel_lock();
}

static inline uint8_t *fpu_area(struct task *t) {
    return (uint8_t *)(((uintptr_t)t->fpu_buf + 15) & ~(uintptr_t)15);
}

static struct task *find_task_locked(int pid) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i] && tasks[i]->pid == pid) return tasks[i];
    return 0;
}

int task_owner_uid(int pid) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct task *t = find_task_locked(pid);
    int uid = t ? t->uid : -1;
    spin_unlock_irqrestore(&sched_lock, f);
    return uid;
}

static struct task *alloc_task(const char *name) {
    struct task *t = kcalloc(1, sizeof *t);
    if (!t) return 0;
    void *stack = pmm_alloc_pages(KSTACK_PAGES);
    if (!stack) { kfree(t); return 0; }

    uint64_t f = spin_lock_irqsave(&sched_lock);
    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) if (!tasks[i]) { slot = i; break; }
    if (slot < 0) {
        spin_unlock_irqrestore(&sched_lock, f);
        pmm_free_pages(stack, KSTACK_PAGES);
        kfree(t);
        return 0;
    }
    t->kstack = (uint64_t)stack;
    t->kstack_top = t->kstack + KSTACK_PAGES * PAGE_SIZE;
    t->slot = slot;
    t->pid = next_pid++;
    t->ppid = current ? current->pid : 0;
    t->cr3 = vmm_kernel_cr3();
    t->state = T_UNUSED;
    t->tgl = t;
    strlcpy(t->name, name, sizeof t->name);
    strlcpy(t->cwd, current ? current->cwd : "/", PATH_MAX);
    tasks[slot] = t;
    spin_unlock_irqrestore(&sched_lock, f);
    return t;
}

static void free_task_locked(struct task *t) {
    tasks[t->slot] = 0;
    pmm_free_pages((void *)t->kstack, KSTACK_PAGES);
    kfree(t);
}

/* context_switch'in geri alacagi cerceve: rflags, r15..rbx, donus adresi */
static uint64_t build_switch_frame(uint64_t *sp, uint64_t ret, uint64_t r12, uint64_t r13) {
    *--sp = ret;
    *--sp = 0;          /* rbx */
    *--sp = 0;          /* rbp */
    *--sp = r12;
    *--sp = r13;
    *--sp = 0;          /* r14 */
    *--sp = 0;          /* r15 */
    *--sp = 0x2;        /* rflags (IF=0) */
    return (uint64_t)sp;
}

struct task *task_create_kernel(const char *name, int (*fn)(void *), void *arg) {
    struct task *t = alloc_task(name);
    if (t) {
        uint64_t f = spin_lock_irqsave(&sched_lock);
        t->rsp = build_switch_frame((uint64_t *)t->kstack_top, (uint64_t)task_enter_kernel,
                                    (uint64_t)fn, (uint64_t)arg);
        t->state = T_READY;
        spin_unlock_irqrestore(&sched_lock, f);
        smp_send_resched_all();
    }
    return t;
}

int task_spawn(const char *path, int argc, char *const argv[], int flags, struct file **stdio) {
    if (!fs_mounted()) return -E_NOENT;
    if (argc < 0 || argc > MAX_ARGS) return -E_INVAL;

    uint32_t ino;
    int r = fs_resolve(path, &ino);
    if (r < 0) return r;
    struct lum_stat st;
    if ((r = fs_stat_ino(ino, &st)) < 0) return r;
    if (st.type != FT_FILE) return -E_NOEXEC;
    if (st.size == 0 || st.size > 64 * 1024 * 1024) return -E_NOEXEC;

    uint64_t cr3 = vmm_create_space();
    if (!cr3) return -E_NOMEM;
    struct elf_load_info eli;
    r = elf_load_ino_ex(cr3, ino, st.size, &eli);
    if (r < 0) goto fail;

    /* kullanici yigini (Linux surecleri icin 64 fiziksel + 448 tembel sayfa = 2 MB yigin) */
    int init_spages = eli.is_linux ? 64 : USER_STACK_PAGES;
    for (int i = 0; i < init_spages; i++)
        if (vmm_alloc_page(cr3, USER_STACK_TOP - (uint64_t)(i + 1) * PAGE_SIZE) < 0) { r = -E_NOMEM; goto fail; }
    if (eli.is_linux) {
        for (int i = 64; i < 512; i++)
            vmm_map_lazy(cr3, USER_STACK_TOP - (uint64_t)(i + 1) * PAGE_SIZE, PTE_U | PTE_W | PTE_NX);
    }

    uint64_t sp = USER_STACK_TOP;
    uint64_t argv_addr = 0;

    if (!eli.is_linux) {
        /* LumanovOS yerel yigin duzeni: RDI=argc, RSI=argv */
        uint64_t uargv[MAX_ARGS + 1];
        for (int i = argc - 1; i >= 0; i--) {
            size_t len = strlen(argv[i]) + 1;
            if (len > 4096) { r = -E_INVAL; goto fail; }
            sp -= len;
            if (vmm_copy_to(cr3, sp, argv[i], len) < 0) { r = -E_NOMEM; goto fail; }
            uargv[i] = sp;
        }
        uargv[argc] = 0;
        sp = ALIGN_DOWN(sp, 16) - (uint64_t)(argc + 1) * 8;
        sp = ALIGN_DOWN(sp, 16);
        if (vmm_copy_to(cr3, sp, uargv, (uint64_t)(argc + 1) * 8) < 0) { r = -E_NOMEM; goto fail; }
        argv_addr = sp;
    } else {
        /* System V AMD64 Linux ABI yigin duzeni: [RSP] = argc, argv[], 0, envp[], 0, auxv[] */
        int uid_val = current ? current->uid : 0;
        if ((flags & SPAWN_AS_UID) && current && current->uid == 0)
            uid_val = (int)((uint32_t)flags >> 16);

        const char *k_envs[] = {
            "PATH=/usr/bin:/bin",
            uid_val == 0 ? "HOME=/root" : "HOME=/home/lumanov",
            "LD_LIBRARY_PATH=/lib:/usr/lib:/usr/lib/firefox-esr",
            "DISPLAY=:0",
            "SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt",
            "FONTCONFIG_FILE=/etc/fonts/fonts.conf",
            "FONTCONFIG_PATH=/etc/fonts",
            "GDK_BACKEND=x11",
            "NO_AT_BRIDGE=1",
            "MOZ_FORCE_DISABLE_E10S=1",
            "MOZ_DISABLE_CONTENT_SANDBOX=1",
            "MOZ_DISABLE_GMP_SANDBOX=1",
            "MOZ_DISABLE_RDD_SANDBOX=1",
            "MOZ_DISABLE_SOCKET_PROCESS_SANDBOX=1",
            "MOZ_X11_EGL=0",
            "XDG_RUNTIME_DIR=/tmp",
            "XDG_CACHE_HOME=/tmp",
            "OMP_NUM_THREADS=1",
            "LANG=tr_TR.UTF-8",
            "TERM=xterm-256color",
        };
        const int envc = (int)ARRAY_SIZE(k_envs);
        uint64_t uargv[MAX_ARGS + 1];
        uint64_t uenvp[32];

        uint64_t rnd_vals[2] = { cpu_random64(), cpu_random64() };
        sp -= 16;
        if (vmm_copy_to(cr3, sp, rnd_vals, 16) < 0) { r = -E_NOMEM; goto fail; }
        uint64_t at_random_ptr = sp;

        for (int i = envc - 1; i >= 0; i--) {
            size_t len = strlen(k_envs[i]) + 1;
            sp -= len;
            if (vmm_copy_to(cr3, sp, k_envs[i], len) < 0) { r = -E_NOMEM; goto fail; }
            uenvp[i] = sp;
        }
        uenvp[envc] = 0;

        for (int i = argc - 1; i >= 0; i--) {
            size_t len = strlen(argv[i]) + 1;
            if (len > 4096) { r = -E_INVAL; goto fail; }
            sp -= len;
            if (vmm_copy_to(cr3, sp, argv[i], len) < 0) { r = -E_NOMEM; goto fail; }
            uargv[i] = sp;
        }
        uargv[argc] = 0;

        uint64_t auxv[] = {
            3,  eli.phdr_vaddr,         /* AT_PHDR */
            4,  eli.phent,              /* AT_PHENT */
            5,  eli.phnum,              /* AT_PHNUM */
            6,  PAGE_SIZE,              /* AT_PAGESZ */
            7,  eli.interp_base,        /* AT_BASE */
            8,  0,                      /* AT_FLAGS */
            9,  eli.prog_entry,         /* AT_ENTRY */
            11, (uint64_t)uid_val,      /* AT_UID */
            12, (uint64_t)uid_val,      /* AT_EUID */
            13, (uint64_t)uid_val,      /* AT_GID */
            14, (uint64_t)uid_val,      /* AT_EGID */
            23, 0,                      /* AT_SECURE */
            25, at_random_ptr,          /* AT_RANDOM */
            0,  0                       /* AT_NULL */
        };
        uint64_t total_qwords = 1 + (uint64_t)(argc + 1) + (uint64_t)(envc + 1) + ARRAY_SIZE(auxv);
        sp = ALIGN_DOWN(sp, 16);
        if (total_qwords & 1) sp -= 8;  /* [RSP] 16-bayt hizali olsun */
        sp -= total_qwords * 8;

        uint64_t cur_sp = sp;
        uint64_t argc64 = (uint64_t)argc;
        if (vmm_copy_to(cr3, cur_sp, &argc64, 8) < 0) { r = -E_NOMEM; goto fail; }
        cur_sp += 8;
        if (vmm_copy_to(cr3, cur_sp, uargv, (uint64_t)(argc + 1) * 8) < 0) { r = -E_NOMEM; goto fail; }
        cur_sp += (uint64_t)(argc + 1) * 8;
        if (vmm_copy_to(cr3, cur_sp, uenvp, (uint64_t)(envc + 1) * 8) < 0) { r = -E_NOMEM; goto fail; }
        cur_sp += (uint64_t)(envc + 1) * 8;
        if (vmm_copy_to(cr3, cur_sp, auxv, sizeof auxv) < 0) { r = -E_NOMEM; goto fail; }
    }

    const char *base = strrchr(path, '/');
    struct task *t = alloc_task(base ? base + 1 : path);
    if (!t) { r = -E_AGAIN; goto fail; }

    uint64_t f = spin_lock_irqsave(&sched_lock);
    t->is_user = true;
    t->is_linux = eli.is_linux;
    strlcpy(t->exe_path, path, sizeof t->exe_path);
    t->cr3 = cr3;
    t->brk_start = t->brk = eli.brk;
    t->mmap_next = 0x0000200000000000ULL;
    uint8_t *fp = fpu_area(t);
    memset(fp, 0, 512);
    *(uint16_t *)(fp + 0)  = 0x037F;    /* x87 FCW */
    *(uint32_t *)(fp + 24) = 0x1F80;    /* SSE MXCSR */
    if (flags & SPAWN_DETACH) t->ppid = 0;
    t->uid = current->uid;
    if ((flags & SPAWN_AS_UID) && current->uid == 0) t->uid = (int)((uint32_t)flags >> 16);
    for (int i = 0; i < 3; i++) {             /* stdio: verilen ya da ebeveynden devralinan */
        struct file *fl = stdio ? stdio[i] : current->fds[i];
        if (!fl) fl = console_file_get();
        fl->refs++;
        t->fds[i] = fl;
    }

    uint64_t *ksp = (uint64_t *)t->kstack_top;
    *--ksp = 0x1B;              /* ss  = kullanici veri | RPL 3 */
    *--ksp = sp;                /* rsp */
    *--ksp = 0x202;             /* rflags: IF=1 */
    *--ksp = 0x23;              /* cs  = kullanici kod | RPL 3 */
    *--ksp = eli.entry;         /* rip */
    t->rsp = build_switch_frame(ksp, (uint64_t)task_enter_user,
                                eli.is_linux ? 0 : (uint64_t)argc,
                                eli.is_linux ? 0 : argv_addr);
    t->state = T_READY;
    int pid = t->pid;
    spin_unlock_irqrestore(&sched_lock, f);
    smp_send_resched_all();
    return pid;

fail:
    vmm_free_space(cr3);
    return r;
}

int task_fork(struct regs *parent_regs) {
    struct task *p = current;
    if (!p || !p->is_user) return -E_INVAL;
    struct task *g = p->tgl;                 /* dosyalar/bellek alani grup liderinde */
    uint64_t ncr3 = vmm_clone_space(p->cr3);
    if (!ncr3) return -E_NOMEM;
    lx_shm_space_fork(p->cr3, ncr3);

    struct task *c = alloc_task(p->name);
    if (!c) { lx_shm_space_gone(ncr3); vmm_free_space(ncr3); return -E_AGAIN; }

    __asm__ volatile("fxsave (%0)" :: "r"(fpu_area(p)) : "memory");

    uint64_t f = spin_lock_irqsave(&sched_lock);
    c->is_user   = true;
    c->is_linux  = p->is_linux;
    c->uid       = p->uid;
    c->ppid      = p->tgl->pid;
    c->cr3       = ncr3;
    c->fs_base   = p->fs_base;
    c->brk_start = g->brk_start;
    c->brk       = g->brk;
    c->mmap_next = g->mmap_next;
    strlcpy(c->cwd, g->cwd, sizeof c->cwd);
    strlcpy(c->exe_path, p->exe_path, sizeof c->exe_path);
    memcpy(fpu_area(c), fpu_area(p), 512);

    for (int i = 0; i < MAX_FDS; i++) {
        if (g->fds[i]) {
            g->fds[i]->refs++;
            c->fds[i] = g->fds[i];
        }
    }

    struct regs *cr = (struct regs *)c->kstack_top - 1;
    *cr = *parent_regs;
    cr->rax = 0;
    c->rsp = build_switch_frame((uint64_t *)cr, (uint64_t)task_enter_fork, 0, 0);
    c->state = T_READY;
    int pid = c->pid;
    spin_unlock_irqrestore(&sched_lock, f);
    smp_send_resched_all();
    return pid;
}

/* Linux clone(CLONE_VM|CLONE_VFORK, yigin): posix_spawn. Cocuk ebeveynin adres alanini
 * odunc alir (kopya yok), kendi yigininda calisir; ebeveyn cocuk execve/exit yapana
 * kadar bekler. */
int task_vfork(struct regs *parent_regs, uint64_t newsp) {
    struct task *p = current;
    if (!p || !p->is_user) return -E_INVAL;
    struct task *g = p->tgl;
    struct task *c = alloc_task(g->name);
    if (!c) return -E_AGAIN;
    __asm__ volatile("fxsave (%0)" :: "r"(fpu_area(p)) : "memory");

    uint64_t f = spin_lock_irqsave(&sched_lock);
    c->is_user   = true;
    c->is_linux  = p->is_linux;
    c->uid       = p->uid;
    c->ppid      = g->pid;
    c->cr3       = p->cr3;
    c->borrowed_cr3 = true;
    c->vfork_done = false;
    c->fs_base   = p->fs_base;
    c->brk_start = g->brk_start;
    c->brk       = g->brk;
    c->mmap_next = g->mmap_next;
    strlcpy(c->cwd, g->cwd, sizeof c->cwd);
    strlcpy(c->exe_path, p->exe_path, sizeof c->exe_path);
    memcpy(fpu_area(c), fpu_area(p), 512);
    for (int i = 0; i < MAX_FDS; i++) {
        if (g->fds[i]) {
            g->fds[i]->refs++;
            c->fds[i] = g->fds[i];
        }
    }
    struct regs *cr = (struct regs *)c->kstack_top - 1;
    *cr = *parent_regs;
    cr->rax = 0;
    if (newsp) cr->rsp = newsp;
    c->rsp = build_switch_frame((uint64_t *)cr, (uint64_t)task_enter_fork, 0, 0);
    c->state = T_READY;
    int pid = c->pid;
    spin_unlock_irqrestore(&sched_lock, f);
    smp_send_resched_all();

    /* ebeveyn: cocuk adres alanini birakana kadar bekle */
    for (;;) {
        f = spin_lock_irqsave(&sched_lock);
        struct task *t = find_task_locked(pid);   /* baska is parcacigi toplamis olabilir */
        bool done = !t || t != c || t->vfork_done || t->state == T_ZOMBIE;
        spin_unlock_irqrestore(&sched_lock, f);
        if (done || current->killed) break;
        task_block_timeout((void *)&c->vfork_done, 50);
    }
    return pid;
}

void task_vfork_release(struct task *t) {
    if (!t->borrowed_cr3) return;
    t->borrowed_cr3 = false;
    t->vfork_done = true;
    task_wakeup((void *)&t->vfork_done);
}

/* Linux clone(CLONE_VM|CLONE_THREAD...): ayni adres alaninda yeni is parcacigi */
int task_thread(struct regs *r, uint64_t flags, uint64_t newsp, uint64_t ptid, uint64_t ctid, uint64_t tls) {
    struct task *p = current;
    if (!p || !p->is_user) return -E_INVAL;
    struct task *g = p->tgl;
    struct task *c = alloc_task(g->name);
    if (!c) return -E_AGAIN;
    __asm__ volatile("fxsave (%0)" :: "r"(fpu_area(p)) : "memory");
    uint64_t f = spin_lock_irqsave(&sched_lock);
    c->is_user  = true;
    c->is_linux = p->is_linux;
    c->uid      = p->uid;
    c->ppid     = 0;                                  /* bekleme yok: biterken kendiliginden toplanir */
    c->cr3      = p->cr3;
    c->tgl      = g;
    c->fs_base  = (flags & 0x00080000 /* CLONE_SETTLS */) ? tls : p->fs_base;
    if (flags & 0x00200000 /* CLONE_CHILD_CLEARTID */) c->clear_tid = ctid;
    g->nthreads++;
    memcpy(fpu_area(c), fpu_area(p), 512);
    strlcpy(c->exe_path, p->exe_path, sizeof c->exe_path);
    struct regs *cr = (struct regs *)c->kstack_top - 1;
    *cr = *r;
    cr->rax = 0;
    if (newsp) cr->rsp = newsp;
    c->rsp = build_switch_frame((uint64_t *)cr, (uint64_t)task_enter_fork, 0, 0);
    int tid = c->pid;
    /* tid yazimlari: ayni adres alani, su anki cr3 gecerli */
    if ((flags & 0x00100000 /* CLONE_PARENT_SETTID */) && ptid) *(volatile int *)ptid = tid;
    if ((flags & 0x01000000 /* CLONE_CHILD_SETTID */) && ctid) *(volatile int *)ctid = tid;
    c->state = T_READY;
    spin_unlock_irqrestore(&sched_lock, f);
    smp_send_resched_all();
    return tid;
}

/* grubun baska bir is parcacigi baska cekirdekte calisiyor mu (TLB tutarliligi icin
 * bir grubun is parcaciklari ayni anda tek cekirdekte calisir) */
static bool group_busy_elsewhere_locked(struct task *t, int cpu) {
    if (t->tgl == t && !t->nthreads) return false;
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *o = tasks[i];
        if (o && o != t && o->tgl == t->tgl && __atomic_load_n(&o->on_cpu, __ATOMIC_ACQUIRE) && o->last_cpu != cpu) return true;
    }
    return false;
}

static void reap_orphans_locked(struct task *cur) {
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = tasks[i];
        if (t && t != cur && t->state == T_ZOMBIE && t->ppid == 0 &&
            !__atomic_load_n(&t->on_cpu, __ATOMIC_ACQUIRE))
            free_task_locked(t);
    }
}

void schedule(void) {
    if (!running) return;
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    int kdepth = kernel_unlock_all();

    spin_lock(&sched_lock);
    struct cpu_local *cpu = this_cpu();
    cpu->need_resched = false;
    struct task *prev = cpu->cur;
    reap_orphans_locked(prev);

    if (!prev->is_idle && prev->state == T_RUNNING) prev->state = T_READY;

    struct task *next = 0;
    int start_slot = prev->is_idle ? cpu->id : prev->slot;
    for (int i = 1; i <= MAX_TASKS; i++) {
        struct task *t = tasks[(start_slot + i) % MAX_TASKS];
        if (t && !t->is_idle && t->state == T_READY &&
            (!__atomic_load_n(&t->on_cpu, __ATOMIC_ACQUIRE) || t == prev) &&
            (t->is_linux == false || !group_busy_elsewhere_locked(t, cpu->id))) {
            next = t;
            break;
        }
    }
    if (!next) next = cpu->idle;
    next->state = T_RUNNING;
    __atomic_store_n(&next->on_cpu, 1u, __ATOMIC_RELEASE);
    next->last_cpu = cpu->id;
    cpu->slice_left = TIME_SLICE;

    if (next != prev) {
        if (prev->is_user && prev->state != T_ZOMBIE)
            __asm__ volatile("fxsave (%0)" :: "r"(fpu_area(prev)) : "memory");
        cpu->cur = next;
        if (next->kstack_top) gdt_set_kernel_stack(next->kstack_top);
        if (next->cr3 != prev->cr3) write_cr3(next->cr3);
        if (next->is_user) {
            __asm__ volatile("fxrstor (%0)" :: "r"(fpu_area(next)) : "memory");
            write_fs_base(next->fs_base);
        }
        cpu->prev_task = prev;
        context_switch(&prev->rsp, next->rsp);
        cpu = this_cpu();
        if (cpu->prev_task) {
            __atomic_store_n(&cpu->prev_task->on_cpu, 0u, __ATOMIC_RELEASE);
            cpu->prev_task = 0;
        }
    }
    spin_unlock(&sched_lock);

    if (kdepth > 0) kernel_relock(kdepth);
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void sched_tick(void) {
    if (!running) return;
    struct cpu_local *cpu = this_cpu();
    if (cpu->cur) __atomic_fetch_add(&cpu->cur->ticks, 1, __ATOMIC_RELAXED);

    uint64_t now = pit_ticks();
    bool woke = false;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = tasks[i];
        if (!t || !t->wake_tick || now < t->wake_tick) continue;
        if (t->state == T_SLEEPING) {
            t->state = T_READY;
            t->wake_tick = 0;
            woke = true;
        } else if (t->state == T_BLOCKED) {
            t->state = T_READY;
            t->wait_chan = 0;
            t->wake_tick = 0;
            t->timed_out = true;
            woke = true;
        }
    }
    spin_unlock_irqrestore(&sched_lock, f);

    if (woke) {
        cpu->need_resched = true;
        smp_send_resched_all();
    }
    if (--cpu->slice_left <= 0) cpu->need_resched = true;
}

void sched_irq_exit(struct regs *r) {
    struct cpu_local *cpu = this_cpu();
    if (running && cpu->need_resched && ((r->cs & 3) || (cpu->cur && cpu->cur->is_idle)))
        schedule();
}

void task_block(void *chan) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    spin_lock(&sched_lock);
    struct task *me = current;
    me->wait_chan = chan;
    me->wake_tick = 0;
    me->state = T_BLOCKED;
    spin_unlock(&sched_lock);
    schedule();
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

bool task_block_timeout(void *chan, uint64_t ms) {
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    spin_lock(&sched_lock);
    struct task *me = current;
    me->wait_chan = chan;
    me->timed_out = false;
    me->wake_tick = pit_ticks() + (ms * pit_hz() + 999) / 1000;
    if (me->wake_tick == pit_ticks()) me->wake_tick++;
    me->state = T_BLOCKED;
    spin_unlock(&sched_lock);
    schedule();
    current->wake_tick = 0;
    bool to = current->timed_out;
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
    return to;
}

void task_wakeup(void *chan) {
    bool woke = false;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *t = tasks[i];
        if (t && t->state == T_BLOCKED && t->wait_chan == chan) {
            t->state = T_READY;
            t->wait_chan = 0;
            t->wake_tick = 0;
            woke = true;
        }
    }
    spin_unlock_irqrestore(&sched_lock, f);
    if (woke) {
        this_cpu()->need_resched = true;
        smp_send_resched_all();
    }
}

void task_sleep_ms(uint64_t ms) {
    if (!running || current->is_idle) { pit_sleep_ms(ms); return; }
    uint64_t f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory");
    spin_lock(&sched_lock);
    current->wake_tick = pit_ticks() + (ms * pit_hz() + 999) / 1000;
    current->state = T_SLEEPING;
    spin_unlock(&sched_lock);
    schedule();
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}

void task_exit(int code) {
    __asm__ volatile("cli");
    kernel_lock();
    struct task *t = current;
    if (t->is_idle) panic("idle gorevi sonlanamaz");

    if (t->tgl != t) {                       /* is parcacigi: adres alani ve dosyalar liderde */
        struct task *g = t->tgl;
        if (t->clear_tid) {                  /* pthread_join: tid'i sifirla + futex uyandir */
            *(volatile int *)t->clear_tid = 0;
            task_wakeup((void *)t->clear_tid);
        }
        spin_lock(&sched_lock);
        g->nthreads--;
        t->cr3 = vmm_kernel_cr3();
        write_cr3(t->cr3);
        t->exit_code = code;
        t->state = T_ZOMBIE;
        spin_unlock(&sched_lock);
        task_wakeup(g);
        schedule();
        panic("zombi is parcacigi calisti");
    }
    /* lider: once diger is parcaciklari bitsin (adres alani onlarla paylasiliyor) */
    while (t->nthreads > 0) task_block_timeout(t, 20);
    ipc_task_exit(t->pid, code);            /* kapilar, paylasilan bellek, olum bildirimi */
    wm_task_exit(t->pid);                   /* ekran sahibiyse konsola don */
    net_task_exit(t->pid);                  /* TCP baglantilarini kapat */
    for (int i = 0; i < MAX_FDS; i++)
        if (t->fds[i]) { file_close(t->fds[i]); t->fds[i] = 0; }
    if (t->is_user && t->borrowed_cr3) {    /* vfork cocugu: alan ebeveynin */
        t->cr3 = vmm_kernel_cr3();
        write_cr3(t->cr3);
        task_vfork_release(t);
    } else if (t->is_user) {
        uint64_t old = t->cr3;
        t->cr3 = vmm_kernel_cr3();
        write_cr3(t->cr3);
        lx_shm_space_gone(old);
        vmm_free_space(old);
    }

    int parent_pid = 0;
    spin_lock(&sched_lock);
    for (int i = 1; i < MAX_TASKS; i++)
        if (tasks[i] && tasks[i]->ppid == t->pid) tasks[i]->ppid = 0;
    t->exit_code = code;
    t->state = T_ZOMBIE;
    if (fg_pid == t->pid) fg_pid = 0;
    parent_pid = t->ppid;
    struct task *parent = parent_pid > 0 ? find_task_locked(parent_pid) : 0;
    spin_unlock(&sched_lock);

    task_wakeup(t);
    if (parent) task_wakeup(parent);
    schedule();
    panic("zombi gorev calisti");
}

/* nowait: WNOWAIT (durumu oku, zombiyi toplama). Is parcaciklari grubun cocuklarini bekleyebilir. */
int task_wait_flags(int pid, int *code_out, bool nohang, bool nowait) {
    int me = current->tgl->pid;
    if (pid <= 0) {
        for (;;) {
            uint64_t f = spin_lock_irqsave(&sched_lock);
            bool has_child = false;
            for (int i = 1; i < MAX_TASKS; i++) {
                struct task *c = tasks[i];
                if (!c || c->ppid != me) continue;
                has_child = true;
                if (c->state == T_ZOMBIE) {
                    int cpid = c->pid;
                    spin_unlock_irqrestore(&sched_lock, f);
                    while (__atomic_load_n(&c->on_cpu, __ATOMIC_ACQUIRE))
                        __asm__ volatile("pause");
                    f = spin_lock_irqsave(&sched_lock);
                    int code = c->exit_code;
                    if (!nowait) free_task_locked(c);
                    spin_unlock_irqrestore(&sched_lock, f);
                    if (code_out) *code_out = code;
                    return cpid;
                }
            }
            spin_unlock_irqrestore(&sched_lock, f);
            if (!has_child) return -E_CHILD;
            if (nohang) return 0;
            if (current->killed) return -E_INTR;
            task_block(current);
        }
    }
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct task *c = find_task_locked(pid);
    if (!c || c->ppid != me) {
        spin_unlock_irqrestore(&sched_lock, f);
        return -E_CHILD;
    }
    if (nohang && c->state != T_ZOMBIE) {
        spin_unlock_irqrestore(&sched_lock, f);
        return 0;
    }
    fg_pid = pid;
    spin_unlock_irqrestore(&sched_lock, f);

    while (c->state != T_ZOMBIE) {
        if (current->killed) { fg_pid = 0; return -E_INTR; }
        task_block(c);
    }
    fg_pid = 0;
    while (__atomic_load_n(&c->on_cpu, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
    f = spin_lock_irqsave(&sched_lock);
    int code = c->exit_code;
    if (!nowait) free_task_locked(c);
    spin_unlock_irqrestore(&sched_lock, f);
    if (code_out) *code_out = code;
    return pid;
}

int task_wait_ex(int pid, int *code_out, bool nohang) {
    return task_wait_flags(pid, code_out, nohang, false);
}

int task_wait(int pid) {
    int code = 0;
    int r = task_wait_ex(pid, &code, false);
    return r < 0 ? r : code;
}

/* exit_group: gruptaki tum is parcaciklarini sonlandir, sonra cik */
void task_exit_group(int code) {
    struct task *g = current->tgl;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    for (int i = 1; i < MAX_TASKS; i++) {
        struct task *o = tasks[i];
        if (!o || o == current || o->tgl != g || o->state == T_ZOMBIE) continue;
        o->killed = true;
        if (o->state == T_BLOCKED || o->state == T_SLEEPING) { o->state = T_READY; o->wait_chan = 0; }
    }
    spin_unlock_irqrestore(&sched_lock, f);
    smp_send_resched_all();
    if (g != current) {                      /* lider degilsek: lideri de sonlandir, kendimiz cik */
        task_kill(g->pid);
        g->exit_code = code;
    }
    task_exit(code);
}

bool task_exists(int pid) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct task *t = find_task_locked(pid);
    bool ok = t && t->state != T_ZOMBIE;
    spin_unlock_irqrestore(&sched_lock, f);
    return ok;
}

int task_kill(int pid) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct task *t = find_task_locked(pid);
    if (!t || t->state == T_ZOMBIE) { spin_unlock_irqrestore(&sched_lock, f); return -E_SRCH; }
    if (!t->is_user) { spin_unlock_irqrestore(&sched_lock, f); return -E_PERM; }
    for (int i = 1; i < MAX_TASKS; i++) {    /* grubun tum is parcaciklari */
        struct task *o = tasks[i];
        if (o && o != t && o->tgl == t && o->state != T_ZOMBIE) {
            o->killed = true;
            if (o->state == T_BLOCKED || o->state == T_SLEEPING) { o->state = T_READY; o->wait_chan = 0; }
        }
    }
    t->killed = true;
    bool woke = false;
    if (t->state == T_BLOCKED || t->state == T_SLEEPING) {
        t->state = T_READY;
        t->wait_chan = 0;
        woke = true;
    }
    spin_unlock_irqrestore(&sched_lock, f);
    this_cpu()->need_resched = true;
    if (woke) smp_send_resched_all();
    return 0;
}

void sched_interrupt_fg(void) {
    if (fg_pid && task_kill(fg_pid) == 0) kputs("^C\n");
}

int task_count(void) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    int n = 0;
    for (int i = 0; i < MAX_TASKS; i++) if (tasks[i]) n++;
    spin_unlock_irqrestore(&sched_lock, f);
    return n;
}

int task_list(struct lum_procinfo *out, int max) {
    static const uint32_t map[] = {0, PS_READY, PS_RUNNING, PS_SLEEPING, PS_BLOCKED, PS_ZOMBIE};
    uint64_t f = spin_lock_irqsave(&sched_lock);
    int n = 0;
    for (int i = 0; i < MAX_TASKS && n < max; i++) {
        struct task *t = tasks[i];
        if (!t) continue;
        struct lum_procinfo *p = &out[n++];
        memset(p, 0, sizeof *p);
        p->pid = t->pid;
        p->ppid = t->ppid;
        p->state = map[t->state];
        p->user = t->is_user;
        p->uid = t->uid;
        p->ticks = (t->pid == 0) ? task_idle_ticks() : t->ticks;
        p->mem_pages = t->is_user ? vmm_count_user_pages(t->cr3) : 0;
        strlcpy(p->name, t->name, sizeof p->name);
    }
    spin_unlock_irqrestore(&sched_lock, f);
    return n;
}
