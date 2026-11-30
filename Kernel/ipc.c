/* =============================================================================
 *  IPC
 *   Paylasilan bellek: bolge = fiziksel sayfa listesi. Yaratan bir kimlik alir,
 *   baska surecler bu kimlikle bolgeyi kendi adres alanlarina esler. Eslemeler
 *   PTE_NOFREE ile yapilir; sayfalar ancak "serbest" isaretlenip son esleme
 *   kalktiginda geri verilir.
 *   Mesaj kapilari: her kapinin sahibi bir surec ve 64'luk bir kuyrugu vardir.
 *   Herkes gonderebilir, sadece sahibi alir. Mesajda gonderenin pid/uid'i
 *   kernel tarafindan yazilir (taklit edilemez). Adli kapilar ("windowserver")
 *   sadece root tarafindan kaydedilebilir.
 * ============================================================================= */
#include "ipc.h"
#include "drivers.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

#define MAX_SHM   128
#define MAX_PORTS 64
#define QLEN      64

struct shm { bool used, freed; uint32_t id; int owner, refs; uint64_t *pages; uint32_t npages; int grant[4]; void *lx; };
/* Linux System V bolgeleri (MIT-SHM): linux_abi.c */
int  lx_sysv_get(int id, uint64_t **pages, uint32_t *npages, void **cookie);
void lx_sysv_put(void *cookie);
struct port { bool used, watch; int id, owner; char name[32]; struct lum_msg *q; uint32_t head, tail; };

static struct shm shms[MAX_SHM];
static struct port ports[MAX_PORTS];
static uint32_t next_shm = 0x5000, next_port = 100;

/* her surecin esledigi bolgeler */
#define MAX_MAPS 48
static struct { int pid; uint64_t addr; struct shm *s; } maps[MAX_SHM * 4];
static uint64_t next_addr[MAX_TASKS];          /* slot basina sonraki bos adres */

static inline uint64_t irq_save(void) { uint64_t f; __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) :: "memory"); return f; }
static inline void irq_restore(uint64_t f) { if (f & 0x200) __asm__ volatile("sti" ::: "memory"); }
static bool uok(uint64_t p, uint64_t len) { return p >= USER_BASE && p <= USER_END && len <= USER_END - p; }

/* ------------------------------------------------------------ paylasilan bellek */
static struct shm *shm_find(uint32_t id) {
    for (int i = 0; i < MAX_SHM; i++) if (shms[i].used && shms[i].id == id) return &shms[i];
    return 0;
}

static void shm_release(struct shm *s) {
    if (!s->freed || s->refs > 0) return;
    if (s->lx) {                                /* sayfalar Linux bolgesine ait */
        void *ck = s->lx;
        kfree(s->pages);
        memset(s, 0, sizeof *s);
        lx_sysv_put(ck);
        return;
    }
    for (uint32_t i = 0; i < s->npages; i++) pmm_free_page((void *)s->pages[i]);
    kfree(s->pages);
    memset(s, 0, sizeof *s);
}

static int64_t shm_create(uint64_t size) {
    if (!size || size > 64ULL << 20) return -E_INVAL;
    struct shm *s = 0;
    for (int i = 0; i < MAX_SHM; i++) if (!shms[i].used) { s = &shms[i]; break; }
    if (!s) return -E_AGAIN;
    uint32_t n = (uint32_t)(ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE);
    uint64_t *pg = kmalloc(n * sizeof(uint64_t));
    if (!pg) return -E_NOMEM;
    for (uint32_t i = 0; i < n; i++) {
        void *p = pmm_alloc_page();
        if (!p) { for (uint32_t k = 0; k < i; k++) pmm_free_page((void *)pg[k]); kfree(pg); return -E_NOMEM; }
        memset(p, 0, PAGE_SIZE);
        pg[i] = (uint64_t)p;
    }
    memset(s, 0, sizeof *s);
    s->used = true;
    /* tahmin edilemeyen kimlik: TSC + sayac karmasi (yine de esleme izinle) */
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    do {
        next_shm = (next_shm ^ lo ^ (hi << 7)) * 2654435761u + 0x9E37u;
        lo = next_shm >> 13;
    } while (shm_find((next_shm & 0x7FFFFFFFu) | 0x10000u));
    s->id = (next_shm & 0x7FFFFFFFu) | 0x10000u;
    s->owner = current->pid;
    s->pages = pg;
    s->npages = n;
    return s->id;
}

static int64_t shm_map_region(struct shm *s);
static int64_t shm_map(uint32_t id) {
    struct shm *s = shm_find(id);
    if (!s || s->freed) return -E_NOENT;
    /* sadece yaratan, root ya da yaraticinin izin verdigi surec esleyebilir */
    bool ok = s->owner == current->pid || current->uid == 0;
    for (int i = 0; i < 4 && !ok; i++) ok = s->grant[i] == current->pid;
    if (!ok) return -E_PERM;
    return shm_map_region(s);
}

