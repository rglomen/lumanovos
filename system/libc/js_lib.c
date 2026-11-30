/* =============================================================================
 *  LumanovJS yerlesik kutuphanesi: Object, Function, Array, String, Number,
 *  Boolean, Math, JSON, Date, RegExp (geri izlemeli eslestirici), Error,
 *  Promise, Map/Set, Symbol (dizgi tabanli), genel islevler.
 * ============================================================================= */
#include "js_int.h"

extern int js_constructing;
#define A(i) ((i) < argc ? args[i] : UNDEF)
#define FN(name) static jsval name(js_t *J, jsval self, jsval *args, int argc, void *data)
#define UNUSED (void)self; (void)args; (void)argc; (void)data
#define CK if (J->flow) return UNDEF

static jsval S(js_t *J, const char *s) { return jsv_s(js_intern(J, s, -1)); }
static jsobj *newarr(js_t *J) { return jnew(J, O_ARR, J->array_proto); }
static void push(js_t *J, jsobj *a, jsval v) { jarr_set(J, a, a->alen, v); }
static int toint(js_t *J, jsval v) { double d = js_tonum(J, v); if (d != d) return 0; if (d > 2e9) return 2000000000; if (d < -2e9) return -2000000000; return (int)d; }

/* ================================================================ matematik */
double jpow(double x, double y);
static double jsqrt(double x) { if (x < 0) return 0.0 / 0.0; double r; __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x)); return r; }
static double jexp(double x) {
    if (x != x) return x;
    if (x > 709) return 1.0 / 0.0;
    if (x < -745) return 0;
    double k = jfloor(x / 0.6931471805599453 + 0.5);
    double r = x - k * 0.6931471805599453;
    double t = 1, s = 1;
    for (int i = 1; i < 30; i++) { t *= r / i; s += t; }
    long long ki = (long long)k;
    while (ki > 0) { s *= 2; ki--; }
    while (ki < 0) { s /= 2; ki++; }
    return s;
}
static double jlog(double x) {
    if (x != x || x < 0) return 0.0 / 0.0;
    if (x == 0) return -1.0 / 0.0;
    if (x - x != 0) return x;
    int k = 0;
    while (x > 2) { x /= 2; k++; }
    while (x < 1) { x *= 2; k--; }
    double y = (x - 1) / (x + 1), y2 = y * y, t = y, s = 0;
    for (int i = 1; i < 60; i += 2) { s += t / i; t *= y2; }
    return 2 * s + k * 0.6931471805599453;
}
double jpow(double x, double y) {
    if (y == 0) return 1;
    if (x != x || y != y) return 0.0 / 0.0;
    if (y == jfloor(y) && y > -1e9 && y < 1e9) {
        long long n = (long long)(y < 0 ? -y : y);
        double r = 1, b = x;
        while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
        return y < 0 ? 1 / r : r;
    }
    if (x < 0) return 0.0 / 0.0;
    return jexp(y * jlog(x));
}
static double jsin(double x) {
    if (x - x != 0) return 0.0 / 0.0;
    double tp = 6.283185307179586;
    x = jfmod(x, tp);
    if (x > 3.141592653589793) x -= tp;
    if (x < -3.141592653589793) x += tp;
    if (x > 1.5707963267948966) x = 3.141592653589793 - x;
    else if (x < -1.5707963267948966) x = -3.141592653589793 - x;
    double t = x, s = x, x2 = x * x;
    for (int i = 1; i < 14; i++) { t *= -x2 / ((2 * i) * (2 * i + 1)); s += t; }
    return s;
}
static double jcos(double x) { return jsin(x + 1.5707963267948966); }
static double jatan(double x) {
    int inv = 0, neg = x < 0;
    if (neg) x = -x;
    if (x > 1) { x = 1 / x; inv = 1; }
    /* x <= 1: argumani kucult */
    int halv = 0;
    while (x > 0.2) { x = x / (1 + jsqrt(1 + x * x)); halv++; }
    double t = x, s = x, x2 = x * x;
    for (int i = 1; i < 20; i++) { t *= -x2; s += t / (2 * i + 1); }
    s *= (double)(1 << halv);
    if (inv) s = 1.5707963267948966 - s;
    return neg ? -s : s;
}
static double jatan2(double y, double x) {
    if (x > 0) return jatan(y / x);
    if (x < 0) return y >= 0 ? jatan(y / x) + 3.141592653589793 : jatan(y / x) - 3.141592653589793;
    return y > 0 ? 1.5707963267948966 : y < 0 ? -1.5707963267948966 : 0;
}
static double jround(double x) { return jfloor(x + 0.5); }
static double jtrunc(double x) { return x < 0 ? -jfloor(-x) : jfloor(x); }

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;
static double jrandom(void) {
    rng_state ^= rng_state << 13; rng_state ^= rng_state >> 7; rng_state ^= rng_state << 17;
    return (double)(rng_state >> 11) / 9007199254740992.0;
}

FN(m_floor) { UNUSED; return jn(jfloor(js_tonum(J, A(0)))); }
FN(m_ceil) { UNUSED; double d = js_tonum(J, A(0)); return jn(-jfloor(-d)); }
FN(m_round) { UNUSED; return jn(jround(js_tonum(J, A(0)))); }
FN(m_trunc) { UNUSED; return jn(jtrunc(js_tonum(J, A(0)))); }
FN(m_abs) { UNUSED; double d = js_tonum(J, A(0)); return jn(d < 0 ? -d : d); }
FN(m_sign) { UNUSED; double d = js_tonum(J, A(0)); return jn(d > 0 ? 1 : d < 0 ? -1 : d); }
FN(m_sqrt) { UNUSED; return jn(jsqrt(js_tonum(J, A(0)))); }
FN(m_cbrt) { UNUSED; double d = js_tonum(J, A(0)); return jn(d < 0 ? -jpow(-d, 1.0 / 3) : jpow(d, 1.0 / 3)); }
FN(m_pow) { UNUSED; return jn(jpow(js_tonum(J, A(0)), js_tonum(J, A(1)))); }
FN(m_exp) { UNUSED; return jn(jexp(js_tonum(J, A(0)))); }
FN(m_log) { UNUSED; return jn(jlog(js_tonum(J, A(0)))); }
FN(m_log2) { UNUSED; return jn(jlog(js_tonum(J, A(0))) / 0.6931471805599453); }
FN(m_log10) { UNUSED; return jn(jlog(js_tonum(J, A(0))) / 2.302585092994046); }
FN(m_sin) { UNUSED; return jn(jsin(js_tonum(J, A(0)))); }
FN(m_cos) { UNUSED; return jn(jcos(js_tonum(J, A(0)))); }
FN(m_tan) { UNUSED; double x = js_tonum(J, A(0)); return jn(jsin(x) / jcos(x)); }
FN(m_atan) { UNUSED; return jn(jatan(js_tonum(J, A(0)))); }
FN(m_atan2) { UNUSED; return jn(jatan2(js_tonum(J, A(0)), js_tonum(J, A(1)))); }
FN(m_asin) { UNUSED; double x = js_tonum(J, A(0)); return jn(jatan2(x, jsqrt(1 - x * x))); }
FN(m_acos) { UNUSED; double x = js_tonum(J, A(0)); return jn(jatan2(jsqrt(1 - x * x), x)); }
FN(m_random) { UNUSED; return jn(jrandom()); }
FN(m_hypot) { UNUSED; double s = 0; for (int i = 0; i < argc; i++) { double d = js_tonum(J, args[i]); s += d * d; } return jn(jsqrt(s)); }
FN(m_min) {
    UNUSED;
    double r = 1.0 / 0.0;
    for (int i = 0; i < argc; i++) { double d = js_tonum(J, args[i]); if (d != d) return jn(d); if (d < r) r = d; }
    return jn(r);
}
FN(m_max) {
    UNUSED;
    double r = -1.0 / 0.0;
    for (int i = 0; i < argc; i++) { double d = js_tonum(J, args[i]); if (d != d) return jn(d); if (d > r) r = d; }
    return jn(r);
}

/* ================================================================ genel */
FN(g_parseInt) {
    UNUSED;
    jsstr *s = js_tostr(J, A(0));
    int radix = argc > 1 ? toint(J, args[1]) : 0;
    const char *p = s->s, *e = s->s + s->len;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    int neg = 0;
    if (p < e && (*p == '-' || *p == '+')) { neg = *p == '-'; p++; }
    if ((radix == 0 || radix == 16) && e - p > 1 && p[0] == '0' && (p[1] | 32) == 'x') { p += 2; radix = 16; }
    if (!radix) radix = 10;
    if (radix < 2 || radix > 36) return jn(0.0 / 0.0);
    double v = 0;
    int any = 0;
    for (; p < e; p++) {
        int c = (uint8_t)*p, d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'z' ? (c | 32) - 'a' + 10 : 99;
        if (d >= radix) break;
        v = v * radix + d;
        any = 1;
    }
    return jn(any ? (neg ? -v : v) : 0.0 / 0.0);
}
FN(g_parseFloat) {
    UNUSED;
    jsstr *s = js_tostr(J, A(0));
    const char *p = s->s, *e = s->s + s->len;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    const char *b = p;
    if (p < e && (*p == '-' || *p == '+')) p++;
    if (e - p >= 8 && !memcmp(p, "Infinity", 8)) return jn(*b == '-' ? -1.0 / 0.0 : 1.0 / 0.0);
    while (p < e && *p >= '0' && *p <= '9') p++;
    if (p < e && *p == '.') { p++; while (p < e && *p >= '0' && *p <= '9') p++; }
    if (p < e && (*p | 32) == 'e') {
        const char *q = p + 1;
        if (q < e && (*q == '+' || *q == '-')) q++;
        if (q < e && *q >= '0' && *q <= '9') { p = q; while (p < e && *p >= '0' && *p <= '9') p++; }
    }
    jsstr *t = jstr(J, b, (int)(p - b));
    if (!t->len || (t->len == 1 && (t->s[0] == '-' || t->s[0] == '+' || t->s[0] == '.'))) return jn(0.0 / 0.0);
    return jn(jstr2num(t));
}
FN(g_isNaN) { UNUSED; double d = js_tonum(J, A(0)); return jb(d != d); }
FN(g_isFinite) { UNUSED; double d = js_tonum(J, A(0)); return jb(d == d && d - d == 0); }

