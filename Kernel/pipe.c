/* Pipe: surecler arasi tek yonlu bayt akisi (Terminal <-> kabuk) */
#include "fs.h"
#include "lib.h"
#include "mm.h"
#include "task.h"

#define PIPE_SIZE 65536                 /* X11 goruntu verisi icin genis */

int usock_activity;                      /* herhangi bir boru yazimi: yerel X sunucusunu uyandirir */

/* Unix soketi ile aktarilan dosya tanitici (SCM_RIGHTS): akistaki bayt konumuna bagli */
struct pipe_fd { uint64_t pos; struct file *f; struct pipe_fd *next; };

struct pipe {
    char     buf[PIPE_SIZE];
    uint32_t head, tail, count;
    int      readers, writers;
    uint64_t wtotal, rtotal;            /* toplam yazilan / okunan bayt */
    struct pipe_fd *fdq, *fdq_tail;     /* bekleyen aktarilan tanitcilar */
};

/* gondericinin bir sonraki yazacagi bayta bagla (f->refs cagiran tarafindan artirilmis) */
int pipe_fd_push(struct pipe *p, struct file *f) {
    struct pipe_fd *e = kcalloc(1, sizeof *e);
    if (!e) return -E_NOMEM;
    e->pos = p->wtotal; e->f = f;
    if (p->fdq_tail) p->fdq_tail->next = e; else p->fdq = e;
    p->fdq_tail = e;
    return 0;
}
/* okunan veriye (konum < rtotal) ait ilk tanitici; yoksa 0 */
struct file *pipe_fd_take(struct pipe *p) {
    struct pipe_fd *e = p->fdq;
    if (!e || e->pos >= p->rtotal) return 0;
    p->fdq = e->next;
    if (!p->fdq) p->fdq_tail = 0;
    struct file *f = e->f;
    kfree(e);
    return f;
}
bool pipe_fd_pending(struct pipe *p) { return p->fdq && p->fdq->pos < p->rtotal; }

int pipe_create(struct file **rp, struct file **wp, bool nonblock_read) {
    struct pipe *p = kcalloc(1, sizeof *p);
    struct file *r = kcalloc(1, sizeof *r), *w = kcalloc(1, sizeof *w);
    if (!p || !r || !w) { kfree(p); kfree(r); kfree(w); return -E_NOMEM; }
    p->readers = p->writers = 1;
    r->kind = F_PIPE_R; r->refs = 1; r->pipe = p; r->flags = O_RDONLY | (nonblock_read ? O_NONBLOCK : 0);
    w->kind = F_PIPE_W; w->refs = 1; w->pipe = p; w->flags = O_WRONLY;
    *rp = r;
    *wp = w;
    return 0;
}

int64_t pipe_read(struct file *f, char *buf, uint64_t len) {
    struct pipe *p = f->pipe;
    if (!len) return 0;
    for (;;) {
        if (p->count) {
            uint64_t n = 0;
            /* tanitici tasiyan mesajin basinda dur (Linux: ek veri sinirlari birlesmez) */
            for (struct pipe_fd *e = p->fdq; e; e = e->next)
                if (e->pos > p->rtotal) { if (e->pos - p->rtotal < len) len = e->pos - p->rtotal; break; }
            while (n < len && p->count) {
                uint64_t run = PIPE_SIZE - p->tail;
                if (run > p->count) run = p->count;
                if (run > len - n) run = len - n;
                memcpy(buf + n, p->buf + p->tail, run);
                n += run;
                p->tail = (uint32_t)((p->tail + run) % PIPE_SIZE);
                p->count -= (uint32_t)run;
                p->rtotal += run;
            }
            task_wakeup(p);
            return (int64_t)n;
        }
        if (!p->writers) return 0;              /* EOF */
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (current->killed) return -E_INTR;
        task_block(p);
    }
}

int64_t pipe_write(struct file *f, const char *buf, uint64_t len) {
    struct pipe *p = f->pipe;
    uint64_t done = 0;
    while (done < len) {
        if (!p->readers) return done ? (int64_t)done : -E_PIPE;
        if (p->count == PIPE_SIZE) {
            if (f->flags & O_NONBLOCK) return done ? (int64_t)done : -E_AGAIN;
            if (current->killed) return done ? (int64_t)done : -E_INTR;
            task_wakeup(p);
            task_block(p);
            continue;
        }
        while (done < len && p->count < PIPE_SIZE) {
            uint64_t run = PIPE_SIZE - p->head;
            if (run > PIPE_SIZE - p->count) run = PIPE_SIZE - p->count;
            if (run > len - done) run = len - done;
            memcpy(p->buf + p->head, buf + done, run);
            done += run;
            p->head = (uint32_t)((p->head + run) % PIPE_SIZE);
            p->count += (uint32_t)run;
            p->wtotal += run;
        }
        task_wakeup(p);
        task_wakeup(&usock_activity);
    }
    return (int64_t)done;
}

bool pipe_readable(struct file *f) {
    struct pipe *p = f->pipe;
    return p && (p->count > 0 || p->writers == 0);
}

bool pipe_writable(struct file *f) {
    struct pipe *p = f->pipe;
    return p && (p->count < PIPE_SIZE || p->readers == 0);
}

/* file nesnesinin son referansi kapandiginda */
void pipe_release(struct file *f) {
    struct pipe *p = f->pipe;
    if (f->kind == F_PIPE_R) p->readers--;
    else p->writers--;
    task_wakeup(p);
    task_wakeup(&usock_activity);
    if (!p->readers && !p->writers) {
        while (p->fdq) {
            struct pipe_fd *e = p->fdq;
            p->fdq = e->next;
            file_close(e->f);
            kfree(e);
        }
        kfree(p);
    }
}