static int64_t shm_map_region(struct shm *s) {
    int slot = -1;
    for (int i = 0; i < (int)ARRAY_SIZE(maps); i++) if (!maps[i].s) { slot = i; break; }
    if (slot < 0) return -E_AGAIN;
    uint64_t *na = &next_addr[current->slot];
    if (*na < SHM_BASE) *na = SHM_BASE;
    uint64_t va = *na;
    for (uint32_t i = 0; i < s->npages; i++)
        if (vmm_map(current->cr3, va + (uint64_t)i * PAGE_SIZE, s->pages[i], PTE_W | PTE_U | PTE_NOFREE) < 0) {
            for (uint32_t k = 0; k < i; k++) vmm_unmap(current->cr3, va + (uint64_t)k * PAGE_SIZE);
            return -E_NOMEM;
        }
    *na = va + ALIGN_UP((uint64_t)s->npages * PAGE_SIZE + PAGE_SIZE, 0x200000);   /* bosluk birak */
    maps[slot].pid = current->pid;
    maps[slot].addr = va;
    maps[slot].s = s;
    s->refs++;
    return (int64_t)va;
}

static void unmap_slot(int i, bool live) {
    struct shm *s = maps[i].s;
    if (live)
        for (uint32_t k = 0; k < s->npages; k++) vmm_unmap(current->cr3, maps[i].addr + (uint64_t)k * PAGE_SIZE);
    maps[i].s = 0;
    s->refs--;
    shm_release(s);
}

static int64_t shm_unmap(uint64_t addr) {
    for (int i = 0; i < (int)ARRAY_SIZE(maps); i++)
        if (maps[i].s && maps[i].pid == current->pid && maps[i].addr == addr) { unmap_slot(i, true); return 0; }
    return -E_INVAL;
}

int64_t shm_syscall(uint64_t op, uint64_t a, uint64_t b) {
    switch (op) {
    case SHM_CREATE: return shm_create(a);
    case SHM_MAP:    return shm_map((uint32_t)a);
    case SHM_UNMAP:  return shm_unmap(a);
    case SHM_MAP_LX: {                          /* a = Linux shmid (X sunucusu MIT-SHM) */
        uint64_t *pg; uint32_t n; void *ck;
        int r = lx_sysv_get((int)a, &pg, &n, &ck);
        if (r == -2) return -E_PERM;
        if (r < 0) return -E_NOENT;
        struct shm *s = 0;
        for (int i = 0; i < MAX_SHM; i++) if (!shms[i].used) { s = &shms[i]; break; }
        uint64_t *cp = s ? kmalloc(n * sizeof(uint64_t)) : 0;
        if (!cp) { lx_sysv_put(ck); return -E_AGAIN; }
        memcpy(cp, pg, n * sizeof(uint64_t));
        memset(s, 0, sizeof *s);
        s->used = true; s->freed = true; s->id = 0; s->owner = current->pid;
        s->pages = cp; s->npages = n; s->lx = ck;
        int64_t va = shm_map_region(s);
        if (va < 0) shm_release(s);
        else if (b && uok(b, 8)) *(uint64_t *)b = (uint64_t)n * PAGE_SIZE;   /* boyut */
        return va;
    }
    case SHM_GRANT: {                           /* a = kimlik, b = izin verilecek pid */
        struct shm *s = shm_find((uint32_t)a);
        if (!s) return -E_NOENT;
        if (s->owner != current->pid && current->uid != 0) return -E_PERM;
        for (int i = 0; i < 4; i++) if (!s->grant[i] || s->grant[i] == (int)b) { s->grant[i] = (int)b; return 0; }
        return -E_AGAIN;
    }
    case SHM_FREE: {
        struct shm *s = shm_find((uint32_t)a);
        if (!s) return -E_NOENT;
        if (s->owner != current->pid && current->uid != 0) return -E_PERM;
        s->freed = true;
        shm_release(s);
        return 0;
    }
    }
    return -E_INVAL;
}

/* ------------------------------------------------------------ kapilar */
static struct port *port_find(int id) {
    for (int i = 0; i < MAX_PORTS; i++) if (ports[i].used && ports[i].id == id) return &ports[i];
    return 0;
}

static void port_free(struct port *p) {
    kfree(p->q);
    memset(p, 0, sizeof *p);
}

static int enqueue(struct port *p, const struct lum_msg *m, bool merge_mouse) {
    uint64_t f = irq_save();
    if (merge_mouse && p->head != p->tail) {                /* bekleyen fare olayiyla birlestir */
        struct lum_msg *last = &p->q[(p->tail + QLEN - 1) % QLEN];
        struct lum_input *a = (struct lum_input *)last->data, *b = (struct lum_input *)m->data;
        if (last->sender == 0 && a->kmsg == KMSG_INPUT && a->type == b->type && a->buttons == b->buttons) {
            if (b->type == IN_MOUSE) { a->dx += b->dx; a->dy += b->dy; }
            else { a->dx = b->dx; a->dy = b->dy; }
            a->dz += b->dz;
            irq_restore(f);
            return 0;
        }
    }
    uint32_t next = (p->tail + 1) % QLEN;
    if (next == p->head) { irq_restore(f); return -E_AGAIN; }
    p->q[p->tail] = *m;
    p->tail = next;
    irq_restore(f);
    task_wakeup(p);
    return 0;
}

