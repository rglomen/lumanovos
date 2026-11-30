/* =============================================================================
 *  Tarayici <-> LumanovJS baglantisi (tarayici.c icine eklenir)
 *    DOM sarmalayicilari (Element/Text/Document), style/classList/dataset,
 *    secici sorgulari, innerHTML, document.write, zamanlayicilar, cerez,
 *    ag (__http: fetch/XHR icin), yerel depolama, olay dagitimi.
 *  Olay sistemi, URL, fetch/XHR sarmalari ve gozlemciler JS baslangic
 *  kodundadir (js_prelude).
 * ============================================================================= */
#include "js.h"

#define JS_ARENA   (64u << 20)
#define JS_SCRIPT_STEPS  (6L * 1000 * 1000)
#define JS_EVENT_STEPS   (3L * 1000 * 1000)

static js_t *J;
static jsobj **wraps;
static jsobj *el_proto, *doc_o, *style_proto, *cl_proto;
static bool dom_dirty, js_enabled = true;
static char pending_nav[MAX_URL];
static int cur_script = -1;
static char *dw_buf;
static int dw_len, dw_cap;
static int js_errors, js_ran;
static char js_last_err[160];
static const char *doc_ready = "loading";

#define JFN(name) static jsval name(js_t *J_, jsval self, jsval *args, int argc, void *data)
#define JA(i) ((i) < argc ? args[i] : js_undef())
#define JUNUSED (void)J_; (void)self; (void)args; (void)argc; (void)data

static const struct js_hostclass el_class, doc_class, style_class, cl_class, ds_class, loc_class;

static jsval JS(const char *s) { return js_str(J, s, -1); }
static const char *jcs(jsval v) { return js_tostr(J, v)->s; }

static void js_log(const char *m, int n) {
#ifdef TB_DEBUG
    printf("JS> %.*s\n", n > 300 ? 300 : n, m);
#else
    (void)m; (void)n;
#endif
}

/* ---------------------------------------------------------------- sarmalayici */
static jsval wrap(int n) {
    if (n < 0 || n >= nnodes) return js_null();
    if (!wraps[n]) wraps[n] = js_newhost(J, &el_class, n, el_proto);
    return js_obj(wraps[n]);
}
static int unwrap(jsval v) { return js_hostid(v, &el_class); }

static bool connected(int n) { for (int k = n; k >= 0; k = nodes[k].parent) if (k == html_node) return true; return false; }
static bool is_ancestor(int a, int n) { for (int k = n; k >= 0; k = nodes[k].parent) if (k == a) return true; return false; }

static void fix_prev(int p) {
    int last = -1;
    for (int c = nodes[p].first; c >= 0; c = nodes[c].next) {
        nodes[c].prev_el = nodes[c].tag == T_TEXT ? -1 : last;
        if (nodes[c].tag != T_TEXT) last = c;
    }
}

static void dom_unlink(int n) {
    int p = nodes[n].parent;
    if (p < 0) return;
    int prev = -1;
    for (int c = nodes[p].first; c >= 0 && c != n; c = nodes[c].next) prev = c;
    if (prev < 0) nodes[p].first = nodes[n].next; else nodes[prev].next = nodes[n].next;
    if (nodes[p].last == n) nodes[p].last = prev;
    nodes[n].parent = -1;
    nodes[n].next = -1;
    fix_prev(p);
    dom_dirty = true;
}

#define FRAG_MARK 2                                   /* nodes[].checked == 2: DocumentFragment */
static void dom_insert(int p, int n, int ref) {
    if (p < 0 || n < 0 || n == p || is_ancestor(n, p)) return;
    if (nodes[n].tag == T_UNKNOWN && nodes[n].checked == FRAG_MARK) {   /* parca: cocuklarini tasi */
        while (nodes[n].first >= 0) dom_insert(p, nodes[n].first, ref);
        return;
    }
    dom_unlink(n);
    nodes[n].parent = p;
    if (ref < 0 || nodes[ref].parent != p) {
        if (nodes[p].last >= 0) nodes[nodes[p].last].next = n; else nodes[p].first = n;
        nodes[p].last = n;
        nodes[n].next = -1;
    } else {
        int prev = -1;
        for (int c = nodes[p].first; c >= 0 && c != ref; c = nodes[c].next) prev = c;
        nodes[n].next = ref;
        if (prev < 0) nodes[p].first = n; else nodes[prev].next = n;
    }
    fix_prev(p);
    dom_dirty = true;
}

static void dom_clear(int n) { while (nodes[n].first >= 0) dom_unlink(nodes[n].first); }

/* ---------------------------------------------------------------- metin / seri hale getirme */
struct dsb { char *b; int n, cap; };
static void dsb_put(struct dsb *s, const char *p, int n) {
    if (n <= 0) return;
    if (s->n + n + 1 > s->cap) {
        int nc = s->cap ? s->cap * 2 : 1024;
        while (nc < s->n + n + 1) nc *= 2;
        char *nb = realloc(s->b, (size_t)nc);
        if (!nb) return;
        s->b = nb;
        s->cap = nc;
    }
    memcpy(s->b + s->n, p, (size_t)n);
    s->n += n;
    s->b[s->n] = 0;
}

static void text_of(int root, struct dsb *s, bool inner) {
    for (int n = root; n >= 0;) {
        if (nodes[n].tag == T_TEXT) dsb_put(s, nodes[n].text, nodes[n].tlen);
        bool skip = inner && n != root && (nodes[n].tag == T_script || nodes[n].tag == T_style || nodes[n].st.display == D_NONE);
        if (nodes[n].first >= 0 && !skip && nodes[n].tag != T_TEXT) { n = nodes[n].first; continue; }
        while (n >= 0 && n != root && nodes[n].next < 0) n = nodes[n].parent;
        if (n < 0 || n == root) break;
        n = nodes[n].next;
    }
}

static void esc_put(struct dsb *s, const char *p, int n, bool attr) {
    int b = 0;
    for (int i = 0; i < n; i++) {
        const char *r = p[i] == '&' ? "&amp;" : p[i] == '<' ? "&lt;" : p[i] == '>' ? "&gt;" : attr && p[i] == '"' ? "&quot;" : 0;
        if (!r) continue;
        dsb_put(s, p + b, i - b);
        dsb_put(s, r, (int)strlen(r));
        b = i + 1;
    }
    dsb_put(s, p + b, n - b);
}

static const char *tag_name_of(int n) { return nodes[n].tag == T_UNKNOWN ? "div" : tag_names[nodes[n].tag]; }

static void serialize(int n, struct dsb *s, int depth) {
    if (depth > 200) return;
    if (nodes[n].tag == T_TEXT) {
        int p = nodes[n].parent;
        if (p >= 0 && (nodes[p].tag == T_script || nodes[p].tag == T_style)) dsb_put(s, nodes[n].text, nodes[n].tlen);
        else esc_put(s, nodes[n].text, nodes[n].tlen, false);
        return;
    }
    if (nodes[n].tag == T_svg && nodes[n].text) { dsb_put(s, nodes[n].text, nodes[n].tlen); return; }
    const char *t = tag_name_of(n);
    dsb_put(s, "<", 1);
    dsb_put(s, t, (int)strlen(t));
    if (nodes[n].attrs && nodes[n].alen > 0) {
        int l = nodes[n].alen;
        while (l > 0 && (nodes[n].attrs[l - 1] == '/' || sp(nodes[n].attrs[l - 1]))) l--;
        if (l > 0) { if (!sp(nodes[n].attrs[0])) dsb_put(s, " ", 1); dsb_put(s, nodes[n].attrs, l); }
    }
    dsb_put(s, ">", 1);
    if (is_void(nodes[n].tag)) return;
    for (int c = nodes[n].first; c >= 0; c = nodes[c].next) serialize(c, s, depth + 1);
    dsb_put(s, "</", 2);
    dsb_put(s, t, (int)strlen(t));
    dsb_put(s, ">", 1);
}

static void parse_into(const char *s, const char *e, int root);

static void set_inner_html(int n, const char *src, int len) {
    dom_clear(n);
    if (len <= 0) return;
    char *copy = aalloc(len + 1);
    if (!copy) return;
    memcpy(copy, src, (size_t)len);
    copy[len] = 0;
    parse_into(copy, copy + len, n);
    for (int c = 0; c < nnodes; c++) if (nodes[c].parent == n) {}
    fix_prev(n);
    dom_dirty = true;
}

static void set_text(int n, const char *s, int len) {
    dom_clear(n);
    if (len <= 0) return;
    int saved = nodes[n].tag;
    /* add_text tablo/ul gibi ogelerde bosluklari atar: gecici olarak div say */
    nodes[n].tag = T_div;
    add_text(n, s, len, true);
    nodes[n].tag = (int16_t)saved;
    dom_dirty = true;
}

/* ---------------------------------------------------------------- nitelikler */
struct aseg { const char *name; int nl; const char *s; int sl; };
static int attr_segs(int n, struct aseg *out, int max) {
    const char *a = nodes[n].attrs, *e = a ? a + nodes[n].alen : 0;
    int k = 0;
    if (!a) return 0;
    while (a < e && k < max) {
        while (a < e && (sp(*a) || *a == '/')) a++;
        const char *ns = a;
        while (a < e && !sp(*a) && *a != '=' && *a != '>' && *a != '/') a++;
        int nl = (int)(a - ns);
        const char *q = a;
        while (q < e && sp(*q)) q++;
        if (q < e && *q == '=') {
            q++;
            while (q < e && sp(*q)) q++;
            if (q < e && (*q == '"' || *q == '\'')) { char c = *q++; while (q < e && *q != c) q++; if (q < e) q++; }
            else while (q < e && !sp(*q) && *q != '>') q++;
            a = q;
        }
        if (nl > 0) { out[k].name = ns; out[k].nl = nl; out[k].s = ns; out[k].sl = (int)(a - ns); k++; }
        else if (a < e) a++;
    }
    return k;
}

static void set_attr(int n, const char *name, const char *val) {
    if (n < 0 || nodes[n].tag == T_TEXT) return;
    struct aseg segs[64];
    int ns = attr_segs(n, segs, 64), nl = (int)strlen(name);
    struct dsb s = {0};
    for (int i = 0; i < ns; i++) {
        if (segs[i].nl == nl && ieqn(segs[i].name, name, nl)) continue;
        dsb_put(&s, " ", 1);
        dsb_put(&s, segs[i].s, segs[i].sl);
    }
    if (val) {
        dsb_put(&s, " ", 1);
        dsb_put(&s, name, nl);
        dsb_put(&s, "=\"", 2);
        esc_put(&s, val, (int)strlen(val), true);
        dsb_put(&s, "\"", 1);
    }
    char *na = aalloc(s.n + 1);
    if (na) {
        if (s.n) memcpy(na, s.b, (size_t)s.n);
        na[s.n] = 0;
        nodes[n].attrs = na;
        nodes[n].alen = s.n;
    }
    free(s.b);
    if (ieqn(name, "id", 3) || ieqn(name, "class", 6)) { nodes[n].nch = 0; nodes[n].id = 0; nodes[n].idh = 0; set_classes(n); }
    dom_dirty = true;
}

static jsval get_attr_v(int n, const char *name) {
    if (n < 0 || nodes[n].tag == T_TEXT) return js_null();
    static char v[8192];
    if (!node_attr(n, name, v, sizeof v)) return js_null();
    return JS(v);
}

/* ---------------------------------------------------------------- secici sorgulari */
static int split_sel(const char *s, const char **parts, int *lens, int max) {
    int k = 0, depth = 0;
    char q = 0;
    const char *b = s;
    for (const char *p = s;; p++) {
        if (q) { if (*p == q) q = 0; if (*p) continue; }
        if (*p == '"' || *p == '\'') { q = *p; continue; }
        if (*p == '(' || *p == '[') depth++;
        else if (*p == ')' || *p == ']') depth--;
        if ((*p == ',' && depth == 0) || !*p) {
            if (k < max) { parts[k] = b; lens[k] = (int)(p - b); k++; }
            b = p + 1;
            if (!*p) break;
        }
    }
    return k;
}

static int query(int root, const char *selector, int *out, int max) {
    const char *parts[16];
    int lens[16];
    int np = split_sel(selector, parts, lens, 16);
    static struct sel sl[16];
    int ok[16];
    for (int i = 0; i < np; i++) {
        const char *b = parts[i], *e = parts[i] + lens[i];
        while (b < e && sp(*b)) b++;
        while (e > b && sp(e[-1])) e--;
        ok[i] = e > b && parse_selector(b, e, &sl[i]) && sl[i].n > 0;
        /* :scope / > ilk konum gibi destek disi secicileri at */
    }
    int k = 0;
    for (int n = root; n >= 0 && k < max;) {
        if (n != root && nodes[n].tag != T_TEXT)
            for (int i = 0; i < np; i++) if (ok[i] && match_sel(&sl[i], sl[i].n - 1, n)) { out[k++] = n; break; }
        if (nodes[n].first >= 0 && nodes[n].tag != T_TEXT) { n = nodes[n].first; continue; }
        while (n >= 0 && n != root && nodes[n].next < 0) n = nodes[n].parent;
        if (n < 0 || n == root) break;
        n = nodes[n].next;
    }
    return k;
}

static bool matches_sel(int n, const char *selector) {
    const char *parts[16];
    int lens[16];
    int np = split_sel(selector, parts, lens, 16);
    for (int i = 0; i < np; i++) {
        struct sel s;
        const char *b = parts[i], *e = parts[i] + lens[i];
        while (b < e && sp(*b)) b++;
        while (e > b && sp(e[-1])) e--;
        if (e > b && parse_selector(b, e, &s) && s.n > 0 && match_sel(&s, s.n - 1, n)) return true;
    }
    return false;
}

static jsval arr_of(const int *ns, int k) {
    jsobj *a = js_newarr(J);
    for (int i = 0; i < k; i++) js_arr_push(J, a, wrap(ns[i]));
    return js_obj(a);
}

static int *qbuf;
#define QMAX 20000

/* ---------------------------------------------------------------- yerlesim kutusu (ogelerden) */
static bool node_box(int n, int *bx, int *by, int *bw, int *bh) {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < nitems; i++) {
        int m = items[i].node;
        bool in = false;
        for (int k = m; k >= 0; k = nodes[k].parent) if (k == n) { in = true; break; }
        if (!in) continue;
        struct item *it = &items[i];
        if (it->x < x0) x0 = it->x;
        if (it->y < y0) y0 = it->y;
        if (it->x + it->w > x1) x1 = it->x + it->w;
        if (it->y + it->h > y1) y1 = it->y + it->h;
    }
    if (x1 < x0) { *bx = *by = *bw = *bh = 0; return false; }
    *bx = x0; *by = y0; *bw = x1 - x0; *bh = y1 - y0;
    return true;
}

