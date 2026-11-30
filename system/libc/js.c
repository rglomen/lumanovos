/* =============================================================================
 *  LumanovJS cekirdegi: bellek alani, dizgiler, nesneler, sozcuk cozucu,
 *  ayristirici (AST) ve agac yuruten yorumlayici.
 * ============================================================================= */
#include "js_int.h"

/* ================================================================ bellek */
void *ja(js_t *J, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (J->aused + n > J->asz) {
        if (!J->abort) { J->abort = 1; J->flow = F_THROW; J->exc = UNDEF; }
        static char dummy[4096] __attribute__((aligned(16)));
        if (n > sizeof dummy) return 0;
        memset(dummy, 0, n);
        return dummy;                               /* cagiran cokmesin; betik zaten durduruluyor */
    }
    void *p = J->arena + J->aused;
    J->aused += n;
    memset(p, 0, n);
    return p;
}

static uint32_t shash(const char *s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
    return h;
}

jsstr *jstr(js_t *J, const char *s, int len) {
    if (len < 0) len = (int)strlen(s);
    jsstr *r = ja(J, sizeof(jsstr) + (size_t)len + 1);
    if (!r) return J->s_empty;
    r->len = len;
    if (len) memcpy(r->s, s, (size_t)len);
    r->s[len] = 0;
    r->hash = 0;
    return r;
}

jsstr *js_intern(js_t *J, const char *s, int len) {
    if (len < 0) len = (int)strlen(s);
    uint32_t h = shash(s, len);
    jsstr **b = &J->itab[h & 4095];
    for (jsstr *x = *b; x; x = x->inext) if (x->hash == h && x->len == len && !memcmp(x->s, s, (size_t)len)) return x;
    jsstr *r = jstr(J, s, len);
    if (r == J->s_empty && len) return r;
    r->hash = h;
    r->inext = *b;
    *b = r;
    return r;
}


jsstr *jstr_cat(js_t *J, jsstr *a, jsstr *b) {
    if (!a->len) return b;
    if (!b->len) return a;
    jsstr *r = ja(J, sizeof(jsstr) + (size_t)a->len + (size_t)b->len + 1);
    if (!r) return a;
    r->len = a->len + b->len;
    memcpy(r->s, a->s, (size_t)a->len);
    memcpy(r->s + a->len, b->s, (size_t)b->len);
    r->s[r->len] = 0;
    return r;
}

jsval jsv_s(jsstr *s) { jsval v; v.t = JS_STR; v.u.s = s; return v; }

jsobj *jnew(js_t *J, int kind, jsobj *proto) {
    jsobj *o = ja(J, sizeof(jsobj));
    o->kind = (uint8_t)kind;
    o->proto = proto;
    o->extensible = 1;
    return o;
}

/* ================================================================ ozellikler */
struct prop *jfind(jsobj *o, jsstr *k) {
    for (int i = 0; i < o->np; i++) if (o->p[i].k == k) return &o->p[i];
    return 0;
}

struct prop *jfind_chain(jsobj *o, jsstr *k) {
    for (int d = 0; o && d < 64; o = o->proto, d++) { struct prop *p = jfind(o, k); if (p) return p; }
    return 0;
}

static struct prop *padd(js_t *J, jsobj *o, jsstr *k) {
    if (o->np == o->pcap) {
        int nc = o->pcap ? o->pcap * 2 : 4;
        struct prop *np = ja(J, sizeof(struct prop) * (size_t)nc);
        if (o->np) memcpy(np, o->p, sizeof(struct prop) * (size_t)o->np);
        o->p = np;
        o->pcap = nc;
    }
    struct prop *p = &o->p[o->np++];
    p->k = k;
    p->v = UNDEF;
    p->get = p->set = 0;
    p->enumerable = 1;
    return p;
}

int jarr_index(jsstr *k) {
    if (!k->len || k->len > 9) return -1;
    if (k->len > 1 && k->s[0] == '0') return -1;
    int v = 0;
    for (int i = 0; i < k->len; i++) { if (k->s[i] < '0' || k->s[i] > '9') return -1; v = v * 10 + (k->s[i] - '0'); }
    return v;
}

void jarr_set(js_t *J, jsobj *a, int i, jsval v) {
    if (i < 0 || i > (1 << 24)) return;
    if (i >= a->acap) {
        int nc = a->acap ? a->acap * 2 : 8;
        while (nc <= i) nc *= 2;
        jsval *na = ja(J, sizeof(jsval) * (size_t)nc);
        if (a->alen) memcpy(na, a->arr, sizeof(jsval) * (size_t)a->alen);
        a->arr = na;
        a->acap = nc;
    }
    for (int k = a->alen; k < i; k++) a->arr[k] = UNDEF;
    a->arr[i] = v;
    if (i >= a->alen) a->alen = i + 1;
}

jsstr *jkey(js_t *J, jsval v) {
    if (v.t == JS_STR) return js_intern(J, v.u.s->s, v.u.s->len);
    if (v.t == JS_NUM) {
        double d = v.u.n;
        if (d >= 0 && d < 1e9 && d == (double)(long)d) {
            char b[16];
            int n = snprintf(b, sizeof b, "%ld", (long)d);
            return js_intern(J, b, n);
        }
    }
    jsstr *s = js_tostr(J, v);
    return js_intern(J, s->s, s->len);
}

static jsval utf8_char_at(js_t *J, jsstr *s, int idx);
static int utf8_len(jsstr *s);

static jsval getter_call(js_t *J, struct prop *p, jsval self) {
    if (p->get) return jcall(J, jo(p->get), self, 0, 0);
    if (p->set) return UNDEF;
    return p->v;
}

static jsval jget_obj(js_t *J, jsobj *o, jsstr *k, jsval self) {
    if (o->hc && o->hc->get) { jsval out; if (o->hc->get(J, o, k, &out)) return out; }
    if (o->kind == O_ARR) {
        if (k == J->s_length) return jn(o->alen);
        int i = jarr_index(k);
        if (i >= 0) return i < o->alen ? o->arr[i] : UNDEF;
    }
    if (o->kind == O_FUNC || o->kind == O_NATIVE || o->kind == O_BOUND) {
        if (k == J->s_prototype && !jfind(o, k) && o->kind == O_FUNC && !(o->fn->flags & (FN_ARROW | FN_METHOD))) {
            jsobj *pr = jnew(J, O_OBJ, J->object_proto);
            struct prop *cp = padd(J, pr, J->s_constructor);
            cp->v = jo(o); cp->enumerable = 0;
            struct prop *pp = padd(J, o, J->s_prototype);
            pp->v = jo(pr); pp->enumerable = 0;
            return jo(pr);
        }
        if (k == J->s_length && !jfind(o, k)) return jn(o->kind == O_FUNC ? o->fn->n : o->nargs);
        if (k == J->s_name && !jfind(o, k)) return jsv_s(o->kind == O_FUNC && o->fn->str ? o->fn->str : J->s_empty);
    }
    for (jsobj *x = o; x; x = x->proto) {
        struct prop *p = jfind(x, k);
        if (p) return getter_call(J, p, self);
        if (x != o && x->hc && x->hc->get) { jsval out; if (x->hc->get(J, o, k, &out)) return out; }
    }
    return UNDEF;
}

jsval jget(js_t *J, jsval v, jsstr *k) {
    switch (v.t) {
    case JS_OBJ: return jget_obj(J, v.u.o, k, v);
    case JS_STR: {
        if (k == J->s_length) return jn(utf8_len(v.u.s));
        int i = jarr_index(k);
        if (i >= 0) return utf8_char_at(J, v.u.s, i);
        struct prop *p = jfind_chain(J->string_proto, k);
        return p ? getter_call(J, p, v) : UNDEF;
    }
    case JS_NUM: { struct prop *p = jfind_chain(J->number_proto, k); return p ? getter_call(J, p, v) : UNDEF; }
    case JS_BOOL: { struct prop *p = jfind_chain(J->boolean_proto, k); return p ? getter_call(J, p, v) : UNDEF; }
    default: {
        char m[160];
        snprintf(m, sizeof m, "Cannot read properties of %s (reading '%.60s')", v.t == JS_NULL ? "null" : "undefined", k->s);
        return js_throw(J, "TypeError", m);
    }
    }
}

void jset(js_t *J, jsval ov, jsstr *k, jsval v) {
    if (ov.t != JS_OBJ) {
        if (ov.t == JS_UNDEF || ov.t == JS_NULL) {
            char m[160];
            snprintf(m, sizeof m, "Cannot set properties of %s (setting '%.60s')", ov.t == JS_NULL ? "null" : "undefined", k->s);
            js_throw(J, "TypeError", m);
        }
        return;
    }
    jsobj *o = ov.u.o;
    if (o->hc && o->hc->set && o->hc->set(J, o, k, v)) return;
    if (o->kind == O_ARR) {
        int i = jarr_index(k);
        if (i >= 0) { jarr_set(J, o, i, v); return; }
        if (k == J->s_length) {
            int nl = (int)js_tonum(J, v);
            if (nl < 0) nl = 0;
            if (nl < o->alen) o->alen = nl;
            else if (nl > o->alen) { if (nl > 0) jarr_set(J, o, nl - 1, UNDEF); }
            return;
        }
    }
    struct prop *p = jfind(o, k);
    if (!p) {
        for (jsobj *x = o->proto; x; x = x->proto) {
            struct prop *q = jfind(x, k);
            if (q && (q->set || q->get)) { if (q->set) { jsval a = v; jcall(J, jo(q->set), ov, &a, 1); } return; }
            if (q) break;
        }
        if (!o->extensible) return;
        p = padd(J, o, k);
    } else if (p->set || p->get) {
        if (p->set) { jsval a = v; jcall(J, jo(p->set), ov, &a, 1); }
        return;
    }
    p->v = v;
}

jsval jget_idx(js_t *J, jsval obj, jsval key) {
    if (obj.t == JS_OBJ && obj.u.o->kind == O_ARR && key.t == JS_NUM && !obj.u.o->hc) {
        double d = key.u.n;
        int i = (int)d;
        if (i >= 0 && (double)i == d) return i < obj.u.o->alen ? obj.u.o->arr[i] : UNDEF;
    }
    return jget(J, obj, jkey(J, key));
}

void jset_idx(js_t *J, jsval obj, jsval key, jsval v) {
    if (obj.t == JS_OBJ && obj.u.o->kind == O_ARR && key.t == JS_NUM && !obj.u.o->hc) {
        double d = key.u.n;
        int i = (int)d;
        if (i >= 0 && (double)i == d) { jarr_set(J, obj.u.o, i, v); return; }
    }
    jset(J, obj, jkey(J, key), v);
}

int jdelete(js_t *J, jsobj *o, jsstr *k) {
    if (o->kind == O_ARR) {
        int i = jarr_index(k);
        if (i >= 0 && i < o->alen) { o->arr[i] = UNDEF; return 1; }
    }
    (void)J;
    for (int i = 0; i < o->np; i++)
        if (o->p[i].k == k) { memmove(&o->p[i], &o->p[i + 1], sizeof(struct prop) * (size_t)(o->np - i - 1)); o->np--; return 1; }
    return 1;
}

int jhas(js_t *J, jsobj *o, jsstr *k) {
    if (o->kind == O_ARR) { int i = jarr_index(k); if (i >= 0) return i < o->alen; if (k == J->s_length) return 1; }
    if (o->hc && o->hc->get) { jsval out; if (o->hc->get(J, o, k, &out)) return 1; }
    return jfind_chain(o, k) != 0;
}

/* ================================================================ sayi <-> dizgi */
double jfloor(double x) {
    if (x != x || x >= 9.2e18 || x <= -9.2e18) return x;
    long long i = (long long)x;
    double d = (double)i;
    return d > x ? d - 1 : d;
}

double jfmod(double a, double b) {
    if (b == 0 || a != a || b != b) return 0.0 / 0.0;
    if (a - a != 0) return 0.0 / 0.0;
    if (b - b != 0) return a;
    double q = a / b;
    q = q < 0 ? -jfloor(-q) : jfloor(q);
    double r = a - q * b;
    if (r != 0 && ((r < 0) != (a < 0))) r += b;
    return r;
}

double jstr2num(jsstr *s) {
    const char *p = s->s, *e = s->s + s->len;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v')) p++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r')) e--;
    if (p == e) return 0;
    int neg = 0;
    if (*p == '+' || *p == '-') { neg = *p == '-'; p++; }
    if (e - p == 8 && !memcmp(p, "Infinity", 8)) return neg ? -1.0 / 0.0 : 1.0 / 0.0;
    if (e - p > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X' || p[1] == 'b' || p[1] == 'B' || p[1] == 'o' || p[1] == 'O')) {
        int base = (p[1] | 32) == 'x' ? 16 : (p[1] | 32) == 'b' ? 2 : 8;
        double v = 0;
        for (p += 2; p < e; p++) {
            int d = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10 : 99;
            if (d >= base) return 0.0 / 0.0;
            v = v * base + d;
        }
        return neg ? -v : v;
    }
    long double m = 0;
    int ex = 0, digits = 0;
    while (p < e && *p >= '0' && *p <= '9') { m = m * 10 + (*p++ - '0'); digits++; }
    if (p < e && *p == '.') { p++; while (p < e && *p >= '0' && *p <= '9') { m = m * 10 + (*p++ - '0'); ex--; digits++; } }
    if (!digits) return 0.0 / 0.0;
    if (p < e && (*p == 'e' || *p == 'E')) {
        p++;
        int en = 0, eneg = 0;
        if (p < e && (*p == '+' || *p == '-')) { eneg = *p == '-'; p++; }
        if (p == e) return 0.0 / 0.0;
        while (p < e && *p >= '0' && *p <= '9') { en = en * 10 + (*p++ - '0'); if (en > 9999) en = 9999; }
        ex += eneg ? -en : en;
    }
    if (p != e) return 0.0 / 0.0;
    long double pw = 1, b = 10;
    int ae = ex < 0 ? -ex : ex;
    while (ae) { if (ae & 1) pw *= b; b *= b; ae >>= 1; }
    m = ex < 0 ? m / pw : m * pw;
    return neg ? -(double)m : (double)m;
}

/* yuvarlanmis anlamli basamaklar: d = 0.digits * 10^exp10 */
static int digits_of(double d, int prec, char *out, int *exp10) {
    long double x = d;
    int e = 0;
    if (x == 0) { out[0] = '0'; *exp10 = 1; return 1; }
    while (x >= 1e16L) { x /= 1e16L; e += 16; }
    while (x >= 10) { x /= 10; e++; }
    while (x < 1e-16L) { x *= 1e16L; e -= 16; }
    while (x < 1) { x *= 10; e--; }
    /* x in [1,10) */
    char buf[24];
    int n = 0;
    for (int i = 0; i < prec + 1 && n < 22; i++) { int dg = (int)x; if (dg > 9) dg = 9; buf[n++] = (char)('0' + dg); x = (x - dg) * 10; }
    /* yuvarla */
    if (buf[prec] >= '5') {
        int i = prec - 1;
        while (i >= 0 && buf[i] == '9') { buf[i] = '0'; i--; }
        if (i >= 0) buf[i]++;
        else { memmove(buf + 1, buf, (size_t)prec); buf[0] = '1'; e++; }
    }
    n = prec;
    while (n > 1 && buf[n - 1] == '0') n--;
    memcpy(out, buf, (size_t)n);
    *exp10 = e + 1;
    return n;
}

static int fmt_num(double d, char *out) {
    if (d != d) return (int)(strcpy(out, "NaN"), 3);
    if (d == 1.0 / 0.0) return (int)(strcpy(out, "Infinity"), 8);
    if (d == -1.0 / 0.0) return (int)(strcpy(out, "-Infinity"), 9);
    if (d == 0) return (int)(strcpy(out, "0"), 1);
    int o = 0;
    if (d < 0) { out[o++] = '-'; d = -d; }
    if (d < 1e15 && d == (double)(long long)d) return o + snprintf(out + o, 32, "%lld", (long long)d);
    char dg[24];
    int e10 = 0, n = 0;
    for (int prec = 15; prec <= 17; prec++) {
        n = digits_of(d, prec, dg, &e10);
        /* geri okuma ayni mi */
        char tmp[40];
        int k = 0;
        tmp[k++] = '0'; tmp[k++] = '.';
        memcpy(tmp + k, dg, (size_t)n); k += n;
        k += snprintf(tmp + k, 8, "e%d", e10);
        jsstr *s = (jsstr *)__builtin_alloca(sizeof(jsstr) + (size_t)k + 1);
        s->len = k; memcpy(s->s, tmp, (size_t)k); s->s[k] = 0;
        if (jstr2num(s) == d) break;
    }
    if (e10 > 21 || e10 < -5) {
        out[o++] = dg[0];
        if (n > 1) { out[o++] = '.'; memcpy(out + o, dg + 1, (size_t)n - 1); o += n - 1; }
        o += snprintf(out + o, 8, "e%c%d", e10 - 1 >= 0 ? '+' : '-', e10 - 1 >= 0 ? e10 - 1 : 1 - e10);
    } else if (e10 <= 0) {
        out[o++] = '0'; out[o++] = '.';
        for (int i = 0; i < -e10; i++) out[o++] = '0';
        memcpy(out + o, dg, (size_t)n); o += n;
    } else {
        for (int i = 0; i < e10; i++) out[o++] = i < n ? dg[i] : '0';
        if (n > e10) { out[o++] = '.'; memcpy(out + o, dg + e10, (size_t)(n - e10)); o += n - e10; }
    }
    out[o] = 0;
    return o;
}