static jsval uri_enc(js_t *J, jsval v, const char *keep) {
    jsstr *s = js_tostr(J, v);
    char *o = ja(J, (size_t)s->len * 3 + 1);
    int n = 0;
    for (int i = 0; i < s->len; i++) {
        uint8_t c = (uint8_t)s->s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(keep, c)) o[n++] = (char)c;
        else n += snprintf(o + n, 4, "%%%02X", c);
    }
    return jsv_s(jstr(J, o, n));
}
FN(g_encodeURIComponent) { UNUSED; return uri_enc(J, A(0), "-_.!~*'()"); }
FN(g_encodeURI) { UNUSED; return uri_enc(J, A(0), "-_.!~*'();/?:@&=+$,#"); }
static int hx(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
FN(g_decodeURIComponent) {
    UNUSED;
    jsstr *s = js_tostr(J, A(0));
    char *o = ja(J, (size_t)s->len + 1);
    int n = 0;
    for (int i = 0; i < s->len; i++) {
        if (s->s[i] == '%' && i + 2 < s->len && hx(s->s[i + 1]) >= 0 && hx(s->s[i + 2]) >= 0) { o[n++] = (char)(hx(s->s[i + 1]) * 16 + hx(s->s[i + 2])); i += 2; }
        else o[n++] = s->s[i];
    }
    return jsv_s(jstr(J, o, n));
}

static void (*log_hook)(const char *msg, int len);
void js_set_log_hook(void (*h)(const char *, int)) { log_hook = h; }
FN(c_log) {
    UNUSED;
    jsstr *r = J->s_empty;
    for (int i = 0; i < argc; i++) {
        if (i) r = jstr_cat(J, r, js_intern(J, " ", 1));
        jsval v = args[i];
        jsstr *s;
        if (v.t == JS_OBJ && !isfn(v)) {
            extern jsval js_json_stringify(js_t *J, jsval v, int indent);
            jsval j = js_json_stringify(J, v, 0);
            J->flow = 0;
            s = j.t == JS_STR ? j.u.s : js_tostr(J, v);
        } else s = js_tostr(J, v);
        J->flow = 0;
        r = jstr_cat(J, r, s);
    }
    if (log_hook) log_hook(r->s, r->len);
    return UNDEF;
}

/* ================================================================ Object */
FN(o_ctor) {
    UNUSED;
    jsval v = A(0);
    if (v.t == JS_OBJ) return v;
    if (v.t == JS_UNDEF || v.t == JS_NULL) return js_constructing && self.t == JS_OBJ ? self : jo(jnew(J, O_OBJ, J->object_proto));
    jsobj *b = jnew(J, O_BOX, v.t == JS_STR ? J->string_proto : v.t == JS_NUM ? J->number_proto : J->boolean_proto);
    b->bthis = v;
    return jo(b);
}
static jsobj *own_keys(js_t *J, jsval v, int mode) {  /* 0 anahtar 1 deger 2 cift */
    jsobj *r = newarr(J);
    if (v.t == JS_STR) { jsval a = jiter_collect(J, v); for (int i = 0; i < a.u.o->alen; i++) push(J, r, mode == 0 ? jsv_s(jkey(J, jn(i))) : mode == 1 ? a.u.o->arr[i] : UNDEF); return r; }
    if (v.t != JS_OBJ) return r;
    jsobj *o = v.u.o;
    if (o->kind == O_ARR)
        for (int i = 0; i < o->alen; i++) {
            jsval k = jsv_s(jkey(J, jn(i)));
            if (mode == 0) push(J, r, k);
            else if (mode == 1) push(J, r, o->arr[i]);
            else { jsobj *pr = newarr(J); push(J, pr, k); push(J, pr, o->arr[i]); push(J, r, jo(pr)); }
        }
    for (int i = 0; i < o->np; i++) {
        if (!o->p[i].enumerable) continue;
        jsval k = jsv_s(o->p[i].k);
        jsval val = mode ? jget(J, v, o->p[i].k) : UNDEF;
        if (mode == 0) push(J, r, k);
        else if (mode == 1) push(J, r, val);
        else { jsobj *pr = newarr(J); push(J, pr, k); push(J, pr, val); push(J, r, jo(pr)); }
    }
    return r;
}
FN(o_keys) { UNUSED; return jo(own_keys(J, A(0), 0)); }
FN(o_values) { UNUSED; return jo(own_keys(J, A(0), 1)); }
FN(o_entries) { UNUSED; return jo(own_keys(J, A(0), 2)); }
FN(o_getOwnPropertyNames) {
    UNUSED;
    jsobj *r = own_keys(J, A(0), 0);
    if (A(0).t == JS_OBJ) { jsobj *o = A(0).u.o; for (int i = 0; i < o->np; i++) if (!o->p[i].enumerable) push(J, r, jsv_s(o->p[i].k)); if (o->kind == O_ARR) push(J, r, jsv_s(J->s_length)); }
    return jo(r);
}
FN(o_assign) {
    UNUSED;
    jsval t = A(0);
    if (t.t != JS_OBJ) return t;
    for (int i = 1; i < argc; i++) {
        jsval src = args[i];
        if (src.t != JS_OBJ) continue;
        jsobj *so = src.u.o;
        if (so->kind == O_ARR) for (int k = 0; k < so->alen; k++) jset(J, t, jkey(J, jn(k)), so->arr[k]);
        for (int k = 0; k < so->np; k++) if (so->p[k].enumerable) { jsval v = jget(J, src, so->p[k].k); CK; jset(J, t, so->p[k].k, v); CK; }
    }
    return t;
}
static void define_prop(js_t *J, jsobj *o, jsstr *k, jsval desc) {
    if (desc.t != JS_OBJ) return;
    jsval g = jget(J, desc, J->s_get), s = jget(J, desc, J->s_set), v = jget(J, desc, J->s_value), en = jget(J, desc, js_intern(J, "enumerable", -1));
    if (o->hc && o->hc->set && !isfn(g) && !isfn(s)) { if (o->hc->set(J, o, k, v)) return; }
    if (o->kind == O_ARR && jarr_index(k) >= 0 && !isfn(g)) { jarr_set(J, o, jarr_index(k), v); return; }
    struct prop *p = jfind(o, k);
    if (!p) { js_setk(J, o, k, UNDEF); p = jfind(o, k); p->enumerable = (uint8_t)js_truthy(en); }
    if (isfn(g) || isfn(s)) { p->get = isfn(g) ? g.u.o : 0; p->set = isfn(s) ? s.u.o : 0; }
    else { p->v = v; p->get = p->set = 0; }
}
FN(o_defineProperty) {
    UNUSED;
    if (A(0).t != JS_OBJ) return js_throw(J, "TypeError", "Object.defineProperty called on non-object");
    define_prop(J, A(0).u.o, jkey(J, A(1)), A(2));
    return A(0);
}
FN(o_defineProperties) {
    UNUSED;
    if (A(0).t != JS_OBJ || A(1).t != JS_OBJ) return A(0);
    jsobj *d = A(1).u.o;
    for (int i = 0; i < d->np; i++) define_prop(J, A(0).u.o, d->p[i].k, d->p[i].v);
    return A(0);
}
FN(o_getOwnPropertyDescriptor) {
    UNUSED;
    if (A(0).t != JS_OBJ) return UNDEF;
    jsobj *o = A(0).u.o;
    jsstr *k = jkey(J, A(1));
    struct prop *p = jfind(o, k);
    jsobj *d = jnew(J, O_OBJ, J->object_proto);
    if (!p) {
        if (o->kind == O_ARR && jarr_index(k) >= 0 && jarr_index(k) < o->alen) { js_setk(J, d, J->s_value, o->arr[jarr_index(k)]); goto common; }
        return UNDEF;
    }
    if (p->get || p->set) { js_setk(J, d, J->s_get, p->get ? jo(p->get) : UNDEF); js_setk(J, d, J->s_set, p->set ? jo(p->set) : UNDEF); }
    else { js_setk(J, d, J->s_value, p->v); js_setp(J, d, "writable", jb(1)); }
common:
    js_setp(J, d, "enumerable", jb(!p || p->enumerable));
    js_setp(J, d, "configurable", jb(1));
    return jo(d);
}
FN(o_create) {
    UNUSED;
    jsobj *o = jnew(J, O_OBJ, A(0).t == JS_OBJ ? A(0).u.o : 0);
    if (A(1).t == JS_OBJ) { jsobj *d = A(1).u.o; for (int i = 0; i < d->np; i++) define_prop(J, o, d->p[i].k, d->p[i].v); }
    return jo(o);
}
FN(o_getPrototypeOf) {
    UNUSED;
    jsval v = A(0);
    if (v.t == JS_OBJ) return v.u.o->proto ? jo(v.u.o->proto) : JNULLV;
    if (v.t == JS_STR) return jo(J->string_proto);
    if (v.t == JS_NUM) return jo(J->number_proto);
    return JNULLV;
}
FN(o_setPrototypeOf) { UNUSED; if (A(0).t == JS_OBJ) A(0).u.o->proto = A(1).t == JS_OBJ ? A(1).u.o : 0; return A(0); }
FN(o_freeze) { UNUSED; return A(0); }
FN(o_preventExtensions) { UNUSED; if (A(0).t == JS_OBJ) A(0).u.o->extensible = 0; return A(0); }
FN(o_isFrozen) { UNUSED; return jb(0); }
FN(o_isExtensible) { UNUSED; return jb(A(0).t == JS_OBJ && A(0).u.o->extensible); }
FN(o_is) { UNUSED; jsval a = A(0), b = A(1); if (a.t == JS_NUM && b.t == JS_NUM) { if (a.u.n != a.u.n) return jb(b.u.n != b.u.n); if (a.u.n == 0 && b.u.n == 0) return jb((1 / a.u.n) == (1 / b.u.n)); } return jb(jstrict_eq(a, b)); }
FN(o_fromEntries) {
    UNUSED;
    jsobj *o = jnew(J, O_OBJ, J->object_proto);
    jsval arr = jiter_collect(J, A(0));
    CK;
    for (int i = 0; i < arr.u.o->alen; i++) {
        jsval e = arr.u.o->arr[i];
        js_setk(J, o, jkey(J, jget_idx(J, e, jn(0))), jget_idx(J, e, jn(1)));
        CK;
    }
    return jo(o);
}
FN(op_hasOwnProperty) {
    UNUSED;
    jsstr *k = jkey(J, A(0));
    if (self.t == JS_STR) return jb(jarr_index(k) >= 0 && jarr_index(k) < self.u.s->len);
    if (self.t != JS_OBJ) return jb(0);
    jsobj *o = self.u.o;
    if (o->kind == O_ARR) { int i = jarr_index(k); if (i >= 0) return jb(i < o->alen); if (k == J->s_length) return jb(1); }
    if (o->hc && o->hc->get) { jsval out; if (o->hc->get(J, o, k, &out)) return jb(1); }
    return jb(jfind(o, k) != 0);
}
FN(op_isPrototypeOf) {
    UNUSED;
    if (self.t != JS_OBJ || A(0).t != JS_OBJ) return jb(0);
    for (jsobj *o = A(0).u.o->proto; o; o = o->proto) if (o == self.u.o) return jb(1);
    return jb(0);
}
FN(op_propertyIsEnumerable) { UNUSED; if (self.t != JS_OBJ) return jb(0); struct prop *p = jfind(self.u.o, jkey(J, A(0))); return jb(p ? p->enumerable : self.u.o->kind == O_ARR && jarr_index(jkey(J, A(0))) >= 0); }
FN(op_toString) {
    UNUSED;
    if (self.t == JS_UNDEF) return S(J, "[object Undefined]");
    if (self.t == JS_NULL) return S(J, "[object Null]");
    if (self.t == JS_OBJ) {
        jsobj *o = self.u.o;
        const char *t = o->kind == O_ARR ? "Array" : isfn(self) ? "Function" : o->kind == O_ERROR ? "Error" : o->kind == O_DATE ? "Date" :
                        o->kind == O_REGEX ? "RegExp" : o->kind == O_MAP ? "Map" : o->kind == O_SET ? "Set" : o->kind == O_PROMISE ? "Promise" : "Object";
        char b[40];
        snprintf(b, sizeof b, "[object %s]", t);
        return S(J, b);
    }
    char b[40];
    snprintf(b, sizeof b, "[object %s]", self.t == JS_STR ? "String" : self.t == JS_NUM ? "Number" : "Boolean");
    return S(J, b);
}
FN(op_valueOf) { UNUSED; if (self.t == JS_OBJ && self.u.o->kind == O_BOX) return self.u.o->bthis; return self; }
FN(op_toLocaleString) { UNUSED; jsval f = jget(J, self, J->s_toString); CK; return jcall(J, f, self, 0, 0); }

/* ================================================================ Function */
FN(f_call) { UNUSED; return jcall(J, self, A(0), argc > 1 ? args + 1 : 0, argc > 1 ? argc - 1 : 0); }
FN(f_apply) {
    UNUSED;
    jsval a = A(1);
    if (a.t == JS_UNDEF || a.t == JS_NULL) return jcall(J, self, A(0), 0, 0);
    jsval arr = jiter_collect(J, a);
    CK;
    return jcall(J, self, A(0), arr.u.o->arr, arr.u.o->alen);
}
FN(f_bind) {
    UNUSED;
    if (!isfn(self)) return js_throw(J, "TypeError", "Bind must be called on a function");
    jsobj *b = jnew(J, O_BOUND, J->function_proto);
    b->target = self.u.o;
    b->bthis = A(0);
    b->nbargs = argc > 1 ? argc - 1 : 0;
    if (b->nbargs) { b->bargs = ja(J, sizeof(jsval) * (size_t)b->nbargs); memcpy(b->bargs, args + 1, sizeof(jsval) * (size_t)b->nbargs); }
    b->is_ctor = self.u.o->is_ctor;
    return jo(b);
}
FN(f_toString) { UNUSED; return S(J, "function () { [native code] }"); }
FN(f_ctor) { UNUSED; return js_throw(J, "EvalError", "Function() kurucusu desteklenmiyor"); }

/* ================================================================ dizi */
static jsobj *this_arr(js_t *J, jsval self) {
    if (self.t == JS_OBJ && self.u.o->kind == O_ARR) return self.u.o;
    /* dizi benzeri -> kopya */
    jsobj *r = newarr(J);
    if (self.t == JS_OBJ || self.t == JS_STR) {
        int n = toint(J, jget(J, self, J->s_length));
        for (int i = 0; i < n && i < 1000000; i++) push(J, r, jget_idx(J, self, jn(i)));
    }
    return r;
}
static int rel_index(js_t *J, jsval v, int len, int def) {
    if (v.t == JS_UNDEF) return def;
    double d = js_tonum(J, v);
    if (d != d) d = 0;
    if (d < 0) { d += len; if (d < 0) d = 0; }
    if (d > len) d = len;
    return (int)d;
}
FN(a_ctor) {
    UNUSED;
    jsobj *a = newarr(J);
    if (argc == 1 && args[0].t == JS_NUM) { int n = toint(J, args[0]); if (n > 0 && n < (1 << 24)) jarr_set(J, a, n - 1, UNDEF); }
    else for (int i = 0; i < argc; i++) push(J, a, args[i]);
    return jo(a);
}
FN(a_isArray) { UNUSED; return jb(A(0).t == JS_OBJ && A(0).u.o->kind == O_ARR && A(0).u.o->proto != J->object_proto); }
FN(a_of) { UNUSED; jsobj *a = newarr(J); for (int i = 0; i < argc; i++) push(J, a, args[i]); return jo(a); }
FN(a_from) {
    UNUSED;
    jsval src = A(0);
    jsobj *r = newarr(J);
    if (src.t == JS_UNDEF || src.t == JS_NULL) return jo(r);
    jsval arr;
    jsval it = src.t == JS_OBJ ? jget(J, src, js_intern(J, "@@iterator", -1)) : UNDEF;
    if (src.t == JS_STR || (src.t == JS_OBJ && (src.u.o->kind == O_ARR || src.u.o->kind == O_MAP || src.u.o->kind == O_SET || isfn(it)))) arr = jiter_collect(J, src);
    else arr = jo(this_arr(J, src));
    CK;
    jsval fn = A(1);
    for (int i = 0; i < arr.u.o->alen; i++) {
        jsval v = arr.u.o->arr[i];
        if (isfn(fn)) { jsval a2[2] = { v, jn(i) }; v = jcall(J, fn, A(2), a2, 2); CK; }
        push(J, r, v);
    }
    return jo(r);
}
FN(a_push) { UNUSED; jsobj *a = this_arr(J, self); for (int i = 0; i < argc; i++) push(J, a, args[i]); return jn(a->alen); }
FN(a_pop) { UNUSED; jsobj *a = this_arr(J, self); if (!a->alen) return UNDEF; return a->arr[--a->alen]; }
FN(a_shift) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    if (!a->alen) return UNDEF;
    jsval v = a->arr[0];
    memmove(a->arr, a->arr + 1, sizeof(jsval) * (size_t)(a->alen - 1));
    a->alen--;
    return v;
}
FN(a_unshift) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    int n = a->alen;
    if (!argc) return jn(n);
    jarr_set(J, a, n + argc - 1, UNDEF);
    memmove(a->arr + argc, a->arr, sizeof(jsval) * (size_t)n);
    for (int i = 0; i < argc; i++) a->arr[i] = args[i];
    return jn(a->alen);
}
FN(a_slice) {
    UNUSED;
    jsobj *a = this_arr(J, self), *r = newarr(J);
    int s = rel_index(J, A(0), a->alen, 0), e = rel_index(J, A(1), a->alen, a->alen);
    for (int i = s; i < e; i++) push(J, r, a->arr[i]);
    return jo(r);
}
FN(a_splice) {
    UNUSED;
    jsobj *a = this_arr(J, self), *r = newarr(J);
    int s = rel_index(J, A(0), a->alen, 0);
    int dc = argc < 2 ? a->alen - s : toint(J, args[1]);
    if (argc == 0) dc = 0;
    if (dc < 0) dc = 0;
    if (dc > a->alen - s) dc = a->alen - s;
    for (int i = 0; i < dc; i++) push(J, r, a->arr[s + i]);
    int ins = argc > 2 ? argc - 2 : 0;
    int nl = a->alen - dc + ins;
    jsval *na = ja(J, sizeof(jsval) * (size_t)(nl + 1));
    memcpy(na, a->arr, sizeof(jsval) * (size_t)s);
    for (int i = 0; i < ins; i++) na[s + i] = args[2 + i];
    memcpy(na + s + ins, a->arr + s + dc, sizeof(jsval) * (size_t)(a->alen - s - dc));
    a->arr = na;
    a->alen = nl;
    a->acap = nl + 1;
    return jo(r);
}
FN(a_concat) {
    UNUSED;
    jsobj *a = this_arr(J, self), *r = newarr(J);
    for (int i = 0; i < a->alen; i++) push(J, r, a->arr[i]);
    for (int k = 0; k < argc; k++) {
        if (args[k].t == JS_OBJ && args[k].u.o->kind == O_ARR) { jsobj *b = args[k].u.o; for (int i = 0; i < b->alen; i++) push(J, r, b->arr[i]); }
        else push(J, r, args[k]);
    }
    return jo(r);
}
FN(a_join) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    jsstr *sep = A(0).t == JS_UNDEF ? js_intern(J, ",", 1) : js_tostr(J, A(0));
    if (J->depth > 60) return jsv_s(J->s_empty);
    int total = 0;
    jsstr **parts = ja(J, sizeof(jsstr *) * (size_t)(a->alen + 1));
    for (int i = 0; i < a->alen; i++) {
        jsval v = a->arr[i];
        parts[i] = v.t == JS_UNDEF || v.t == JS_NULL ? J->s_empty : js_tostr(J, v);
        CK;
        total += parts[i]->len + (i ? sep->len : 0);
    }
    char *o = ja(J, (size_t)total + 1);
    int n = 0;
    for (int i = 0; i < a->alen; i++) {
        if (i) { memcpy(o + n, sep->s, (size_t)sep->len); n += sep->len; }
        memcpy(o + n, parts[i]->s, (size_t)parts[i]->len);
        n += parts[i]->len;
    }
    return jsv_s(jstr(J, o, n));
}
FN(a_toString) { return a_join(J, self, 0, 0, data); (void)args; (void)argc; }
FN(a_reverse) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    for (int i = 0, j = a->alen - 1; i < j; i++, j--) { jsval t = a->arr[i]; a->arr[i] = a->arr[j]; a->arr[j] = t; }
    return jo(a);
}
static int index_of(js_t *J, jsobj *a, jsval v, int from, int last, int zero) {
    (void)J;
    if (last) { for (int i = from; i >= 0; i--) if (i < a->alen && jstrict_eq(a->arr[i], v)) return i; return -1; }
    for (int i = from; i < a->alen; i++) if (zero ? jsame_value_zero(a->arr[i], v) : jstrict_eq(a->arr[i], v)) return i;
    return -1;
}
FN(a_indexOf) { UNUSED; jsobj *a = this_arr(J, self); return jn(index_of(J, a, A(0), rel_index(J, A(1), a->alen, 0), 0, 0)); }
FN(a_lastIndexOf) { UNUSED; jsobj *a = this_arr(J, self); return jn(index_of(J, a, A(0), argc > 1 ? rel_index(J, A(1), a->alen, 0) : a->alen - 1, 1, 0)); }
FN(a_includes) { UNUSED; jsobj *a = this_arr(J, self); return jb(index_of(J, a, A(0), rel_index(J, A(1), a->alen, 0), 0, 1) >= 0); }

/* yineleme yardimcisi: mode 0 forEach 1 map 2 filter 3 some 4 every 5 find 6 findIndex 7 findLast 8 findLastIndex 9 flatMap */
static jsval iter_cb(js_t *J, jsval self, jsval *args, int argc, int mode) {
    jsobj *a = this_arr(J, self);
    jsval fn = A(0);
    if (!isfn(fn)) return js_throw(J, "TypeError", "callback is not a function");
    jsobj *r = mode == 1 || mode == 2 || mode == 9 ? newarr(J) : 0;
    int n = a->alen;
    int rev = mode == 7 || mode == 8;
    for (int k = 0; k < n && k < a->alen; k++) {
        int i = rev ? n - 1 - k : k;
        jsval v = a->arr[i];
        jsval ca[3] = { v, jn(i), jo(a) };
        jsval res = jcall(J, fn, A(1), ca, 3);
        CK;
        switch (mode) {
        case 1: jarr_set(J, r, i, res); break;
        case 2: if (js_truthy(res)) push(J, r, v); break;
        case 3: if (js_truthy(res)) return jb(1); break;
        case 4: if (!js_truthy(res)) return jb(0); break;
        case 5: case 7: if (js_truthy(res)) return v; break;
        case 6: case 8: if (js_truthy(res)) return jn(i); break;
        case 9:
            if (res.t == JS_OBJ && res.u.o->kind == O_ARR) for (int q = 0; q < res.u.o->alen; q++) push(J, r, res.u.o->arr[q]);
            else push(J, r, res);
            break;
        }
    }
    switch (mode) {
    case 1: case 2: case 9: return jo(r);
    case 3: return jb(0);
    case 4: return jb(1);
    case 6: case 8: return jn(-1);
    }
    return UNDEF;
}
FN(a_forEach) { UNUSED; return iter_cb(J, self, args, argc, 0); }
FN(a_map) { UNUSED; return iter_cb(J, self, args, argc, 1); }
FN(a_filter) { UNUSED; return iter_cb(J, self, args, argc, 2); }
FN(a_some) { UNUSED; return iter_cb(J, self, args, argc, 3); }
FN(a_every) { UNUSED; return iter_cb(J, self, args, argc, 4); }
FN(a_find) { UNUSED; return iter_cb(J, self, args, argc, 5); }
FN(a_findIndex) { UNUSED; return iter_cb(J, self, args, argc, 6); }
FN(a_findLast) { UNUSED; return iter_cb(J, self, args, argc, 7); }
FN(a_findLastIndex) { UNUSED; return iter_cb(J, self, args, argc, 8); }
FN(a_flatMap) { UNUSED; return iter_cb(J, self, args, argc, 9); }
static jsval reduce(js_t *J, jsval self, jsval *args, int argc, int right) {
    jsobj *a = this_arr(J, self);
    jsval fn = A(0);
    if (!isfn(fn)) return js_throw(J, "TypeError", "callback is not a function");
    int n = a->alen, i = 0;
    jsval acc;
    if (argc > 1) acc = args[1];
    else { if (!n) return js_throw(J, "TypeError", "Reduce of empty array with no initial value"); acc = a->arr[right ? n - 1 : 0]; i = 1; }
    for (; i < n; i++) {
        int k = right ? n - 1 - i : i;
        jsval ca[4] = { acc, a->arr[k], jn(k), jo(a) };
        acc = jcall(J, fn, UNDEF, ca, 4);
        CK;
    }
    return acc;
}
FN(a_reduce) { UNUSED; return reduce(J, self, args, argc, 0); }
FN(a_reduceRight) { UNUSED; return reduce(J, self, args, argc, 1); }
static void flat_into(js_t *J, jsobj *r, jsobj *a, int depth) {
    for (int i = 0; i < a->alen; i++) {
        jsval v = a->arr[i];
        if (depth > 0 && v.t == JS_OBJ && v.u.o->kind == O_ARR) flat_into(J, r, v.u.o, depth - 1);
        else push(J, r, v);
    }
}
FN(a_flat) { UNUSED; jsobj *r = newarr(J); flat_into(J, r, this_arr(J, self), argc ? toint(J, args[0]) : 1); return jo(r); }
FN(a_fill) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    int s = rel_index(J, A(1), a->alen, 0), e = rel_index(J, A(2), a->alen, a->alen);
    for (int i = s; i < e; i++) a->arr[i] = A(0);
    return jo(a);
}
FN(a_at) { UNUSED; jsobj *a = this_arr(J, self); int i = toint(J, A(0)); if (i < 0) i += a->alen; return i >= 0 && i < a->alen ? a->arr[i] : UNDEF; }
static int sort_cmp(js_t *J, jsval fn, jsval a, jsval b) {
    if (a.t == JS_UNDEF) return b.t == JS_UNDEF ? 0 : 1;
    if (b.t == JS_UNDEF) return -1;
    if (isfn(fn)) {
        jsval ca[2] = { a, b };
        jsval r = jcall(J, fn, UNDEF, ca, 2);
        double d = js_tonum(J, r);
        return d < 0 ? -1 : d > 0 ? 1 : 0;
    }
    jsstr *x = js_tostr(J, a), *y = js_tostr(J, b);
    int ml = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->s, y->s, (size_t)ml);
    return c ? c : x->len - y->len;
}
FN(a_sort) {
    UNUSED;
    jsobj *a = this_arr(J, self);
    jsval fn = A(0);
    int n = a->alen;
    /* birlestirmeli siralama (kararli) */
    jsval *tmp = ja(J, sizeof(jsval) * (size_t)(n + 1));
    for (int w = 1; w < n; w *= 2)
        for (int lo = 0; lo < n - w; lo += 2 * w) {
            int mid = lo + w, hi = lo + 2 * w < n ? lo + 2 * w : n, i = lo, j = mid, k = 0;
            while (i < mid && j < hi) { if (sort_cmp(J, fn, a->arr[j], a->arr[i]) < 0) tmp[k++] = a->arr[j++]; else tmp[k++] = a->arr[i++]; CK; }
            while (i < mid) tmp[k++] = a->arr[i++];
            while (j < hi) tmp[k++] = a->arr[j++];
            memcpy(a->arr + lo, tmp, sizeof(jsval) * (size_t)k);
        }
    return jo(a);
}
FN(a_keys) { UNUSED; jsobj *a = this_arr(J, self), *r = newarr(J); for (int i = 0; i < a->alen; i++) push(J, r, jn(i)); return jo(r); }
FN(a_values) { UNUSED; jsobj *a = this_arr(J, self), *r = newarr(J); for (int i = 0; i < a->alen; i++) push(J, r, a->arr[i]); return jo(r); }
FN(a_entries) {
    UNUSED;
    jsobj *a = this_arr(J, self), *r = newarr(J);
    for (int i = 0; i < a->alen; i++) { jsobj *p = newarr(J); push(J, p, jn(i)); push(J, p, a->arr[i]); push(J, r, jo(p)); }
    return jo(r);
}