/* ---------------------------------------------------------------- style nesnesi */
static void kebab(const char *k, char *out, int max) {
    int o = 0;
    if (!strcmp(k, "cssFloat")) k = "float";
    for (const char *p = k; *p && o < max - 2; p++) {
        if (*p >= 'A' && *p <= 'Z') { out[o++] = '-'; out[o++] = (char)(*p + 32); }
        else out[o++] = *p;
    }
    out[o] = 0;
}

/* style niteligindeki prop degerini bul */
static bool style_get(int n, const char *prop, char *out, int max) {
    static char st[8192];
    out[0] = 0;
    if (!node_attr(n, "style", st, sizeof st)) return false;
    int pl = (int)strlen(prop);
    for (char *p = st; *p;) {
        while (*p && (sp(*p) || *p == ';')) p++;
        char *ks = p;
        while (*p && *p != ':' && *p != ';') p++;
        char *ke = p;
        while (ke > ks && sp(ke[-1])) ke--;
        if (*p != ':') { while (*p && *p != ';') p++; continue; }
        p++;
        char *vs = p;
        int depth = 0;
        while (*p && (*p != ';' || depth)) { if (*p == '(') depth++; else if (*p == ')') depth--; p++; }
        char *ve = p;
        while (vs < ve && sp(*vs)) vs++;
        while (ve > vs && sp(ve[-1])) ve--;
        if ((int)(ke - ks) == pl && ieqn(ks, prop, pl)) {
            int l = (int)(ve - vs) < max - 1 ? (int)(ve - vs) : max - 1;
            memcpy(out, vs, (size_t)l);
            out[l] = 0;
            return true;
        }
    }
    return false;
}

static void style_set(int n, const char *prop, const char *val) {
    static char st[8192];
    struct dsb s = {0};
    if (!node_attr(n, "style", st, sizeof st)) st[0] = 0;
    int pl = (int)strlen(prop);
    for (char *p = st; *p;) {
        while (*p && (sp(*p) || *p == ';')) p++;
        if (!*p) break;
        char *ds = p, *ks = p;
        while (*p && *p != ':' && *p != ';') p++;
        char *ke = p;
        while (ke > ks && sp(ke[-1])) ke--;
        int depth = 0;
        while (*p && (*p != ';' || depth)) { if (*p == '(') depth++; else if (*p == ')') depth--; p++; }
        if ((int)(ke - ks) == pl && ieqn(ks, prop, pl)) continue;
        dsb_put(&s, ds, (int)(p - ds));
        dsb_put(&s, ";", 1);
    }
    if (val && *val) { dsb_put(&s, prop, pl); dsb_put(&s, ":", 1); dsb_put(&s, val, (int)strlen(val)); dsb_put(&s, ";", 1); }
    set_attr(n, "style", s.b ? s.b : "");
    free(s.b);
}

static int style_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_;
    int n = js_hostid(js_obj(o), &style_class);
    if (n < 0) return 0;
    if (js_streq(key, "cssText")) { *out = get_attr_v(n, "style"); if (out->t == JS_NULL) *out = JS(""); return 1; }
    if (js_streq(key, "length")) { *out = js_num(0); return 1; }
    if (key->len && key->s[0] >= 'a' && key->s[0] <= 'z' && !strchr(key->s, '_')) {
        if (js_streq(key, "setProperty") || js_streq(key, "removeProperty") || js_streq(key, "getPropertyValue") || js_streq(key, "item")) return 0;
        char k[96], v[512];
        kebab(key->s, k, sizeof k);
        style_get(n, k, v, sizeof v);
        *out = JS(v);
        return 1;
    }
    return 0;
}
static int style_hset(js_t *J_, jsobj *o, jsstr *key, jsval v) {
    (void)J_;
    int n = js_hostid(js_obj(o), &style_class);
    if (n < 0) return 0;
    if (js_streq(key, "cssText")) { set_attr(n, "style", jcs(v)); return 1; }
    char k[96];
    kebab(key->s, k, sizeof k);
    style_set(n, k, v.t == JS_NULL || v.t == JS_UNDEF ? "" : jcs(v));
    return 1;
}
JFN(st_setProperty) { JUNUSED; int n = js_hostid(self, &style_class); if (n >= 0) style_set(n, jcs(JA(0)), JA(1).t == JS_NULL ? "" : jcs(JA(1))); return js_undef(); }
JFN(st_removeProperty) { JUNUSED; int n = js_hostid(self, &style_class); if (n >= 0) style_set(n, jcs(JA(0)), ""); return JS(""); }
JFN(st_getPropertyValue) { JUNUSED; int n = js_hostid(self, &style_class); char v[512] = ""; if (n >= 0) style_get(n, jcs(JA(0)), v, sizeof v); return JS(v); }
static const struct js_hostclass style_class = { "CSSStyleDeclaration", style_hget, style_hset };

/* ---------------------------------------------------------------- classList */
static bool has_cls(int n, const char *c) {
    static char v[2048];
    if (!node_attr(n, "class", v, sizeof v)) return false;
    int cl = (int)strlen(c);
    for (char *p = v; *p;) {
        while (*p && sp(*p)) p++;
        char *s = p;
        while (*p && !sp(*p)) p++;
        if (p - s == cl && !memcmp(s, c, (size_t)cl)) return true;
    }
    return false;
}
static void cls_mod(int n, const char *c, int op) {          /* op 1 ekle, 0 cikar */
    static char v[2048];
    if (!*c) return;
    if (!node_attr(n, "class", v, sizeof v)) v[0] = 0;
    struct dsb s = {0};
    int cl = (int)strlen(c);
    bool found = false;
    for (char *p = v; *p;) {
        while (*p && sp(*p)) p++;
        char *st = p;
        while (*p && !sp(*p)) p++;
        if (p == st) break;
        if (p - st == cl && !memcmp(st, c, (size_t)cl)) { found = true; if (!op) continue; }
        if (s.n) dsb_put(&s, " ", 1);
        dsb_put(&s, st, (int)(p - st));
    }
    if (op && !found) { if (s.n) dsb_put(&s, " ", 1); dsb_put(&s, c, cl); }
    if (op && found) { free(s.b); return; }
    if (!op && !found) { free(s.b); return; }
    set_attr(n, "class", s.b ? s.b : "");
    free(s.b);
}
static int cl_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_;
    int n = js_hostid(js_obj(o), &cl_class);
    if (n < 0) return 0;
    if (js_streq(key, "value")) { *out = get_attr_v(n, "class"); if (out->t == JS_NULL) *out = JS(""); return 1; }
    if (js_streq(key, "length")) {
        static char v[2048];
        int c = 0;
        if (node_attr(n, "class", v, sizeof v)) for (char *p = v; *p;) { while (*p && sp(*p)) p++; if (!*p) break; c++; while (*p && !sp(*p)) p++; }
        *out = js_num(c);
        return 1;
    }
    return 0;
}
static const struct js_hostclass cl_class = { "DOMTokenList", cl_hget, 0 };
JFN(cl_add) { JUNUSED; int n = js_hostid(self, &cl_class); for (int i = 0; i < argc && n >= 0; i++) cls_mod(n, jcs(args[i]), 1); return js_undef(); }
JFN(cl_remove) { JUNUSED; int n = js_hostid(self, &cl_class); for (int i = 0; i < argc && n >= 0; i++) cls_mod(n, jcs(args[i]), 0); return js_undef(); }
JFN(cl_contains) { JUNUSED; int n = js_hostid(self, &cl_class); return js_bool(n >= 0 && has_cls(n, jcs(JA(0)))); }
JFN(cl_toggle) {
    JUNUSED;
    int n = js_hostid(self, &cl_class);
    if (n < 0) return js_bool(0);
    const char *c = jcs(JA(0));
    bool on = argc > 1 && JA(1).t != JS_UNDEF ? js_truthy(JA(1)) : !has_cls(n, c);
    cls_mod(n, c, on);
    return js_bool(on);
}
JFN(cl_replace) { JUNUSED; int n = js_hostid(self, &cl_class); if (n < 0 || !has_cls(n, jcs(JA(0)))) return js_bool(0); cls_mod(n, jcs(JA(0)), 0); cls_mod(n, jcs(JA(1)), 1); return js_bool(1); }
JFN(cl_item) {
    JUNUSED;
    int n = js_hostid(self, &cl_class), want = (int)js_tonum(J, JA(0)), c = 0;
    static char v[2048];
    if (n < 0 || !node_attr(n, "class", v, sizeof v)) return js_null();
    for (char *p = v; *p;) {
        while (*p && sp(*p)) p++;
        char *s = p;
        while (*p && !sp(*p)) p++;
        if (p > s && c++ == want) return js_str(J, s, (int)(p - s));
    }
    return js_null();
}

/* ---------------------------------------------------------------- dataset */
static int ds_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_;
    int n = js_hostid(js_obj(o), &ds_class);
    if (n < 0) return 0;
    char k[128] = "data-";
    kebab(key->s, k + 5, sizeof k - 5);
    jsval v = get_attr_v(n, k);
    *out = v.t == JS_NULL ? js_undef() : v;
    return 1;
}
static int ds_hset(js_t *J_, jsobj *o, jsstr *key, jsval v) {
    (void)J_;
    int n = js_hostid(js_obj(o), &ds_class);
    if (n < 0) return 0;
    char k[128] = "data-";
    kebab(key->s, k + 5, sizeof k - 5);
    set_attr(n, k, jcs(v));
    return 1;
}
static const struct js_hostclass ds_class = { "DOMStringMap", ds_hget, ds_hset };

/* ---------------------------------------------------------------- Element ozellikleri */
static jsval children_arr(int n, bool elements_only) {
    jsobj *a = js_newarr(J);
    if (n >= 0) for (int c = nodes[n].first; c >= 0; c = nodes[c].next) if (!elements_only || nodes[c].tag != T_TEXT) js_arr_push(J, a, wrap(c));
    return js_obj(a);
}

static const char *upper_tag(int n) {
    static char b[32];
    const char *t = tag_name_of(n);
    int i = 0;
    for (; t[i] && i < 31; i++) b[i] = (char)(t[i] >= 'a' && t[i] <= 'z' ? t[i] - 32 : t[i]);
    b[i] = 0;
    return b;
}

static jsval url_attr(int n, const char *name) {
    static char v[MAX_URL], u[MAX_URL];
    if (!node_attr(n, name, v, sizeof v)) return JS("");
    resolve_url(base_url, v, u, sizeof u);
    return JS(u);
}

