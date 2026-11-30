/* Pencere sunucusu istemcisi: kapiya baglan, istek gonder, yanit bekle.
 * Yanit beklerken gelen baska mesajlar (pencere olaylari) kuyrukta saklanir
 * ve ui_event() tarafindan sonra islenir. */
#include "lum.h"
#include "ws.h"

static int srv = -1, me = -1;
#define STASH 64
static struct lum_msg stash[STASH];
static int st_head, st_tail;

int ws_connect(void) {
    if (srv >= 0 && me >= 0) return 0;
    srv = port_lookup(WS_PORT);
    if (srv < 0) return srv;
    if (me < 0) me = port_create(0);
    return me < 0 ? me : 0;
}

int ws_send(const void *data, int len) {
    if (ws_connect() < 0) return -E_NOENT;
    struct lum_msg m;
    m.len = len;
    m.reply = me;
    memcpy(m.data, data, (size_t)len);
    return port_send(srv, &m);
}

void ws_stash(struct lum_msg *m) {
    int n = (st_tail + 1) % STASH;
    if (n == st_head) st_head = (st_head + 1) % STASH;          /* dolu: en eskiyi at */
    stash[st_tail] = *m;
    st_tail = n;
}

/* kuyruktan ya da kapidan bir mesaj al */
int ws_next(struct lum_msg *m, long timeout_ms) {
    if (st_head != st_tail) { *m = stash[st_head]; st_head = (st_head + 1) % STASH; return 1; }
    if (ws_connect() < 0) return -E_NOENT;
    return port_recv(me, m, timeout_ms);
}

/* istek gonder, op'u 'want' olan yaniti bekle */
int ws_call(const void *req, int len, uint32_t want, void *reply, int rlen) {
    if (ws_send(req, len) < 0) return -E_NOENT;
    for (int tries = 0; tries < 400; tries++) {
        struct lum_msg m;
        int r = port_recv(me, &m, 50);
        if (r < 0) return r;
        if (r == 0) continue;
        if (m.sender != 0 && *(uint32_t *)m.data == want) {
            memcpy(reply, m.data, (size_t)(m.len < rlen ? m.len : rlen));
            return 0;
        }
        ws_stash(&m);
    }
    return -E_AGAIN;
}

int gui_info(struct gui_info *gi) {
    struct ws_ctl q = {WS_INFO, 0, 0, ""};
    struct ws_info_r r;
    memset(gi, 0, sizeof *gi);
    if (ws_call(&q, 8, WS_INFO_R, &r, sizeof r) < 0) return -E_NOSYS;
    *gi = r.gi;
    return 0;
}

long wm_ctl_str(long op, long arg, const char *str, char *out, int outlen) {
    struct ws_ctl q;
    memset(&q, 0, sizeof q);
    q.op = WS_CTL;
    q.cmd = (int32_t)op;
    q.arg = arg;
    if (str) snprintf(q.str, sizeof q.str, "%s", str);
    struct ws_ctl_r r;
    if (ws_call(&q, sizeof q, WS_CTL_R, &r, sizeof r) < 0) return -E_NOSYS;
    if (out && outlen > 0) snprintf(out, (size_t)outlen, "%s", r.str);
    return r.result;
}

long wm_ctl(long op, long arg) { return wm_ctl_str(op, arg, 0, 0, 0); }

int notify(const char *title, const char *body, int icon) {
    struct ws_notify n;
    memset(&n, 0, sizeof n);
    n.op = WS_NOTIFY;
    n.icon = icon;
    snprintf(n.title, sizeof n.title, "%s", title);
    snprintf(n.body, sizeof n.body, "%s", body);
    return ws_send(&n, sizeof n);
}

int clip_set(const char *text, int len) {
    struct ws_clip c;
    memset(&c, 0, sizeof c);
    c.op = WS_CLIP_SET;
    if (len < 0) len = (int)strlen(text);
    if (len >= WS_CLIP_MAX) len = WS_CLIP_MAX - 1;
    c.len = len;
    memcpy(c.text, text, (size_t)len);
    return ws_send(&c, 8 + len + 1);
}

int clip_get(char *out, int maxlen) {
    if (!out || maxlen <= 0) return 0;
    struct ws_clip q = {WS_CLIP_GET, 0, ""};
    struct ws_clip r;
    memset(&r, 0, sizeof r);
    if (ws_call(&q, 8, WS_CLIP_R, &r, sizeof r) < 0) { out[0] = '\0'; return -E_NOSYS; }
    int n = r.len;
    if (n < 0) n = 0;
    if (n >= maxlen) n = maxlen - 1;
    memcpy(out, r.text, (size_t)n);
    out[n] = '\0';
    return n;
}