/* yinelenebilir -> dizi */
jsval jiter_collect(js_t *J, jsval it) {
    if (it.t == JS_OBJ) {
        jsobj *o = it.u.o;
        if (o->kind == O_ARR) return it;
        if (o->kind == O_SET) { jsobj *r = newarr(J); for (int i = 0; i < o->alen; i++) push(J, r, o->arr[i]); return jo(r); }
        if (o->kind == O_MAP) {
            jsobj *r = newarr(J);
            for (int i = 0; i + 1 < o->alen; i += 2) { jsobj *p = newarr(J); push(J, p, o->arr[i]); push(J, p, o->arr[i + 1]); push(J, r, jo(p)); }
            return jo(r);
        }
        jsval f = jget(J, it, js_intern(J, "@@iterator", -1));
        CK;
        jsval iter = it;
        if (isfn(f)) { iter = jcall(J, f, it, 0, 0); CK; }
        jsval nx = jget(J, iter, J->s_next);
        CK;
        if (isfn(nx)) {
            jsobj *r = newarr(J);
            for (int i = 0; i < 1000000; i++) {
                jsval res = jcall(J, nx, iter, 0, 0);
                CK;
                if (res.t != JS_OBJ) break;
                if (js_truthy(jget(J, res, J->s_done))) break;
                push(J, r, jget(J, res, J->s_value));
            }
            return jo(r);
        }
        /* dizi benzeri (NodeList, arguments) */
        jsval len = jget(J, it, J->s_length);
        if (len.t == JS_NUM) return jo(this_arr(J, it));
        return js_throw(J, "TypeError", "object is not iterable");
    }
    if (it.t == JS_STR) {
        jsobj *r = newarr(J);
        jsstr *s = it.u.s;
        for (int i = 0; i < s->len;) {
            int j = i + 1;
            while (j < s->len && ((uint8_t)s->s[j] & 0xC0) == 0x80) j++;
            push(J, r, jsv_s(js_intern(J, s->s + i, j - i)));
            i = j;
        }
        return jo(r);
    }
    return js_throw(J, "TypeError", "value is not iterable");
}

/* ================================================================ String */
static jsstr *this_str(js_t *J, jsval self) {
    if (self.t == JS_STR) return self.u.s;
    if (self.t == JS_OBJ && self.u.o->kind == O_BOX && self.u.o->bthis.t == JS_STR) return self.u.o->bthis.u.s;
    return js_tostr(J, self);
}
/* UTF-8: karakter indeksi <-> bayt konumu */
static int is_ascii(jsstr *s) { for (int i = 0; i < s->len; i++) if ((uint8_t)s->s[i] >= 0x80) return 0; return 1; }
static int cidx_to_byte(jsstr *s, int ci, int ascii) {
    if (ascii) return ci > s->len ? s->len : ci;
    int n = 0;
    for (int i = 0; i < s->len; i++) { if (((uint8_t)s->s[i] & 0xC0) != 0x80) { if (n == ci) return i; n++; } }
    return s->len;
}
static int byte_to_cidx(jsstr *s, int b, int ascii) {
    if (ascii) return b;
    int n = 0;
    for (int i = 0; i < b && i < s->len; i++) if (((uint8_t)s->s[i] & 0xC0) != 0x80) n++;
    return n;
}
static int slen(jsstr *s, int ascii) { return ascii ? s->len : byte_to_cidx(s, s->len, 0); }
static jsval substr_c(js_t *J, jsstr *s, int a, int b, int ascii) {
    int ba = cidx_to_byte(s, a, ascii), bb = cidx_to_byte(s, b, ascii);
    if (bb < ba) bb = ba;
    return jsv_s(jstr(J, s->s + ba, bb - ba));
}
FN(s_ctor) {
    UNUSED;
    jsval v = jsv_s(argc ? js_tostr(J, args[0]) : J->s_empty);
    if (js_constructing && self.t == JS_OBJ) { self.u.o->kind = O_BOX; self.u.o->bthis = v; return self; }
    return v;
}
FN(s_fromCharCode) {
    UNUSED;
    char *o = ja(J, (size_t)argc * 4 + 1);
    int n = 0;
    for (int i = 0; i < argc; i++) {
        uint32_t c = (uint32_t)toint(J, args[i]) & 0xFFFF;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < argc) {
            uint32_t lo = (uint32_t)toint(J, args[i + 1]) & 0xFFFF;
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i++; }
        }
        if (c < 0x80) o[n++] = (char)c;
        else if (c < 0x800) { o[n++] = (char)(0xC0 | c >> 6); o[n++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { o[n++] = (char)(0xE0 | c >> 12); o[n++] = (char)(0x80 | (c >> 6 & 63)); o[n++] = (char)(0x80 | (c & 63)); }
        else { o[n++] = (char)(0xF0 | c >> 18); o[n++] = (char)(0x80 | (c >> 12 & 63)); o[n++] = (char)(0x80 | (c >> 6 & 63)); o[n++] = (char)(0x80 | (c & 63)); }
    }
    return jsv_s(jstr(J, o, n));
}
static uint32_t utf8_decode(const char *s, int len, int *used) {
    uint8_t c = (uint8_t)s[0];
    if (c < 0x80 || len < 2) { *used = 1; return c; }
    if (c < 0xE0) { *used = 2; return (uint32_t)(c & 31) << 6 | ((uint8_t)s[1] & 63); }
    if (c < 0xF0 || len < 4) { *used = 3; return len < 3 ? c : (uint32_t)(c & 15) << 12 | (uint32_t)((uint8_t)s[1] & 63) << 6 | ((uint8_t)s[2] & 63); }
    *used = 4;
    return (uint32_t)(c & 7) << 18 | (uint32_t)((uint8_t)s[1] & 63) << 12 | (uint32_t)((uint8_t)s[2] & 63) << 6 | ((uint8_t)s[3] & 63);
}
FN(sp_charAt) { UNUSED; jsstr *s = this_str(J, self); int a = is_ascii(s), i = toint(J, A(0)); if (i < 0 || i >= slen(s, a)) return jsv_s(J->s_empty); return substr_c(J, s, i, i + 1, a); }
FN(sp_charCodeAt) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int a = is_ascii(s), i = toint(J, A(0));
    if (i < 0 || i >= slen(s, a)) return jn(0.0 / 0.0);
    int b = cidx_to_byte(s, i, a), u;
    uint32_t c = utf8_decode(s->s + b, s->len - b, &u);
    return jn(c > 0xFFFF ? 0xD800 + ((c - 0x10000) >> 10) : c);
}
FN(sp_codePointAt) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int a = is_ascii(s), i = toint(J, A(0));
    if (i < 0 || i >= slen(s, a)) return UNDEF;
    int b = cidx_to_byte(s, i, a), u;
    return jn(utf8_decode(s->s + b, s->len - b, &u));
}
static int find_sub(jsstr *s, jsstr *t, int from) {
    if (from < 0) from = 0;
    for (int i = from; i + t->len <= s->len; i++) if (!memcmp(s->s + i, t->s, (size_t)t->len)) return i;
    return -1;
}
FN(sp_indexOf) {
    UNUSED;
    jsstr *s = this_str(J, self), *t = js_tostr(J, A(0));
    int a = is_ascii(s);
    int r = find_sub(s, t, cidx_to_byte(s, toint(J, A(1)), a));
    return jn(r < 0 ? -1 : byte_to_cidx(s, r, a));
}
FN(sp_lastIndexOf) {
    UNUSED;
    jsstr *s = this_str(J, self), *t = js_tostr(J, A(0));
    int a = is_ascii(s);
    for (int i = s->len - t->len; i >= 0; i--) if (!memcmp(s->s + i, t->s, (size_t)t->len)) return jn(byte_to_cidx(s, i, a));
    return jn(-1);
}
FN(sp_includes) { UNUSED; jsstr *s = this_str(J, self); return jb(find_sub(s, js_tostr(J, A(0)), cidx_to_byte(s, toint(J, A(1)), is_ascii(s))) >= 0); }
FN(sp_startsWith) {
    UNUSED;
    jsstr *s = this_str(J, self), *t = js_tostr(J, A(0));
    int p = cidx_to_byte(s, toint(J, A(1)), is_ascii(s));
    return jb(p + t->len <= s->len && !memcmp(s->s + p, t->s, (size_t)t->len));
}
FN(sp_endsWith) {
    UNUSED;
    jsstr *s = this_str(J, self), *t = js_tostr(J, A(0));
    int e = argc > 1 && args[1].t != JS_UNDEF ? cidx_to_byte(s, toint(J, args[1]), is_ascii(s)) : s->len;
    return jb(e - t->len >= 0 && !memcmp(s->s + e - t->len, t->s, (size_t)t->len));
}
FN(sp_slice) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int a = is_ascii(s), l = slen(s, a);
    return substr_c(J, s, rel_index(J, A(0), l, 0), rel_index(J, A(1), l, l), a);
}
FN(sp_substring) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int a = is_ascii(s), l = slen(s, a);
    int x = toint(J, A(0)), y = A(1).t == JS_UNDEF ? l : toint(J, A(1));
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > l) x = l;
    if (y > l) y = l;
    if (x > y) { int t = x; x = y; y = t; }
    return substr_c(J, s, x, y, a);
}
FN(sp_substr) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int a = is_ascii(s), l = slen(s, a);
    int x = rel_index(J, A(0), l, 0), n = A(1).t == JS_UNDEF ? l - x : toint(J, A(1));
    if (n < 0) n = 0;
    if (x + n > l) n = l - x;
    return substr_c(J, s, x, x + n, a);
}
static jsval case_conv(js_t *J, jsstr *s, int up) {
    char *o = ja(J, (size_t)s->len + 1);
    int n = 0;
    for (int i = 0; i < s->len; i++) {
        uint8_t c = (uint8_t)s->s[i];
        /* Turkce harfler (UTF-8): ç ğ ı ö ş ü / Ç Ğ İ Ö Ş Ü */
        if (c == 0xC3 && i + 1 < s->len) {
            uint8_t d = (uint8_t)s->s[i + 1];
            if (up && d >= 0xA0 && d <= 0xBE && d != 0xB7) d -= 0x20;
            else if (!up && d >= 0x80 && d <= 0x9E && d != 0x97) d += 0x20;
            o[n++] = (char)c; o[n++] = (char)d; i++; continue;
        }
        if (c == 0xC4 || c == 0xC5) {
            if (i + 1 < s->len) {
                uint8_t d = (uint8_t)s->s[i + 1];
                if (c == 0xC4 && d == 0xB1 && up) { o[n++] = 'I'; i++; continue; }          /* ı -> I */
                if (c == 0xC4 && d == 0xB0 && !up) { o[n++] = 'i'; o[n++] = (char)0xCC; o[n++] = (char)0x87; i++; continue; }
                if (d >= 0x80 && d <= 0xBF) { if (up && (d & 1)) d--; else if (!up && !(d & 1)) d++; }
                o[n++] = (char)c; o[n++] = (char)d; i++; continue;
            }
        }
        o[n++] = (char)(up ? (c >= 'a' && c <= 'z' ? c - 32 : c) : (c >= 'A' && c <= 'Z' ? c + 32 : c));
    }
    return jsv_s(jstr(J, o, n));
}
FN(sp_toLowerCase) { UNUSED; return case_conv(J, this_str(J, self), 0); }
FN(sp_toUpperCase) { UNUSED; return case_conv(J, this_str(J, self), 1); }
static int is_ws(const char *p, const char *e) {
    uint8_t c = (uint8_t)*p;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') return 1;
    if (c == 0xC2 && p + 1 < e && (uint8_t)p[1] == 0xA0) return 2;
    if (c == 0xEF && p + 2 < e && (uint8_t)p[1] == 0xBB && (uint8_t)p[2] == 0xBF) return 3;
    if (c == 0xE2 && p + 2 < e && (uint8_t)p[1] == 0x80 && ((uint8_t)p[2] <= 0x8A || (uint8_t)p[2] == 0xA8 || (uint8_t)p[2] == 0xA9 || (uint8_t)p[2] == 0xAF)) return 3;
    return 0;
}
static jsval trim(js_t *J, jsstr *s, int l, int r) {
    const char *b = s->s, *e = s->s + s->len;
    int k;
    if (l) while (b < e && (k = is_ws(b, e))) b += k;
    if (r) while (e > b && ((uint8_t)e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r' || e[-1] == '\f' || e[-1] == '\v' ||
                            (e - b >= 2 && (uint8_t)e[-2] == 0xC2 && (uint8_t)e[-1] == 0xA0))) e -= (uint8_t)e[-1] == 0xA0 && e - b >= 2 && (uint8_t)e[-2] == 0xC2 ? 2 : 1;
    return jsv_s(jstr(J, b, (int)(e - b)));
}
FN(sp_trim) { UNUSED; return trim(J, this_str(J, self), 1, 1); }
FN(sp_trimStart) { UNUSED; return trim(J, this_str(J, self), 1, 0); }
FN(sp_trimEnd) { UNUSED; return trim(J, this_str(J, self), 0, 1); }
FN(sp_repeat) {
    UNUSED;
    jsstr *s = this_str(J, self);
    int n = toint(J, A(0));
    if (n < 0) return js_throw(J, "RangeError", "Invalid count value");
    if ((long)n * s->len > (8 << 20)) return js_throw(J, "RangeError", "Invalid string length");
    char *o = ja(J, (size_t)(n * s->len) + 1);
    for (int i = 0; i < n; i++) memcpy(o + i * s->len, s->s, (size_t)s->len);
    return jsv_s(jstr(J, o, n * s->len));
}
static jsval pad(js_t *J, jsval self, jsval *args, int argc, int start) {
    jsstr *s = this_str(J, self);
    int target = toint(J, A(0)), l = slen(s, is_ascii(s));
    jsstr *f = argc > 1 && args[1].t != JS_UNDEF ? js_tostr(J, args[1]) : js_intern(J, " ", 1);
    if (target <= l || !f->len || target > (1 << 20)) return jsv_s(s);
    int need = target - l;
    char *o = ja(J, (size_t)(need * 4 + s->len) + 1);
    int n = 0;
    if (!start) { memcpy(o, s->s, (size_t)s->len); n = s->len; }
    for (int i = 0; i < need; i++) o[n++] = f->s[i % f->len];
    if (start) { memcpy(o + n, s->s, (size_t)s->len); n += s->len; }
    return jsv_s(jstr(J, o, n));
}
FN(sp_padStart) { UNUSED; return pad(J, self, args, argc, 1); }
FN(sp_padEnd) { UNUSED; return pad(J, self, args, argc, 0); }
FN(sp_toString) { UNUSED; return jsv_s(this_str(J, self)); }
FN(sp_concat) { UNUSED; jsstr *r = this_str(J, self); for (int i = 0; i < argc; i++) r = jstr_cat(J, r, js_tostr(J, args[i])); return jsv_s(r); }
FN(sp_at) { UNUSED; jsstr *s = this_str(J, self); int a = is_ascii(s), l = slen(s, a), i = toint(J, A(0)); if (i < 0) i += l; if (i < 0 || i >= l) return UNDEF; return substr_c(J, s, i, i + 1, a); }
FN(sp_localeCompare) {
    UNUSED;
    jsstr *a = this_str(J, self), *b = js_tostr(J, A(0));
    int ml = a->len < b->len ? a->len : b->len;
    int c = memcmp(a->s, b->s, (size_t)ml);
    if (!c) c = a->len - b->len;
    return jn(c < 0 ? -1 : c > 0 ? 1 : 0);
}
FN(sp_normalize) { UNUSED; return jsv_s(this_str(J, self)); }

/* ================================================================ RegExp (geri izlemeli) */
/* desen dogrudan yorumlanir; gruplar en fazla 20 */
#define RX_MAXG 20
typedef struct {
    const char *src; int slen;            /* desen */
    const char *in; int ilen;             /* girdi */
    int icase, multi, dotall;
    int caps[RX_MAXG * 2];
    int ncap;
    long budget;
} RX;

static int rx_alt(RX *r, int pi, int pe, int si, int *out, int depth);

