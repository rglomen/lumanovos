#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "arch.h"
#include "abi.h"
#include "smp.h"

#define MAX_TASKS    256
#define MAX_FDS      512
#define MAX_ARGS     32
#define KSTACK_PAGES 4          /* 16 KB kernel yigini / gorev */
#define PATH_MAX     LUM_PATH_MAX

enum task_state { T_UNUSED = 0, T_READY, T_RUNNING, T_SLEEPING, T_BLOCKED, T_ZOMBIE };

struct file;

struct task {
    int      pid, ppid, slot;
    int      uid;               /* kullanici kimligi: 0 = root (yonetici sistem) */
    char     name[32];
    enum task_state state;
    bool     is_user;
    bool     is_idle;
    bool     is_linux;          /* Linux x86_64 uyumluluk ikilisi */
    bool     killed;
    bool     timed_out;
    volatile uint32_t on_cpu;   /* su an bir cekirdegin yigininda aktif mi */
    int      last_cpu;
    int      exit_code;
    uint64_t rsp;               /* context_switch'in kaydettigi kernel RSP */
    uint64_t kstack, kstack_top;
    uint64_t cr3;               /* adres alani (PML4 fiziksel adresi) */
    uint64_t fs_base;           /* kullanici TLS (MSR_FS_BASE) */
    uint64_t mmap_next;         /* kullanici mmap alani (Linux ABI vb.) */
    uint64_t wake_tick;
    void    *wait_chan;
    uint64_t ticks;
    uint64_t brk_start, brk;
    struct file *fds[MAX_FDS];
    char     cwd[PATH_MAX];
    char     exe_path[PATH_MAX];
    uint8_t  fpu_buf[512 + 16]; /* 16-bayt hizali FXSAVE/FXRSTOR alani */
    /* Linux iş parcaciklari: ayni adres alani, dosyalar ve bellek alani grup liderinde */
    struct task *tgl;           /* grup lideri (normal gorevde kendisi) */
    int      nthreads;          /* liderde: canli diger is parcaciklari */
    uint64_t clear_tid;         /* CLONE_CHILD_CLEARTID / set_tid_address */
    bool     borrowed_cr3;      /* vfork cocugu: adres alani ebeveynden odunc (serbest birakma) */
    volatile bool vfork_done;
    bool     lxtrace;           /* hata ayiklama: basarisiz Linux cagrilarini yaz */   /* vfork cocugu execve/exit yapti: ebeveyn devam edebilir */
};

#define current (this_cpu()->cur)

void     sched_init(void);
uint64_t sched_init_ap(int cpu_id);
void     sched_post_switch(bool to_kernel_thread);
bool     sched_running(void);
struct task *task_create_kernel(const char *name, int (*fn)(void *), void *arg);
int  task_spawn(const char *path, int argc, char *const argv[], int flags, struct file **stdio);
int  task_fork(struct regs *parent_regs);
int  task_vfork(struct regs *r, uint64_t newsp);
int  task_thread(struct regs *r, uint64_t flags, uint64_t newsp, uint64_t ptid, uint64_t ctid, uint64_t tls);
__attribute__((noreturn)) void task_exit_group(int code);
__attribute__((noreturn)) void task_exit(int code);
int  task_wait(int pid);
int  task_wait_flags(int pid, int *code_out, bool nohang, bool nowait);
int  task_wait_ex(int pid, int *code_out, bool nohang);
int  task_kill(int pid);
bool task_exists(int pid);
int  task_owner_uid(int pid);
int  task_count(void);
int  task_list(struct lum_procinfo *out, int max);
void schedule(void);
void sched_tick(void);
void sched_irq_exit(struct regs *r);
void sched_interrupt_fg(void);
void task_sleep_ms(uint64_t ms);
void task_block(void *chan);
bool task_block_timeout(void *chan, uint64_t ms);   /* true = zaman asimi */
void task_wakeup(void *chan);
void task_vfork_release(struct task *t);

/* syscall.c */
void syscall_dispatch(struct regs *r);
struct file *console_file_get(void);
void file_close(struct file *f);
uint64_t task_idle_ticks(void);
uint64_t task_core_idle_ticks(int cpu_id);