jsstr *jnum2str(js_t *J, double d) {
    char b[48];
    int n = fmt_num(d, b);
    return jstr(J, b, n);
}

/* ================================================================ donusumler */
const char *jtypeof(jsval v) {
    switch (v.t) {
    case JS_UNDEF: return "undefined";
    case JS_NULL: return "object";
    case JS_BOOL: return "boolean";
    case JS_NUM: return "number";
    case JS_STR: return "string";
    default: return isfn(v) ? "function" : "object";
    }
}

int js_truthy(jsval v) {
    switch (v.t) {
    case JS_UNDEF: case JS_NULL: return 0;
    case JS_BOOL: return v.u.b;
    case JS_NUM: return v.u.n == v.u.n && v.u.n != 0;
    case JS_STR: return v.u.s->len > 0;
    default: return 1;
    }
}

jsval jtoprim(js_t *J, jsval v, int hint_num) {
    if (v.t != JS_OBJ) return v;
    jsobj *o = v.u.o;
    if (o->kind == O_DATE && !hint_num) {
        jsval f = jget(J, v, J->s_toString);
        if (isfn(f)) { jsval r = jcall(J, f, v, 0, 0); if (r.t != JS_OBJ) return r; }
    }
    jsstr *order[2] = { hint_num ? J->s_valueOf : J->s_toString, hint_num ? J->s_toString : J->s_valueOf };
    for (int i = 0; i < 2; i++) {
        jsval f = jget(J, v, order[i]);
        if (J->flow) return UNDEF;
        if (isfn(f)) {
            jsval r = jcall(J, f, v, 0, 0);
            if (J->flow) return UNDEF;
            if (r.t != JS_OBJ) return r;
        }
    }
    return jsv_s(js_intern(J, "[object Object]", -1));
}

double js_tonum(js_t *J, jsval v) {
    switch (v.t) {
    case JS_UNDEF: return 0.0 / 0.0;
    case JS_NULL: return 0;
    case JS_BOOL: return v.u.b;
    case JS_NUM: return v.u.n;
    case JS_STR: return jstr2num(v.u.s);
    default: { jsval p = jtoprim(J, v, 1); return p.t == JS_OBJ ? 0.0 / 0.0 : js_tonum(J, p); }
    }
}

jsstr *js_tostr(js_t *J, jsval v) {
    switch (v.t) {
    case JS_UNDEF: return J->s_undefined;
    case JS_NULL: return J->s_null;
    case JS_BOOL: return v.u.b ? J->s_true : J->s_false;
    case JS_NUM: return jnum2str(J, v.u.n);
    case JS_STR: return v.u.s;
    default: { jsval p = jtoprim(J, v, 0); return p.t == JS_OBJ ? J->s_empty : js_tostr(J, p); }
    }
}

static int str_eq(jsstr *a, jsstr *b) { return a == b || (a->len == b->len && !memcmp(a->s, b->s, (size_t)a->len)); }

int jstrict_eq(jsval a, jsval b) {
    if (a.t != b.t) return 0;
    switch (a.t) {
    case JS_UNDEF: case JS_NULL: return 1;
    case JS_BOOL: return a.u.b == b.u.b;
    case JS_NUM: return a.u.n == b.u.n;
    case JS_STR: return str_eq(a.u.s, b.u.s);
    default: return a.u.o == b.u.o;
    }
}

int jsame_value_zero(jsval a, jsval b) {
    if (a.t == JS_NUM && b.t == JS_NUM && a.u.n != a.u.n && b.u.n != b.u.n) return 1;
    return jstrict_eq(a, b);
}

int jloose_eq(js_t *J, jsval a, jsval b) {
    if (a.t == b.t) return jstrict_eq(a, b);
    int an = a.t == JS_UNDEF || a.t == JS_NULL, bn = b.t == JS_UNDEF || b.t == JS_NULL;
    if (an || bn) return an && bn;
    if (a.t == JS_OBJ) a = jtoprim(J, a, 1);
    if (b.t == JS_OBJ) b = jtoprim(J, b, 1);
    if (a.t == JS_STR && b.t == JS_STR) return str_eq(a.u.s, b.u.s);
    return js_tonum(J, a) == js_tonum(J, b);
}

/* ================================================================ UTF-8 dizgi yardimcilari */
static int utf8_len(jsstr *s) {
    int n = 0;
    for (int i = 0; i < s->len; i++) if (((uint8_t)s->s[i] & 0xC0) != 0x80) n++;
    return n;
}

static jsval utf8_char_at(js_t *J, jsstr *s, int idx) {
    int ascii = 1;
    for (int i = 0; i < s->len && ascii; i++) ascii = (uint8_t)s->s[i] < 0x80;
    if (ascii) { if (idx >= s->len) return UNDEF; return jsv_s(js_intern(J, s->s + idx, 1)); }
    int n = 0;
    for (int i = 0; i < s->len; i++) {
        if (((uint8_t)s->s[i] & 0xC0) == 0x80) continue;
        if (n == idx) { int j = i + 1; while (j < s->len && ((uint8_t)s->s[j] & 0xC0) == 0x80) j++; return jsv_s(js_intern(J, s->s + i, j - i)); }
        n++;
    }
    return UNDEF;
}

/* ================================================================ istisnalar */
static int cur_line;

jsval js_throw(js_t *J, const char *type, const char *msg) {
    if (J->flow == F_THROW) return UNDEF;
    jsval ctor = jget(J, jo(J->global), js_intern(J, type, -1));
    jsobj *e = jnew(J, O_ERROR, J->error_proto);
    if (isobj(ctor)) {
        jsval pr = jget(J, ctor, J->s_prototype);
        if (isobj(pr)) e->proto = pr.u.o;
    }
    js_setk(J, e, J->s_message, js_str(J, msg, -1));
    char st[64];
    snprintf(st, sizeof st, "    at satir %d", cur_line);
    js_setk(J, e, J->s_stack, js_str(J, st, -1));
    J->flow = F_THROW;
    J->exc = jo(e);
    return UNDEF;
}

/* ================================================================ sozcuk cozucu */
enum { TK_EOF, TK_NUM, TK_STR, TK_TMPL, TK_IDENT, TK_PUNC, TK_REGEX };
typedef struct { int t; const char *s; int len; double num; jsstr *str; int nl; int line; jsstr *flags; } Tok;

typedef struct {
    js_t *J;
    const char *src, *e, *pos;
    Tok tok;
    int line;
    int prev_val;                  /* onceki belirtec deger bitiriyor (bolme mi regex mi) */
    char err[120];
    int noin;
    int depth;
    /* fonksiyon baglami */
    struct fctx { jsstr **vars; int n, cap; int uses_args; } *fc;
    int has_lex;
} P;

static void perr(P *p, const char *m) {
    if (!p->err[0]) {
        const char *at = p->tok.s ? p->tok.s : p->pos;
        int n = 0;
        char ctx[32];
        while (at && at < p->e && n < 24 && at[n] && at[n] != '\n') { ctx[n] = at[n]; n++; }
        ctx[n] = 0;
        snprintf(p->err, sizeof p->err, "satir %d: %s [%s]", p->tok.line, m, ctx);
    }
    p->tok.t = TK_EOF;
    p->pos = p->e;
}

static int is_id_start(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || c >= 0x80; }
static int is_id(int c) { return is_id_start(c) || (c >= '0' && c <= '9'); }

static const char *puncts[] = {
    ">>>=", "...", "===", "!==", "**=", "<<=", ">>=", ">>>", "&&=", "||=", "?\?=",
    "=>", "==", "!=", "<=", ">=", "&&", "||", "??", "?.", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
    "<<", ">>", "**", "{", "}", "(", ")", "[", "]", ";", ",", "<", ">", "+", "-", "*", "/", "%", "&", "|", "^", "!",
    "~", "?", ":", "=", ".", "@", 0
};

static int append_utf8(char *o, uint32_t c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* kacis cozumlu dizgi (q: kapanis karakteri, 0 = sablon parcasi; e'ye kadar) */
static jsstr *unescape(js_t *J, const char *s, const char *e) {
    char *o = ja(J, (size_t)(e - s) + 8);
    int n = 0;
    while (s < e) {
        if (*s != '\\') { o[n++] = *s++; continue; }
        s++;
        if (s >= e) break;
        char c = *s++;
        switch (c) {
        case 'n': o[n++] = '\n'; break;
        case 't': o[n++] = '\t'; break;
        case 'r': o[n++] = '\r'; break;
        case 'b': o[n++] = '\b'; break;
        case 'f': o[n++] = '\f'; break;
        case 'v': o[n++] = '\v'; break;
        case '0': if (s < e && *s >= '0' && *s <= '9') { o[n++] = 0; } else o[n++] = 0; break;
        case '\r': if (s < e && *s == '\n') s++; break;
        case '\n': break;
        case 'x': {
            int a = s + 1 < e ? hexv(s[0]) : -1, b = s + 1 < e ? hexv(s[1]) : -1;
            if (a >= 0 && b >= 0) { n += append_utf8(o + n, (uint32_t)(a * 16 + b)); s += 2; } else o[n++] = 'x';
            break;
        }
        case 'u': {
            uint32_t cp = 0;
            if (s < e && *s == '{') {
                s++;
                while (s < e && *s != '}') { int h = hexv(*s++); if (h < 0) break; cp = cp * 16 + (uint32_t)h; }
                if (s < e) s++;
            } else {
                for (int i = 0; i < 4 && s < e; i++) { int h = hexv(*s); if (h < 0) break; cp = cp * 16 + (uint32_t)h; s++; }
                /* vekil cift */
                if (cp >= 0xD800 && cp < 0xDC00 && s + 5 < e && s[0] == '\\' && s[1] == 'u') {
                    uint32_t lo = 0;
                    int ok = 1;
                    for (int i = 0; i < 4; i++) { int h = hexv(s[2 + i]); if (h < 0) { ok = 0; break; } lo = lo * 16 + (uint32_t)h; }
                    if (ok && lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); s += 6; }
                }
            }
            n += append_utf8(o + n, cp);
            break;
        }
        default: o[n++] = c; break;
        }
    }
    jsstr *r = jstr(J, o, n);
    return r;
}

static int keyword_val(const char *s, int n) {   /* deger bitiren anahtar sozcukler */
    return (n == 4 && (!memcmp(s, "this", 4) || !memcmp(s, "true", 4) || !memcmp(s, "null", 4))) ||
           (n == 5 && (!memcmp(s, "false", 5) || !memcmp(s, "super", 5)));
}
static int is_kw(const char *s, int n) {
    static const char *kw[] = { "if", "in", "do", "for", "new", "try", "var", "let", "case", "else", "void", "with", "break", "catch",
                                "class", "const", "throw", "while", "yield", "delete", "export", "import", "return", "switch",
                                "typeof", "default", "extends", "finally", "continue", "debugger", "function", "instanceof", "await", 0 };
    for (int i = 0; kw[i]; i++) if ((int)strlen(kw[i]) == n && !memcmp(kw[i], s, (size_t)n)) return 1;
    return 0;
}

/* sablon atlama: s acilis ` sonrasi -> kapanis ` konumu */
static const char *skip_expr(const char *s, const char *e, int *lines);
static const char *skip_tmpl(const char *s, const char *e, int *lines) {
    while (s < e) {
        if (*s == '\\') { s += 2; continue; }
        if (*s == '\n') (*lines)++;
        if (*s == '`') return s;
        if (*s == '$' && s + 1 < e && s[1] == '{') { s = skip_expr(s + 2, e, lines); if (s < e) s++; continue; }
        s++;
    }
    return e;
}
/* ${ sonrasi -> eslesen } konumu */
static const char *skip_expr(const char *s, const char *e, int *lines) {
    int depth = 1;
    while (s < e) {
        char c = *s;
        if (c == '\n') (*lines)++;
        if (c == '{') depth++;
        else if (c == '}') { if (!--depth) return s; }
        else if (c == '"' || c == '\'') { s++; while (s < e && *s != c && *s != '\n') { if (*s == '\\') s++; s++; } }
        else if (c == '`') { s = skip_tmpl(s + 1, e, lines); }
        s++;
    }
    return e;
}

static void lex(P *p) {
    const char *s = p->pos, *e = p->e;
    Tok *t = &p->tok;
    t->nl = 0;
    t->str = 0;
    t->flags = 0;
again:
    while (s < e) {
        uint8_t ch = (uint8_t)*s;
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\f' || ch == '\v') s++;
        else if (ch == '\n') { t->nl = 1; p->line++; s++; }
        else if (ch == 0xC2 && s + 1 < e && (uint8_t)s[1] == 0xA0) s += 2;
        else if (ch == 0xEF && s + 2 < e && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) s += 3;
        else if (ch == 0xE2 && s + 2 < e && (uint8_t)s[1] == 0x80 && ((uint8_t)s[2] == 0xA8 || (uint8_t)s[2] == 0xA9)) { t->nl = 1; s += 3; }
        else break;
    }
    if (s + 1 < e && s[0] == '/' && s[1] == '/') { while (s < e && *s != '\n') s++; goto again; }
    if (s + 1 < e && s[0] == '/' && s[1] == '*') {
        s += 2;
        while (s + 1 < e && !(s[0] == '*' && s[1] == '/')) { if (*s == '\n') { t->nl = 1; p->line++; } s++; }
        s = s + 2 <= e ? s + 2 : e;
        goto again;
    }
    if (s + 3 < e && !memcmp(s, "<!--", 4)) { while (s < e && *s != '\n') s++; goto again; }
    if (s + 2 < e && !memcmp(s, "-->", 3) && (t->nl || s == p->src)) { while (s < e && *s != '\n') s++; goto again; }
    t->line = p->line;
    t->s = s;
    if (s >= e) { t->t = TK_EOF; t->len = 0; p->pos = s; return; }
    uint8_t c = (uint8_t)*s;
    if (is_id_start(c) || c == '\\' || (c == '#' && s + 1 < e && is_id_start((uint8_t)s[1]))) {
        const char *b = s;
        if (c == '#') s++;
        while (s < e && (is_id((uint8_t)*s) || *s == '\\')) {
            if (*s == '\\') { s++; if (s < e && *s == 'u') { s++; if (s < e && *s == '{') { while (s < e && *s != '}') s++; s++; } else s += 4; } continue; }
            if ((uint8_t)*s == 0xC2 && s + 1 < e && (uint8_t)s[1] == 0xA0) break;
            if ((uint8_t)*s == 0xE2 && s + 2 < e && (uint8_t)s[1] == 0x80 && ((uint8_t)s[2] == 0xA8 || (uint8_t)s[2] == 0xA9)) break;
            s++;
        }
        t->t = TK_IDENT;
        t->len = (int)(s - b);
        if (memchr(b, '\\', (size_t)t->len)) t->str = js_intern(p->J, unescape(p->J, b, s)->s, -1);
        else t->str = js_intern(p->J, b, t->len);
        p->prev_val = !is_kw(b, t->len) || keyword_val(b, t->len);
        p->pos = s;
        return;
    }
    if ((c >= '0' && c <= '9') || (c == '.' && s + 1 < e && s[1] >= '0' && s[1] <= '9')) {
        const char *b = s;
        double v = 0;
        if (c == '0' && s + 1 < e && ((s[1] | 32) == 'x' || (s[1] | 32) == 'o' || (s[1] | 32) == 'b')) {
            int base = (s[1] | 32) == 'x' ? 16 : (s[1] | 32) == 'o' ? 8 : 2;
            s += 2;
            while (s < e && (hexv(*s) >= 0 || *s == '_')) { if (*s != '_') v = v * base + hexv(*s); s++; }
        } else {
            char buf[64];
            int n = 0;
            int dot = 0, ex = 0;
            while (s < e) {
                char ch = *s;
                if ((ch >= '0' && ch <= '9') || ch == '_') {}
                else if (ch == '.' && !dot && !ex) dot = 1;
                else if ((ch | 32) == 'e' && !ex && s + 1 < e && ((s[1] >= '0' && s[1] <= '9') || ((s[1] == '+' || s[1] == '-') && s + 2 < e && s[2] >= '0' && s[2] <= '9'))) { ex = 1; if (n < 63) buf[n++] = ch; s++; ch = *s; }
                else break;
                if (ch != '_' && n < 63) buf[n++] = ch;
                s++;
            }
            jsstr *tmp = (jsstr *)__builtin_alloca(sizeof(jsstr) + (size_t)n + 1);
            tmp->len = n; memcpy(tmp->s, buf, (size_t)n); tmp->s[n] = 0;
            v = jstr2num(tmp);
        }
        if (s < e && *s == 'n') s++;                         /* BigInt: sayi gibi */
        t->t = TK_NUM;
        t->num = v;
        t->len = (int)(s - b);
        p->prev_val = 1;
        p->pos = s;
        return;
    }
    if (c == '"' || c == '\'') {
        const char *b = ++s;
        while (s < e && *s != (char)c) { if (*s == '\\') s++; else if (*s == '\n') break; s++; }
        t->t = TK_STR;
        t->str = unescape(p->J, b, s < e ? s : e);
        t->len = (int)(s - b);
        if (s < e) s++;
        p->prev_val = 1;
        p->pos = s;
        return;
    }
    if (c == '`') {
        const char *b = ++s;
        s = skip_tmpl(s, e, &p->line);
        t->t = TK_TMPL;
        t->s = b;
        t->len = (int)(s - b);
        if (s < e) s++;
        p->prev_val = 1;
        p->pos = s;
        return;
    }
    if (c == '/' && !p->prev_val) {                         /* duzenli ifade */
        const char *b = ++s;
        int cls = 0;
        while (s < e && *s != '\n') {
            if (*s == '\\') { s += 2; continue; }
            if (*s == '[') cls = 1;
            else if (*s == ']') cls = 0;
            else if (*s == '/' && !cls) break;
            s++;
        }
        t->t = TK_REGEX;
        t->str = jstr(p->J, b, (int)(s - b));
        if (s < e) s++;
        const char *fb = s;
        while (s < e && is_id((uint8_t)*s)) s++;
        t->flags = jstr(p->J, fb, (int)(s - fb));
        p->prev_val = 1;
        p->pos = s;
        return;
    }
    for (int i = 0; puncts[i]; i++) {
        int n = (int)strlen(puncts[i]);
        if (s + n <= e && !memcmp(s, puncts[i], (size_t)n)) {
            if (n == 2 && s[0] == '?' && s[1] == '.' && s + 2 < e && s[2] >= '0' && s[2] <= '9') continue;   /* a?.5:b */
            t->t = TK_PUNC;
            t->len = n;
            p->pos = s + n;
            p->prev_val = (n == 1 && (c == ')' || c == ']' || c == '}')) || (n == 2 && (s[0] == '+' || s[0] == '-') && s[1] == s[0]);
            return;
        }
    }
    perr(p, "beklenmeyen karakter");
}

static int is(P *p, const char *s) {
    int n = (int)strlen(s);
    return (p->tok.t == TK_PUNC || p->tok.t == TK_IDENT) && p->tok.len == n && !memcmp(p->tok.s, s, (size_t)n);
}
static int is_kwtok(P *p, const char *s) { return p->tok.t == TK_IDENT && is(p, s); }
static void next(P *p) { lex(p); }
static int accept(P *p, const char *s) { if (is(p, s)) { next(p); return 1; } return 0; }
static void expect(P *p, const char *s) {
    if (!accept(p, s)) { char m[64]; snprintf(m, sizeof m, "'%s' bekleniyordu", s); perr(p, m); }
}
static void semicolon(P *p) {
    if (accept(p, ";")) return;
    if (is(p, "}") || p->tok.t == TK_EOF || p->tok.nl) return;
    perr(p, "';' bekleniyordu");
}

typedef struct { const char *pos; Tok tok; int line, prev_val; } LexState;
static LexState lsave(P *p) { LexState s = { p->pos, p->tok, p->line, p->prev_val }; return s; }
static void lrestore(P *p, LexState s) { p->pos = s.pos; p->tok = s.tok; p->line = s.line; p->prev_val = s.prev_val; }

/* ================================================================ ayristirici */
static N *mk(P *p, int k) { N *n = ja(p->J, sizeof(N)); n->k = (uint8_t)k; n->line = p->tok.line; return n; }

typedef struct { N **v; int n, cap; } NL;
static void nl_push(P *p, NL *l, N *x) {
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 4;
        N **nv = ja(p->J, sizeof(N *) * (size_t)nc);
        if (l->n) memcpy(nv, l->v, sizeof(N *) * (size_t)l->n);
        l->v = nv;
        l->cap = nc;
    }
    l->v[l->n++] = x;
}