static int rx_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int is_word(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

/* tek ogenin sonu (grup/sinif/kacis dahil) */
static int rx_atom_end(RX *r, int pi, int pe) {
    const char *p = r->src;
    if (p[pi] == '\\') return pi + 2 <= pe ? pi + 2 : pe;
    if (p[pi] == '[') {
        int i = pi + 1;
        if (i < pe && p[i] == '^') i++;
        if (i < pe && p[i] == ']') i++;
        while (i < pe && p[i] != ']') { if (p[i] == '\\') i++; i++; }
        return i < pe ? i + 1 : pe;
    }
    if (p[pi] == '(') {
        int d = 0, i = pi;
        while (i < pe) {
            if (p[i] == '\\') { i += 2; continue; }
            if (p[i] == '[') { i = rx_atom_end(r, i, pe); continue; }
            if (p[i] == '(') d++;
            else if (p[i] == ')') { if (!--d) return i + 1; }
            i++;
        }
        return pe;
    }
    /* UTF-8 cok baytli karakter */
    int i = pi + 1;
    while (i < pe && ((uint8_t)p[i] & 0xC0) == 0x80) i++;
    return i;
}

static int class_esc(int e, int c) {
    switch (e) {
    case 'd': return c >= '0' && c <= '9';
    case 'D': return !(c >= '0' && c <= '9');
    case 'w': return is_word(c);
    case 'W': return !is_word(c);
    case 's': return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == 0xA0;
    case 'S': return !(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v' || c == 0xA0);
    }
    return -1;
}
static int esc_char(const char *p, int *adv) {
    *adv = 2;
    switch (p[1]) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case 'v': return '\v';
    case '0': return 0;
    case 'x': *adv = 4; return hx(p[2]) * 16 + hx(p[3]);
    case 'u':
        if (p[2] == '{') { int v = 0, i = 3; while (p[i] && p[i] != '}') v = v * 16 + hx(p[i++]); *adv = i + 1; return v; }
        *adv = 6; return hx(p[2]) << 12 | hx(p[3]) << 8 | hx(p[4]) << 4 | hx(p[5]);
    }
    return (uint8_t)p[1];
}

/* girdi karakteri (kod noktasi) */
static int in_char(RX *r, int si, int *len) {
    int u;
    uint32_t c = utf8_decode(r->in + si, r->ilen - si, &u);
    *len = u;
    return (int)c;
}

static int class_match(RX *r, int pi, int pe, int c) {
    const char *p = r->src;
    int i = pi + 1, neg = 0, ok = 0;
    if (i < pe && p[i] == '^') { neg = 1; i++; }
    int first = 1;
    while (i < pe && (p[i] != ']' || first)) {
        first = 0;
        int lo, adv = 1;
        if (p[i] == '\\') {
            int ce = class_esc(p[i + 1], c);
            if (ce >= 0) { if (ce) ok = 1; i += 2; continue; }
            lo = esc_char(p + i, &adv);
            if (p[i + 1] == 'b') lo = 8;
        } else { int u; lo = (int)utf8_decode(p + i, pe - i, &u); adv = u; }
        i += adv;
        int hi = lo;
        if (i + 1 < pe && p[i] == '-' && p[i + 1] != ']') {
            i++;
            if (p[i] == '\\') { hi = esc_char(p + i, &adv); i += adv; }
            else { int u; hi = (int)utf8_decode(p + i, pe - i, &u); i += u; }
        }
        if (c >= lo && c <= hi) ok = 1;
        else if (r->icase && ((rx_lower(c) >= rx_lower(lo) && rx_lower(c) <= rx_lower(hi)) ||
                              (c >= 'a' && c <= 'z' && c - 32 >= lo && c - 32 <= hi))) ok = 1;
    }
    return ok ^ neg;
}

/* tek ogeyi si'de eslestir; yeni konum ya da -1 (gruplar icin k: devami) */
static int rx_atom1(RX *r, int pi, int ae, int si) {
    const char *p = r->src;
    if (si > r->ilen) return -1;
    char c0 = p[pi];
    if (c0 == '.') {
        if (si >= r->ilen) return -1;
        int l, c = in_char(r, si, &l);
        if (!r->dotall && (c == '\n' || c == '\r')) return -1;
        return si + l;
    }
    if (c0 == '[') {
        if (si >= r->ilen) return -1;
        int l, c = in_char(r, si, &l);
        return class_match(r, pi, ae, c) ? si + l : -1;
    }
    if (c0 == '\\') {
        int e = p[pi + 1];
        if (e >= '1' && e <= '9') {                         /* geri basvuru */
            int g = e - '0';
            if (g >= r->ncap || r->caps[g * 2] < 0) return si;
            int l = r->caps[g * 2 + 1] - r->caps[g * 2];
            if (si + l > r->ilen || memcmp(r->in + si, r->in + r->caps[g * 2], (size_t)l)) return -1;
            return si + l;
        }
        if (si >= r->ilen) return -1;
        int l, c = in_char(r, si, &l);
        int ce = class_esc(e, c);
        if (ce >= 0) return ce ? si + l : -1;
        int adv, ch = esc_char(p + pi, &adv);
        if (ch == c || (r->icase && rx_lower(ch) == rx_lower(c))) return si + l;
        return -1;
    }
    /* duz karakter (UTF-8 dizisi) */
    int n = ae - pi;
    if (si + n > r->ilen) return -1;
    if (r->icase && n == 1) return rx_lower((uint8_t)r->in[si]) == rx_lower((uint8_t)c0) ? si + 1 : -1;
    return memcmp(r->in + si, p + pi, (size_t)n) ? -1 : si + n;
}

static int group_index(RX *r, int pi) {   /* pi'deki '(' kacinci yakalayici grup */
    int g = 0;
    const char *p = r->src;
    for (int i = 0; i < pi; i++) {
        if (p[i] == '\\') { i++; continue; }
        if (p[i] == '[') { i = rx_atom_end(r, i, r->slen) - 1; continue; }
        if (p[i] == '(' && !(p[i + 1] == '?' && p[i + 2] != '<')) g++;
        else if (p[i] == '(' && p[i + 1] == '?' && p[i + 2] == '<' && p[i + 3] != '=' && p[i + 3] != '!') g++;
    }
    return g + 1;
}

/* dizi eslestirme: pi..pe ogelerini si'den eslestir, sonra devam yok (son konum out) */
static int rx_seq(RX *r, int pi, int pe, int si, int *out, int depth) {
    if (--r->budget < 0 || depth > 2000) return 0;
    const char *p = r->src;
    if (pi >= pe) { *out = si; return 1; }
    char c = p[pi];
    if (c == '^') {
        if (si == 0 || (r->multi && (r->in[si - 1] == '\n'))) return rx_seq(r, pi + 1, pe, si, out, depth + 1);
        return 0;
    }
    if (c == '$') {
        if (si == r->ilen || (r->multi && r->in[si] == '\n')) return rx_seq(r, pi + 1, pe, si, out, depth + 1);
        return 0;
    }
    if (c == '\\' && (p[pi + 1] == 'b' || p[pi + 1] == 'B')) {
        int a = si > 0 && is_word((uint8_t)r->in[si - 1]), b = si < r->ilen && is_word((uint8_t)r->in[si]);
        if ((a != b) == (p[pi + 1] == 'b')) return rx_seq(r, pi + 2, pe, si, out, depth + 1);
        return 0;
    }
    int ae = rx_atom_end(r, pi, pe);
    /* niceleyici */
    int mn = 1, mx = 1, lazy = 0, qe = ae;
    if (qe < pe) {
        if (p[qe] == '*') { mn = 0; mx = 1 << 30; qe++; }
        else if (p[qe] == '+') { mn = 1; mx = 1 << 30; qe++; }
        else if (p[qe] == '?') { mn = 0; mx = 1; qe++; }
        else if (p[qe] == '{' && qe + 1 < pe && p[qe + 1] >= '0' && p[qe + 1] <= '9') {
            int i = qe + 1, a = 0, b;
            while (i < pe && p[i] >= '0' && p[i] <= '9') a = a * 10 + (p[i++] - '0');
            b = a;
            if (i < pe && p[i] == ',') { i++; if (i < pe && p[i] == '}') b = 1 << 30; else { b = 0; while (i < pe && p[i] >= '0' && p[i] <= '9') b = b * 10 + (p[i++] - '0'); } }
            if (i < pe && p[i] == '}') { mn = a; mx = b; qe = i + 1; }
        }
        if (qe != ae && qe < pe && p[qe] == '?') { lazy = 1; qe++; }
    }
    if (c == '(') {
        int inner = pi + 1, cap = -1, look = 0;
        if (p[inner] == '?') {
            if (p[inner + 1] == ':') inner += 2;
            else if (p[inner + 1] == '=' || p[inner + 1] == '!') { look = p[inner + 1] == '=' ? 1 : 2; inner += 2; }
            else if (p[inner + 1] == '<' && (p[inner + 2] == '=' || p[inner + 2] == '!')) { look = 3; inner += 3; }
            else if (p[inner + 1] == '<') { cap = group_index(r, pi); while (inner < ae && p[inner] != '>') inner++; inner++; }
        } else cap = group_index(r, pi);
        int ie = ae - 1;
        if (look) {
            if (look == 3) return rx_seq(r, qe, pe, si, out, depth + 1);   /* geriye bakis: yok say */
            int tmp, saved[RX_MAXG * 2];
            memcpy(saved, r->caps, sizeof saved);
            int m = rx_alt(r, inner, ie, si, &tmp, depth + 1);
            if (look == 2) memcpy(r->caps, saved, sizeof saved);
            if ((look == 1) != !!m) return 0;
            return rx_seq(r, qe, pe, si, out, depth + 1);
        }
        /* grup tekrari: ozyinelemeli */
        struct { int pi, ie, qe, pe, cap, mn, mx, lazy; } g = { inner, ie, qe, pe, cap, mn, mx, lazy };
        (void)g;
        int count = 0, pos = si;
        int stackpos[64];
        /* aç gozlu: olabildigince tekrar, sonra geri izle (en fazla 64 kayit) */
        if (!lazy) {
            int sc[RX_MAXG * 2];
            memcpy(sc, r->caps, sizeof sc);
            stackpos[0] = pos;
            while (count < mx && count < 63) {
                int np;
                if (!rx_alt(r, inner, ie, pos, &np, depth + 1)) break;
                if (cap > 0 && cap < RX_MAXG) { r->caps[cap * 2] = pos; r->caps[cap * 2 + 1] = np; }
                if (np == pos && count >= mn) break;
                pos = np;
                stackpos[++count] = pos;
            }
            while (count >= mn) {
                if (rx_seq(r, qe, pe, stackpos[count], out, depth + 1)) return 1;
                if (count == 0) break;
                count--;
                if (cap > 0 && cap < RX_MAXG && count == 0) { r->caps[cap * 2] = sc[cap * 2]; r->caps[cap * 2 + 1] = sc[cap * 2 + 1]; }
                else if (cap > 0 && cap < RX_MAXG && count > 0) {   /* son yakalamayi yeniden kur */
                    int np;
                    if (rx_alt(r, inner, ie, stackpos[count - 1], &np, depth + 1)) { r->caps[cap * 2] = stackpos[count - 1]; r->caps[cap * 2 + 1] = np; }
                }
            }
            return 0;
        }
        for (;;) {
            if (count >= mn && rx_seq(r, qe, pe, pos, out, depth + 1)) return 1;
            if (count >= mx) return 0;
            int np;
            if (!rx_alt(r, inner, ie, pos, &np, depth + 1) || np == pos) return 0;
            if (cap > 0 && cap < RX_MAXG) { r->caps[cap * 2] = pos; r->caps[cap * 2 + 1] = np; }
            pos = np;
            count++;
        }
    }
    if (mn == 1 && mx == 1) {
        int np = rx_atom1(r, pi, ae, si);
        if (np < 0) return 0;
        return rx_seq(r, qe, pe, np, out, depth + 1);
    }
    /* basit oge tekrari */
    if (!lazy) {
        int pos[1024], k = 0;
        pos[0] = si;
        int cur = si;
        int cnt = 0;
        while (cnt < mx) {
            int np = rx_atom1(r, pi, ae, cur);
            if (np < 0 || np == cur) break;
            cur = np;
            cnt++;
            if (k < 1023) pos[++k] = cur;
            else { pos[k] = cur; }
        }
        for (int i = k; i >= 0 && i >= mn; i--) {
            if (i < mn) break;
            if (rx_seq(r, qe, pe, pos[i], out, depth + 1)) return 1;
            if (r->budget < 0) return 0;
        }
        return 0;
    }
    int cur = si, cnt = 0;
    for (;;) {
        if (cnt >= mn && rx_seq(r, qe, pe, cur, out, depth + 1)) return 1;
        if (cnt >= mx) return 0;
        int np = rx_atom1(r, pi, ae, cur);
        if (np < 0 || np == cur) return 0;
        cur = np;
        cnt++;
    }
}

/* alternatifler: '|' ile bolunmus */
static int rx_alt(RX *r, int pi, int pe, int si, int *out, int depth) {
    const char *p = r->src;
    int start = pi;
    for (int i = pi; i <= pe; ) {
        if (i == pe || p[i] == '|') {
            if (rx_seq(r, start, i, si, out, depth + 1)) return 1;
            if (i == pe) break;
            start = ++i;
            continue;
        }
        i = (p[i] == '\\' || p[i] == '[' || p[i] == '(') ? rx_atom_end(r, i, pe) : i + 1;
    }
    return 0;
}

static int count_groups(const char *p, int n) {
    int g = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] == '\\') { i++; continue; }
        if (p[i] == '[') { while (i < n && p[i] != ']') { if (p[i] == '\\') i++; i++; } continue; }
        if (p[i] == '(' && !(i + 1 < n && p[i + 1] == '?' && !(i + 2 < n && p[i + 2] == '<' && i + 3 < n && p[i + 3] != '=' && p[i + 3] != '!'))) g++;
    }
    return g;
}

/* si'den itibaren ilk eslesme; caps doldurulur */
static int rx_exec(jsobj *re, jsstr *in, int from, int *caps, int *ncap) {
    RX r;
    memset(&r, 0, sizeof r);
    r.src = re->src->s;
    r.slen = re->src->len;
    r.in = in->s;
    r.ilen = in->len;
    r.icase = !!(re->rflags & 2);
    r.multi = !!(re->rflags & 4);
    r.dotall = !!(re->rflags & 8);
    r.ncap = count_groups(r.src, r.slen) + 1;
    if (r.ncap > RX_MAXG) r.ncap = RX_MAXG;
    r.budget = 2000000;
    int sticky = !!(re->rflags & 16);
    for (int s = from; s <= in->len; s++) {
        if (s > from && ((uint8_t)in->s[s] & 0xC0) == 0x80) continue;
        for (int i = 0; i < RX_MAXG * 2; i++) r.caps[i] = -1;
        int end;
        if (rx_alt(&r, 0, r.slen, s, &end, 0)) {
            r.caps[0] = s;
            r.caps[1] = end;
            memcpy(caps, r.caps, sizeof r.caps);
            *ncap = r.ncap;
            return 1;
        }
        if (sticky || r.budget < 0) break;
    }
    return 0;
}

jsval jregex_new(js_t *J, jsstr *src, jsstr *flags) {
    jsobj *re = jnew(J, O_REGEX, J->regexp_proto);
    re->src = src;
    for (int i = 0; flags && i < flags->len; i++)
        switch (flags->s[i]) { case 'g': re->rflags |= 1; break; case 'i': re->rflags |= 2; break; case 'm': re->rflags |= 4; break; case 's': re->rflags |= 8; break; case 'y': re->rflags |= 16; break; }
    return jo(re);
}

static jsval match_obj(js_t *J, jsstr *in, int *caps, int ncap) {
    jsobj *m = newarr(J);
    for (int g = 0; g < ncap; g++) push(J, m, caps[g * 2] >= 0 ? jsv_s(jstr(J, in->s + caps[g * 2], caps[g * 2 + 1] - caps[g * 2])) : UNDEF);
    js_setk(J, m, J->s_index, jn(byte_to_cidx(in, caps[0], is_ascii(in))));
    js_setk(J, m, J->s_input, jsv_s(in));
    js_setp(J, m, "groups", UNDEF);
    return jo(m);
}

FN(re_ctor) {
    UNUSED;
    jsval p = A(0);
    if (p.t == JS_OBJ && p.u.o->kind == O_REGEX) return jregex_new(J, p.u.o->src, argc > 1 ? js_tostr(J, args[1]) : 0);
    return jregex_new(J, p.t == JS_UNDEF ? js_intern(J, "(?:)", -1) : js_tostr(J, p), argc > 1 && args[1].t != JS_UNDEF ? js_tostr(J, args[1]) : 0);
}
static jsval re_exec_impl(js_t *J, jsval self, jsstr *in) {
    if (self.t != JS_OBJ || self.u.o->kind != O_REGEX) return js_throw(J, "TypeError", "not a RegExp");
    jsobj *re = self.u.o;
    int glob = re->rflags & 17;
    int from = 0;
    if (glob) {
        jsval li = jget(J, self, J->s_lastIndex);
        from = cidx_to_byte(in, toint(J, li), is_ascii(in));
        if (from > in->len) { js_setk(J, re, J->s_lastIndex, jn(0)); return JNULLV; }
    }
    int caps[RX_MAXG * 2], nc;
    if (!rx_exec(re, in, from, caps, &nc)) { if (glob) js_setk(J, re, J->s_lastIndex, jn(0)); return JNULLV; }
    if (glob) js_setk(J, re, J->s_lastIndex, jn(byte_to_cidx(in, caps[1] == caps[0] ? caps[1] + 1 : caps[1], is_ascii(in))));
    return match_obj(J, in, caps, nc);
}
FN(re_exec) { UNUSED; return re_exec_impl(J, self, js_tostr(J, A(0))); }
FN(re_test) { UNUSED; jsval r = re_exec_impl(J, self, js_tostr(J, A(0))); return jb(r.t == JS_OBJ); }
FN(re_toString) {
    UNUSED;
    if (self.t != JS_OBJ || self.u.o->kind != O_REGEX) return S(J, "/(?:)/");
    jsobj *re = self.u.o;
    char f[8];
    int n = 0;
    if (re->rflags & 1) f[n++] = 'g';
    if (re->rflags & 2) f[n++] = 'i';
    if (re->rflags & 4) f[n++] = 'm';
    f[n] = 0;
    jsstr *r = jstr_cat(J, jstr_cat(J, js_intern(J, "/", 1), re->src), js_intern(J, "/", 1));
    return jsv_s(jstr_cat(J, r, jstr(J, f, n)));
}
static int re_get(js_t *J, jsobj *o, jsstr *k, jsval *out) {
    if (o->kind != O_REGEX) return 0;
    if (js_streq(k, "source")) { *out = jsv_s(o->src); return 1; }
    if (js_streq(k, "global")) { *out = jb(o->rflags & 1); return 1; }
    if (js_streq(k, "ignoreCase")) { *out = jb(o->rflags & 2); return 1; }
    if (js_streq(k, "multiline")) { *out = jb(o->rflags & 4); return 1; }
    if (js_streq(k, "flags")) { char f[8]; int n = 0; if (o->rflags & 1) f[n++] = 'g'; if (o->rflags & 2) f[n++] = 'i'; if (o->rflags & 4) f[n++] = 'm'; if (o->rflags & 8) f[n++] = 's'; *out = jsv_s(jstr(J, f, n)); return 1; }
    if (k == J->s_lastIndex) { struct prop *p = jfind(o, k); *out = p ? p->v : jn(0); return 1; }
    return 0;
}
static const struct js_hostclass re_class = { "RegExp", re_get, 0 };

