/* =============================================================================
 *  Linux katmani: olay altyapisi + Unix soketleri (linux_abi.c icine eklenir)
 *    eventfd, timerfd (CLOCK_MONOTONIC/REALTIME, ms cozunurluk), epoll
 *    (seviye tetiklemeli; EPOLLONESHOT), AF_UNIX SOCK_STREAM: bind/listen/
 *    accept/connect - dosya yolu ve soyut ("\0ad") adlar. Baglanti iki boru
 *    (F_SOCKPAIR); yerel (LumanovOS) sunucular ayni kaydi SYS_USOCK ile kullanir.
 * ============================================================================= */

struct evfd { uint64_t cnt; int sem; };
struct tfd  { uint64_t next, interval, exp; int clock; };
struct epitem { int fd; uint32_t ev; uint64_t data; };
#define EP_MAX 256
struct epoll { int n; struct epitem it[EP_MAX]; };
struct ulisten { char name[112]; struct file *q[32]; int nq; struct ulisten *next; };
struct usock { char name[112]; };

static struct ulisten *ulist;

static uint64_t mono_ms(void) { return pit_ticks() * 1000 / pit_hz(); }

static void tfd_update(struct tfd *t) {
    if (!t->next) return;
    uint64_t n = mono_ms();
    if (n < t->next) return;
    if (t->interval) {
        uint64_t k = (n - t->next) / t->interval + 1;
        t->exp += k;
        t->next += k * t->interval;
    } else {
        t->exp++;
        t->next = 0;
    }
}

static struct ulisten *ul_find(const char *name) {
    for (struct ulisten *l = ulist; l; l = l->next) if (!strcmp(l->name, name)) return l;
    return 0;
}

void lx_file_release(struct file *f) {
    if (f->kind == F_USOCK_LISTEN && f->priv) {
        struct ulisten *l = f->priv;
        for (struct ulisten **pp = &ulist; *pp; pp = &(*pp)->next) if (*pp == l) { *pp = l->next; break; }
        for (int i = 0; i < l->nq; i++) file_close(l->q[i]);
    } else if (f->kind == F_SHMFILE && f->priv) {
        shm_put(f->priv);
        f->priv = 0;
        return;
    }
    if (f->priv) kfree(f->priv);
    f->priv = 0;
}

struct file *usock_listen(const char *name) {
    if (!name[0] || ul_find(name)) return 0;
    struct file *f = kcalloc(1, sizeof *f);
    struct ulisten *l = kcalloc(1, sizeof *l);
    if (!f || !l) { kfree(f); kfree(l); return 0; }
    strlcpy(l->name, name, sizeof l->name);
    l->next = ulist;
    ulist = l;
    f->kind = F_USOCK_LISTEN;
    f->refs = 1;
    f->flags = O_RDWR;
    f->priv = l;
    return f;
}

struct file *usock_accept(struct file *lf) {
    if (!lf || lf->kind != F_USOCK_LISTEN) return 0;
    struct ulisten *l = lf->priv;
    if (!l->nq) return 0;
    struct file *s = l->q[0];
    memmove(l->q, l->q + 1, sizeof l->q[0] * (size_t)(l->nq - 1));
    l->nq--;
    return s;
}

/* f (F_USOCK) -> F_SOCKPAIR; sunucu ucu dinleyicinin kuyruguna */
static int usock_connect(struct file *f, const char *name) {
    struct ulisten *l = ul_find(name);
    if (!l) return -L_ECONNREFUSED;
    if (l->nq >= 32) return -L_EAGAIN;
    struct file *r1, *w1, *r2, *w2;
    if (pipe_create(&r1, &w1, false) < 0) return -L_ENOMEM;
    if (pipe_create(&r2, &w2, false) < 0) { file_close(r1); file_close(w1); return -L_ENOMEM; }
    struct file *srv = kcalloc(1, sizeof *srv);
    if (!srv) { file_close(r1); file_close(w1); file_close(r2); file_close(w2); return -L_ENOMEM; }
    /* istemci P1'e yazar, P2'den okur; sunucu tersi */
    if (f->priv) { kfree(f->priv); f->priv = 0; }
    f->kind = F_SOCKPAIR;
    f->pipe = r2->pipe;
    f->pipe_w = w1->pipe;
    srv->kind = F_SOCKPAIR;
    srv->refs = 1;
    srv->flags = O_RDWR;
    srv->pipe = r1->pipe;
    srv->pipe_w = w2->pipe;
    kfree(r1); kfree(w1); kfree(r2); kfree(w2);
    l->q[l->nq++] = srv;
    task_wakeup(l);
    task_wakeup(&usock_activity);
    return 0;
}