static N *expr(P *p);
static N *assign(P *p);
static N *stmt(P *p);
static N *func_rest(P *p, jsstr *name, int flags);
static N *binding(P *p);
static N *class_rest(P *p, int decl);
static N *unary(P *p);

static void add_var(P *p, jsstr *name) {
    struct fctx *f = p->fc;
    if (!f) return;
    for (int i = 0; i < f->n; i++) if (f->vars[i] == name) return;
    if (f->n == f->cap) {
        int nc = f->cap ? f->cap * 2 : 8;
        jsstr **nv = ja(p->J, sizeof(jsstr *) * (size_t)nc);
        if (f->n) memcpy(nv, f->vars, sizeof(jsstr *) * (size_t)f->n);
        f->vars = nv;
        f->cap = nc;
    }
    f->vars[f->n++] = name;
}

static void pattern_vars(P *p, N *n) {
    if (!n) return;
    switch (n->k) {
    case N_IDENT: add_var(p, n->str); break;
    case N_PAT_DEF: case N_PAT_REST: pattern_vars(p, n->a); break;
    case N_ASSIGN: pattern_vars(p, n->a); break;
    case N_ARRAY: for (int i = 0; i < n->n; i++) pattern_vars(p, n->list[i]); break;
    case N_OBJECT: for (int i = 0; i < n->n; i++) pattern_vars(p, n->list[i]->k == N_PROP ? n->list[i]->b : n->list[i]); break;
    case N_SPREAD: pattern_vars(p, n->a); break;
    }
}

static jsstr *prop_name(P *p, int *computed, N **cexpr) {
    *computed = 0;
    if (p->tok.t == TK_IDENT || p->tok.t == TK_STR) { jsstr *s = p->tok.t == TK_STR ? js_intern(p->J, p->tok.str->s, p->tok.str->len) : p->tok.str; next(p); return s; }
    if (p->tok.t == TK_NUM) { jsstr *s = jnum2str(p->J, p->tok.num); next(p); return js_intern(p->J, s->s, s->len); }
    if (accept(p, "[")) { *computed = 1; *cexpr = assign(p); expect(p, "]"); return 0; }
    perr(p, "ozellik adi bekleniyordu");
    return p->J->s_empty;
}

/* sablon metni: parcalar list'te (N_STR, ifade, N_STR, ...) */
static N *template_node(P *p, const char *s, int len) {
    N *t = mk(p, N_TMPL);
    NL l = {0};
    const char *e = s + len, *b = s;
    while (s < e) {
        if (*s == '\\') { s += 2; continue; }
        if (*s == '$' && s + 1 < e && s[1] == '{') {
            N *str = mk(p, N_STR);
            str->str = unescape(p->J, b, s);
            nl_push(p, &l, str);
            s += 2;
            const char *xb = s;
            int dummy = 0;
            s = skip_expr(s, e, &dummy);
            P sub = *p;
            sub.pos = xb;
            sub.e = s;
            sub.prev_val = 0;
            sub.err[0] = 0;
            next(&sub);
            N *x = expr(&sub);
            if (sub.err[0]) { snprintf(p->err, sizeof p->err, "%s", sub.err); return t; }
            p->line = p->line;
            nl_push(p, &l, x);
            if (s < e) s++;
            b = s;
            continue;
        }
        s++;
    }
    N *str = mk(p, N_STR);
    str->str = unescape(p->J, b, e);
    nl_push(p, &l, str);
    t->list = l.v;
    t->n = l.n;
    return t;
}

static N *arrow_body(P *p, N *fn) {
    struct fctx fc = {0}, *old = p->fc;
    p->fc = &fc;
    if (is(p, "{")) {
        next(p);
        NL l = {0};
        int ol = p->has_lex;
        p->has_lex = 0;
        while (!is(p, "}") && p->tok.t != TK_EOF && !p->err[0]) nl_push(p, &l, stmt(p));
        expect(p, "}");
        N *b = mk(p, N_BLOCK);
        b->list = l.v; b->n = l.n; b->has_lex = (uint8_t)p->has_lex;
        p->has_lex = ol;
        fn->b = b;
    } else {
        int oni = p->noin;
        p->noin = 0;
        fn->c = assign(p);
        p->noin = oni;
    }
    for (int i = 0; i < fn->n; i++) pattern_vars(p, fn->list[i]);
    fn->vars = fc.vars; fn->nvars = fc.n; fn->uses_args = (uint8_t)fc.uses_args;
    if (fc.uses_args && old) old->uses_args = 1;
    p->fc = old;
    return fn;
}

static N *params(P *p, N *fn) {
    NL l = {0};
    expect(p, "(");
    while (!is(p, ")") && !p->err[0]) {
        if (accept(p, "...")) { N *r = mk(p, N_PAT_REST); r->a = binding(p); nl_push(p, &l, r); }
        else {
            N *b = binding(p);
            if (accept(p, "=")) { N *d = mk(p, N_PAT_DEF); d->a = b; d->b = assign(p); b = d; }
            nl_push(p, &l, b);
        }
        if (!accept(p, ",")) break;
    }
    expect(p, ")");
    fn->list = l.v;
    fn->n = l.n;
    return fn;
}

static N *primary(P *p) {
    js_t *J = p->J;
    Tok t = p->tok;
    if (++p->depth > 400) { perr(p, "ic ice cok derin"); return mk(p, N_UNDEF); }
    N *n = 0;
    switch (t.t) {
    case TK_NUM: n = mk(p, N_NUM); n->num = t.num; next(p); break;
    case TK_STR: n = mk(p, N_STR); n->str = t.str; next(p); break;
    case TK_TMPL: n = template_node(p, t.s, t.len); next(p); break;
    case TK_REGEX: n = mk(p, N_REGEX); n->str = t.str; n->a = mk(p, N_STR); n->a->str = t.flags; next(p); break;
    case TK_IDENT: {
        jsstr *s = t.str;
        if (is(p, "function")) { next(p); int fl = accept(p, "*") ? FN_GEN : 0; jsstr *nm = 0; if (p->tok.t == TK_IDENT && !is(p, "(")) { nm = p->tok.str; next(p); } n = func_rest(p, nm, fl); break; }
        if (is(p, "async")) {
            LexState ls = lsave(p);
            next(p);
            if (!p->tok.nl && is(p, "function")) { next(p); int fl = FN_ASYNC | (accept(p, "*") ? FN_GEN : 0); jsstr *nm = 0; if (p->tok.t == TK_IDENT && !is(p, "(")) { nm = p->tok.str; next(p); } n = func_rest(p, nm, fl); break; }
            if (!p->tok.nl && p->tok.t == TK_IDENT && !is(p, "in") && !is(p, "of") && !is(p, "instanceof")) {   /* async x => */
                N *fn = mk(p, N_FUNC);
                fn->flags = FN_ARROW | FN_ASYNC;
                N *id = mk(p, N_IDENT); id->str = p->tok.str;
                next(p);
                if (!accept(p, "=>")) { lrestore(p, ls); goto plain_ident; }
                fn->list = ja(J, sizeof(N *)); fn->list[0] = id; fn->n = 1;
                n = arrow_body(p, fn);
                break;
            }
            if (!p->tok.nl && is(p, "(")) {                   /* async (..) => */
                LexState l2 = lsave(p);
                int d = 0;
                do { if (is(p, "(")) d++; else if (is(p, ")")) d--; next(p); } while (d > 0 && p->tok.t != TK_EOF);
                if (is(p, "=>")) {
                    lrestore(p, l2);
                    N *fn = mk(p, N_FUNC);
                    fn->flags = FN_ARROW | FN_ASYNC;
                    params(p, fn);
                    expect(p, "=>");
                    n = arrow_body(p, fn);
                    break;
                }
            }
            lrestore(p, ls);
        }
        if (is(p, "class")) { next(p); n = class_rest(p, 0); break; }
        if (is(p, "this")) { next(p); n = mk(p, N_THIS); break; }
        if (is(p, "super")) { next(p); n = mk(p, N_SUPER); break; }
        if (is(p, "true")) { next(p); n = mk(p, N_TRUE); break; }
        if (is(p, "false")) { next(p); n = mk(p, N_FALSE); break; }
        if (is(p, "null")) { next(p); n = mk(p, N_NULL); break; }
        if (is(p, "new")) {
            next(p);
            if (accept(p, ".")) { next(p); n = mk(p, N_UNDEF); break; }   /* new.target */
            N *c = primary(p);
            /* uye zinciri (cagri haric) */
            for (;;) {
                if (accept(p, ".")) { N *m = mk(p, N_MEMBER); m->a = c; m->str = p->tok.str ? p->tok.str : js_intern(J, p->tok.s, p->tok.len); next(p); c = m; }
                else if (accept(p, "[")) { N *m = mk(p, N_INDEX); m->a = c; m->b = expr(p); expect(p, "]"); c = m; }
                else break;
            }
            n = mk(p, N_NEW);
            n->a = c;
            NL l = {0};
            if (accept(p, "(")) {
                while (!is(p, ")") && !p->err[0]) {
                    if (accept(p, "...")) { N *sp = mk(p, N_SPREAD); sp->a = assign(p); nl_push(p, &l, sp); }
                    else nl_push(p, &l, assign(p));
                    if (!accept(p, ",")) break;
                }
                expect(p, ")");
            }
            n->list = l.v; n->n = l.n;
            break;
        }
    plain_ident:
        if (is_kw(t.s, t.len) && !is(p, "let") && !is(p, "yield") && !is(p, "await")) { perr(p, "beklenmeyen anahtar sozcuk"); return mk(p, N_UNDEF); }
        next(p);
        if (is(p, "=>") && !p->tok.nl) {
            next(p);
            N *fn = mk(p, N_FUNC);
            fn->flags = FN_ARROW;
            N *id = mk(p, N_IDENT); id->str = s;
            fn->list = ja(J, sizeof(N *)); fn->list[0] = id; fn->n = 1;
            n = arrow_body(p, fn);
            break;
        }
        n = mk(p, N_IDENT);
        n->str = s;
        if (s == J->s_arguments && p->fc) p->fc->uses_args = 1;
        break;
    }
    case TK_PUNC:
        if (is(p, "(")) {
            LexState ls = lsave(p);
            int d = 0;
            do { if (is(p, "(")) d++; else if (is(p, ")")) d--; next(p); } while (d > 0 && p->tok.t != TK_EOF && !p->err[0]);
            int arrow = is(p, "=>");
            lrestore(p, ls);
            if (arrow) {
                N *fn = mk(p, N_FUNC);
                fn->flags = FN_ARROW;
                params(p, fn);
                expect(p, "=>");
                n = arrow_body(p, fn);
                break;
            }
            next(p);
            int oni = p->noin;
            p->noin = 0;
            n = expr(p);
            p->noin = oni;
            expect(p, ")");
            break;
        }
        if (is(p, "[")) {
            next(p);
            int oni2 = p->noin;
            p->noin = 0;
            n = mk(p, N_ARRAY);
            NL l = {0};
            while (!is(p, "]") && !p->err[0]) {
                if (is(p, ",")) { next(p); nl_push(p, &l, mk(p, N_HOLE)); continue; }
                if (accept(p, "...")) { N *sp = mk(p, N_SPREAD); sp->a = assign(p); nl_push(p, &l, sp); }
                else nl_push(p, &l, assign(p));
                if (!accept(p, ",")) break;
            }
            expect(p, "]");
            n->list = l.v; n->n = l.n;
            p->noin = oni2;
            break;
        }
        if (is(p, "{")) {
            next(p);
            int oni3 = p->noin;
            p->noin = 0;
            n = mk(p, N_OBJECT);
            NL l = {0};
            while (!is(p, "}") && !p->err[0]) {
                if (accept(p, "...")) { N *sp = mk(p, N_SPREAD); sp->a = assign(p); nl_push(p, &l, sp); if (!accept(p, ",")) break; continue; }
                int kind = N_PROP, fl = 0;
                if ((is(p, "get") || is(p, "set") || is(p, "async")) && p->tok.t == TK_IDENT) {
                    LexState ls = lsave(p);
                    int which = is(p, "get") ? 1 : is(p, "set") ? 2 : 3;
                    next(p);
                    if (!is(p, ",") && !is(p, ":") && !is(p, "(") && !is(p, "}") && !is(p, "=")) { kind = which == 1 ? N_GETTER : which == 2 ? N_SETTER : N_PROP; if (which == 3) fl = FN_ASYNC; }
                    else lrestore(p, ls);
                }
                if (accept(p, "*")) fl |= FN_GEN;
                int comp;
                N *cx = 0;
                Tok kt = p->tok;
                jsstr *key = prop_name(p, &comp, &cx);
                N *pr = mk(p, kind);
                pr->str = key;
                pr->a = cx;
                if (kind != N_PROP || is(p, "(")) {
                    pr->b = func_rest(p, key, fl | FN_METHOD);
                } else if (accept(p, ":")) {
                    pr->b = assign(p);
                } else {                                      /* kisaltma: { a } / { a = 1 } */
                    if (kt.t != TK_IDENT) perr(p, "':' bekleniyordu");
                    N *id = mk(p, N_IDENT); id->str = key;
                    if (key == J->s_arguments && p->fc) p->fc->uses_args = 1;
                    if (accept(p, "=")) { N *as = mk(p, N_ASSIGN); as->a = id; as->b = assign(p); pr->b = as; }
                    else pr->b = id;
                }
                nl_push(p, &l, pr);
                if (!accept(p, ",")) break;
            }
            expect(p, "}");
            n->list = l.v; n->n = l.n;
            p->noin = oni3;
            break;
        }
        /* fallthrough */
    default:
        perr(p, t.t == TK_EOF ? "beklenmeyen dosya sonu" : "beklenmeyen belirtec");
        n = mk(p, N_UNDEF);
    }
    p->depth--;
    return n;
}