/* String.replace / replaceAll */
static jsstr *expand_repl(js_t *J, jsstr *rep, jsstr *in, int *caps, int nc) {
    jsstr *r = J->s_empty;
    int b = 0;
    for (int i = 0; i < rep->len; i++) {
        if (rep->s[i] != '$' || i + 1 >= rep->len) continue;
        char c = rep->s[i + 1];
        jsstr *ins = 0;
        int skip = 2;
        if (c == '$') ins = js_intern(J, "$", 1);
        else if (c == '&') ins = jstr(J, in->s + caps[0], caps[1] - caps[0]);
        else if (c == '`') ins = jstr(J, in->s, caps[0]);
        else if (c == '\'') ins = jstr(J, in->s + caps[1], in->len - caps[1]);
        else if (c >= '0' && c <= '9') {
            int g = c - '0';
            if (i + 2 < rep->len && rep->s[i + 2] >= '0' && rep->s[i + 2] <= '9' && g * 10 + (rep->s[i + 2] - '0') < nc) { g = g * 10 + (rep->s[i + 2] - '0'); skip = 3; }
            if (g >= 1 && g < nc) ins = caps[g * 2] >= 0 ? jstr(J, in->s + caps[g * 2], caps[g * 2 + 1] - caps[g * 2]) : J->s_empty;
        }
        if (!ins) continue;
        r = jstr_cat(J, r, jstr(J, rep->s + b, i - b));
        r = jstr_cat(J, r, ins);
        i += skip - 1;
        b = i + 1;
    }
    return jstr_cat(J, r, jstr(J, rep->s + b, rep->len - b));
}
static jsval do_replace(js_t *J, jsval self, jsval *args, int argc, int all) {
    jsstr *in = this_str(J, self);
    jsval pat = A(0), rep = A(1);
    int isre = pat.t == JS_OBJ && pat.u.o->kind == O_REGEX;
    int global = all || (isre && (pat.u.o->rflags & 1));
    jsstr *reps = isfn(rep) ? 0 : js_tostr(J, rep);
    jsstr *out = J->s_empty;
    int pos = 0, last = 0;
    jsstr *ps = isre ? 0 : js_tostr(J, pat);
    for (int iter = 0; iter < 100000; iter++) {
        int caps[RX_MAXG * 2], nc = 1;
        if (isre) { if (!rx_exec(pat.u.o, in, pos, caps, &nc)) break; }
        else {
            int f = find_sub(in, ps, pos);
            if (f < 0) break;
            caps[0] = f; caps[1] = f + ps->len;
        }
        out = jstr_cat(J, out, jstr(J, in->s + last, caps[0] - last));
        jsstr *ins;
        if (reps) ins = expand_repl(J, reps, in, caps, nc);
        else {
            jsval ca[RX_MAXG + 2];
            int n = 0;
            for (int g = 0; g < nc && n < RX_MAXG; g++) ca[n++] = caps[g * 2] >= 0 ? jsv_s(jstr(J, in->s + caps[g * 2], caps[g * 2 + 1] - caps[g * 2])) : UNDEF;
            ca[n++] = jn(byte_to_cidx(in, caps[0], is_ascii(in)));
            ca[n++] = jsv_s(in);
            jsval *h = ja(J, sizeof(jsval) * (size_t)n);
            memcpy(h, ca, sizeof(jsval) * (size_t)n);
            jsval r = jcall(J, rep, UNDEF, h, n);
            CK;
            ins = js_tostr(J, r);
        }
        out = jstr_cat(J, out, ins);
        last = caps[1];
        pos = caps[1] == caps[0] ? caps[1] + 1 : caps[1];
        if (!global || pos > in->len) break;
    }
    if (last < in->len) out = jstr_cat(J, out, jstr(J, in->s + last, in->len - last));
    return jsv_s(out);
}
FN(sp_replace) { UNUSED; return do_replace(J, self, args, argc, 0); }
FN(sp_replaceAll) { UNUSED; return do_replace(J, self, args, argc, 1); }
FN(sp_match) {
    UNUSED;
    jsstr *in = this_str(J, self);
    jsval re = A(0);
    if (re.t != JS_OBJ || re.u.o->kind != O_REGEX) re = jregex_new(J, re.t == JS_UNDEF ? J->s_empty : js_tostr(J, re), 0);
    if (!(re.u.o->rflags & 1)) { js_setk(J, re.u.o, J->s_lastIndex, jn(0)); return re_exec_impl(J, re, in); }
    jsobj *r = newarr(J);
    int pos = 0, caps[RX_MAXG * 2], nc;
    while (pos <= in->len && rx_exec(re.u.o, in, pos, caps, &nc)) {
        push(J, r, jsv_s(jstr(J, in->s + caps[0], caps[1] - caps[0])));
        pos = caps[1] == caps[0] ? caps[1] + 1 : caps[1];
    }
    return r->alen ? jo(r) : JNULLV;
}
FN(sp_matchAll) {
    UNUSED;
    jsstr *in = this_str(J, self);
    jsval re = A(0);
    if (re.t != JS_OBJ || re.u.o->kind != O_REGEX) re = jregex_new(J, js_tostr(J, re), js_intern(J, "g", 1));
    jsobj *r = newarr(J);
    int pos = 0, caps[RX_MAXG * 2], nc;
    while (pos <= in->len && rx_exec(re.u.o, in, pos, caps, &nc)) {
        push(J, r, match_obj(J, in, caps, nc));
        pos = caps[1] == caps[0] ? caps[1] + 1 : caps[1];
    }
    return jo(r);
}
FN(sp_search) {
    UNUSED;
    jsstr *in = this_str(J, self);
    jsval re = A(0);
    if (re.t != JS_OBJ || re.u.o->kind != O_REGEX) re = jregex_new(J, js_tostr(J, re), 0);
    int caps[RX_MAXG * 2], nc;
    if (!rx_exec(re.u.o, in, 0, caps, &nc)) return jn(-1);
    return jn(byte_to_cidx(in, caps[0], is_ascii(in)));
}
FN(sp_split) {
    UNUSED;
    jsstr *in = this_str(J, self);
    jsobj *r = newarr(J);
    jsval sep = A(0);
    int lim = argc > 1 && args[1].t != JS_UNDEF ? toint(J, args[1]) : 1 << 30;
    if (sep.t == JS_UNDEF) { push(J, r, jsv_s(in)); return jo(r); }
    if (sep.t == JS_OBJ && sep.u.o->kind == O_REGEX) {
        int pos = 0, last = 0, caps[RX_MAXG * 2], nc;
        if (!in->len) { if (!rx_exec(sep.u.o, in, 0, caps, &nc)) push(J, r, jsv_s(in)); return jo(r); }
        while (pos < in->len && r->alen < lim) {
            if (!rx_exec(sep.u.o, in, pos, caps, &nc) || caps[0] >= in->len) break;
            if (caps[1] == caps[0]) { if (caps[0] == last) { pos = caps[0] + 1; while (pos < in->len && ((uint8_t)in->s[pos] & 0xC0) == 0x80) pos++; continue; } }
            push(J, r, jsv_s(jstr(J, in->s + last, caps[0] - last)));
            for (int g = 1; g < nc && r->alen < lim; g++) push(J, r, caps[g * 2] >= 0 ? jsv_s(jstr(J, in->s + caps[g * 2], caps[g * 2 + 1] - caps[g * 2])) : UNDEF);
            last = caps[1];
            pos = caps[1] > caps[0] ? caps[1] : caps[1] + 1;
        }
        if (r->alen < lim) push(J, r, jsv_s(jstr(J, in->s + last, in->len - last)));
        return jo(r);
    }
    jsstr *s = js_tostr(J, sep);
    if (!s->len) { jsval a = jiter_collect(J, jsv_s(in)); jsobj *ao = a.u.o; if (ao->alen > lim) ao->alen = lim; return a; }
    int last = 0;
    for (;;) {
        if (r->alen >= lim) break;
        int f = find_sub(in, s, last);
        if (f < 0) { push(J, r, jsv_s(jstr(J, in->s + last, in->len - last))); break; }
        push(J, r, jsv_s(jstr(J, in->s + last, f - last)));
        last = f + s->len;
    }
    return jo(r);
}

/* ================================================================ Number / Boolean */
static double this_num(js_t *J, jsval self) {
    if (self.t == JS_NUM) return self.u.n;
    if (self.t == JS_OBJ && self.u.o->kind == O_BOX) return js_tonum(J, self.u.o->bthis);
    return js_tonum(J, self);
}
FN(n_ctor) {
    UNUSED;
    double d = argc ? js_tonum(J, args[0]) : 0;
    if (js_constructing && self.t == JS_OBJ) { self.u.o->kind = O_BOX; self.u.o->bthis = jn(d); return self; }
    return jn(d);
}
FN(n_isInteger) { UNUSED; jsval v = A(0); return jb(v.t == JS_NUM && v.u.n == jfloor(v.u.n) && v.u.n - v.u.n == 0); }
FN(n_isSafeInteger) { UNUSED; jsval v = A(0); return jb(v.t == JS_NUM && v.u.n == jfloor(v.u.n) && v.u.n <= 9007199254740991.0 && v.u.n >= -9007199254740991.0); }
FN(n_isFinite) { UNUSED; jsval v = A(0); return jb(v.t == JS_NUM && v.u.n == v.u.n && v.u.n - v.u.n == 0); }
FN(n_isNaN) { UNUSED; jsval v = A(0); return jb(v.t == JS_NUM && v.u.n != v.u.n); }
FN(np_toString) {
    UNUSED;
    double d = this_num(J, self);
    int radix = argc && args[0].t != JS_UNDEF ? toint(J, args[0]) : 10;
    if (radix == 10 || d != d || d - d != 0) return jsv_s(jnum2str(J, d));
    if (radix < 2 || radix > 36) return js_throw(J, "RangeError", "toString() radix must be between 2 and 36");
    char b[80];
    int n = 0, neg = d < 0;
    if (neg) d = -d;
    double ip = jfloor(d), fp = d - ip;
    char t[70];
    int k = 0;
    do { int dg = (int)jfmod(ip, radix); t[k++] = "0123456789abcdefghijklmnopqrstuvwxyz"[dg]; ip = jfloor(ip / radix); } while (ip > 0 && k < 68);
    if (neg) b[n++] = '-';
    while (k) b[n++] = t[--k];
    if (fp > 0) { b[n++] = '.'; for (int i = 0; i < 20 && fp > 0; i++) { fp *= radix; int dg = (int)fp; b[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[dg]; fp -= dg; } }
    return jsv_s(jstr(J, b, n));
}
FN(np_toFixed) {
    UNUSED;
    double d = this_num(J, self);
    int digs = toint(J, A(0));
    if (digs < 0 || digs > 100) return js_throw(J, "RangeError", "toFixed() digits argument must be between 0 and 100");
    if (d != d) return S(J, "NaN");
    if (d >= 1e21 || d <= -1e21) return jsv_s(jnum2str(J, d));
    int neg = d < 0;
    if (neg) d = -d;
    double sc = jpow(10, digs);
    double v = jfloor(d * sc + 0.5);
    char ib[64];
    int n = snprintf(ib, sizeof ib, "%.0f", 0.0);
    /* tam sayi basamaklari */
    char dg[400];
    int k = 0;
    if (v == 0) dg[k++] = '0';
    while (v >= 1 && k < 390) { dg[k++] = (char)('0' + (int)jfmod(v, 10)); v = jfloor(v / 10); }
    while (k <= digs) dg[k++] = '0';
    char out[420];
    int o = 0;
    if (neg && (k > 1 || dg[0] != '0')) out[o++] = '-';
    for (int i = k - 1; i >= 0; i--) {
        out[o++] = dg[i];
        if (i == digs && digs > 0) out[o++] = '.';
    }
    (void)n; (void)ib;
    return jsv_s(jstr(J, out, o));
}
FN(np_toPrecision) {
    UNUSED;
    double d = this_num(J, self);
    if (A(0).t == JS_UNDEF) return jsv_s(jnum2str(J, d));
    int p = toint(J, A(0));
    if (p < 1 || p > 100) return js_throw(J, "RangeError", "toPrecision() argument must be between 1 and 100");
    if (d == 0) { jsval a = jn(p - 1); return np_toFixed(J, jn(0), &a, 1, 0); }
    double ad = d < 0 ? -d : d;
    int e = 0;
    while (ad >= 10) { ad /= 10; e++; }
    while (ad < 1) { ad *= 10; e--; }
    int fd = p - 1 - e;
    if (fd < 0) fd = 0;
    jsval a = jn(fd);
    return np_toFixed(J, jn(d), &a, 1, 0);
}
FN(np_valueOf) { UNUSED; return jn(this_num(J, self)); }
FN(np_toLocaleString) {
    UNUSED;
    double d = this_num(J, self);
    jsstr *s = jnum2str(J, jfloor(d * 1000 + 0.5) / 1000);
    /* binlik ayirici: tr-TR '.' ondalik ',' */
    char o[80];
    int n = 0;
    const char *dot = memchr(s->s, '.', (size_t)s->len);
    int il = dot ? (int)(dot - s->s) : s->len, st = s->s[0] == '-';
    if (st) o[n++] = '-';
    for (int i = st; i < il && n < 70; i++) { o[n++] = s->s[i]; int rem = il - i - 1; if (rem && rem % 3 == 0) o[n++] = '.'; }
    if (dot) { o[n++] = ','; for (const char *q = dot + 1; q < s->s + s->len && n < 78; q++) o[n++] = *q; }
    return jsv_s(jstr(J, o, n));
}
FN(b_ctor) {
    UNUSED;
    int b = js_truthy(A(0));
    if (js_constructing && self.t == JS_OBJ) { self.u.o->kind = O_BOX; self.u.o->bthis = jb(b); return self; }
    return jb(b);
}
FN(bp_toString) { UNUSED; jsval v = self.t == JS_OBJ && self.u.o->kind == O_BOX ? self.u.o->bthis : self; return jsv_s(js_truthy(v) ? J->s_true : J->s_false); }
FN(bp_valueOf) { UNUSED; return self.t == JS_OBJ && self.u.o->kind == O_BOX ? self.u.o->bthis : self; }

/* ================================================================ JSON */
static void skip_ws(const char **p, const char *e) { while (*p < e && (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r')) (*p)++; }
static jsval json_val(js_t *J, const char **p, const char *e, int depth) {
    skip_ws(p, e);
    if (*p >= e || depth > 500) return js_throw(J, "SyntaxError", "Unexpected end of JSON input");
    char c = **p;
    if (c == '{') {
        (*p)++;
        jsobj *o = jnew(J, O_OBJ, J->object_proto);
        skip_ws(p, e);
        if (*p < e && **p == '}') { (*p)++; return jo(o); }
        for (;;) {
            skip_ws(p, e);
            jsval k = json_val(J, p, e, depth + 1);
            CK;
            if (k.t != JS_STR) return js_throw(J, "SyntaxError", "Bad JSON key");
            skip_ws(p, e);
            if (*p >= e || **p != ':') return js_throw(J, "SyntaxError", "Expected ':' in JSON");
            (*p)++;
            jsval v = json_val(J, p, e, depth + 1);
            CK;
            js_setk(J, o, k.u.s, v);
            skip_ws(p, e);
            if (*p < e && **p == ',') { (*p)++; continue; }
            if (*p < e && **p == '}') { (*p)++; return jo(o); }
            return js_throw(J, "SyntaxError", "Bad JSON object");
        }
    }
    if (c == '[') {
        (*p)++;
        jsobj *a = newarr(J);
        skip_ws(p, e);
        if (*p < e && **p == ']') { (*p)++; return jo(a); }
        for (;;) {
            jsval v = json_val(J, p, e, depth + 1);
            CK;
            push(J, a, v);
            skip_ws(p, e);
            if (*p < e && **p == ',') { (*p)++; continue; }
            if (*p < e && **p == ']') { (*p)++; return jo(a); }
            return js_throw(J, "SyntaxError", "Bad JSON array");
        }
    }
    if (c == '"') {
        const char *b = ++(*p);
        int esc = 0;
        while (*p < e && **p != '"') { if (**p == '\\') { esc = 1; (*p)++; } (*p)++; }
        if (*p >= e) return js_throw(J, "SyntaxError", "Unterminated JSON string");
        const char *se = *p;
        (*p)++;
        if (!esc) return jsv_s(jstr(J, b, (int)(se - b)));
        char *o = ja(J, (size_t)(se - b) + 8);
        int n = 0;
        for (const char *q = b; q < se; q++) {
            if (*q != '\\') { o[n++] = *q; continue; }
            q++;
            switch (*q) {
            case 'n': o[n++] = '\n'; break;
            case 't': o[n++] = '\t'; break;
            case 'r': o[n++] = '\r'; break;
            case 'b': o[n++] = '\b'; break;
            case 'f': o[n++] = '\f'; break;
            case 'u': {
                uint32_t cp = 0;
                for (int i = 1; i <= 4 && q + i < se; i++) cp = cp * 16 + (uint32_t)hx(q[i]);
                q += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && q + 6 < se + 1 && q[1] == '\\' && q[2] == 'u') {
                    uint32_t lo = 0;
                    for (int i = 3; i <= 6; i++) lo = lo * 16 + (uint32_t)hx(q[i]);
                    if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); q += 6; }
                }
                jsval chs = UNDEF;
                (void)chs;
                if (cp < 0x80) o[n++] = (char)cp;
                else if (cp < 0x800) { o[n++] = (char)(0xC0 | cp >> 6); o[n++] = (char)(0x80 | (cp & 63)); }
                else if (cp < 0x10000) { o[n++] = (char)(0xE0 | cp >> 12); o[n++] = (char)(0x80 | (cp >> 6 & 63)); o[n++] = (char)(0x80 | (cp & 63)); }
                else { o[n++] = (char)(0xF0 | cp >> 18); o[n++] = (char)(0x80 | (cp >> 12 & 63)); o[n++] = (char)(0x80 | (cp >> 6 & 63)); o[n++] = (char)(0x80 | (cp & 63)); }
                break;
            }
            default: o[n++] = *q;
            }
        }
        return jsv_s(jstr(J, o, n));
    }
    if (c == 't' && e - *p >= 4 && !memcmp(*p, "true", 4)) { *p += 4; return jb(1); }
    if (c == 'f' && e - *p >= 5 && !memcmp(*p, "false", 5)) { *p += 5; return jb(0); }
    if (c == 'n' && e - *p >= 4 && !memcmp(*p, "null", 4)) { *p += 4; return JNULLV; }
    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *b = *p;
        (*p)++;
        while (*p < e && ((**p >= '0' && **p <= '9') || **p == '.' || **p == 'e' || **p == 'E' || **p == '+' || **p == '-')) (*p)++;
        return jn(jstr2num(jstr(J, b, (int)(*p - b))));
    }
    return js_throw(J, "SyntaxError", "Unexpected token in JSON");
}
jsval js_json_parse(js_t *J, const char *s, int n) {
    const char *p = s, *e = s + n;
    jsval v = json_val(J, &p, e, 0);
    CK;
    skip_ws(&p, e);
    if (p < e) return js_throw(J, "SyntaxError", "Unexpected token in JSON");
    return v;
}
FN(json_parse) {
    UNUSED;
    jsstr *s = js_tostr(J, A(0));
    jsval v = js_json_parse(J, s->s, s->len);
    CK;
    if (isfn(A(1))) {   /* basit reviver: yalnizca kok */
        jsval ca[2] = { jsv_s(J->s_empty), v };
        return jcall(J, A(1), UNDEF, ca, 2);
    }
    return v;
}

struct sb { char *b; int n, cap; js_t *J; };
static void sb_put(struct sb *s, const char *p, int n) {
    if (s->n + n >= s->cap) {
        int nc = (s->cap ? s->cap : 256) * 2;
        while (nc <= s->n + n) nc *= 2;
        char *nb = ja(s->J, (size_t)nc);
        if (s->n) memcpy(nb, s->b, (size_t)s->n);
        s->b = nb;
        s->cap = nc;
    }
    memcpy(s->b + s->n, p, (size_t)n);
    s->n += n;
}
static void json_str(struct sb *s, jsstr *str) {
    sb_put(s, "\"", 1);
    for (int i = 0; i < str->len; i++) {
        uint8_t c = (uint8_t)str->s[i];
        if (c == '"') sb_put(s, "\\\"", 2);
        else if (c == '\\') sb_put(s, "\\\\", 2);
        else if (c == '\n') sb_put(s, "\\n", 2);
        else if (c == '\r') sb_put(s, "\\r", 2);
        else if (c == '\t') sb_put(s, "\\t", 2);
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); sb_put(s, b, 6); }
        else sb_put(s, (const char *)&str->s[i], 1);
    }
    sb_put(s, "\"", 1);
}
static void json_nl(struct sb *s, int indent, int lvl) {
    if (!indent) return;
    sb_put(s, "\n", 1);
    for (int i = 0; i < indent * lvl && i < 400; i++) sb_put(s, " ", 1);
}
static int json_ser(js_t *J, struct sb *s, jsval v, int indent, int lvl, jsval replacer) {
    if (lvl > 100) { js_throw(J, "TypeError", "Converting circular structure to JSON"); return 0; }
    if (v.t == JS_OBJ && !isfn(v)) {
        jsval tj = jget(J, v, js_intern(J, "toJSON", -1));
        if (J->flow) return 0;
        if (isfn(tj)) { v = jcall(J, tj, v, 0, 0); if (J->flow) return 0; }
    }
    if (v.t == JS_OBJ && v.u.o->kind == O_BOX) v = v.u.o->bthis;
    switch (v.t) {
    case JS_NULL: sb_put(s, "null", 4); return 1;
    case JS_BOOL: if (v.u.b) sb_put(s, "true", 4); else sb_put(s, "false", 5); return 1;
    case JS_NUM: { if (v.u.n != v.u.n || v.u.n - v.u.n != 0) { sb_put(s, "null", 4); return 1; } jsstr *n = jnum2str(J, v.u.n); sb_put(s, n->s, n->len); return 1; }
    case JS_STR: json_str(s, v.u.s); return 1;
    case JS_UNDEF: return 0;
    default: break;
    }
    if (isfn(v)) return 0;
    jsobj *o = v.u.o;
    if (o->kind == O_ARR) {
        sb_put(s, "[", 1);
        for (int i = 0; i < o->alen; i++) {
            if (i) sb_put(s, ",", 1);
            json_nl(s, indent, lvl + 1);
            jsval e = o->arr[i];
            if (isfn(replacer)) { jsval ca[2] = { jsv_s(jkey(J, jn(i))), e }; e = jcall(J, replacer, v, ca, 2); if (J->flow) return 0; }
            if (!json_ser(J, s, e, indent, lvl + 1, replacer)) { if (J->flow) return 0; sb_put(s, "null", 4); }
        }
        if (o->alen) json_nl(s, indent, lvl);
        sb_put(s, "]", 1);
        return 1;
    }
    sb_put(s, "{", 1);
    int first = 1;
    jsobj *keys = own_keys(J, v, 0);
    for (int i = 0; i < keys->alen; i++) {
        jsstr *k = keys->arr[i].u.s;
        jsval e = jget(J, v, k);
        if (J->flow) return 0;
        if (isfn(replacer)) { jsval ca[2] = { jsv_s(k), e }; e = jcall(J, replacer, v, ca, 2); if (J->flow) return 0; }
        if (e.t == JS_UNDEF || isfn(e)) continue;
        if (!first) sb_put(s, ",", 1);
        first = 0;
        json_nl(s, indent, lvl + 1);
        json_str(s, k);
        sb_put(s, indent ? ": " : ":", indent ? 2 : 1);
        if (!json_ser(J, s, e, indent, lvl + 1, replacer)) { if (J->flow) return 0; sb_put(s, "null", 4); }
    }
    if (!first) json_nl(s, indent, lvl);
    sb_put(s, "}", 1);
    return 1;
}
jsval js_json_stringify(js_t *J, jsval v, int indent) {
    struct sb s = { 0, 0, 0, J };
    if (!json_ser(J, &s, v, indent, 0, UNDEF)) return UNDEF;
    return jsv_s(jstr(J, s.b, s.n));
}
FN(json_stringify) {
    UNUSED;
    int indent = 0;
    if (A(2).t == JS_NUM) indent = toint(J, A(2));
    else if (A(2).t == JS_STR) indent = A(2).u.s->len;
    if (indent > 10) indent = 10;
    struct sb s = { 0, 0, 0, J };
    if (!json_ser(J, &s, A(0), indent, 0, A(1))) return UNDEF;
    return jsv_s(jstr(J, s.b, s.n));
}