/* sockaddr_un -> ad ("/yol" ya da "@soyut") */
static int un_name(uint64_t uaddr, uint64_t len, char *out, int max) {
    if (len < 3 || len > 110 || !luok(uaddr, len)) return -L_EINVAL;
    const uint8_t *a = (const uint8_t *)uaddr;
    if ((a[0] | a[1] << 8) != 1) return -L_EAFNOSUPPORT;
    const char *p = (const char *)a + 2;
    int n = (int)len - 2;
    if (p[0] == 0) {                                  /* soyut ad */
        out[0] = '@';
        int k = 1;
        for (int i = 1; i < n && k < max - 1; i++) out[k++] = p[i] ? p[i] : '_';
        out[k] = 0;
    } else {
        int k = 0;
        while (k < n && k < max - 1 && p[k]) { out[k] = p[k]; k++; }
        out[k] = 0;
    }
    return 0;
}

static int16_t ev_check(struct file *f, int16_t events);

/* epoll: hazir olaylari topla (consume = ONESHOT uygula) */
static int ep_scan(struct epoll *ep, uint8_t *out, int max, bool consume) {
    int k = 0;
    for (int i = 0; i < ep->n && k < max; i++) {
        struct epitem *it = &ep->it[i];
        if (!(it->ev & 0x3FFF)) continue;
        struct file *f = lfd_get(it->fd);
        if (!f) continue;
        int16_t want = (int16_t)((it->ev & 0xFFFF) | POLLERR | POLLHUP);
        int16_t rev = f->kind == F_EPOLL ? (ep_scan(f->priv, 0, 1, false) ? POLLIN : 0) : check_fd_events(f, want);
        rev &= want;
        if (!rev) continue;
        if (out) {
            *(uint32_t *)(out + k * 12) = (uint32_t)rev;
            *(uint64_t *)(out + k * 12 + 4) = it->data;
        }
        k++;
        if (consume && (it->ev & (1u << 30))) it->ev &= ~0x3FFFu;      /* EPOLLONESHOT */
    }
    return k;
}

static int16_t ev_check(struct file *f, int16_t events) {
    int16_t rev = 0;
    switch (f->kind) {
    case F_EVENTFD: {
        struct evfd *e = f->priv;
        if ((events & POLLIN) && e->cnt) rev |= POLLIN;
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    }
    case F_TIMERFD: {
        struct tfd *t = f->priv;
        tfd_update(t);
        if ((events & POLLIN) && t->exp) rev |= POLLIN;
        break;
    }
    case F_EPOLL:
        if ((events & POLLIN) && ep_scan(f->priv, 0, 1, false)) rev |= POLLIN;
        break;
    case F_USOCK_LISTEN: {
        struct ulisten *l = f->priv;
        if ((events & POLLIN) && l->nq) rev |= POLLIN;
        break;
    }
    case F_USOCK:
        if (events & POLLOUT) rev |= POLLOUT;
        break;
    }
    return rev;
}