static N *call_args(P *p, N *callee, int kind) {
    int oni = p->noin;
    p->noin = 0;
    N *c = mk(p, kind);
    c->a = callee;
    NL l = {0};
    while (!is(p, ")") && !p->err[0]) {
        if (accept(p, "...")) { N *sp = mk(p, N_SPREAD); sp->a = assign(p); nl_push(p, &l, sp); }
        else nl_push(p, &l, assign(p));
        if (!accept(p, ",")) break;
    }
    expect(p, ")");
    c->list = l.v; c->n = l.n;
    p->noin = oni;
    return c;
}

static N *postfix_chain(P *p) {
    N *n = primary(p);
    int opt = 0;
    while (!p->err[0]) {
        if (is(p, ".")) {
            next(p);
            if (p->tok.t != TK_IDENT) { perr(p, "ozellik adi bekleniyordu"); break; }
            N *m = mk(p, N_MEMBER); m->a = n; m->str = p->tok.str; next(p); n = m;
        } else if (is(p, "?.")) {
            next(p);
            opt = 1;
            N *m;
            if (accept(p, "(")) { m = call_args(p, n, N_CALL); }
            else if (accept(p, "[")) { m = mk(p, N_INDEX); m->a = n; m->b = expr(p); expect(p, "]"); }
            else { m = mk(p, N_MEMBER); m->a = n; m->str = p->tok.str ? p->tok.str : js_intern(p->J, p->tok.s, p->tok.len); next(p); }
            m->flags = 1;                                    /* bos ise kisa devre */
            n = m;
        } else if (is(p, "[")) {
            next(p);
            int oni = p->noin; p->noin = 0;
            N *m = mk(p, N_INDEX); m->a = n; m->b = expr(p);
            p->noin = oni;
            expect(p, "]");
            n = m;
        } else if (is(p, "(")) {
            next(p);
            n = call_args(p, n, N_CALL);
        } else if (p->tok.t == TK_TMPL) {
            N *tg = mk(p, N_TAGGED);
            tg->a = n;
            tg->b = template_node(p, p->tok.s, p->tok.len);
            next(p);
            n = tg;
        } else break;
    }
    if (opt) { N *w = mk(p, N_OPTCHAIN); w->a = n; n = w; }
    return n;
}

static N *unary(P *p) {
    if (p->tok.t == TK_PUNC) {
        int op = is(p, "!") ? OP_NOT : is(p, "-") ? OP_NEG : is(p, "+") ? OP_POS : is(p, "~") ? OP_BNOT : 0;
        if (op) { next(p); N *n = mk(p, N_UNARY); n->op = (uint8_t)op; n->a = unary(p); return n; }
        if (is(p, "++") || is(p, "--")) { int inc = is(p, "++"); next(p); N *n = mk(p, inc ? N_PREINC : N_PREDEC); n->a = unary(p); return n; }
    } else if (p->tok.t == TK_IDENT) {
        if (is(p, "typeof")) { next(p); N *n = mk(p, N_TYPEOF); n->a = unary(p); return n; }
        if (is(p, "void")) { next(p); N *n = mk(p, N_VOID); n->a = unary(p); return n; }
        if (is(p, "delete")) { next(p); N *n = mk(p, N_DELETE); n->a = unary(p); return n; }
        if (is(p, "await")) {
            LexState ls = lsave(p);
            next(p);
            if (!is(p, ")") && !is(p, ";") && !is(p, ",") && !is(p, "=") && !is(p, "]") && !is(p, "}") && !is(p, ".") && !is(p, "=>")) {
                N *n = mk(p, N_AWAIT); n->a = unary(p); return n;
            }
            lrestore(p, ls);
        }
    }
    N *n = postfix_chain(p);
    if (!p->tok.nl && (is(p, "++") || is(p, "--"))) { N *m = mk(p, is(p, "++") ? N_POSTINC : N_POSTDEC); m->a = n; next(p); return m; }
    return n;
}

static int binprec(P *p, int *op) {
    if (p->tok.t == TK_IDENT) {
        if (is(p, "instanceof")) { *op = OP_INSTANCEOF; return 8; }
        if (is(p, "in") && !p->noin) { *op = OP_IN; return 8; }
        return 0;
    }
    if (p->tok.t != TK_PUNC) return 0;
    static const struct { const char *s; int op, pr; } t[] = {
        {"??", OP_NULLISH, 1}, {"||", OP_LOR, 2}, {"&&", OP_LAND, 3}, {"|", OP_BOR, 4}, {"^", OP_BXOR, 5}, {"&", OP_BAND, 6},
        {"===", OP_SEQ, 7}, {"!==", OP_SNE, 7}, {"==", OP_EQ, 7}, {"!=", OP_NE, 7},
        {"<=", OP_LE, 8}, {">=", OP_GE, 8}, {"<", OP_LT, 8}, {">", OP_GT, 8},
        {">>>", OP_USHR, 9}, {"<<", OP_SHL, 9}, {">>", OP_SHR, 9},
        {"+", OP_ADD, 10}, {"-", OP_SUB, 10}, {"*", OP_MUL, 11}, {"/", OP_DIV, 11}, {"%", OP_MOD, 11}, {"**", OP_EXP, 12}, {0, 0, 0}
    };
    for (int i = 0; t[i].s; i++) if ((int)strlen(t[i].s) == p->tok.len && !memcmp(t[i].s, p->tok.s, (size_t)p->tok.len)) { *op = t[i].op; return t[i].pr; }
    return 0;
}

static N *binary(P *p, int minp) {
    N *l = unary(p);
    for (;;) {
        int op, pr = binprec(p, &op);
        if (!pr || pr < minp) break;
        next(p);
        N *r = binary(p, op == OP_EXP ? pr : pr + 1);
        N *n = mk(p, op == OP_LAND ? N_AND : op == OP_LOR ? N_OR : op == OP_NULLISH ? N_NULLISH : N_BIN);
        n->op = (uint8_t)op;
        n->a = l;
        n->b = r;
        l = n;
    }
    return l;
}

static N *assign(P *p) {
    if (++p->depth > 400) { perr(p, "ic ice cok derin"); return mk(p, N_UNDEF); }
    if (is_kwtok(p, "yield")) {
        next(p);
        N *n = mk(p, N_YIELD);
        if (accept(p, "*")) n->flags = 1;
        if (!is(p, ")") && !is(p, ";") && !is(p, "}") && !is(p, ",") && !is(p, "]") && !is(p, ":") && !p->tok.nl && p->tok.t != TK_EOF) n->a = assign(p);
        p->depth--;
        return n;
    }
    N *c = binary(p, 1);
    if (accept(p, "?")) {
        int oni = p->noin; p->noin = 0;
        N *n = mk(p, N_COND);
        n->a = c;
        n->b = assign(p);
        p->noin = oni;
        expect(p, ":");
        n->c = assign(p);
        c = n;
    }
    if (p->tok.t == TK_PUNC) {
        static const struct { const char *s; int op; } t[] = {
            {"=", OP_NONE}, {"+=", OP_ADD}, {"-=", OP_SUB}, {"*=", OP_MUL}, {"/=", OP_DIV}, {"%=", OP_MOD}, {"**=", OP_EXP},
            {"<<=", OP_SHL}, {">>=", OP_SHR}, {">>>=", OP_USHR}, {"&=", OP_BAND}, {"|=", OP_BOR}, {"^=", OP_BXOR},
            {"&&=", OP_LAND}, {"||=", OP_LOR}, {"?\?=", OP_NULLISH}, {0, 0}
        };
        for (int i = 0; t[i].s; i++)
            if ((int)strlen(t[i].s) == p->tok.len && !memcmp(t[i].s, p->tok.s, (size_t)p->tok.len)) {
                next(p);
                N *n = mk(p, N_ASSIGN);
                n->op = (uint8_t)t[i].op;
                n->a = c;
                n->b = assign(p);
                p->depth--;
                return n;
            }
    }
    p->depth--;
    return c;
}

static N *expr(P *p) {
    N *n = assign(p);
    if (!is(p, ",")) return n;
    NL l = {0};
    nl_push(p, &l, n);
    while (accept(p, ",")) nl_push(p, &l, assign(p));
    N *s = mk(p, N_SEQ);
    s->list = l.v; s->n = l.n;
    return s;
}

/* baglama deseni: ad | [..] | {..} */
static N *binding(P *p) {
    if (is(p, "[") || is(p, "{")) {
        int arr = is(p, "[");
        next(p);
        N *n = mk(p, arr ? N_ARRAY : N_OBJECT);
        NL l = {0};
        while (!is(p, arr ? "]" : "}") && !p->err[0]) {
            if (arr && is(p, ",")) { next(p); nl_push(p, &l, mk(p, N_HOLE)); continue; }
            if (accept(p, "...")) { N *r = mk(p, N_PAT_REST); r->a = binding(p); nl_push(p, &l, r); }
            else if (arr) {
                N *b = binding(p);
                if (accept(p, "=")) { N *d = mk(p, N_PAT_DEF); d->a = b; d->b = assign(p); b = d; }
                nl_push(p, &l, b);
            } else {
                int comp;
                N *cx = 0;
                Tok kt = p->tok;
                jsstr *key = prop_name(p, &comp, &cx);
                N *pr = mk(p, N_PROP);
                pr->str = key;
                pr->a = cx;
                N *target;
                if (accept(p, ":")) target = binding(p);
                else { if (kt.t != TK_IDENT) perr(p, "desen hatasi"); target = mk(p, N_IDENT); target->str = key; }
                if (accept(p, "=")) { N *d = mk(p, N_PAT_DEF); d->a = target; d->b = assign(p); target = d; }
                pr->b = target;
                nl_push(p, &l, pr);
            }
            if (!accept(p, ",")) break;
        }
        expect(p, arr ? "]" : "}");
        n->list = l.v; n->n = l.n;
        return n;
    }
    if (p->tok.t != TK_IDENT) { perr(p, "ad bekleniyordu"); return mk(p, N_UNDEF); }
    N *n = mk(p, N_IDENT);
    n->str = p->tok.str;
    next(p);
    return n;
}

static N *func_rest(P *p, jsstr *name, int flags) {
    N *fn = mk(p, N_FUNC);
    fn->str = name;
    fn->flags = (uint8_t)flags;
    struct fctx fc = {0}, *old = p->fc;
    p->fc = &fc;
    params(p, fn);
    expect(p, "{");
    NL l = {0};
    int ol = p->has_lex;
    p->has_lex = 0;
    while (!is(p, "}") && p->tok.t != TK_EOF && !p->err[0]) nl_push(p, &l, stmt(p));
    expect(p, "}");
    N *b = mk(p, N_BLOCK);
    b->list = l.v; b->n = l.n; b->has_lex = (uint8_t)p->has_lex;
    p->has_lex = ol;
    fn->b = b;
    for (int i = 0; i < fn->n; i++) pattern_vars(p, fn->list[i]);
    fn->vars = fc.vars; fn->nvars = fc.n; fn->uses_args = (uint8_t)fc.uses_args;
    p->fc = old;
    return fn;
}

/* sinif: a=ust sinif, b=yapici, list=uyeler (N_PROP/N_GETTER/N_SETTER, flags FN_STATIC; alan: b ifade, c=1) */
static N *class_rest(P *p, int decl) {
    N *c = mk(p, N_CLASS);
    if (p->tok.t == TK_IDENT && !is(p, "extends") && !is(p, "{")) { c->str = p->tok.str; next(p); }
    else if (decl) perr(p, "sinif adi bekleniyordu");
    if (accept(p, "extends")) c->a = unary(p);
    expect(p, "{");
    NL l = {0};
    while (!is(p, "}") && !p->err[0]) {
        if (accept(p, ";")) continue;
        int st = 0, kind = N_PROP, fl = FN_METHOD;
        if (is(p, "static")) {
            LexState ls = lsave(p);
            next(p);
            if (is(p, "(") || is(p, "=")) lrestore(p, ls);
            else if (is(p, "{")) {                           /* statik blok: bir kez calisan yontem */
                N *fn = mk(p, N_FUNC);
                fn->flags = FN_METHOD;
                struct fctx fc = {0}, *old = p->fc; p->fc = &fc;
                next(p);
                NL bl = {0};
                while (!is(p, "}") && !p->err[0]) nl_push(p, &bl, stmt(p));
                expect(p, "}");
                N *b = mk(p, N_BLOCK); b->list = bl.v; b->n = bl.n; b->has_lex = 1;
                fn->b = b; fn->vars = fc.vars; fn->nvars = fc.n; p->fc = old;
                N *pr = mk(p, N_PROP); pr->flags = FN_STATIC | 32; pr->b = fn;
                nl_push(p, &l, pr);
                continue;
            } else st = FN_STATIC;
        }
        if ((is(p, "get") || is(p, "set") || is(p, "async")) && p->tok.t == TK_IDENT) {
            LexState ls = lsave(p);
            int which = is(p, "get") ? 1 : is(p, "set") ? 2 : 3;
            next(p);
            if (!is(p, "(") && !is(p, "=") && !is(p, ";") && !is(p, "}")) { if (which == 1) kind = N_GETTER; else if (which == 2) kind = N_SETTER; else fl |= FN_ASYNC; }
            else lrestore(p, ls);
        }
        if (accept(p, "*")) fl |= FN_GEN;
        int comp;
        N *cx = 0;
        jsstr *key = prop_name(p, &comp, &cx);
        N *pr = mk(p, kind);
        pr->str = key;
        pr->a = cx;
        pr->flags = (uint8_t)st;
        if (is(p, "(")) {
            pr->b = func_rest(p, key, fl);
            if (!st && kind == N_PROP && key && js_streq(key, "constructor")) { pr->b->flags &= (uint8_t)~FN_METHOD; c->b = pr->b; continue; }
        } else {                                             /* alan */
            pr->c = mk(p, N_TRUE);
            struct fctx fc = {0}, *old = p->fc; p->fc = &fc;
            if (accept(p, "=")) pr->b = assign(p);
            p->fc = old;
            semicolon(p);
        }
        nl_push(p, &l, pr);
    }
    expect(p, "}");
    c->list = l.v; c->n = l.n;
    return c;
}

static N *var_decl(P *p, int kind) {
    N *v = mk(p, N_VAR);
    v->flags = (uint8_t)kind;
    NL l = {0};
    do {
        N *d = mk(p, N_PAT_DEF);
        d->a = binding(p);
        if (accept(p, "=")) d->b = assign(p);
        if (kind == V_VAR) pattern_vars(p, d->a);
        nl_push(p, &l, d);
    } while (accept(p, ","));
    v->list = l.v; v->n = l.n;
    if (kind != V_VAR) p->has_lex = 1;
    return v;
}