/* ================================================================ Date */
static double now_ms(void) { return (double)time() * 1000.0 + (double)(uptime_ms() % 1000); }
static long long days_from_civil(long long y, int m, int d) {
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(long long z, long long *y, int *m, int *d) {
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}
static int tz_off_min = 180;   /* Turkiye: UTC+3 (yaz saati yok) */
struct dparts { long long y; int mo, d, h, mi, s, ms, wd; };
static void split_time(double t, int local, struct dparts *p) {
    if (local) t += tz_off_min * 60000.0;
    long long ms = (long long)jfloor(t);
    long long days = ms >= 0 ? ms / 86400000 : (ms - 86399999) / 86400000;
    long long rem = ms - days * 86400000;
    civil_from_days(days, &p->y, &p->mo, &p->d);
    p->h = (int)(rem / 3600000); p->mi = (int)(rem / 60000 % 60); p->s = (int)(rem / 1000 % 60); p->ms = (int)(rem % 1000);
    p->wd = (int)((days % 7 + 11) % 7);
}
static double make_time(long long y, int mo, int d, int h, int mi, int s, int ms, int local) {
    y += mo / 12; mo %= 12; if (mo < 0) { mo += 12; y--; }
    double t = (double)days_from_civil(y, mo + 1, 1) * 86400000.0 + (d - 1) * 86400000.0 + h * 3600000.0 + mi * 60000.0 + s * 1000.0 + ms;
    if (local) t -= tz_off_min * 60000.0;
    return t;
}
static double parse_date(jsstr *s) {
    const char *p = s->s;
    int y = 0, mo = 1, d = 1, h = 0, mi = 0, sec = 0, ms = 0, n = 0;
    int local = 1;
    while (*p >= '0' && *p <= '9') { y = y * 10 + (*p++ - '0'); n++; }
    if (n != 4) {
        /* "Mon, 02 Jan 2006 15:04:05 GMT" benzeri */
        static const char *mn[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        const char *q = s->s;
        int found = -1;
        for (int i = 0; i < 12; i++) { const char *f = strstr(q, mn[i]); if (f) { found = i; break; } }
        if (found < 0) return 0.0 / 0.0;
        int nums[6], k = 0;
        for (const char *r = q; *r && k < 6; r++) if (*r >= '0' && *r <= '9') { int v = 0; while (*r >= '0' && *r <= '9') v = v * 10 + (*r++ - '0'); nums[k++] = v; r--; }
        if (k < 2) return 0.0 / 0.0;
        int dd = nums[0], yy = nums[1];
        if (dd > 31) { int t = dd; dd = yy; yy = t; }
        return make_time(yy, found, dd, k > 2 ? nums[2] : 0, k > 3 ? nums[3] : 0, k > 4 ? nums[4] : 0, 0, !strstr(q, "GMT") && !strstr(q, "UTC"));
    }
    if (*p == '-') { p++; mo = 0; while (*p >= '0' && *p <= '9') mo = mo * 10 + (*p++ - '0'); }
    if (*p == '-') { p++; d = 0; while (*p >= '0' && *p <= '9') d = d * 10 + (*p++ - '0'); }
    if (*p != 'T' && *p != ' ') local = 0;                 /* yalniz tarih: UTC */
    if (*p == 'T' || *p == ' ') {
        p++;
        while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') mi = mi * 10 + (*p++ - '0'); }
        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') sec = sec * 10 + (*p++ - '0'); }
        if (*p == '.') { p++; int k = 0; while (*p >= '0' && *p <= '9') { if (k < 3) ms = ms * 10 + (*p - '0'); k++; p++; } while (k < 3) { ms *= 10; k++; } }
        if (*p == 'Z') local = 0;
        else if (*p == '+' || *p == '-') {
            int sg = *p == '-' ? -1 : 1, oh = 0, om = 0;
            p++;
            while (*p >= '0' && *p <= '9' && oh < 100) oh = oh * 10 + (*p++ - '0');
            if (*p == ':') p++;
            while (*p >= '0' && *p <= '9') om = om * 10 + (*p++ - '0');
            if (oh >= 100) { om = oh % 100; oh /= 100; }
            return make_time(y, mo - 1, d, h, mi, sec, ms, 0) - sg * (oh * 60 + om) * 60000.0;
        }
    }
    return make_time(y, mo - 1, d, h, mi, sec, ms, local);
}
static double this_time(js_t *J, jsval self) { (void)J; return self.t == JS_OBJ && self.u.o->kind == O_DATE ? self.u.o->num : 0.0 / 0.0; }
FN(d_ctor) {
    UNUSED;
    double t;
    if (argc == 0) t = now_ms();
    else if (argc == 1) {
        jsval v = args[0];
        if (v.t == JS_OBJ && v.u.o->kind == O_DATE) t = v.u.o->num;
        else { v = jtoprim(J, v, 1); t = v.t == JS_STR ? parse_date(v.u.s) : js_tonum(J, v); }
    } else {
        int f[7] = { 0, 0, 1, 0, 0, 0, 0 };
        for (int i = 0; i < argc && i < 7; i++) f[i] = toint(J, args[i]);
        if (f[0] >= 0 && f[0] < 100) f[0] += 1900;
        t = make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6], 1);
    }
    if (!js_constructing) {                              /* Date() -> dizgi */
        jsobj *tmp = jnew(J, O_DATE, J->date_proto);
        tmp->num = t;
        return jsv_s(js_tostr(J, jo(tmp)));
    }
    if (self.t == JS_OBJ) { self.u.o->kind = O_DATE; self.u.o->num = t; return self; }
    jsobj *o = jnew(J, O_DATE, J->date_proto);
    o->num = t;
    return jo(o);
}
FN(d_now) { UNUSED; return jn(jfloor(now_ms())); }
FN(d_parse) { UNUSED; return jn(parse_date(js_tostr(J, A(0)))); }
FN(d_UTC) {
    UNUSED;
    int f[7] = { 1970, 0, 1, 0, 0, 0, 0 };
    for (int i = 0; i < argc && i < 7; i++) f[i] = toint(J, args[i]);
    return jn(make_time(f[0], f[1], f[2], f[3], f[4], f[5], f[6], 0));
}
enum { DG_Y, DG_MO, DG_D, DG_H, DG_MI, DG_S, DG_MS, DG_WD };
static jsval dget(js_t *J, jsval self, int which, int local) {
    double t = this_time(J, self);
    if (t != t) return jn(t);
    struct dparts p;
    split_time(t, local, &p);
    switch (which) {
    case DG_Y: return jn((double)p.y);
    case DG_MO: return jn(p.mo - 1);
    case DG_D: return jn(p.d);
    case DG_H: return jn(p.h);
    case DG_MI: return jn(p.mi);
    case DG_S: return jn(p.s);
    case DG_MS: return jn(p.ms);
    default: return jn(p.wd);
    }
}
#define DGET(nm, w, l) FN(nm) { UNUSED; return dget(J, self, w, l); }
DGET(dp_getFullYear, DG_Y, 1) DGET(dp_getMonth, DG_MO, 1) DGET(dp_getDate, DG_D, 1) DGET(dp_getHours, DG_H, 1)
DGET(dp_getMinutes, DG_MI, 1) DGET(dp_getSeconds, DG_S, 1) DGET(dp_getMilliseconds, DG_MS, 1) DGET(dp_getDay, DG_WD, 1)
DGET(dp_getUTCFullYear, DG_Y, 0) DGET(dp_getUTCMonth, DG_MO, 0) DGET(dp_getUTCDate, DG_D, 0) DGET(dp_getUTCHours, DG_H, 0)
DGET(dp_getUTCMinutes, DG_MI, 0) DGET(dp_getUTCSeconds, DG_S, 0) DGET(dp_getUTCDay, DG_WD, 0)
FN(dp_getTime) { UNUSED; return jn(this_time(J, self)); }
FN(dp_getTimezoneOffset) { UNUSED; return jn(-tz_off_min); }
static jsval dset(js_t *J, jsval self, jsval *args, int argc, int which, int local) {
    if (self.t != JS_OBJ || self.u.o->kind != O_DATE) return jn(0.0 / 0.0);
    struct dparts p;
    split_time(self.u.o->num, local, &p);
    long long f[7] = { p.y, p.mo - 1, p.d, p.h, p.mi, p.s, p.ms };
    for (int i = 0; i < argc && which + i < 7; i++) f[which + i] = (long long)js_tonum(J, args[i]);
    self.u.o->num = make_time(f[0], (int)f[1], (int)f[2], (int)f[3], (int)f[4], (int)f[5], (int)f[6], local);
    return jn(self.u.o->num);
}
#define DSET(nm, w, l) FN(nm) { (void)data; return dset(J, self, args, argc, w, l); }
DSET(dp_setFullYear, DG_Y, 1) DSET(dp_setMonth, DG_MO, 1) DSET(dp_setDate, DG_D, 1) DSET(dp_setHours, DG_H, 1)
DSET(dp_setMinutes, DG_MI, 1) DSET(dp_setSeconds, DG_S, 1) DSET(dp_setMilliseconds, DG_MS, 1)
DSET(dp_setUTCFullYear, DG_Y, 0) DSET(dp_setUTCMonth, DG_MO, 0) DSET(dp_setUTCDate, DG_D, 0) DSET(dp_setUTCHours, DG_H, 0)
DSET(dp_setUTCMinutes, DG_MI, 0) DSET(dp_setUTCSeconds, DG_S, 0)
FN(dp_setTime) { UNUSED; if (self.t == JS_OBJ && self.u.o->kind == O_DATE) self.u.o->num = js_tonum(J, A(0)); return jn(this_time(J, self)); }
static const char *wd_en[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *mo_en[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *mo_tr[] = { "Ocak", "Şubat", "Mart", "Nisan", "Mayıs", "Haziran", "Temmuz", "Ağustos", "Eylül", "Ekim", "Kasım", "Aralık" };
FN(dp_toISOString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return js_throw(J, "RangeError", "Invalid time value");
    struct dparts p;
    split_time(t, 0, &p);
    char b[40];
    int n = snprintf(b, sizeof b, "%04lld-%02d-%02dT%02d:%02d:%02d.%03dZ", p.y, p.mo, p.d, p.h, p.mi, p.s, p.ms);
    return jsv_s(jstr(J, b, n));
}
FN(dp_toString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return S(J, "Invalid Date");
    struct dparts p;
    split_time(t, 1, &p);
    char b[80];
    int n = snprintf(b, sizeof b, "%s %s %02d %04lld %02d:%02d:%02d GMT+0300 (GMT+03:00)", wd_en[p.wd], mo_en[p.mo - 1], p.d, p.y, p.h, p.mi, p.s);
    return jsv_s(jstr(J, b, n));
}
FN(dp_toUTCString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return S(J, "Invalid Date");
    struct dparts p;
    split_time(t, 0, &p);
    char b[80];
    int n = snprintf(b, sizeof b, "%s, %02d %s %04lld %02d:%02d:%02d GMT", wd_en[p.wd], p.d, mo_en[p.mo - 1], p.y, p.h, p.mi, p.s);
    return jsv_s(jstr(J, b, n));
}
FN(dp_toLocaleDateString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return S(J, "Invalid Date");
    struct dparts p;
    split_time(t, 1, &p);
    char b[64];
    int n = A(1).t == JS_OBJ ? snprintf(b, sizeof b, "%d %s %lld", p.d, mo_tr[p.mo - 1], p.y) : snprintf(b, sizeof b, "%02d.%02d.%04lld", p.d, p.mo, p.y);
    return jsv_s(jstr(J, b, n));
}
FN(dp_toLocaleTimeString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return S(J, "Invalid Date");
    struct dparts p;
    split_time(t, 1, &p);
    char b[32];
    int n = snprintf(b, sizeof b, "%02d:%02d:%02d", p.h, p.mi, p.s);
    return jsv_s(jstr(J, b, n));
}
FN(dp_toLocaleString) {
    UNUSED;
    double t = this_time(J, self);
    if (t != t) return S(J, "Invalid Date");
    struct dparts p;
    split_time(t, 1, &p);
    char b[48];
    int n = snprintf(b, sizeof b, "%02d.%02d.%04lld %02d:%02d:%02d", p.d, p.mo, p.y, p.h, p.mi, p.s);
    return jsv_s(jstr(J, b, n));
}
FN(dp_valueOf) { UNUSED; return jn(this_time(J, self)); }

/* ================================================================ Error */
static jsval err_ctor_impl(js_t *J, jsval self, jsval *args, int argc, const char *name) {
    jsobj *e;
    if (js_constructing && self.t == JS_OBJ) { e = self.u.o; e->kind = O_ERROR; }
    else {
        e = jnew(J, O_ERROR, J->error_proto);
        jsval ctor = jget(J, jo(J->global), js_intern(J, name, -1));
        if (isobj(ctor)) { jsval pr = jget(J, ctor, J->s_prototype); if (isobj(pr)) e->proto = pr.u.o; }
    }
    if (argc && args[0].t != JS_UNDEF) js_setk(J, e, J->s_message, jsv_s(js_tostr(J, args[0])));
    if (A(1).t == JS_OBJ) { jsval c = jget(J, A(1), js_intern(J, "cause", -1)); if (c.t != JS_UNDEF) js_setp(J, e, "cause", c); }
    js_setk(J, e, J->s_stack, S(J, ""));
    return jo(e);
}
FN(e_Error) { (void)data; return err_ctor_impl(J, self, args, argc, "Error"); }
FN(e_TypeError) { (void)data; return err_ctor_impl(J, self, args, argc, "TypeError"); }
FN(e_RangeError) { (void)data; return err_ctor_impl(J, self, args, argc, "RangeError"); }
FN(e_SyntaxError) { (void)data; return err_ctor_impl(J, self, args, argc, "SyntaxError"); }
FN(e_ReferenceError) { (void)data; return err_ctor_impl(J, self, args, argc, "ReferenceError"); }
FN(e_EvalError) { (void)data; return err_ctor_impl(J, self, args, argc, "EvalError"); }
FN(e_URIError) { (void)data; return err_ctor_impl(J, self, args, argc, "URIError"); }
FN(ep_toString) {
    UNUSED;
    jsval n = jget(J, self, J->s_name), m = jget(J, self, J->s_message);
    CK;
    jsstr *ns = n.t == JS_UNDEF ? js_intern(J, "Error", -1) : js_tostr(J, n);
    jsstr *ms = m.t == JS_UNDEF ? J->s_empty : js_tostr(J, m);
    if (!ms->len) return jsv_s(ns);
    if (!ns->len) return jsv_s(ms);
    return jsv_s(jstr_cat(J, jstr_cat(J, ns, js_intern(J, ": ", 2)), ms));
}

/* ================================================================ Promise */
void jqueue(js_t *J, jsval fn, jsval arg) {
    struct job *j = ja(J, sizeof(struct job));
    j->fn = fn;
    j->arg = arg;
    if (J->jobs_tail) J->jobs_tail->next = j; else J->jobs = j;
    J->jobs_tail = j;
}
static void queue_reaction(js_t *J, struct pcb *cb, int state, jsval val) {
    struct job *j = ja(J, sizeof(struct job));
    j->fn = state == 1 ? cb->ok : cb->fail;
    j->arg = val;
    j->prom = cb->next;
    j->mode = state;
    if (J->jobs_tail) J->jobs_tail->next = j; else J->jobs = j;
    J->jobs_tail = j;
}
jsobj *js_promise_new(js_t *J) { return jnew(J, O_PROMISE, J->promise_proto); }
static void promise_resolve(js_t *J, jsobj *p, jsval v);
void js_promise_settle(js_t *J, jsobj *p, int ok, jsval v) {
    if (p->pstate) return;
    if (ok) { promise_resolve(J, p, v); return; }
    p->pstate = 2;
    p->pval = v;
    for (struct pcb *c = p->cbs; c; c = c->nx) queue_reaction(J, c, 2, v);
    p->cbs = 0;
}
static void promise_fulfill(js_t *J, jsobj *p, jsval v) {
    if (p->pstate) return;
    p->pstate = 1;
    p->pval = v;
    for (struct pcb *c = p->cbs; c; c = c->nx) queue_reaction(J, c, 1, v);
    p->cbs = 0;
}
struct rpair { jsobj *p; int done; };
FN(pr_resolver) {
    (void)self;
    uintptr_t u = (uintptr_t)data;
    int rej = (int)(u & 1);
    struct rpair *rp = (struct rpair *)(u & ~(uintptr_t)1);
    if (rp->done) return UNDEF;                           /* cift basina bir kez */
    rp->done = 1;
    if (rej) js_promise_settle(J, rp->p, 0, A(0));
    else promise_resolve(J, rp->p, A(0));
    return UNDEF;
}
void js_promise_fns(js_t *J, jsobj *p, jsval out[2]) {
    struct rpair *rp = ja(J, sizeof(struct rpair));
    rp->p = p;
    out[0] = jo(js_newfunc(J, pr_resolver, (void *)rp, 0, 1));
    out[1] = jo(js_newfunc(J, pr_resolver, (void *)((uintptr_t)rp | 1), 0, 1));
}
static void promise_resolve(js_t *J, jsobj *p, jsval v) {
    if (p->pstate) return;
    if (v.t == JS_OBJ && v.u.o == p) { js_promise_settle(J, p, 0, js_str(J, "TypeError: Chaining cycle", -1)); return; }
    if (v.t == JS_OBJ) {
        if (v.u.o->kind == O_PROMISE) {
            jsobj *q = v.u.o;
            if (q->pstate == 1) { promise_fulfill(J, p, q->pval); return; }
            if (q->pstate == 2) { q->handled = 1; js_promise_settle(J, p, 0, q->pval); return; }
            struct pcb *c = ja(J, sizeof(struct pcb));
            c->ok = UNDEF; c->fail = UNDEF; c->next = p;
            c->nx = q->cbs; q->cbs = c;
            return;
        }
        jsval th = jget(J, v, J->s_then);
        if (J->flow == F_THROW) { jsval e = J->exc; J->flow = 0; js_promise_settle(J, p, 0, e); return; }
        if (isfn(th)) {
            jsval a[2];
            js_promise_fns(J, p, a);
            jcall(J, th, v, a, 2);
            if (J->flow == F_THROW && !J->abort) { jsval e = J->exc; J->flow = 0; js_promise_settle(J, p, 0, e); }
            return;
        }
    }
    promise_fulfill(J, p, v);
}
void js_run_jobs(js_t *J) {
    int guard = 0;
    while (J->jobs && guard++ < 100000 && !J->abort) {
        struct job *j = J->jobs;
        J->jobs = j->next;
        if (!J->jobs) J->jobs_tail = 0;
        J->flow = 0;
        if (j->prom || j->mode) {
            jsobj *np = j->prom;
            if (isfn(j->fn)) {
                jsval a = j->arg;
                jsval r = jcall(J, j->fn, UNDEF, &a, 1);
                if (J->flow == F_THROW) { if (J->abort) return; jsval e = J->exc; J->flow = 0; if (np) js_promise_settle(J, np, 0, e); }
                else if (np) promise_resolve(J, np, r);
            } else if (np) {
                if (j->mode == 1) promise_resolve(J, np, j->arg);
                else js_promise_settle(J, np, 0, j->arg);
            }
        } else if (isfn(j->fn)) {
            jsval a = j->arg;
            jcall(J, j->fn, UNDEF, &a, 1);
            if (J->flow == F_THROW && !J->abort) J->flow = 0;
        }
    }
}
FN(p_ctor) {
    UNUSED;
    if (!isfn(A(0))) return js_throw(J, "TypeError", "Promise resolver is not a function");
    jsobj *p = js_constructing && self.t == JS_OBJ ? self.u.o : js_promise_new(J);
    p->kind = O_PROMISE;
    jsval a[2];
    js_promise_fns(J, p, a);
    jcall(J, A(0), UNDEF, a, 2);
    if (J->flow == F_THROW && !J->abort) { jsval e = J->exc; J->flow = 0; js_promise_settle(J, p, 0, e); }
    return jo(p);
}
static jsval then_impl(js_t *J, jsval self, jsval ok, jsval fail) {
    if (self.t != JS_OBJ || self.u.o->kind != O_PROMISE) return js_throw(J, "TypeError", "not a promise");
    jsobj *p = self.u.o, *np = js_promise_new(J);
    struct pcb *c = ja(J, sizeof(struct pcb));
    c->ok = isfn(ok) ? ok : UNDEF;
    c->fail = isfn(fail) ? fail : UNDEF;
    c->next = np;
    p->handled = 1;
    if (p->pstate) queue_reaction(J, c, p->pstate, p->pval);
    else {
        struct pcb **t = &p->cbs;
        while (*t) t = &(*t)->nx;
        *t = c;
    }
    return jo(np);
}
FN(pp_then) { UNUSED; return then_impl(J, self, A(0), A(1)); }
FN(pp_catch) { UNUSED; return then_impl(J, self, UNDEF, A(0)); }
FN(fin_ok);
FN(pp_finally) {
    UNUSED;
    jsval fn = A(0);
    if (!isfn(fn)) return then_impl(J, self, UNDEF, UNDEF);
    jsobj *okd = jnew(J, O_OBJ, 0), *fd = jnew(J, O_OBJ, 0);
    okd->bthis = fn; fd->bthis = fn; fd->nargs = 1;
    return then_impl(J, self, jo(js_newfunc(J, fin_ok, okd, 0, 1)), jo(js_newfunc(J, fin_ok, fd, 0, 1)));
}
FN(fin_ok) {
    (void)self;
    jsobj *d = data;
    jsval v = A(0);
    jcall(J, d->bthis, UNDEF, 0, 0);
    if (J->flow) return UNDEF;
    if (d->nargs) { J->flow = F_THROW; J->exc = v; return UNDEF; }
    return v;
}
FN(p_resolve) {
    UNUSED;
    if (A(0).t == JS_OBJ && A(0).u.o->kind == O_PROMISE) return A(0);
    jsobj *p = js_promise_new(J);
    promise_resolve(J, p, A(0));
    return jo(p);
}
FN(p_reject) { UNUSED; jsobj *p = js_promise_new(J); js_promise_settle(J, p, 0, A(0)); return jo(p); }
/* all / allSettled / race / any: esitlemeli toplayici */
struct agg { jsobj *res; jsobj *p; int left, mode; };
FN(agg_cb) {
    (void)self;
    jsobj *d = data;                       /* d->bargs[0] = agg, nargs = indeks, num = tamam(1)/red(0) */
    struct agg *g = (struct agg *)d->data;
    int i = d->nargs, ok = d->num > 0;
    if (g->p->pstate) return UNDEF;
    jsval v = A(0);
    if (g->mode == 0) {                    /* all */
        if (!ok) { js_promise_settle(J, g->p, 0, v); return UNDEF; }
        jarr_set(J, g->res, i, v);
    } else if (g->mode == 1) {             /* allSettled */
        jsobj *o = jnew(J, O_OBJ, J->object_proto);
        js_setp(J, o, "status", S(J, ok ? "fulfilled" : "rejected"));
        js_setp(J, o, ok ? "value" : "reason", v);
        jarr_set(J, g->res, i, jo(o));
    } else if (g->mode == 2) {             /* race */
        js_promise_settle(J, g->p, ok, v);
        return UNDEF;
    } else {                               /* any */
        if (ok) { js_promise_settle(J, g->p, 1, v); return UNDEF; }
        jarr_set(J, g->res, i, v);
    }
    if (--g->left == 0) {
        if (g->mode == 3) js_promise_settle(J, g->p, 0, js_str(J, "AggregateError: All promises were rejected", -1));
        else js_promise_settle(J, g->p, 1, jo(g->res));
    }
    return UNDEF;
}
static jsval aggregate(js_t *J, jsval it, int mode) {
    jsval arr = jiter_collect(J, it);
    CK;
    struct agg *g = ja(J, sizeof(struct agg));
    g->res = newarr(J);
    g->p = js_promise_new(J);
    g->mode = mode;
    g->left = arr.u.o->alen;
    if (!g->left && mode != 2) {
        if (mode == 3) js_promise_settle(J, g->p, 0, js_str(J, "AggregateError", -1));
        else js_promise_settle(J, g->p, 1, jo(g->res));
        return jo(g->p);
    }
    for (int i = 0; i < arr.u.o->alen; i++) {
        jsval v = arr.u.o->arr[i];
        jsobj *q = js_promise_new(J);
        promise_resolve(J, q, v);
        jsobj *okd = jnew(J, O_OBJ, 0), *fd = jnew(J, O_OBJ, 0);
        okd->data = g; okd->nargs = i; okd->num = 1;
        fd->data = g; fd->nargs = i; fd->num = 0;
        then_impl(J, jo(q), jo(js_newfunc(J, agg_cb, okd, 0, 1)), jo(js_newfunc(J, agg_cb, fd, 0, 1)));
        CK;
    }
    return jo(g->p);
}
FN(p_all) { UNUSED; return aggregate(J, A(0), 0); }
FN(p_allSettled) { UNUSED; return aggregate(J, A(0), 1); }
FN(p_race) { UNUSED; return aggregate(J, A(0), 2); }
FN(p_any) { UNUSED; return aggregate(J, A(0), 3); }
FN(g_queueMicrotask) { UNUSED; if (isfn(A(0))) jqueue(J, A(0), UNDEF); return UNDEF; }

/* ================================================================ Map / Set */
static int map_find(jsobj *m, jsval k, int stride) {
    for (int i = 0; i < m->alen; i += stride) if (jsame_value_zero(m->arr[i], k)) return i;
    return -1;
}
static jsobj *this_coll(js_t *J, jsval self, int kind) {
    if (self.t != JS_OBJ || self.u.o->kind != kind) { js_throw(J, "TypeError", "incompatible receiver"); return 0; }
    return self.u.o;
}
FN(map_ctor) {
    UNUSED;
    jsobj *m = js_constructing && self.t == JS_OBJ ? self.u.o : jnew(J, O_MAP, J->map_proto);
    m->kind = O_MAP;
    if (A(0).t == JS_OBJ) {
        jsval arr = jiter_collect(J, A(0));
        CK;
        for (int i = 0; i < arr.u.o->alen; i++) {
            jsval e = arr.u.o->arr[i];
            jsval k = jget_idx(J, e, jn(0)), v = jget_idx(J, e, jn(1));
            CK;
            int at = map_find(m, k, 2);
            if (at >= 0) m->arr[at + 1] = v;
            else { jarr_set(J, m, m->alen, k); jarr_set(J, m, m->alen, v); }
        }
    }
    return jo(m);
}
FN(mapp_get) { UNUSED; jsobj *m = this_coll(J, self, O_MAP); if (!m) return UNDEF; int i = map_find(m, A(0), 2); return i >= 0 ? m->arr[i + 1] : UNDEF; }
FN(mapp_set) {
    UNUSED;
    jsobj *m = this_coll(J, self, O_MAP);
    if (!m) return UNDEF;
    int i = map_find(m, A(0), 2);
    if (i >= 0) m->arr[i + 1] = A(1);
    else { jarr_set(J, m, m->alen, A(0)); jarr_set(J, m, m->alen, A(1)); }
    return self;
}
FN(mapp_has) { UNUSED; jsobj *m = this_coll(J, self, O_MAP); return jb(m && map_find(m, A(0), 2) >= 0); }
FN(mapp_delete) {
    UNUSED;
    jsobj *m = this_coll(J, self, O_MAP);
    if (!m) return UNDEF;
    int i = map_find(m, A(0), 2);
    if (i < 0) return jb(0);
    memmove(m->arr + i, m->arr + i + 2, sizeof(jsval) * (size_t)(m->alen - i - 2));
    m->alen -= 2;
    return jb(1);
}
FN(coll_clear) { UNUSED; if (self.t == JS_OBJ) self.u.o->alen = 0; return UNDEF; }
FN(mapp_forEach) {
    UNUSED;
    jsobj *m = this_coll(J, self, O_MAP);
    if (!m) return UNDEF;
    for (int i = 0; i + 1 < m->alen; i += 2) { jsval a[3] = { m->arr[i + 1], m->arr[i], self }; jcall(J, A(0), A(1), a, 3); CK; }
    return UNDEF;
}
FN(mapp_keys) { UNUSED; jsobj *m = this_coll(J, self, O_MAP), *r = newarr(J); if (m) for (int i = 0; i < m->alen; i += 2) push(J, r, m->arr[i]); return jo(r); }
FN(mapp_values) { UNUSED; jsobj *m = this_coll(J, self, O_MAP), *r = newarr(J); if (m) for (int i = 1; i < m->alen; i += 2) push(J, r, m->arr[i]); return jo(r); }
FN(mapp_entries) { UNUSED; return jiter_collect(J, self); }
static int coll_get(js_t *J, jsobj *o, jsstr *k, jsval *out) {
    (void)J;
    if ((o->kind == O_MAP || o->kind == O_SET) && js_streq(k, "size")) { *out = jn(o->kind == O_MAP ? o->alen / 2 : o->alen); return 1; }
    return 0;
}
static const struct js_hostclass coll_class = { "Collection", coll_get, 0 };
FN(set_ctor) {
    UNUSED;
    jsobj *m = js_constructing && self.t == JS_OBJ ? self.u.o : jnew(J, O_SET, J->set_proto);
    m->kind = O_SET;
    if (A(0).t == JS_OBJ || A(0).t == JS_STR) {
        jsval arr = jiter_collect(J, A(0));
        CK;
        for (int i = 0; i < arr.u.o->alen; i++) if (map_find(m, arr.u.o->arr[i], 1) < 0) jarr_set(J, m, m->alen, arr.u.o->arr[i]);
    }
    return jo(m);
}
FN(setp_add) { UNUSED; jsobj *m = this_coll(J, self, O_SET); if (m && map_find(m, A(0), 1) < 0) jarr_set(J, m, m->alen, A(0)); return self; }
FN(setp_has) { UNUSED; jsobj *m = this_coll(J, self, O_SET); return jb(m && map_find(m, A(0), 1) >= 0); }
FN(setp_delete) {
    UNUSED;
    jsobj *m = this_coll(J, self, O_SET);
    if (!m) return UNDEF;
    int i = map_find(m, A(0), 1);
    if (i < 0) return jb(0);
    memmove(m->arr + i, m->arr + i + 1, sizeof(jsval) * (size_t)(m->alen - i - 1));
    m->alen--;
    return jb(1);
}
FN(setp_forEach) {
    UNUSED;
    jsobj *m = this_coll(J, self, O_SET);
    if (!m) return UNDEF;
    for (int i = 0; i < m->alen; i++) { jsval a[3] = { m->arr[i], m->arr[i], self }; jcall(J, A(0), A(1), a, 3); CK; }
    return UNDEF;
}
FN(setp_values) { UNUSED; return jiter_collect(J, self); }
FN(setp_entries) { UNUSED; jsobj *m = this_coll(J, self, O_SET), *r = newarr(J); if (m) for (int i = 0; i < m->alen; i++) { jsobj *p = newarr(J); push(J, p, m->arr[i]); push(J, p, m->arr[i]); push(J, r, jo(p)); } return jo(r); }

/* ================================================================ Symbol (dizgi) */
static int sym_counter;
FN(sym_ctor) {
    UNUSED;
    char b[96];
    jsstr *d = argc && args[0].t != JS_UNDEF ? js_tostr(J, args[0]) : J->s_empty;
    int n = snprintf(b, sizeof b, "@@sym%d:%.60s", ++sym_counter, d->s);
    return jsv_s(js_intern(J, b, n));
}
FN(sym_for) { UNUSED; jsstr *d = js_tostr(J, A(0)); char b[96]; int n = snprintf(b, sizeof b, "@@symfor:%.80s", d->s); return jsv_s(js_intern(J, b, n)); }
FN(iter_self) { UNUSED; return self; }
FN(arr_iter) {
    /* [Symbol.iterator] dizi/dizgi icin: next() olan nesne */
    UNUSED;
    jsval arr = self.t == JS_STR ? jiter_collect(J, self) : jo(this_arr(J, self));   /* ozyineleme yok */
    CK;
    jsobj *it = jnew(J, O_OBJ, J->iter_proto);
    it->target = arr.u.o;
    it->nargs = 0;
    return jo(it);
}
FN(iterp_next) {
    UNUSED;
    jsobj *r = jnew(J, O_OBJ, J->object_proto);
    if (self.t != JS_OBJ || !self.u.o->target) { js_setk(J, r, J->s_done, jb(1)); return jo(r); }
    jsobj *it = self.u.o;
    if (it->nargs < it->target->alen) { js_setk(J, r, J->s_value, it->target->arr[it->nargs++]); js_setk(J, r, J->s_done, jb(0)); }
    else { js_setk(J, r, J->s_value, UNDEF); js_setk(J, r, J->s_done, jb(1)); }
    return jo(r);
}

/* ================================================================ Reflect (kucuk) */
FN(rf_ownKeys) { (void)data; return o_getOwnPropertyNames(J, self, args, argc, 0); }
FN(rf_has) { UNUSED; return jb(A(0).t == JS_OBJ && jhas(J, A(0).u.o, jkey(J, A(1)))); }
FN(rf_get) { UNUSED; return jget(J, A(0), jkey(J, A(1))); }
FN(rf_set) { UNUSED; jset(J, A(0), jkey(J, A(1)), A(2)); return jb(1); }
FN(rf_apply) { UNUSED; jsval arr = jiter_collect(J, A(2)); CK; return jcall(J, A(0), A(1), arr.u.o->arr, arr.u.o->alen); }
FN(rf_construct) { UNUSED; jsval arr = jiter_collect(J, A(1)); CK; return jconstruct(J, A(0), arr.u.o->arr, arr.u.o->alen); }

/* ================================================================ kurulum */
static jsobj *mkctor(js_t *J, const char *name, js_native fn, int nargs, jsobj *proto) {
    jsobj *c = js_newfunc(J, fn, 0, name, nargs);
    c->is_ctor = 1;
    if (proto) {
        js_setk(J, c, J->s_prototype, jo(proto));
        jfind(c, J->s_prototype)->enumerable = 0;
        js_setk(J, proto, J->s_constructor, jo(c));
        jfind(proto, J->s_constructor)->enumerable = 0;
    }
    js_setp(J, J->global, name, jo(c));
    jfind(J->global, js_intern(J, name, -1))->enumerable = 0;
    return c;
}

void jlib_init(js_t *J) {
    jsobj *G = J->global;
    J->array_proto = jnew(J, O_ARR, J->object_proto);
    J->string_proto = jnew(J, O_OBJ, J->object_proto);
    J->number_proto = jnew(J, O_OBJ, J->object_proto);
    J->boolean_proto = jnew(J, O_OBJ, J->object_proto);
    J->regexp_proto = jnew(J, O_OBJ, J->object_proto);
    J->date_proto = jnew(J, O_OBJ, J->object_proto);
    J->error_proto = jnew(J, O_OBJ, J->object_proto);
    J->map_proto = jnew(J, O_OBJ, J->object_proto);
    J->set_proto = jnew(J, O_OBJ, J->object_proto);
    J->promise_proto = jnew(J, O_OBJ, J->object_proto);
    J->iter_proto = jnew(J, O_OBJ, J->object_proto);
    J->host_proto = jnew(J, O_OBJ, J->object_proto);
    J->regexp_proto->hc = &re_class;
    J->map_proto->hc = &coll_class;
    J->set_proto->hc = &coll_class;

    jsobj *op = J->object_proto;
    js_defn(J, op, "hasOwnProperty", op_hasOwnProperty, 1);
    js_defn(J, op, "isPrototypeOf", op_isPrototypeOf, 1);
    js_defn(J, op, "propertyIsEnumerable", op_propertyIsEnumerable, 1);
    js_defn(J, op, "toString", op_toString, 0);
    js_defn(J, op, "toLocaleString", op_toLocaleString, 0);
    js_defn(J, op, "valueOf", op_valueOf, 0);
    jsobj *O = mkctor(J, "Object", o_ctor, 1, op);
    js_defn(J, O, "keys", o_keys, 1); js_defn(J, O, "values", o_values, 1); js_defn(J, O, "entries", o_entries, 1);
    js_defn(J, O, "assign", o_assign, 2); js_defn(J, O, "create", o_create, 2); js_defn(J, O, "defineProperty", o_defineProperty, 3);
    js_defn(J, O, "defineProperties", o_defineProperties, 2); js_defn(J, O, "getOwnPropertyNames", o_getOwnPropertyNames, 1);
    js_defn(J, O, "getOwnPropertyDescriptor", o_getOwnPropertyDescriptor, 2);
    js_defn(J, O, "getPrototypeOf", o_getPrototypeOf, 1); js_defn(J, O, "setPrototypeOf", o_setPrototypeOf, 2);
    js_defn(J, O, "freeze", o_freeze, 1); js_defn(J, O, "seal", o_freeze, 1); js_defn(J, O, "preventExtensions", o_preventExtensions, 1);
    js_defn(J, O, "isFrozen", o_isFrozen, 1); js_defn(J, O, "isSealed", o_isFrozen, 1); js_defn(J, O, "isExtensible", o_isExtensible, 1);
    js_defn(J, O, "is", o_is, 2); js_defn(J, O, "fromEntries", o_fromEntries, 1);
    js_defn(J, O, "getOwnPropertySymbols", o_values, 0);

    jsobj *fp = J->function_proto;
    fp->native = f_toString;
    js_defn(J, fp, "call", f_call, 1); js_defn(J, fp, "apply", f_apply, 2); js_defn(J, fp, "bind", f_bind, 1); js_defn(J, fp, "toString", f_toString, 0);
    mkctor(J, "Function", f_ctor, 1, fp);

    jsobj *ap = J->array_proto;
    js_defn(J, ap, "push", a_push, 1); js_defn(J, ap, "pop", a_pop, 0); js_defn(J, ap, "shift", a_shift, 0); js_defn(J, ap, "unshift", a_unshift, 1);
    js_defn(J, ap, "slice", a_slice, 2); js_defn(J, ap, "splice", a_splice, 2); js_defn(J, ap, "concat", a_concat, 1); js_defn(J, ap, "join", a_join, 1);
    js_defn(J, ap, "toString", a_toString, 0); js_defn(J, ap, "reverse", a_reverse, 0); js_defn(J, ap, "indexOf", a_indexOf, 1);
    js_defn(J, ap, "lastIndexOf", a_lastIndexOf, 1); js_defn(J, ap, "includes", a_includes, 1); js_defn(J, ap, "forEach", a_forEach, 1);
    js_defn(J, ap, "map", a_map, 1); js_defn(J, ap, "filter", a_filter, 1); js_defn(J, ap, "some", a_some, 1); js_defn(J, ap, "every", a_every, 1);
    js_defn(J, ap, "find", a_find, 1); js_defn(J, ap, "findIndex", a_findIndex, 1); js_defn(J, ap, "findLast", a_findLast, 1);
    js_defn(J, ap, "findLastIndex", a_findLastIndex, 1); js_defn(J, ap, "reduce", a_reduce, 1); js_defn(J, ap, "reduceRight", a_reduceRight, 1);
    js_defn(J, ap, "flat", a_flat, 0); js_defn(J, ap, "flatMap", a_flatMap, 1); js_defn(J, ap, "fill", a_fill, 1); js_defn(J, ap, "sort", a_sort, 1);
    js_defn(J, ap, "at", a_at, 1); js_defn(J, ap, "keys", a_keys, 0); js_defn(J, ap, "values", a_values, 0); js_defn(J, ap, "entries", a_entries, 0);
    js_defn(J, ap, "@@iterator", arr_iter, 0);
    jsobj *Ar = mkctor(J, "Array", a_ctor, 1, ap);
    js_defn(J, Ar, "isArray", a_isArray, 1); js_defn(J, Ar, "from", a_from, 1); js_defn(J, Ar, "of", a_of, 0);

    jsobj *sp = J->string_proto;
    js_defn(J, sp, "charAt", sp_charAt, 1); js_defn(J, sp, "charCodeAt", sp_charCodeAt, 1); js_defn(J, sp, "codePointAt", sp_codePointAt, 1);
    js_defn(J, sp, "indexOf", sp_indexOf, 1); js_defn(J, sp, "lastIndexOf", sp_lastIndexOf, 1); js_defn(J, sp, "includes", sp_includes, 1);
    js_defn(J, sp, "startsWith", sp_startsWith, 1); js_defn(J, sp, "endsWith", sp_endsWith, 1); js_defn(J, sp, "slice", sp_slice, 2);
    js_defn(J, sp, "substring", sp_substring, 2); js_defn(J, sp, "substr", sp_substr, 2); js_defn(J, sp, "toLowerCase", sp_toLowerCase, 0);
    js_defn(J, sp, "toUpperCase", sp_toUpperCase, 0); js_defn(J, sp, "toLocaleLowerCase", sp_toLowerCase, 0); js_defn(J, sp, "toLocaleUpperCase", sp_toUpperCase, 0);
    js_defn(J, sp, "trim", sp_trim, 0); js_defn(J, sp, "trimStart", sp_trimStart, 0); js_defn(J, sp, "trimEnd", sp_trimEnd, 0);
    js_defn(J, sp, "trimLeft", sp_trimStart, 0); js_defn(J, sp, "trimRight", sp_trimEnd, 0);
    js_defn(J, sp, "split", sp_split, 2); js_defn(J, sp, "replace", sp_replace, 2); js_defn(J, sp, "replaceAll", sp_replaceAll, 2);
    js_defn(J, sp, "match", sp_match, 1); js_defn(J, sp, "matchAll", sp_matchAll, 1); js_defn(J, sp, "search", sp_search, 1);
    js_defn(J, sp, "repeat", sp_repeat, 1); js_defn(J, sp, "padStart", sp_padStart, 2); js_defn(J, sp, "padEnd", sp_padEnd, 2);
    js_defn(J, sp, "toString", sp_toString, 0); js_defn(J, sp, "valueOf", sp_toString, 0); js_defn(J, sp, "concat", sp_concat, 1);
    js_defn(J, sp, "at", sp_at, 1); js_defn(J, sp, "localeCompare", sp_localeCompare, 1); js_defn(J, sp, "normalize", sp_normalize, 0);
    js_defn(J, sp, "@@iterator", arr_iter, 0);
    jsobj *St = mkctor(J, "String", s_ctor, 1, sp);
    js_defn(J, St, "fromCharCode", s_fromCharCode, 1); js_defn(J, St, "fromCodePoint", s_fromCharCode, 1);

    jsobj *np = J->number_proto;
    js_defn(J, np, "toString", np_toString, 1); js_defn(J, np, "toFixed", np_toFixed, 1); js_defn(J, np, "toPrecision", np_toPrecision, 1);
    js_defn(J, np, "valueOf", np_valueOf, 0); js_defn(J, np, "toLocaleString", np_toLocaleString, 0);
    jsobj *Nu = mkctor(J, "Number", n_ctor, 1, np);
    js_defn(J, Nu, "isInteger", n_isInteger, 1); js_defn(J, Nu, "isSafeInteger", n_isSafeInteger, 1); js_defn(J, Nu, "isFinite", n_isFinite, 1);
    js_defn(J, Nu, "isNaN", n_isNaN, 1); js_defn(J, Nu, "parseFloat", g_parseFloat, 1); js_defn(J, Nu, "parseInt", g_parseInt, 2);
    js_setp(J, Nu, "MAX_SAFE_INTEGER", jn(9007199254740991.0)); js_setp(J, Nu, "MIN_SAFE_INTEGER", jn(-9007199254740991.0));
    js_setp(J, Nu, "EPSILON", jn(2.220446049250313e-16)); js_setp(J, Nu, "MAX_VALUE", jn(1.7976931348623157e308));
    js_setp(J, Nu, "MIN_VALUE", jn(5e-324)); js_setp(J, Nu, "POSITIVE_INFINITY", jn(1.0 / 0.0));
    js_setp(J, Nu, "NEGATIVE_INFINITY", jn(-1.0 / 0.0)); js_setp(J, Nu, "NaN", jn(0.0 / 0.0));

    js_defn(J, J->boolean_proto, "toString", bp_toString, 0); js_defn(J, J->boolean_proto, "valueOf", bp_valueOf, 0);
    mkctor(J, "Boolean", b_ctor, 1, J->boolean_proto);

    jsobj *M = jnew(J, O_OBJ, J->object_proto);
    js_setp(J, G, "Math", jo(M));
    js_setp(J, M, "PI", jn(3.141592653589793)); js_setp(J, M, "E", jn(2.718281828459045)); js_setp(J, M, "LN2", jn(0.6931471805599453));
    js_setp(J, M, "LN10", jn(2.302585092994046)); js_setp(J, M, "SQRT2", jn(1.4142135623730951)); js_setp(J, M, "LOG2E", jn(1.4426950408889634));
    js_setp(J, M, "LOG10E", jn(0.4342944819032518)); js_setp(J, M, "SQRT1_2", jn(0.7071067811865476));
    js_defn(J, M, "floor", m_floor, 1); js_defn(J, M, "ceil", m_ceil, 1); js_defn(J, M, "round", m_round, 1); js_defn(J, M, "trunc", m_trunc, 1);
    js_defn(J, M, "abs", m_abs, 1); js_defn(J, M, "sign", m_sign, 1); js_defn(J, M, "sqrt", m_sqrt, 1); js_defn(J, M, "cbrt", m_cbrt, 1);
    js_defn(J, M, "pow", m_pow, 2); js_defn(J, M, "exp", m_exp, 1); js_defn(J, M, "log", m_log, 1); js_defn(J, M, "log2", m_log2, 1);
    js_defn(J, M, "log10", m_log10, 1); js_defn(J, M, "sin", m_sin, 1); js_defn(J, M, "cos", m_cos, 1); js_defn(J, M, "tan", m_tan, 1);
    js_defn(J, M, "atan", m_atan, 1); js_defn(J, M, "atan2", m_atan2, 2); js_defn(J, M, "asin", m_asin, 1); js_defn(J, M, "acos", m_acos, 1);
    js_defn(J, M, "random", m_random, 0); js_defn(J, M, "min", m_min, 2); js_defn(J, M, "max", m_max, 2); js_defn(J, M, "hypot", m_hypot, 2);
    js_defn(J, M, "fround", m_trunc, 1);
    jsobj *JS = jnew(J, O_OBJ, J->object_proto);
    js_setp(J, G, "JSON", jo(JS));
    js_defn(J, JS, "parse", json_parse, 2); js_defn(J, JS, "stringify", json_stringify, 3);

    jsobj *dp = J->date_proto;
    js_defn(J, dp, "getTime", dp_getTime, 0); js_defn(J, dp, "valueOf", dp_valueOf, 0); js_defn(J, dp, "getFullYear", dp_getFullYear, 0);
    js_defn(J, dp, "getYear", dp_getFullYear, 0);
    js_defn(J, dp, "getMonth", dp_getMonth, 0); js_defn(J, dp, "getDate", dp_getDate, 0); js_defn(J, dp, "getDay", dp_getDay, 0);
    js_defn(J, dp, "getHours", dp_getHours, 0); js_defn(J, dp, "getMinutes", dp_getMinutes, 0); js_defn(J, dp, "getSeconds", dp_getSeconds, 0);
    js_defn(J, dp, "getMilliseconds", dp_getMilliseconds, 0); js_defn(J, dp, "getTimezoneOffset", dp_getTimezoneOffset, 0);
    js_defn(J, dp, "getUTCFullYear", dp_getUTCFullYear, 0); js_defn(J, dp, "getUTCMonth", dp_getUTCMonth, 0); js_defn(J, dp, "getUTCDate", dp_getUTCDate, 0);
    js_defn(J, dp, "getUTCDay", dp_getUTCDay, 0); js_defn(J, dp, "getUTCHours", dp_getUTCHours, 0); js_defn(J, dp, "getUTCMinutes", dp_getUTCMinutes, 0);
    js_defn(J, dp, "getUTCSeconds", dp_getUTCSeconds, 0);
    js_defn(J, dp, "setTime", dp_setTime, 1); js_defn(J, dp, "setFullYear", dp_setFullYear, 3); js_defn(J, dp, "setMonth", dp_setMonth, 2);
    js_defn(J, dp, "setDate", dp_setDate, 1); js_defn(J, dp, "setHours", dp_setHours, 4); js_defn(J, dp, "setMinutes", dp_setMinutes, 3);
    js_defn(J, dp, "setSeconds", dp_setSeconds, 2); js_defn(J, dp, "setMilliseconds", dp_setMilliseconds, 1);
    js_defn(J, dp, "setUTCFullYear", dp_setUTCFullYear, 3); js_defn(J, dp, "setUTCMonth", dp_setUTCMonth, 2); js_defn(J, dp, "setUTCDate", dp_setUTCDate, 1);
    js_defn(J, dp, "setUTCHours", dp_setUTCHours, 4); js_defn(J, dp, "setUTCMinutes", dp_setUTCMinutes, 3); js_defn(J, dp, "setUTCSeconds", dp_setUTCSeconds, 2);
    js_defn(J, dp, "toISOString", dp_toISOString, 0); js_defn(J, dp, "toJSON", dp_toISOString, 0); js_defn(J, dp, "toString", dp_toString, 0);
    js_defn(J, dp, "toUTCString", dp_toUTCString, 0); js_defn(J, dp, "toGMTString", dp_toUTCString, 0); js_defn(J, dp, "toDateString", dp_toLocaleDateString, 0);
    js_defn(J, dp, "toLocaleDateString", dp_toLocaleDateString, 2); js_defn(J, dp, "toLocaleTimeString", dp_toLocaleTimeString, 2);
    js_defn(J, dp, "toLocaleString", dp_toLocaleString, 2); js_defn(J, dp, "toTimeString", dp_toLocaleTimeString, 0);
    jsobj *Da = mkctor(J, "Date", d_ctor, 7, dp);
    js_defn(J, Da, "now", d_now, 0); js_defn(J, Da, "parse", d_parse, 1); js_defn(J, Da, "UTC", d_UTC, 7);

    jsobj *rp = J->regexp_proto;
    js_defn(J, rp, "exec", re_exec, 1); js_defn(J, rp, "test", re_test, 1); js_defn(J, rp, "toString", re_toString, 0);
    mkctor(J, "RegExp", re_ctor, 2, rp);

    jsobj *ep = J->error_proto;
    js_setk(J, ep, J->s_name, S(J, "Error")); js_setk(J, ep, J->s_message, jsv_s(J->s_empty));
    js_defn(J, ep, "toString", ep_toString, 0);
    mkctor(J, "Error", e_Error, 1, ep);
    static const struct { const char *n; js_native f; } errs[] = {
        {"TypeError", e_TypeError}, {"RangeError", e_RangeError}, {"SyntaxError", e_SyntaxError}, {"ReferenceError", e_ReferenceError},
        {"EvalError", e_EvalError}, {"URIError", e_URIError}, {0, 0}
    };
    for (int i = 0; errs[i].n; i++) {
        jsobj *p = jnew(J, O_OBJ, ep);
        js_setk(J, p, J->s_name, S(J, errs[i].n));
        js_setk(J, p, J->s_message, jsv_s(J->s_empty));
        jsobj *c = mkctor(J, errs[i].n, errs[i].f, 1, p);
        c->proto = jget(J, jo(G), js_intern(J, "Error", -1)).u.o;
    }

    jsobj *pp = J->promise_proto;
    js_defn(J, pp, "then", pp_then, 2); js_defn(J, pp, "catch", pp_catch, 1); js_defn(J, pp, "finally", pp_finally, 1);
    jsobj *Pr = mkctor(J, "Promise", p_ctor, 1, pp);
    js_defn(J, Pr, "resolve", p_resolve, 1); js_defn(J, Pr, "reject", p_reject, 1); js_defn(J, Pr, "all", p_all, 1);
    js_defn(J, Pr, "allSettled", p_allSettled, 1); js_defn(J, Pr, "race", p_race, 1); js_defn(J, Pr, "any", p_any, 1);

    jsobj *mp = J->map_proto;
    js_defn(J, mp, "get", mapp_get, 1); js_defn(J, mp, "set", mapp_set, 2); js_defn(J, mp, "has", mapp_has, 1);
    js_defn(J, mp, "delete", mapp_delete, 1); js_defn(J, mp, "clear", coll_clear, 0); js_defn(J, mp, "forEach", mapp_forEach, 1);
    js_defn(J, mp, "keys", mapp_keys, 0); js_defn(J, mp, "values", mapp_values, 0); js_defn(J, mp, "entries", mapp_entries, 0);
    js_defn(J, mp, "@@iterator", mapp_entries, 0);
    mkctor(J, "Map", map_ctor, 0, mp);
    jsobj *wm = jnew(J, O_OBJ, mp);
    mkctor(J, "WeakMap", map_ctor, 0, wm);
    jsobj *stp = J->set_proto;
    js_defn(J, stp, "add", setp_add, 1); js_defn(J, stp, "has", setp_has, 1); js_defn(J, stp, "delete", setp_delete, 1);
    js_defn(J, stp, "clear", coll_clear, 0); js_defn(J, stp, "forEach", setp_forEach, 1); js_defn(J, stp, "values", setp_values, 0);
    js_defn(J, stp, "keys", setp_values, 0); js_defn(J, stp, "entries", setp_entries, 0); js_defn(J, stp, "@@iterator", setp_values, 0);
    mkctor(J, "Set", set_ctor, 0, stp);
    jsobj *ws = jnew(J, O_OBJ, stp);
    mkctor(J, "WeakSet", set_ctor, 0, ws);

    jsobj *Sy = js_newfunc(J, sym_ctor, 0, "Symbol", 0);
    js_setp(J, G, "Symbol", jo(Sy));
    js_setp(J, Sy, "iterator", S(J, "@@iterator")); js_setp(J, Sy, "asyncIterator", S(J, "@@asyncIterator"));
    js_setp(J, Sy, "toStringTag", S(J, "@@toStringTag")); js_setp(J, Sy, "hasInstance", S(J, "@@hasInstance"));
    js_setp(J, Sy, "toPrimitive", S(J, "@@toPrimitive")); js_defn(J, Sy, "for", sym_for, 1);
    js_defn(J, J->iter_proto, "next", iterp_next, 0);
    js_defn(J, J->iter_proto, "@@iterator", iter_self, 0);

    jsobj *Rf = jnew(J, O_OBJ, J->object_proto);
    js_setp(J, G, "Reflect", jo(Rf));
    js_defn(J, Rf, "ownKeys", rf_ownKeys, 1); js_defn(J, Rf, "has", rf_has, 2); js_defn(J, Rf, "get", rf_get, 2);
    js_defn(J, Rf, "set", rf_set, 3); js_defn(J, Rf, "apply", rf_apply, 3); js_defn(J, Rf, "construct", rf_construct, 2);
    js_defn(J, Rf, "getPrototypeOf", o_getPrototypeOf, 1); js_defn(J, Rf, "defineProperty", o_defineProperty, 3);

    js_defn(J, G, "parseInt", g_parseInt, 2); js_defn(J, G, "parseFloat", g_parseFloat, 1); js_defn(J, G, "isNaN", g_isNaN, 1);
    js_defn(J, G, "isFinite", g_isFinite, 1); js_defn(J, G, "encodeURIComponent", g_encodeURIComponent, 1);
    js_defn(J, G, "encodeURI", g_encodeURI, 1); js_defn(J, G, "decodeURIComponent", g_decodeURIComponent, 1);
    js_defn(J, G, "decodeURI", g_decodeURIComponent, 1); js_defn(J, G, "escape", g_encodeURIComponent, 1);
    js_defn(J, G, "unescape", g_decodeURIComponent, 1); js_defn(J, G, "queueMicrotask", g_queueMicrotask, 1);
    js_setp(J, G, "NaN", jn(0.0 / 0.0)); js_setp(J, G, "Infinity", jn(1.0 / 0.0)); js_setp(J, G, "undefined", UNDEF);
    js_setp(J, G, "globalThis", jo(G));
    jsobj *con = jnew(J, O_OBJ, J->object_proto);
    js_setp(J, G, "console", jo(con));
    static const char *cn[] = { "log", "warn", "error", "info", "debug", "trace", "dir", "table", "group", "groupEnd", "groupCollapsed", "time", "timeEnd", "assert", "count", 0 };
    for (int i = 0; cn[i]; i++) js_defn(J, con, cn[i], c_log, 0);
    for (int i = 0; i < G->np; i++) G->p[i].enumerable = 0;
}