/* olay dosyalari icin okuma/yazma; -1000 = bu dosya turu degil */
static int64_t ev_read(struct file *f, void *dst, uint64_t len) {
    if (f->kind == F_EVENTFD) {
        struct evfd *e = f->priv;
        if (len < 8) return -L_EINVAL;
        while (!e->cnt) {
            if (f->flags & O_NONBLOCK) return -L_EAGAIN;
            if (current->killed) return -L_EINTR;
            task_block_timeout(e, 100);
        }
        uint64_t v = e->sem ? 1 : e->cnt;
        e->cnt -= v;
        *(uint64_t *)dst = v;
        task_wakeup(e);
        return 8;
    }
    if (f->kind == F_TIMERFD) {
        struct tfd *t = f->priv;
        if (len < 8) return -L_EINVAL;
        for (;;) {
            tfd_update(t);
            if (t->exp) break;
            if (f->flags & O_NONBLOCK) return -L_EAGAIN;
            if (current->killed) return -L_EINTR;
            uint64_t n = mono_ms();
            task_block_timeout(t, t->next > n ? t->next - n : 100);
        }
        *(uint64_t *)dst = t->exp;
        t->exp = 0;
        return 8;
    }
    if (f->kind == F_USOCK || f->kind == F_USOCK_LISTEN) return -L_EINVAL;
    return -1000;
}

static int64_t ev_write(struct file *f, const void *src, uint64_t len) {
    if (f->kind == F_EVENTFD) {
        struct evfd *e = f->priv;
        if (len < 8) return -L_EINVAL;
        uint64_t v = *(const uint64_t *)src;
        if (v == ~0ull) return -L_EINVAL;
        e->cnt += v;
        task_wakeup(e);
        task_wakeup(&usock_activity);
        return 8;
    }
    if (f->kind == F_USOCK || f->kind == F_USOCK_LISTEN || f->kind == F_TIMERFD || f->kind == F_EPOLL) return -L_EINVAL;
    return -1000;
}

static int new_evfile(int kind, void *priv, int nonblock) {
    struct file *f = kcalloc(1, sizeof *f);
    if (!f) { kfree(priv); return -L_ENOMEM; }
    f->kind = kind;
    f->refs = 1;
    f->flags = O_RDWR | (nonblock ? O_NONBLOCK : 0);
    f->priv = priv;
    int fd = lfd_alloc_from(f, 0);
    if (fd < 0) file_close(f);
    return fd;
}

struct lx_itimerspec { struct linux_timespec interval, value; };