static N *block_body(P *p) {
    N *b = mk(p, N_BLOCK);
    expect(p, "{");
    NL l = {0};
    int ol = p->has_lex;
    p->has_lex = 0;
    while (!is(p, "}") && p->tok.t != TK_EOF && !p->err[0]) nl_push(p, &l, stmt(p));
    expect(p, "}");
    b->list = l.v; b->n = l.n; b->has_lex = (uint8_t)p->has_lex;
    p->has_lex = ol;
    return b;
}

static N *stmt(P *p) {
    js_t *J = p->J;
    if (p->err[0]) return mk(p, N_EMPTY);
    if (++p->depth > 300) { perr(p, "ic ice cok derin"); return mk(p, N_EMPTY); }
    int saved_noin = p->noin;
    p->noin = 0;
    N *n = 0;
    if (p->tok.t == TK_PUNC) {
        if (is(p, "{")) { n = block_body(p); goto out; }
        if (accept(p, ";")) { n = mk(p, N_EMPTY); goto out; }
    }
    if (p->tok.t == TK_IDENT) {
        if (is(p, "var") || is(p, "const") || is(p, "let")) {
            int kind = is(p, "var") ? V_VAR : is(p, "const") ? V_CONST : V_LET;
            LexState ls = lsave(p);
            next(p);
            if (kind == V_LET && !(p->tok.t == TK_IDENT || is(p, "[") || is(p, "{"))) { lrestore(p, ls); goto exprstmt; }
            n = var_decl(p, kind);
            semicolon(p);
            goto out;
        }
        if (is(p, "function") || (is(p, "async") && ({ LexState ls = lsave(p); next(p); int f = is(p, "function") && !p->tok.nl; lrestore(p, ls); f; }))) {
            int fl = 0;
            if (accept(p, "async")) fl = FN_ASYNC;
            next(p);
            if (accept(p, "*")) fl |= FN_GEN;
            jsstr *nm = p->tok.str;
            if (p->tok.t != TK_IDENT) perr(p, "fonksiyon adi bekleniyordu");
            else next(p);
            n = mk(p, N_FUNCDECL);
            n->a = func_rest(p, nm, fl);
            n->str = nm;
            p->has_lex = 1;
            if (p->fc) add_var(p, nm);
            goto out;
        }
        if (is(p, "class")) { next(p); n = mk(p, N_CLASSDECL); n->a = class_rest(p, 1); n->str = n->a->str; p->has_lex = 1; goto out; }
        if (is(p, "if")) {
            next(p); expect(p, "(");
            n = mk(p, N_IF); n->a = expr(p); expect(p, ")");
            n->b = stmt(p);
            if (accept(p, "else")) n->c = stmt(p);
            goto out;
        }
        if (is(p, "while")) { next(p); expect(p, "("); n = mk(p, N_WHILE); n->a = expr(p); expect(p, ")"); n->b = stmt(p); goto out; }
        if (is(p, "do")) {
            next(p);
            n = mk(p, N_DOWHILE);
            n->b = stmt(p);
            if (!is(p, "while")) { perr(p, "'while' bekleniyordu"); goto out; }
            next(p); expect(p, "("); n->a = expr(p); expect(p, ")");
            accept(p, ";");
            goto out;
        }
        if (is(p, "for")) {
            next(p);
            if (is(p, "await")) next(p);
            expect(p, "(");
            N *init = 0;
            int kind = -1;
            if (is(p, "var") || is(p, "let") || is(p, "const")) {
                kind = is(p, "var") ? V_VAR : is(p, "const") ? V_CONST : V_LET;
                next(p);
                p->noin = 1;
                init = var_decl(p, kind);
                p->noin = 0;
            } else if (!is(p, ";")) { p->noin = 1; init = expr(p); p->noin = 0; }
            if (init && (is(p, "of") || is(p, "in"))) {
                int of = is(p, "of");
                next(p);
                n = mk(p, of ? N_FOROF : N_FORIN);
                n->a = init;
                n->b = of ? assign(p) : expr(p);
                expect(p, ")");
                n->c = stmt(p);
                n->flags = (uint8_t)(kind < 0 ? 255 : kind);
                goto out;
            }
            n = mk(p, N_FOR);
            n->a = init;
            n->flags = (uint8_t)(kind < 0 ? 255 : kind);
            expect(p, ";");
            if (!is(p, ";")) n->b = expr(p);
            expect(p, ";");
            if (!is(p, ")")) n->c = expr(p);
            expect(p, ")");
            n->d = stmt(p);
            goto out;
        }
        if (is(p, "return")) {
            next(p);
            n = mk(p, N_RETURN);
            if (!is(p, ";") && !is(p, "}") && !p->tok.nl && p->tok.t != TK_EOF) n->a = expr(p);
            semicolon(p);
            goto out;
        }
        if (is(p, "break") || is(p, "continue")) {
            n = mk(p, is(p, "break") ? N_BREAK : N_CONTINUE);
            next(p);
            if (p->tok.t == TK_IDENT && !p->tok.nl && !is_kw(p->tok.s, p->tok.len)) { n->str = p->tok.str; next(p); }
            semicolon(p);
            goto out;
        }
        if (is(p, "throw")) { next(p); n = mk(p, N_THROW); n->a = expr(p); semicolon(p); goto out; }
        if (is(p, "try")) {
            next(p);
            n = mk(p, N_TRY);
            n->a = block_body(p);
            if (accept(p, "catch")) {
                if (accept(p, "(")) { n->d = binding(p); expect(p, ")"); }
                n->b = block_body(p);
            }
            if (accept(p, "finally")) n->c = block_body(p);
            goto out;
        }
        if (is(p, "switch")) {
            next(p); expect(p, "(");
            n = mk(p, N_SWITCH); n->a = expr(p); expect(p, ")"); expect(p, "{");
            NL cl = {0};
            int ol = p->has_lex;
            while (!is(p, "}") && !p->err[0]) {
                N *c = mk(p, N_CASE);
                if (accept(p, "default")) c->a = 0;
                else { expect(p, "case"); c->a = expr(p); }
                expect(p, ":");
                NL sl = {0};
                while (!is(p, "case") && !is(p, "default") && !is(p, "}") && !p->err[0]) nl_push(p, &sl, stmt(p));
                c->list = sl.v; c->n = sl.n;
                nl_push(p, &cl, c);
            }
            expect(p, "}");
            n->list = cl.v; n->n = cl.n;
            n->has_lex = 1;
            p->has_lex = ol;
            goto out;
        }
        if (is(p, "import") || is(p, "export")) {
            LexState ls = lsave(p);
            next(p);
            if (!is(p, "(") && !is(p, ".")) { perr(p, "modul (import/export) desteklenmiyor"); goto out; }
            lrestore(p, ls);
        }
        if (is(p, "debugger")) { next(p); semicolon(p); n = mk(p, N_EMPTY); goto out; }
        /* etiket */
        if (!is_kw(p->tok.s, p->tok.len)) {
            LexState ls = lsave(p);
            jsstr *lab = p->tok.str;
            next(p);
            if (is(p, ":")) { next(p); n = mk(p, N_LABEL); n->str = lab; n->a = stmt(p); goto out; }
            lrestore(p, ls);
        }
    }
exprstmt:
    n = mk(p, N_EXPR);
    n->a = expr(p);
    semicolon(p);
out:
    (void)J;
    p->noin = saved_noin;
    p->depth--;
    return n;
}

static N *parse_program(js_t *J, const char *src, int len, char *err, int errmax) {
    P p;
    memset(&p, 0, sizeof p);
    p.J = J;
    p.src = p.pos = src;
    p.e = src + len;
    p.line = 1;
    struct fctx fc = {0};
    p.fc = &fc;
    next(&p);
    NL l = {0};
    while (p.tok.t != TK_EOF && !p.err[0]) nl_push(&p, &l, stmt(&p));
    if (p.err[0]) { snprintf(err, (size_t)errmax, "SyntaxError: %s", p.err); return 0; }
    N *prog = mk(&p, N_PROGRAM);
    prog->list = l.v; prog->n = l.n;
    prog->vars = fc.vars; prog->nvars = fc.n;
    prog->has_lex = 1;
    return prog;
}

/* ================================================================ kapsamlar */
static scope *new_scope(js_t *J, scope *parent, int func) {
    scope *s = ja(J, sizeof(scope));
    s->parent = parent;
    s->func = (uint8_t)func;
    return s;
}

static jsval *scope_find(scope *s, jsstr *k) {
    for (int i = 0; i < s->n; i++) if (s->names[i] == k) return &s->vals[i];
    return 0;
}

static jsval *declare(js_t *J, scope *s, jsstr *k, jsval v, int konst) {
    jsval *x = scope_find(s, k);
    if (x) { *x = v; return x; }
    if (s->n == s->cap) {
        int nc = s->cap ? s->cap * 2 : 4;
        jsstr **nn = ja(J, sizeof(jsstr *) * (size_t)nc);
        jsval *nv = ja(J, sizeof(jsval) * (size_t)nc);
        uint8_t *nk = ja(J, (size_t)nc);
        if (s->n) { memcpy(nn, s->names, sizeof(jsstr *) * (size_t)s->n); memcpy(nv, s->vals, sizeof(jsval) * (size_t)s->n); memcpy(nk, s->konst, (size_t)s->n); }
        s->names = nn; s->vals = nv; s->konst = nk; s->cap = nc;
    }
    s->names[s->n] = k;
    s->vals[s->n] = v;
    s->konst[s->n] = (uint8_t)konst;
    return &s->vals[s->n++];
}

static scope *g_top;                                  /* program kapsami (global nesne yedegi) */

static jsval *lookup(js_t *J, scope *s, jsstr *k, scope **where) {
    (void)J;
    for (; s; s = s->parent) {
        jsval *v = scope_find(s, k);
        if (v) { if (where) *where = s; return v; }
    }
    return 0;
}

static scope *func_scope(scope *s) { while (s && !s->func) s = s->parent; return s; }

/* ================================================================ yorumlayici */
static jsval ev(js_t *J, N *n, scope *s);
static void ex(js_t *J, N *n, scope *s);
static void exec_block(js_t *J, N **list, int cnt, scope *s);
static jsval make_func(js_t *J, N *fn, scope *s);
static jsval make_class(js_t *J, N *c, scope *s);

#define CK if (J->flow) return UNDEF

static jsval ident_get(js_t *J, scope *s, jsstr *k) {
    jsval *v = lookup(J, s, k, 0);
    if (v) return *v;
    struct prop *p = jfind_chain(J->global, k);
    if (p) return getter_call(J, p, jo(J->global));
    if (J->global->hc && J->global->hc->get) { jsval out; if (J->global->hc->get(J, J->global, k, &out)) return out; }
    if (k == J->s_undefined) return UNDEF;
    char m[120];
    snprintf(m, sizeof m, "%.60s is not defined", k->s);
    return js_throw(J, "ReferenceError", m);
}

static void ident_set(js_t *J, scope *s, jsstr *k, jsval v) {
    scope *w;
    jsval *x = lookup(J, s, k, &w);
    if (x) {
        int i = (int)(x - w->vals);
        if (w->konst[i]) { js_throw(J, "TypeError", "Assignment to constant variable."); return; }
        *x = v;
        return;
    }
    jset(J, jo(J->global), k, v);
}

static jsval this_of(scope *s) {
    for (; s; s = s->parent) if (s->func) return s->thisv;
    return UNDEF;
}

static void bind_pattern(js_t *J, N *pat, jsval v, scope *s, int mode);

static jsval spread_list(js_t *J, N **list, int n, scope *s, int *argc) {
    jsobj *a = jnew(J, O_ARR, J->array_proto);
    for (int i = 0; i < n; i++) {
        if (list[i]->k == N_SPREAD) {
            jsval it = ev(J, list[i]->a, s);
            CK;
            jsval arr = jiter_collect(J, it);
            CK;
            jsobj *ao = arr.u.o;
            for (int k = 0; k < ao->alen; k++) jarr_set(J, a, a->alen, ao->arr[k]);
        } else if (list[i]->k == N_HOLE) {
            jarr_set(J, a, a->alen, UNDEF);
        } else {
            jsval v = ev(J, list[i], s);
            CK;
            jarr_set(J, a, a->alen, v);
        }
    }
    *argc = a->alen;
    return jo(a);
}

static void bind_one(js_t *J, N *t, jsval v, scope *s, int mode) {
    if (t->k == N_IDENT) {
        if (mode == 1 || mode == 2 || mode == 3) declare(J, s, t->str, v, mode == 2);
        else ident_set(J, s, t->str, v);
        return;
    }
    if (t->k == N_MEMBER) { jsval o = ev(J, t->a, s); if (J->flow) return; jset(J, o, t->str, v); return; }
    if (t->k == N_INDEX) { jsval o = ev(J, t->a, s); if (J->flow) return; jsval k = ev(J, t->b, s); if (J->flow) return; jset_idx(J, o, k, v); return; }
    bind_pattern(J, t, v, s, mode);
}

/* mode: 0 atama, 1 let, 2 const, 3 parametre/var */
static void bind_pattern(js_t *J, N *pat, jsval v, scope *s, int mode) {
    if (J->flow) return;
    switch (pat->k) {
    case N_PAT_DEF:
        if (v.t == JS_UNDEF && pat->b) { v = ev(J, pat->b, s); if (J->flow) return; if (isfn(v) && v.u.o->kind == O_FUNC && !v.u.o->fn->str && pat->a->k == N_IDENT) v.u.o->fn->str = pat->a->str; }
        bind_one(J, pat->a, v, s, mode);
        return;
    case N_ASSIGN:
        if (pat->op == OP_NONE) {
            if (v.t == JS_UNDEF) { v = ev(J, pat->b, s); if (J->flow) return; }
            bind_one(J, pat->a, v, s, mode);
        }
        return;
    case N_ARRAY: {
        if (v.t == JS_UNDEF || v.t == JS_NULL) { js_throw(J, "TypeError", "undefined is not iterable"); return; }
        jsval arr = jiter_collect(J, v);
        if (J->flow) return;
        jsobj *a = arr.u.o;
        for (int i = 0; i < pat->n; i++) {
            N *e = pat->list[i];
            if (e->k == N_HOLE) continue;
            if (e->k == N_PAT_REST || e->k == N_SPREAD) {
                jsobj *r = jnew(J, O_ARR, J->array_proto);
                for (int k = i; k < a->alen; k++) jarr_set(J, r, r->alen, a->arr[k]);
                bind_one(J, e->a, jo(r), s, mode);
                return;
            }
            bind_pattern(J, e, i < a->alen ? a->arr[i] : UNDEF, s, mode);
        }
        return;
    }
    case N_OBJECT: {
        if (v.t == JS_UNDEF || v.t == JS_NULL) { js_throw(J, "TypeError", "Cannot destructure undefined"); return; }
        jsstr *used[64];
        int nu = 0;
        for (int i = 0; i < pat->n; i++) {
            N *e = pat->list[i];
            if (e->k == N_PAT_REST || e->k == N_SPREAD) {
                jsobj *r = jnew(J, O_OBJ, J->object_proto);
                if (v.t == JS_OBJ) {
                    jsobj *o = v.u.o;
                    for (int k = 0; k < o->np; k++) {
                        if (!o->p[k].enumerable) continue;
                        int skip = 0;
                        for (int u = 0; u < nu; u++) if (used[u] == o->p[k].k) skip = 1;
                        if (!skip) js_setk(J, r, o->p[k].k, getter_call(J, &o->p[k], v));
                    }
                }
                bind_one(J, e->a, jo(r), s, mode);
                return;
            }
            jsstr *k = e->str;
            if (e->a) { jsval kv = ev(J, e->a, s); if (J->flow) return; k = jkey(J, kv); }
            if (nu < 64) used[nu++] = k;
            jsval pv = jget(J, v, k);
            if (J->flow) return;
            bind_pattern(J, e->b, pv, s, mode);
        }
        return;
    }
    default:
        bind_one(J, pat, v, s, mode);
    }
}