#define K(s) js_streq(key, s)
static int el_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_;
    int n = js_hostid(js_obj(o), &el_class);
    if (n < 0 || n >= nnodes || !key->len) return 0;
    struct node *d = &nodes[n];
    bool txt = d->tag == T_TEXT;
    char c0 = key->s[0];
    switch (c0) {
    case 'a':
        if (K("attributes")) {
            jsobj *a = js_newarr(J);
            struct aseg segs[64];
            int ns = txt ? 0 : attr_segs(n, segs, 64);
            for (int i = 0; i < ns; i++) {
                char nm[64];
                int l = segs[i].nl < 63 ? segs[i].nl : 63;
                memcpy(nm, segs[i].name, (size_t)l); nm[l] = 0;
                jsobj *at = js_newobj(J);
                js_setp(J, at, "name", JS(nm));
                js_setp(J, at, "value", get_attr_v(n, nm));
                js_arr_push(J, a, js_obj(at));
            }
            *out = js_obj(a);
            return 1;
        }
        if (K("alt")) { *out = get_attr_v(n, "alt"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        if (K("action")) { *out = url_attr(n, "action"); return 1; }
        break;
    case 'c':
        if (K("className")) { *out = txt ? js_undef() : get_attr_v(n, "class"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        if (K("classList")) { *out = js_obj(js_newhost(J, &cl_class, n, cl_proto)); return 1; }
        if (K("children")) { *out = children_arr(n, true); return 1; }
        if (K("childNodes")) { *out = children_arr(n, false); return 1; }
        if (K("childElementCount")) { int c = 0; for (int k = d->first; k >= 0; k = nodes[k].next) if (nodes[k].tag != T_TEXT) c++; *out = js_num(c); return 1; }
        if (K("checked")) { *out = js_bool(d->checked == 1); return 1; }
        if (K("clientWidth") || K("clientHeight")) { int x, y, w, h; node_box(n, &x, &y, &w, &h); *out = js_num(K("clientWidth") ? w : h); return 1; }
        if (K("content")) { *out = wrap(n); return 1; }
        break;
    case 'd':
        if (K("dataset")) { *out = js_obj(js_newhost(J, &ds_class, n, 0)); return 1; }
        if (K("disabled")) { *out = js_bool(!txt && node_attr(n, "disabled", 0, 0)); return 1; }
        if (K("data") && txt) { *out = js_str(J, d->text, d->tlen); return 1; }
        break;
    case 'f':
        if (K("firstChild")) { *out = wrap(d->first); return 1; }
        if (K("firstElementChild")) { int k = d->first; while (k >= 0 && nodes[k].tag == T_TEXT) k = nodes[k].next; *out = wrap(k); return 1; }
        if (K("form")) { *out = wrap(form_of(n)); return 1; }
        break;
    case 'h':
        if (K("href")) { *out = url_attr(n, "href"); return 1; }
        if (K("hidden")) { *out = js_bool(!txt && node_attr(n, "hidden", 0, 0)); return 1; }
        if (K("hash") || K("host") || K("hostname") || K("pathname")) return 0;
        break;
    case 'i':
        if (K("id")) { *out = txt ? js_undef() : get_attr_v(n, "id"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        if (K("innerHTML")) {
            struct dsb s = {0};
            for (int c = d->first; c >= 0; c = nodes[c].next) serialize(c, &s, 0);
            *out = js_str(J, s.b ? s.b : "", s.n);
            free(s.b);
            return 1;
        }
        if (K("innerText")) { struct dsb s = {0}; text_of(n, &s, true); *out = js_str(J, s.b ? s.b : "", s.n); free(s.b); return 1; }
        if (K("isConnected")) { *out = js_bool(connected(n)); return 1; }
        break;
    case 'l':
        if (K("lastChild")) { *out = wrap(d->last); return 1; }
        if (K("lastElementChild")) { int k = -1; for (int c = d->first; c >= 0; c = nodes[c].next) if (nodes[c].tag != T_TEXT) k = c; *out = wrap(k); return 1; }
        if (K("localName")) { *out = JS(txt ? "#text" : tag_name_of(n)); return 1; }
        if (K("length") && txt) { *out = js_num(d->tlen); return 1; }
        break;
    case 'n':
        if (K("nodeType")) { *out = js_num(txt ? 3 : d->checked == FRAG_MARK && d->tag == T_UNKNOWN ? 11 : 1); return 1; }
        if (K("nodeName")) { *out = JS(txt ? "#text" : upper_tag(n)); return 1; }
        if (K("nodeValue")) { *out = txt ? js_str(J, d->text, d->tlen) : js_null(); return 1; }
        if (K("nextSibling")) { *out = wrap(d->next); return 1; }
        if (K("nextElementSibling")) { int k = d->next; while (k >= 0 && nodes[k].tag == T_TEXT) k = nodes[k].next; *out = wrap(k); return 1; }
        if (K("name")) { *out = get_attr_v(n, "name"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        break;
    case 'o':
        if (K("outerHTML")) { struct dsb s = {0}; serialize(n, &s, 0); *out = js_str(J, s.b ? s.b : "", s.n); free(s.b); return 1; }
        if (K("ownerDocument")) { *out = js_obj(doc_o); return 1; }
        if (K("offsetWidth") || K("offsetHeight") || K("offsetTop") || K("offsetLeft")) {
            int x, y, w, h;
            node_box(n, &x, &y, &w, &h);
            *out = js_num(K("offsetWidth") ? w : K("offsetHeight") ? h : K("offsetTop") ? y : x);
            return 1;
        }
        if (K("offsetParent")) { *out = connected(n) && d->st.display != D_NONE ? wrap(body_node) : js_null(); return 1; }
        if (K("options")) { jsobj *a = js_newarr(J); for (int c = d->first; c >= 0; c = nodes[c].next) if (nodes[c].tag == T_option) js_arr_push(J, a, wrap(c)); *out = js_obj(a); return 1; }
        break;
    case 'p':
        if (K("parentNode") || K("parentElement")) { *out = n == html_node ? (K("parentNode") ? js_obj(doc_o) : js_null()) : wrap(d->parent); return 1; }
        if (K("previousSibling")) { int p = d->parent, prev = -1; if (p >= 0) for (int c = nodes[p].first; c >= 0 && c != n; c = nodes[c].next) prev = c; *out = wrap(prev); return 1; }
        if (K("previousElementSibling")) { *out = wrap(txt ? -1 : d->prev_el); return 1; }
        if (K("placeholder")) { *out = get_attr_v(n, "placeholder"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        break;
    case 's':
        if (K("style")) { *out = js_obj(js_newhost(J, &style_class, n, style_proto)); return 1; }
        if (K("src")) { *out = url_attr(n, "src"); return 1; }
        if (K("scrollTop") || K("scrollLeft")) { *out = js_num(n == html_node || n == body_node ? scroll_y : 0); return 1; }
        if (K("scrollHeight") || K("scrollWidth")) { int x, y, w, h; node_box(n, &x, &y, &w, &h); *out = js_num(K("scrollHeight") ? h : w); return 1; }
        if (K("selected")) { *out = js_bool(!txt && node_attr(n, "selected", 0, 0)); return 1; }
        if (K("selectedIndex")) {
            int i = 0, sel = -1;
            for (int c = d->first; c >= 0; c = nodes[c].next) if (nodes[c].tag == T_option) { char ot[256]; option_text(c, ot, sizeof ot); if (d->value && !strcmp(ot, d->value)) sel = i; i++; }
            *out = js_num(sel < 0 && i ? 0 : sel);
            return 1;
        }
        if (K("shadowRoot")) { *out = js_null(); return 1; }
        break;
    case 't':
        if (K("tagName")) { *out = txt ? js_undef() : JS(upper_tag(n)); return 1; }
        if (K("textContent")) {
            if (txt) { *out = js_str(J, d->text, d->tlen); return 1; }
            struct dsb s = {0};
            text_of(n, &s, false);
            *out = js_str(J, s.b ? s.b : "", s.n);
            free(s.b);
            return 1;
        }
        if (K("type")) { *out = get_attr_v(n, "type"); if (out->t == JS_NULL) *out = JS(d->tag == T_input ? "text" : d->tag == T_button ? "submit" : ""); return 1; }
        if (K("title")) { *out = get_attr_v(n, "title"); if (out->t == JS_NULL) *out = JS(""); return 1; }
        break;
    case 'v':
        if (K("value")) {
            if (d->value) *out = JS(d->value);
            else { *out = get_attr_v(n, "value"); if (out->t == JS_NULL) *out = JS(""); }
            return 1;
        }
        break;
    case 'w':
        if (K("width") || K("height")) return 0;
        break;
    }
    return 0;
}

static void set_value(int n, const char *v) {
    if (!nodes[n].value) nodes[n].value = aalloc(256);
    if (nodes[n].value) snprintf(nodes[n].value, 256, "%s", v);
    dom_dirty = true;
}

static int el_hset(js_t *J_, jsobj *o, jsstr *key, jsval v) {
    (void)J_;
    int n = js_hostid(js_obj(o), &el_class);
    if (n < 0 || n >= nnodes || !key->len) return 0;
    struct node *d = &nodes[n];
    bool txt = d->tag == T_TEXT;
    if (K("textContent") || K("innerText") || (txt && (K("nodeValue") || K("data")))) {
        jsstr *s = js_tostr(J, v);
        if (txt) {
            char *b = aalloc(s->len + 1);
            if (b) { memcpy(b, s->s, (size_t)s->len); b[s->len] = 0; d->text = b; d->tlen = s->len; dom_dirty = true; }
        } else set_text(n, s->s, s->len);
        return 1;
    }
    if (txt) return 0;
    if (K("innerHTML")) { jsstr *s = js_tostr(J, v); set_inner_html(n, s->s, s->len); return 1; }
    if (K("outerHTML")) {
        jsstr *s = js_tostr(J, v);
        int p = d->parent;
        if (p < 0) return 1;
        int tmp = new_node(T_div, -1);
        if (tmp < 0) return 1;
        set_inner_html(tmp, s->s, s->len);
        int ref = d->next;
        while (nodes[tmp].first >= 0) dom_insert(p, nodes[tmp].first, ref);
        dom_unlink(n);
        return 1;
    }
    if (K("id")) { set_attr(n, "id", jcs(v)); return 1; }
    if (K("className")) { set_attr(n, "class", jcs(v)); return 1; }
    if (K("value")) { set_value(n, jcs(v)); return 1; }
    if (K("checked")) { d->checked = (uint8_t)js_truthy(v); dom_dirty = true; return 1; }
    if (K("hidden") || K("disabled") || K("selected") || K("required") || K("readOnly")) {
        char nm[16];
        snprintf(nm, sizeof nm, "%s", K("readOnly") ? "readonly" : key->s);
        set_attr(n, nm, js_truthy(v) ? "" : 0);
        return 1;
    }
    if (K("style")) { set_attr(n, "style", jcs(v)); return 1; }
    if (K("href") || K("src") || K("title") || K("alt") || K("type") || K("name") || K("placeholder") || K("action") ||
        K("method") || K("target") || K("rel") || K("lang") || K("dir") || K("srcset") || K("htmlFor") || K("tabIndex") ||
        (K("width") && d->tag == T_img) || (K("height") && d->tag == T_img)) {
        set_attr(n, K("htmlFor") ? "for" : K("tabIndex") ? "tabindex" : key->s, jcs(v));
        if ((K("src") || K("srcset")) && d->tag == T_img) d->img = -1;
        return 1;
    }
    if (K("selectedIndex")) {
        int want = (int)js_tonum(J, v), i = 0;
        for (int c = d->first; c >= 0; c = nodes[c].next) if (nodes[c].tag == T_option) { if (i++ == want) { char ot[256]; option_text(c, ot, sizeof ot); set_value(n, ot); } }
        return 1;
    }
    if (K("scrollTop")) { if (n == html_node || n == body_node) scroll_y = (int)js_tonum(J, v); return 1; }
    return 0;
}
#undef K
static const struct js_hostclass el_class = { "Element", el_hget, el_hset };

/* ---------------------------------------------------------------- Element yontemleri */
static int argnode(jsval v) { int n = unwrap(v); return n; }
static int self_node(jsval self) { if (self.t == JS_OBJ && self.u.o == doc_o) return html_node; return unwrap(self); }

JFN(el_getAttribute) { JUNUSED; return get_attr_v(unwrap(self), jcs(JA(0))); }
JFN(el_setAttribute) { JUNUSED; int n = unwrap(self); if (n >= 0) set_attr(n, jcs(JA(0)), jcs(JA(1))); if (n >= 0 && nodes[n].tag == T_img) nodes[n].img = -1; return js_undef(); }
JFN(el_removeAttribute) { JUNUSED; int n = unwrap(self); if (n >= 0) set_attr(n, jcs(JA(0)), 0); return js_undef(); }
JFN(el_hasAttribute) { JUNUSED; int n = unwrap(self); return js_bool(n >= 0 && nodes[n].tag != T_TEXT && node_attr(n, jcs(JA(0)), 0, 0)); }
JFN(el_toggleAttribute) {
    JUNUSED;
    int n = unwrap(self);
    if (n < 0) return js_bool(0);
    bool has = node_attr(n, jcs(JA(0)), 0, 0);
    bool want = argc > 1 ? js_truthy(JA(1)) : !has;
    set_attr(n, jcs(JA(0)), want ? "" : 0);
    return js_bool(want);
}
JFN(el_getAttributeNames) {
    JUNUSED;
    int n = unwrap(self);
    jsobj *a = js_newarr(J);
    struct aseg segs[64];
    int ns = n >= 0 && nodes[n].tag != T_TEXT ? attr_segs(n, segs, 64) : 0;
    for (int i = 0; i < ns; i++) js_arr_push(J, a, js_str(J, segs[i].name, segs[i].nl));
    return js_obj(a);
}
JFN(el_appendChild) { JUNUSED; int p = self_node(self), c = argnode(JA(0)); if (p >= 0 && c >= 0) dom_insert(p, c, -1); return JA(0); }
JFN(el_append) {
    JUNUSED;
    int p = self_node(self);
    for (int i = 0; i < argc && p >= 0; i++) {
        int c = argnode(args[i]);
        if (c < 0) { jsstr *s = js_tostr(J, args[i]); c = new_node(T_TEXT, -1); if (c >= 0) { char *b = aalloc(s->len + 1); if (b) { memcpy(b, s->s, (size_t)s->len + 1); nodes[c].text = b; nodes[c].tlen = s->len; } } }
        if (c >= 0) dom_insert(p, c, -1);
    }
    return js_undef();
}
JFN(el_prepend) {
    JUNUSED;
    int p = self_node(self);
    if (p < 0) return js_undef();
    int first = nodes[p].first;
    for (int i = 0; i < argc; i++) {
        int c = argnode(args[i]);
        if (c < 0) { jsstr *s = js_tostr(J, args[i]); c = new_node(T_TEXT, -1); if (c >= 0) { char *b = aalloc(s->len + 1); if (b) { memcpy(b, s->s, (size_t)s->len + 1); nodes[c].text = b; nodes[c].tlen = s->len; } } }
        if (c >= 0) dom_insert(p, c, first);
    }
    return js_undef();
}
JFN(el_insertBefore) { JUNUSED; int p = self_node(self), c = argnode(JA(0)), r = argnode(JA(1)); if (p >= 0 && c >= 0) dom_insert(p, c, r); return JA(0); }
JFN(el_removeChild) { JUNUSED; int c = argnode(JA(0)); if (c >= 0) dom_unlink(c); return JA(0); }
JFN(el_replaceChild) { JUNUSED; int p = self_node(self), nw = argnode(JA(0)), old = argnode(JA(1)); if (p >= 0 && nw >= 0 && old >= 0 && nodes[old].parent == p) { dom_insert(p, nw, old); dom_unlink(old); } return JA(1); }
JFN(el_remove) { JUNUSED; int n = unwrap(self); if (n >= 0) dom_unlink(n); return js_undef(); }
static void insert_rel(int n, jsval *args, int argc, int where) {   /* 0 before 1 after */
    int p = nodes[n].parent;
    if (p < 0) return;
    int ref = where ? nodes[n].next : n;
    for (int i = 0; i < argc; i++) {
        int c = argnode(args[i]);
        if (c < 0) { jsstr *s = js_tostr(J, args[i]); c = new_node(T_TEXT, -1); if (c >= 0) { char *b = aalloc(s->len + 1); if (b) { memcpy(b, s->s, (size_t)s->len + 1); nodes[c].text = b; nodes[c].tlen = s->len; } } }
        if (c >= 0 && c != n) dom_insert(p, c, ref);
    }
}
JFN(el_before) { JUNUSED; int n = unwrap(self); if (n >= 0) insert_rel(n, args, argc, 0); return js_undef(); }
JFN(el_after) { JUNUSED; int n = unwrap(self); if (n >= 0) insert_rel(n, args, argc, 1); return js_undef(); }
JFN(el_replaceWith) { JUNUSED; int n = unwrap(self); if (n >= 0) { insert_rel(n, args, argc, 1); dom_unlink(n); } return js_undef(); }
static int clone_node(int n, bool deep, int depth) {
    int c = new_node(nodes[n].tag, -1);
    if (c < 0) return -1;
    struct node *s = &nodes[n], *d = &nodes[c];
    d->attrs = s->attrs; d->alen = s->alen; d->text = s->text; d->tlen = s->tlen;
    d->checked = s->checked;
    if (d->tag != T_TEXT) set_classes(c);
    if (deep && depth < 100) for (int k = nodes[n].first; k >= 0; k = nodes[k].next) { int cc = clone_node(k, true, depth + 1); if (cc >= 0) dom_insert(c, cc, -1); }
    return c;
}
JFN(el_cloneNode) { JUNUSED; int n = unwrap(self); return n < 0 ? js_null() : wrap(clone_node(n, js_truthy(JA(0)), 0)); }
JFN(el_contains) { JUNUSED; int a = self_node(self), n = argnode(JA(0)); return js_bool(a >= 0 && n >= 0 && is_ancestor(a, n)); }
JFN(el_hasChildNodes) { JUNUSED; int n = self_node(self); return js_bool(n >= 0 && nodes[n].first >= 0); }
JFN(el_matches) { JUNUSED; int n = unwrap(self); return js_bool(n >= 0 && nodes[n].tag != T_TEXT && matches_sel(n, jcs(JA(0)))); }
JFN(el_closest) {
    JUNUSED;
    const char *s = jcs(JA(0));
    for (int n = unwrap(self); n >= 0; n = nodes[n].parent) if (nodes[n].tag != T_TEXT && matches_sel(n, s)) return wrap(n);
    return js_null();
}
JFN(el_querySelector) { JUNUSED; int r = self_node(self), out; if (r < 0) return js_null(); return query(r, jcs(JA(0)), &out, 1) ? wrap(out) : js_null(); }
JFN(el_querySelectorAll) { JUNUSED; int r = self_node(self); if (r < 0) return js_obj(js_newarr(J)); int k = query(r, jcs(JA(0)), qbuf, QMAX); return arr_of(qbuf, k); }
JFN(el_getElementsByTagName) {
    JUNUSED;
    int r = self_node(self);
    if (r < 0) return js_obj(js_newarr(J));
    const char *t = jcs(JA(0));
    int k = query(r, !strcmp(t, "*") ? "*" : t, qbuf, QMAX);
    return arr_of(qbuf, k);
}
JFN(el_getElementsByClassName) {
    JUNUSED;
    int r = self_node(self);
    if (r < 0) return js_obj(js_newarr(J));
    char sel[512];
    int o = 0;
    for (const char *p = jcs(JA(0)); *p && o < 500;) {
        while (*p && sp(*p)) p++;
        if (!*p) break;
        sel[o++] = '.';
        while (*p && !sp(*p) && o < 500) sel[o++] = *p++;
    }
    sel[o] = 0;
    if (!o) return js_obj(js_newarr(J));
    int k = query(r, sel, qbuf, QMAX);
    return arr_of(qbuf, k);
}
JFN(el_getBoundingClientRect) {
    JUNUSED;
    int n = unwrap(self), x = 0, y = 0, w = 0, h = 0;
    if (n >= 0) node_box(n, &x, &y, &w, &h);
    y -= scroll_y;
    jsobj *r = js_newobj(J);
    js_setp(J, r, "x", js_num(x)); js_setp(J, r, "y", js_num(y)); js_setp(J, r, "left", js_num(x)); js_setp(J, r, "top", js_num(y));
    js_setp(J, r, "width", js_num(w)); js_setp(J, r, "height", js_num(h)); js_setp(J, r, "right", js_num(x + w)); js_setp(J, r, "bottom", js_num(y + h));
    return js_obj(r);
}
JFN(el_insertAdjacentHTML) {
    JUNUSED;
    int n = unwrap(self);
    if (n < 0) return js_undef();
    const char *pos = jcs(JA(0));
    jsstr *h = js_tostr(J, JA(1));
    int tmp = new_node(T_div, -1);
    if (tmp < 0) return js_undef();
    set_inner_html(tmp, h->s, h->len);
    int p = nodes[n].parent, ref;
    if (ieqn(pos, "beforebegin", 11)) ref = n;
    else if (ieqn(pos, "afterend", 8)) ref = nodes[n].next;
    else if (ieqn(pos, "afterbegin", 10)) { p = n; ref = nodes[n].first; }
    else { p = n; ref = -1; }
    if (p < 0) return js_undef();
    while (nodes[tmp].first >= 0) dom_insert(p, nodes[tmp].first, ref);
    return js_undef();
}
JFN(el_insertAdjacentElement) {
    JUNUSED;
    int n = unwrap(self), c = argnode(JA(1));
    if (n < 0 || c < 0) return js_null();
    const char *pos = jcs(JA(0));
    if (ieqn(pos, "beforebegin", 11)) dom_insert(nodes[n].parent, c, n);
    else if (ieqn(pos, "afterend", 8)) dom_insert(nodes[n].parent, c, nodes[n].next);
    else if (ieqn(pos, "afterbegin", 10)) dom_insert(n, c, nodes[n].first);
    else dom_insert(n, c, -1);
    return JA(1);
}
JFN(el_noop) { JUNUSED; return js_undef(); }
JFN(el_self) { JUNUSED; return self; }

/* ---------------------------------------------------------------- document */
static int doc_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_; (void)o;
#define K(s) js_streq(key, s)
    if (K("body")) { *out = wrap(body_node); return 1; }
    if (K("documentElement")) { *out = wrap(html_node); return 1; }
    if (K("head")) { int h = -1; for (int c = nodes[html_node].first; c >= 0; c = nodes[c].next) if (nodes[c].tag == T_head) h = c; *out = wrap(h); return 1; }
    if (K("title")) { *out = JS(page_title); return 1; }
    if (K("readyState")) { *out = JS(doc_ready); return 1; }
    if (K("URL") || K("documentURI") || K("baseURI")) { *out = JS(K("baseURI") ? base_url : cur_url); return 1; }
    if (K("cookie")) { char c[4096]; http_cookie_get(cur_url, c, sizeof c); *out = JS(c); return 1; }
    if (K("domain")) { char h[256] = ""; const char *p = strstr(cur_url, "://"); if (p) { p += 3; int i = 0; while (p[i] && p[i] != '/' && p[i] != ':' && i < 255) { h[i] = p[i]; i++; } h[i] = 0; } *out = JS(h); return 1; }
    if (K("currentScript")) { *out = wrap(cur_script); return 1; }
    if (K("activeElement")) { *out = wrap(focus_ctl >= 0 && focus_ctl < nctls ? ctls[focus_ctl].node : body_node); return 1; }
    if (K("forms") || K("images") || K("links") || K("scripts")) {
        int k = query(html_node, K("forms") ? "form" : K("images") ? "img" : K("links") ? "a" : "script", qbuf, QMAX);
        *out = arr_of(qbuf, k);
        return 1;
    }
    if (K("nodeType")) { *out = js_num(9); return 1; }
    if (K("nodeName")) { *out = JS("#document"); return 1; }
    if (K("firstChild") || K("firstElementChild")) { *out = wrap(html_node); return 1; }
    if (K("children") || K("childNodes")) { int h = html_node; *out = arr_of(&h, 1); return 1; }
    if (K("parentNode") || K("parentElement")) { *out = js_null(); return 1; }
    if (K("ownerDocument")) { *out = js_null(); return 1; }
#undef K
    return 0;
}
static int doc_hset(js_t *J_, jsobj *o, jsstr *key, jsval v) {
    (void)J_; (void)o;
    if (js_streq(key, "title")) { snprintf(page_title, sizeof page_title, "%s", jcs(v)); return 1; }
    if (js_streq(key, "cookie")) { http_cookie_set(cur_url, jcs(v)); return 1; }
    return 0;
}
static const struct js_hostclass doc_class = { "Document", doc_hget, doc_hset };

JFN(doc_getElementById) {
    JUNUSED;
    jsstr *id = js_tostr(J, JA(0));
    uint32_t h = hashn(id->s, id->len);
    for (int n = 0; n < nnodes; n++) if (nodes[n].idh == h && nodes[n].tag != T_TEXT && connected(n)) return wrap(n);
    return js_null();
}
JFN(doc_getElementsByName) {
    JUNUSED;
    char sel[300];
    snprintf(sel, sizeof sel, "[name=\"%s\"]", jcs(JA(0)));
    int k = query(html_node, sel, qbuf, QMAX);
    return arr_of(qbuf, k);
}
JFN(doc_createElement) {
    JUNUSED;
    jsstr *t = js_tostr(J, JA(0));
    int tag = tag_lookup(t->s, t->len);
    int n = new_node(tag, -1);
    return wrap(n);
}
JFN(doc_createElementNS) { JUNUSED; jsstr *t = js_tostr(J, JA(1)); return wrap(new_node(tag_lookup(t->s, t->len), -1)); }
JFN(doc_createTextNode) {
    JUNUSED;
    jsstr *s = js_tostr(J, JA(0));
    int n = new_node(T_TEXT, -1);
    if (n < 0) return js_null();
    char *b = aalloc(s->len + 1);
    if (b) { memcpy(b, s->s, (size_t)s->len + 1); nodes[n].text = b; nodes[n].tlen = s->len; }
    return wrap(n);
}
JFN(doc_createComment) { JUNUSED; int n = new_node(T_TEXT, -1); if (n >= 0) { nodes[n].text = (char *)""; nodes[n].tlen = 0; } return wrap(n); }
JFN(doc_createDocumentFragment) { JUNUSED; int n = new_node(T_UNKNOWN, -1); if (n >= 0) nodes[n].checked = FRAG_MARK; return wrap(n); }
JFN(doc_write) {
    JUNUSED;
    for (int i = 0; i < argc; i++) {
        jsstr *s = js_tostr(J, args[i]);
        if (dw_len + s->len + 2 > dw_cap) {
            int nc = (dw_cap ? dw_cap * 2 : 4096);
            while (nc < dw_len + s->len + 2) nc *= 2;
            char *nb = realloc(dw_buf, (size_t)nc);
            if (!nb) return js_undef();
            dw_buf = nb;
            dw_cap = nc;
        }
        memcpy(dw_buf + dw_len, s->s, (size_t)s->len);
        dw_len += s->len;
    }
    if (data) dw_buf[dw_len++] = '\n';
    return js_undef();
}

/* ---------------------------------------------------------------- location */
static int loc_hget(js_t *J_, jsobj *o, jsstr *key, jsval *out) {
    (void)J_; (void)o;
    const char *u = cur_url;
    const char *sch = strstr(u, "://");
    const char *host = sch ? sch + 3 : u;
    const char *path = host;
    while (*path && *path != '/' && *path != '?' && *path != '#') path++;
    const char *q = strchr(path, '?'), *h = strchr(path, '#');
    if (q && h && q > h) q = 0;
    char b[MAX_URL];
#define K(s) js_streq(key, s)
    if (K("href")) { *out = JS(u); return 1; }
    if (K("protocol")) { snprintf(b, sizeof b, "%.*s", sch ? (int)(sch - u) + 1 : 0, u); *out = JS(b); return 1; }
    if (K("host")) { snprintf(b, sizeof b, "%.*s", (int)(path - host), host); *out = JS(b); return 1; }
    if (K("hostname")) { const char *c = host; while (c < path && *c != ':') c++; snprintf(b, sizeof b, "%.*s", (int)(c - host), host); *out = JS(b); return 1; }
    if (K("port")) { const char *c = host; while (c < path && *c != ':') c++; snprintf(b, sizeof b, "%.*s", c < path ? (int)(path - c - 1) : 0, c < path ? c + 1 : ""); *out = JS(b); return 1; }
    if (K("origin")) { snprintf(b, sizeof b, "%.*s", (int)(path - u), u); *out = JS(b); return 1; }
    if (K("pathname")) { const char *e = q ? q : h ? h : path + strlen(path); snprintf(b, sizeof b, "%.*s", e > path ? (int)(e - path) : 1, e > path ? path : "/"); *out = JS(b); return 1; }
    if (K("search")) { if (!q) { *out = JS(""); return 1; } const char *e = h ? h : q + strlen(q); snprintf(b, sizeof b, "%.*s", (int)(e - q), q); *out = JS(b); return 1; }
    if (K("hash")) { *out = JS(h && h[1] ? h : ""); return 1; }
#undef K
    return 0;
}
static int loc_hset(js_t *J_, jsobj *o, jsstr *key, jsval v) {
    (void)J_; (void)o;
    if (js_streq(key, "href")) { resolve_url(cur_url, jcs(v), pending_nav, sizeof pending_nav); return 1; }
    if (js_streq(key, "hash")) { const char *hv = jcs(v); char b[MAX_URL]; snprintf(b, sizeof b, "%s", cur_url); char *h = strchr(b, '#'); if (h) *h = 0; snprintf(cur_url + strlen(b), sizeof cur_url - strlen(b), "%s%s", *hv == '#' ? "" : "#", hv); set_url_field(); return 1; }
    if (js_streq(key, "search") || js_streq(key, "pathname")) { resolve_url(cur_url, jcs(v), pending_nav, sizeof pending_nav); return 1; }
    return 0;
}
static const struct js_hostclass loc_class = { "Location", loc_hget, loc_hset };
JFN(loc_assign) { JUNUSED; resolve_url(cur_url, jcs(JA(0)), pending_nav, sizeof pending_nav); return js_undef(); }
JFN(loc_reload) { JUNUSED; snprintf(pending_nav, sizeof pending_nav, "%s", cur_url); return js_undef(); }
JFN(loc_toString) { JUNUSED; return JS(cur_url); }

/* ---------------------------------------------------------------- zamanlayicilar */
struct jtimer { int id; jsval fn; uint64_t due; int interval; };
static struct jtimer jtimers[128];
static int njt, jt_seq;

static jsval compile_fn(const char *code, int len, const char *params) {
    struct dsb s = {0};
    dsb_put(&s, "(function(", 10);
    dsb_put(&s, params, (int)strlen(params));
    dsb_put(&s, "){", 2);
    dsb_put(&s, code, len);
    dsb_put(&s, "\n})", 3);
    jsval f = js_undef();
    char err[160];
    if (js_eval_value(J, s.b, s.n, &f, err, sizeof err)) { js_errors++; snprintf(js_last_err, sizeof js_last_err, "%s", err); f = js_undef(); }
    free(s.b);
    return f;
}

JFN(t_set) {
    JUNUSED;
    jsval fn = JA(0);
    if (fn.t == JS_STR) fn = compile_fn(fn.u.s->s, fn.u.s->len, "");
    if (!js_isfunc(fn) || njt >= 128) return js_num(0);
    double ms = js_tonum(J, JA(1));
    if (ms != ms || ms < 0) ms = 0;
    int interval = data != 0;
    if (interval && ms < 40) ms = 40;
    if (argc > 2) {                                  /* ek argumanlar: bind */
        jsval bind = js_getp(J, fn.u.o, "bind");
        jsval ba[8];
        int bn = 1;
        ba[0] = js_undef();
        for (int i = 2; i < argc && bn < 8; i++) ba[bn++] = args[i];
        js_call(J, bind, fn, ba, bn, &fn);
    }
    struct jtimer *t = &jtimers[njt++];
    t->id = ++jt_seq;
    t->fn = fn;
    t->due = uptime_ms() + (uint64_t)ms;
    t->interval = interval ? (int)ms : 0;
    return js_num(t->id);
}
JFN(t_clear) {
    JUNUSED;
    int id = (int)js_tonum(J, JA(0));
    for (int i = 0; i < njt; i++) if (jtimers[i].id == id) { jtimers[i] = jtimers[--njt]; break; }
    return js_undef();
}

/* ---------------------------------------------------------------- yardimci yerliler */
static bool js_click_any;
JFN(n_compile) { JUNUSED; jsstr *s = js_tostr(J, JA(0)); return compile_fn(s->s, s->len, "event"); }
JFN(n_clickAny) { JUNUSED; js_click_any = true; return js_undef(); }
JFN(n_isConnected) { JUNUSED; int n = unwrap(JA(0)); return js_bool(n >= 0 && connected(n)); }
JFN(n_now) { JUNUSED; return js_num((double)uptime_ms()); }
JFN(n_media) { JUNUSED; jsstr *q = js_tostr(J, JA(0)); return js_bool(media_ok(q->s, q->s + q->len)); }
JFN(n_pushurl) {
    JUNUSED;
    char u[MAX_URL];
    resolve_url(cur_url, jcs(JA(0)), u, sizeof u);
    snprintf(cur_url, sizeof cur_url, "%s", u);
    set_url_field();
    return js_undef();
}
JFN(n_nav) {
    JUNUSED;
    const char *u = jcs(JA(0));
    if (!strcmp(u, ":back") || !strcmp(u, ":fwd")) snprintf(pending_nav, sizeof pending_nav, "%s", u);
    else resolve_url(cur_url, u, pending_nav, sizeof pending_nav);
    return js_undef();
}
JFN(n_status) { JUNUSED; snprintf(status_msg, sizeof status_msg, "Sayfa: %.180s", jcs(JA(0))); return js_undef(); }
JFN(n_resolve) {
    JUNUSED;
    char u[MAX_URL];
    const char *in = jcs(JA(0));
    const char *base = JA(1).t == JS_NULL || JA(1).t == JS_UNDEF ? 0 : jcs(JA(1));
    if (!base && !strstr(in, ":")) return js_null();
    resolve_url(base ? base : base_url, in, u, sizeof u);
    return JS(u);
}
JFN(n_cstyle) {
    JUNUSED;
    int n = unwrap(JA(0));
    const char *p = jcs(JA(1));
    if (n < 0 || nodes[n].tag == T_TEXT) return JS("");
    const struct style *st = &nodes[n].st;
    char b[64] = "";
    if (!strcmp(p, "display")) {
        static const char *dn[] = { "none", "inline", "block", "list-item", "inline-block", "table", "table-row", "table-cell", "table-row-group", "flex", "contents" };
        snprintf(b, sizeof b, "%s", st->display <= D_CONTENTS ? dn[st->display] : "block");
    } else if (!strcmp(p, "visibility")) snprintf(b, sizeof b, "%s", st->hidden ? "hidden" : "visible");
    else if (!strcmp(p, "position")) snprintf(b, sizeof b, "%s", st->pos_abs ? "absolute" : "static");
    else if (!strcmp(p, "color")) snprintf(b, sizeof b, "rgb(%u, %u, %u)", st->color >> 16 & 255, st->color >> 8 & 255, st->color & 255);
    else if (!strcmp(p, "background-color")) snprintf(b, sizeof b, (st->bg >> 24) ? "rgb(%u, %u, %u)" : "rgba(0, 0, 0, 0)", st->bg >> 16 & 255, st->bg >> 8 & 255, st->bg & 255);
    else if (!strcmp(p, "font-size")) snprintf(b, sizeof b, "%dpx", st->fs);
    else if (!strcmp(p, "opacity")) snprintf(b, sizeof b, "1");
    else if (!strcmp(p, "width") || !strcmp(p, "height")) { int x, y, w, h; node_box(n, &x, &y, &w, &h); snprintf(b, sizeof b, "%dpx", p[0] == 'w' ? w : h); }
    else if (!strcmp(p, "float")) snprintf(b, sizeof b, "%s", st->floating == 1 ? "left" : st->floating == 2 ? "right" : "none");
    else if (!strcmp(p, "overflow")) snprintf(b, sizeof b, "visible");
    else if (!strcmp(p, "z-index")) snprintf(b, sizeof b, "auto");
    else style_get(n, p, b, sizeof b);
    return JS(b);
}

/* ag: (yontem, url, govde, tur) -> { status, body, type, url } ya da null */
JFN(n_http) {
    JUNUSED;
    char u[MAX_URL];
    resolve_url(base_url, jcs(JA(1)), u, sizeof u);
    if (!istarts(u, "http")) return js_null();
    const char *m = jcs(JA(0));
    struct http_resp r;
    int rc;
    snprintf(status_msg, sizeof status_msg, "Betik isteği: %.150s", u);
    if (!strcmp(m, "GET") || !strcmp(m, "HEAD")) rc = net_get(u, &r, 4L << 20);
    else {
        jsstr *b = JA(2).t == JS_NULL || JA(2).t == JS_UNDEF ? 0 : js_tostr(J, JA(2));
        rc = http_request(m, u, b ? b->s : "", b ? b->len : 0, JA(3).t == JS_STR ? JA(3).u.s->s : 0, &r, 4L << 20, 0, 0);
    }
    if (rc < 0) { http_free(&r); return js_null(); }
    jsobj *o = js_newobj(J);
    js_setp(J, o, "status", js_num(r.status));
    js_setp(J, o, "body", js_str(J, r.body ? r.body : "", (int)r.len));
    js_setp(J, o, "type", JS(r.type));
    js_setp(J, o, "url", JS(r.url));
    http_free(&r);
    return js_obj(o);
}

/* yerel depolama: koken basina, surec omru (oturum) */
struct lsent { char origin[96]; char *k, *v; bool session; };
static struct lsent lstore[512];
static int nls;
static void cur_origin(char *o, int max) {
    const char *s = strstr(cur_url, "://");
    const char *h = s ? s + 3 : cur_url;
    while (*h && *h != '/') h++;
    snprintf(o, (size_t)max, "%.*s", (int)(h - cur_url), cur_url);
}
JFN(n_ls) {
    JUNUSED;
    bool sess = js_tonum(J, JA(0)) != 0;
    int op = (int)js_tonum(J, JA(1));
    char org[96];
    cur_origin(org, sizeof org);
    const char *k = argc > 2 ? jcs(JA(2)) : "";
    int idx = 0;
    for (int i = 0; i < nls; i++) {
        struct lsent *e = &lstore[i];
        if (e->session != sess || strcmp(e->origin, org)) continue;
        if (op == 4) { if (idx++ == (int)js_tonum(J, JA(2))) return JS(e->k); continue; }
        if (op == 5) { idx++; continue; }
        if (op == 3) { free(e->k); free(e->v); lstore[i--] = lstore[--nls]; continue; }
        if (strcmp(e->k, k)) continue;
        if (op == 0) return JS(e->v);
        if (op == 1) { free(e->v); e->v = strdup(jcs(JA(3))); return js_undef(); }
        if (op == 2) { free(e->k); free(e->v); lstore[i] = lstore[--nls]; return js_undef(); }
    }
    if (op == 5) return js_num(idx);
    if (op == 1 && nls < 512) {
        struct lsent *e = &lstore[nls++];
        snprintf(e->origin, sizeof e->origin, "%s", org);
        e->k = strdup(k);
        e->v = strdup(jcs(JA(3)));
        e->session = sess;
    }
    return js_null();
}

/* ---------------------------------------------------------------- baslangic kodu */
static const char js_prelude[] =
"(function(G){\n"
"var EP=__ElementProto, D=document;\n"
"function evs(t){ if(!t.__ev) Object.defineProperty(t,'__ev',{value:{},enumerable:false,writable:true}); return t.__ev; }\n"
"function addEL(type,fn,opt){ if(!fn) return; var s=evs(this); var l=s[type]||(s[type]=[]); for(var i=0;i<l.length;i++) if(l[i].f===fn) return; l.push({f:fn,once:!!(opt&&opt.once)}); if(type==='click'||type==='mousedown'||type==='pointerdown') __clickAny(); }\n"
"function remEL(type,fn){ var s=this.__ev; if(!s||!s[type]) return; s[type]=s[type].filter(function(l){return l.f!==fn;}); }\n"
"class Event{ constructor(type,init){ init=init||{}; this.type=String(type); this.bubbles=!!init.bubbles; this.cancelable=!!init.cancelable; this.composed=!!init.composed; this.detail=init.detail===undefined?null:init.detail; this.defaultPrevented=false; this.target=null; this.currentTarget=null; this.timeStamp=__now(); this.isTrusted=false; this.eventPhase=0; this.__stop=false; } preventDefault(){ if(this.cancelable!==false) this.defaultPrevented=true; } stopPropagation(){ this.__stop=true; } stopImmediatePropagation(){ this.__stop=true; this.__imm=true; } composedPath(){ var p=[]; for(var n=this.target;n;n=n.parentNode) p.push(n); p.push(G); return p; } initEvent(t,b,c){ this.type=t; this.bubbles=!!b; this.cancelable=!!c; } }\n"
"class CustomEvent extends Event{ initCustomEvent(t,b,c,d){ this.initEvent(t,b,c); this.detail=d; } }\n"
"G.Event=Event; G.CustomEvent=CustomEvent;\n"
"['UIEvent','MouseEvent','KeyboardEvent','FocusEvent','InputEvent','PointerEvent','TouchEvent','WheelEvent','SubmitEvent','ProgressEvent','ErrorEvent','HashChangeEvent','PopStateEvent','StorageEvent','MessageEvent','AnimationEvent','TransitionEvent'].forEach(function(n){ G[n]=class extends Event{ constructor(t,i){ super(t,i); if(i) for(var k in i) if(!(k in this)) this[k]=i[k]; } }; });\n"
"function fire(t,ev){ ev.currentTarget=t; var s=t.__ev&&t.__ev[ev.type];\n"
"  if(s){ var l=s.slice(); for(var i=0;i<l.length;i++){ try{ var f=l[i].f; if(typeof f==='function') f.call(t,ev); else if(f&&typeof f.handleEvent==='function') f.handleEvent(ev); }catch(e){ console.error('olay: '+e); } if(l[i].once) remEL.call(t,ev.type,l[i].f); if(ev.__imm) return; } }\n"
"  var h=t['on'+ev.type];\n"
"  if(typeof h==='function'){ try{ if(h.call(t,ev)===false) ev.defaultPrevented=true; }catch(e){ console.error('olay: '+e); } }\n"
"  else if(t!==G&&t!==D&&t.nodeType===1){ var a=t.getAttribute('on'+ev.type); if(a){ try{ var f2=__compile(a); if(f2&&f2.call(t,ev)===false) ev.defaultPrevented=true; }catch(e){ console.error('olay: '+e); } } } }\n"
"function dispatch(ev){ if(!ev||!ev.type) return true; ev.target=this; var path=[]; if(this!==G){ for(var n=this;n;n=n.parentNode) path.push(n); if(path[path.length-1]===D) path.push(G); }\n"
"  else path.push(G);\n"
"  for(var i=0;i<path.length;i++){ ev.eventPhase=i?3:2; fire(path[i],ev); if(ev.__stop||!ev.bubbles) break; }\n"
"  ev.currentTarget=null; return !ev.defaultPrevented; }\n"
"function ET(){} ET.prototype.addEventListener=addEL; ET.prototype.removeEventListener=remEL; ET.prototype.dispatchEvent=dispatch; G.EventTarget=ET;\n"
"[EP,D,G].forEach(function(o){ o.addEventListener=addEL; o.removeEventListener=remEL; o.dispatchEvent=dispatch; });\n"
"G.__dispatch=function(t,type,x){ var b=!(type==='load'||type==='focus'||type==='blur'||type==='scroll'&&t===G); var ev=new Event(type,{bubbles:b,cancelable:true}); ev.isTrusted=true; if(x) for(var k in x) ev[k]=x[k]; return t.dispatchEvent(ev); };\n"
"EP.click=function(){ this.dispatchEvent(new G.MouseEvent('click',{bubbles:true,cancelable:true})); };\n"
"EP.focus=EP.blur=EP.scrollIntoView=EP.scrollTo=EP.scrollBy=EP.select=EP.setPointerCapture=EP.releasePointerCapture=function(){};\n"
"EP.attachShadow=function(){ return this; }; EP.getRootNode=function(){ return D; }; EP.isEqualNode=function(o){ return o===this; }; EP.isSameNode=EP.isEqualNode;\n"
"EP.animate=function(){ var a={finished:Promise.resolve(),cancel:function(){},play:function(){},pause:function(){},reverse:function(){},finish:function(){},onfinish:null,currentTime:0}; setTimeout(function(){ if(typeof a.onfinish==='function') a.onfinish(); },0); return a; };\n"
"EP.getClientRects=function(){ return [this.getBoundingClientRect()]; };\n"
"EP.reset=function(){}; EP.submit=function(){ __nav(this.action||location.href); }; EP.checkValidity=EP.reportValidity=function(){ return true; }; EP.setCustomValidity=function(){};\n"
"EP.requestSubmit=function(){ if(this.dispatchEvent(new Event('submit',{bubbles:true,cancelable:true}))) this.submit(); };\n"
"EP.normalize=function(){};\n"
"function Node(){} Node.ELEMENT_NODE=1; Node.TEXT_NODE=3; Node.COMMENT_NODE=8; Node.DOCUMENT_NODE=9; Node.DOCUMENT_FRAGMENT_NODE=11; Node.prototype=EP;\n"
"G.Node=Node; ['Element','HTMLElement','SVGElement','Text','Comment','CharacterData','DocumentFragment','HTMLDivElement','HTMLSpanElement','HTMLAnchorElement','HTMLImageElement','HTMLInputElement','HTMLButtonElement','HTMLFormElement','HTMLSelectElement','HTMLTextAreaElement','HTMLScriptElement','HTMLIFrameElement','HTMLVideoElement','HTMLMediaElement','HTMLCanvasElement','HTMLTemplateElement','HTMLLinkElement','HTMLStyleElement','HTMLBodyElement','HTMLHeadElement','HTMLHtmlElement','HTMLUnknownElement','HTMLLIElement','HTMLUListElement','HTMLParagraphElement','HTMLTableElement','HTMLLabelElement','HTMLOptionElement','HTMLMetaElement','HTMLPictureElement','HTMLSourceElement','HTMLDetailsElement','HTMLDialogElement'].forEach(function(n){ var f=function(){}; f.prototype=EP; G[n]=f; });\n"
"G.Document=function(){}; G.Document.prototype=D; G.HTMLDocument=G.Document; G.Window=function(){}; G.Window.prototype=G;\n"
"G.customElements={ define:function(){}, get:function(){ return undefined; }, whenDefined:function(){ return Promise.resolve(); }, upgrade:function(){} };\n"
"D.createEvent=function(t){ return new CustomEvent(''); };\n"
"D.fonts={ ready:Promise.resolve(), status:'loaded', load:function(){ return Promise.resolve([]); }, add:function(){}, check:function(){ return true; }, addEventListener:function(){}, forEach:function(){} };\n"
"D.hasFocus=function(){ return true; }; D.execCommand=function(){ return false; }; D.open=D.close=function(){}; D.elementFromPoint=function(){ return D.body; };\n"
"D.createRange=function(){ return { setStart:function(){}, setEnd:function(){}, selectNode:function(){}, selectNodeContents:function(){}, collapse:function(){}, createContextualFragment:function(h){ var d=D.createElement('div'); d.innerHTML=h; var f=D.createDocumentFragment(); while(d.firstChild) f.appendChild(d.firstChild); return f; }, getBoundingClientRect:function(){ return {top:0,left:0,width:0,height:0,right:0,bottom:0}; } }; };\n"
"D.createTreeWalker=function(root){ var list=[],cur=-1; (function w(n){ for(var c=n.firstChild;c;c=c.nextSibling){ list.push(c); w(c); } })(root); return { currentNode:root, nextNode:function(){ cur++; this.currentNode=list[cur]||null; return this.currentNode; } }; };\n"
"D.implementation={ createHTMLDocument:function(){ return D; }, hasFeature:function(){ return true; } };\n"
"D.visibilityState='visible'; D.hidden=false; D.characterSet='UTF-8'; D.charset='UTF-8'; D.compatMode='CSS1Compat'; D.referrer=''; D.defaultView=G; D.styleSheets=[]; D.location=G.location;\n"
"G.requestAnimationFrame=function(f){ return setTimeout(function(){ f(__now()); },16); }; G.cancelAnimationFrame=function(i){ clearTimeout(i); };\n"
"G.requestIdleCallback=function(f){ return setTimeout(function(){ f({didTimeout:false,timeRemaining:function(){ return 10; }}); },1); }; G.cancelIdleCallback=function(i){ clearTimeout(i); };\n"
"G.performance={ now:function(){ return __now(); }, timeOrigin:Date.now(), timing:{navigationStart:Date.now()}, mark:function(){}, measure:function(){}, clearMarks:function(){}, getEntriesByType:function(){ return []; }, getEntriesByName:function(){ return []; }, getEntries:function(){ return []; } };\n"
"G.IntersectionObserver=class{ constructor(cb,o){ this.cb=cb; this.root=null; this.rootMargin='0px'; this.thresholds=[0]; } observe(t){ var s=this; setTimeout(function(){ var r=t.getBoundingClientRect(); try{ s.cb([{target:t,isIntersecting:true,intersectionRatio:1,boundingClientRect:r,intersectionRect:r,rootBounds:null,time:__now()}],s); }catch(e){ console.error('IO: '+e); } },0); } unobserve(){} disconnect(){} takeRecords(){ return []; } };\n"
"G.MutationObserver=G.WebKitMutationObserver=class{ constructor(cb){} observe(){} disconnect(){} takeRecords(){ return []; } };\n"
"G.ResizeObserver=class{ constructor(cb){ this.cb=cb; } observe(t){ var s=this; setTimeout(function(){ var r=t.getBoundingClientRect(); try{ s.cb([{target:t,contentRect:r,borderBoxSize:[{inlineSize:r.width,blockSize:r.height}],contentBoxSize:[{inlineSize:r.width,blockSize:r.height}]}],s); }catch(e){} },0); } unobserve(){} disconnect(){} };\n"
"G.PerformanceObserver=class{ constructor(){} observe(){} disconnect(){} }; G.PerformanceObserver.supportedEntryTypes=[];\n"
"G.matchMedia=function(q){ return { matches:__media(String(q)), media:String(q), onchange:null, addListener:function(){}, removeListener:function(){}, addEventListener:function(){}, removeEventListener:function(){}, dispatchEvent:function(){ return true; } }; };\n"
"G.history={ length:1, state:null, scrollRestoration:'auto', pushState:function(s,t,u){ this.state=s; if(u!=null) __pushurl(String(u)); }, replaceState:function(s,t,u){ this.state=s; if(u!=null) __pushurl(String(u)); }, back:function(){ __nav(':back'); }, forward:function(){ __nav(':fwd'); }, go:function(d){ if(d<0) this.back(); else if(d>0) this.forward(); else location.reload(); } };\n"
"G.navigator={ userAgent:__ua, appVersion:'5.0', appName:'Netscape', product:'Gecko', language:'tr-TR', languages:['tr-TR','tr','en'], platform:'LumanovOS', vendor:'', cookieEnabled:true, onLine:true, hardwareConcurrency:2, maxTouchPoints:0, doNotTrack:null, webdriver:false, pdfViewerEnabled:false, sendBeacon:function(){ return true; }, javaEnabled:function(){ return false; }, clipboard:{ writeText:function(){ return Promise.resolve(); }, readText:function(){ return Promise.resolve(''); } }, permissions:{ query:function(){ return Promise.resolve({state:'denied',addEventListener:function(){}}); } } };\n"
"G.screen={ width:G.innerWidth, height:G.innerHeight, availWidth:G.innerWidth, availHeight:G.innerHeight, colorDepth:24, pixelDepth:24, orientation:{ type:'landscape-primary', angle:0, addEventListener:function(){} } };\n"
"G.visualViewport={ width:G.innerWidth, height:G.innerHeight, scale:1, offsetTop:0, offsetLeft:0, addEventListener:function(){} };\n"
"function mkS(k){ var s={ getItem:function(x){ return __ls(k,0,String(x)); }, setItem:function(x,v){ __ls(k,1,String(x),String(v)); }, removeItem:function(x){ __ls(k,2,String(x)); }, clear:function(){ __ls(k,3); }, key:function(i){ return __ls(k,4,i); } }; Object.defineProperty(s,'length',{get:function(){ return __ls(k,5); }}); return s; }\n"
"G.localStorage=mkS(0); G.sessionStorage=mkS(1);\n"
"function Headers(h){ this.__h={}; if(h){ if(h instanceof Headers) h=h.__h; if(Array.isArray(h)) h.forEach(function(p){ this.__h[String(p[0]).toLowerCase()]=String(p[1]); },this); else for(var k in h) this.__h[k.toLowerCase()]=String(h[k]); } }\n"
"Headers.prototype.get=function(k){ var v=this.__h[String(k).toLowerCase()]; return v===undefined?null:v; }; Headers.prototype.has=function(k){ return String(k).toLowerCase() in this.__h; };\n"
"Headers.prototype.set=Headers.prototype.append=function(k,v){ this.__h[String(k).toLowerCase()]=String(v); }; Headers.prototype.delete=function(k){ delete this.__h[String(k).toLowerCase()]; };\n"
"Headers.prototype.forEach=function(f,t){ for(var k in this.__h) f.call(t,this.__h[k],k,this); }; Headers.prototype.entries=function(){ var r=[]; for(var k in this.__h) r.push([k,this.__h[k]]); return r; };\n"
"G.Headers=Headers;\n"
"function Response(b,i){ i=i||{}; this.status=i.status===undefined?200:i.status; this.ok=this.status>=200&&this.status<300; this.statusText=i.statusText||''; this.headers=new Headers(i.headers); this.url=i.url||''; this.__b=b==null?'':String(b); this.bodyUsed=false; this.redirected=false; this.type='basic'; }\n"
"Response.prototype.text=function(){ this.bodyUsed=true; return Promise.resolve(this.__b); };\n"
"Response.prototype.json=function(){ var b=this.__b; this.bodyUsed=true; return new Promise(function(r){ r(JSON.parse(b)); }); };\n"
"Response.prototype.clone=function(){ return new Response(this.__b,{status:this.status,headers:this.headers,url:this.url}); };\n"
"Response.prototype.blob=Response.prototype.arrayBuffer=Response.prototype.formData=function(){ return Promise.reject(new TypeError('desteklenmiyor')); };\n"
"Response.json=function(d,i){ return new Response(JSON.stringify(d),i); }; G.Response=Response;\n"
"function Request(u,i){ i=i||{}; this.url=String(u&&u.url||u); this.method=(i.method||'GET').toUpperCase(); this.headers=new Headers(i.headers); this.body=i.body; } G.Request=Request;\n"
"G.AbortController=class{ constructor(){ this.signal={aborted:false,addEventListener:function(){},removeEventListener:function(){},throwIfAborted:function(){}}; } abort(){ this.signal.aborted=true; } }; G.AbortSignal={ timeout:function(){ return {aborted:false,addEventListener:function(){}}; } };\n"
"G.fetch=function(input,init){ init=init||{}; var url=typeof input==='string'?input:(input&&input.url)||String(input); var m=String(init.method||(input&&input.method)||'GET').toUpperCase(); var body=init.body==null?null:(typeof init.body==='string'?init.body:(init.body instanceof URLSearchParams?init.body.toString():JSON.stringify(init.body))); var ct=null; var hh=init.headers?new Headers(init.headers):null; if(hh) ct=hh.get('content-type'); if(!ct&&init.body instanceof URLSearchParams) ct='application/x-www-form-urlencoded';\n"
"  return new Promise(function(res,rej){ setTimeout(function(){ var r=__http(m,url,body,ct); if(!r){ rej(new TypeError('Failed to fetch')); return; } res(new Response(r.body,{status:r.status,headers:{'content-type':r.type},url:r.url})); },0); }); };\n"
"class XMLHttpRequest{ constructor(){ this.readyState=0; this.status=0; this.statusText=''; this.responseText=''; this.response=''; this.responseType=''; this.responseURL=''; this.__h={}; this.timeout=0; this.withCredentials=false; this.upload={addEventListener:function(){}}; this.__type=''; }\n"
"  open(m,u,a){ this.__m=String(m).toUpperCase(); this.__u=String(u); this.readyState=1; }\n"
"  setRequestHeader(k,v){ this.__h[String(k).toLowerCase()]=String(v); } getResponseHeader(k){ return String(k).toLowerCase()==='content-type'?this.__type:null; } getAllResponseHeaders(){ return 'content-type: '+this.__type+'\\r\\n'; }\n"
"  overrideMimeType(){} abort(){}\n"
"  send(b){ var x=this; setTimeout(function(){ var r=__http(x.__m,x.__u,b==null?null:String(b),x.__h['content-type']||null); if(!r){ x.readyState=4; x.status=0; x.__fire('readystatechange'); x.__fire('error'); x.__fire('loadend'); return; }\n"
"    x.status=r.status; x.statusText=r.status==200?'OK':''; x.responseURL=r.url; x.__type=r.type; x.responseText=r.body; x.response=r.body; if(x.responseType==='json'){ try{ x.response=JSON.parse(r.body); }catch(e){ x.response=null; } } x.readyState=4; x.__fire('readystatechange'); x.__fire('load'); x.__fire('loadend'); },0); }\n"
"  __fire(t){ var ev={type:t,target:this,currentTarget:this,loaded:this.responseText.length,total:this.responseText.length,lengthComputable:true}; if(typeof this['on'+t]==='function'){ try{ this['on'+t](ev); }catch(e){ console.error('xhr: '+e); } } var s=this.__ev&&this.__ev[t]; if(s) s.slice().forEach(function(l){ try{ l.f.call(this,ev); }catch(e){ console.error('xhr: '+e); } },this); }\n"
"  addEventListener(t,f){ addEL.call(this,t,f); } removeEventListener(t,f){ remEL.call(this,t,f); } }\n"
"XMLHttpRequest.UNSENT=0; XMLHttpRequest.OPENED=1; XMLHttpRequest.DONE=4; G.XMLHttpRequest=XMLHttpRequest;\n"
"function USP(q){ this.__p=[]; if(q&&typeof q==='object'){ if(Array.isArray(q)) q.forEach(function(p){ this.__p.push([String(p[0]),String(p[1])]); },this); else for(var k in q) this.__p.push([k,String(q[k])]); return; } q=String(q==null?'':q); if(q[0]==='?') q=q.slice(1); if(!q) return; q.split('&').forEach(function(s){ if(!s) return; var e=s.indexOf('='), k=e<0?s:s.slice(0,e), v=e<0?'':s.slice(e+1); try{ this.__p.push([decodeURIComponent(k.replace(/\\+/g,' ')),decodeURIComponent(v.replace(/\\+/g,' '))]); }catch(x){ this.__p.push([k,v]); } },this); }\n"
"USP.prototype.get=function(k){ for(var i=0;i<this.__p.length;i++) if(this.__p[i][0]===k) return this.__p[i][1]; return null; };\n"
"USP.prototype.getAll=function(k){ return this.__p.filter(function(p){ return p[0]===k; }).map(function(p){ return p[1]; }); };\n"
"USP.prototype.has=function(k){ return this.get(k)!==null; }; USP.prototype.append=function(k,v){ this.__p.push([String(k),String(v)]); };\n"
"USP.prototype.set=function(k,v){ this.delete(k); this.append(k,v); }; USP.prototype.delete=function(k){ this.__p=this.__p.filter(function(p){ return p[0]!==k; }); };\n"
"USP.prototype.toString=function(){ return this.__p.map(function(p){ return encodeURIComponent(p[0])+'='+encodeURIComponent(p[1]); }).join('&'); };\n"
"USP.prototype.forEach=function(f,t){ this.__p.forEach(function(p){ f.call(t,p[1],p[0],this); },this); }; USP.prototype.entries=function(){ return this.__p.slice(); }; USP.prototype.keys=function(){ return this.__p.map(function(p){ return p[0]; }); }; USP.prototype.values=function(){ return this.__p.map(function(p){ return p[1]; }); };\n"
"USP.prototype['@@iterator']=USP.prototype.entries; Object.defineProperty(USP.prototype,'size',{get:function(){ return this.__p.length; }}); G.URLSearchParams=USP;\n"
"function URL(u,b){ var h=__resolve(String(u),b===undefined||b===null?null:String(b)); if(h===null) throw new TypeError('Invalid URL: '+u); this.__set(h); }\n"
"URL.prototype.__set=function(h){ var m=/^([a-z][a-z0-9+.-]*:)(?:\\/\\/([^\\/?#]*))?([^?#]*)(\\?[^#]*)?(#.*)?$/i.exec(h)||[]; this.protocol=m[1]||''; this.host=m[2]||''; var c=this.host.lastIndexOf(':'); this.hostname=c>=0?this.host.slice(0,c):this.host; this.port=c>=0?this.host.slice(c+1):''; this.pathname=m[3]||'/'; this.hash=m[5]&&m[5].length>1?m[5]:''; this.origin=this.protocol+'//'+this.host; this.username=''; this.password=''; this.searchParams=new USP(m[4]||''); };\n"
"Object.defineProperty(URL.prototype,'search',{get:function(){ var s=this.searchParams.toString(); return s?'?'+s:''; },set:function(v){ this.searchParams=new USP(String(v)); }});\n"
"Object.defineProperty(URL.prototype,'href',{get:function(){ return this.protocol+(this.host||this.protocol==='http:'||this.protocol==='https:'?'//'+this.host:'')+this.pathname+this.search+this.hash; },set:function(v){ this.__set(__resolve(String(v),null)); }});\n"
"URL.prototype.toString=URL.prototype.toJSON=function(){ return this.href; }; URL.createObjectURL=function(){ return 'blob:lumanov'; }; URL.revokeObjectURL=function(){}; URL.canParse=function(u,b){ try{ new URL(u,b); return true; }catch(e){ return false; } }; G.URL=URL; G.webkitURL=URL;\n"
"var B64='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';\n"
"G.btoa=function(s){ s=String(s); var o=''; for(var i=0;i<s.length;i+=3){ var a=s.charCodeAt(i),b=s.charCodeAt(i+1),c=s.charCodeAt(i+2); var n=(a<<16)|((b||0)<<8)|(c||0); o+=B64[n>>18&63]+B64[n>>12&63]+(i+1<s.length?B64[n>>6&63]:'=')+(i+2<s.length?B64[n&63]:'='); } return o; };\n"
"G.atob=function(s){ s=String(s).replace(/[^A-Za-z0-9+\\/]/g,''); var o='',bits=0,acc=0; for(var i=0;i<s.length;i++){ acc=((acc<<6)|B64.indexOf(s[i]))&0xffffff; bits+=6; if(bits>=8){ bits-=8; o+=String.fromCharCode((acc>>bits)&255); } } return o; };\n"
"G.alert=function(m){ __status(String(m)); }; G.confirm=function(m){ __status(String(m)); return true; }; G.prompt=function(){ return null; };\n"
"G.getComputedStyle=function(el){ var o={ getPropertyValue:function(p){ return __cstyle(el,String(p)); } }; ['display','visibility','position','color','backgroundColor','fontSize','width','height','opacity','overflow','float','zIndex'].forEach(function(p){ o[p]=__cstyle(el,p.replace(/[A-Z]/g,function(c){ return '-'+c.toLowerCase(); })); }); return o; };\n"
"G.scrollTo=G.scroll=G.scrollBy=G.focus=G.blur=G.print=G.stop=G.moveTo=G.resizeTo=function(){}; G.open=function(u){ if(u) __nav(String(u)); return null; }; G.close=function(){};\n"
"G.postMessage=function(){}; G.getSelection=function(){ return { rangeCount:0, removeAllRanges:function(){}, addRange:function(){}, toString:function(){ return ''; } }; };\n"
"G.CSS={ supports:function(){ return false; }, escape:function(s){ return String(s).replace(/[^a-zA-Z0-9_\\u00a0-\\uffff-]/g,function(c){ return '\\\\'+c; }); } };\n"
"G.Image=function(w,h){ var i=D.createElement('img'); if(w) i.setAttribute('width',w); if(h) i.setAttribute('height',h); return i; };\n"
"G.Audio=function(){ return { play:function(){ return Promise.resolve(); }, pause:function(){}, addEventListener:function(){} }; };\n"
"G.BroadcastChannel=class{ postMessage(){} close(){} addEventListener(){} }; G.Worker=undefined; G.MessageChannel=class{ constructor(){ var a={onmessage:null,postMessage:function(d){ var t=b; setTimeout(function(){ if(t.onmessage) t.onmessage({data:d}); },0); },start:function(){},close:function(){},addEventListener:function(ty,f){ this.onmessage=f; }}; var b={onmessage:null,postMessage:function(d){ setTimeout(function(){ if(a.onmessage) a.onmessage({data:d}); },0); },start:function(){},close:function(){},addEventListener:function(ty,f){ this.onmessage=f; }}; this.port1=b; this.port2=a; } };\n"
"G.TextEncoder=class{ encode(s){ s=String(s); var r=[]; for(var i=0;i<s.length;i++) r.push(s.charCodeAt(i)&255); return r; } }; G.TextDecoder=class{ decode(a){ return a?String.fromCharCode.apply(null,Array.from(a)):''; } };\n"
"G.crypto={ getRandomValues:function(a){ for(var i=0;i<a.length;i++) a[i]=Math.floor(Math.random()*256); return a; }, randomUUID:function(){ return 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g,function(c){ var r=Math.random()*16|0; return (c==='x'?r:(r&3|8)).toString(16); }); } };\n"
"['Uint8Array','Int8Array','Uint16Array','Int16Array','Uint32Array','Int32Array','Float32Array','Float64Array','Uint8ClampedArray'].forEach(function(n){ G[n]=function(x){ var a=[]; if(typeof x==='number'){ for(var i=0;i<x;i++) a.push(0); } else if(x&&x.length!==undefined){ for(var j=0;j<x.length;j++) a.push(x[j]); } return a; }; G[n].from=Array.from; G[n].of=Array.of; G[n].BYTES_PER_ELEMENT=1; });\n"
"G.ArrayBuffer=function(n){ this.byteLength=n||0; }; G.DataView=function(){};\n"
"G.Intl={ DateTimeFormat:function(){ return { format:function(d){ return new Date(d===undefined?Date.now():d).toLocaleDateString(); }, formatToParts:function(){ return []; }, resolvedOptions:function(){ return {timeZone:'Europe/Istanbul',locale:'tr-TR'}; } }; }, NumberFormat:function(){ return { format:function(n){ return Number(n).toLocaleString(); }, formatToParts:function(){ return []; } }; }, Collator:function(){ return { compare:function(a,b){ return a<b?-1:a>b?1:0; } }; }, PluralRules:function(){ return { select:function(n){ return n===1?'one':'other'; } }; }, RelativeTimeFormat:function(){ return { format:function(n,u){ return n+' '+u; } }; }, Segmenter:undefined, getCanonicalLocales:function(l){ return [].concat(l||[]); } };\n"
"G.onerror=null; G.onload=null; G.name=''; G.status=''; G.closed=false; G.isSecureContext=location.protocol==='https:'; G.origin=location.origin;\n"
"})(this);\n";

/* ---------------------------------------------------------------- sayfa yasam dongusu */
static void js_page_free(void) {
    if (J) { js_free(J); J = 0; }
    njt = 0;
    dw_len = 0;
    js_click_any = false;
    doc_ready = "loading";
}

static bool youtube_page;
static void js_page_init(void) {
    js_page_free();
    if (youtube_page) { youtube_page = false; return; }
    pending_nav[0] = 0;
    js_errors = js_ran = 0;
    js_last_err[0] = 0;
#ifdef TB_DEBUG
    { extern char *getenv(const char *); if (getenv("NOJS")) return; }
#endif
    if (!js_enabled) return;
    if (!wraps) wraps = malloc(sizeof(jsobj *) * MAX_NODES);
    if (!qbuf) qbuf = malloc(sizeof(int) * QMAX);
    if (!wraps || !qbuf) return;
    memset(wraps, 0, sizeof(jsobj *) * MAX_NODES);
    J = js_new(JS_ARENA);
    if (!J) return;
    js_set_log_hook(js_log);
    jsobj *G = js_global(J);
    js_setp(J, G, "window", js_obj(G));
    js_setp(J, G, "self", js_obj(G));
    js_setp(J, G, "top", js_obj(G));
    js_setp(J, G, "parent", js_obj(G));
    js_setp(J, G, "frames", js_obj(G));
    js_setp(J, G, "innerWidth", js_num(view_w > 0 ? view_w : 1180));
    js_setp(J, G, "innerHeight", js_num(win ? win->h - TOP_TOTAL - STATUS_H : 600));
    js_setp(J, G, "outerWidth", js_num(win ? win->w : 1180));
    js_setp(J, G, "outerHeight", js_num(win ? win->h : 700));
    js_setp(J, G, "devicePixelRatio", js_num(1));
    js_setp(J, G, "scrollX", js_num(0)); js_setp(J, G, "scrollY", js_num(0));
    js_setp(J, G, "pageXOffset", js_num(0)); js_setp(J, G, "pageYOffset", js_num(0));
    js_setp(J, G, "__ua", JS("Mozilla/5.0 (LumanovOS " LUM_VERSION "; x86_64) LumanovBrowser/" LUM_VERSION));

    el_proto = js_newobj(J);
    static const struct { const char *n; js_native f; int a; } em[] = {
        {"getAttribute", el_getAttribute, 1}, {"setAttribute", el_setAttribute, 2}, {"removeAttribute", el_removeAttribute, 1},
        {"hasAttribute", el_hasAttribute, 1}, {"toggleAttribute", el_toggleAttribute, 1}, {"getAttributeNames", el_getAttributeNames, 0},
        {"setAttributeNS", el_setAttribute, 3}, {"getAttributeNS", el_getAttribute, 2}, {"removeAttributeNS", el_removeAttribute, 2},
        {"appendChild", el_appendChild, 1}, {"append", el_append, 1}, {"prepend", el_prepend, 1}, {"insertBefore", el_insertBefore, 2},
        {"removeChild", el_removeChild, 1}, {"replaceChild", el_replaceChild, 2}, {"remove", el_remove, 0}, {"before", el_before, 1},
        {"after", el_after, 1}, {"replaceWith", el_replaceWith, 1}, {"cloneNode", el_cloneNode, 1}, {"contains", el_contains, 1},
        {"hasChildNodes", el_hasChildNodes, 0}, {"matches", el_matches, 1}, {"webkitMatchesSelector", el_matches, 1},
        {"msMatchesSelector", el_matches, 1}, {"closest", el_closest, 1},
        {"querySelector", el_querySelector, 1}, {"querySelectorAll", el_querySelectorAll, 1},
        {"getElementsByTagName", el_getElementsByTagName, 1}, {"getElementsByClassName", el_getElementsByClassName, 1},
        {"getBoundingClientRect", el_getBoundingClientRect, 0}, {"insertAdjacentHTML", el_insertAdjacentHTML, 2},
        {"insertAdjacentElement", el_insertAdjacentElement, 2}, {"replaceChildren", el_noop, 0}, {0, 0, 0}
    };
    for (int i = 0; em[i].n; i++) js_defn(J, el_proto, em[i].n, em[i].f, em[i].a);
    style_proto = js_newobj(J);
    js_defn(J, style_proto, "setProperty", st_setProperty, 2);
    js_defn(J, style_proto, "removeProperty", st_removeProperty, 1);
    js_defn(J, style_proto, "getPropertyValue", st_getPropertyValue, 1);
    cl_proto = js_newobj(J);
    js_defn(J, cl_proto, "add", cl_add, 1); js_defn(J, cl_proto, "remove", cl_remove, 1); js_defn(J, cl_proto, "contains", cl_contains, 1);
    js_defn(J, cl_proto, "toggle", cl_toggle, 1); js_defn(J, cl_proto, "replace", cl_replace, 2); js_defn(J, cl_proto, "item", cl_item, 1);

    doc_o = js_newhost(J, &doc_class, 0, 0);
    static const struct { const char *n; js_native f; int a; } dm[] = {
        {"getElementById", doc_getElementById, 1}, {"getElementsByName", doc_getElementsByName, 1},
        {"createElement", doc_createElement, 1}, {"createElementNS", doc_createElementNS, 2}, {"createTextNode", doc_createTextNode, 1},
        {"createComment", doc_createComment, 1}, {"createDocumentFragment", doc_createDocumentFragment, 0},
        {"querySelector", el_querySelector, 1}, {"querySelectorAll", el_querySelectorAll, 1},
        {"getElementsByTagName", el_getElementsByTagName, 1}, {"getElementsByClassName", el_getElementsByClassName, 1},
        {"contains", el_contains, 1}, {"appendChild", el_appendChild, 1}, {0, 0, 0}
    };
    for (int i = 0; dm[i].n; i++) js_defn(J, doc_o, dm[i].n, dm[i].f, dm[i].a);
    js_setp(J, doc_o, "write", js_obj(js_newfunc(J, doc_write, 0, "write", 1)));
    js_setp(J, doc_o, "writeln", js_obj(js_newfunc(J, doc_write, (void *)1, "writeln", 1)));
    js_setp(J, G, "document", js_obj(doc_o));

    jsobj *loc = js_newhost(J, &loc_class, 0, 0);
    js_defn(J, loc, "assign", loc_assign, 1); js_defn(J, loc, "replace", loc_assign, 1);
    js_defn(J, loc, "reload", loc_reload, 0); js_defn(J, loc, "toString", loc_toString, 0);
    js_setp(J, G, "location", js_obj(loc));

    js_setp(J, G, "__ElementProto", js_obj(el_proto));
    js_defn(J, G, "setTimeout", t_set, 2);
    js_setp(J, G, "setInterval", js_obj(js_newfunc(J, t_set, (void *)1, "setInterval", 2)));
    js_defn(J, G, "clearTimeout", t_clear, 1);
    js_defn(J, G, "clearInterval", t_clear, 1);
    js_defn(J, G, "__compile", n_compile, 1); js_defn(J, G, "__clickAny", n_clickAny, 0);
    js_defn(J, G, "__isConnected", n_isConnected, 1); js_defn(J, G, "__now", n_now, 0);
    js_defn(J, G, "__media", n_media, 1); js_defn(J, G, "__pushurl", n_pushurl, 1);
    js_defn(J, G, "__nav", n_nav, 1); js_defn(J, G, "__status", n_status, 1);
    js_defn(J, G, "__resolve", n_resolve, 2); js_defn(J, G, "__cstyle", n_cstyle, 2);
    js_defn(J, G, "__http", n_http, 4); js_defn(J, G, "__ls", n_ls, 4);
    char err[200];
    if (js_eval(J, js_prelude, (int)sizeof js_prelude - 1, err, sizeof err)) {
#ifdef TB_DEBUG
        printf("JS PRELUDE HATA: %s\n", err);
#endif
        js_page_free();
    }
}

/* document.write ciktisini betigin ardina yerlestir */
static void flush_docwrite(int script) {
    if (!dw_len) return;
    int tmp = new_node(T_div, -1);
    if (tmp >= 0) {
        set_inner_html(tmp, dw_buf, dw_len);
        int p = script >= 0 ? nodes[script].parent : body_node;
        int ref = script >= 0 ? nodes[script].next : -1;
        if (p < 0) p = body_node;
        while (nodes[tmp].first >= 0) dom_insert(p, nodes[tmp].first, ref);
    }
    dw_len = 0;
}

static bool script_runnable(int n) {
    char t[64];
    if (node_attr(n, "type", t, sizeof t) && t[0]) {
        if (!istr(t, "javascript") && !istr(t, "ecmascript") && !istr(t, "jscript")) return false;
    }
    char l[32];
    if (node_attr(n, "language", l, sizeof l) && l[0] && !istr(l, "javascript")) return false;
    return true;
}

static void run_one(const char *src, int len, int node) {
    char err[200];
    cur_script = node;
    js_set_step_limit(J, JS_SCRIPT_STEPS);
    if (js_eval(J, src, len, err, sizeof err)) {
        js_errors++;
        snprintf(js_last_err, sizeof js_last_err, "%s", err);
#ifdef TB_DEBUG
        printf("JS HATA (betik %d): %s\n", node, err);
        { char fn[96]; snprintf(fn, sizeof fn, "/tmp/jsfail_%d.js", node); int fd = open(fn, O_WRONLY | O_CREAT | O_TRUNC); if (fd >= 0) { write(fd, src, (size_t)len); close(fd); } }
#endif
    }
    js_ran++;
    cur_script = -1;
    flush_docwrite(node);
}

static void js_after_event(void);

static void js_run_timers_due(uint64_t now, int max) {
    for (int round = 0; round < max && J; round++) {
        int best = -1;
        for (int i = 0; i < njt; i++) if (jtimers[i].due <= now && (best < 0 || jtimers[i].due < jtimers[best].due)) best = i;
        if (best < 0) return;
        struct jtimer t = jtimers[best];
        if (t.interval) jtimers[best].due = now + (uint64_t)t.interval;
        else jtimers[best] = jtimers[--njt];
        js_set_step_limit(J, JS_EVENT_STEPS);
        jsval r;
        if (js_call(J, t.fn, js_undef(), 0, 0, &r)) {
            char err[200];
            js_clear_exc(J, err, sizeof err);
            js_errors++;
#ifdef TB_DEBUG
            printf("JS HATA (zamanlayici): %s\n", err);
#endif
        }
        js_run_jobs(J);
    }
}

static void js_dispatch(int n, const char *type, bool *prevented) {
    if (!J) return;
    jsval fn = js_getp(J, js_global(J), "__dispatch");
    if (!js_isfunc(fn)) return;
    jsval a[2] = { n == -2 ? js_obj(doc_o) : n == -3 ? js_obj(js_global(J)) : wrap(n), JS(type) };
    jsval r;
    js_set_step_limit(J, JS_EVENT_STEPS);
    if (js_call(J, fn, js_undef(), a, 2, &r)) {
        char err[200];
        js_clear_exc(J, err, sizeof err);
        js_errors++;
        r = js_bool(1);
    }
    js_run_jobs(J);
    if (prevented) *prevented = r.t == JS_BOOL && !r.u.b;
}

/* reklam / izleme betikleri: bellek ve zaman harcar, sayfaya katkisi yok */
static bool blocked_script(const char *u) {
    static const char *const bl[] = {
        "googletagmanager.", "google-analytics.", "googlesyndication.", "doubleclick.", "googletagservices.", "adservice.google",
        "/gtag/js", "/gpt.js", "pubads", "facebook.net", "connect.facebook", "hotjar.", "clarity.ms", "scorecardresearch.",
        "chartbeat.", "taboola.", "outbrain.", "criteo.", "amazon-adsystem.", "adnxs.", "quantserve.", "yandex.ru/metrika",
        "mc.yandex", "cdn.segment.", "newrelic.", "nr-data.", "optimizely.", "onetrust.", "cookielaw.", "consensu.org",
        "didomi.", "quantcast.", "piano.io", "tinypass.", "permutive.", "googleadservices.", "pagead", "adsystem", "prebid",
        "/ads.js", "analytics.js", "imasdk.", "teads.", "smartadserver.", "rubiconproject.", "pubmatic.", "openx.", 0
    };
    for (int i = 0; bl[i]; i++) if (strstr(u, bl[i])) return true;
    return false;
}

/* tum betikleri belge sirasinda calistir */
static void js_run_scripts(void) {
    if (!J) return;
    long total = 0;
    int ext = 0;
    uint64_t start = uptime_ms();
    for (int n = 0; n < nnodes && J; n++) {
        if (nodes[n].tag != T_script || !connected(n) || !script_runnable(n)) continue;
        if (uptime_ms() - start > 9000) { snprintf(js_last_err, sizeof js_last_err, "JS zaman butcesi doldu"); break; }
#ifdef TB_DEBUG
        { extern char *getenv(const char *); static int cnt; const char *mx = getenv("JSMAX"); if (mx && cnt++ >= atoi(mx)) break; }
#endif
        if (node_attr(n, "nomodule", 0, 0) && 0) continue;
        char src[MAX_URL];
        if (node_attr(n, "src", src, sizeof src) && src[0]) {
            char u[MAX_URL];
            resolve_url(base_url, src, u, sizeof u);
            if (!istarts(u, "http") || blocked_script(u) || ++ext > 24 || total > (6L << 20)) continue;
            snprintf(status_msg, sizeof status_msg, "Betik yükleniyor: %.150s", u);
            draw();
            struct http_resp r;
            if (net_get(u, &r, 2L << 20) == 0 && r.status == 200 && r.body) {
                total += r.len;
                run_one(r.body, (int)r.len, n);
            }
            http_free(&r);
        } else if (nodes[n].first >= 0 && nodes[nodes[n].first].tag == T_TEXT) {
            struct node *t = &nodes[nodes[n].first];
            total += t->tlen;
            run_one(t->text, t->tlen, n);
        }
    }
    if (!J) return;
#ifdef TB_DEBUG
    { char v[300]; if (node_attr(html_node, "class", v, sizeof v)) printf("HTML class: %s\n", v); if (body_node >= 0 && node_attr(body_node, "class", v, sizeof v)) printf("BODY class: %s\n", v); }
#endif
    doc_ready = "interactive";
    js_dispatch(-2, "readystatechange", 0);
    js_dispatch(-2, "DOMContentLoaded", 0);
    doc_ready = "complete";
    js_dispatch(-2, "readystatechange", 0);
    js_dispatch(-3, "load", 0);
    /* hemen calisan zamanlayicilar (setTimeout 0..50 ms) */
    uint64_t t0 = uptime_ms();
    for (int i = 0; i < 4 && J; i++) js_run_timers_due(t0 + 60, 64);
}

static long js_next_timer(void) {
    if (!J || !njt) return -1;
    uint64_t now = uptime_ms(), best = ~0ull;
    for (int i = 0; i < njt; i++) if (jtimers[i].due < best) best = jtimers[i].due;
    return best <= now ? 0 : (long)(best - now);
}

/* ================================================================ YouTube Lite
 * YouTube arayuzu ~10 MB'lik Polymer JS ile istemcide cizilir. Sayfa HTML'indeki
 * ytInitialData JSON'u ayiklanip sade bir HTML'e donusturulur (JS ile). */
static const char yt_conv[] =
"(function(D,url){\n"
"function esc(s){ return String(s==null?'':s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\"/g,'&quot;'); }\n"
"function txt(o){ if(!o) return ''; if(typeof o==='string') return o; if(o.simpleText) return o.simpleText; if(o.content) return o.content; if(o.runs) return o.runs.map(function(r){return r.text;}).join(''); return ''; }\n"
"var vids=[], seen={}, title='', watch=null, chans=[];\n"
"function add(v){ if(!v.id||seen[v.id]) return; seen[v.id]=1; vids.push(v); }\n"
"function walk(o,d){ if(!o||typeof o!=='object'||d>60) return;\n"
"  if(Array.isArray(o)){ for(var i=0;i<o.length;i++) walk(o[i],d+1); return; }\n"
"  for(var k in o){ var v=o[k];\n"
"    if(k==='videoRenderer'||k==='compactVideoRenderer'||k==='gridVideoRenderer'){ add({id:v.videoId,t:txt(v.title),ch:txt(v.ownerText||v.shortBylineText||v.longBylineText),views:txt(v.shortViewCountText||v.viewCountText),len:txt(v.lengthText),when:txt(v.publishedTimeText)}); continue; }\n"
"    if(k==='lockupViewModel'&&v.contentType!=='LOCKUP_CONTENT_TYPE_PLAYLIST'&&v.contentId){ var m=v.metadata&&v.metadata.lockupMetadataViewModel; var rows=[]; try{ m.metadata.contentMetadataViewModel.metadataRows.forEach(function(r){ (r.metadataParts||[]).forEach(function(p){ rows.push(txt(p.text)); }); }); }catch(e){}\n"
"      var len=''; try{ len=JSON.stringify(v.contentImage).match(/\"text\":\"(\\d+(?::\\d+)+)\"/)[1]; }catch(e){}\n"
"      add({id:v.contentId,t:m?txt(m.title):'',ch:rows[0]||'',views:rows.slice(1).join(' • '),len:len,when:''}); continue; }\n"
"    if(k==='channelRenderer'){ chans.push({id:v.channelId,t:txt(v.title),url:v.navigationEndpoint&&v.navigationEndpoint.browseEndpoint&&v.navigationEndpoint.browseEndpoint.canonicalBaseUrl,subs:txt(v.videoCountText||v.subscriberCountText)}); continue; }\n"
"    if(k==='videoPrimaryInfoRenderer'){ watch=watch||{}; watch.t=txt(v.title); watch.views=txt(v.viewCount&&v.viewCount.videoViewCountRenderer&&v.viewCount.videoViewCountRenderer.viewCount); watch.date=txt(v.relativeDateText||v.dateText); continue; }\n"
"    if(k==='videoOwnerRenderer'&&watch!==undefined){ watch=watch||{}; if(!watch.ch){ watch.ch=txt(v.title); watch.subs=txt(v.subscriberCountText); } }\n"
"    if(k==='videoSecondaryInfoRenderer'){ watch=watch||{}; try{ watch.ch=txt(v.owner.videoOwnerRenderer.title); watch.subs=txt(v.owner.videoOwnerRenderer.subscriberCountText); }catch(e){} watch.desc=txt(v.attributedDescription||v.description); continue; }\n"
"    walk(v,d+1); } }\n"
"walk(D,0);\n"
"var vid=(/[?&]v=([\\w-]{11})/.exec(url)||[])[1];\n"
"var q=(/[?&]search_query=([^&]*)/.exec(url)||[])[1]; q=q?decodeURIComponent(q.replace(/\\+/g,' ')):'';\n"
"var h=[]; h.push('<html><head><title>'+esc(watch&&watch.t?watch.t+' - YouTube':(q?q+' - YouTube':'YouTube'))+'</title><style>'+\n"
" 'body{margin:0;font-family:sans-serif;background:#fff;color:#0f0f0f}.bar{background:#0f0f0f;padding:10px 20px;color:#fff}.bar a{color:#fff;text-decoration:none;font-weight:bold;font-size:20px}'+\n"
" '.bar form{display:inline;margin-left:24px}.bar input[type=text]{width:420px}.w{padding:16px 20px}.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(320px,1fr));gap:18px}'+\n"
" '.c a{text-decoration:none;color:#0f0f0f}.c img{width:320px;height:180px;border-radius:10px}.c b{display:block;margin-top:6px;font-size:15px}.c span{color:#606060;font-size:13px}'+\n"
" '.len{background:#000;color:#fff;font-size:12px;padding:1px 4px;border-radius:4px}.n{background:#f2f2f2;border-radius:10px;padding:10px 14px;color:#333;font-size:13px}'+\n"
" '.big{width:640px;height:360px;border-radius:12px}.desc{white-space:pre-wrap;background:#f2f2f2;border-radius:10px;padding:12px;font-size:14px}.ch a{color:#065fd4}</style></head><body>');\n"
"h.push('<div class=\"bar\"><a href=\"https://www.youtube.com/\">YouTube <small>Lite</small></a><form action=\"https://www.youtube.com/results\" method=\"get\"><input type=\"text\" name=\"search_query\" value=\"'+esc(q)+'\" placeholder=\"Ara\"> <input type=\"submit\" value=\"Ara\"></form></div><div class=\"w\">');\n"
"function card(v){ return '<div class=\"c\"><a href=\"https://www.youtube.com/watch?v='+v.id+'\"><img src=\"https://i.ytimg.com/vi/'+v.id+'/mqdefault.jpg\"><b>'+esc(v.t)+'</b></a><span>'+esc(v.ch)+(v.views?' • '+esc(v.views):'')+(v.when?' • '+esc(v.when):'')+'</span>'+(v.len?' <span class=\"len\">'+esc(v.len)+'</span>':'')+'</div>'; }\n"
"if(vid&&watch){\n"
"  h.push('<img class=\"big\" src=\"https://i.ytimg.com/vi/'+vid+'/hqdefault.jpg\"><h2>'+esc(watch.t)+'</h2><p class=\"ch\"><b>'+esc(watch.ch)+'</b> '+esc(watch.subs||'')+' &nbsp; • &nbsp; '+esc(watch.views||'')+' • '+esc(watch.date||'')+'</p>');\n"
"  h.push('<p class=\"n\">Video oynatma bu sürümde desteklenmiyor: YouTube görüntüyü şifreli parçalar hâlinde gönderiyor. Başlık, açıklama ve ilgili videolar aşağıda.</p>');\n"
"  if(watch.desc) h.push('<div class=\"desc\">'+esc(watch.desc.slice(0,3000))+'</div>');\n"
"  vids=vids.filter(function(v){ return v.id!==vid; });\n"
"  if(vids.length) h.push('<h3>Sıradaki videolar</h3>');\n"
"}\n"
"if(chans.length){ h.push('<h3>Kanallar</h3><p>'+chans.slice(0,6).map(function(c){ return '<a href=\"https://www.youtube.com'+esc(c.url||'/channel/'+c.id)+'\">'+esc(c.t)+'</a> <span>'+esc(c.subs)+'</span>'; }).join(' &nbsp; • &nbsp; ')+'</p>'); }\n"
"if(vids.length){ h.push('<div class=\"grid\">'+vids.slice(0,60).map(card).join('')+'</div>'); }\n"
"else if(!watch){ h.push('<p class=\"n\">YouTube, oturum açılmadığında ana sayfada video göstermiyor. Yukarıdan arama yapın ya da bir konu seçin:</p><p>'+['Müzik','Haberler','Spor','Oyun','Belgesel','Bilim','Komedi','Yemek tarifleri','Teknoloji','Türkçe rap'].map(function(t){ return '<a href=\"https://www.youtube.com/results?search_query='+encodeURIComponent(t)+'\">'+esc(t)+'</a>'; }).join(' &nbsp; • &nbsp; ')+'</p>'); }\n"
"h.push('</div></body></html>'); return h.join('');\n"
"})(__D,__U)";

/* YouTube HTML'i -> sade HTML (malloc); 0: donusturulemedi */
static char *youtube_lite(const char *body, long len, const char *url, long *outlen) {
    const char *k = 0, *e = body + len;
    static const char *const marks[] = { "var ytInitialData = ", "window[\"ytInitialData\"] = ", "ytInitialData = " };
    for (int i = 0; i < 3 && !k; i++) { k = strstr(body, marks[i]); if (k) k += strlen(marks[i]); }
    if (!k || *k != '{') { snprintf(status_msg, sizeof status_msg, "YouTube Lite: veri bulunamadi"); return 0; }
    /* JSON sonu: dengeli parantez (dizgiler atlanir) */
    int depth = 0;
    const char *p = k;
    for (; p < e; p++) {
        if (*p == '"') { p++; while (p < e && *p != '"') { if (*p == '\\') p++; p++; } continue; }
        if (*p == '{') depth++;
        else if (*p == '}' && !--depth) { p++; break; }
    }
    if (depth) return 0;
    js_page_free();                                  /* motor tek global kapsam kullanir */
    js_t *T = js_new(56u << 20);
    if (!T) { snprintf(status_msg, sizeof status_msg, "YouTube Lite: bellek yetersiz"); return 0; }
    char *out = 0;
    jsval d = js_json_parse(T, k, (int)(p - k));
    if (js_failed(T)) snprintf(status_msg, sizeof status_msg, "YouTube Lite: JSON okunamadi");
    else {
        js_setp(T, js_global(T), "__D", d);
        js_setp(T, js_global(T), "__U", js_str(T, url, -1));
        jsval r;
        char err[160];
        js_set_step_limit(T, 40L * 1000 * 1000);
        if (js_eval_value(T, yt_conv, (int)sizeof yt_conv - 1, &r, err, sizeof err) == 0 && r.t == JS_STR) {
            out = malloc((size_t)r.u.s->len + 1);
            if (out) { memcpy(out, r.u.s->s, (size_t)r.u.s->len + 1); *outlen = r.u.s->len; }
        }
        else snprintf(status_msg, sizeof status_msg, "YouTube Lite hatasi: %.150s", err);
    }
    js_free(T);
    return out;
}