/* olay cagrilari; -1000 = bu cagri degil */
static int64_t ev_syscall(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a5;
    switch (nr) {
    case 284: /* eventfd */
    case 290: { /* eventfd2 */
        struct evfd *e = kcalloc(1, sizeof *e);
        if (!e) return -L_ENOMEM;
        e->cnt = (uint32_t)a1;
        e->sem = nr == 290 && (a2 & 1);
        return new_evfile(F_EVENTFD, e, nr == 290 && (a2 & 04000));
    }
    case 283: { /* timerfd_create */
        struct tfd *t = kcalloc(1, sizeof *t);
        if (!t) return -L_ENOMEM;
        t->clock = (int)a1;
        return new_evfile(F_TIMERFD, t, (a2 & 04000) != 0);
    }
    case 286: { /* timerfd_settime(fd, flags, new, old) */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || f->kind != F_TIMERFD) return -L_EBADF;
        if (!luok(a3, sizeof(struct lx_itimerspec))) return -L_EFAULT;
        struct tfd *t = f->priv;
        if (a4 && luok(a4, sizeof(struct lx_itimerspec))) {
            struct lx_itimerspec *o = (void *)a4;
            uint64_t n = mono_ms(), rem = t->next > n ? t->next - n : 0;
            o->value.tv_sec = (int64_t)(rem / 1000); o->value.tv_nsec = (int64_t)(rem % 1000) * 1000000;
            o->interval.tv_sec = (int64_t)(t->interval / 1000); o->interval.tv_nsec = (int64_t)(t->interval % 1000) * 1000000;
        }
        const struct lx_itimerspec *nv = (const void *)a3;
        uint64_t v = (uint64_t)nv->value.tv_sec * 1000 + (uint64_t)nv->value.tv_nsec / 1000000;
        uint64_t iv = (uint64_t)nv->interval.tv_sec * 1000 + (uint64_t)nv->interval.tv_nsec / 1000000;
        if (nv->value.tv_sec == 0 && nv->value.tv_nsec == 0) { t->next = 0; t->interval = 0; t->exp = 0; return 0; }
        if (!v) v = 1;
        if (a2 & 1) {                                   /* TFD_TIMER_ABSTIME */
            uint64_t now = t->clock == 0 ? time_now() * 1000 : mono_ms();   /* 0 = CLOCK_REALTIME */
            v = v > now ? v - now : 1;
        }
        t->next = mono_ms() + v;
        t->interval = iv;
        t->exp = 0;
        task_wakeup(&usock_activity);
        return 0;
    }
    case 287: { /* timerfd_gettime */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || f->kind != F_TIMERFD) return -L_EBADF;
        if (!luok(a2, sizeof(struct lx_itimerspec))) return -L_EFAULT;
        struct tfd *t = f->priv;
        struct lx_itimerspec *o = (void *)a2;
        uint64_t n = mono_ms(), rem = t->next > n ? t->next - n : 0;
        o->value.tv_sec = (int64_t)(rem / 1000); o->value.tv_nsec = (int64_t)(rem % 1000) * 1000000;
        o->interval.tv_sec = (int64_t)(t->interval / 1000); o->interval.tv_nsec = (int64_t)(t->interval % 1000) * 1000000;
        return 0;
    }
    case 213: /* epoll_create */
    case 291: { /* epoll_create1 */
        struct epoll *ep = kcalloc(1, sizeof *ep);
        if (!ep) return -L_ENOMEM;
        return new_evfile(F_EPOLL, ep, 0);
    }
    case 233: { /* epoll_ctl(epfd, op, fd, ev) */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || f->kind != F_EPOLL) return -L_EBADF;
        if (!lfd_get((int64_t)a3)) return -L_EBADF;
        struct epoll *ep = f->priv;
        int idx = -1;
        for (int i = 0; i < ep->n; i++) if (ep->it[i].fd == (int)a3) idx = i;
        if (a2 == 2) {                                  /* DEL */
            if (idx < 0) return -L_ENOENT;
            ep->it[idx] = ep->it[--ep->n];
            return 0;
        }
        if (!luok(a4, 12)) return -L_EFAULT;
        uint32_t evm = *(const uint32_t *)a4;
        uint64_t data = *(const uint64_t *)(a4 + 4);
        if (a2 == 1) {                                  /* ADD */
            if (idx >= 0) return -L_EEXIST;
            if (ep->n >= EP_MAX) return -L_ENOMEM;
            idx = ep->n++;
        } else if (a2 == 3) {                           /* MOD */
            if (idx < 0) return -L_ENOENT;
        } else return -L_EINVAL;
        ep->it[idx].fd = (int)a3;
        ep->it[idx].ev = evm;
        ep->it[idx].data = data;
        return 0;
    }
    case 232: /* epoll_wait(epfd, events, max, timeout) */
    case 281: /* epoll_pwait */
    case 441: { /* epoll_pwait2 (timeout = timespec) */
        struct file *f = lfd_get((int64_t)a1);
        if (!f || f->kind != F_EPOLL) return -L_EBADF;
        int max = (int)a3;
        if (max <= 0) return -L_EINVAL;
        if (!luok(a2, (uint64_t)max * 12)) return -L_EFAULT;
        int64_t to = (int64_t)(int32_t)a4;
        if (nr == 441) {
            if (!a4) to = -1;
            else if (luok(a4, sizeof(struct linux_timespec))) { const struct linux_timespec *ts = (const void *)a4; to = ts->tv_sec * 1000 + ts->tv_nsec / 1000000; }
        }
        uint64_t deadline = to < 0 ? 0 : mono_ms() + (uint64_t)to;
        for (;;) {
            int k = ep_scan(f->priv, (uint8_t *)a2, max, true);
            if (k || to == 0) return k;
            if (current->killed) return -L_EINTR;
            uint64_t w = 8;
            if (to > 0) {
                uint64_t n = mono_ms();
                if (n >= deadline) return 0;
                if (deadline - n < w) w = deadline - n;
            }
            task_block_timeout(&usock_activity, w ? w : 1);
        }
    }
    }
    return -1000;
}