static jsval arith(js_t *J, int op, jsval a, jsval b) {
    if (op == OP_ADD) {
        if (a.t == JS_NUM && b.t == JS_NUM) return jn(a.u.n + b.u.n);
        a = jtoprim(J, a, 0); CK;
        b = jtoprim(J, b, 0); CK;
        if (a.t == JS_STR || b.t == JS_STR) return jsv_s(jstr_cat(J, js_tostr(J, a), js_tostr(J, b)));
        return jn(js_tonum(J, a) + js_tonum(J, b));
    }
    if (op == OP_SEQ) return jb(jstrict_eq(a, b));
    if (op == OP_SNE) return jb(!jstrict_eq(a, b));
    if (op == OP_EQ) return jb(jloose_eq(J, a, b));
    if (op == OP_NE) return jb(!jloose_eq(J, a, b));
    if (op == OP_LT || op == OP_GT || op == OP_LE || op == OP_GE) {
        a = jtoprim(J, a, 1); CK;
        b = jtoprim(J, b, 1); CK;
        if (a.t == JS_STR && b.t == JS_STR) {
            int ml = a.u.s->len < b.u.s->len ? a.u.s->len : b.u.s->len;
            int c = memcmp(a.u.s->s, b.u.s->s, (size_t)ml);
            if (!c) c = a.u.s->len - b.u.s->len;
            return jb(op == OP_LT ? c < 0 : op == OP_GT ? c > 0 : op == OP_LE ? c <= 0 : c >= 0);
        }
        double x = js_tonum(J, a), y = js_tonum(J, b);
        if (x != x || y != y) return jb(0);
        return jb(op == OP_LT ? x < y : op == OP_GT ? x > y : op == OP_LE ? x <= y : x >= y);
    }
    if (op == OP_IN) {
        if (b.t != JS_OBJ) return js_throw(J, "TypeError", "Cannot use 'in' operator");
        return jb(jhas(J, b.u.o, jkey(J, a)));
    }
    if (op == OP_INSTANCEOF) return jb(jinstanceof(J, a, b));
    double x = js_tonum(J, a); CK;
    double y = js_tonum(J, b); CK;
    switch (op) {
    case OP_SUB: return jn(x - y);
    case OP_MUL: return jn(x * y);
    case OP_DIV: return jn(x / y);
    case OP_MOD: return jn(jfmod(x, y));
    case OP_EXP: {
        extern double jpow(double, double);
        return jn(jpow(x, y));
    }
    }
    int32_t ix = (x != x || x - x != 0) ? 0 : (int32_t)(int64_t)jfmod(x < 0 ? -jfloor(-x) : jfloor(x), 4294967296.0);
    int32_t iy = (y != y || y - y != 0) ? 0 : (int32_t)(int64_t)jfmod(y < 0 ? -jfloor(-y) : jfloor(y), 4294967296.0);
    switch (op) {
    case OP_SHL: return jn((double)(int32_t)((uint32_t)ix << (iy & 31)));
    case OP_SHR: return jn((double)(ix >> (iy & 31)));
    case OP_USHR: return jn((double)((uint32_t)ix >> (iy & 31)));
    case OP_BAND: return jn((double)(ix & iy));
    case OP_BOR: return jn((double)(ix | iy));
    case OP_BXOR: return jn((double)(ix ^ iy));
    }
    return UNDEF;
}

int jinstanceof(js_t *J, jsval v, jsval ctor) {
    if (!isfn(ctor)) { js_throw(J, "TypeError", "Right-hand side of 'instanceof' is not callable"); return 0; }
    if (v.t != JS_OBJ) return 0;
    if (ctor.u.o->kind == O_BOUND) ctor = jo(ctor.u.o->target);
    jsval pr = jget(J, ctor, J->s_prototype);
    if (!isobj(pr)) return 0;
    for (jsobj *o = v.u.o->proto; o; o = o->proto) if (o == pr.u.o) return 1;
    return 0;
}

/* atama hedefi icin oku-degistir-yaz */
static jsval ref_get(js_t *J, N *t, scope *s, jsval *obj, jsval *key) {
    if (t->k == N_IDENT) return ident_get(J, s, t->str);
    if (t->k == N_MEMBER) { *obj = ev(J, t->a, s); CK; *key = jsv_s(t->str); return jget(J, *obj, t->str); }
    if (t->k == N_INDEX) { *obj = ev(J, t->a, s); CK; *key = ev(J, t->b, s); CK; return jget_idx(J, *obj, *key); }
    return js_throw(J, "SyntaxError", "Invalid assignment target");
}

static void ref_set(js_t *J, N *t, scope *s, jsval obj, jsval key, jsval v) {
    if (t->k == N_IDENT) ident_set(J, s, t->str, v);
    else if (t->k == N_MEMBER) jset(J, obj, key.u.s, v);
    else if (t->k == N_INDEX) jset_idx(J, obj, key, v);
}

static int optshort;
static jsval call_func(js_t *J, jsobj *f, jsval self, jsval *args, int argc, jsobj *newtarget);

static jsval do_call(js_t *J, N *n, scope *s) {
    N *c = n->a;
    jsval self = UNDEF, fn;
    if (c->k == N_MEMBER || c->k == N_INDEX) {
        if (c->a->k == N_SUPER) {
            self = this_of(s);
            scope *fs = func_scope(s);
            jsobj *home = fs ? fs->home : 0;
            jsval base = home && home->proto ? jo(home->proto) : UNDEF;
            if (base.t == JS_UNDEF) return js_throw(J, "SyntaxError", "'super' keyword unexpected here");
            jsstr *k = c->k == N_MEMBER ? c->str : jkey(J, ev(J, c->b, s));
            CK;
            fn = jget_obj(J, base.u.o, k, self);
        } else {
            self = ev(J, c->a, s);
            CK;
            if (optshort) return UNDEF;
            if ((self.t == JS_UNDEF || self.t == JS_NULL) && c->flags) { optshort = 1; return UNDEF; }
            if (c->k == N_MEMBER) fn = jget(J, self, c->str);
            else { jsval k = ev(J, c->b, s); CK; fn = jget_idx(J, self, k); }
        }
    } else if (c->k == N_SUPER) {                            /* super(...) */
        scope *fs = func_scope(s);
        jsobj *f = fs ? fs->fnobj : 0;
        if (!f || !f->proto) return js_throw(J, "SyntaxError", "'super' keyword unexpected here");
        int argc;
        jsval arr = spread_list(J, n->list, n->n, s, &argc);
        CK;
        jsval parent = jo(f->proto);
        self = fs->thisv;
        if (isfn(parent) && parent.u.o != J->function_proto) {
            jsobj *po = parent.u.o;
            if (po->kind == O_NATIVE) {
                extern int js_constructing;
                js_constructing = 1;
                jsval r = po->native(J, self, arr.u.o->arr, argc, po->data);
                js_constructing = 0;
                if (r.t == JS_OBJ && r.u.o != self.u.o && self.t == JS_OBJ) {
                    /* yerel yapici yeni nesne dondurdu: turunu ve icini al */
                    jsobj *so = self.u.o, *ro = r.u.o;
                    jsobj *keep = so->proto;
                    *so = *ro;
                    so->proto = keep;
                }
            } else {
                extern void js_init_fields(js_t *J, jsobj *cls, jsval self);
                if (po->kind == O_FUNC) {
                    if (!po->derived) js_init_fields(J, po, self);
                    CK;
                    call_func(J, po, self, arr.u.o->arr, argc, po);
                } else jcall(J, parent, self, arr.u.o->arr, argc);
            }
        }
        CK;
        if (f->fields) { extern void js_init_fields(js_t *J, jsobj *cls, jsval self); js_init_fields(J, f, self); }
        return UNDEF;
    } else {
        fn = ev(J, c, s);
        CK;
        if (optshort) return UNDEF;
    }
    CK;
    if (n->flags && (fn.t == JS_UNDEF || fn.t == JS_NULL)) { optshort = 1; return UNDEF; }
    int argc = 0;
    jsval args[8];
    jsval *ap = args;
    int simple = n->n <= 8;
    for (int i = 0; i < n->n && simple; i++) if (n->list[i]->k == N_SPREAD) simple = 0;
    if (simple) {
        for (int i = 0; i < n->n; i++) { args[i] = ev(J, n->list[i], s); CK; }
        argc = n->n;
    } else {
        jsval arr = spread_list(J, n->list, n->n, s, &argc);
        CK;
        ap = arr.u.o->arr;
    }
    if (!isfn(fn)) {
        char m[160];
        const char *nm = c->k == N_MEMBER ? c->str->s : c->k == N_IDENT ? c->str->s : "expression";
        snprintf(m, sizeof m, "%.60s is not a function", nm);
        return js_throw(J, "TypeError", m);
    }
    /* kopya: args yigit dizisi cagrida kapsamlara baglanabilir */
    if (ap == args && argc) { jsval *h = ja(J, sizeof(jsval) * (size_t)argc); memcpy(h, args, sizeof(jsval) * (size_t)argc); ap = h; }
    return jcall(J, fn, self, ap, argc);
}

static jsval eval_object(js_t *J, N *n, scope *s) {
    jsobj *o = jnew(J, O_OBJ, J->object_proto);
    for (int i = 0; i < n->n; i++) {
        N *pr = n->list[i];
        if (pr->k == N_SPREAD) {
            jsval src = ev(J, pr->a, s);
            CK;
            if (src.t == JS_OBJ) {
                jsobj *so = src.u.o;
                if (so->kind == O_ARR) for (int k = 0; k < so->alen; k++) js_setk(J, o, jkey(J, jn(k)), so->arr[k]);
                for (int k = 0; k < so->np; k++) if (so->p[k].enumerable) js_setk(J, o, so->p[k].k, getter_call(J, &so->p[k], src));
            } else if (src.t == JS_STR) {
                jsval arr = jiter_collect(J, src);
                for (int k = 0; k < arr.u.o->alen; k++) js_setk(J, o, jkey(J, jn(k)), arr.u.o->arr[k]);
            }
            continue;
        }
        jsstr *k = pr->str;
        if (pr->a) { jsval kv = ev(J, pr->a, s); CK; k = jkey(J, kv); }
        if (k == J->s_proto && pr->k == N_PROP && !pr->a) {
            jsval v = ev(J, pr->b, s);
            CK;
            if (v.t == JS_OBJ) o->proto = v.u.o;
            else if (v.t == JS_NULL) o->proto = 0;
            continue;
        }
        if (pr->k == N_GETTER || pr->k == N_SETTER) {
            jsval f = make_func(J, pr->b, s);
            f.u.o->home = o;
            struct prop *p = jfind(o, k);
            if (!p) { p = padd(J, o, k); }
            if (pr->k == N_GETTER) p->get = f.u.o; else p->set = f.u.o;
            continue;
        }
        jsval v = ev(J, pr->b, s);
        CK;
        if (isfn(v) && v.u.o->kind == O_FUNC) {
            if (pr->b->k == N_FUNC && (pr->b->flags & FN_METHOD)) v.u.o->home = o;
            if (!v.u.o->fn->str && pr->b->k == N_FUNC) v.u.o->fn->str = k;
        }
        struct prop *p = jfind(o, k);
        if (!p) p = padd(J, o, k);
        p->v = v;
        p->get = p->set = 0;
    }
    return jo(o);
}

static jsval await_value(js_t *J, jsval v) {
    if (v.t != JS_OBJ || v.u.o->kind != O_PROMISE) {
        if (v.t == JS_OBJ) {                                 /* thenable */
            jsval th = jget(J, v, J->s_then);
            CK;
            if (isfn(th)) {
                jsobj *p = js_promise_new(J);
                extern void js_promise_fns(js_t *J, jsobj *p, jsval out[2]);
                jsval a[2];
                js_promise_fns(J, p, a);
                jcall(J, th, v, a, 2);
                CK;
                v = jo(p);
            } else return v;
        } else return v;
    }
    jsobj *p = v.u.o;
    for (int i = 0; i < 10000 && p->pstate == 0 && J->jobs; i++) js_run_jobs(J);
    if (p->pstate == 1) return p->pval;
    if (p->pstate == 2) { p->handled = 1; J->flow = F_THROW; J->exc = p->pval; return UNDEF; }
    return UNDEF;
}

static jsval ev(js_t *J, N *n, scope *s) {
    if (++J->steps > J->max_steps && !J->abort) { J->abort = 1; J->flow = F_THROW; J->exc = js_str(J, "betik zaman asimi", -1); }
    if (J->flow) return UNDEF;
    cur_line = n->line;
    switch (n->k) {
    case N_NUM: return jn(n->num);
    case N_STR: return jsv_s(n->str);
    case N_TRUE: return jb(1);
    case N_FALSE: return jb(0);
    case N_NULL: return JNULLV;
    case N_UNDEF: return UNDEF;
    case N_IDENT: return ident_get(J, s, n->str);
    case N_THIS: return this_of(s);
    case N_TMPL: {
        jsstr *r = J->s_empty;
        for (int i = 0; i < n->n; i++) {
            jsval v = ev(J, n->list[i], s);
            CK;
            r = jstr_cat(J, r, js_tostr(J, v));
            CK;
        }
        return jsv_s(r);
    }
    case N_TAGGED: {
        jsobj *strs = jnew(J, O_ARR, J->array_proto);
        jsobj *raw = jnew(J, O_ARR, J->array_proto);
        jsval args[33];
        int argc = 1;
        for (int i = 0; i < n->b->n; i++) {
            if (i % 2 == 0) { jarr_set(J, strs, strs->alen, jsv_s(n->b->list[i]->str)); jarr_set(J, raw, raw->alen, jsv_s(n->b->list[i]->str)); }
            else if (argc < 33) { args[argc++] = ev(J, n->b->list[i], s); CK; }
        }
        js_setp(J, strs, "raw", jo(raw));
        args[0] = jo(strs);
        jsval fn = ev(J, n->a, s);
        CK;
        jsval *h = ja(J, sizeof(jsval) * (size_t)argc);
        memcpy(h, args, sizeof(jsval) * (size_t)argc);
        return jcall(J, fn, UNDEF, h, argc);
    }
    case N_REGEX: return jregex_new(J, n->str, n->a->str);
    case N_ARRAY: { int c; return spread_list(J, n->list, n->n, s, &c); }
    case N_OBJECT: return eval_object(J, n, s);
    case N_FUNC: return make_func(J, n, s);
    case N_CLASS: return make_class(J, n, s);
    case N_MEMBER: {
        if (n->a->k == N_SUPER) {
            scope *fs = func_scope(s);
            jsobj *home = fs ? fs->home : 0;
            if (!home || !home->proto) return UNDEF;
            return jget_obj(J, home->proto, n->str, this_of(s));
        }
        jsval o = ev(J, n->a, s);
        CK;
        if (optshort) return UNDEF;
        if (n->flags && (o.t == JS_UNDEF || o.t == JS_NULL)) { optshort = 1; return UNDEF; }
        return jget(J, o, n->str);
    }
    case N_INDEX: {
        jsval o = ev(J, n->a, s);
        CK;
        if (optshort) return UNDEF;
        if (n->flags && (o.t == JS_UNDEF || o.t == JS_NULL)) { optshort = 1; return UNDEF; }
        jsval k = ev(J, n->b, s);
        CK;
        return jget_idx(J, o, k);
    }
    case N_OPTCHAIN: {
        int old = optshort;
        optshort = 0;
        jsval v = ev(J, n->a, s);
        optshort = old;
        return v;
    }
    case N_CALL: return do_call(J, n, s);
    case N_NEW: {
        jsval fn = ev(J, n->a, s);
        CK;
        int argc;
        jsval arr = spread_list(J, n->list, n->n, s, &argc);
        CK;
        return jconstruct(J, fn, arr.u.o->arr, argc);
    }
    case N_UNARY: {
        jsval v = ev(J, n->a, s);
        CK;
        switch (n->op) {
        case OP_NOT: return jb(!js_truthy(v));
        case OP_NEG: return jn(-js_tonum(J, v));
        case OP_POS: return jn(js_tonum(J, v));
        case OP_BNOT: return arith(J, OP_BXOR, v, jn(-1));
        }
        return UNDEF;
    }
    case N_TYPEOF: {
        if (n->a->k == N_IDENT) {
            jsval *v = lookup(J, s, n->a->str, 0);
            if (v) return jsv_s(js_intern(J, jtypeof(*v), -1));
            if (!jhas(J, J->global, n->a->str)) return jsv_s(J->s_undefined);
        }
        jsval v = ev(J, n->a, s);
        CK;
        return jsv_s(js_intern(J, jtypeof(v), -1));
    }
    case N_VOID: ev(J, n->a, s); return UNDEF;
    case N_DELETE: {
        N *t = n->a;
        if (t->k == N_MEMBER || t->k == N_INDEX) {
            jsval o = ev(J, t->a, s);
            CK;
            jsstr *k = t->k == N_MEMBER ? t->str : jkey(J, ev(J, t->b, s));
            CK;
            if (o.t == JS_OBJ) return jb(jdelete(J, o.u.o, k));
        }
        return jb(1);
    }
    case N_PREINC: case N_PREDEC: case N_POSTINC: case N_POSTDEC: {
        jsval obj = UNDEF, key = UNDEF;
        jsval old = ref_get(J, n->a, s, &obj, &key);
        CK;
        double d = js_tonum(J, old);
        CK;
        double nv = d + ((n->k == N_PREINC || n->k == N_POSTINC) ? 1 : -1);
        ref_set(J, n->a, s, obj, key, jn(nv));
        return jn(n->k == N_PREINC || n->k == N_PREDEC ? nv : d);
    }
    case N_BIN: {
        jsval a = ev(J, n->a, s);
        CK;
        jsval b = ev(J, n->b, s);
        CK;
        return arith(J, n->op, a, b);
    }
    case N_AND: { jsval a = ev(J, n->a, s); CK; return js_truthy(a) ? ev(J, n->b, s) : a; }
    case N_OR: { jsval a = ev(J, n->a, s); CK; return js_truthy(a) ? a : ev(J, n->b, s); }
    case N_NULLISH: { jsval a = ev(J, n->a, s); CK; return a.t == JS_UNDEF || a.t == JS_NULL ? ev(J, n->b, s) : a; }
    case N_COND: { jsval c = ev(J, n->a, s); CK; return ev(J, js_truthy(c) ? n->b : n->c, s); }
    case N_SEQ: { jsval v = UNDEF; for (int i = 0; i < n->n; i++) { v = ev(J, n->list[i], s); CK; } return v; }
    case N_AWAIT: { jsval v = ev(J, n->a, s); CK; return await_value(J, v); }
    case N_ASSIGN: {
        N *t = n->a;
        if (n->op == OP_NONE) {
            if (t->k == N_ARRAY || t->k == N_OBJECT) {
                jsval v = ev(J, n->b, s);
                CK;
                bind_pattern(J, t, v, s, 0);
                return v;
            }
            if (t->k == N_IDENT) {
                jsval v = ev(J, n->b, s);
                CK;
                if (isfn(v) && v.u.o->kind == O_FUNC && !v.u.o->fn->str && n->b->k == N_FUNC) v.u.o->fn->str = t->str;
                ident_set(J, s, t->str, v);
                return v;
            }
            if (t->k == N_MEMBER) {
                jsval o = ev(J, t->a, s);
                CK;
                jsval v = ev(J, n->b, s);
                CK;
                jset(J, o, t->str, v);
                return v;
            }
            if (t->k == N_INDEX) {
                jsval o = ev(J, t->a, s);
                CK;
                jsval k = ev(J, t->b, s);
                CK;
                jsval v = ev(J, n->b, s);
                CK;
                jset_idx(J, o, k, v);
                return v;
            }
            return js_throw(J, "SyntaxError", "Invalid left-hand side in assignment");
        }
        jsval obj = UNDEF, key = UNDEF;
        jsval old = ref_get(J, t, s, &obj, &key);
        CK;
        jsval v;
        if (n->op == OP_LAND) { if (!js_truthy(old)) return old; v = ev(J, n->b, s); }
        else if (n->op == OP_LOR) { if (js_truthy(old)) return old; v = ev(J, n->b, s); }
        else if (n->op == OP_NULLISH) { if (old.t != JS_UNDEF && old.t != JS_NULL) return old; v = ev(J, n->b, s); }
        else { jsval b = ev(J, n->b, s); CK; v = arith(J, n->op, old, b); }
        CK;
        ref_set(J, t, s, obj, key, v);
        return v;
    }
    case N_SUPER: return UNDEF;
    case N_YIELD: {
        scope *fs = func_scope(s);
        jsobj *g = fs ? fs->gen : 0;
        if (!g) return js_throw(J, "SyntaxError", "yield yalnizca uretec icinde");
        jsval v = n->a ? ev(J, n->a, s) : UNDEF;
        CK;
        if (n->flags) {
            jsval arr = jiter_collect(J, v);
            CK;
            for (int i = 0; i < arr.u.o->alen; i++) jarr_set(J, g, g->alen, arr.u.o->arr[i]);
        } else jarr_set(J, g, g->alen, v);
        if (g->alen > 100000) return js_throw(J, "RangeError", "uretec cok fazla deger uretti (sonsuz uretec desteklenmez)");
        return UNDEF;
    }
    default:
        return js_throw(J, "SyntaxError", "desteklenmeyen ifade");
    }
}