int port_post(int id, const void *data, int len, bool merge_mouse) {
    struct port *p = port_find(id);
    if (!p || len > MSG_MAX) return -E_NOENT;
    struct lum_msg m;
    m.sender = 0; m.uid = 0; m.reply = 0; m.len = len;
    memcpy(m.data, data, (size_t)len);
    return enqueue(p, &m, merge_mouse);
}

bool port_has_msg(int id) {
    struct port *p = port_find(id);
    return p && p->head != p->tail;
}

void *port_wait_chan(int id) {
    return port_find(id);
}

int64_t port_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    switch (op) {
    case PORT_CREATE: {
        char name[32] = "";
        if (a) {
            size_t i = 0;
            for (; i < sizeof name - 1 && uok(a + i, 1) && ((char *)a)[i]; i++) name[i] = ((char *)a)[i];
            name[i] = '\0';
            if (current->uid != 0) return -E_PERM;                  /* adli kapi: sadece root */
            for (int k = 0; k < MAX_PORTS; k++) if (ports[k].used && !strcmp(ports[k].name, name)) return -E_EXIST;
        }
        for (int k = 0; k < MAX_PORTS; k++) {
            if (ports[k].used) continue;
            struct port *p = &ports[k];
            if (!(p->q = kmalloc(QLEN * sizeof(struct lum_msg)))) return -E_NOMEM;
            p->used = true;
            p->id = (int)(next_port++);
            p->owner = current->pid;
            strlcpy(p->name, name, sizeof p->name);
            p->head = p->tail = 0;
            return p->id;
        }
        return -E_AGAIN;
    }
    case PORT_LOOKUP: {
        char name[32];
        size_t i = 0;
        for (; i < sizeof name - 1 && uok(a + i, 1) && ((char *)a)[i]; i++) name[i] = ((char *)a)[i];
        name[i] = '\0';
        for (int k = 0; k < MAX_PORTS; k++) if (ports[k].used && name[0] && !strcmp(ports[k].name, name)) return ports[k].id;
        return -E_NOENT;
    }
    case PORT_SEND: {
        struct port *p = port_find((int)a);
        if (!p) return -E_NOENT;
        if (!uok(b, sizeof(struct lum_msg))) return -E_FAULT;
        struct lum_msg m = *(struct lum_msg *)b;
        if (m.len < 0 || m.len > MSG_MAX) return -E_INVAL;
        m.sender = current->pid;
        m.uid = current->uid;
        return enqueue(p, &m, false);
    }
    case PORT_RECV: {
        struct port *p = port_find((int)a);
        if (!p) return -E_NOENT;
        if (p->owner != current->pid) return -E_PERM;
        if (!uok(b, sizeof(struct lum_msg))) return -E_FAULT;
        int64_t timeout = (int64_t)c;
        uint64_t deadline = timeout < 0 ? 0 : pit_ticks() + ((uint64_t)timeout * pit_hz() + 999) / 1000;
        for (;;) {
            uint64_t f = irq_save();
            if (p->head != p->tail) {
                struct lum_msg *m = &p->q[p->head];
                memcpy((void *)b, m, sizeof *m);
                p->head = (p->head + 1) % QLEN;
                irq_restore(f);
                return m->len > 0 ? m->len : 1;
            }
            irq_restore(f);
            if (timeout == 0) return 0;
            if (current->killed) return -E_INTR;
            if (timeout < 0) task_block(p);
            else {
                uint64_t now = pit_ticks();
                if (now >= deadline) return 0;
                task_block_timeout(p, (deadline - now) * 1000 / pit_hz());
            }
            if (!p->used || p->id != (int)a) return -E_NOENT;
        }
    }
    case PORT_DESTROY: {
        struct port *p = port_find((int)a);
        if (!p) return -E_NOENT;
        if (p->owner != current->pid) return -E_PERM;
        port_free(p);
        return 0;
    }
    case PORT_WATCH: {
        struct port *p = port_find((int)a);
        if (!p || p->owner != current->pid || current->uid != 0) return -E_PERM;
        p->watch = true;
        return 0;
    }
    }
    return -E_INVAL;
}

/* surec oldu: kapilarini ve eslemelerini temizle, izleyicilere haber ver */
void ipc_task_exit(int pid, int code) {
    for (int i = 0; i < MAX_PORTS; i++) if (ports[i].used && ports[i].owner == pid) { task_wakeup(&ports[i]); port_free(&ports[i]); }
    for (int i = 0; i < (int)ARRAY_SIZE(maps); i++) if (maps[i].s && maps[i].pid == pid) unmap_slot(i, false);
    for (int i = 0; i < MAX_SHM; i++) if (shms[i].used && shms[i].owner == pid) { shms[i].freed = true; shm_release(&shms[i]); }
    next_addr[current->slot] = 0;
    struct lum_procexit e = {KMSG_PROC_EXIT, pid, code};
    for (int i = 0; i < MAX_PORTS; i++) if (ports[i].used && ports[i].watch) port_post(ports[i].id, &e, sizeof e, false);
}