static jsval make_func(js_t *J, N *fn, scope *s) {
    jsobj *f = jnew(J, O_FUNC, J->function_proto);
    f->fn = fn;
    f->env = s;
    f->is_ctor = !(fn->flags & (FN_ARROW | FN_METHOD | FN_ASYNC));
    return jo(f);
}

void js_init_fields(js_t *J, jsobj *cls, jsval self) {
    N *c = cls->fields;
    if (!c || self.t != JS_OBJ) return;
    scope *fs = new_scope(J, cls->fields_env, 1);
    fs->thisv = self;
    fs->home = cls->home;
    for (int i = 0; i < c->n; i++) {
        N *pr = c->list[i];
        if (!pr->c || (pr->flags & FN_STATIC)) continue;
        jsstr *k = pr->str;
        if (pr->a) { jsval kv = ev(J, pr->a, cls->fields_env); if (J->flow) return; k = jkey(J, kv); }
        jsval v = pr->b ? ev(J, pr->b, fs) : UNDEF;
        if (J->flow) return;
        if (isfn(v) && v.u.o->kind == O_FUNC && !v.u.o->fn->str) v.u.o->fn->str = k;
        js_setk(J, self.u.o, k, v);
    }
}

static jsval make_class(js_t *J, N *c, scope *s) {
    jsval parent = UNDEF;
    if (c->a) { parent = ev(J, c->a, s); CK; }
    scope *cs = new_scope(J, s, 0);
    jsobj *proto = jnew(J, O_OBJ, J->object_proto);
    jsobj *ctor;
    if (c->b) {
        ctor = make_func(J, c->b, cs).u.o;
    } else {
        /* varsayilan yapici: ust sinifa ilet */
        static N *defn, *defderived;
        if (!defn) {
            char err[8];
            N *p1 = parse_program(J, "(function(){})", 14, err, 8);
            N *p2 = parse_program(J, "(function(...a){super(...a)})", 29, err, 8);
            /* parse_program alani her sayfada sifirlanir: static kullanma */
            defn = p1 ? p1->list[0]->a : 0;
            defderived = p2 ? p2->list[0]->a : 0;
        }
        N *f = parent.t != JS_UNDEF ? defderived : defn;
        defn = defderived = 0;
        if (!f) return js_throw(J, "SyntaxError", "sinif");
        ctor = make_func(J, f, cs).u.o;
    }
    ctor->is_ctor = 1;
    ctor->is_class = 1;
    ctor->fn->str = c->str;
    ctor->home = proto;
    ctor->fields = c;
    ctor->fields_env = cs;
    struct prop *pp = padd(J, ctor, J->s_prototype);
    pp->v = jo(proto); pp->enumerable = 0;
    struct prop *cp = padd(J, proto, J->s_constructor);
    cp->v = jo(ctor); cp->enumerable = 0;
    if (parent.t == JS_NULL) proto->proto = 0;
    else if (parent.t != JS_UNDEF) {
        if (!isfn(parent)) return js_throw(J, "TypeError", "Class extends value is not a constructor");
        jsval pp2 = jget(J, parent, J->s_prototype);
        CK;
        if (pp2.t == JS_OBJ) proto->proto = pp2.u.o;
        ctor->proto = parent.u.o;
        ctor->derived = 1;
    }
    if (c->str) declare(J, cs, c->str, jo(ctor), 1);
    for (int i = 0; i < c->n; i++) {
        N *pr = c->list[i];
        if (pr->c) {                                         /* alan */
            if (pr->flags & FN_STATIC) {
                scope *fs = new_scope(J, cs, 1);
                fs->thisv = jo(ctor);
                jsstr *k = pr->str;
                if (pr->a) { jsval kv = ev(J, pr->a, cs); CK; k = jkey(J, kv); }
                jsval v = pr->b ? ev(J, pr->b, fs) : UNDEF;
                CK;
                js_setk(J, ctor, k, v);
            }
            continue;
        }
        jsobj *target = (pr->flags & FN_STATIC) ? ctor : proto;
        if (pr->flags & 32) {                               /* statik blok */
            jsval f = make_func(J, pr->b, cs);
            f.u.o->home = ctor;
            jcall(J, f, jo(ctor), 0, 0);
            CK;
            continue;
        }
        jsstr *k = pr->str;
        if (pr->a) { jsval kv = ev(J, pr->a, cs); CK; k = jkey(J, kv); }
        jsval f = make_func(J, pr->b, cs);
        f.u.o->home = target;
        struct prop *p = jfind(target, k);
        if (!p) p = padd(J, target, k);
        p->enumerable = 0;
        if (pr->k == N_GETTER) p->get = f.u.o;
        else if (pr->k == N_SETTER) p->set = f.u.o;
        else { p->v = f; p->get = p->set = 0; }
    }
    return jo(ctor);
}

static void hoist_funcs(js_t *J, N **list, int cnt, scope *s) {
    for (int i = 0; i < cnt; i++) {
        N *st = list[i];
        if (st->k == N_FUNCDECL) {
            jsval f = make_func(J, st->a, s);
            if (s == g_top) jset(J, jo(J->global), st->str, f);
            else declare(J, s, st->str, f, 0);
        } else if (st->k == N_LABEL && st->a->k == N_FUNCDECL) {
            hoist_funcs(J, &st->a, 1, s);
        }
    }
}

static void exec_block(js_t *J, N **list, int cnt, scope *s) {
    hoist_funcs(J, list, cnt, s);
    for (int i = 0; i < cnt && !J->flow; i++) ex(J, list[i], s);
}

static int loop_done(js_t *J, jsstr *label) {
    /* dongu govdesinden sonra: break/continue tuketimi; 1 = donguden cik */
    if (J->flow == F_BREAK) { if (!J->label || J->label == label) { J->flow = 0; J->label = 0; } return 1; }
    if (J->flow == F_CONTINUE) { if (!J->label || J->label == label) { J->flow = 0; J->label = 0; return 0; } return 1; }
    return J->flow != 0;
}

static scope *clone_scope(js_t *J, scope *s) {
    scope *c = new_scope(J, s->parent, 0);
    for (int i = 0; i < s->n; i++) declare(J, c, s->names[i], s->vals[i], s->konst[i]);
    return c;
}

static void for_bind(js_t *J, N *n, scope *ls, jsval v) {
    N *init = n->a;
    if (init->k == N_VAR) {
        N *d = init->list[0];
        int kind = init->flags;
        bind_pattern(J, d->a, v, ls, kind == V_VAR ? 0 : kind == V_CONST ? 2 : 1);
    } else bind_pattern(J, init, v, ls, 0);
}

static void exec_loop(js_t *J, N *n, scope *s, jsstr *label) {
    switch (n->k) {
    case N_WHILE:
        for (;;) {
            jsval c = ev(J, n->a, s);
            if (J->flow || !js_truthy(c)) return;
            ex(J, n->b, s);
            if (loop_done(J, label)) return;
        }
    case N_DOWHILE:
        for (;;) {
            ex(J, n->b, s);
            if (loop_done(J, label)) return;
            jsval c = ev(J, n->a, s);
            if (J->flow || !js_truthy(c)) return;
        }
    case N_FOR: {
        int lex = n->flags == V_LET || n->flags == V_CONST;
        scope *ls = lex ? new_scope(J, s, 0) : s;
        if (n->a) { if (n->a->k == N_VAR) ex(J, n->a, ls); else ev(J, n->a, ls); }
        if (J->flow) return;
        for (;;) {
            if (n->b) { jsval c = ev(J, n->b, ls); if (J->flow || !js_truthy(c)) return; }
            ex(J, n->d, ls);
            if (loop_done(J, label)) return;
            if (lex) ls = clone_scope(J, ls);
            if (n->c) { ev(J, n->c, ls); if (J->flow) return; }
        }
    }
    case N_FORIN: {
        jsval o = ev(J, n->b, s);
        if (J->flow || o.t == JS_UNDEF || o.t == JS_NULL) return;
        jsobj *keys = jnew(J, O_ARR, J->array_proto);
        if (o.t == JS_STR) { int l = utf8_len(o.u.s); for (int i = 0; i < l; i++) jarr_set(J, keys, keys->alen, jsv_s(jkey(J, jn(i)))); }
        else if (o.t == JS_OBJ) {
            jsobj *ob = o.u.o;
            if (ob->kind == O_ARR) for (int i = 0; i < ob->alen; i++) jarr_set(J, keys, keys->alen, jsv_s(jkey(J, jn(i))));
            for (jsobj *x = ob; x && x != J->object_proto && x != J->array_proto && x != J->function_proto; x = x->proto)
                for (int i = 0; i < x->np; i++) {
                    if (!x->p[i].enumerable) continue;
                    int dup = 0;
                    for (int k = 0; k < keys->alen && !dup; k++) dup = keys->arr[k].u.s == x->p[i].k;
                    if (!dup) jarr_set(J, keys, keys->alen, jsv_s(x->p[i].k));
                }
        }
        for (int i = 0; i < keys->alen; i++) {
            scope *ls = new_scope(J, s, 0);
            for_bind(J, n, ls, keys->arr[i]);
            if (J->flow) return;
            ex(J, n->c, ls);
            if (loop_done(J, label)) return;
        }
        return;
    }
    case N_FOROF: {
        jsval o = ev(J, n->b, s);
        if (J->flow) return;
        if (o.t == JS_OBJ && o.u.o->kind == O_ARR) {        /* canli dizi */
            jsobj *a = o.u.o;
            for (int i = 0; i < a->alen; i++) {
                scope *ls = new_scope(J, s, 0);
                for_bind(J, n, ls, a->arr[i]);
                if (J->flow) return;
                ex(J, n->c, ls);
                if (loop_done(J, label)) return;
            }
            return;
        }
        jsval arr = jiter_collect(J, o);
        if (J->flow) return;
        jsobj *a = arr.u.o;
        for (int i = 0; i < a->alen; i++) {
            scope *ls = new_scope(J, s, 0);
            for_bind(J, n, ls, a->arr[i]);
            if (J->flow) return;
            ex(J, n->c, ls);
            if (loop_done(J, label)) return;
        }
        return;
    }
    }
}

static void ex(js_t *J, N *n, scope *s) {
    if (J->flow) return;
    if (++J->steps > J->max_steps && !J->abort) { J->abort = 1; J->flow = F_THROW; J->exc = js_str(J, "betik zaman asimi", -1); return; }
    cur_line = n->line;
    switch (n->k) {
    case N_EMPTY: case N_FUNCDECL: return;
    case N_EXPR: ev(J, n->a, s); return;
    case N_VAR:
        for (int i = 0; i < n->n; i++) {
            N *d = n->list[i];
            if (!d->b && n->flags == V_VAR) continue;
            jsval v = d->b ? ev(J, d->b, s) : UNDEF;
            if (J->flow) return;
            if (isfn(v) && v.u.o->kind == O_FUNC && !v.u.o->fn->str && d->a->k == N_IDENT && d->b->k == N_FUNC) v.u.o->fn->str = d->a->str;
            if (isfn(v) && v.u.o->kind == O_FUNC && v.u.o->is_class && !v.u.o->fn->str && d->a->k == N_IDENT) v.u.o->fn->str = d->a->str;
            bind_pattern(J, d->a, v, s, n->flags == V_VAR ? 0 : n->flags == V_CONST ? 2 : 1);
        }
        return;
    case N_CLASSDECL: {
        jsval c = make_class(J, n->a, s);
        if (J->flow) return;
        if (s == g_top) declare(J, s, n->str, c, 0);
        else declare(J, s, n->str, c, 0);
        return;
    }
    case N_BLOCK: {
        scope *bs = n->has_lex ? new_scope(J, s, 0) : s;
        exec_block(J, n->list, n->n, bs);
        return;
    }
    case N_IF: {
        jsval c = ev(J, n->a, s);
        if (J->flow) return;
        if (js_truthy(c)) ex(J, n->b, s);
        else if (n->c) ex(J, n->c, s);
        return;
    }
    case N_WHILE: case N_DOWHILE: case N_FOR: case N_FORIN: case N_FOROF: exec_loop(J, n, s, 0); return;
    case N_LABEL: {
        N *t = n->a;
        if (t->k == N_WHILE || t->k == N_DOWHILE || t->k == N_FOR || t->k == N_FORIN || t->k == N_FOROF) exec_loop(J, t, s, n->str);
        else ex(J, t, s);
        if (J->flow == F_BREAK && J->label == n->str) { J->flow = 0; J->label = 0; }
        return;
    }
    case N_RETURN: {
        jsval v = n->a ? ev(J, n->a, s) : UNDEF;
        if (J->flow) return;
        J->retv = v;
        J->flow = F_RETURN;
        return;
    }
    case N_BREAK: J->flow = F_BREAK; J->label = n->str; return;
    case N_CONTINUE: J->flow = F_CONTINUE; J->label = n->str; return;
    case N_THROW: {
        jsval v = ev(J, n->a, s);
        if (J->flow) return;
        J->exc = v;
        J->flow = F_THROW;
        return;
    }
    case N_TRY: {
        ex(J, n->a, s);
        if (J->flow == F_THROW && !J->abort && n->b) {
            jsval e = J->exc;
            J->flow = 0;
            J->exc = UNDEF;
            scope *cs = new_scope(J, s, 0);
            if (n->d) bind_pattern(J, n->d, e, cs, 1);
            ex(J, n->b, cs);
        }
        if (n->c && !J->abort) {
            int fl = J->flow;
            jsval ex_ = J->exc, rv = J->retv;
            jsstr *lab = J->label;
            J->flow = 0;
            ex(J, n->c, s);
            if (!J->flow) { J->flow = fl; J->exc = ex_; J->retv = rv; J->label = lab; }
        }
        return;
    }
    case N_SWITCH: {
        jsval d = ev(J, n->a, s);
        if (J->flow) return;
        scope *bs = new_scope(J, s, 0);
        int start = -1;
        for (int i = 0; i < n->n && start < 0; i++) {
            N *c = n->list[i];
            if (!c->a) continue;
            jsval v = ev(J, c->a, bs);
            if (J->flow) return;
            if (jstrict_eq(d, v)) start = i;
        }
        if (start < 0) for (int i = 0; i < n->n; i++) if (!n->list[i]->a) { start = i; break; }
        if (start < 0) return;
        for (int i = start; i < n->n && !J->flow; i++) exec_block(J, n->list[i]->list, n->list[i]->n, bs);
        if (J->flow == F_BREAK && !J->label) J->flow = 0;
        return;
    }
    default:
        ev(J, n, s);
    }
}

/* ================================================================ cagri / kurma */
int js_constructing;

static jsval call_func(js_t *J, jsobj *f, jsval self, jsval *args, int argc, jsobj *newtarget) {
    N *fn = f->fn;
    if (f->is_class && !newtarget) return js_throw(J, "TypeError", "Class constructor cannot be invoked without 'new'");
    if (J->depth > 180) {
#ifdef JS_TRACE
        printf("DERIN: %s satir %d\n", fn->str ? fn->str->s : "?", fn->line);
#endif
        return js_throw(J, "RangeError", "Maximum call stack size exceeded");
    }
#ifdef JS_TRACE
    if (J->depth > 170) printf("  cagri %s satir %d\n", fn->str ? fn->str->s : "?", fn->line);
#endif
    J->depth++;
    int arrow = fn->flags & FN_ARROW;
    scope *s = new_scope(J, f->env, !arrow);
    if (!arrow) {
        s->thisv = self.t == JS_UNDEF || self.t == JS_NULL ? jo(J->global) : self;   /* katı olmayan kip */
        s->fnobj = f;
        s->home = f->home;
        s->args = args;
        s->argc = argc;
        s->newtarget = newtarget;
    }
    if (fn->str && !arrow && !(fn->flags & FN_METHOD) && !f->is_class) declare(J, s, fn->str, jo(f), 0);   /* adli ifade */
    for (int i = 0; i < fn->nvars; i++) if (!scope_find(s, fn->vars[i])) declare(J, s, fn->vars[i], UNDEF, 0);
    if (fn->uses_args && !arrow) {
        jsobj *ao = jnew(J, O_ARR, J->object_proto);
        for (int i = 0; i < argc; i++) jarr_set(J, ao, i, args[i]);
        ao->proto = J->object_proto;
        declare(J, s, J->s_arguments, jo(ao), 0);
    }
    for (int i = 0; i < fn->n && !J->flow; i++) {
        N *pn = fn->list[i];
        if (pn->k == N_PAT_REST) {
            jsobj *r = jnew(J, O_ARR, J->array_proto);
            for (int k = i; k < argc; k++) jarr_set(J, r, r->alen, args[k]);
            bind_pattern(J, pn->a, jo(r), s, 3);
            break;
        }
        bind_pattern(J, pn, i < argc ? args[i] : UNDEF, s, 3);
    }
    jsval ret = UNDEF;
    jsobj *gen = 0;
    if (fn->flags & FN_GEN) { gen = jnew(J, O_ARR, J->array_proto); s->gen = gen; }
    if (!J->flow) {
        if (fn->c) ret = ev(J, fn->c, s);
        else {
            N *b = fn->b;
            exec_block(J, b->list, b->n, s);
            if (J->flow == F_RETURN) { ret = J->retv; J->flow = 0; J->retv = UNDEF; }
            else if (J->flow == F_BREAK || J->flow == F_CONTINUE) J->flow = 0;
        }
    }
    J->depth--;
    if (gen) {                                       /* uretec: toplanan degerler uzerinde yineleyici */
        if (J->flow) return UNDEF;
        jsobj *it = jnew(J, O_OBJ, J->iter_proto);
        it->target = gen;
        return jo(it);
    }
    if (fn->flags & FN_ASYNC) {
        jsobj *p = js_promise_new(J);
        if (J->flow == F_THROW && !J->abort) { jsval e = J->exc; J->flow = 0; J->exc = UNDEF; js_promise_settle(J, p, 0, e); }
        else if (!J->flow) js_promise_settle(J, p, 1, ret);
        return jo(p);
    }
    return ret;
}

jsval jcall(js_t *J, jsval fn, jsval self, jsval *args, int argc) {
    if (J->flow) return UNDEF;
    if (!isfn(fn)) return js_throw(J, "TypeError", "not a function");
    jsobj *f = fn.u.o;
    if (f->kind == O_NATIVE) {
#ifdef JS_TRACE
        if (J->depth > 170) { struct prop *np = jfind(f, J->s_name); printf("  yerli %s satir %d\n", np && np->v.t == JS_STR ? np->v.u.s->s : "?", cur_line); }
#endif
        if (J->depth > 180) return js_throw(J, "RangeError", "Maximum call stack size exceeded");
        J->depth++;
        jsval r = f->native(J, self, args, argc, f->data);
        J->depth--;
        return r;
    }
    if (f->kind == O_BOUND) {
        int n = f->nbargs + argc;
        jsval *a = ja(J, sizeof(jsval) * (size_t)(n ? n : 1));
        for (int i = 0; i < f->nbargs; i++) a[i] = f->bargs[i];
        for (int i = 0; i < argc; i++) a[f->nbargs + i] = args[i];
        return jcall(J, jo(f->target), f->bthis, a, n);
    }
    return call_func(J, f, self, args, argc, 0);
}

jsval jconstruct(js_t *J, jsval fn, jsval *args, int argc) {
    if (J->flow) return UNDEF;
    if (!isfn(fn)) return js_throw(J, "TypeError", "is not a constructor");
    jsobj *f = fn.u.o;
    if (f->kind == O_BOUND) {
        int n = f->nbargs + argc;
        jsval *a = ja(J, sizeof(jsval) * (size_t)(n ? n : 1));
        for (int i = 0; i < f->nbargs; i++) a[i] = f->bargs[i];
        for (int i = 0; i < argc; i++) a[f->nbargs + i] = args[i];
        return jconstruct(J, jo(f->target), a, n);
    }
    if (!f->is_ctor) return js_throw(J, "TypeError", "is not a constructor");
    jsval pr = jget(J, fn, J->s_prototype);
    CK;
    jsobj *o = jnew(J, O_OBJ, pr.t == JS_OBJ ? pr.u.o : J->object_proto);
    if (f->kind == O_NATIVE) {
        js_constructing = 1;
        jsval r = f->native(J, jo(o), args, argc, f->data);
        js_constructing = 0;
        CK;
        return r.t == JS_OBJ ? r : jo(o);
    }
    if (f->is_class && !f->derived && f->fields) js_init_fields(J, f, jo(o));
    CK;
    jsval r = call_func(J, f, jo(o), args, argc, f);
    CK;
    return r.t == JS_OBJ ? r : jo(o);
}

/* ================================================================ disa acik API */
jsval js_undef(void) { return UNDEF; }
jsval js_null(void) { return JNULLV; }
jsval js_bool(int b) { return jb(b); }
jsval js_num(double n) { return jn(n); }
jsval js_obj(jsobj *o) { return jo(o); }
jsval js_str(js_t *J, const char *s, int len) { return jsv_s(jstr(J, s, len)); }
jsobj *js_global(js_t *J) { return J->global; }
jsobj *js_newobj(js_t *J) { return jnew(J, O_OBJ, J->object_proto); }
jsobj *js_newarr(js_t *J) { return jnew(J, O_ARR, J->array_proto); }
void js_arr_push(js_t *J, jsobj *a, jsval v) { jarr_set(J, a, a->alen, v); }
int js_arr_len(jsobj *a) { return a->alen; }
jsval js_arr_get(jsobj *a, int i) { return i >= 0 && i < a->alen ? a->arr[i] : UNDEF; }
int js_isfunc(jsval v) { return isfn(v); }
int js_streq(jsstr *a, const char *s) { int n = (int)strlen(s); return a->len == n && !memcmp(a->s, s, (size_t)n); }
int js_failed(js_t *J) { return J->flow == F_THROW; }
void js_set_step_limit(js_t *J, long steps) { J->max_steps = J->steps + steps; }
jsobj *js_hostproto(js_t *J) { return J->host_proto; }

jsobj *js_newfunc(js_t *J, js_native fn, void *data, const char *name, int nargs) {
    jsobj *f = jnew(J, O_NATIVE, J->function_proto);
    f->native = fn;
    f->data = data;
    f->nargs = nargs;
    if (name) { struct prop *p = padd(J, f, J->s_name); p->v = jsv_s(js_intern(J, name, -1)); p->enumerable = 0; }
    return f;
}

jsobj *js_newhost(js_t *J, const struct js_hostclass *cls, int id, jsobj *proto) {
    jsobj *o = jnew(J, O_HOST, proto ? proto : J->object_proto);
    o->hc = cls;
    o->hostid = id;
    return o;
}

int js_hostid(jsval v, const struct js_hostclass *cls) {
    if (v.t != JS_OBJ || v.u.o->hc != cls) return -1;
    return v.u.o->hostid;
}

void js_setk(js_t *J, jsobj *o, jsstr *k, jsval v) {
    k = js_intern(J, k->s, k->len);
    if (o->kind == O_ARR) { int i = jarr_index(k); if (i >= 0) { jarr_set(J, o, i, v); return; } }
    struct prop *p = jfind(o, k);
    if (!p) p = padd(J, o, k);
    p->v = v;
    p->get = p->set = 0;
}

jsval js_getk(js_t *J, jsobj *o, jsstr *k) {
    struct prop *p = jfind_chain(o, js_intern(J, k->s, k->len));
    return p ? getter_call(J, p, jo(o)) : UNDEF;
}

void js_setp(js_t *J, jsobj *o, const char *key, jsval v) { js_setk(J, o, js_intern(J, key, -1), v); }
jsval js_getp(js_t *J, jsobj *o, const char *key) { return jget(J, jo(o), js_intern(J, key, -1)); }

void js_defn(js_t *J, jsobj *o, const char *name, js_native fn, int nargs) {
    jsstr *k = js_intern(J, name, -1);
    struct prop *p = jfind(o, k);
    if (!p) p = padd(J, o, k);
    p->v = jo(js_newfunc(J, fn, 0, name, nargs));
    p->enumerable = 0;
}

int js_call(js_t *J, jsval fn, jsval self, jsval *args, int argc, jsval *ret) {
    if (J->abort) return -1;
    J->flow = 0;
    jsval r = jcall(J, fn, self, args, argc);
    if (ret) *ret = r;
    if (J->flow == F_THROW) return -1;
    J->flow = 0;
    return 0;
}

void js_clear_exc(js_t *J, char *err, int errmax) {
    if (err && errmax > 0) {
        err[0] = 0;
        if (J->flow == F_THROW) {
            jsval e = J->exc;
            int ab = J->abort;
            J->flow = 0;
            J->abort = 0;
            jsstr *m;
            if (e.t == JS_OBJ && e.u.o->kind == O_ERROR) {
                jsval nm = jget(J, e, J->s_name), msg = jget(J, e, J->s_message), st = jget(J, e, J->s_stack);
                J->flow = 0;
                snprintf(err, (size_t)errmax, "%s: %s (%s)", nm.t == JS_STR ? nm.u.s->s : "Error", msg.t == JS_STR ? msg.u.s->s : "",
                         st.t == JS_STR ? st.u.s->s + 4 : "");
            } else {
                m = e.t == JS_UNDEF && ab ? js_intern(J, "bellek siniri", -1) : js_tostr(J, e);
                J->flow = 0;
                snprintf(err, (size_t)errmax, "Uncaught %s", m->s);
            }
            J->abort = ab;
        }
    }
    if (!J->abort) J->flow = 0;
}

int js_eval_value(js_t *J, const char *src, int len, jsval *out, char *err, int errmax) {
    if (err) err[0] = 0;
    if (out) *out = UNDEF;
    if (J->abort) { if (err) snprintf(err, (size_t)errmax, "motor durduruldu (bellek/zaman siniri)"); return -1; }
    J->flow = 0;
    N *prog = parse_program(J, src, len, err, errmax);
    if (!prog) return -1;
    scope *s = g_top;
    for (int i = 0; i < prog->nvars; i++) if (!jfind(J->global, prog->vars[i]) && !scope_find(s, prog->vars[i])) jset(J, jo(J->global), prog->vars[i], UNDEF);
    hoist_funcs(J, prog->list, prog->n, s);
    for (int i = 0; i < prog->n && !J->flow; i++) {
        N *st = prog->list[i];
        if (st->k == N_EXPR && out) *out = ev(J, st->a, s);
        else ex(J, st, s);
    }
    if (J->flow == F_THROW) { js_clear_exc(J, err, errmax); return -1; }
    J->flow = 0;
    js_run_jobs(J);
    if (J->flow == F_THROW) { js_clear_exc(J, err, errmax); return -1; }
    return 0;
}

int js_eval(js_t *J, const char *src, int len, char *err, int errmax) { return js_eval_value(J, src, len, 0, err, errmax); }

js_t *js_new(size_t arena_bytes) {
    js_t *J = malloc(sizeof(js_t));
    if (!J) return 0;
    memset(J, 0, sizeof *J);
    J->arena = malloc(arena_bytes);
    if (!J->arena) { free(J); return 0; }
    J->asz = arena_bytes;
    J->max_steps = 50 * 1000 * 1000;
#define K(f, s) J->f = js_intern(J, s, -1)
    K(s_empty, ""); K(s_length, "length"); K(s_prototype, "prototype"); K(s_constructor, "constructor"); K(s_proto, "__proto__");
    K(s_message, "message"); K(s_name, "name"); K(s_stack, "stack"); K(s_callee, "callee"); K(s_undefined, "undefined");
    K(s_null, "null"); K(s_true, "true"); K(s_false, "false"); K(s_object, "object"); K(s_function, "function");
    K(s_number, "number"); K(s_string, "string"); K(s_boolean, "boolean"); K(s_toString, "toString"); K(s_valueOf, "valueOf");
    K(s_then, "then"); K(s_value, "value"); K(s_done, "done"); K(s_next, "next"); K(s_get, "get"); K(s_set, "set");
    K(s_arguments, "arguments"); K(s_NaN, "NaN"); K(s_Infinity, "Infinity"); K(s_lastIndex, "lastIndex"); K(s_index, "index");
    K(s_input, "input"); K(s_symbol, "symbol"); K(s_bigint, "bigint"); K(s_join, "join");
#undef K
    J->object_proto = jnew(J, O_OBJ, 0);
    J->function_proto = jnew(J, O_NATIVE, J->object_proto);
    J->global = jnew(J, O_OBJ, J->object_proto);
    g_top = new_scope(J, 0, 1);
    g_top->thisv = jo(J->global);
    jlib_init(J);
    return J;
}

void js_free(js_t *J) {
    if (!J) return;
    free(J->arena);
    free(J);
    g_top = 0;
}
