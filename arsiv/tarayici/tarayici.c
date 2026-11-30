/* =============================================================================
 *  Lumanov Tarayici (/bin/tarayici) - sifirdan yazilmis web tarayicisi
 *
 *  Ag     : HTTPS (TLS 1.3 + X.509 kok CA dogrulamasi) + HTTP/1.1 (libc
 *           http_request), yonlendirme, POST, file://, about:, data: (base64
 *           gorseller), meta refresh. Sertifika hatasinda uyari sayfasi ve
 *           kullanicinin onayiyla "yine de devam et".
 *  HTML   : belirteclestirici + DOM agaci (ortuk kapanan etiketler, ham metin
 *           ogeleri), varliklar, UTF-8 / ISO-8859-1/9 / Windows-1252/1254
 *  CSS    : <style>, <link rel=stylesheet>, style="", @media (genislik),
 *           secici: etiket .sinif #kimlik [nitelik] * > (alt/ocuk), :first-child,
 *           :last-child, :link, :root, :not(:focus); ozgulluk + !important;
 *           ogeye bagli, kalitilan degiskenler var(--x)
 *           ozellikler: display color background font* text-align text-decoration
 *           margin padding border* border-radius width max-width height
 *           white-space list-style visibility opacity text-transform float
 *           flex-direction position/clip (ekran disi ogeler gizlenir)
 *  Yerlesim: blok/satir ici akis, inline-block, flex (satir), float (metin
 *           etrafindan akar), tablolar (colspan, sutun genisligi), listeler
 *  Formlar: metin/parola/arama, onay/secim kutulari, select, textarea, dugme;
 *           GET ve POST gonderimi
 *  Gorsel : JPEG (taban + progresif), PNG, WebP (VP8/VP8L), SVG, GIF, BMP, QOI, ICO
 *  Betik  : LumanovJS (ES5/ES6, canli DOM, zamanlayicilar, fetch/XHR, localStorage)
 * ============================================================================= */
#include "ui.h"
#include "codec.h"
#include "tls.h"

#define NAV_H      42
#define BM_H       30
#define TAB_H      30
#define TOP_TOTAL  (TAB_H + NAV_H + BM_H)
#define MAX_TABS   8
#define STATUS_H   24
#define SB_W       10
#define MAX_HTML   (3 << 20)
#define MAX_NODES  60000
#define MAX_ITEMS  90000
#define ARENA_SZ   (8 << 20)
#define ITEXT_SZ   (3 << 20)
#define MAX_SEL    24000
#define MAX_DECL   90000
#define MAX_LINKS  6000
#define MAX_IMGS   256
#define MAX_CTLS   512
#define MAX_URL    1024
#define MAX_HIST   32

/* ================================================================ etiketler */
#define TAGS X(html) X(head) X(body) X(title) X(style) X(script) X(noscript) X(meta) X(link) X(base) \
    X(div) X(p) X(span) X(a) X(b) X(strong) X(i) X(em) X(u) X(s) X(strike) X(del) X(ins) X(small) X(big) \
    X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(ul) X(ol) X(li) X(dl) X(dt) X(dd) X(pre) X(code) X(tt) X(kbd) \
    X(samp) X(var) X(blockquote) X(hr) X(br) X(img) X(table) X(thead) X(tbody) X(tfoot) X(tr) X(td) X(th) \
    X(caption) X(col) X(colgroup) X(form) X(input) X(button) X(textarea) X(select) X(option) X(optgroup) \
    X(label) X(fieldset) X(legend) X(center) X(font) X(section) X(article) X(header) X(footer) X(nav) \
    X(main) X(aside) X(figure) X(figcaption) X(address) X(sup) X(sub) X(mark) X(abbr) X(cite) X(q) \
    X(iframe) X(svg) X(video) X(audio) X(canvas) X(template) X(details) X(summary) X(picture) X(source) \
    X(wbr) X(area) X(map) X(object) X(embed) X(param) X(track) X(time) X(menu) X(dfn) X(nobr) X(math) \
    X(hgroup) X(search) X(dialog) X(frame) X(frameset) X(noframes) X(xmp) X(listing) X(datalist) X(path)
#define X(n) T_##n,
enum { T_TEXT = 0, T_UNKNOWN, TAGS T_COUNT };
#undef X
#define X(n) #n,
static const char *const tag_names[] = {"#text", "?", TAGS};
#undef X

static bool is_void(int t) {
    return t == T_meta || t == T_link || t == T_base || t == T_br || t == T_hr || t == T_img || t == T_input ||
           t == T_col || t == T_wbr || t == T_area || t == T_source || t == T_embed || t == T_param ||
           t == T_track || t == T_frame;
}
static bool closes_p(int t) {
    return t == T_div || t == T_p || (t >= T_h1 && t <= T_h6) || t == T_ul || t == T_ol || t == T_dl ||
           t == T_pre || t == T_blockquote || t == T_hr || t == T_table || t == T_form || t == T_section ||
           t == T_article || t == T_header || t == T_footer || t == T_nav || t == T_main || t == T_aside ||
           t == T_figure || t == T_address || t == T_fieldset || t == T_details || t == T_center || t == T_menu ||
           t == T_li || t == T_dd || t == T_dt || t == T_hgroup || t == T_search;
}

/* ================================================================ stil */
enum { D_NONE, D_INLINE, D_BLOCK, D_LIST, D_IBLOCK, D_TABLE, D_ROW, D_CELL, D_RGROUP, D_FLEX, D_CONTENTS };
enum { A_LEFT, A_CENTER, A_RIGHT };
enum { WS_NORMAL, WS_PRE, WS_NOWRAP };
enum { L_DISC, L_CIRCLE, L_SQUARE, L_DECIMAL, L_ALPHA, L_NONE };
#define DECO_UNDER 1
#define DECO_STRIKE 2
#define AUTO (-32768)

struct style {
    uint32_t color, bg, bcolor;                 /* bg/bcolor: ust bayt alfa (0 = yok) */
    int16_t  fs;                                /* yazi boyutu (CSS px) */
    int16_t  m[4], p[4], b[4];                  /* ust sag alt sol; margin AUTO olabilir */
    int16_t  width, maxw, height, radius;       /* -1: auto */
    uint8_t  wpct, mwpct;                       /* width/max-width yuzde mi */
    uint8_t  display, align, ws, list, bold, italic, mono, deco, upper, hidden;
    uint8_t  font, flexcol, floating, valign_top, collapse;
    uint8_t  pos_abs, clipped, offscreen, grid, masked;
    int8_t   gcols, gspan;                      /* grid: sutun sayisi (<0: auto-fill, -en kucuk/8), oge yayilimi */
    int16_t  gtrack[8], cgap, rgap;             /* >0 px, <0 -fr agirligi */
    uint32_t garea;                             /* oge: grid-area adi ozeti */
    uint32_t *gareas;                           /* kap: 6x8 alan adi ozetleri (arena) */
    uint8_t  garows;
};

struct nvar { uint32_t h; const char *v; int vl; };

struct node {
    int16_t  tag;
    uint8_t  checked, nch;
    int      parent, first, last, next, prev_el;
    const char *attrs;                          /* ham nitelik metni (html tamponunda) */
    int      alen;
    char    *text;                              /* metin dugumu */
    int      tlen;
    char    *id;
    uint32_t idh, ch[6];                        /* kimlik ve sinif ozetleri */
    struct style st;
    char    *value;                             /* form ogesi degeri */
    int      img;                               /* gorsel onbellek indeksi */
    int      bg_item;
    int16_t  minw, maxw;
    int      mgen;
    struct nvar *vars;                          /* bu ogede tanimli CSS degiskenleri */
    int      nv;
};

/* ================================================================ cizim ogeleri */
enum { IT_TEXT = 1, IT_RECT, IT_FRAME, IT_IMG, IT_CTL };
struct item {
    uint8_t  kind, font, deco;
    int8_t   b[4];                              /* cerceve kenar kalinliklari */
    int16_t  radius;
    int      link;
    int      x, y, w, h;
    uint32_t col;
    int      toff, tlen;
    int      ref;
    int      node;                              /* ogeyi uretenin DOM dugumu (JS olaylari) */
};

struct pimg { const char *url; uint32_t *px; int w, h; uint32_t *sc; int sw, sh; int state; char *svg; size_t svglen; uint32_t svgcol; bool alpha; bool owned; };
enum { CT_TEXT, CT_PASS, CT_SUBMIT, CT_CHECK, CT_RADIO, CT_AREA, CT_SELECT, CT_BUTTON };
struct ctl { int node, form, kind; };

/* ================================================================ durum */
static window_t *win;
static char cur_url[MAX_URL], base_url[MAX_URL], page_title[128];
static char *html;
static int html_len;
static char *arena;
static int arena_used;
static struct node *nodes;
static int nnodes;
static struct item *items;
static int nitems;
static char *itext;
static int itext_used;
static const char *links[MAX_LINKS];
static int nlinks;
static struct pimg imgs[MAX_IMGS];
static int nimgs;
static struct ctl ctls[MAX_CTLS];
static int nctls;
static int focus_ctl = -1;
static int doc_h, scroll_y, view_w;
static int hover_link = -1;
static uint32_t page_bg = RGB(255, 255, 255);
static bool view_source, url_focused, secure_page, verified_page;
static char cipher_name[48], cert_root[64];
static ui_field_t url_field;
static char history[MAX_HIST][MAX_URL];
static int nhist, hist_pos = -1;
static char status_msg[200];
static char refresh_url[MAX_URL];
static int layout_gen;
static int body_node = -1, html_node = -1;
static bool insecure_next;                      /* kullanici "yine de devam" dedi */

struct bookmark { const char *label; const char *url; };
static struct bookmark bms[8];
static char guide_url[160], js_demo_url[160];

/* ================================================================ yardimcilar */
static char lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool sp(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static bool ieqn(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) if (lc(a[i]) != lc(b[i])) return false;
    return true;
}
static bool istarts(const char *s, const char *p) {
    while (*p) { if (lc(*s) != lc(*p)) return false; s++; p++; }
    return true;
}
static const char *istr(const char *h, const char *n) {
    int k = (int)strlen(n);
    for (; *h; h++) if (ieqn(h, n, k)) return h;
    return 0;
}
static uint32_t hashn(const char *s, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
    return h ? h : 1;
}
static char *astr(const char *s, int n) {
    if (arena_used + n + 1 > ARENA_SZ) return 0;
    char *d = arena + arena_used;
    memcpy(d, s, (size_t)n);
    d[n] = 0;
    arena_used += n + 1;
    return d;
}
static void *aalloc(int n) {
    n = (n + 7) & ~7;
    if (arena_used + n > ARENA_SZ) return 0;
    void *p = arena + arena_used;
    memset(p, 0, (size_t)n);
    arena_used += n;
    return p;
}
static int tag_lookup(const char *s, int n) {
    for (int t = 2; t < T_COUNT; t++)
        if ((int)strlen(tag_names[t]) == n && ieqn(tag_names[t], s, n)) return t;
    return T_UNKNOWN;
}

/* ================================================================ HTML varliklari */
static const struct { const char *n; uint16_t cp; } ents[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '}, {"copy", 0xA9},
    {"reg", 0xAE}, {"trade", 0x2122}, {"hellip", 0x2026}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"laquo", 0xAB},
    {"raquo", 0xBB}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bull", 0x2022},
    {"middot", 0xB7}, {"times", 0xD7}, {"divide", 0xF7}, {"deg", 0xB0}, {"euro", 0x20AC}, {"pound", 0xA3},
    {"yen", 0xA5}, {"cent", 0xA2}, {"sect", 0xA7}, {"para", 0xB6}, {"larr", 0x2190}, {"rarr", 0x2192},
    {"uarr", 0x2191}, {"darr", 0x2193}, {"plusmn", 0xB1}, {"frac12", 0xBD}, {"frac14", 0xBC}, {"sup2", 0xB2},
    {"ccedil", 0xE7}, {"Ccedil", 0xC7}, {"ouml", 0xF6}, {"Ouml", 0xD6}, {"uuml", 0xFC}, {"Uuml", 0xDC},
    {"eacute", 0xE9}, {"egrave", 0xE8}, {"aacute", 0xE1}, {"agrave", 0xE0}, {"iacute", 0xED}, {"oacute", 0xF3},
    {"uacute", 0xFA}, {"ntilde", 0xF1}, {"auml", 0xE4}, {"Auml", 0xC4}, {"szlig", 0xDF}, {"acirc", 0xE2},
    {"ecirc", 0xEA}, {"icirc", 0xEE}, {"ocirc", 0xF4}, {"ucirc", 0xFB}, {"thinsp", ' '}, {"ensp", ' '},
    {"emsp", ' '}, {"zwj", 0}, {"zwnj", 0}, {"shy", 0}, {"lrm", 0}, {"rlm", 0}, {"minus", 0x2212},
    {"hearts", 0x2665}, {"check", 0x2713}, {"star", 0x2606}, {"rsaquo", 0x203A}, {"lsaquo", 0x2039},
    {"prime", 0x2032}, {"iexcl", 0xA1}, {"iquest", 0xBF}, {"micro", 0xB5}, {"le", 0x2264}, {"ge", 0x2265},
    {"ne", 0x2260}, {"infin", 0x221E}, {"sbquo", 0x201A}, {"bdquo", 0x201E}, {"dagger", 0x2020},
    {"equiv", 0x2261}, {"Dagger", 0x2021}, {"permil", 0x2030}, {"loz", 0x25CA}, {"spades", 0x2660},
    {"clubs", 0x2663}, {"diams", 0x2666}, {"harr", 0x2194}, {"crarr", 0x21B5}, {"lArr", 0x21D0}, {"rArr", 0x21D2},
    {"hArr", 0x21D4}, {"forall", 0x2200}, {"part", 0x2202}, {"exist", 0x2203}, {"empty", 0x2205}, {"nabla", 0x2207},
    {"isin", 0x2208}, {"notin", 0x2209}, {"sum", 0x2211}, {"prod", 0x220F}, {"radic", 0x221A}, {"prop", 0x221D},
    {"ang", 0x2220}, {"and", 0x2227}, {"or", 0x2228}, {"cap", 0x2229}, {"cup", 0x222A}, {"int", 0x222B},
    {"there4", 0x2234}, {"sim", 0x223C}, {"cong", 0x2245}, {"asymp", 0x2248}, {"sub", 0x2282}, {"sup", 0x2283},
    {"oplus", 0x2295}, {"otimes", 0x2297}, {"perp", 0x22A5}, {"sdot", 0x22C5}, {"lceil", 0x2308}, {"rceil", 0x2309},
    {"lfloor", 0x230A}, {"rfloor", 0x230B}, {"lang", 0x27E8}, {"rang", 0x27E9}, {"alpha", 0x3B1}, {"beta", 0x3B2},
    {"gamma", 0x3B3}, {"delta", 0x3B4}, {"epsilon", 0x3B5}, {"lambda", 0x3BB}, {"mu", 0x3BC}, {"pi", 0x3C0},
    {"sigma", 0x3C3}, {"tau", 0x3C4}, {"phi", 0x3C6}, {"omega", 0x3C9}, {"Delta", 0x394}, {"Omega", 0x3A9},
    {"Sigma", 0x3A3}, {"Pi", 0x3A0}, {"ordf", 0xAA}, {"ordm", 0xBA}, {"not", 0xAC}, {"macr", 0xAF}, {"acute", 0xB4},
    {"cedil", 0xB8}, {"sup1", 0xB9}, {"sup3", 0xB3}, {"frac34", 0xBE}, {"curren", 0xA4}, {"brvbar", 0xA6},
    {"uml", 0xA8}, {"Eacute", 0xC9}, {"Aacute", 0xC1}, {"Iacute", 0xCD}, {"Oacute", 0xD3}, {"Uacute", 0xDA},
    {"Ntilde", 0xD1}, {"atilde", 0xE3}, {"otilde", 0xF5}, {"aring", 0xE5}, {"Aring", 0xC5}, {"aelig", 0xE6},
    {"oslash", 0xF8}, {"Oslash", 0xD8}, {"igrave", 0xEC}, {"ograve", 0xF2}, {"ugrave", 0xF9}, {"euml", 0xEB},
    {"iuml", 0xEF}, {"yuml", 0xFF}, {"Gbreve", 0x11E}, {"gbreve", 0x11F}, {"Idot", 0x130}, {"inodot", 0x131},
    {"imath", 0x131}, {"Scedil", 0x15E}, {"scedil", 0x15F}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160},
    {"scaron", 0x161}, {"fnof", 0x192}, {"circ", 0x2C6}, {"tilde", 0x2DC}, {"oline", 0x203E}, {"frasl", 0x2044},
    {"weierp", 0x2118}, {"image", 0x2111}, {"real", 0x211C}, {"alefsym", 0x2135}, {"commat", '@'}, {"num", '#'},
    {"dollar", '$'}, {"percnt", '%'}, {"lpar", '('}, {"rpar", ')'}, {"ast", '*'}, {"plus", '+'}, {"comma", ','},
    {"period", '.'}, {"sol", '/'}, {"colon", ':'}, {"semi", ';'}, {"equals", '='}, {"quest", '?'}, {"excl", '!'},
    {"lsqb", '['}, {"rsqb", ']'}, {"lowbar", '_'}, {"lcub", '{'}, {"rcub", '}'}, {"verbar", '|'}, {"Hat", '^'},
    {"grave", '`'}, {"NewLine", ' '}, {"Tab", ' '}, {"nbsp", ' '}, {"mldr", 0x2026}, {"bullet", 0x2022},
    {"rarrb", 0x21E5}, {"uArr", 0x21D1}, {"dArr", 0x21D3}, {"star", 0x2606}, {"starf", 0x2605}, {"phone", 0x260E},
};

/* s[0] == '&': kod noktasi ya da -1; *used = tuketilen bayt */
static int entity(const char *s, int n, int *used) {
    if (n >= 3 && s[1] == '#') {
        int i = 2, base = 10;
        uint32_t v = 0;
        if (i < n && (s[i] == 'x' || s[i] == 'X')) { base = 16; i++; }
        int st = i;
        for (; i < n && i < 12; i++) {
            char c = s[i];
            int d = c >= '0' && c <= '9' ? c - '0' : base == 16 && lc(c) >= 'a' && lc(c) <= 'f' ? lc(c) - 'a' + 10 : -1;
            if (d < 0) break;
            v = v * (uint32_t)base + (uint32_t)d;
        }
        if (i == st) return -1;
        if (i < n && s[i] == ';') i++;
        *used = i;
        if (v == 0xA0) v = ' ';
        return v > 0x10FFFF ? '?' : (int)v;
    }
    int i = 1;
    while (i < n && i < 10 && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9'))) i++;
    int len = i - 1;
    if (!len) return -1;
    for (unsigned k = 0; k < sizeof ents / sizeof ents[0]; k++)
        if ((int)strlen(ents[k].n) == len && !memcmp(ents[k].n, s + 1, (size_t)len)) {
            *used = i + (i < n && s[i] == ';');
            return ents[k].cp;
        }
    return -1;
}

static int decode_text(const char *s, int n, char *out) {
    int o = 0;
    for (int i = 0; i < n;) {
        if (s[i] == '&') {
            int used;
            int cp = entity(s + i, n - i, &used);
            if (cp >= 0) { if (cp) o += utf8_encode((uint32_t)cp, out + o); i += used; continue; }
        }
        out[o++] = s[i++];
    }
    out[o] = 0;
    return o;
}

/* ================================================================ karakter kodlamasi */
static const uint16_t cp1252[32] = {
    0x20AC, '?', 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, '?', 0x17D, '?',
    '?', 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, '?', 0x17E, 0x178};

static int charset_of(const char *ctype, const char *doc, int n) {
    const char *c = ctype ? istr(ctype, "charset=") : 0;
    char tmp[2049];
    if (!c) {
        int k = n < 2048 ? n : 2048;
        memcpy(tmp, doc, (size_t)k);
        tmp[k] = 0;
        c = istr(tmp, "charset=");
    }
    if (!c) {                                           /* belirtilmemis: gecerli UTF-8 mi? */
        int bad = 0;
        for (int i = 0; i < n && i < 65536;) {
            uint8_t b = (uint8_t)doc[i];
            if (b < 0x80) { i++; continue; }
            int k = (b & 0xE0) == 0xC0 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 ? 3 : -1;
            if (k < 0) { bad++; i++; continue; }
            for (int j = 1; j <= k; j++) if (i + j >= n || ((uint8_t)doc[i + j] & 0xC0) != 0x80) { bad++; break; }
            i += k + 1;
        }
        return bad > 2 ? 1 : 0;
    }
    c += 8;
    while (*c == '"' || *c == '\'' || *c == ' ') c++;
    if (istarts(c, "utf")) return 0;
    if (istarts(c, "iso-8859-9") || istarts(c, "windows-1254") || istarts(c, "latin5")) return 2;
    if (istarts(c, "iso-8859") || istarts(c, "windows-125") || istarts(c, "latin") || istarts(c, "us-ascii")) return 1;
    return 0;
}

/* tek baytlik kodlamadan UTF-8'e */
static int to_utf8(const uint8_t *in, int n, char *out, int max, int cs) {
    int o = 0;
    for (int i = 0; i < n && o < max - 4; i++) {
        uint32_t c = in[i];
        if (c >= 0x80 && c < 0xA0) c = cp1252[c - 0x80];
        else if (cs == 2) {
            switch (c) {
            case 0xD0: c = 0x11E; break; case 0xDD: c = 0x130; break; case 0xDE: c = 0x15E; break;
            case 0xF0: c = 0x11F; break; case 0xFD: c = 0x131; break; case 0xFE: c = 0x15F; break;
            }
        }
        o += utf8_encode(c, out + o);
    }
    out[o] = 0;
    return o;
}

/* ================================================================ adresler */
static void resolve_url(const char *base, const char *href, char *out, int max) {
    while (sp(*href)) href++;
    char h[MAX_URL];
    int k = 0;
    for (const char *p = href; *p && k < MAX_URL - 1; p++) if (*p != '\n' && *p != '\r' && *p != '\t') h[k++] = *p;
    while (k && h[k - 1] == ' ') k--;
    h[k] = 0;
    if (!h[0]) { snprintf(out, (size_t)max, "%s", base); return; }
    if (strstr(h, "://") || istarts(h, "about:") || istarts(h, "data:") || istarts(h, "mailto:") || istarts(h, "javascript:")) {
        snprintf(out, (size_t)max, "%s", h);
        return;
    }
    const char *se = strstr(base, "://");
    if (!se) { snprintf(out, (size_t)max, "%s", h); return; }
    int scheme_len = (int)(se - base);
    if (h[0] == '/' && h[1] == '/') { snprintf(out, (size_t)max, "%.*s:%s", scheme_len, base, h); return; }
    const char *hs = se + 3;
    const char *pe = hs;
    if (strncmp(base, "file://", 7)) while (*pe && *pe != '/' && *pe != '?' && *pe != '#') pe++;
    int origin = (int)(pe - base);
    if (h[0] == '/') { snprintf(out, (size_t)max, "%.*s%s", origin, base, h); return; }
    if (h[0] == '#') {
        const char *hash = strchr(base, '#');
        int bl = hash ? (int)(hash - base) : (int)strlen(base);
        snprintf(out, (size_t)max, "%.*s%s", bl, base, h);
        return;
    }
    if (h[0] == '?') {
        const char *q = pe;
        while (*q && *q != '?' && *q != '#') q++;
        snprintf(out, (size_t)max, "%.*s%s", (int)(q - base), base, h);
        return;
    }
    /* goreli: tabanin dizini + h, sonra ./ ve ../ sadelestir */
    char path[MAX_URL];
    const char *q = pe;
    while (*q && *q != '?' && *q != '#') q++;
    snprintf(path, sizeof path, "%.*s", (int)(q - pe), pe);
    char *slash = strrchr(path, '/');
    if (slash) slash[1] = 0; else strcpy(path, "/");
    char comb[MAX_URL * 2];
    snprintf(comb, sizeof comb, "%s%s", path, h);
    char res[MAX_URL];
    int r = 0;
    for (char *p = comb; *p && r < MAX_URL - 2;) {
        if (p[0] == '?' || p[0] == '#') { while (*p && r < MAX_URL - 2) res[r++] = *p++; break; }
        if (p[0] == '/' && p[1] == '.' && (p[2] == '/' || !p[2])) { p += 2; continue; }
        if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || !p[3])) {
            while (r > 0 && res[r - 1] != '/') r--;
            if (r > 0) r--;
            p += 3;
            continue;
        }
        res[r++] = *p++;
    }
    res[r] = 0;
    if (!r || res[0] != '/') { memmove(res + 1, res, (size_t)r + 1); res[0] = '/'; }
    snprintf(out, (size_t)max, "%.*s%s", origin, base, res);
}

static int urlenc(const char *s, char *out, int max) {
    static const char hx[] = "0123456789ABCDEF";
    int o = 0;
    for (; *s && o < max - 4; s++) {
        uint8_t c = (uint8_t)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else if (c == ' ') out[o++] = '+';
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
    return o;
}

static int urldec(const char *s, char *out, int max) {
    int o = 0;
    for (; *s && o < max - 1; s++) {
        if (*s == '%' && s[1] && s[2]) {
            char hx[3] = {s[1], s[2], 0};
            out[o++] = (char)strtol(hx, 0, 16);
            s += 2;
        } else out[o++] = *s == '+' ? ' ' : *s;
    }
    out[o] = 0;
    return o;
}

static int b64v(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

/* ================================================================ nitelikler */
static bool node_attr(int n, const char *name, char *out, int max) {
    const char *a = nodes[n].attrs, *e = a + nodes[n].alen;
    int nl = (int)strlen(name);
    if (!a) return false;
    while (a < e) {
        while (a < e && (sp(*a) || *a == '/')) a++;
        const char *ns = a;
        while (a < e && !sp(*a) && *a != '=' && *a != '>' && *a != '/') a++;
        int klen = (int)(a - ns);
        while (a < e && sp(*a)) a++;
        const char *vs = 0;
        int vl = 0;
        if (a < e && *a == '=') {
            a++;
            while (a < e && sp(*a)) a++;
            if (a < e && (*a == '"' || *a == '\'')) {
                char q = *a++;
                vs = a;
                while (a < e && *a != q) a++;
                vl = (int)(a - vs);
                if (a < e) a++;
            } else {
                vs = a;
                while (a < e && !sp(*a) && *a != '>') a++;
                vl = (int)(a - vs);
            }
        }
        if (klen == nl && ieqn(ns, name, nl)) {
            if (out && max > 0) {
                char tmp[4096];
                int k = vl < (int)sizeof tmp - 1 ? vl : (int)sizeof tmp - 1;
                memcpy(tmp, vs ? vs : "", (size_t)k);
                tmp[k] = 0;
                char dec[4096 * 2];
                int dl = decode_text(tmp, k, dec);
                if (dl >= max) dl = max - 1;
                memcpy(out, dec, (size_t)dl);
                out[dl] = 0;
            }
            return true;
        }
        if (klen == 0 && a < e) a++;
    }
    return false;
}

static int attr_int(int n, const char *name, int def) {
    char v[32];
    if (!node_attr(n, name, v, sizeof v)) return def;
    char *e;
    long x = strtol(v, &e, 10);
    return e == v ? def : (int)x;
}

/* ================================================================ HTML ayristirici */
static int new_node(int tag, int parent) {
    if (nnodes >= MAX_NODES) return -1;
    int n = nnodes++;
    struct node *d = &nodes[n];
    memset(d, 0, sizeof *d);
    d->tag = (int16_t)tag;
    d->parent = parent;
    d->first = d->last = d->next = d->prev_el = -1;
    d->img = -1;
    d->bg_item = -1;
    if (parent >= 0) {
        struct node *p = &nodes[parent];
        if (tag != T_TEXT) {                            /* onceki eleman kardes */
            int k = p->last;
            while (k >= 0 && nodes[k].tag == T_TEXT) {
                int prev = -1;
                for (int q = p->first; q >= 0 && q != k; q = nodes[q].next) prev = q;
                k = prev;
            }
            d->prev_el = k;
        }
        if (p->last >= 0) nodes[p->last].next = n; else p->first = n;
        p->last = n;
    }
    return n;
}

static void add_text(int parent, const char *s, int n, bool raw) {
    if (parent < 0 || n <= 0) return;
    int pt = nodes[parent].tag;
    bool allws = true;
    for (int i = 0; i < n && allws; i++) allws = sp(s[i]);
    if (allws && (pt == T_table || pt == T_tbody || pt == T_thead || pt == T_tfoot || pt == T_tr || pt == T_ul ||
                  pt == T_ol || pt == T_dl || pt == T_select || pt == T_head || pt == T_html || pt == T_colgroup)) return;
    char *buf = arena_used + n * 2 + 8 < ARENA_SZ ? arena + arena_used : 0;
    if (!buf) return;
    int len;
    if (raw) { memcpy(buf, s, (size_t)n); buf[n] = 0; len = n; }
    else len = decode_text(s, n, buf);
    if (!raw) {                                                 /* ozel bosluklar -> bosluk, sifir genislikliler silinir */
        int o = 0;
        for (int i = 0; i < len;) {
            uint8_t c0 = (uint8_t)buf[i];
            if (c0 == 0xC2 && i + 1 < len && (uint8_t)buf[i + 1] == 0xA0) { buf[o++] = ' '; i += 2; continue; }
            if (c0 == 0xE2 && i + 2 < len && (uint8_t)buf[i + 1] == 0x80) {
                uint8_t c2 = (uint8_t)buf[i + 2];
                if ((c2 >= 0x80 && c2 <= 0x8A) || c2 == 0xAF) { buf[o++] = ' '; i += 3; continue; }
                if (c2 >= 0x8B && c2 <= 0x8F) { i += 3; continue; }
            }
            if (c0 == 0xEF && i + 2 < len && (uint8_t)buf[i + 1] == 0xBB && (uint8_t)buf[i + 2] == 0xBF) { i += 3; continue; }
            buf[o++] = buf[i++];
        }
        buf[o] = 0;
        len = o;
    }
    arena_used += len + 1;
    int t = nodes[parent].last;
    if (t >= 0 && nodes[t].tag == T_TEXT && nodes[t].text + nodes[t].tlen + 1 == buf) {   /* bitisik metni birlestir */
        memmove(nodes[t].text + nodes[t].tlen, buf, (size_t)len + 1);
        nodes[t].tlen += len;
        arena_used--;
        return;
    }
    int k = new_node(T_TEXT, parent);
    if (k < 0) return;
    nodes[k].text = buf;
    nodes[k].tlen = len;
}

static void set_classes(int n) {
    char v[512];
    if (node_attr(n, "id", v, sizeof v) && v[0]) { nodes[n].id = astr(v, (int)strlen(v)); nodes[n].idh = hashn(v, (int)strlen(v)); }
    if (node_attr(n, "class", v, sizeof v)) {
        for (char *p = v; *p && nodes[n].nch < 6;) {
            while (*p && sp(*p)) p++;
            char *s = p;
            while (*p && !sp(*p)) p++;
            if (p > s) nodes[n].ch[nodes[n].nch++] = hashn(s, (int)(p - s));
        }
    }
}

static void parse_into(const char *s, const char *e, int root);
static void html_parse(void) {
    nnodes = 0;
    html_node = new_node(T_html, -1);
    body_node = -1;
    page_title[0] = 0;
    parse_into(html, html + html_len, html_node);
    if (body_node < 0) body_node = html_node;
}

/* s..e araligini root altina ayristir (belge ya da innerHTML parcasi) */
static void parse_into(const char *s, const char *e, int root) {
    int stack[256], sd = 0;
    stack[sd++] = root;
    while (s < e) {
        if (*s != '<') {
            const char *t = s;
            while (s < e && *s != '<') s++;
            add_text(stack[sd - 1], t, (int)(s - t), false);
            continue;
        }
        if (s + 4 <= e && !memcmp(s, "<!--", 4)) {
            const char *x = s + 4;
            while (x + 3 <= e && memcmp(x, "-->", 3)) x++;
            s = x + 3 <= e ? x + 3 : e;
            continue;
        }
        if (s + 1 < e && (s[1] == '!' || s[1] == '?')) { while (s < e && *s != '>') s++; s++; continue; }
        bool end = s + 1 < e && s[1] == '/';
        const char *tag_lt = s;
        const char *ns = s + (end ? 2 : 1);
        if (ns >= e || !((*ns >= 'a' && *ns <= 'z') || (*ns >= 'A' && *ns <= 'Z'))) {
            add_text(stack[sd - 1], s, 1, false);
            s++;
            continue;
        }
        const char *ne = ns;
        while (ne < e && !sp(*ne) && *ne != '>' && *ne != '/') ne++;
        int tag = tag_lookup(ns, (int)(ne - ns));
        /* nitelikler: tirnaklara dikkat ederek '>' ara */
        const char *a = ne, *x = ne;
        char q = 0;
        while (x < e) {
            if (q) { if (*x == q) q = 0; }
            else if (*x == '"' || *x == '\'') q = *x;
            else if (*x == '>') break;
            x++;
        }
        bool selfclose = x > a && x[-1] == '/';
        const char *after = x < e ? x + 1 : e;
        if (end) {
            if (tag == T_br) new_node(T_br, stack[sd - 1]);
            else if (tag == T_p) {
                int f = -1;
                for (int i = sd - 1; i > 0; i--) if (nodes[stack[i]].tag == T_p) { f = i; break; }
                if (f > 0) sd = f;
            } else {
                for (int i = sd - 1; i > 0; i--) {
                    int t = nodes[stack[i]].tag;
                    if (t == tag) { sd = i; break; }
                    if ((t == T_table && tag != T_table) || ((t == T_td || t == T_th) && (tag == T_tr || tag == T_tbody))) {
                        if (tag == T_tr || tag == T_tbody || tag == T_thead || tag == T_tfoot) continue;
                        break;
                    }
                }
            }
            s = after;
            continue;
        }
        /* ortuk kapanislar */
        if (closes_p(tag)) while (sd > 1 && nodes[stack[sd - 1]].tag == T_p) sd--;
        if (tag == T_li) {
            for (int i = sd - 1; i > 0; i--) {
                int t = nodes[stack[i]].tag;
                if (t == T_li) { sd = i; break; }
                if (t == T_ul || t == T_ol || t == T_menu || t == T_div) break;
            }
        } else if (tag == T_dt || tag == T_dd) {
            for (int i = sd - 1; i > 0; i--) {
                int t = nodes[stack[i]].tag;
                if (t == T_dt || t == T_dd) { sd = i; break; }
                if (t == T_dl) break;
            }
        } else if (tag == T_tr || tag == T_td || tag == T_th || tag == T_tbody || tag == T_thead || tag == T_tfoot) {
            for (int i = sd - 1; i > 0; i--) {
                int t = nodes[stack[i]].tag;
                if (t == T_table) break;
                if ((tag == T_td || tag == T_th) && t == T_tr) break;
                if (tag == T_tr && (t == T_tbody || t == T_thead || t == T_tfoot)) break;
                if (t == T_td || t == T_th || t == T_tr || t == T_tbody || t == T_thead || t == T_tfoot) sd = i;
            }
        } else if (tag == T_option) {
            if (nodes[stack[sd - 1]].tag == T_option) sd--;
        } else if (tag == T_a) {
            for (int i = sd - 1; i > 0; i--) if (nodes[stack[i]].tag == T_a) { sd = i; break; }
        }
        if (tag == T_html) { nodes[html_node].attrs = a; nodes[html_node].alen = (int)(x - a); set_classes(html_node); s = after; continue; }
        if (tag == T_body && body_node >= 0) { s = after; continue; }
        int parent = stack[sd - 1];
        if (tag == T_body) parent = html_node;
        int n = new_node(tag, parent);
        if (n < 0) break;
        nodes[n].attrs = a;
        nodes[n].alen = (int)(x - a);
        set_classes(n);
        if (tag == T_body) { body_node = n; sd = 1; }
        s = after;
        /* ham metin ogeleri */
        if (tag == T_script || tag == T_style || tag == T_textarea || tag == T_title || tag == T_xmp || tag == T_svg || tag == T_math) {
            const char *close = s;
            int tl = (int)strlen(tag_names[tag]);
            while (close + tl + 2 <= e && !(close[0] == '<' && close[1] == '/' && ieqn(close + 2, tag_names[tag], tl))) close++;
            if (close + tl + 2 > e) close = e;
            if (tag == T_style || tag == T_script) add_text(n, s, (int)(close - s), true);
            else if (tag == T_textarea || tag == T_xmp) add_text(n, s, (int)(close - s), tag == T_xmp);
            else if (tag == T_title && !page_title[0]) {
                char tmp[512], raw[512];
                int k = (int)(close - s) < 500 ? (int)(close - s) : 500;
                memcpy(raw, s, (size_t)k);
                int dl = decode_text(raw, k, tmp);
                int o = 0;
                bool spc = false;
                for (int i = 0; i < dl && o < (int)sizeof page_title - 4; i++) {
                    if (sp(tmp[i])) { spc = o > 0; continue; }
                    if (spc) { page_title[o++] = ' '; spc = false; }
                    page_title[o++] = tmp[i];
                }
                page_title[o] = 0;
            }
            s = close;
            while (s < e && *s != '>') s++;
            if (s < e) s++;
            if (tag == T_svg) { nodes[n].text = (char *)tag_lt; nodes[n].tlen = (int)(s - tag_lt); }   /* satir ici SVG kaynagi */
            continue;
        }
        if (!is_void(tag) && !selfclose && sd < 255) stack[sd++] = n;
    }
}

/* ================================================================ CSS */
enum {
    CP_NONE, CP_DISPLAY, CP_COLOR, CP_BG, CP_BGCOLOR, CP_FS, CP_FW, CP_FSTYLE, CP_FFAM, CP_FONT, CP_ALIGN, CP_DECO,
    CP_MARGIN, CP_MT, CP_MR, CP_MB, CP_ML, CP_PADDING, CP_PT, CP_PR, CP_PB, CP_PL, CP_BORDER, CP_BT, CP_BR, CP_BB, CP_BL,
    CP_BWIDTH, CP_BCOLOR, CP_BSTYLE, CP_RADIUS, CP_WIDTH, CP_MAXW, CP_HEIGHT, CP_MINH, CP_WS, CP_LIST, CP_VIS, CP_TT,
    CP_FLOAT, CP_FLEXDIR, CP_VALIGN, CP_BCOLLAPSE, CP_POSITION, CP_OPACITY, CP_TOP, CP_LEFT, CP_CLIP, CP_VAR, CP_MASK,
    CP_TRANSFORM, CP_RIGHT, CP_GTC, CP_GCOL, CP_GAP, CP_CGAP, CP_RGAP, CP_GTEMPLATE, CP_GAREAS, CP_GAREA, CP_COUNT
};
static const char *const prop_names[CP_COUNT] = {
    "", "display", "color", "background", "background-color", "font-size", "font-weight", "font-style",
    "font-family", "font", "text-align", "text-decoration", "margin", "margin-top", "margin-right",
    "margin-bottom", "margin-left", "padding", "padding-top", "padding-right", "padding-bottom", "padding-left",
    "border", "border-top", "border-right", "border-bottom", "border-left", "border-width", "border-color",
    "border-style", "border-radius", "width", "max-width", "height", "min-height", "white-space",
    "list-style-type", "visibility", "text-transform", "float", "flex-direction", "vertical-align",
    "border-collapse", "position", "opacity", "top", "left", "clip", "", "", "transform", "right",
    "grid-template-columns", "grid-column", "gap", "column-gap", "row-gap",
    "grid-template", "grid-template-areas", "grid-area",
};

struct decl { uint8_t prop, imp; const char *v; int vl; uint32_t vh; };
struct compound { int16_t tag; uint8_t ncls, pseudo; uint32_t id, cls[4], attr, aval; };
struct sel { struct compound c[6]; uint8_t comb[6]; uint8_t n; int spec, d0, dn, order, next; };
static struct sel *sels;
static int nsels;
static struct decl *decls;
static int ndecls;
static int bucket_id[1024], bucket_cls[1024], bucket_tag[T_COUNT], bucket_any;
static struct nvar root_vars[2048];             /* html/:root degiskenleri (ozet tablo) */
static int var_node = -1;
#define PS_FIRST 1
#define PS_LAST  2
#define PS_LINK  4
#define PS_ROOT  8
#define PS_NEVER 16

static int prop_lookup(const char *s, int n) {
    for (int i = 1; i < CP_COUNT; i++) if (prop_names[i][0] && (int)strlen(prop_names[i]) == n && ieqn(prop_names[i], s, n)) return i;
    if (n >= 10 && ieqn(s, "list-style", 10)) return CP_LIST;
    if (n == 20 && ieqn(s, "text-decoration-line", 20)) return CP_DECO;
    if (n == 9 && ieqn(s, "clip-path", 9)) return CP_CLIP;
    if ((n == 10 && ieqn(s, "mask-image", 10)) || (n == 18 && ieqn(s, "-webkit-mask-image", 18)) || (n == 4 && ieqn(s, "mask", 4))) return CP_MASK;
    return CP_NONE;
}

/* bildirimler: "a:b; c:d !important"; --degiskenler secicisiyle birlikte saklanir */
static void parse_decls(const char *s, int n, int *d0, int *dn) {
    *d0 = ndecls;
    const char *e = s + n;
    while (s < e) {
        while (s < e && (sp(*s) || *s == ';')) s++;
        const char *ps = s;
        while (s < e && *s != ':' && *s != ';') s++;
        if (s >= e || *s != ':') { while (s < e && *s != ';') s++; continue; }
        const char *pe = s;
        while (pe > ps && sp(pe[-1])) pe--;
        s++;
        while (s < e && sp(*s)) s++;
        const char *vs = s;
        int depth = 0;
        while (s < e && (*s != ';' || depth)) { if (*s == '(') depth++; else if (*s == ')') depth--; s++; }
        const char *ve = s;
        while (ve > vs && sp(ve[-1])) ve--;
        bool imp = false;
        if (ve - vs >= 10 && ieqn(ve - 10, "!important", 10)) { imp = true; ve -= 10; while (ve > vs && sp(ve[-1])) ve--; }
        int pl = (int)(pe - ps);
        if (pl > 2 && ps[0] == '-' && ps[1] == '-') {
            const char *cp = astr(vs, (int)(ve - vs));          /* satir ici stil yigindadir: kopyala */
            if (cp && ndecls < MAX_DECL) decls[ndecls++] = (struct decl){CP_VAR, imp, cp, (int)(ve - vs), hashn(ps, pl)};
            continue;
        }
        int p = prop_lookup(ps, pl);
        if (!p || ndecls >= MAX_DECL) continue;
        decls[ndecls++] = (struct decl){(uint8_t)p, imp, vs, (int)(ve - vs), 0};
    }
    *dn = ndecls - *d0;
}

static const char *parse_ident(const char *s, const char *e) {
    while (s < e && ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
                     *s == '-' || *s == '_' || (uint8_t)*s >= 0x80 || *s == '\\')) {
        if (*s == '\\' && s + 1 < e) {
            s++;
            int k = 0;
            while (k < 6 && s < e && ((*s >= '0' && *s <= '9') || (lc(*s) >= 'a' && lc(*s) <= 'f'))) { s++; k++; }
            if (k) { if (s < e && *s == ' ') s++; continue; }
        }
        s++;
    }
    return s;
}

/* CSS tanimlayicisini kacislari cozerek ozetle: ".md\:hidden" -> "md:hidden", "\31 0" -> "10" */
static uint32_t ident_hash(const char *s, const char *e) {
    char buf[256];
    int o = 0;
    while (s < e && o < 250) {
        if (*s == '\\' && s + 1 < e) {
            s++;
            int hv = 0, k = 0;
            while (k < 6 && s < e && ((*s >= '0' && *s <= '9') || (lc(*s) >= 'a' && lc(*s) <= 'f'))) {
                hv = hv * 16 + (*s <= '9' ? *s - '0' : lc(*s) - 'a' + 10);
                s++; k++;
            }
            if (k) {                                    /* onaltilik kacis + istege bagli bosluk */
                o += utf8_encode((uint32_t)hv, buf + o);
                if (s < e && *s == ' ') s++;
            } else buf[o++] = *s++;
            continue;
        }
        buf[o++] = *s++;
    }
    return hashn(buf, o);
}

/* tek secici; desteklenmeyen bir parca varsa false */
static bool parse_selector(const char *s, const char *e, struct sel *out) {
    memset(out, 0, sizeof *out);
    int n = 0;
    uint8_t comb = 0;
    while (s < e) {
        while (s < e && sp(*s)) { s++; if (n && !comb) comb = 1; }
        if (s >= e) break;
        if (*s == '>') { comb = 2; s++; continue; }
        if (*s == '+' || *s == '~') return false;
        if (n >= 6) return false;
        struct compound *c = &out->c[n];
        memset(c, 0, sizeof *c);
        c->tag = -1;
        bool any = false;
        while (s < e && !sp(*s) && *s != '>' && *s != '+' && *s != '~') {
            if (*s == '*') { s++; any = true; continue; }
            if (*s == '#') { const char *t = parse_ident(s + 1, e); c->id = ident_hash(s + 1, t); out->spec += 10000; s = t; any = true; continue; }
            if (*s == '.') {
                const char *t = parse_ident(s + 1, e);
                if (c->ncls < 4) c->cls[c->ncls++] = ident_hash(s + 1, t);
                out->spec += 100; s = t; any = true; continue;
            }
            if (*s == '[') {
                const char *t = s + 1, *ae = parse_ident(t, e);
                char low[64];
                int kl = (int)(ae - t) < 63 ? (int)(ae - t) : 63;
                for (int i = 0; i < kl; i++) low[i] = lc(t[i]);
                c->attr = hashn(low, kl);
                t = ae;
                while (t < e && sp(*t)) t++;
                if (t < e && *t == '=') {
                    t++;
                    while (t < e && sp(*t)) t++;
                    char q = (*t == '"' || *t == '\'') ? *t++ : 0;
                    const char *vs = t;
                    while (t < e && (q ? *t != q : *t != ']')) t++;
                    c->aval = hashn(vs, (int)(t - vs));
                    if (q && t < e) t++;
                    while (t < e && *t != ']') t++;
                } else if (t < e && *t != ']') return false;      /* ^= *= ~= ... */
                s = t < e ? t + 1 : e;
                out->spec += 100;
                any = true;
                continue;
            }
            if (*s == ':') {
                bool el = s + 1 < e && s[1] == ':';
                const char *t = parse_ident(s + (el ? 2 : 1), e);
                int k = (int)(t - s);
                if (el) return false;                                /* ::before ... */
                if (k == 4 && ieqn(s, ":not", 4) && t < e && *t == '(') {  /* :not(:focus) gibi: her zaman dogru */
                    const char *q = t + 1;
                    while (q < e && *q != ')') q++;
                    int il = (int)(q - t - 1);
                    if (il > 1 && t[1] == ':' && !memchr(t + 1, ' ', (size_t)il) &&
                        (istarts(t + 1, ":focus") || istarts(t + 1, ":hover") || istarts(t + 1, ":active") || istarts(t + 1, ":target"))) {
                        s = q + 1;
                        out->spec += 100;
                        any = true;
                        continue;
                    }
                    return false;
                }
                if (k == 12 && ieqn(s, ":first-child", 12)) c->pseudo |= PS_FIRST;
                else if (k == 11 && ieqn(s, ":last-child", 11)) c->pseudo |= PS_LAST;
                else if (k == 5 && ieqn(s, ":link", 5)) c->pseudo |= PS_LINK;
                else if (k == 5 && ieqn(s, ":root", 5)) c->pseudo |= PS_ROOT;
                else if (t < e && *t == '(') return false;
                else c->pseudo |= PS_NEVER;                         /* :hover :focus :visited ... */
                out->spec += 100;
                s = t;
                any = true;
                continue;
            }
            const char *t = parse_ident(s, e);
            if (t == s) return false;
            c->tag = (int16_t)tag_lookup(s, (int)(t - s));
            out->spec += 1;
            s = t;
            any = true;
        }
        if (!any) return false;
        if (n) out->comb[n] = comb ? comb : 1;
        n++;
        comb = 0;
    }
    out->n = (uint8_t)n;
    return n > 0;
}

static void index_sel(int i) {
    struct compound *c = &sels[i].c[sels[i].n - 1];
    int *head;
    if (c->id) head = &bucket_id[c->id & 1023];
    else if (c->ncls) head = &bucket_cls[c->cls[0] & 1023];
    else if (c->tag >= 0) head = &bucket_tag[c->tag];
    else head = &bucket_any;
    sels[i].next = *head;
    *head = i;
}

/* @media sorgusu: genislik kosullari pencere genisligiyle degerlendirilir */
static bool media_ok(const char *s, const char *e) {
    char q[256];
    int k = (int)(e - s) < 255 ? (int)(e - s) : 255;
    for (int i = 0; i < k; i++) q[i] = lc(s[i]);
    q[k] = 0;
    if (strstr(q, "print") && !strstr(q, "screen")) return false;
    if (strstr(q, "prefers-color-scheme: dark") || strstr(q, "prefers-color-scheme:dark")) return false;
    if (strstr(q, "prefers-reduced-motion") || strstr(q, "hover: none") || strstr(q, "pointer: coarse")) return false;
    const char *m;
    if ((m = strstr(q, "max-width"))) { m = strchr(m, ':'); if (m && atoi(m + 1) && view_w > atoi(m + 1)) return false; }
    if ((m = strstr(q, "min-width"))) { m = strchr(m, ':'); if (m && view_w < atoi(m + 1)) return false; }
    return !strstr(q, "not all");
}

static int css_order;

static void parse_css(const char *s, int n) {
    const char *e = s + n;
    while (s < e) {
        while (s < e && sp(*s)) s++;
        if (s + 1 < e && s[0] == '/' && s[1] == '*') {
            s += 2;
            while (s + 1 < e && !(s[0] == '*' && s[1] == '/')) s++;
            s += 2;
            continue;
        }
        if (s >= e) break;
        if (*s == '<' || (*s == '-' && s + 2 < e && s[1] == '-' && s[2] == '>')) { while (s < e && *s != '>') s++; if (s < e) s++; continue; }
        if (*s == '}') { s++; continue; }
        if (*s == '@') {
            const char *ks = s;
            while (s < e && *s != '{' && *s != ';') s++;
            if (s >= e) break;
            if (*s == ';') { s++; continue; }                            /* @import, @charset */
            const char *body = s + 1;
            int depth = 1;
            const char *x = body;
            while (x < e && depth) {
                if (*x == '/' && x + 1 < e && x[1] == '*') { x += 2; while (x + 1 < e && !(x[0] == '*' && x[1] == '/')) x++; x += 2; continue; }
                if (*x == '{') depth++;
                else if (*x == '}') depth--;
                x++;
            }
            if ((istarts(ks, "@media") && media_ok(ks + 6, s)) || istarts(ks, "@supports") || istarts(ks, "@layer"))
                parse_css(body, (int)(x - 1 - body));
            s = x;
            continue;
        }
        const char *ss = s;
        while (s < e && *s != '{') s++;
        if (s >= e) break;
        const char *se = s;
        const char *db = s + 1;
        const char *x = db;
        while (x < e && *x != '}') x++;
        int d0, dn;
        parse_decls(db, (int)(x - db), &d0, &dn);
        s = x < e ? x + 1 : e;
        if (!dn) continue;
        const char *p = ss;                                             /* virgulle ayrilmis secici listesi */
        while (p < se) {
            const char *q = p;
            int depth = 0;
            while (q < se && (*q != ',' || depth)) { if (*q == '(') depth++; else if (*q == ')') depth--; q++; }
            if (nsels < MAX_SEL && parse_selector(p, q, &sels[nsels])) {
                sels[nsels].d0 = d0;
                sels[nsels].dn = dn;
                sels[nsels].order = css_order++;
                index_sel(nsels);
                nsels++;
            }
            p = q + 1;
        }
    }
}

static bool has_class(int n, uint32_t h) {
    for (int i = 0; i < nodes[n].nch; i++) if (nodes[n].ch[i] == h) return true;
    return false;
}

static bool attr_match(int n, uint32_t name, uint32_t val) {
    const char *a = nodes[n].attrs, *e = a ? a + nodes[n].alen : 0;
    if (!a) return false;
    while (a < e) {
        while (a < e && (sp(*a) || *a == '/')) a++;
        const char *ns = a;
        while (a < e && !sp(*a) && *a != '=' && *a != '>' && *a != '/') a++;
        char low[64];
        int kl = (int)(a - ns) < 63 ? (int)(a - ns) : 63;
        for (int i = 0; i < kl; i++) low[i] = lc(ns[i]);
        uint32_t h = hashn(low, kl);
        const char *vs = "";
        int vl = 0;
        while (a < e && sp(*a)) a++;
        if (a < e && *a == '=') {
            a++;
            while (a < e && sp(*a)) a++;
            if (a < e && (*a == '"' || *a == '\'')) { char q = *a++; vs = a; while (a < e && *a != q) a++; vl = (int)(a - vs); if (a < e) a++; }
            else { vs = a; while (a < e && !sp(*a) && *a != '>') a++; vl = (int)(a - vs); }
        }
        if (h == name) return !val || hashn(vs, vl) == val;
        if (a == ns) a++;
    }
    return false;
}

static bool match_compound(const struct compound *c, int n) {
    struct node *d = &nodes[n];
    if (d->tag == T_TEXT) return false;
    if (c->pseudo & PS_NEVER) return false;
    if (c->tag >= 0 && c->tag != d->tag) return false;
    if (c->id && c->id != d->idh) return false;
    for (int i = 0; i < c->ncls; i++) if (!has_class(n, c->cls[i])) return false;
    if ((c->pseudo & PS_ROOT) && n != html_node) return false;
    if ((c->pseudo & PS_LINK) && !(d->tag == T_a && node_attr(n, "href", 0, 0))) return false;
    if ((c->pseudo & PS_FIRST) && d->prev_el >= 0) return false;
    if (c->pseudo & PS_LAST)
        for (int k = d->next; k >= 0; k = nodes[k].next) if (nodes[k].tag != T_TEXT) return false;
    if (c->attr && !attr_match(n, c->attr, c->aval)) return false;
    return true;
}

static bool match_sel(const struct sel *s, int ci, int n) {
    if (!match_compound(&s->c[ci], n)) return false;
    if (ci == 0) return true;
    if (s->comb[ci] == 2) return nodes[n].parent >= 0 && match_sel(s, ci - 1, nodes[n].parent);
    for (int p = nodes[n].parent; p >= 0; p = nodes[p].parent)
        if (match_sel(s, ci - 1, p)) return true;
    return false;
}

/* ================================================================ deger ayristirma */
static const struct { const char *n; uint32_t c; } named_colors[] = {
    {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000}, {"blue", 0x0000FF},
    {"yellow", 0xFFFF00}, {"orange", 0xFFA500}, {"purple", 0x800080}, {"gray", 0x808080}, {"grey", 0x808080},
    {"silver", 0xC0C0C0}, {"maroon", 0x800000}, {"navy", 0x000080}, {"teal", 0x008080}, {"olive", 0x808000},
    {"lime", 0x00FF00}, {"aqua", 0x00FFFF}, {"cyan", 0x00FFFF}, {"fuchsia", 0xFF00FF}, {"magenta", 0xFF00FF},
    {"darkgray", 0xA9A9A9}, {"darkgrey", 0xA9A9A9}, {"lightgray", 0xD3D3D3}, {"lightgrey", 0xD3D3D3},
    {"whitesmoke", 0xF5F5F5}, {"gainsboro", 0xDCDCDC}, {"darkblue", 0x00008B}, {"darkred", 0x8B0000},
    {"crimson", 0xDC143C}, {"gold", 0xFFD700}, {"pink", 0xFFC0CB}, {"brown", 0xA52A2A}, {"beige", 0xF5F5DC},
    {"ivory", 0xFFFFF0}, {"lightblue", 0xADD8E6}, {"steelblue", 0x4682B4}, {"royalblue", 0x4169E1},
    {"dodgerblue", 0x1E90FF}, {"skyblue", 0x87CEEB}, {"tomato", 0xFF6347}, {"coral", 0xFF7F50},
    {"salmon", 0xFA8072}, {"khaki", 0xF0E68C}, {"indigo", 0x4B0082}, {"violet", 0xEE82EE}, {"orchid", 0xDA70D6},
    {"tan", 0xD2B48C}, {"chocolate", 0xD2691E}, {"sienna", 0xA0522D}, {"darkgreen", 0x006400},
    {"forestgreen", 0x228B22}, {"seagreen", 0x2E8B57}, {"slategray", 0x708090}, {"dimgray", 0x696969},
    {"lightyellow", 0xFFFFE0}, {"aliceblue", 0xF0F8FF}, {"ghostwhite", 0xF8F8FF}, {"honeydew", 0xF0FFF0},
    {"azure", 0xF0FFFF}, {"snow", 0xFFFAFA}, {"linen", 0xFAF0E6}, {"lavender", 0xE6E6FA}, {"wheat", 0xF5DEB3},
    {"darkorange", 0xFF8C00}, {"firebrick", 0xB22222}, {"midnightblue", 0x191970}, {"lightgreen", 0x90EE90},
    {"darkslategray", 0x2F4F4F}, {"lightcyan", 0xE0FFFF}, {"mintcream", 0xF5FFFA}, {"oldlace", 0xFDF5E6},
    {"cornsilk", 0xFFF8DC}, {"seashell", 0xFFF5EE}, {"floralwhite", 0xFFFAF0}, {"lemonchiffon", 0xFFFACD},
};

static int num_milli(const char *s, int n, int *used) {      /* sayi x 1000 */
    int i = 0;
    bool neg = false;
    if (i < n && (s[i] == '-' || s[i] == '+')) { neg = s[i] == '-'; i++; }
    long v = 0;
    int frac = 0, fd = 0;
    bool any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); i++; any = true; if (v > 1000000) v = 1000000; }
    if (i < n && s[i] == '.') {
        i++;
        while (i < n && s[i] >= '0' && s[i] <= '9') { if (fd < 3) { frac = frac * 10 + (s[i] - '0'); fd++; } i++; any = true; }
    }
    while (fd < 3) { frac *= 10; fd++; }
    *used = any ? i : 0;
    long r = v * 1000 + frac;
    return (int)(neg ? -r : r);
}

static bool parse_color(const char *s, int n, uint32_t *out) {
    while (n && sp(*s)) { s++; n--; }
    while (n && sp(s[n - 1])) n--;
    if (!n) return false;
    if (*s == '#') {
        uint32_t v = 0;
        int k = 0;
        for (int i = 1; i < n; i++) {
            char c = lc(s[i]);
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) break;
            v = v << 4 | (uint32_t)d;
            k++;
        }
        if (k == 3 || k == 4) {
            if (k == 4) { if ((v & 15) < 4) { *out = 0; return true; } v >>= 4; }
            uint32_t r = v >> 8 & 15, g = v >> 4 & 15, b = v & 15;
            *out = 0xFF000000 | (r * 17) << 16 | (g * 17) << 8 | b * 17;
            return true;
        }
        if (k == 6) { *out = 0xFF000000 | v; return true; }
        if (k == 8) { uint32_t a = v & 255; *out = (a << 24) | v >> 8; return true; }
        return false;
    }
    if (ieqn(s, "rgb", 3) || ieqn(s, "hsl", 3)) {
        bool hsl = ieqn(s, "hsl", 3);
        const char *p = s, *e = s + n;
        while (p < e && *p != '(') p++;
        int v[4] = {0, 0, 0, 1000}, k = 0;
        while (p < e && k < 4) {
            while (p < e && (sp(*p) || *p == '(' || *p == ',' || *p == '/')) p++;
            int used;
            int x = num_milli(p, (int)(e - p), &used);
            if (!used) break;
            p += used;
            bool pct = p < e && *p == '%';
            if (pct) p++;
            while (p < e && *p >= 'a' && *p <= 'z') p++;               /* deg */
            if (k == 3) v[k] = pct ? x / 100 : x;
            else if (hsl) v[k] = x / 1000;
            else v[k] = pct ? x * 255 / 100000 : x / 1000;
            k++;
        }
        if (k < 3) return false;
        int r, g, b;
        if (hsl) {
            int h = ((v[0] % 360) + 360) % 360, sat = v[1], l = v[2];
            int c = (100 - (2 * l - 100 < 0 ? 100 - 2 * l : 2 * l - 100)) * sat / 100;
            int hp = h / 60, xm = c * (60 - ((h % 120) - 60 < 0 ? 60 - (h % 120) : (h % 120) - 60)) / 60;
            int m = l - c / 2;
            int rr = 0, gg = 0, bb = 0;
            switch (hp) { case 0: rr = c; gg = xm; break; case 1: rr = xm; gg = c; break; case 2: gg = c; bb = xm; break;
                          case 3: gg = xm; bb = c; break; case 4: rr = xm; bb = c; break; default: rr = c; bb = xm; }
            r = (rr + m) * 255 / 100; g = (gg + m) * 255 / 100; b = (bb + m) * 255 / 100;
        } else { r = v[0]; g = v[1]; b = v[2]; }
        int a = v[3] * 255 / 1000;
        if (a <= 0) { *out = 0; return true; }
        r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
        *out = (uint32_t)(a > 255 ? 255 : a) << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        return true;
    }
    if (n == 11 && ieqn(s, "transparent", 11)) { *out = 0; return true; }
    for (unsigned i = 0; i < sizeof named_colors / sizeof named_colors[0]; i++)
        if ((int)strlen(named_colors[i].n) == n && ieqn(s, named_colors[i].n, n)) { *out = 0xFF000000 | named_colors[i].c; return true; }
    return false;
}

enum { LEN_BAD, LEN_PX, LEN_PCT, LEN_AUTO };
static int parse_len(const char *s, int n, int fs, int *out) {
    while (n && sp(*s)) { s++; n--; }
    if (n >= 4 && ieqn(s, "auto", 4)) return LEN_AUTO;
    int used;
    int v = num_milli(s, n, &used);
    if (!used) return LEN_BAD;
    const char *u = s + used;
    int ul = n - used;
    if (ul >= 1 && *u == '%') { *out = v / 1000; return LEN_PCT; }
    if (ul >= 3 && ieqn(u, "rem", 3)) { *out = v * 16 / 1000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "em", 2)) { *out = v * fs / 1000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "ex", 2)) { *out = v * fs / 2000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "ch", 2)) { *out = v * fs / 2000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "pt", 2)) { *out = v * 4 / 3000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "vw", 2)) { *out = v * view_w / 100000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "vh", 2)) { *out = v * 600 / 100000; return LEN_PX; }
    if (ul >= 2 && ieqn(u, "px", 2)) { *out = v / 1000; return LEN_PX; }
    if (ul == 0 || sp(*u)) { *out = v / 1000; return LEN_PX; }      /* birimsiz (0 ya da nitelik) */
    return LEN_BAD;
}

static int tokens(const char *s, int n, const char **tk, int *tl, int max) {
    int k = 0;
    const char *e = s + n;
    while (s < e && k < max) {
        while (s < e && (sp(*s) || *s == ',')) s++;
        if (s >= e) break;
        const char *t = s;
        int depth = 0;
        while (s < e && (depth || (!sp(*s) && *s != ','))) { if (*s == '(') depth++; else if (*s == ')') depth--; s++; }
        tk[k] = t;
        tl[k] = (int)(s - t);
        k++;
    }
    return k;
}

static void set_box4(int16_t *dst, const char *v, int n, int fs, bool margin) {
    const char *tk[4];
    int tl[4];
    int k = tokens(v, n, tk, tl, 4);
    int val[4];
    for (int i = 0; i < k; i++) {
        int x = 0;
        int r = parse_len(tk[i], tl[i], fs, &x);
        if (r == LEN_AUTO && margin) val[i] = AUTO;
        else if (r == LEN_PX) val[i] = x;
        else if (r == LEN_PCT) val[i] = x * view_w / 200;            /* kaba: kapsayicinin % */
        else val[i] = 0;
    }
    if (k == 1) { dst[0] = dst[1] = dst[2] = dst[3] = (int16_t)val[0]; }
    else if (k == 2) { dst[0] = dst[2] = (int16_t)val[0]; dst[1] = dst[3] = (int16_t)val[1]; }
    else if (k == 3) { dst[0] = (int16_t)val[0]; dst[1] = dst[3] = (int16_t)val[1]; dst[2] = (int16_t)val[2]; }
    else if (k == 4) for (int i = 0; i < 4; i++) dst[i] = (int16_t)val[i];
}

static void set_border(struct style *st, int side, const char *v, int n) {
    const char *tk[4];
    int tl[4];
    int k = tokens(v, n, tk, tl, 4);
    int w = -1;
    bool none = false;
    for (int i = 0; i < k; i++) {
        int x;
        uint32_t c;
        if ((tl[i] == 4 && ieqn(tk[i], "none", 4)) || (tl[i] == 6 && ieqn(tk[i], "hidden", 6))) none = true;
        else if (tl[i] == 4 && ieqn(tk[i], "thin", 4)) w = 1;
        else if (tl[i] == 6 && ieqn(tk[i], "medium", 6)) w = 3;
        else if (tl[i] == 5 && ieqn(tk[i], "thick", 5)) w = 5;
        else if (parse_len(tk[i], tl[i], st->fs, &x) == LEN_PX) w = x;
        else if (parse_color(tk[i], tl[i], &c)) st->bcolor = c;
        else if (w < 0) w = 3;                                      /* solid/dashed... */
    }
    if (none || !k) w = 0;
    if (w < 0) w = 0;
    if (w > 20) w = 20;
    if (side < 0) for (int i = 0; i < 4; i++) st->b[i] = (int16_t)w;
    else st->b[side] = (int16_t)w;
}

static int font_size_of(const char *v, int n, int parent_fs) {
    static const struct { const char *k; int px; } kw[] = {
        {"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16}, {"large", 18}, {"x-large", 24},
        {"xx-large", 32}, {"xxx-large", 40}, {"smaller", -1}, {"larger", -2},
    };
    for (unsigned i = 0; i < sizeof kw / sizeof kw[0]; i++)
        if ((int)strlen(kw[i].k) == n && ieqn(v, kw[i].k, n))
            return kw[i].px == -1 ? parent_fs * 5 / 6 : kw[i].px == -2 ? parent_fs * 6 / 5 : kw[i].px;
    int x;
    int r = parse_len(v, n, parent_fs, &x);
    if (r == LEN_PX) return x;
    if (r == LEN_PCT) return parent_fs * x / 100;
    if (n > 5 && ieqn(v, "clamp", 5)) {                                 /* clamp(min, val, max): ilk */
        const char *tk[3]; int tl[3];
        const char *p = v;
        while (p < v + n && *p != '(') p++;
        if (tokens(p + 1, (int)(v + n - p - 2), tk, tl, 3) == 3 && parse_len(tk[0], tl[0], parent_fs, &x) == LEN_PX) return x;
    }
    return parent_fs;
}

/* var(--x, yedek): once oge ve ataları, sonra :root tablosu */
static int subst_depth;
static int subst_vars(const char *v, int n, char *out, int max) {
    int o = 0;
    if (subst_depth > 6) { out[0] = 0; return 0; }   /* dongusel tanim */
    for (int i = 0; i < n && o < max - 1;) {
        if (i + 4 < n && ieqn(v + i, "var(", 4)) {
            int j = i + 4;
            while (j < n && sp(v[j])) j++;
            int ns = j;
            while (j < n && v[j] != ',' && v[j] != ')' && !sp(v[j])) j++;
            uint32_t h = hashn(v + ns, j - ns);
            int depth = 1, fb = -1, k = j;
            while (k < n && depth) {
                if (v[k] == '(') depth++;
                else if (v[k] == ')') depth--;
                else if (v[k] == ',' && depth == 1 && fb < 0) fb = k + 1;
                if (depth) k++;
            }
            const char *rv = 0;
            int rl = 0;
            for (int p = var_node; p >= 0 && !rv; p = nodes[p].parent)
                for (int q = nodes[p].nv - 1; q >= 0; q--) if (nodes[p].vars[q].h == h) { rv = nodes[p].vars[q].v; rl = nodes[p].vars[q].vl; break; }
            if (!rv)
                for (int q = (int)(h & 2047), t = 0; t < 2048 && root_vars[q].h; q = (q + 1) & 2047, t++)
                    if (root_vars[q].h == h) { rv = root_vars[q].v; rl = root_vars[q].vl; break; }
            if (!rv && fb >= 0) { rv = v + fb; rl = k - fb; }
            if (rv) {
                char tmp[256];
                int tlen = rl < 255 ? rl : 255;
                if (memchr(rv, '(', (size_t)tlen) && strstr(rv, "var(") && strstr(rv, "var(") < rv + tlen) {
                    char in[256];
                    memcpy(in, rv, (size_t)tlen);
                    in[tlen] = 0;
                    subst_depth++;
                    tlen = subst_vars(in, tlen, tmp, sizeof tmp);
                    subst_depth--;
                } else memcpy(tmp, rv, (size_t)tlen);
                for (int q = 0; q < tlen && o < max - 1; q++) out[o++] = tmp[q];
            }
            i = k + 1;
            continue;
        }
        out[o++] = v[i++];
    }
    out[o] = 0;
    return o;
}

static void apply_decl(struct style *st, const struct style *ps, int prop, const char *v0, int n0) {
    char vb[512];
    const char *v = v0;
    int n = n0;
    if (n0 > 4) {
        bool hasvar = false;
        for (int i = 0; i + 4 <= n0 && !hasvar; i++) hasvar = v0[i] == 'v' && ieqn(v0 + i, "var(", 4);
        if (hasvar) { n = subst_vars(v0, n0 < 500 ? n0 : 500, vb, sizeof vb); v = vb; }
    }
    while (n && sp(*v)) { v++; n--; }
    while (n && sp(v[n - 1])) n--;
    if (!n) return;
    if (n == 7 && ieqn(v, "inherit", 7)) {
        switch (prop) {
        case CP_COLOR: st->color = ps->color; break;
        case CP_BG: case CP_BGCOLOR: st->bg = ps->bg; break;
        case CP_FS: st->fs = ps->fs; break;
        default: break;
        }
        return;
    }
    if ((n == 7 && ieqn(v, "initial", 7)) || (n == 5 && ieqn(v, "unset", 5)) || (n == 6 && ieqn(v, "revert", 6))) return;
    int x;
    uint32_t c;
    switch (prop) {
    case CP_DISPLAY:
        if (ieqn(v, "none", 4)) st->display = D_NONE;
        else if (n >= 12 && ieqn(v, "inline-block", 12)) st->display = D_IBLOCK;
        else if (n >= 11 && (ieqn(v, "inline-flex", 11) || ieqn(v, "inline-grid", 11))) st->display = D_IBLOCK;
        else if (n >= 12 && ieqn(v, "inline-table", 12)) st->display = D_IBLOCK;
        else if (ieqn(v, "inline", 6)) st->display = D_INLINE;
        else if (ieqn(v, "block", 5) || ieqn(v, "flow-root", 9)) st->display = D_BLOCK;
        else if (ieqn(v, "list-item", 9)) st->display = D_LIST;
        else if (n == 9 && ieqn(v, "table-row", 9)) st->display = D_ROW;
        else if (n == 10 && ieqn(v, "table-cell", 10)) st->display = D_CELL;
        else if (n > 5 && ieqn(v, "table-", 6)) st->display = D_RGROUP;
        else if (ieqn(v, "table", 5)) st->display = D_TABLE;
        else if (ieqn(v, "flex", 4)) st->display = D_FLEX;
        else if (ieqn(v, "grid", 4)) { st->display = D_BLOCK; st->grid = 1; }
        else if (ieqn(v, "contents", 8)) st->display = D_CONTENTS;
        break;
    case CP_COLOR: if (parse_color(v, n, &c)) st->color = c ? c : st->color; break;
    case CP_BGCOLOR: if (parse_color(v, n, &c)) st->bg = c; break;
    case CP_BG: {
        const char *tk[8]; int tl[8];
        int k = tokens(v, n, tk, tl, 8);
        if (k == 1 && tl[0] == 4 && ieqn(tk[0], "none", 4)) { st->bg = 0; break; }
        for (int i = 0; i < k; i++) if (parse_color(tk[i], tl[i], &c)) st->bg = c;
        break;
    }
    case CP_FS: st->fs = (int16_t)font_size_of(v, n, ps->fs); if (st->fs < 6) st->fs = 6; if (st->fs > 96) st->fs = 96; break;
    case CP_FW:
        if (ieqn(v, "bold", 4)) st->bold = 1;
        else if (ieqn(v, "normal", 6) || ieqn(v, "lighter", 7)) st->bold = 0;
        else { int u; int w = num_milli(v, n, &u) / 1000; if (u) st->bold = w >= 600; }
        break;
    case CP_FSTYLE: st->italic = ieqn(v, "italic", 6) || ieqn(v, "oblique", 7); break;
    case CP_FFAM: {
        char low[128];
        int k = n < 127 ? n : 127;
        for (int i = 0; i < k; i++) low[i] = lc(v[i]);
        low[k] = 0;
        st->mono = strstr(low, "mono") || strstr(low, "courier") || strstr(low, "consol") || strstr(low, "menlo");
        break;
    }
    case CP_FONT: {
        const char *tk[8]; int tl[8];
        int k = tokens(v, n, tk, tl, 8);
        for (int i = 0; i < k; i++) {
            if (ieqn(tk[i], "bold", 4) || (tk[i][0] >= '6' && tk[i][0] <= '9' && tl[i] == 3)) st->bold = 1;
            else if (ieqn(tk[i], "italic", 6)) st->italic = 1;
            else if ((tk[i][0] >= '0' && tk[i][0] <= '9') || tk[i][0] == '.') {
                int sl = 0;
                while (sl < tl[i] && tk[i][sl] != '/') sl++;
                st->fs = (int16_t)font_size_of(tk[i], sl, ps->fs);
                for (int j = i + 1; j < k; j++) {
                    char low[64]; int q = tl[j] < 63 ? tl[j] : 63;
                    for (int z = 0; z < q; z++) low[z] = lc(tk[j][z]);
                    low[q] = 0;
                    if (strstr(low, "mono") || strstr(low, "courier")) st->mono = 1;
                }
                break;
            }
        }
        break;
    }
    case CP_ALIGN:
        if (ieqn(v, "center", 6) || ieqn(v, "-webkit-center", 14)) st->align = A_CENTER;
        else if (ieqn(v, "right", 5) || ieqn(v, "end", 3)) st->align = A_RIGHT;
        else st->align = A_LEFT;
        break;
    case CP_DECO: {
        char low[96];
        int k = n < 95 ? n : 95;
        for (int i = 0; i < k; i++) low[i] = lc(v[i]);
        low[k] = 0;
        if (strstr(low, "none")) st->deco = 0;
        if (strstr(low, "underline")) st->deco |= DECO_UNDER;
        if (strstr(low, "line-through")) st->deco |= DECO_STRIKE;
        break;
    }
    case CP_MARGIN: set_box4(st->m, v, n, st->fs, true); break;
    case CP_PADDING: set_box4(st->p, v, n, st->fs, false); for (int i = 0; i < 4; i++) if (st->p[i] < 0) st->p[i] = 0; break;
    case CP_MT: case CP_MR: case CP_MB: case CP_ML: {
        int r = parse_len(v, n, st->fs, &x);
        st->m[prop - CP_MT] = (int16_t)(r == LEN_AUTO ? AUTO : r == LEN_PX ? x : r == LEN_PCT ? x * view_w / 200 : 0);
        break;
    }
    case CP_PT: case CP_PR: case CP_PB: case CP_PL: {
        int r = parse_len(v, n, st->fs, &x);
        st->p[prop - CP_PT] = (int16_t)(r == LEN_PX && x > 0 ? x : r == LEN_PCT ? x * view_w / 200 : 0);
        break;
    }
    case CP_BORDER: set_border(st, -1, v, n); break;
    case CP_BT: case CP_BR: case CP_BB: case CP_BL: set_border(st, prop - CP_BT, v, n); break;
    case CP_BWIDTH: set_box4(st->b, v, n, st->fs, false); break;
    case CP_BCOLOR: if (parse_color(v, n, &c)) st->bcolor = c; break;
    case CP_BSTYLE: if (ieqn(v, "none", 4) || ieqn(v, "hidden", 6)) for (int i = 0; i < 4; i++) st->b[i] = 0; break;
    case CP_RADIUS: if (parse_len(v, n, st->fs, &x) == LEN_PX) st->radius = (int16_t)(x > 40 ? 40 : x); break;
    case CP_WIDTH: {
        int r = parse_len(v, n, st->fs, &x);
        if (r == LEN_PX) { st->width = (int16_t)x; st->wpct = 0; }
        else if (r == LEN_PCT) { st->width = (int16_t)x; st->wpct = 1; }
        else if (r == LEN_AUTO) st->width = -1;
        break;
    }
    case CP_MAXW: {
        int r = parse_len(v, n, st->fs, &x);
        if (r == LEN_PX) { st->maxw = (int16_t)x; st->mwpct = 0; }
        else if (r == LEN_PCT) { st->maxw = (int16_t)x; st->mwpct = 1; }
        else if (n == 4 && ieqn(v, "none", 4)) st->maxw = -1;
        break;
    }
    case CP_HEIGHT: case CP_MINH:
        if (parse_len(v, n, st->fs, &x) == LEN_PX) st->height = (int16_t)(x > 4000 ? 4000 : x);
        break;
    case CP_WS:
        if (ieqn(v, "pre", 3)) st->ws = ieqn(v, "pre-line", 8) ? WS_NORMAL : WS_PRE;
        else if (ieqn(v, "nowrap", 6)) st->ws = WS_NOWRAP;
        else st->ws = WS_NORMAL;
        break;
    case CP_LIST: {
        const char *tk[4]; int tl[4];
        int k = tokens(v, n, tk, tl, 4);
        for (int i = 0; i < k; i++) {
            if (ieqn(tk[i], "none", 4)) st->list = L_NONE;
            else if (ieqn(tk[i], "decimal", 7)) st->list = L_DECIMAL;
            else if (ieqn(tk[i], "disc", 4)) st->list = L_DISC;
            else if (ieqn(tk[i], "circle", 6)) st->list = L_CIRCLE;
            else if (ieqn(tk[i], "square", 6)) st->list = L_SQUARE;
            else if (ieqn(tk[i], "lower-alpha", 11) || ieqn(tk[i], "lower-latin", 11)) st->list = L_ALPHA;
        }
        break;
    }
    case CP_VIS: st->hidden = ieqn(v, "hidden", 6) || ieqn(v, "collapse", 8); break;
    case CP_TT: st->upper = ieqn(v, "uppercase", 9); break;
    case CP_FLOAT: st->floating = ieqn(v, "left", 4) ? 1 : ieqn(v, "right", 5) ? 2 : 0; break;
    case CP_FLEXDIR: st->flexcol = ieqn(v, "column", 6); break;
    case CP_VALIGN: st->valign_top = ieqn(v, "top", 3) || ieqn(v, "baseline", 8); break;
    case CP_BCOLLAPSE: st->collapse = ieqn(v, "collapse", 8); break;
    case CP_POSITION: st->pos_abs = ieqn(v, "absolute", 8) ? 1 : ieqn(v, "fixed", 5) ? 2 : 0; break;
    case CP_OPACITY: { int u; int o = num_milli(v, n, &u); if (u && o < 100) st->hidden = 1; break; }
    case CP_TOP: case CP_LEFT: case CP_RIGHT: {
        int r = parse_len(v, n, st->fs, &x);
        if ((r == LEN_PX && x <= -100) || (r == LEN_PCT && x <= -50)) st->offscreen = 1;
        break;
    }
    case CP_TRANSFORM: {                                    /* translateX(-100%), scale(0): ekran disi / sifir boyut */
        char low[96];
        int k = n < 95 ? n : 95;
        for (int i = 0; i < k; i++) low[i] = lc(v[i]);
        low[k] = 0;
        const char *t = strstr(low, "translate");
        if (t) { t = strchr(t, '('); if (t && (strstr(t, "(-100%") || strstr(t, "(100%") || strstr(t, "(0,-100%") || strstr(t, "(0, -100%") || strstr(t, "(0px,-100%"))) st->offscreen = 1; }
        if (strstr(low, "scale(0)") || strstr(low, "scalex(0)") || strstr(low, "scaley(0)")) st->offscreen = 1;
        break;
    }
    case CP_CLIP:
        if (istr(v, "rect(") ? (istr(v, "rect(0") || istr(v, "rect(1px")) : (istr(v, "inset(50%") != 0)) st->clipped = 1;
        break;
    case CP_MASK: if (!(n == 4 && ieqn(v, "none", 4))) st->masked = 1; break;
    case CP_GTC: {                                          /* grid-template-columns */
        st->gcols = 0;
        const char *tk[16]; int tl[16];
        int k = tokens(v, n, tk, tl, 16);
        for (int i = 0; i < k && st->gcols < 8; i++) {
            const char *t = tk[i]; int L = tl[i];
            int reps = 1;
            if (L > 7 && ieqn(t, "repeat(", 7)) {           /* repeat(N, iz) / repeat(auto-fill, minmax(Apx, 1fr)) */
                const char *in = t + 7;
                const char *in_e = t + L - 1;
                if (ieqn(in, "auto-f", 6)) {
                    const char *mm = istr(in, "minmax(");
                    int px = 200;
                    if (mm && mm < in_e) { int x2; if (parse_len(mm + 7, (int)(in_e - mm - 7), st->fs, &x2) == LEN_PX && x2 > 0) px = x2; }
                    st->gcols = (int8_t)-(px / 8 > 120 ? 120 : px / 8 < 1 ? 1 : px / 8);
                    break;
                }
                reps = atoi(in);
                if (reps < 1) reps = 1;
                while (in < in_e && *in != ',') in++;
                t = in + 1; L = (int)(in_e - t);
                while (L && sp(*t)) { t++; L--; }
            }
            int tv = -1;                                    /* varsayilan 1fr */
            const char *x = t; int xl = L;
            if (xl > 7 && ieqn(x, "minmax(", 7)) {          /* minmax(a, b): b'ye gore */
                const char *c = x + 7;
                while (c < x + xl && *c != ',') c++;
                x = c + 1; xl = (int)(t + L - 1 - x);
                while (xl && sp(*x)) { x++; xl--; }
            }
            int used, num = num_milli(x, xl, &used);
            if (used && used < xl && ieqn(x + used, "fr", 2)) tv = -(num / 1000 > 0 ? num / 1000 : 1);
            else if (used) { int px; if (parse_len(x, xl, st->fs, &px) == LEN_PX && px > 0) tv = px; }
            for (int r = 0; r < reps && st->gcols < 8; r++) st->gtrack[st->gcols++] = (int16_t)tv;
        }
        break;
    }
    case CP_GTEMPLATE: {                                    /* "satirlar / sutunlar" */
        const char *sl = 0;
        for (int i = 0; i < n; i++) if (v[i] == '/') sl = v + i;
        if (sl && !memchr(v, '"', (size_t)n) && !memchr(v, '\'', (size_t)n)) apply_decl(st, ps, CP_GTC, sl + 1, (int)(v + n - sl - 1));
        break;
    }
    case CP_GAREAS: {                                       /* 'a b' 'c d' */
        uint32_t *tab = aalloc(6 * 8 * 4);
        if (!tab) break;
        int r = 0;
        for (int i = 0; i < n && r < 6; i++) {
            if (v[i] != '"' && v[i] != '\'') continue;
            char q = v[i++];
            int c = 0;
            while (i < n && v[i] != q) {
                while (i < n && sp(v[i])) i++;
                int s0 = i;
                while (i < n && v[i] != q && !sp(v[i])) i++;
                if (i > s0 && c < 8) tab[r * 8 + c++] = (v[s0] == '.') ? 0 : hashn(v + s0, i - s0);
            }
            r++;
        }
        if (r) { st->gareas = tab; st->garows = (uint8_t)r; }
        break;
    }
    case CP_GAREA: {
        int e = 0;
        while (e < n && v[e] != '/' && !sp(v[e])) e++;
        if (e && !(v[0] >= '0' && v[0] <= '9') && v[0] != '-' && !ieqn(v, "auto", 4)) st->garea = hashn(v, e);
        break;
    }
    case CP_GCOL: {                                         /* grid-column: span N / span N | 1 / -1 */
        const char *sp2 = istr(v, "span");
        if (sp2 && sp2 < v + n) st->gspan = (int8_t)atoi(sp2 + 4);
        else if (n >= 6 && strstr(v, "1 / -1")) st->gspan = 99;
        break;
    }
    case CP_GAP: case CP_CGAP: case CP_RGAP: {
        const char *tk[2]; int tl[2];
        int k = tokens(v, n, tk, tl, 2);
        int a = 0, b2 = 0;
        if (k >= 1 && parse_len(tk[0], tl[0], st->fs, &a) != LEN_PX) a = 0;
        if (k >= 2 && parse_len(tk[1], tl[1], st->fs, &b2) != LEN_PX) b2 = 0;
        if (prop == CP_GAP) { st->rgap = (int16_t)a; st->cgap = (int16_t)(k >= 2 ? b2 : a); }
        else if (prop == CP_CGAP) st->cgap = (int16_t)a;
        else st->rgap = (int16_t)a;
        break;
    }
    }
}

/* ================================================================ basamakli stil */
static int ancestor_attr_int(int n, int tag, const char *name, int def) {
    for (int p = nodes[n].parent; p >= 0; p = nodes[p].parent) if (nodes[p].tag == tag) return attr_int(p, name, def);
    return def;
}

static void ua_style(int n, struct style *st) {
    int t = nodes[n].tag;
    char v[64];
    switch (t) {
    case T_head: case T_title: case T_style: case T_script: case T_meta: case T_link: case T_base: case T_template:
    case T_iframe: case T_video: case T_audio: case T_canvas: case T_object: case T_embed: case T_param:
    case T_source: case T_track: case T_area: case T_col: case T_colgroup: case T_option: case T_optgroup:
    case T_datalist: case T_math: case T_frame: case T_frameset: case T_dialog: case T_path:
        st->display = D_NONE; break;
    case T_html: case T_div: case T_section: case T_article: case T_header: case T_footer: case T_nav: case T_main:
    case T_aside: case T_figcaption: case T_fieldset: case T_details: case T_summary: case T_hgroup: case T_search:
    case T_noscript: case T_form: case T_legend: case T_caption: case T_noframes: case T_listing:
        st->display = D_BLOCK; break;
    case T_center: st->display = D_BLOCK; st->align = A_CENTER; break;
    case T_body: st->display = D_BLOCK; st->m[0] = st->m[1] = st->m[2] = st->m[3] = 8; break;
    case T_p: case T_dl: st->display = D_BLOCK; st->m[0] = st->m[2] = st->fs; break;
    case T_figure: case T_blockquote: st->display = D_BLOCK; st->m[0] = st->m[2] = 16; st->m[1] = st->m[3] = 40; break;
    case T_address: st->display = D_BLOCK; st->italic = 1; break;
    case T_menu: case T_ul: case T_ol:
        st->display = D_BLOCK;
        if (nodes[n].parent >= 0 && nodes[nodes[n].parent].tag == T_li) st->m[0] = st->m[2] = 0;
        else st->m[0] = st->m[2] = 16;
        st->p[3] = 40;
        st->list = t == T_ol ? L_DECIMAL : (nodes[n].parent >= 0 && nodes[nodes[n].parent].tag == T_li ? L_CIRCLE : L_DISC);
        if (t == T_ol && node_attr(n, "type", v, sizeof v) && (v[0] == 'a' || v[0] == 'A')) st->list = L_ALPHA;
        break;
    case T_li: st->display = D_LIST; break;
    case T_dt: st->display = D_BLOCK; break;
    case T_dd: st->display = D_BLOCK; st->m[3] = 40; break;
    case T_h1: st->display = D_BLOCK; st->fs = (int16_t)(st->fs * 2); st->bold = 1; st->m[0] = st->m[2] = (int16_t)(st->fs * 2 / 3); break;
    case T_h2: st->display = D_BLOCK; st->fs = (int16_t)(st->fs * 3 / 2); st->bold = 1; st->m[0] = st->m[2] = (int16_t)(st->fs * 5 / 6); break;
    case T_h3: st->display = D_BLOCK; st->fs = (int16_t)(st->fs * 117 / 100); st->bold = 1; st->m[0] = st->m[2] = st->fs; break;
    case T_h4: st->display = D_BLOCK; st->bold = 1; st->m[0] = st->m[2] = (int16_t)(st->fs * 4 / 3); break;
    case T_h5: case T_h6: st->display = D_BLOCK; st->bold = 1; st->fs = (int16_t)(st->fs * 5 / 6); st->m[0] = st->m[2] = 20; break;
    case T_pre: case T_xmp: st->display = D_BLOCK; st->mono = 1; st->ws = WS_PRE; st->m[0] = st->m[2] = 13; break;
    case T_code: case T_tt: case T_kbd: case T_samp: st->mono = 1; break;
    case T_hr: st->display = D_BLOCK; st->m[0] = st->m[2] = 8; st->b[0] = 1; st->bcolor = 0xFFC8C8C8; break;
    case T_b: case T_strong: st->bold = 1; break;
    case T_i: case T_em: case T_cite: case T_var: case T_dfn: st->italic = 1; break;
    case T_u: case T_ins: st->deco |= DECO_UNDER; break;
    case T_s: case T_strike: case T_del: st->deco |= DECO_STRIKE; break;
    case T_small: case T_sup: case T_sub: st->fs = (int16_t)(st->fs * 5 / 6); break;
    case T_big: st->fs = (int16_t)(st->fs * 6 / 5); break;
    case T_mark: st->bg = 0xFFFFFF00; st->color = 0xFF000000; break;
    case T_nobr: st->ws = WS_NOWRAP; break;
    case T_a:
        if (node_attr(n, "href", 0, 0)) { st->color = 0xFF0B57D0; st->deco |= DECO_UNDER; }
        break;
    case T_img: case T_input: case T_button: case T_textarea: case T_select: case T_svg:
        st->display = D_IBLOCK;
        if (t == T_input && node_attr(n, "type", v, sizeof v) && ieqn(v, "hidden", 6)) st->display = D_NONE;
        if (t == T_button) { st->p[0] = st->p[2] = 4; st->p[1] = st->p[3] = 10; st->align = A_CENTER; st->deco = 0; }
        break;
    case T_table:
        st->display = D_TABLE;
        st->align = A_LEFT;
        if (attr_int(n, "border", 0) > 0) { st->b[0] = st->b[1] = st->b[2] = st->b[3] = 1; st->bcolor = 0xFF808080; }
        break;
    case T_thead: case T_tbody: case T_tfoot: st->display = D_RGROUP; break;
    case T_tr: st->display = D_ROW; break;
    case T_td: case T_th: {
        st->display = D_CELL;
        int pad = ancestor_attr_int(n, T_table, "cellpadding", 1);
        st->p[0] = st->p[1] = st->p[2] = st->p[3] = (int16_t)(pad < 0 ? 0 : pad > 30 ? 30 : pad);
        if (ancestor_attr_int(n, T_table, "border", 0) > 0) { st->b[0] = st->b[1] = st->b[2] = st->b[3] = 1; st->bcolor = 0xFFB0B0B0; }
        if (t == T_th) { st->bold = 1; st->align = A_CENTER; }
        break;
    }
    }
    /* sunum nitelikleri */
    if (node_attr(n, "hidden", 0, 0) && t != T_input) st->display = D_NONE;
    if (node_attr(n, "bgcolor", v, sizeof v)) {
        uint32_t c;
        if (parse_color(v, (int)strlen(v), &c)) st->bg = c;
        else if (v[0] != '#') { char h[16]; snprintf(h, sizeof h, "#%s", v); if (parse_color(h, (int)strlen(h), &c)) st->bg = c; }
    }
    if (node_attr(n, "align", v, sizeof v)) {
        if (t == T_img || t == T_table) {
            if (ieqn(v, "center", 6)) st->m[1] = st->m[3] = AUTO;
            else if (ieqn(v, "left", 4) || ieqn(v, "right", 5)) st->floating = ieqn(v, "left", 4) ? 1 : 2;
        } else st->align = ieqn(v, "center", 6) || ieqn(v, "middle", 6) ? A_CENTER : ieqn(v, "right", 5) ? A_RIGHT : A_LEFT;
    }
    if (node_attr(n, "valign", v, sizeof v)) st->valign_top = ieqn(v, "top", 3);
    if (t == T_font) {
        if (node_attr(n, "color", v, sizeof v)) { uint32_t c; if (parse_color(v, (int)strlen(v), &c)) st->color = c; }
        if (node_attr(n, "size", v, sizeof v)) {
            static const int sz[8] = {10, 10, 13, 16, 18, 24, 32, 48};
            int k = atoi(v + (v[0] == '+' || v[0] == '-'));
            if (v[0] == '+') k += 3; else if (v[0] == '-') k = 3 - k;
            if (k < 1) k = 1;
            if (k > 7) k = 7;
            st->fs = (int16_t)sz[k];
        }
        if (node_attr(n, "face", v, sizeof v)) {
            char low[64]; int k = (int)strlen(v);
            for (int i = 0; i < k; i++) low[i] = lc(v[i]);
            low[k] = 0;
            if (strstr(low, "courier") || strstr(low, "mono")) st->mono = 1;
        }
    }
    if (t == T_table || t == T_td || t == T_th || t == T_img || t == T_hr || t == T_div) {
        if (node_attr(n, "width", v, sizeof v) && v[0]) {
            int x = atoi(v);
            if (x > 0) { st->width = (int16_t)x; st->wpct = strchr(v, '%') != 0; }
        }
        if (t == T_img && node_attr(n, "height", v, sizeof v)) { int x = atoi(v); if (x > 0) st->height = (int16_t)x; }
    }
    if (t == T_body && node_attr(n, "text", v, sizeof v)) { uint32_t c; if (parse_color(v, (int)strlen(v), &c)) st->color = c; }
    if (t == T_a && node_attr(n, "href", 0, 0) && body_node >= 0 && node_attr(body_node, "link", v, sizeof v)) {
        uint32_t c;
        if (parse_color(v, (int)strlen(v), &c)) st->color = c;
    }
}

static int sort_buf[1024];

static void cascade_node(int n) {
    struct node *d = &nodes[n];
    if (d->tag == T_TEXT) return;
    const struct style *ps = d->parent >= 0 ? &nodes[d->parent].st : 0;
    struct style *st = &d->st;
    struct style root;
    if (!ps) {
        memset(&root, 0, sizeof root);
        root.color = 0xFF000000;
        root.fs = 16;
        root.width = root.maxw = root.height = -1;
        ps = &root;
    }
    memset(st, 0, sizeof *st);
    /* kalitim */
    st->color = ps->color; st->fs = ps->fs; st->bold = ps->bold; st->italic = ps->italic; st->mono = ps->mono;
    st->align = ps->align; st->ws = ps->ws; st->list = ps->list; st->hidden = ps->hidden; st->upper = ps->upper;
    st->deco = ps->deco; st->collapse = ps->collapse; st->valign_top = ps->valign_top;
    st->display = D_INLINE;
    st->width = st->maxw = st->height = -1;
    ua_style(n, st);
    if (st->bcolor == 0) st->bcolor = st->color | 0xFF000000;
    /* eslesen kurallar */
    int cnt = 0;
    int heads[16], nh = 0;
    if (d->idh) heads[nh++] = bucket_id[d->idh & 1023];
    for (int i = 0; i < d->nch && nh < 14; i++) heads[nh++] = bucket_cls[d->ch[i] & 1023];
    heads[nh++] = bucket_tag[d->tag];
    heads[nh++] = bucket_any;
    for (int h = 0; h < nh; h++)
        for (int i = heads[h]; i >= 0; i = sels[i].next) {
            bool dup = false;
            for (int k = 0; k < cnt && !dup; k++) dup = sort_buf[k] == i;
            if (dup) continue;
            if (cnt < 1024 && match_sel(&sels[i], sels[i].n - 1, n)) sort_buf[cnt++] = i;
        }
    for (int i = 1; i < cnt; i++) {                                     /* ozgulluk + sira */
        int x = sort_buf[i], j = i - 1;
        while (j >= 0 && (sels[sort_buf[j]].spec > sels[x].spec ||
                          (sels[sort_buf[j]].spec == sels[x].spec && sels[sort_buf[j]].order > sels[x].order))) {
            sort_buf[j + 1] = sort_buf[j];
            j--;
        }
        sort_buf[j + 1] = x;
    }
    /* CSS degiskenleri: once bu ogenin tanimlari (ozgulluk sirasiyla) */
    struct nvar tv[96];
    int ntv = 0;
    char sv0[2048];
    bool has_inline = node_attr(n, "style", sv0, sizeof sv0);
    for (int k = 0; k <= cnt; k++) {
        int d0, dn, save = ndecls;
        if (k < cnt) { d0 = sels[sort_buf[k]].d0; dn = sels[sort_buf[k]].dn; }
        else if (has_inline && strstr(sv0, "--")) parse_decls(sv0, (int)strlen(sv0), &d0, &dn);
        else break;
        for (int q = 0; q < dn; q++) {
            struct decl *dc = &decls[d0 + q];
            if (dc->prop != CP_VAR) continue;
            int z = 0;
            while (z < ntv && tv[z].h != dc->vh) z++;
            if (z < 96) { tv[z] = (struct nvar){dc->vh, dc->v, dc->vl}; if (z == ntv) ntv++; }
        }
        if (k == cnt) ndecls = save;
    }
    if (ntv) {
        if (n == html_node) {
            for (int z = 0; z < ntv; z++) {
                int q = (int)(tv[z].h & 2047), t = 0;
                while (root_vars[q].h && root_vars[q].h != tv[z].h && t++ < 2048) q = (q + 1) & 2047;
                root_vars[q] = tv[z];
            }
        } else {
            d->vars = aalloc(ntv * (int)sizeof(struct nvar));
            if (d->vars) { memcpy(d->vars, tv, sizeof(struct nvar) * (size_t)ntv); d->nv = ntv; }
        }
    }
    var_node = n;
    /* font-size once (em birimleri icin), sonra digerleri; satir ici stil en son */
    for (int pass = 0; pass < 2; pass++) {
        for (int k = 0; k < cnt; k++) {
            struct sel *s = &sels[sort_buf[k]];
            for (int q = 0; q < s->dn; q++) {
                struct decl *dc = &decls[s->d0 + q];
                if (dc->imp || dc->prop == CP_VAR) continue;
                if ((dc->prop == CP_FS || dc->prop == CP_FONT) != (pass == 0)) continue;
                apply_decl(st, ps, dc->prop, dc->v, dc->vl);
            }
        }
        if (has_inline) {
            int d0, dn, save = ndecls;
            parse_decls(sv0, (int)strlen(sv0), &d0, &dn);
            for (int q = 0; q < dn; q++) {
                struct decl *dc = &decls[d0 + q];
                if (dc->prop == CP_VAR) continue;
                if ((dc->prop == CP_FS || dc->prop == CP_FONT) != (pass == 0)) continue;
                apply_decl(st, ps, dc->prop, dc->v, dc->vl);
            }
            ndecls = save;
        }
    }
    for (int k = 0; k < cnt; k++) {
        struct sel *s = &sels[sort_buf[k]];
        for (int q = 0; q < s->dn; q++) {
            struct decl *dc = &decls[s->d0 + q];
            if (dc->imp && dc->prop != CP_VAR) apply_decl(st, ps, dc->prop, dc->v, dc->vl);
        }
    }
    /* yari saydam yazi rengi: beyazla karistir */
    if ((st->color >> 24) != 0xFF) {
        uint32_t a = st->color >> 24;
        if (a < 40) a = 40;
        st->color = gfx_mix(RGB(255, 255, 255), st->color & 0xFFFFFF, (int)a) | 0xFF000000;
    }
    if (st->display == D_LIST && st->list == L_NONE) st->display = D_BLOCK;
    if (st->masked) st->bg = 0;                           /* maske simgeleri cizilemez */
    /* ekran okuyucu metni / ekran disi konumlu ogeler */
    /* konumlu katmanlar gercek tarayicida akisi etkilemez: gorunmez/ekran disi olanlari tamamen cikar */
    if (st->pos_abs && (st->clipped || st->offscreen || st->hidden || (st->width >= 0 && st->width <= 1 && !st->wpct) || (st->height >= 0 && st->height <= 1)))
        st->display = D_NONE;
    if (st->offscreen && st->display != D_NONE && !st->pos_abs && st->hidden) st->display = D_NONE;
    if (st->hidden && st->display != D_NONE) st->color = st->bg = 0;     /* yer kaplar, gorunmez */
    /* yazi tipi */
    int fs = st->fs;
    if (st->mono) st->font = FONT_MONO;
    else if (fs <= 13) st->font = FONT_SMALL;
    else if (fs <= 17) st->font = st->bold ? FONT_WEB_BOLD : st->italic ? FONT_WEB_ITALIC : FONT_WEB;
    else if (fs <= 21) st->font = st->bold ? FONT_H3 : FONT_BIG;
    else if (fs <= 26) st->font = st->bold ? FONT_H2 : FONT_BIG;
    else st->font = FONT_H1;
}

static void cascade_all(void) {
    /* agac sirasi (JS dugum tasiyabilir): ebeveyn her zaman cocuktan once */
    for (int n = html_node; n >= 0;) {
        cascade_node(n);
        if (nodes[n].first >= 0 && nodes[n].tag != T_TEXT) { n = nodes[n].first; continue; }
        while (n >= 0 && nodes[n].next < 0) n = nodes[n].parent;
        if (n >= 0) n = nodes[n].next;
    }
#ifdef TB_DEBUG
    for (int n = 0; n < nnodes; n++)
        if (nodes[n].tag == T_img) {
            printf("IMGNODE %d:", n);
            for (int p = n; p >= 0; p = nodes[p].parent) {
                char cls[60] = "";
                node_attr(p, "class", cls, sizeof cls);
                if (nodes[p].st.display == D_NONE || nodes[p].st.hidden) printf(" [%s.%s disp=%d hid=%d]", tag_names[nodes[p].tag], cls, nodes[p].st.display, nodes[p].st.hidden);
            }
            printf("\n");
            break;
        }
#endif
    page_bg = RGB(255, 255, 255);
    uint32_t hb = nodes[html_node].st.bg, bb = body_node >= 0 ? nodes[body_node].st.bg : 0;
    if ((hb >> 24) >= 0x80) page_bg = hb & 0xFFFFFF;
    else if ((bb >> 24) >= 0x80) page_bg = bb & 0xFFFFFF;
    if (body_node >= 0 && (bb >> 24) >= 0x80 && (hb >> 24) < 0x80) nodes[body_node].st.bg = 0;   /* tum sayfaya yayildi */
}

/* ================================================================ olcum */
static int wcache[9][128];

static int text_w(const char *s, int n, int font) {
    int w = 0;
    const char *e = s + n;
    while (s < e) {
        uint8_t c = (uint8_t)*s;
        if (c < 128) {
            if (!wcache[font][c]) wcache[font][c] = gfx_font_char_width(c, font) + 1;
            w += wcache[font][c] - 1;
            s++;
        } else w += gfx_font_char_width(utf8_next(&s), font);
    }
    return w;
}

/* ================================================================ cizim ogesi uretimi */
static int cur_lnode = -1;
static int add_item(int kind, int x, int y, int w, int h, uint32_t col) {
    if (nitems >= MAX_ITEMS) return -1;
    struct item *it = &items[nitems];
    memset(it, 0, sizeof *it);
    it->node = cur_lnode;
    it->kind = (uint8_t)kind;
    it->x = x; it->y = y; it->w = w; it->h = h;
    it->col = col;
    it->link = -1;
    it->ref = -1;
    return nitems++;
}

/* ---- satir olusturucu */
struct frag { int i0, i1, w, h, asc; };
struct lb {
    int left, right, y, x, align, pending;
    int cl, cr;                                 /* bu satirin kayan ogelerden arta kalan kenarlari */
    int nfr;
    struct frag fr[160];
    bool want_space;
    int run;                                    /* birlestirilebilir son metin ogesi */
    int line_min;
};
static struct lb lbs[48];
static int lbdepth;

/* kayan (float) ogeler: belge koordinatlarinda dislama alanlari */
struct fbox { int x0, x1, y0, y1, side; };
static struct fbox floats[96];
static int nfloats;

static void lb_edges(struct lb *l) {
    l->cl = l->left;
    l->cr = l->right;
    for (int i = 0; i < nfloats; i++) {
        if (l->y < floats[i].y0 || l->y >= floats[i].y1) continue;
        if (floats[i].x1 <= l->left || floats[i].x0 >= l->right) continue;
        if (floats[i].side == 2) { if (floats[i].x0 - 6 < l->cr) l->cr = floats[i].x0 - 6; }
        else if (floats[i].x1 + 6 > l->cl) l->cl = floats[i].x1 + 6;
    }
    if (l->cr < l->cl + 20) l->cr = l->cl + 20;
}

static struct lb *lb_push(int left, int right, int y, int align) {
    if (lbdepth >= 48) lbdepth = 47;
    struct lb *l = &lbs[lbdepth++];
    l->left = left; l->right = right < left + 20 ? left + 20 : right; l->y = y;
    l->align = align; l->pending = 0; l->nfr = 0; l->want_space = false; l->run = -1; l->line_min = 0;
    lb_edges(l);
    l->x = l->cl;
    return l;
}
static void lb_pop(void) { if (lbdepth > 0) lbdepth--; }

static void lb_line_start(struct lb *l) {
    if (l->nfr) return;
    if (l->pending) { l->y += l->pending; l->pending = 0; }
    lb_edges(l);
    for (int guard = 0; guard < 8 && l->cr - l->cl < 60; guard++) {   /* yer yok: kayan ogenin altina in */
        int nb = 1 << 30;
        for (int i = 0; i < nfloats; i++) if (l->y >= floats[i].y0 && l->y < floats[i].y1 && floats[i].y1 < nb) nb = floats[i].y1;
        if (nb == 1 << 30) break;
        l->y = nb;
        lb_edges(l);
    }
    l->x = l->cl;
}

static void lb_finish(struct lb *l, bool force) {
    if (l->nfr == 0) {
        if (force && l->line_min) { lb_line_start(l); l->y += l->line_min; }
        lb_edges(l);
        l->x = l->cl; l->want_space = false; l->run = -1;
        return;
    }
    int base = 0, desc = 0;
    for (int i = 0; i < l->nfr; i++) {
        if (l->fr[i].asc > base) base = l->fr[i].asc;
        if (l->fr[i].h - l->fr[i].asc > desc) desc = l->fr[i].h - l->fr[i].asc;
    }
    int used = l->x - l->cl, avail = l->cr - l->cl;
    int dx = l->align == A_CENTER ? (avail - used) / 2 : l->align == A_RIGHT ? avail - used : 0;
    if (dx < 0) dx = 0;
    for (int i = 0; i < l->nfr; i++) {
        int dy = base - l->fr[i].asc;
        for (int k = l->fr[i].i0; k < l->fr[i].i1; k++) { items[k].x += dx; items[k].y += dy; }
    }
    l->y += base + desc;
    lb_edges(l);
    l->x = l->cl;
    l->nfr = 0;
    l->want_space = false;
    l->run = -1;
}

static void lb_frag(struct lb *l, int i0, int i1, int w, int h, int asc) {
    if (l->nfr >= 160) lb_finish(l, false);
    l->fr[l->nfr++] = (struct frag){i0, i1, w, h, asc};
    l->x += w;
}

static int add_link(const char *href) {
    if (nlinks >= MAX_LINKS) return -1;
    char u[MAX_URL];
    resolve_url(base_url, href, u, sizeof u);
    links[nlinks] = astr(u, (int)strlen(u));
    return links[nlinks] ? nlinks++ : -1;
}

/* metin (kelime kelime) */
static void lb_text(struct lb *l, const struct style *st, const char *s, int n, int link, uint32_t ibg) {
    int font = st->font;
    int fh = gfx_font_height(font), asc = gfx_font_ascent(font);
    int spw = text_w(" ", 1, font);
    if (fh > l->line_min) l->line_min = fh;
    uint32_t col = st->color | 0xFF000000;
    bool invisible = st->hidden;
    const char *e = s + n;
    char up[256];
    while (s < e) {
        if (st->ws == WS_PRE) {
            const char *t = s;
            while (t < e && *t != '\n') t++;
            if (t > s) {
                lb_line_start(l);
                int len = (int)(t - s);
                if (itext_used + len * 4 + 8 < ITEXT_SZ) {
                    int o = 0;
                    for (int i = 0; i < len; i++) {
                        if (s[i] == '\t') { int k = 4 - (o % 4); while (k--) itext[itext_used + o++] = ' '; }
                        else if (s[i] != '\r') itext[itext_used + o++] = s[i];
                    }
                    int w = text_w(itext + itext_used, o, font);
                    int k = add_item(IT_TEXT, l->x, l->y, w, fh, col);
                    if (k >= 0) {
                        items[k].font = (uint8_t)font; items[k].deco = st->deco; items[k].link = link;
                        items[k].toff = itext_used; items[k].tlen = invisible ? 0 : o;
                        itext_used += o;
                        lb_frag(l, k, k + 1, w, fh, asc);
                    }
                }
            }
            if (t < e) { if (l->nfr == 0) { lb_line_start(l); l->y += fh; } else lb_finish(l, false); t++; }
            s = t;
            continue;
        }
        if (sp(*s)) { while (s < e && sp(*s)) s++; if (l->nfr) l->want_space = true; continue; }
        const char *ws = s;
        while (s < e && !sp(*s)) s++;
        int wl = (int)(s - ws);
        const char *word = ws;
        if (st->upper && wl < 250) {
            for (int i = 0; i < wl; i++) up[i] = ws[i] >= 'a' && ws[i] <= 'z' ? (char)(ws[i] - 32) : ws[i];
            word = up;
        }
        int ww = text_w(word, wl, font);
        int sw = l->want_space ? spw : 0;
        if (l->nfr && st->ws != WS_NOWRAP && l->x + sw + ww > l->cr) { lb_finish(l, false); sw = 0; }
        if (!l->nfr) lb_line_start(l);
        /* satirdan uzun kelime: karakter karakter bol */
        while (!l->nfr && ww > l->cr - l->cl && wl > 1 && st->ws != WS_NOWRAP) {
            int fit = 0, fw = 0;
            const char *p = word;
            while (p < word + wl) {
                const char *q = p;
                int cw = gfx_font_char_width(utf8_next(&q), font);
                if (fw + cw > l->cr - l->cl && fit) break;
                fw += cw;
                fit = (int)(q - word);
                p = q;
            }
            lb_line_start(l);
            if (itext_used + fit + 2 < ITEXT_SZ) {
                memcpy(itext + itext_used, word, (size_t)fit);
                int k = add_item(IT_TEXT, l->x, l->y, fw, fh, col);
                if (k >= 0) {
                    items[k].font = (uint8_t)font; items[k].deco = st->deco; items[k].link = link;
                    items[k].toff = itext_used; items[k].tlen = invisible ? 0 : fit;
                    itext_used += fit;
                    lb_frag(l, k, k + 1, fw, fh, asc);
                }
            }
            lb_finish(l, false);
            lb_line_start(l);
            word += fit;
            wl -= fit;
            ww = text_w(word, wl, font);
        }
        if (itext_used + wl + 4 >= ITEXT_SZ) return;
        struct item *last = l->run >= 0 && l->run == nitems - 1 ? &items[l->run] : 0;
        if (last && last->font == font && last->col == col && last->deco == st->deco && last->link == link &&
            last->tlen + wl < 380 && itext_used == last->toff + last->tlen && !ibg && !invisible) {
            if (sw) { itext[itext_used++] = ' '; last->tlen++; }
            memcpy(itext + itext_used, word, (size_t)wl);
            itext_used += wl;
            last->tlen += wl;
            last->w += sw + ww;
            l->fr[l->nfr - 1].w += sw + ww;
            l->x += sw + ww;
        } else {
            int bgk = -1;
            if (ibg && !invisible) bgk = add_item(IT_RECT, l->x + sw, l->y, ww, fh, ibg);
            int k = add_item(IT_TEXT, l->x + sw, l->y, ww, fh, col);
            if (k < 0) return;
            items[k].font = (uint8_t)font; items[k].deco = invisible ? 0 : st->deco; items[k].link = link;
            items[k].toff = itext_used; items[k].tlen = invisible ? 0 : wl;
            memcpy(itext + itext_used, word, (size_t)wl);
            itext_used += wl;
            l->x += sw;
            lb_frag(l, bgk >= 0 ? bgk : k, k + 1, ww, fh, asc);
            l->run = invisible ? -1 : k;
        }
        l->want_space = false;
    }
}

/* ================================================================ olcum (min/max icerik genisligi) */
static void measure(int n, int *mn, int *mx);

static int img_dims(int n, int *w, int *h) {
    const struct style *st = &nodes[n].st;
    int iw = 0, ih = 0;
    if (nodes[n].img >= 0 && imgs[nodes[n].img].state == 1) { iw = imgs[nodes[n].img].w; ih = imgs[nodes[n].img].h; }
    int W = st->width >= 0 && !st->wpct ? st->width : -1, H = st->height >= 0 ? st->height : -1;
    if (W < 0 && H < 0) { W = iw; H = ih; }
    else if (W < 0) W = ih ? H * iw / ih : H;
    else if (H < 0) H = iw ? W * ih / iw : (ih ? ih : 0);
    if (W <= 0 || H <= 0) { *w = *h = 0; return 0; }
    *w = W; *h = H;
    return 1;
}

static void measure_text(const struct style *st, const char *s, int n, int *mn, int *run) {
    int spw = text_w(" ", 1, st->font);
    const char *e = s + n;
    while (s < e) {
        if (sp(*s)) { while (s < e && sp(*s)) s++; *run += spw; continue; }
        const char *w = s;
        while (s < e && !sp(*s)) s++;
        int ww = text_w(w, (int)(s - w), st->font);
        if (st->ws == WS_NOWRAP || st->ws == WS_PRE) { *run += ww; if (*run > *mn) *mn = *run; }
        else if (ww > *mn) *mn = ww;
        *run += ww;
    }
}

static int ctl_size(int n, int *w, int *h);

static void measure(int n, int *mn, int *mx) {
    struct node *d = &nodes[n];
    if (d->mgen == layout_gen) { *mn = d->minw; *mx = d->maxw; return; }
    const struct style *st = &d->st;
    int a = 0, b = 0;
    int ext = st->p[1] + st->p[3] + st->b[1] + st->b[3] + (st->m[1] > 0 ? st->m[1] : 0) + (st->m[3] > 0 ? st->m[3] : 0);
    if (st->display == D_NONE) { *mn = *mx = 0; return; }
    if (d->tag == T_img) { int w, h; img_dims(n, &w, &h); a = b = w; }
    else if (d->tag == T_input || d->tag == T_textarea || d->tag == T_select) { int w, h; ctl_size(n, &w, &h); a = b = w; ext = 0; }
    else if (st->width >= 0 && !st->wpct && d->tag != T_td && d->tag != T_th) { a = b = st->width; }
    else if (st->display == D_TABLE) {
        int rows[256], nr = 0;
        for (int c = d->first; c >= 0 && nr < 256; c = nodes[c].next) {
            if (nodes[c].tag == T_tr) rows[nr++] = c;
            else if (nodes[c].st.display == D_RGROUP)
                for (int r = nodes[c].first; r >= 0 && nr < 256; r = nodes[r].next) if (nodes[r].tag == T_tr) rows[nr++] = r;
        }
        for (int i = 0; i < nr; i++) {
            int sa = 0, sb = 0;
            for (int c = nodes[rows[i]].first; c >= 0; c = nodes[c].next) {
                if (nodes[c].tag != T_td && nodes[c].tag != T_th) continue;
                int x, y;
                measure(c, &x, &y);
                sa += x + 2; sb += y + 2;
            }
            if (sa > a) a = sa;
            if (sb > b) b = sb;
        }
    } else {
        int run = 0, rmin = 0;
        bool flex_row = st->display == D_FLEX && !st->flexcol;
        for (int c = d->first; c >= 0; c = nodes[c].next) {
            struct node *k = &nodes[c];
            if (k->tag == T_TEXT) {
                measure_text(st, k->text, k->tlen, &rmin, &run);
                if (rmin > a) a = rmin;
                rmin = 0;
                continue;
            }
            if (k->st.display == D_NONE) continue;
            if (k->tag == T_br) { if (run > b) b = run; run = 0; continue; }
            int x, y;
            measure(c, &x, &y);
            bool blockish = !flex_row && (k->st.display == D_BLOCK || k->st.display == D_LIST || k->st.display == D_TABLE ||
                                          k->st.display == D_FLEX || k->st.display == D_ROW || k->st.display == D_RGROUP) && !k->st.floating;
            if (blockish) {
                if (run > b) b = run;
                run = 0;
                if (y > b) b = y;
            } else run += y;
            if (x > a) a = x;
        }
        if (run > b) b = run;
    }
    if (a > b) b = a;
    a += ext; b += ext;
    if (st->maxw >= 0 && !st->mwpct) { if (b > st->maxw + ext) b = st->maxw + ext; if (a > b) a = b; }
    d->minw = (int16_t)(a > 32000 ? 32000 : a);
    d->maxw = (int16_t)(b > 32000 ? 32000 : b);
    d->mgen = layout_gen;
    *mn = a; *mx = b;
}

/* ================================================================ form ogeleri */
static int ctl_kind(int n) {
    char t[24] = "";
    int tag = nodes[n].tag;
    if (tag == T_textarea) return CT_AREA;
    if (tag == T_select) return CT_SELECT;
    if (tag == T_button) return CT_BUTTON;
    node_attr(n, "type", t, sizeof t);
    if (ieqn(t, "submit", 6) || ieqn(t, "button", 6) || ieqn(t, "reset", 5) || ieqn(t, "image", 5)) return CT_SUBMIT;
    if (ieqn(t, "checkbox", 8)) return CT_CHECK;
    if (ieqn(t, "radio", 5)) return CT_RADIO;
    if (ieqn(t, "password", 8)) return CT_PASS;
    return CT_TEXT;
}

static const char *ctl_label(int n, char *buf, int max) {
    if (ctl_kind(n) == CT_SUBMIT) {
        if (!node_attr(n, "value", buf, max) || !buf[0]) {
            char t[16] = "";
            node_attr(n, "type", t, sizeof t);
            snprintf(buf, (size_t)max, "%s", ieqn(t, "reset", 5) ? "Sıfırla" : "Gönder");
        }
        return buf;
    }
    return nodes[n].value ? nodes[n].value : "";
}

static int ctl_size(int n, int *w, int *h) {
    const struct style *st = &nodes[n].st;
    int k = ctl_kind(n);
    char buf[256];
    int fh = gfx_font_height(st->font);
    switch (k) {
    case CT_CHECK: case CT_RADIO: *w = 16; *h = 16; break;
    case CT_SUBMIT: *w = text_w(ctl_label(n, buf, sizeof buf), (int)strlen(buf), FONT_WEB) + 24; *h = fh + 10; break;
    case CT_SELECT: {
        int mw = 60;
        for (int c = nodes[n].first; c >= 0; c = nodes[c].next)
            if (nodes[c].tag == T_option && nodes[c].first >= 0 && nodes[nodes[c].first].tag == T_TEXT) {
                int x = text_w(nodes[nodes[c].first].text, nodes[nodes[c].first].tlen, FONT_WEB);
                if (x > mw) mw = x;
            }
        *w = (mw > 300 ? 300 : mw) + 34; *h = fh + 10;
        break;
    }
    case CT_AREA: *w = attr_int(n, "cols", 40) * 8; *h = attr_int(n, "rows", 3) * fh + 10; break;
    default: {
        int size = attr_int(n, "size", 22);
        *w = size * 8 + 16;
        if (*w > 400) *w = 400;
        *h = fh + 12;
    }
    }
    if (st->width > 0 && !st->wpct && k != CT_CHECK && k != CT_RADIO) *w = st->width;
    return 1;
}

static int form_of(int n) {
    for (int p = nodes[n].parent; p >= 0; p = nodes[p].parent) if (nodes[p].tag == T_form) return p;
    return -1;
}

static void option_text(int c, char *out, int max) {
    out[0] = 0;
    if (nodes[c].first < 0 || nodes[nodes[c].first].tag != T_TEXT) return;
    const char *s = nodes[nodes[c].first].text;
    int l = nodes[nodes[c].first].tlen;
    while (l && sp(*s)) { s++; l--; }
    while (l && sp(s[l - 1])) l--;
    if (l > max - 1) l = max - 1;
    memcpy(out, s, (size_t)l);
    out[l] = 0;
}

static void init_ctl_values(void) {
    for (int n = 0; n < nnodes; n++) {
        int t = nodes[n].tag;
        if (t != T_input && t != T_textarea && t != T_select && t != T_button) continue;
        if (nodes[n].value) continue;                           /* JS/kullanici degeri korunur */
        nodes[n].value = aalloc(256);
        if (!nodes[n].value) continue;
        if (t == T_textarea) {
            if (nodes[n].first >= 0 && nodes[nodes[n].first].tag == T_TEXT) {
                int l = nodes[nodes[n].first].tlen < 255 ? nodes[nodes[n].first].tlen : 255;
                memcpy(nodes[n].value, nodes[nodes[n].first].text, (size_t)l);
            }
        } else if (t == T_select) {
            int pick = -1;
            for (int c = nodes[n].first; c >= 0; c = nodes[c].next)
                if (nodes[c].tag == T_option && (pick < 0 || node_attr(c, "selected", 0, 0))) pick = c;
            if (pick >= 0) option_text(pick, nodes[n].value, 256);
        } else {
            node_attr(n, "value", nodes[n].value, 256);
            nodes[n].checked = node_attr(n, "checked", 0, 0);
        }
    }
}

/* ================================================================ gorseller */
static void collect_images_from(int start);
static void collect_images(void) { nimgs = 0; collect_images_from(0); }
static void collect_images_from(int start) {
    (void)start;
    char src[MAX_URL], u[MAX_URL];
    for (int n = 0; n < nnodes; n++) {
        if (nodes[n].tag != T_img) continue;
        bool ok = false;
        static const char *const names[] = {"data-src", "data-lazy-src", "src", "data-original"};
        for (int i = 0; i < 4 && !ok; i++)
            if (node_attr(n, names[i], src, sizeof src) && src[0] && !(istarts(src, "data:") && strlen(src) < 200 && i < 2)) ok = true;
        if (!ok && node_attr(n, "srcset", src, sizeof src) && src[0]) {
            char *s = src;
            while (*s && !sp(*s) && *s != ',') s++;
            *s = 0;
            ok = src[0] != 0;
        }
        if (!ok) continue;
        if (istarts(src, "data:")) snprintf(u, sizeof u, "%s", src);
        else resolve_url(base_url, src, u, sizeof u);
        int k = -1;
        for (int i = 0; i < nimgs; i++) if (!strcmp(imgs[i].url, u)) { k = i; break; }
        if (k < 0 && nimgs < MAX_IMGS) {
            k = nimgs++;
            memset(&imgs[k], 0, sizeof imgs[k]);
            imgs[k].url = astr(u, (int)strlen(u));
            if (!imgs[k].url) { nimgs--; k = -1; }
        }
        nodes[n].img = k;
    }
}

static void collect_inline_svgs(void) {
    for (int n = 0; n < nnodes && nimgs < MAX_IMGS; n++) {
        if (nodes[n].tag != T_svg || !nodes[n].text || nodes[n].st.display == D_NONE) continue;
        /* gizli bir atanin icindeyse atla */
        bool hid = false;
        for (int p = nodes[n].parent; p >= 0 && !hid; p = nodes[p].parent) hid = nodes[p].st.display == D_NONE;
        if (hid) continue;
        int w, h;
        if (!codec_svg_size(nodes[n].text, (size_t)nodes[n].tlen, &w, &h)) continue;
        struct pimg *p = &imgs[nimgs];
        memset(p, 0, sizeof *p);
        p->svg = nodes[n].text;
        p->svglen = (size_t)nodes[n].tlen;
        p->svgcol = nodes[n].st.color & 0xFFFFFF;
        p->alpha = true;
        p->px = codec_render_svg(p->svg, p->svglen, w, h, p->svgcol);
        if (!p->px) continue;
        p->w = w; p->h = h; p->state = 1;
        nodes[n].img = nimgs++;
    }
}

static void free_images(void) {
    for (int i = 0; i < nimgs; i++) { free(imgs[i].px); free(imgs[i].sc); if (imgs[i].owned) free(imgs[i].svg); }
    memset(imgs, 0, sizeof imgs);
    nimgs = 0;
}

static void draw(void);

/* ================================================================ bellek onbellegi */
/* GET yanitlari (sayfa, CSS, gorsel) 10 dk saklanir: geri/ileri, sekme degistirme ve
 * pencere boyutlandirma agi tekrar kullanmaz. Yenile (Ctrl+R) onbellegi atlar. */
#define CACHE_N     64
#define CACHE_BYTES (24L << 20)
#define CACHE_TTL   (10 * 60 * 1000)
struct cent { char url[MAX_URL]; struct http_resp meta; char *body; long len; uint64_t t, used; };
static struct cent cache[CACHE_N];
static long cache_total;
static bool bypass_cache;

static void cache_drop(int i) { free(cache[i].body); cache_total -= cache[i].len; cache[i].body = 0; cache[i].len = 0; cache[i].url[0] = 0; }

static void cache_put(const char *url, const struct http_resp *r) {
    if (!r->body || r->len <= 0 || r->len > (4L << 20) || strlen(url) >= MAX_URL) return;
    for (int i = 0; i < CACHE_N; i++) if (cache[i].body && !strcmp(cache[i].url, url)) cache_drop(i);
    while (cache_total + r->len > CACHE_BYTES) {
        int old = -1;
        for (int i = 0; i < CACHE_N; i++) if (cache[i].body && (old < 0 || cache[i].used < cache[old].used)) old = i;
        if (old < 0) break;
        cache_drop(old);
    }
    int slot = -1;
    for (int i = 0; i < CACHE_N && slot < 0; i++) if (!cache[i].body) slot = i;
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < CACHE_N; i++) if (cache[i].used < cache[slot].used) slot = i;
        cache_drop(slot);
    }
    char *b = malloc((size_t)r->len + 1);
    if (!b) return;
    memcpy(b, r->body, (size_t)r->len);
    b[r->len] = 0;
    struct cent *c = &cache[slot];
    snprintf(c->url, sizeof c->url, "%s", url);
    c->meta = *r;
    c->meta.body = 0;
    c->body = b;
    c->len = r->len;
    c->t = c->used = uptime_ms();
    cache_total += r->len;
}

static bool cache_get(const char *url, struct http_resp *r) {
    if (bypass_cache) return false;
    uint64_t now = uptime_ms();
    for (int i = 0; i < CACHE_N; i++) {
        struct cent *c = &cache[i];
        if (!c->body || strcmp(c->url, url)) continue;
        if (now - c->t > CACHE_TTL) { cache_drop(i); return false; }
        char *b = malloc((size_t)c->len + 1);
        if (!b) return false;
        memcpy(b, c->body, (size_t)c->len + 1);
        *r = c->meta;
        r->body = b;
        r->len = c->len;
        c->used = now;
        return true;
    }
    return false;
}

/* sayfanin guven kararini izleyen GET (+ onbellek) */
static int net_get(const char *url, struct http_resp *r, long maxbytes) {
    if (cache_get(url, r)) return 0;
    int rc = insecure_next ? http_get_insecure(url, r, maxbytes, 0, 0) : http_get(url, r, maxbytes, 0, 0);
    if (rc == 0 && r->status == 200) cache_put(url, r);
    return rc;
}

static void fetch_images(void) {
    codec_set_matte(true, page_bg);
    int fetched = 0;
    for (int i = 0; i < nimgs; i++) {
        struct pimg *p = &imgs[i];
        if (p->state) continue;
        p->state = 2;
        if (istarts(p->url, "http") && ++fetched > 24) continue;   /* her gorsel ayri HTTPS baglantisi: sinirla */
        struct image_info inf;
        const char *u = p->url;
        if (istarts(u, "data:")) {
            const char *b = strstr(u, ";base64,");
            if (!b) continue;
            b += 8;
            int L = (int)strlen(b);
            uint8_t *bin = malloc((size_t)L * 3 / 4 + 4);
            if (!bin) continue;
            int o = 0, acc = 0, bits = 0;
            for (int k = 0; k < L; k++) {
                int v = b64v(b[k]);
                if (v < 0) continue;
                acc = acc << 6 | v; bits += 6;
                if (bits >= 8) { bits -= 8; bin[o++] = (uint8_t)(acc >> bits); }
            }
            p->px = codec_decode_image(bin, (size_t)o, &inf);
            free(bin);
        } else if (istarts(u, "http")) {
            snprintf(status_msg, sizeof status_msg, "Görseller yükleniyor (%d/%d)…", i + 1, nimgs);
            draw();
            struct http_resp r;
            /* gorseller sayfanin guven kararini izler: kullanici onayladiysa dogrulamasiz */
            int rc = net_get(u, &r, 4L << 20);
            if (rc == 0 && r.status == 200) {
                p->px = codec_decode_image((const uint8_t *)r.body, (size_t)r.len, &inf);
                if (!p->px && r.len > 10 && (istr(r.type, "svg") || (r.body && strstr(r.body, "<svg")))) {   /* vektor gorsel */
                    int w, h;
                    if (codec_svg_size(r.body, (size_t)r.len, &w, &h)) {
                        p->svg = r.body; r.body = 0;        /* kaynagi sakla (boyutlandirmada yeniden ciz) */
                        p->svglen = (size_t)r.len;
                        p->owned = true;
                        p->alpha = true;
                        p->svgcol = 0x1D1D1F;
                        p->px = codec_render_svg(p->svg, p->svglen, w, h, p->svgcol);
                        inf.width = w; inf.height = h;
                    }
                }
            }
            http_free(&r);
        } else if (istarts(u, "file://")) {
            p->px = codec_load_image(u + 7, &inf, 0);
        }
        if (p->px) { p->w = inf.width; p->h = inf.height; p->state = 1; }
#ifdef TB_DEBUG
        printf("IMG %d %s -> %dx%d durum %d\n", i, p->url, p->w, p->h, p->state);
#endif
    }
    codec_set_matte(false, 0);
}

/* ================================================================ yerlesim */
static int layout_block(int n, int x, int y, int availw, int *pending, int link, int palign);
static void walk(int n, struct lb *l, int link, uint32_t ibg);
static void place_float(int n, struct lb *l, int link);
static void atomic_block(int n, struct lb *l, int link);

static int resolve_w(const struct style *st, int avail) {
    if (st->width < 0) return -1;
    return st->wpct ? avail * st->width / 100 : st->width;
}

static void emit_box(int n, int bx, int by, int bw, int bh) {
    const struct style *st = &nodes[n].st;
    nodes[n].bg_item = -1;
    if ((st->bg >> 24) >= 0x10) {
        int k = add_item(IT_RECT, bx, by, bw, bh, st->bg);
        if (k >= 0) { items[k].radius = st->radius; nodes[n].bg_item = k; }
    }
    if ((st->b[0] || st->b[1] || st->b[2] || st->b[3]) && (st->bcolor >> 24) >= 0x40) {
        int k = add_item(IT_FRAME, bx, by, bw, bh, st->bcolor | 0xFF000000);
        if (k >= 0) {
            for (int i = 0; i < 4; i++) items[k].b[i] = (int8_t)st->b[i];
            if (nodes[n].bg_item < 0) nodes[n].bg_item = k;
        }
    }
}

static void list_marker(int n, int x, int y) {
    const struct style *st = &nodes[n].st;
    char m[16];
    int idx = 1;
    int par = nodes[n].parent;
    if (par >= 0 && nodes[par].tag == T_ol) idx = attr_int(par, "start", 1);
    for (int k = nodes[n].prev_el; k >= 0; k = nodes[k].prev_el) if (nodes[k].tag == T_li) idx++;
    if (node_attr(n, "value", m, sizeof m)) idx = atoi(m);
    switch (st->list) {
    case L_DECIMAL: snprintf(m, sizeof m, "%d.", idx); break;
    case L_ALPHA: snprintf(m, sizeof m, "%c.", 'a' + (idx - 1) % 26); break;
    case L_CIRCLE: strcpy(m, "◦"); break;
    case L_SQUARE: strcpy(m, "▪"); break;
    case L_NONE: return;
    default: strcpy(m, "•"); break;
    }
    int font = st->font;
    int w = text_w(m, (int)strlen(m), font);
    int k = add_item(IT_TEXT, x - w - 8, y, w, gfx_font_height(font), st->color | 0xFF000000);
    if (k < 0 || itext_used + 16 > ITEXT_SZ) return;
    items[k].font = (uint8_t)font;
    items[k].toff = itext_used;
    items[k].tlen = (int)strlen(m);
    memcpy(itext + itext_used, m, strlen(m));
    itext_used += (int)strlen(m);
}

static int layout_table(int n, int x, int y, int w, int link);

/* CSS grid: sutun izleri (px / fr), satir satir yerlesim, span, bosluklar */
static int layout_grid(int n, int cx, int cy, int cw, int link) {
    const struct style *st = &nodes[n].st;
    int ncol = st->gcols, gap = st->cgap, rgap = st->rgap;
    int16_t tr[8];
    if (ncol < 0) {                                          /* auto-fill: en kucuk genislige gore */
        int mn = -ncol * 8;
        ncol = (cw + gap) / (mn + gap);
        if (ncol < 1) ncol = 1;
        if (ncol > 8) ncol = 8;
        for (int i = 0; i < ncol; i++) tr[i] = -1;
    } else memcpy(tr, st->gtrack, sizeof tr);
    int colw[8], fixed = 0, frs = 0;
    for (int i = 0; i < ncol; i++) { if (tr[i] > 0) fixed += tr[i]; else frs += -tr[i]; }
    int rest = cw - fixed - gap * (ncol - 1);
    if (rest < 0) rest = 0;
    for (int i = 0; i < ncol; i++) colw[i] = tr[i] > 0 ? tr[i] : (frs ? rest * -tr[i] / frs : 0);
    {   /* sabit izler kaba sigmiyorsa (minmax(0, X) ust siniri gibi) orantili daralt */
        int sum = gap * (ncol - 1);
        for (int i = 0; i < ncol; i++) sum += colw[i];
        if (sum > cw && sum > gap * (ncol - 1)) {
            int avail2 = cw - gap * (ncol - 1), tot = sum - gap * (ncol - 1);
            for (int i = 0; i < ncol; i++) colw[i] = (int)((long)colw[i] * avail2 / tot);
        }
    }
#ifdef TB_DEBUG
    { char cls[60] = ""; node_attr(n, "class", cls, sizeof cls);
      printf("GRID %s cx=%d cw=%d ncol=%d gap=%d:", cls, cx, cw, ncol, gap); for (int i = 0; i < ncol; i++) printf(" %d(%d)", colw[i], tr[i]); printf(" alan=%d\n", st->garows); }
#endif
    if (st->gareas) {                                        /* adlandirilmis alanlar: satir satir yerlestir */
        int y = cy;
        for (int r = 0; r < st->garows; r++) {
            int rowh2 = 0;
            for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
                struct node *k = &nodes[c];
                if (k->tag == T_TEXT || k->st.display == D_NONE || !k->st.garea) continue;
                int c0 = -1, c1 = -1, firstrow = -1;
                for (int rr = 0; rr < st->garows && firstrow < 0; rr++)
                    for (int cc = 0; cc < 8; cc++) if (st->gareas[rr * 8 + cc] == k->st.garea) { firstrow = rr; break; }
                if (firstrow != r) continue;
                for (int cc = 0; cc < 8; cc++) if (st->gareas[r * 8 + cc] == k->st.garea) { if (c0 < 0) c0 = cc; c1 = cc; }
                if (c0 >= ncol) c0 = ncol - 1;
                if (c1 >= ncol) c1 = ncol - 1;
                int x = cx;
                for (int i = 0; i < c0; i++) x += colw[i] + gap;
                int w = gap * (c1 - c0);
                for (int i = c0; i <= c1; i++) w += colw[i];
                int pend = 0;
                struct style save = k->st;
                if (k->st.display == D_INLINE || k->st.display == D_IBLOCK) k->st.display = D_BLOCK;
                k->st.floating = 0;
                int h = layout_block(c, x, y, w, &pend, link, A_LEFT) - y;
                k->st = save;
                if (h > rowh2) rowh2 = h;
            }
            y += rowh2 + (rowh2 ? rgap : 0);
        }
        /* alani olmayan ogeler: altta tek sutun */
        for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
            struct node *k = &nodes[c];
            if (k->tag == T_TEXT || k->st.display == D_NONE || k->st.garea) continue;
            int pend = 0;
            y = layout_block(c, cx, y, cw, &pend, link, A_LEFT) + pend;
        }
        return y;
    }
    int col = 0, rowy = cy, rowh = 0, first_in_row = nitems;
    for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
        struct node *k = &nodes[c];
        if (k->tag == T_TEXT) {
            bool ws = true;
            for (int i = 0; i < k->tlen && ws; i++) ws = sp(k->text[i]);
            if (ws) continue;
        } else if (k->st.display == D_NONE) continue;
        int span = k->tag == T_TEXT ? 1 : k->st.gspan;
        if (span < 1) span = 1;
        if (span > ncol) span = ncol;
        if (col + span > ncol) {                             /* sonraki satir */
            rowy += rowh + rgap;
            rowh = 0;
            col = 0;
            first_in_row = nitems;
        }
        int x = cx;
        for (int i = 0; i < col; i++) x += colw[i] + gap;
        int w = gap * (span - 1);
        for (int i = col; i < col + span; i++) w += colw[i];
        int h;
        if (k->tag == T_TEXT) {
            struct lb *l = lb_push(x, x + w, rowy, st->align);
            walk(c, l, link, 0);
            lb_finish(l, false);
            h = l->y - rowy;
            lb_pop();
        } else {
            int pend = 0;
            struct style save = k->st;
            if (k->st.display == D_INLINE || k->st.display == D_IBLOCK) k->st.display = D_BLOCK;
            k->st.floating = 0;
            if (k->st.m[0] > 0) k->st.m[0] = 0;               /* grid ogelerinde kenar bosluklari cokmez: basitce sifirla */
            h = layout_block(c, x, rowy, w, &pend, link, A_LEFT) - rowy;
            k->st = save;
        }
        if (h > rowh) rowh = h;
        col += span;
        (void)first_in_row;
    }
    return rowy + rowh;
}

/* blok icerigi: satir ici akis + blok cocuklar */
static int layout_contents(int n, int cx, int cy, int cw, int *pending, int link) {
    const struct style *st = &nodes[n].st;
    struct lb *l = lb_push(cx, cx + cw, cy, st->align);
    if (st->display == D_FLEX && !st->flexcol) {
        for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
            if (nodes[c].tag == T_TEXT) { walk(c, l, link, 0); continue; }
            struct node *k = &nodes[c];
            if (k->st.display == D_NONE) continue;
            /* esnek ogeler yan yana: kendi display degeri (flex, block...) ic duzen icin korunur */
            if (k->tag == T_img || k->tag == T_svg || k->tag == T_input || k->tag == T_select || k->tag == T_textarea ||
                k->tag == T_br || k->tag == T_button || (k->st.display == D_INLINE && k->first < 0)) walk(c, l, link, 0);
            else if (k->st.floating) walk(c, l, link, 0);
            else {
                int i0 = nitems;
                atomic_block(c, l, link);
                (void)i0;
            }
            l->want_space = true;
        }
    } else {
        for (int c = nodes[n].first; c >= 0; c = nodes[c].next) walk(c, l, link, 0);
    }
    lb_finish(l, false);
    int y = l->y;
    *pending = l->pending;
    lb_pop();
    return y;
}

static int layout_block_i(int n, int x, int y, int availw, int *pending, int link, int palign);
static int layout_block(int n, int x, int y, int availw, int *pending, int link, int palign) {
    int sv = cur_lnode;
    cur_lnode = n;
    int r = layout_block_i(n, x, y, availw, pending, link, palign);
    cur_lnode = sv;
    return r;
}
static int layout_block_i(int n, int x, int y, int availw, int *pending, int link, int palign) {
    struct node *d = &nodes[n];
    const struct style *st = &d->st;
    if (d->tag == T_a && node_attr(n, "href", 0, 0)) {
        char h[MAX_URL];
        node_attr(n, "href", h, sizeof h);
        link = add_link(h);
    }
    int mt = st->m[0] == AUTO ? 0 : st->m[0], mb = st->m[2] == AUTO ? 0 : st->m[2];
    int ml = st->m[3] == AUTO ? 0 : st->m[3], mr = st->m[1] == AUTO ? 0 : st->m[1];
    int bl = st->b[3], br = st->b[1], bt = st->b[0], bb = st->b[2];
    int pl = st->p[3], pr = st->p[1], pt = st->p[0], pb = st->p[2];
    int col = *pending > mt ? *pending : mt;
    if (mt < 0) col = *pending + mt;
    y += col;
    *pending = 0;
    int extra = bl + br + pl + pr;
    int w = resolve_w(st, availw);
    bool auto_w = w < 0;
    if (auto_w) w = availw - ml - mr - extra;
    if (st->maxw >= 0) {
        int mw = st->mwpct ? availw * st->maxw / 100 : st->maxw;
        if (w > mw) w = mw;
    }
    if (d->tag == T_table && auto_w) {                    /* tablolar icerigine gore daralir */
        int a, b;
        measure(n, &a, &b);
        if (b - extra < w) w = b - extra;
        if (w < a - extra) w = a - extra;
        if (w > availw - ml - mr - extra) w = availw - ml - mr - extra;
    }
    if (w < 10) w = 10;
    int total = w + extra;
    if (st->m[3] == AUTO && st->m[1] == AUTO) ml = (availw - total) / 2;
    else if (st->m[3] == AUTO) ml = availw - total - mr;
    else if ((!auto_w || d->tag == T_table) && palign == A_CENTER && st->m[3] == 0) ml = (availw - total) / 2;
    if (ml < 0 && st->m[3] == AUTO) ml = 0;
    int bx = x + ml;
    int box_item = nitems;
    emit_box(n, bx, y, total, 0);
    int cx = bx + bl + pl, cy = y + bt + pt;
    int endy;
    if (d->tag == T_hr) endy = cy;
    else if (st->display == D_TABLE) endy = layout_table(n, cx, cy, w, link);
    else if (st->grid && ((st->gcols && st->gcols != 1) || (st->gareas && st->gcols))) endy = layout_grid(n, cx, cy, w, link);
    else {
        if (st->display == D_LIST) list_marker(n, cx, cy);
        int cp = 0;
        endy = layout_contents(n, cx, cy, w, &cp, link);
        if (pb + bb > 0) endy += cp;
        else if (cp > mb) mb = cp;
    }
    int h = endy - cy;
    if (st->height > h && d->tag != T_img) h = st->height;
    int bh = h + pt + pb + bt + bb;
#ifdef TB_DEBUG
    if (y < 1400 && bh >= 60) {
        char cls[80] = "";
        node_attr(n, "class", cls, sizeof cls);
        int depth = 0;
        for (int p = d->parent; p >= 0; p = nodes[p].parent) depth++;
        printf("%*s<%s class='%.50s'> y=%d h=%d w=%d disp=%d minh=%d pad=%d,%d\n", depth > 30 ? 30 : depth, "", tag_names[d->tag], cls, y, bh, total, st->display, st->height, pt, pb);
    }
#endif
    for (int k = box_item; k < nitems && k < box_item + 2; k++)
        if ((items[k].kind == IT_RECT || items[k].kind == IT_FRAME) && items[k].y == y && items[k].h == 0) items[k].h = bh;
    *pending = mb;
    return y + bh;
}

/* atomik satir ici kutu (inline-block, esnek oge) */
static void atomic_block_i(int n, struct lb *l, int link);
static void atomic_block(int n, struct lb *l, int link) { int sv = cur_lnode; cur_lnode = n; atomic_block_i(n, l, link); cur_lnode = sv; }
static void atomic_block_i(int n, struct lb *l, int link) {
    const struct style *st = &nodes[n].st;
    if (!l->nfr) lb_line_start(l);
    int avail = l->cr - l->cl;
    int a, b;
    measure(n, &a, &b);
    int ext = st->p[1] + st->p[3] + st->b[1] + st->b[3];
    int mlr = (st->m[1] > 0 ? st->m[1] : 0) + (st->m[3] > 0 ? st->m[3] : 0);
    int w = resolve_w(st, avail);
    int total;
    if (w >= 0) total = w + ext + mlr;
    else {
        total = b;
        if (total > avail) total = a > avail ? a : avail;
        if (total < a) total = a;
    }
    if (total > avail && l->nfr) lb_finish(l, false);
    if (l->nfr && l->x + total > l->cr) lb_finish(l, false);
    if (l->want_space && l->nfr) l->x += text_w(" ", 1, st->font);
    lb_line_start(l);
    int i0 = nitems;
    int pend = 0;
    struct style save = *st;
    if (nodes[n].st.m[0] == AUTO) nodes[n].st.m[0] = 0;
    if (nodes[n].st.m[1] == AUTO) nodes[n].st.m[1] = 0;
    if (nodes[n].st.m[3] == AUTO) nodes[n].st.m[3] = 0;
    int endy = layout_block(n, l->x, l->y, total, &pend, link, A_LEFT);
    nodes[n].st = save;
    int h = endy - l->y + pend;
    lb_frag(l, i0, nitems, total, h, h);
    l->want_space = false;
    l->run = -1;
}

static void scale_cache(struct pimg *p, int w, int h) {
    if ((w == p->w && h == p->h) || (p->sw == w && p->sh == h)) return;
    free(p->sc);
    if (p->svg) {                                               /* vektor: hedef boyutta yeniden ciz */
        p->sc = codec_render_svg(p->svg, p->svglen, w, h, p->svgcol);
        if (p->sc) { p->sw = w; p->sh = h; }
        return;
    }
    p->sc = malloc((size_t)w * h * 4);
    if (p->sc) {
        codec_blit_bilinear(p->sc, w, 0, 0, w, h, 0, 0, w, h, p->px, p->w, p->h);
        p->sw = w; p->sh = h;
    }
}

static void place_image(int n, struct lb *l, int link) {
    const struct style *st = &nodes[n].st;
    int w, h;
    if (!l->nfr) lb_line_start(l);
    int avail = l->cr - l->cl;
    if (!img_dims(n, &w, &h)) {
        char alt[200];
        if (node_attr(n, "alt", alt, sizeof alt) && alt[0] && nodes[n].img >= 0 && imgs[nodes[n].img].state == 2) {
            struct style ts = *st;
            ts.color = 0xFF6E6E73;
            lb_text(l, &ts, alt, (int)strlen(alt), link, 0);
        }
        return;
    }
    struct pimg *p = nodes[n].img >= 0 ? &imgs[nodes[n].img] : 0;
    if (st->wpct) { w = avail * st->width / 100; h = p && p->w ? w * p->h / p->w : h; }
    if (st->maxw >= 0) { int mw = st->mwpct ? avail * st->maxw / 100 : st->maxw; if (w > mw) { h = h * mw / w; w = mw; } }
    if (w > avail) { h = h * avail / w; w = avail; }
    if (w < 1 || h < 1) return;
#ifdef TB_DEBUG
    printf("YERLES img%d %dx%d y=%d wpct=%d width=%d height=%d maxw=%d disp=%d\n", nodes[n].img, w, h, l->y, st->wpct, st->width, st->height, st->maxw, st->display);
#endif
    bool block = st->display == D_BLOCK;
    if (st->floating && !block) {                               /* kayan gorsel */
        int x = st->floating == 2 ? l->cr - w : l->cl;
        if (p && p->state == 1) {
            int k = add_item(IT_IMG, x, l->y, w, h, 0);
            if (k >= 0) { items[k].ref = nodes[n].img; items[k].link = link; }
            scale_cache(p, w, h);
        }
        if (nfloats < 96) floats[nfloats++] = (struct fbox){x - 2, x + w + 2, l->y, l->y + h + 6, st->floating};
        if (!l->nfr) { lb_edges(l); l->x = l->cl; }
        return;
    }
    if (block) lb_finish(l, false);
    else {
        if (l->nfr && l->x + w > l->cr) lb_finish(l, false);
        if (l->want_space && l->nfr) l->x += 4;
    }
    lb_line_start(l);
    int x = l->x + (st->m[3] > 0 ? st->m[3] : 0);
    if (block && st->m[3] == AUTO) x = l->cl + (avail - w) / 2;
    int k;
    if (p && p->state == 1) {
        k = add_item(IT_IMG, x, l->y, w, h, 0);
        if (k >= 0) items[k].ref = nodes[n].img;
        scale_cache(p, w, h);
    } else k = add_item(IT_RECT, x, l->y, w, h, p && p->state == 0 ? 0xFFEDEDF0 : 0);   /* yukleniyor: gri */
    if (k >= 0) items[k].link = link;
    if (block) { l->y += h + (st->m[2] > 0 ? st->m[2] : 0); lb_edges(l); l->x = l->cl; }
    else { lb_frag(l, k, k + 1, w + (x - l->x), h, h); l->want_space = false; l->run = -1; }
}

static void place_ctl(int n, struct lb *l) {
    int w, h;
    ctl_size(n, &w, &h);
    if (!l->nfr) lb_line_start(l);
    if (w > l->cr - l->cl) w = l->cr - l->cl;
    if (l->nfr && l->x + w > l->cr) lb_finish(l, false);
    if (l->want_space && l->nfr) l->x += 4;
    lb_line_start(l);
    if (nctls >= MAX_CTLS) return;
    int ci = nctls++;
    ctls[ci].node = n;
    ctls[ci].form = form_of(n);
    ctls[ci].kind = ctl_kind(n);
    int k = add_item(IT_CTL, l->x, l->y + 2, w, h, 0);
    if (k < 0) return;
    items[k].ref = ci;
    items[k].font = (uint8_t)nodes[n].st.font;
    lb_frag(l, k, k + 1, w + 2, h + 4, h);
    l->want_space = false;
    l->run = -1;
}

static void walk_i(int n, struct lb *l, int link, uint32_t ibg);
static void walk(int n, struct lb *l, int link, uint32_t ibg) { int sv = cur_lnode; cur_lnode = n; walk_i(n, l, link, ibg); cur_lnode = sv; }
static void walk_i(int n, struct lb *l, int link, uint32_t ibg) {
    struct node *d = &nodes[n];
    if (d->tag == T_TEXT) {
        if (d->parent >= 0) lb_text(l, &nodes[d->parent].st, d->text, d->tlen, link, ibg);
        return;
    }
    const struct style *st = &d->st;
    if (st->display == D_NONE) return;
    if (d->tag == T_br) { lb_finish(l, true); return; }
    if (d->tag == T_wbr) return;
    if (d->tag == T_img || d->tag == T_svg) { if (!st->hidden) place_image(n, l, link); return; }
    if (d->tag == T_input || d->tag == T_textarea || d->tag == T_select) { if (!st->hidden) place_ctl(n, l); return; }
    if (d->tag == T_button) {                                   /* icerikli dugme: kutu olarak, tiklanabilir */
        int ci = nctls < MAX_CTLS ? nctls++ : -1;
        if (ci >= 0) { ctls[ci].node = n; ctls[ci].form = form_of(n); ctls[ci].kind = CT_BUTTON; }
        struct style save = d->st;
        if (!(d->st.bg >> 24)) d->st.bg = 0xFFEFEFF4;
        if (!d->st.b[0]) { for (int i = 0; i < 4; i++) d->st.b[i] = 1; d->st.bcolor = 0xFFB4B4BC; }
        if (!d->st.radius) d->st.radius = 6;
        int i0 = nitems;
        atomic_block(n, l, link);
        d->st = save;
        if (ci >= 0)
            for (int q = i0; q < nitems; q++) if (items[q].kind == IT_RECT) { items[q].kind = IT_CTL; items[q].ref = ci; items[q].col = 0; break; }
        return;
    }
    if (d->tag == T_a && node_attr(n, "href", 0, 0)) {
        char h[MAX_URL];
        node_attr(n, "href", h, sizeof h);
        link = add_link(h);
    }
    int disp = st->display;
    if (st->floating && disp != D_INLINE && disp != D_CONTENTS) { place_float(n, l, link); return; }
    switch (disp) {
    case D_BLOCK: case D_LIST: case D_TABLE: case D_FLEX: case D_ROW: case D_CELL: case D_RGROUP:
        lb_finish(l, false);
        l->y = layout_block(n, l->left, l->y, l->right - l->left, &l->pending, link, l->align);
        l->line_min = 0;
        lb_edges(l);
        l->x = l->cl;
        return;
    case D_IBLOCK:
        atomic_block(n, l, link);
        return;
    default: {
        uint32_t bg = (st->bg >> 24) >= 0x10 ? st->bg : ibg;
        int padl = st->p[3] + st->b[3] + (st->m[3] > 0 ? st->m[3] : 0), padr = st->p[1] + st->b[1] + (st->m[1] > 0 ? st->m[1] : 0);
        if (padl && l->nfr) { if (l->want_space) { l->x += text_w(" ", 1, st->font); l->want_space = false; } l->x += padl; }
        for (int c = d->first; c >= 0; c = nodes[c].next) walk(c, l, link, bg);
        if (padr && l->nfr) l->x += padr;
        l->run = -1;
    }
    }
}

/* kayan blok: kenara yerlestir, dislama alani ekle; satirlar etrafindan akar */
static void place_float_i(int n, struct lb *l, int link);
static void place_float(int n, struct lb *l, int link) { int sv = cur_lnode; cur_lnode = n; place_float_i(n, l, link); cur_lnode = sv; }
static void place_float_i(int n, struct lb *l, int link) {
    const struct style *st = &nodes[n].st;
    if (!l->nfr) lb_line_start(l);
    int full = l->right - l->left, avail = l->cr - l->cl;
    int a, b;
    measure(n, &a, &b);
    int ext = st->p[1] + st->p[3] + st->b[1] + st->b[3];
    int mlr = (st->m[1] > 0 ? st->m[1] : 0) + (st->m[3] > 0 ? st->m[3] : 0);
    int w = resolve_w(st, full);
    int total = w >= 0 ? w + ext + mlr : (b < avail ? b : (a > avail ? a : avail));
    if (total > full) total = full;
    if (total > avail * 3 / 4 && full - total < 120) {          /* dar alanda kayma yerine blok gibi */
        lb_finish(l, false);
        int pend = l->pending;
        struct style save = nodes[n].st;
        nodes[n].st.floating = 0;
        l->y = layout_block(n, l->left, l->y, full, &pend, link, l->align);
        nodes[n].st = save;
        l->pending = pend;
        lb_edges(l);
        l->x = l->cl;
        return;
    }
    int x = st->floating == 2 ? l->cr - total : l->cl;
    int y = l->y;
    int pend = 0;
    struct style save = nodes[n].st;
    for (int i = 0; i < 4; i++) if (nodes[n].st.m[i] == AUTO) nodes[n].st.m[i] = 0;
    nodes[n].st.floating = 0;
    int endy = layout_block(n, x, y, total, &pend, link, A_LEFT);
    nodes[n].st = save;
    if (nfloats < 96) floats[nfloats++] = (struct fbox){x, x + total, y, endy + pend, save.floating};
    if (!l->nfr) { lb_edges(l); l->x = l->cl; }
}

/* ---- tablo */
static int layout_table(int n, int x, int y, int w, int link) {
    int rows[512], nr = 0;
    for (int c = nodes[n].first; c >= 0 && nr < 512; c = nodes[c].next) {
        if (nodes[c].tag == T_TEXT || nodes[c].st.display == D_NONE) continue;
        if (nodes[c].tag == T_tr || nodes[c].st.display == D_ROW) rows[nr++] = c;
        else if (nodes[c].st.display == D_RGROUP || nodes[c].tag == T_tbody || nodes[c].tag == T_thead || nodes[c].tag == T_tfoot)
            for (int r = nodes[c].first; r >= 0 && nr < 512; r = nodes[r].next)
                if (nodes[r].tag != T_TEXT && (nodes[r].tag == T_tr || nodes[r].st.display == D_ROW) && nodes[r].st.display != D_NONE) rows[nr++] = r;
    }
    int sp = nodes[n].st.collapse ? 0 : attr_int(n, "cellspacing", 2);
    if (sp < 0) sp = 0;
    if (sp > 20) sp = 20;
    for (int c = nodes[n].first; c >= 0; c = nodes[c].next)           /* basliklar */
        if (nodes[c].tag == T_caption && nodes[c].st.display != D_NONE) {
            int pend = 0;
            struct style s = nodes[c].st;
            nodes[c].st.align = A_CENTER;
            y = layout_block(c, x, y, w, &pend, link, A_CENTER);
            nodes[c].st = s;
        }
    enum { MAXC = 48 };
    int cmin[MAXC], cmax[MAXC], cw[MAXC], cpct[MAXC], ncol = 0;
    memset(cmin, 0, sizeof cmin); memset(cmax, 0, sizeof cmax); memset(cpct, 0, sizeof cpct);
    for (int r = 0; r < nr; r++) {
        int ci = 0;
        for (int c = nodes[rows[r]].first; c >= 0 && ci < MAXC; c = nodes[c].next) {
            if (nodes[c].tag == T_TEXT || nodes[c].st.display == D_NONE) continue;
            int span = attr_int(c, "colspan", 1);
            if (span < 1) span = 1;
            if (ci + span > MAXC) span = MAXC - ci;
            int a, b;
            measure(c, &a, &b);
            const struct style *cs = &nodes[c].st;
            if (cs->width >= 0 && cs->wpct && span == 1) cpct[ci] = cs->width;
            else if (cs->width >= 0 && span == 1) { int fw = cs->width + cs->p[1] + cs->p[3]; if (fw > a) a = fw; b = a; }
            if (span == 1) { if (a > cmin[ci]) cmin[ci] = a; if (b > cmax[ci]) cmax[ci] = b; }
            else {
                int sa = 0, sb = 0;
                for (int k = ci; k < ci + span; k++) { sa += cmin[k]; sb += cmax[k]; }
                if (a > sa) for (int k = ci; k < ci + span; k++) cmin[k] += (a - sa) / span;
                if (b > sb) for (int k = ci; k < ci + span; k++) cmax[k] += (b - sb) / span;
            }
            ci += span;
        }
        if (ci > ncol) ncol = ci;
    }
    if (!ncol) return y;
    int avail = w - sp * (ncol + 1);
    if (avail < ncol * 4) avail = ncol * 4;
    for (int i = 0; i < ncol; i++) if (cpct[i]) { int pw = avail * cpct[i] / 100; if (pw > cmin[i]) cmin[i] = cmax[i] = pw; }
    int smin = 0, smax = 0;
    for (int i = 0; i < ncol; i++) { if (cmax[i] < cmin[i]) cmax[i] = cmin[i]; smin += cmin[i]; smax += cmax[i]; }
    bool fixed = nodes[n].st.width >= 0;
    if (smax <= avail) {
        for (int i = 0; i < ncol; i++) cw[i] = cmax[i];
        if (fixed && smax > 0) { int extra = avail - smax; for (int i = 0; i < ncol; i++) cw[i] += (int)((long)extra * cmax[i] / smax); }
    } else if (smin >= avail) {
        for (int i = 0; i < ncol; i++) cw[i] = cmin[i];
    } else {
        long span = smax - smin;
        for (int i = 0; i < ncol; i++) cw[i] = cmin[i] + (int)((long)(cmax[i] - cmin[i]) * (avail - smin) / (span ? span : 1));
    }
    int ry = y + sp;
    struct { int node, i0, i1, h, top; } cells[MAXC];
    for (int r = 0; r < nr; r++) {
        int row_bg = nitems;
        emit_box(rows[r], x, ry, w, 0);
        int cx = x + sp, ci = 0, rowh = 0, ncell = 0;
        for (int c = nodes[rows[r]].first; c >= 0 && ci < ncol; c = nodes[c].next) {
            if (nodes[c].tag == T_TEXT || nodes[c].st.display == D_NONE) continue;
            int span = attr_int(c, "colspan", 1);
            if (span < 1) span = 1;
            if (ci + span > ncol) span = ncol - ci;
            int cwid = 0;
            for (int k = ci; k < ci + span; k++) cwid += cw[k];
            cwid += sp * (span - 1);
            int pend = 0;
            struct style save = nodes[c].st;
            nodes[c].st.m[0] = nodes[c].st.m[1] = nodes[c].st.m[2] = nodes[c].st.m[3] = 0;
            nodes[c].st.width = -1;
            nodes[c].st.floating = 0;
            int i0 = nitems;
            int bot = layout_block(c, cx, ry, cwid, &pend, link, A_LEFT);
            nodes[c].st = save;
            int h = bot - ry;
            if (save.height > h) h = save.height;
            if (h > rowh) rowh = h;
            if (ncell < MAXC) {
                cells[ncell].node = c; cells[ncell].i0 = i0; cells[ncell].i1 = nitems; cells[ncell].h = h;
                cells[ncell].top = save.valign_top || nodes[rows[r]].st.valign_top;
                ncell++;
            }
            cx += cwid + sp;
            ci += span;
        }
        for (int k = 0; k < ncell; k++) {
            int dy = cells[k].top ? 0 : (rowh - cells[k].h) / 2;
            for (int q = cells[k].i0; q < cells[k].i1; q++) {
                if ((items[q].kind == IT_RECT || items[q].kind == IT_FRAME) && q < cells[k].i0 + 2 && items[q].y == ry) { items[q].h = rowh; continue; }
                items[q].y += dy;
            }
        }
        for (int k = row_bg; k < row_bg + 2 && k < nitems; k++)
            if ((items[k].kind == IT_RECT || items[k].kind == IT_FRAME) && items[k].h == 0) items[k].h = rowh;
        ry += rowh + sp;
    }
    return ry;
}

static void layout_document(void) {
    layout_gen++;
    nitems = 0;
    itext_used = 0;
    nlinks = 0;
    nctls = 0;
    lbdepth = 0;
    nfloats = 0;
    memset(wcache, 0, sizeof wcache);
    view_w = win->w - SB_W;
    if (view_source) {
        struct style st;
        memset(&st, 0, sizeof st);
        st.font = FONT_MONO; st.color = 0xFF1D1D1F; st.ws = WS_PRE; st.fs = 13;
        struct lb *l = lb_push(12, view_w - 12, 10, A_LEFT);
        lb_text(l, &st, html, html_len > (1 << 20) ? 1 << 20 : html_len, -1, 0);
        lb_finish(l, false);
        doc_h = l->y + 20;
        lb_pop();
        return;
    }
    int pend = 0;
    int y = layout_block(html_node, 0, 0, view_w, &pend, -1, A_LEFT);
    for (int i = 0; i < nfloats; i++) if (floats[i].y1 > y) y = floats[i].y1;
    doc_h = y + pend + 16;
}

/* ================================================================ sayfa yukleme */
static void fetch_stylesheets(void) {
    int fetched = 0;
    long css_bytes = 0;
    char rel[64], href[MAX_URL], u[MAX_URL], media[128];
    for (int n = 0; n < nnodes; n++) {
        if (nodes[n].tag == T_style && nodes[n].first >= 0) {
            if (node_attr(n, "media", media, sizeof media) && !media_ok(media, media + strlen(media))) continue;
            for (int c = nodes[n].first; c >= 0; c = nodes[c].next)
                if (nodes[c].tag == T_TEXT) parse_css(nodes[c].text, nodes[c].tlen);
            continue;
        }
        if (nodes[n].tag != T_link || fetched >= 24 || css_bytes > (3L << 20)) continue;
        if (!node_attr(n, "rel", rel, sizeof rel) || !istr(rel, "stylesheet") || istr(rel, "alternate")) continue;
        if (node_attr(n, "media", media, sizeof media) && !media_ok(media, media + strlen(media))) continue;
        if (!node_attr(n, "href", href, sizeof href)) continue;
        resolve_url(base_url, href, u, sizeof u);
        if (!istarts(u, "http")) continue;
        snprintf(status_msg, sizeof status_msg, "Stil dosyası %d yükleniyor: %s", fetched + 1, u);
        draw();
        struct http_resp r;
        int rc = net_get(u, &r, 1L << 20);
        if (rc == 0 && r.status == 200 && r.len) {
            char *css = aalloc((int)r.len + 1);
            if (css) { memcpy(css, r.body, (size_t)r.len); parse_css(css, (int)r.len); css_bytes += r.len; }
        }
        http_free(&r);
        fetched++;
    }
}

static void reset_css(void) {
    nsels = ndecls = 0;
    css_order = 0;
    memset(root_vars, 0, sizeof root_vars);
    for (int i = 0; i < 1024; i++) bucket_id[i] = bucket_cls[i] = -1;
    for (int i = 0; i < T_COUNT; i++) bucket_tag[i] = -1;
    bucket_any = -1;
}

static void set_doc(const char *body, long len, const char *ctype) {
    if (len > MAX_HTML - 1) len = MAX_HTML - 1;
    int cs = charset_of(ctype, body, (int)len);
    if (cs) {
        static char *conv;
        if (!conv) conv = malloc(MAX_HTML);
        if (conv) {
            long n = len > MAX_HTML / 3 ? MAX_HTML / 3 : len;
            html_len = to_utf8((const uint8_t *)body, (int)n, conv, MAX_HTML, cs);
            memcpy(html, conv, (size_t)html_len + 1);
            return;
        }
    }
    memmove(html, body, (size_t)len);
    html[len] = 0;
    html_len = (int)len;
}

/* HTML'e guvenli metin ekle */
static int esc_html(char *out, int max, const char *s) {
    int o = 0;
    for (; *s && o < max - 8; s++) {
        if (*s == '<') { memcpy(out + o, "&lt;", 4); o += 4; }
        else if (*s == '>') { memcpy(out + o, "&gt;", 4); o += 4; }
        else if (*s == '&') { memcpy(out + o, "&amp;", 5); o += 5; }
        else if (*s == '"') { memcpy(out + o, "&quot;", 6); o += 6; }
        else out[o++] = *s;
    }
    out[o] = 0;
    return o;
}

static void set_message_page(const char *title, const char *body_html) {
    char *buf = malloc(8192);
    if (!buf) return;
    int n = snprintf(buf, 8192,
        "<html><head><title>%s</title><style>body{font-family:sans-serif;margin:40px;max-width:720px}"
        "h1{color:#1d1d1f}p{color:#3a3a3c}.k{background:#f2f2f7;padding:12px;border-radius:8px}"
        ".w{background:#fff4e5;border:1px solid #ffb74d;padding:14px;border-radius:8px}</style></head>"
        "<body><h1>%s</h1>%s<p><a href=\"about:baslangic\">Başlangıç sayfası</a></p></body></html>", title, title, body_html);
    set_doc(buf, n, "utf-8");
    free(buf);
}

static void build_about_home(void) {
    char buf[6000];
    int n = snprintf(buf, sizeof buf,
        "<html><head><title>Başlangıç</title><style>"
        "body{margin:0;font-family:sans-serif;background:#f5f5f7;color:#1d1d1f}"
        ".hero{background:#1d3b8a;color:white;padding:36px 40px}"
        ".hero h1{margin:0 0 6px 0;font-size:28px}.hero p{margin:0;color:#d6e0ff}"
        ".wrap{padding:20px 40px;max-width:900px}"
        "form{margin:18px 0}input[type=text]{width:420px}"
        ".grid{display:flex}.card{background:white;border:1px solid #e0e0e5;border-radius:10px;padding:12px 16px;margin:0 12px 12px 0;width:180px}"
        ".card a{font-weight:bold;text-decoration:none}.card p{margin:4px 0 0 0;color:#6e6e73;font-size:13px}"
        "</style></head><body>"
        "<div class=\"hero\"><h1>Lumanov Tarayıcı</h1><p>HTTPS (TLS 1.3 + kök sertifika doğrulaması) • HTML • CSS • görseller • formlar — sıfırdan yazıldı</p></div>"
        "<div class=\"wrap\">"
        "<form action=\"https://www.bing.com/search\" method=\"get\"><input type=\"text\" name=\"q\" placeholder=\"Web'de ara (ya da adres çubuğuna yaz)\"> <input type=\"submit\" value=\"Ara\"></form>"
        "<h2>Sık kullanılanlar</h2><div class=\"grid\">"
        "<div class=\"card\"><a href=\"https://tr.wikipedia.org/wiki/Anasayfa\">Vikipedi</a><p>Özgür ansiklopedi</p></div>"
        "<div class=\"card\"><a href=\"https://news.ycombinator.com/\">Hacker News</a><p>Teknoloji haberleri</p></div>"
        "<div class=\"card\"><a href=\"https://www.bing.com/\">Bing</a><p>Arama</p></div>"
        "<div class=\"card\"><a href=\"https://example.com/\">example.com</a><p>Örnek alan adı</p></div>"
        "<div class=\"card\"><a href=\"http://info.cern.ch/\">info.cern.ch</a><p>İlk web sitesi</p></div>"
        "<div class=\"card\"><a href=\"%s\">Yerel rehber</a><p>file:// belgesi</p></div>"
        "<div class=\"card\"><a href=\"about:sistem\">Sistem özeti</a><p>Canlı çekirdek bilgisi</p></div>"
        "<div class=\"card\"><a href=\"%s\">JavaScript demo</a><p>Sayaç, saat, yapılacaklar</p></div>"
        "</div>"
        "<p style=\"color:#6e6e73;font-size:13px\">HTTPS bağlantılarında sunucu sertifikası /etc/sertifikalar.lca kök deposuyla doğrulanır. "
        "JavaScript, sıfırdan yazılan LumanovJS yorumlayıcısıyla çalışır (sekmeler: Ctrl+T / Ctrl+W, orta tık = yeni sekme).</p>"
        "</div></body></html>", guide_url, js_demo_url);
    set_doc(buf, n, "utf-8");
}

static void build_about_system(void) {
    struct lum_sysinfo si;
    struct lum_fsinfo fi;
    struct lum_netinfo ni;
    sysinfo(&si);
    fsinfo(&fi);
    memset(&ni, 0, sizeof ni);
    net_info(&ni);
    char ram_u[16], ram_t[16], dsk_f[16], ip[16], gw[16], rx[16], tx[16], buf[4096];
    format_size(si.mem_total - si.mem_free, ram_u, sizeof ram_u);
    format_size(si.mem_total, ram_t, sizeof ram_t);
    format_size(fi.free_blocks * fi.block_size, dsk_f, sizeof dsk_f);
    ip_to_str(ni.ip, ip);
    ip_to_str(ni.gw, gw);
    format_size(ni.rx_bytes, rx, sizeof rx);
    format_size(ni.tx_bytes, tx, sizeof tx);
    int n = snprintf(buf, sizeof buf,
        "<html><head><title>Sistem Özeti</title><style>body{font-family:sans-serif;margin:30px}"
        "table{border-collapse:collapse;width:640px}td,th{border:1px solid #d0d0d6;padding:6px 10px;text-align:left}"
        "th{background:#f2f2f7}</style></head><body><h1>LumanovOS " LUM_VERSION " — canlı sistem raporu</h1>"
        "<table><tr><th>Bileşen</th><th>Değer</th></tr>"
        "<tr><td>İşlemci</td><td>%s (~%u MHz)</td></tr><tr><td>Bellek</td><td>%s / %s</td></tr>"
        "<tr><td>Dosya sistemi</td><td>%s (%s) — %s boş</td></tr><tr><td>Ağ</td><td>%s — IP %s, geçit %s</td></tr>"
        "<tr><td>Trafik</td><td>alınan %s, gönderilen %s</td></tr><tr><td>Görevler</td><td>%u</td></tr></table>"
        "<p><a href=\"about:baslangic\">← Başlangıç</a></p></body></html>",
        si.cpu_brand, si.cpu_mhz, ram_u, ram_t, fi.label, fi.device, dsk_f, ni.present ? ni.driver : "yok",
        ni.configured ? ip : "-", ni.configured ? gw : "-", rx, tx, si.tasks);
    set_doc(buf, n, "utf-8");
}

static void update_title(void) {
    char wt[96];
    if (!page_title[0]) snprintf(wt, sizeof wt, "Tarayıcı");
    else snprintf(wt, sizeof wt, "%s — Tarayıcı", page_title);
    ui_title(win, wt);
}

static void set_url_field(void);
#include "tarayici_js.h"
static void js_follow_nav(void);

/* JS DOM degistirdiyse: stil + yerlesim + yeni gorseller */
static void js_after_event(void) {
    if (!dom_dirty) return;
    dom_dirty = false;
    cascade_all();
    init_ctl_values();
    int before = nimgs;
    /* yeni/degisen <img>: listeyi sifirlamadan ekle */
    for (int n = 0; n < nnodes; n++) if (nodes[n].tag == T_img && nodes[n].img >= 0 && nodes[n].img < nimgs) {}
    {
        int keep = nimgs;
        static struct pimg saved[MAX_IMGS];
        memcpy(saved, imgs, sizeof(struct pimg) * (size_t)keep);
        collect_images();
        /* ayni URL'li eski kayitlar: cozulmus pikselleri koru */
        for (int i = 0; i < nimgs; i++)
            for (int k = 0; k < keep; k++)
                if (saved[k].url && imgs[i].url && !strcmp(saved[k].url, imgs[i].url) && saved[k].state) { imgs[i] = saved[k]; saved[k].state = -1; break; }
        for (int k = 0; k < keep; k++) if (saved[k].state != -1) { free(saved[k].px); free(saved[k].sc); if (saved[k].owned) free(saved[k].svg); }
    }
    collect_inline_svgs();
    layout_document();
    bool need = false;
    for (int i = 0; i < nimgs; i++) if (!imgs[i].state) need = true;
    (void)before;
    if (need) { fetch_images(); layout_document(); }
}

static void prepare_page(void) {
    arena_used = 0;
    free_images();
    html_parse();
    snprintf(base_url, sizeof base_url, "%s", cur_url);
    refresh_url[0] = 0;
    char v[MAX_URL];
    for (int n = 0; n < nnodes && n < 4000; n++) {
        if (nodes[n].tag == T_base && node_attr(n, "href", v, sizeof v)) resolve_url(cur_url, v, base_url, sizeof base_url);
        if (nodes[n].tag == T_meta && node_attr(n, "http-equiv", v, 32) && ieqn(v, "refresh", 7) && node_attr(n, "content", v, sizeof v)) {
            const char *u = istr(v, "url=");
            if (u && atoi(v) <= 5) {
                u += 4;
                while (*u == '\'' || *u == '"' || *u == ' ') u++;
                char t[MAX_URL];
                snprintf(t, sizeof t, "%s", u);
                int l = (int)strlen(t);
                while (l && (t[l - 1] == '\'' || t[l - 1] == '"')) t[--l] = 0;
                resolve_url(cur_url, t, refresh_url, sizeof refresh_url);
            }
        }
    }
    view_w = win->w - SB_W;
    js_page_init();
    if (J && !view_source) {
        uint64_t jt0 = uptime_ms();
        js_run_scripts();
        dom_dirty = false;
#ifdef TB_DEBUG
        printf("JS: %d betik, %d hata, %lu ms %s\n", js_ran, js_errors, uptime_ms() - jt0, js_last_err);
#else
        (void)jt0;
#endif
    }
    reset_css();
    fetch_stylesheets();
    cascade_all();
    init_ctl_values();
    collect_images();
    collect_inline_svgs();
    layout_document();
    focus_ctl = -1;
}

static void push_history(void) {
    if (hist_pos + 1 < MAX_HIST) hist_pos++;
    else memmove(history[0], history[1], (MAX_HIST - 1) * sizeof history[0]);
    snprintf(history[hist_pos], sizeof history[0], "%s", cur_url);
    nhist = hist_pos + 1;
}

static void set_url_field(void) {
    snprintf(url_field.text, sizeof url_field.text, "%s", cur_url);
    url_field.len = (int)strlen(url_field.text);
}

static void load_file(const char *path) {
    char p[MAX_URL];
    snprintf(p, sizeof p, "%s", path);
    char *hh = strchr(p, '#');
    if (hh) *hh = 0;
    struct lum_stat stt;
    char esc[MAX_URL * 2], tmp[2 * MAX_URL];
    if (stat(p, &stt) == 0 && stt.type == FT_DIR) {                   /* dizin listesi */
        char *buf = malloc(65536);
        if (!buf) return;
        esc_html(esc, sizeof esc, p);
        int n = snprintf(buf, 65536, "<html><head><title>%s</title></head><body><h1>%s</h1><ul>", esc, esc);
        struct lum_dirent de;
        for (int i = 0; readdir(p, i, &de) > 0 && n < 60000; i++)
            n += snprintf(buf + n, (size_t)(65536 - n), "<li><a href=\"file://%s%s%s%s\">%s%s</a></li>", p,
                          p[strlen(p) - 1] == '/' ? "" : "/", de.name, de.type == FT_DIR ? "/" : "", de.name, de.type == FT_DIR ? "/" : "");
        n += snprintf(buf + n, (size_t)(65536 - n), "</ul></body></html>");
        set_doc(buf, n, "utf-8");
        free(buf);
        return;
    }
    int fd = open(p, O_RDONLY);
    if (fd < 0) {
        esc_html(esc, sizeof esc, p);
        snprintf(tmp, sizeof tmp, "<p class=\"k\"><code>%s</code>: %s</p>", esc, strerror(fd));
        set_message_page("Dosya açılamadı", tmp);
        return;
    }
    char *buf = malloc(MAX_HTML);
    long n = buf ? read(fd, buf, MAX_HTML - 1) : -1;
    close(fd);
    if (!buf) return;
    if (n < 0) n = 0;
    buf[n] = 0;
    const char *ext = strrchr(p, '.');
    if (ext && (istarts(ext, ".jpg") || istarts(ext, ".png") || istarts(ext, ".jpeg") || istarts(ext, ".bmp") || istarts(ext, ".qoi"))) {
        int k = snprintf(tmp, sizeof tmp, "<html><head><title>%s</title></head><body style=\"margin:0;background:#202024\"><center><img src=\"%s\"></center></body></html>", p, cur_url);
        set_doc(tmp, k, "utf-8");
    } else if (ext && (istarts(ext, ".txt") || !strcmp(ext, ".c") || !strcmp(ext, ".h") || istarts(ext, ".conf"))) {
        char *b2 = malloc((size_t)n * 6 + 256);
        if (b2) {
            int k = snprintf(b2, 256, "<html><head><title>%s</title></head><body><pre>", p);
            k += esc_html(b2 + k, (int)(n * 6 + 128), buf);
            k += snprintf(b2 + k, 32, "</pre></body></html>");
            set_doc(b2, k, "utf-8");
            free(b2);
        }
    } else set_doc(buf, n, 0);
    free(buf);
}


/* ================================================================ indirmeler */
static bool is_download(const struct http_resp *r) {
    if (istr(r->disp, "attachment")) return true;
    const char *t = r->type;
    if (!t[0] || istarts(t, "text/") || istarts(t, "image/")) return false;
    if (istr(t, "html") || istr(t, "xml") || istr(t, "json") || istr(t, "javascript")) return false;
    return true;                                    /* application/zip, pdf, octet-stream, video ... */
}

static void dl_progress(long got, long total, void *ctx) {
    static long last;
    (void)ctx;
    if (got - last < (256 << 10) && got != total) return;
    last = got;
    char a[16], b[16];
    format_size((uint64_t)got, a, sizeof a);
    if (total > 0) { format_size((uint64_t)total, b, sizeof b); snprintf(status_msg, sizeof status_msg, "İndiriliyor: %s / %s (%%%ld)", a, b, got * 100 / total); }
    else snprintf(status_msg, sizeof status_msg, "İndiriliyor: %s", a);
    draw();
}

static void download_name(const struct http_resp *r, char *out, int max) {
    char nm[128] = "";
    const char *f = istr(r->disp, "filename=");
    if (f) {
        f += 9;
        if (*f == '"') f++;
        int k = 0;
        while (*f && *f != '"' && *f != ';' && k < (int)sizeof nm - 1) nm[k++] = *f++;
        nm[k] = 0;
    }
    if (!nm[0]) {
        const char *u = r->url, *q = strchr(u, '?');
        int ul = q ? (int)(q - u) : (int)strlen(u);
        int st = ul;
        while (st > 0 && u[st - 1] != '/') st--;
        if (ul - st > 0 && ul - st < (int)sizeof nm) { memcpy(nm, u + st, (size_t)(ul - st)); nm[ul - st] = 0; }
        char dec[128];
        urldec(nm, dec, sizeof dec);
        snprintf(nm, sizeof nm, "%s", dec);
    }
    /* guvenli ad: yol ayiricilari ve denetim karakterleri yok */
    int k = 0;
    for (const char *p = nm; *p && k < max - 1; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':') continue;
        out[k++] = (char)ch;
    }
    out[k] = 0;
    if (!k || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, (size_t)max, "indirilen");
}

/* yaniti ~/İndirilenler'e yaz, sonuc sayfasini goster */
static void save_download(const struct http_resp *r) {
    char dir[160], name[128], path[320], msg[1200], ep[700];
    snprintf(dir, sizeof dir, "%s/İndirilenler", home_dir());
    mkdir(dir);
    download_name(r, name, sizeof name);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    /* var olani ezme: ad (2), ad (3) ... */
    for (int i = 2; i < 100; i++) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) break;
        close(fd);
        const char *dot = strrchr(name, '.');
        int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
        snprintf(path, sizeof path, "%s/%.*s (%d)%s", dir, stem, name, i, dot && dot != name ? dot : "");
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    long w = -1;
    if (fd >= 0) { w = r->len > 0 ? write(fd, r->body, (size_t)r->len) : 0; close(fd); }
    char sz[16];
    format_size((uint64_t)(r->len > 0 ? r->len : 0), sz, sizeof sz);
    esc_html(ep, sizeof ep, path);
    if (fd < 0 || w != r->len) {
        snprintf(msg, sizeof msg, "<p class=\"k\"><b>Dosya kaydedilemedi.</b></p><p><code>%s</code></p>", ep);
        set_message_page("İndirme başarısız", msg);
        snprintf(status_msg, sizeof status_msg, "İndirme başarısız");
    } else {
        snprintf(msg, sizeof msg, "<p><b>İndirme tamamlandı</b> (%s)</p><p><code>%s</code></p>"
                 "<p>Dosyalar uygulamasında <b>İndirilenler</b> klasöründe bulabilirsin.</p>", sz, ep);
        set_message_page("İndirildi", msg);
        snprintf(status_msg, sizeof status_msg, "İndirildi: %s (%s)", path, sz);
    }
}

static bool is_youtube(const char *u) {
    const char *h = strstr(u, "://");
    if (!h) return false;
    h += 3;
    static const char *const hs[] = { "www.youtube.com", "youtube.com", "m.youtube.com", 0 };
    for (int i = 0; hs[i]; i++) {
        int n = (int)strlen(hs[i]);
        if (!strncmp(h, hs[i], (size_t)n) && (h[n] == 0 || h[n] == '/' || h[n] == '?' || h[n] == ':')) return true;
    }
    return false;
}

static void load(const char *target, bool push, const char *post_body) {
    char norm[MAX_URL];
    const char *s = target;
    while (sp(*s)) s++;
    if (!*s) return;
    bool insecure = false;
    if (istarts(s, "about:guvensiz?")) { insecure = true; s += 15; }   /* kullanici sertifika uyarisini gecti */
    if (istarts(s, "http://") || istarts(s, "https://") || istarts(s, "file://") || istarts(s, "about:"))
        snprintf(norm, sizeof norm, "%s", s);
    else if (s[0] == '/') snprintf(norm, sizeof norm, "file://%s", s);
    else if (strchr(s, ' ') || !strchr(s, '.')) {
        char q[600];
        urlenc(s, q, sizeof q);
        snprintf(norm, sizeof norm, "https://www.bing.com/search?q=%s", q);
    } else snprintf(norm, sizeof norm, "https://%s", s);
    /* DuckDuckGo yonlendirme baglantilari: hedefi dogrudan ac */
    const char *ud = strstr(norm, "duckduckgo.com/l/?");
    if (ud && (ud = strstr(ud, "uddg="))) {
        char dec[MAX_URL], enc[MAX_URL];
        snprintf(enc, sizeof enc, "%s", ud + 5);
        char *amp = strchr(enc, '&');
        if (amp) *amp = 0;
        urldec(enc, dec, sizeof dec);
        snprintf(norm, sizeof norm, "%s", dec);
    }
    /* Bing sonuc baglantilari (/ck/a?...&u=a1<base64url>): hedefi coz */
    const char *bk = strstr(norm, "bing.com/ck/a?");
    if (bk && (bk = strstr(bk, "&u=a1"))) {
        char out[MAX_URL];
        int o = 0, acc = 0, bits = 0;
        for (const char *p = bk + 5; *p && *p != '&' && o < MAX_URL - 1; p++) {
            int v = b64v(*p);
            if (v < 0) continue;
            acc = acc << 6 | v; bits += 6;
            if (bits >= 8) { bits -= 8; out[o++] = (char)(acc >> bits & 255); }
        }
        out[o] = 0;
        if (istarts(out, "http")) snprintf(norm, sizeof norm, "%s", out);
    }
    if (istarts(norm, "javascript:") && J) {
        char code[MAX_URL];
        urldec(norm + 11, code, sizeof code);
        char err[160];
        js_set_step_limit(J, JS_EVENT_STEPS);
        if (js_eval(J, code, (int)strlen(code), err, sizeof err)) snprintf(status_msg, sizeof status_msg, "JS: %.150s", err);
        js_after_event();
        if (pending_nav[0]) js_follow_nav();
        return;
    }
    if (istarts(norm, "javascript:") || istarts(norm, "mailto:")) {
        snprintf(status_msg, sizeof status_msg, "Desteklenmiyor: %.60s", norm);
        return;
    }
    /* ayni sayfada capa: yalnizca kaydir */
    const char *hash = strchr(norm, '#');
    if (hash && !post_body && !insecure && !strncmp(norm, cur_url, (size_t)(hash - norm)) &&
        (int)strlen(cur_url) >= (int)(hash - norm) && (cur_url[hash - norm] == 0 || cur_url[hash - norm] == '#')) {
        char id[128];
        snprintf(id, sizeof id, "%s", hash + 1);
        uint32_t h = hashn(id, (int)strlen(id));
        for (int n = 0; n < nnodes; n++) {
            char nm[128];
            if (nodes[n].idh == h || (nodes[n].tag == T_a && node_attr(n, "name", nm, sizeof nm) && !strcmp(nm, id))) {
                /* dugumun ilk cizim ogesi: arka plani ya da altindaki ilk metin */
                int target_y = -1;
                if (nodes[n].bg_item >= 0) target_y = items[nodes[n].bg_item].y;
                if (target_y < 0)
                    for (int c = n; c >= 0 && c < nnodes && target_y < 0; c++) if (nodes[c].bg_item >= 0) target_y = items[nodes[c].bg_item].y;
                if (target_y >= 0) scroll_y = target_y;
                break;
            }
        }
        snprintf(cur_url, sizeof cur_url, "%s", norm);
        set_url_field();
        if (push) push_history();
        return;
    }
    snprintf(cur_url, sizeof cur_url, "%s", norm);
    set_url_field();
    url_focused = false;
    scroll_y = 0;
    hover_link = -1;
    secure_page = verified_page = false;
    cipher_name[0] = cert_root[0] = 0;
    page_title[0] = 0;
    insecure_next = insecure;
    snprintf(status_msg, sizeof status_msg, "Bağlanılıyor: %s …", cur_url);
    draw();
    uint64_t t0 = uptime_ms();
    char msg[3 * MAX_URL];
    if (istarts(cur_url, "about:baslangic") || !strcmp(cur_url, "about:")) { build_about_home(); snprintf(status_msg, sizeof status_msg, "Hazır"); }
    else if (istarts(cur_url, "about:sistem")) { build_about_system(); snprintf(status_msg, sizeof status_msg, "Hazır — canlı çekirdek verileri"); }
    else if (istarts(cur_url, "about:")) { set_message_page("Bilinmeyen sayfa", "<p>Böyle bir about: sayfası yok.</p>"); snprintf(status_msg, sizeof status_msg, "Hazır"); }
    else if (istarts(cur_url, "file://")) {
        load_file(cur_url + 7);
        char sz[16];
        format_size((uint64_t)html_len, sz, sizeof sz);
        snprintf(status_msg, sizeof status_msg, "Yerel dosya (%s)", sz);
    } else {
        struct http_resp r;
        int rc;
        if (post_body) rc = http_request("POST", cur_url, post_body, (long)strlen(post_body), 0, &r, MAX_HTML - 1, 0, 0);
        else rc = net_get(cur_url, &r, MAX_HTML - 1);
        bool dl = false;
        if (rc < 0 && !post_body && istr(r.err, "cok buyuk") && !istr(r.type, "html")) {
            /* buyuk dosya: indirme olarak tekrar iste (64 MB'a kadar) */
            snprintf(status_msg, sizeof status_msg, "İndiriliyor…");
            draw();
            rc = insecure ? http_get_insecure(cur_url, &r, 64L << 20, dl_progress, 0) : http_get(cur_url, &r, 64L << 20, dl_progress, 0);
            dl = rc == 0;
        } else if (rc == 0 && is_download(&r)) dl = true;
        if (dl) {
            save_download(&r);
            http_free(&r);
            bypass_cache = false;
            if (push) push_history();
            prepare_page();
            update_title();
            draw();
            return;
        }
        if (rc < 0) {
            char eu[MAX_URL * 2], ee[200];
            esc_html(eu, sizeof eu, cur_url);
            esc_html(ee, sizeof ee, r.err);
            bool cert = istr(r.err, "sertifika") || istr(r.err, "imza") || istr(r.err, "kok ca") || istr(r.err, "kök") ||
                        istr(r.err, "alan adi") || istr(r.err, "suresi");
            if (cert && istarts(cur_url, "https://")) {
                snprintf(msg, sizeof msg,
                         "<p class=\"w\"><b>Bu bağlantı güvenli değil.</b><br>%s</p>"
                         "<p><code>%s</code> sunucusunun kimliği doğrulanamadı. Biri bağlantının arasına girmiş olabilir; "
                         "parola ya da kişisel bilgi girme.</p>"
                         "<p><a href=\"about:baslangic\">Güvenli tarafa dön</a> &nbsp; • &nbsp; "
                         "<a href=\"about:guvensiz?%s\">Riski anlıyorum, yine de devam et</a></p>", ee, eu, eu);
                set_message_page("Sertifika hatası", msg);
            } else {
                snprintf(msg, sizeof msg, "<p class=\"k\"><b>%s</b></p><p>%s</p>", ee,
                         istr(r.err, "DNS") ? "Ağ bağlantısını ve adresi kontrol et (Ayarlar &gt; Ağ)." : "Sunucu yanıt vermedi ya da bağlantı kesildi.");
                set_message_page("Sayfa açılamadı", msg);
            }
            snprintf(status_msg, sizeof status_msg, "Hata: %s", r.err);
        } else {
            snprintf(cur_url, sizeof cur_url, "%s", r.url);
            set_url_field();
            secure_page = r.secure;
            verified_page = r.verified;
            snprintf(cipher_name, sizeof cipher_name, "%s", r.cipher);
            snprintf(cert_root, sizeof cert_root, "%s", r.root_ca);
            if (istarts(r.type, "image/")) {
                char b2[MAX_URL * 2];
                int k = snprintf(b2, sizeof b2, "<html><head><title>Görsel</title></head><body style=\"margin:0;background:#202024\"><center><img src=\"%s\"></center></body></html>", cur_url);
                set_doc(b2, k, "utf-8");
            } else if (r.type[0] && !istr(r.type, "html") && !istr(r.type, "xml") && (istr(r.type, "text") || istr(r.type, "json"))) {
                char *b2 = malloc((size_t)r.len * 6 + 256);
                if (b2) {
                    int k = snprintf(b2, 64, "<html><body><pre>");
                    k += esc_html(b2 + k, (int)(r.len * 6 + 128), r.body ? r.body : "");
                    k += snprintf(b2 + k, 32, "</pre></body></html>");
                    set_doc(b2, k, "utf-8");
                    free(b2);
                }
            } else {
                char *yt = 0;
                long ylen = 0;
                if (r.body && is_youtube(r.url))
                    yt = youtube_lite(r.body, r.len, r.url, &ylen);
                if (yt) { set_doc(yt, ylen, "utf-8"); free(yt); youtube_page = true; }
                else set_doc(r.body ? r.body : "", r.len, r.type);
                if (status_msg[0] == 'Y') { char ym[200]; snprintf(ym, sizeof ym, "%s", status_msg); http_free(&r); set_message_page("YouTube", ym); goto yt_done; }
            }
            char sz[16];
            format_size((uint64_t)r.len, sz, sizeof sz);
            if (r.secure)
                snprintf(status_msg, sizeof status_msg, "HTTP %d • %s • %lu ms • %s • %s", r.status, sz, uptime_ms() - t0, r.cipher,
                         r.verified ? (r.root_ca[0] ? r.root_ca : "sertifika doğrulandı") : "SERTİFİKA DOĞRULANMADI");
            else snprintf(status_msg, sizeof status_msg, "HTTP %d • %s • %lu ms • şifresiz bağlantı", r.status, sz, uptime_ms() - t0);
        }
        http_free(&r);
    yt_done:;
    }
    if (push) push_history();
    char keep[200];
    snprintf(keep, sizeof keep, "%s", status_msg);
    prepare_page();
    update_title();
    snprintf(status_msg, sizeof status_msg, "%s", keep);
    draw();
    if (nimgs) {
        fetch_images();
        layout_document();
        snprintf(status_msg, sizeof status_msg, "%s", keep);
    }
    bypass_cache = false;
    if (pending_nav[0]) { js_follow_nav(); return; }
    if (refresh_url[0] && strcmp(refresh_url, cur_url)) {
        char t[MAX_URL];
        snprintf(t, sizeof t, "%s", refresh_url);
        load(t, false, 0);
    }
}

/* ================================================================ form gonderimi */
static void submit_form(int form, int submitter) {
    if (J && form >= 0) {
        bool prevented = false;
        js_dispatch(form, "submit", &prevented);
        js_after_event();
        if (pending_nav[0]) { js_follow_nav(); return; }
        if (prevented) return;
    }
    char *q = malloc(16384);
    if (!q) return;
    int o = 0;
    q[0] = 0;
    char name[128], val[512], enc[1536];
    for (int n = 0; n < nnodes; n++) {
        int t = nodes[n].tag;
        if (t != T_input && t != T_textarea && t != T_select && t != T_button) continue;
        if (form_of(n) != form) continue;
        if (!node_attr(n, "name", name, sizeof name) || !name[0]) continue;
        int k = ctl_kind(n);
        if ((k == CT_SUBMIT || k == CT_BUTTON) && n != submitter) continue;
        if ((k == CT_CHECK || k == CT_RADIO) && !nodes[n].checked) continue;
        if (node_attr(n, "disabled", 0, 0)) continue;
        if (k == CT_CHECK || k == CT_RADIO) { if (!node_attr(n, "value", val, sizeof val)) strcpy(val, "on"); }
        else if (k == CT_SUBMIT || k == CT_BUTTON) { if (!node_attr(n, "value", val, sizeof val)) val[0] = 0; }
        else if (t == T_select) {
            snprintf(val, sizeof val, "%s", nodes[n].value ? nodes[n].value : "");
            for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
                if (nodes[c].tag != T_option) continue;
                char tx[256], ov[256];
                option_text(c, tx, sizeof tx);
                if (!strcmp(tx, val)) { if (node_attr(c, "value", ov, sizeof ov)) snprintf(val, sizeof val, "%s", ov); break; }
            }
        } else snprintf(val, sizeof val, "%s", nodes[n].value ? nodes[n].value : "");
        if (o) q[o++] = '&';
        urlenc(name, enc, sizeof enc);
        o += snprintf(q + o, (size_t)(16384 - o), "%s=", enc);
        urlenc(val, enc, sizeof enc);
        o += snprintf(q + o, (size_t)(16384 - o), "%s", enc);
        if (o > 15000) break;
    }
    char action[MAX_URL] = "", method[16] = "get", u[MAX_URL];
    if (form >= 0) { node_attr(form, "action", action, sizeof action); node_attr(form, "method", method, sizeof method); }
    resolve_url(base_url, action[0] ? action : cur_url, u, sizeof u);
    if (ieqn(method, "post", 4)) load(u, true, q);
    else {
        char *qq = strchr(u, '?');
        if (qq) *qq = 0;
        char full[MAX_URL];
        snprintf(full, sizeof full, "%s?%s", u, q);
        load(full, true, 0);
    }
    free(q);
}

/* ================================================================ arayuz */

/* ================================================================ sekmeler */
/* Etkin sekmenin belgesi bellekte durur; diger sekmeler yalnizca adres, gecmis ve
 * kaydirma konumu tutar. Sekmeye gecince sayfa onbellekten yeniden kurulur. */
struct tab { char url[MAX_URL]; char title[64]; int scroll; char hist[MAX_HIST][MAX_URL]; int nhist, hist_pos; };
static struct tab *tabs;
static int ntabs, cur_tab;

static void tab_save(int i) {
    struct tab *t = &tabs[i];
    snprintf(t->url, sizeof t->url, "%s", cur_url);
    snprintf(t->title, sizeof t->title, "%s", page_title);
    t->scroll = scroll_y;
    memcpy(t->hist, history, sizeof history);
    t->nhist = nhist;
    t->hist_pos = hist_pos;
}

static void tab_activate(int i) {
    struct tab *t = &tabs[i];
    cur_tab = i;
    memcpy(history, t->hist, sizeof history);
    nhist = t->nhist;
    hist_pos = t->hist_pos;
    char u[MAX_URL];
    snprintf(u, sizeof u, "%s", t->url);
    load(u[0] ? u : "about:baslangic", nhist == 0, 0);
    scroll_y = t->scroll;
}

static void tab_switch(int i) {
    if (i < 0 || i >= ntabs || i == cur_tab) return;
    tab_save(cur_tab);
    tab_activate(i);
}

static void tab_new(const char *url) {
    if (ntabs >= MAX_TABS) { snprintf(status_msg, sizeof status_msg, "En fazla %d sekme açılabilir", MAX_TABS); return; }
    if (ntabs) tab_save(cur_tab);
    struct tab *t = &tabs[ntabs];
    memset(t, 0, sizeof *t);
    t->hist_pos = -1;
    snprintf(t->url, sizeof t->url, "%s", url);
    ntabs++;
    tab_activate(ntabs - 1);
}

static bool tab_close(int i) {
    if (ntabs <= 1) return false;                       /* son sekme: pencereyi kapat */
    if (i != cur_tab) tab_save(cur_tab);
    memmove(&tabs[i], &tabs[i + 1], sizeof tabs[0] * (size_t)(ntabs - i - 1));
    ntabs--;
    if (i == cur_tab) tab_activate(i < ntabs ? i : ntabs - 1);
    else if (i < cur_tab) cur_tab--;
    return true;
}

static int tab_w(void) { int w = (win->w - 48) / (ntabs ? ntabs : 1); return w > 220 ? 220 : w < 60 ? 60 : w; }
static rect_t tab_rect(int i) { return rect_make(6 + i * tab_w(), 4, tab_w() - 4, TAB_H - 4); }
static rect_t tab_x_rect(int i) { rect_t r = tab_rect(i); return rect_make(r.x + r.w - 22, r.y + 4, 16, 16); }
static rect_t tab_plus(void) { return rect_make(6 + ntabs * tab_w(), 5, 26, 22); }

static void draw_tabs(canvas_t *c, int W) {
    gfx_fill(c, 0, 0, W, TAB_H, RGB(222, 222, 228));
    for (int i = 0; i < ntabs; i++) {
        rect_t r = tab_rect(i);
        bool on = i == cur_tab;
        gfx_round(c, r.x, r.y, r.w, r.h + 6, 7, on ? UI_PANEL : RGB(208, 208, 216));
        const char *t = on ? page_title : tabs[i].title;
        const char *u = on ? cur_url : tabs[i].url;
        if (!t[0]) { t = u; if (istarts(t, "https://")) t += 8; else if (istarts(t, "http://")) t += 7; }
        if (!t[0]) t = "Yeni sekme";
        ui_text_clip(c, r.x + 10, r.y + 5, r.w - 36, t, on ? UI_TEXT : UI_DIM);
        if (ntabs > 1) {
            rect_t x = tab_x_rect(i);
            int cx = x.x + 8, cy = x.y + 8;
            gfx_line(c, cx - 4, cy - 4, cx + 4, cy + 4, UI_DIM);
            gfx_line(c, cx - 4, cy + 4, cx + 4, cy - 4, UI_DIM);
        }
    }
    if (ntabs < MAX_TABS) {
        rect_t p = tab_plus();
        int cx = p.x + p.w / 2, cy = p.y + p.h / 2;
        gfx_fill(c, cx - 6, cy, 13, 1, UI_TEXT);
        gfx_fill(c, cx, cy - 6, 1, 13, UI_TEXT);
    }
}

static rect_t btn_back(void)   { return rect_make(8, TAB_H + 7, 30, 28); }
static rect_t btn_fwd(void)    { return rect_make(42, TAB_H + 7, 30, 28); }
static rect_t btn_reload(void) { return rect_make(76, TAB_H + 7, 34, 28); }
static rect_t btn_home(void)   { return rect_make(114, TAB_H + 7, 34, 28); }
static rect_t box_url(void)    { return rect_make(156, TAB_H + 6, win->w - 156 - 72, 30); }
static rect_t btn_src(void)    { return rect_make(win->w - 64, TAB_H + 7, 56, 28); }

static rect_t bm_rect(int i) {
    int x = 10;
    for (int k = 0; k < i; k++) x += gfx_text_width(bms[k].label) + 22;
    return rect_make(x, TAB_H + NAV_H + 3, gfx_text_width(bms[i].label) + 16, 23);
}

static void draw_ctl(canvas_t *c, struct item *it, int sy) {
    struct ctl *k = &ctls[it->ref];
    int n = k->node;
    bool foc = focus_ctl == it->ref;
    int x = it->x, w = it->w, h = it->h;
    char buf[300];
    switch (k->kind) {
    case CT_CHECK: case CT_RADIO:
        gfx_round(c, x, sy, w, h, k->kind == CT_RADIO ? 8 : 3, nodes[n].checked ? RGB(0, 122, 255) : RGB(142, 142, 147));
        gfx_round(c, x + 1, sy + 1, w - 2, h - 2, k->kind == CT_RADIO ? 7 : 2, nodes[n].checked ? RGB(0, 122, 255) : RGB(255, 255, 255));
        if (nodes[n].checked) {
            if (k->kind == CT_RADIO) gfx_circle(c, x + w / 2, sy + h / 2, 3, RGB(255, 255, 255));
            else { gfx_line(c, x + 4, sy + 8, x + 7, sy + 11, RGB(255, 255, 255)); gfx_line(c, x + 7, sy + 11, x + 12, sy + 4, RGB(255, 255, 255)); }
        }
        break;
    case CT_SUBMIT:
        gfx_round(c, x, sy, w, h, 6, RGB(180, 180, 188));
        gfx_round_gradient(c, x + 1, sy + 1, w - 2, h - 2, 5, RGB(255, 255, 255), RGB(238, 238, 242));
        ctl_label(n, buf, sizeof buf);
        gfx_font_text(c, x + (w - text_w(buf, (int)strlen(buf), FONT_WEB)) / 2, sy + (h - gfx_font_height(FONT_WEB)) / 2, buf, RGB(29, 29, 31), FONT_WEB);
        break;
    case CT_BUTTON:
        gfx_round(c, x, sy, w, h, 6, RGB(180, 180, 188));
        gfx_round_gradient(c, x + 1, sy + 1, w - 2, h - 2, 5, RGB(255, 255, 255), RGB(236, 236, 241));
        break;
    case CT_SELECT: {
        gfx_round(c, x, sy, w, h, 6, RGB(180, 180, 188));
        gfx_round(c, x + 1, sy + 1, w - 2, h - 2, 5, RGB(255, 255, 255));
        rect_t old = c->clip;
        gfx_clip(c, rect_intersect(old, rect_make(x + 6, sy, w - 28, h)));
        gfx_font_text(c, x + 8, sy + (h - gfx_font_height(FONT_WEB)) / 2, nodes[n].value ? nodes[n].value : "", RGB(29, 29, 31), FONT_WEB);
        c->clip = old;
        gfx_round(c, x + w - 22, sy + 4, 18, h - 8, 4, RGB(0, 122, 255));
        gfx_line(c, x + w - 17, sy + h / 2 - 2, x + w - 13, sy + h / 2 + 2, RGB(255, 255, 255));
        gfx_line(c, x + w - 13, sy + h / 2 + 2, x + w - 9, sy + h / 2 - 2, RGB(255, 255, 255));
        break;
    }
    default: {
        gfx_round(c, x - 1, sy - 1, w + 2, h + 2, 6, foc ? RGB(0, 122, 255) : RGB(190, 190, 196));
        gfx_round(c, x, sy, w, h, 5, RGB(255, 255, 255));
        rect_t old = c->clip;
        gfx_clip(c, rect_intersect(old, rect_make(x + 6, sy, w - 12, h)));
        const char *v = nodes[n].value ? nodes[n].value : "";
        int ty = sy + (k->kind == CT_AREA ? 5 : (h - gfx_font_height(FONT_WEB)) / 2);
        int tw;
        if (!v[0] && !foc) {
            char ph[160];
            if (node_attr(n, "placeholder", ph, sizeof ph)) gfx_font_text(c, x + 8, ty, ph, RGB(160, 160, 166), FONT_WEB);
            tw = 0;
        } else if (k->kind == CT_PASS) {
            int L = utf8_len(v), o = 0;
            for (int i = 0; i < L && o < 280; i++) o += utf8_encode(0x2022, buf + o);
            buf[o] = 0;
            tw = gfx_font_text(c, x + 8, ty, buf, RGB(29, 29, 31), FONT_WEB);
        } else {
            int full = text_w(v, (int)strlen(v), FONT_WEB);
            int off = full > w - 20 ? full - (w - 20) : 0;              /* sona kaydir */
            tw = gfx_font_text(c, x + 8 - off, ty, v, RGB(29, 29, 31), FONT_WEB) - off;
        }
        if (foc) gfx_fill(c, x + 8 + tw + 1, ty + 1, 2, gfx_font_height(FONT_WEB) - 2, RGB(0, 122, 255));
        c->clip = old;
    }
    }
}

static void draw(void) {
    canvas_t *c = &win->c;
    int W = win->w, H = win->h;
    gfx_fill(c, 0, 0, W, TOP_TOTAL, UI_PANEL);
    draw_tabs(c, W);
    gfx_fill(c, 0, TAB_H + NAV_H - 1, W, 1, UI_LINE);
    gfx_fill(c, 0, TOP_TOTAL - 1, W, 1, UI_LINE);
    ui_button(c, btn_back(), "<", false);
    ui_button(c, btn_fwd(), ">", false);
    ui_button(c, btn_reload(), "", false);
    ui_button(c, btn_home(), "", false);
    {   /* yenile: ok basli yay; ev: cati + govde */
        rect_t r = btn_reload();
        int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        for (int a = 40; a < 330; a += 6) {
            int x0 = cx + gfx_isin(a + 90) * 6 / 1000, y0 = cy - gfx_isin(a) * 6 / 1000;
            int x1 = cx + gfx_isin(a + 96) * 6 / 1000, y1 = cy - gfx_isin(a + 6) * 6 / 1000;
            gfx_line(c, x0, y0, x1, y1, UI_TEXT);
        }
        int ax = cx + gfx_isin(130) * 6 / 1000, ay = cy - gfx_isin(40) * 6 / 1000;
        gfx_line(c, ax, ay, ax + 4, ay, UI_TEXT);
        gfx_line(c, ax, ay, ax, ay - 4, UI_TEXT);
        r = btn_home();
        cx = r.x + r.w / 2; cy = r.y + r.h / 2;
        gfx_line(c, cx - 7, cy, cx, cy - 7, UI_TEXT);
        gfx_line(c, cx, cy - 7, cx + 7, cy, UI_TEXT);
        gfx_frame(c, cx - 5, cy, 11, 7, UI_TEXT);
        gfx_fill(c, cx - 1, cy + 3, 3, 4, UI_TEXT);
    }
    rect_t ub = box_url();
    gfx_round(c, ub.x - 1, ub.y - 1, ub.w + 2, ub.h + 2, 8, url_focused ? UI_ACCENT : UI_LINE);
    gfx_round(c, ub.x, ub.y, ub.w, ub.h, 7, UI_WHITE);
    int tx = ub.x + 10;
    if (secure_page && !url_focused) {                       /* kilit: yesil = dogrulandi, turuncu = dogrulanmadi */
        uint32_t lc2 = verified_page ? RGB(52, 160, 80) : RGB(230, 120, 0);
        gfx_round(c, tx, ub.y + 13, 10, 9, 2, lc2);
        gfx_frame(c, tx + 2, ub.y + 8, 6, 6, lc2);
        if (!verified_page) gfx_line(c, tx - 1, ub.y + 24, tx + 11, ub.y + 6, RGB(200, 40, 40));
        tx += 16;
    }
    rect_t old = c->clip;
    gfx_clip(c, rect_intersect(old, rect_make(tx, ub.y, ub.x + ub.w - 8 - tx, ub.h)));
    const char *shown = url_field.text;
    if (!url_focused) { if (istarts(shown, "https://")) shown += 8; else if (istarts(shown, "http://")) shown += 7; }
    int fw = gfx_text_width(shown), maxw = ub.x + ub.w - 8 - tx;
    int off = url_focused && fw > maxw - 4 ? fw - (maxw - 4) : 0;
    int utw = gfx_text(c, tx - off, ub.y + 7, shown, UI_TEXT);
    if (url_focused) gfx_fill(c, tx - off + utw, ub.y + 7, 2, 16, UI_ACCENT);
    c->clip = old;
    ui_button(c, btn_src(), "</>", view_source);
    for (int i = 0; i < 8 && bms[i].label; i++) {
        rect_t r = bm_rect(i);
        if (r.x + r.w > W - 8) break;
        bool cur = !strcmp(cur_url, bms[i].url);
        gfx_round(c, r.x, r.y, r.w, r.h, 6, cur ? UI_SELECT : UI_PANEL);
        gfx_text(c, r.x + 8, r.y + 4, bms[i].label, cur ? UI_ACCENT : UI_TEXT);
    }
    /* sayfa */
    rect_t vp = rect_make(0, TOP_TOTAL, W, H - TOP_TOTAL - STATUS_H);
    gfx_fill(c, vp.x, vp.y, vp.w, vp.h, view_source ? RGB(250, 250, 252) : page_bg);
    gfx_clip(c, vp);
    for (int i = 0; i < nitems; i++) {
        struct item *it = &items[i];
        int sy = vp.y + it->y - scroll_y;
        if (sy + it->h < vp.y || sy > vp.y + vp.h) continue;
        switch (it->kind) {
        case IT_RECT: {
            int a = (int)(it->col >> 24);
            if (a < 0x10) break;
            if (a >= 250) { if (it->radius) gfx_round(c, it->x, sy, it->w, it->h, it->radius, it->col & 0xFFFFFF); else gfx_fill(c, it->x, sy, it->w, it->h, it->col & 0xFFFFFF); }
            else if (it->radius) gfx_round_blend(c, it->x, sy, it->w, it->h, it->radius, it->col & 0xFFFFFF, a);
            else gfx_blend(c, it->x, sy, it->w, it->h, it->col & 0xFFFFFF, a);
            break;
        }
        case IT_FRAME: {
            uint32_t col = it->col & 0xFFFFFF;
            if (it->b[0]) gfx_fill(c, it->x, sy, it->w, it->b[0], col);
            if (it->b[2]) gfx_fill(c, it->x, sy + it->h - it->b[2], it->w, it->b[2], col);
            if (it->b[3]) gfx_fill(c, it->x, sy, it->b[3], it->h, col);
            if (it->b[1]) gfx_fill(c, it->x + it->w - it->b[1], sy, it->b[1], it->h, col);
            break;
        }
        case IT_TEXT: {
            if (!it->tlen) break;
            uint32_t col = it->col & 0xFFFFFF;
            gfx_font_text_n(c, it->x, sy, itext + it->toff, it->tlen, col, it->font);
            int asc = gfx_font_ascent(it->font);
            bool hot = it->link >= 0 && it->link == hover_link;
            if ((it->deco & DECO_UNDER) || hot) gfx_fill(c, it->x, sy + asc + 2, it->w, 1, col);
            if (it->deco & DECO_STRIKE) gfx_fill(c, it->x, sy + asc * 2 / 3, it->w, 1, col);
            break;
        }
        case IT_IMG: {
            struct pimg *p = &imgs[it->ref];
            if (p->state != 1) break;
            if (p->alpha) {                                      /* saydam (SVG): piksel piksel karistir */
                const uint32_t *src = p->w == it->w && p->h == it->h ? p->px : p->sc && p->sw == it->w && p->sh == it->h ? p->sc : 0;
                if (!src) break;
                for (int yy = 0; yy < it->h; yy++) {
                    int dy = sy + yy;
                    if (dy < c->clip.y || dy >= c->clip.y + c->clip.h) continue;
                    uint32_t *drow = c->px + (size_t)dy * c->pitch;
                    const uint32_t *srow = src + (size_t)yy * it->w;
                    for (int xx = 0; xx < it->w; xx++) {
                        int dx = it->x + xx;
                        if (dx < c->clip.x || dx >= c->clip.x + c->clip.w) continue;
                        uint32_t sp = srow[xx];
                        int a = (int)(sp >> 24);
                        if (a == 255) drow[dx] = sp & 0xFFFFFF;
                        else if (a) drow[dx] = gfx_mix(drow[dx], sp & 0xFFFFFF, a);
                    }
                }
                break;
            }
            if (p->w == it->w && p->h == it->h) gfx_blit(c, it->x, sy, p->px, p->w, p->h, p->w);
            else if (p->sc && p->sw == it->w && p->sh == it->h) gfx_blit(c, it->x, sy, p->sc, p->sw, p->sh, p->sw);
            else codec_blit_bilinear(c->px, c->pitch, vp.x, vp.y, vp.x + vp.w, vp.y + vp.h, it->x, sy, it->w, it->h, p->px, p->w, p->h);
            break;
        }
        case IT_CTL: draw_ctl(c, it, sy); break;
        }
    }
    c->clip = old;
    if (doc_h > vp.h && vp.h > 40) {
        int bh = vp.h * vp.h / doc_h;
        if (bh < 24) bh = 24;
        int max_s = doc_h - vp.h;
        int by = vp.y + 2 + (int)((long)scroll_y * (vp.h - 4 - bh) / (max_s > 0 ? max_s : 1));
        gfx_round(c, W - 8, by, 5, bh, 2, RGB(160, 160, 166));
    }
    gfx_fill(c, 0, H - STATUS_H, W, STATUS_H, UI_PANEL);
    gfx_fill(c, 0, H - STATUS_H, W, 1, UI_LINE);
    const char *st = hover_link >= 0 && hover_link < nlinks ? links[hover_link] : status_msg;
    ui_text_clip(c, 12, H - STATUS_H + 4, W - 24, st, hover_link >= 0 ? UI_ACCENT : UI_DIM);
    ui_flush(win);
}

static void clamp_scroll(void) {
    int vp_h = win->h - TOP_TOTAL - STATUS_H;
    int max_s = doc_h - vp_h;
    if (max_s < 0) max_s = 0;
    if (scroll_y > max_s) scroll_y = max_s;
    if (scroll_y < 0) scroll_y = 0;
}

static int item_at(int x, int y, int kind) {
    if (y < TOP_TOTAL || y >= win->h - STATUS_H) return -1;
    int dy = y - TOP_TOTAL + scroll_y;
    for (int i = nitems - 1; i >= 0; i--) {
        struct item *it = &items[i];
        if (kind == -1 ? it->link >= 0 : it->kind == kind)
            if (x >= it->x && x < it->x + it->w && dy >= it->y && dy < it->y + it->h) return i;
    }
    return -1;
}

static void ctl_click(int ci) {
    struct ctl *k = &ctls[ci];
    int n = k->node;
    focus_ctl = -1;
    switch (k->kind) {
    case CT_CHECK: nodes[n].checked = !nodes[n].checked; break;
    case CT_RADIO: {
        char nm[128], nm2[128];
        node_attr(n, "name", nm, sizeof nm);
        for (int q = 0; q < nnodes; q++)
            if (nodes[q].tag == T_input && form_of(q) == k->form && node_attr(q, "name", nm2, sizeof nm2) && !strcmp(nm, nm2)) nodes[q].checked = 0;
        nodes[n].checked = 1;
        break;
    }
    case CT_SELECT: {                                       /* sonraki secenek */
        int first = -1, next = -1;
        bool found = false;
        char tx[256];
        for (int c = nodes[n].first; c >= 0; c = nodes[c].next) {
            if (nodes[c].tag != T_option) continue;
            option_text(c, tx, sizeof tx);
            if (first < 0) first = c;
            if (found && next < 0) next = c;
            if (nodes[n].value && !strcmp(tx, nodes[n].value)) found = true;
        }
        int pick = next >= 0 ? next : first;
        if (pick >= 0 && nodes[n].value) option_text(pick, nodes[n].value, 256);
        break;
    }
    case CT_SUBMIT: case CT_BUTTON: {
        char t[16] = "";
        node_attr(n, "type", t, sizeof t);
        if (ieqn(t, "button", 6) || ieqn(t, "reset", 5)) break;
        if (k->form >= 0 || k->kind == CT_SUBMIT) submit_form(k->form, n);
        break;
    }
    default: focus_ctl = ci; break;
    }
}

static void ctl_key(struct gui_event *e) {
    struct ctl *k = &ctls[focus_ctl];
    char *v = nodes[k->node].value;
    if (!v) return;
    int L = (int)strlen(v);
    if (e->key == KEY_ENTER && k->kind != CT_AREA) { int f = k->form; focus_ctl = -1; submit_form(f, -1); return; }
    if (e->key == KEY_TAB) {
        for (int i = 1; i <= nctls; i++) {
            int j = (focus_ctl + i) % nctls;
            if (ctls[j].kind == CT_TEXT || ctls[j].kind == CT_PASS || ctls[j].kind == CT_AREA) { focus_ctl = j; return; }
        }
        return;
    }
    if (e->key == KEY_ESC) { focus_ctl = -1; return; }
    if (e->key == KEY_BACKSPACE) {
        while (L > 0 && ((uint8_t)v[L - 1] & 0xC0) == 0x80) L--;
        if (L > 0) L--;
        v[L] = 0;
        return;
    }
    if ((e->mods & MOD_CTRL) && e->key == KEY_CHAR && (e->ch == 'v' || e->ch == 'V')) {
        char clip[256];
        int n = clip_get(clip, sizeof clip);
        for (int i = 0; i < n && L < 254; i++) if (clip[i] != '\n' && clip[i] != '\r') v[L++] = clip[i];
        v[L] = 0;
        return;
    }
    if (e->key == KEY_CHAR && e->ch >= 32 && !(e->mods & MOD_CTRL)) {
        char b[4];
        int k2 = utf8_encode(e->ch, b);
        if (L + k2 < 255) { memcpy(v + L, b, (size_t)k2); v[L + k2] = 0; }
    }
}

static int js_node_at(int x, int y) {
    if (y < TOP_TOTAL || y >= win->h - STATUS_H) return -1;
    int dy = y - TOP_TOTAL + scroll_y;
    for (int i = nitems - 1; i >= 0; i--) {
        struct item *it = &items[i];
        if (x >= it->x && x < it->x + it->w && dy >= it->y && dy < it->y + it->h && it->node >= 0) {
            int n = it->node;
            if (nodes[n].tag == T_TEXT) n = nodes[n].parent;
            return n;
        }
    }
    return body_node;
}

static bool js_has_onclick(int n) {
    for (; n >= 0; n = nodes[n].parent) if (nodes[n].tag != T_TEXT && node_attr(n, "onclick", 0, 0)) return true;
    return false;
}

static void go_history(int d);
static void js_follow_nav(void) {
    char t[MAX_URL];
    snprintf(t, sizeof t, "%s", pending_nav);
    pending_nav[0] = 0;
    if (!strcmp(t, ":back")) { go_history(-1); return; }
    if (!strcmp(t, ":fwd")) { go_history(1); return; }
    load(t, true, 0);
}

static void go_history(int d) {
    int np = hist_pos + d;
    if (np < 0 || np >= nhist) return;
    hist_pos = np;
    char t[MAX_URL];
    snprintf(t, sizeof t, "%s", history[hist_pos]);
    load(t, false, 0);
}

int main(int argc, char **argv) {
    html = malloc(MAX_HTML);
    arena = malloc(ARENA_SZ);
    nodes = malloc(sizeof(struct node) * MAX_NODES);
    items = malloc(sizeof(struct item) * MAX_ITEMS);
    itext = malloc(ITEXT_SZ);
    sels = malloc(sizeof(struct sel) * MAX_SEL);
    decls = malloc(sizeof(struct decl) * MAX_DECL);
    if (!html || !arena || !nodes || !items || !itext || !sels || !decls) { printf("tarayici: bellek yetersiz\n"); return 1; }
    snprintf(guide_url, sizeof guide_url, "file://%s/Belgeler/rehber.html", home_dir());
    snprintf(js_demo_url, sizeof js_demo_url, "file://%s/Belgeler/jsdemo.html", home_dir());
    bms[0] = (struct bookmark){"Başlangıç", "about:baslangic"};
    bms[1] = (struct bookmark){"Vikipedi", "https://tr.wikipedia.org/wiki/Anasayfa"};
    bms[2] = (struct bookmark){"Bing", "https://www.bing.com/"};
    bms[3] = (struct bookmark){"Hacker News", "https://news.ycombinator.com/"};
    bms[4] = (struct bookmark){"Example", "https://example.com/"};
    bms[5] = (struct bookmark){"Yerel Rehber", guide_url};
    bms[6] = (struct bookmark){"Sistem", "about:sistem"};
    win = ui_open_ex("Tarayıcı", 1180, 700, WIN_RESIZABLE);
    if (!win) return 1;
    reset_css();
    tabs = malloc(sizeof(struct tab) * MAX_TABS);
    if (!tabs) return 1;
    tab_new(argc > 1 ? argv[1] : "about:baslangic");
    for (;;) {
        clamp_scroll();
        draw();
        struct gui_event e;
        long jto = js_next_timer();
        if (jto >= 0 && jto < 30) jto = 30;                  /* zamanlayicilar islemciyi bogmasin */
        int er = ui_event(win, &e, jto);
        if (er <= 0) {
            if (J) { js_run_timers_due(uptime_ms(), 16); js_after_event(); }
            if (pending_nav[0]) js_follow_nav();
            continue;
        }
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_RESIZE) {
            int old_w = view_w;
            view_w = win->w - SB_W;
            if (view_w != old_w && !view_source) { reset_css(); fetch_stylesheets(); cascade_all(); }
            layout_document();
            continue;
        }
        if (e.type == EV_MOUSE_MOVE) {
            int k = item_at(e.x, e.y, -1);
            hover_link = k >= 0 ? items[k].link : -1;
        } else if (e.type == EV_MOUSE_DOWN && (e.buttons & 4 || ((e.buttons & 1) && (e.mods & MOD_CTRL))) && e.y >= TOP_TOTAL) {
            int k = item_at(e.x, e.y, -1);                  /* orta tik / Ctrl+tik: baglantiyi yeni sekmede ac */
            if (k >= 0 && items[k].link >= 0 && items[k].link < nlinks) { char t[MAX_URL]; snprintf(t, sizeof t, "%s", links[items[k].link]); tab_new(t); }
        } else if (e.type == EV_MOUSE_DOWN && (e.buttons & 1) && e.y < TAB_H) {
            bool done = false;
            for (int i = 0; i < ntabs && !done; i++) {
                if (ntabs > 1 && ui_hit(tab_x_rect(i), e.x, e.y)) { tab_close(i); done = true; }
                else if (ui_hit(tab_rect(i), e.x, e.y)) { tab_switch(i); done = true; }
            }
            if (!done && ntabs < MAX_TABS && ui_hit(tab_plus(), e.x, e.y)) {
                tab_new("about:baslangic");
                url_focused = true; focus_ctl = -1; url_field.text[0] = 0; url_field.len = 0;
            }
        } else if (e.type == EV_MOUSE_DOWN && (e.buttons & 1)) {
            if (ui_hit(box_url(), e.x, e.y)) {
                if (!url_focused) { url_focused = true; focus_ctl = -1; }
                continue;
            }
            url_focused = false;
            set_url_field();
            if (ui_hit(btn_back(), e.x, e.y)) go_history(-1);
            else if (ui_hit(btn_fwd(), e.x, e.y)) go_history(1);
            else if (ui_hit(btn_reload(), e.x, e.y)) { char t[MAX_URL]; snprintf(t, sizeof t, "%s", cur_url); bypass_cache = true; load(t, false, 0); }
            else if (ui_hit(btn_home(), e.x, e.y)) load("about:baslangic", true, 0);
            else if (ui_hit(btn_src(), e.x, e.y)) { view_source = !view_source; scroll_y = 0; layout_document(); }
            else if (e.y >= TAB_H + NAV_H && e.y < TOP_TOTAL) {
                for (int i = 0; i < 8 && bms[i].label; i++) if (ui_hit(bm_rect(i), e.x, e.y)) { load(bms[i].url, true, 0); break; }
            } else {
                int ck = item_at(e.x, e.y, IT_CTL);
                int k = item_at(e.x, e.y, -1);
                if (J) {                                     /* JS tiklama olayi: varsayilani engelleyebilir */
                    int tn = js_node_at(e.x, e.y);
                    bool prevented = false;
                    if (tn >= 0 && (js_click_any || js_has_onclick(tn))) {
                        if (ck >= 0) ctl_click(items[ck].ref);
                        js_dispatch(tn, "click", &prevented);
                        js_after_event();
                        if (pending_nav[0]) { js_follow_nav(); continue; }
                        if (ck >= 0 || prevented) continue;
                        k = item_at(e.x, e.y, -1);
                    }
                }
                if (ck >= 0) { ctl_click(items[ck].ref); continue; }
                focus_ctl = -1;
                if (k >= 0 && items[k].link >= 0 && items[k].link < nlinks) {
                    char t[MAX_URL];
                    snprintf(t, sizeof t, "%s", links[items[k].link]);
                    load(t, true, 0);
                }
            }
        } else if (e.type == EV_SCROLL) {
            scroll_y += e.y * 48;
        } else if (e.type == EV_KEY) {
            if ((e.mods & MOD_CTRL) && e.key == KEY_CHAR && (e.ch == 'l' || e.ch == 'L')) {
                url_focused = true;
                focus_ctl = -1;
                url_field.text[0] = 0;
                url_field.len = 0;
                continue;
            }
            if ((e.mods & MOD_CTRL) && e.key == KEY_CHAR && (e.ch == 'r' || e.ch == 'R')) { char t[MAX_URL]; snprintf(t, sizeof t, "%s", cur_url); bypass_cache = true; load(t, false, 0); continue; }
            if ((e.mods & MOD_CTRL) && e.key == KEY_CHAR && (e.ch == 't' || e.ch == 'T')) {
                tab_new("about:baslangic");
                url_focused = true; focus_ctl = -1; url_field.text[0] = 0; url_field.len = 0;
                continue;
            }
            if ((e.mods & MOD_CTRL) && e.key == KEY_CHAR && (e.ch == 'w' || e.ch == 'W')) { if (!tab_close(cur_tab)) break; continue; }
            if ((e.mods & MOD_CTRL) && e.key == KEY_TAB) { tab_switch((cur_tab + ((e.mods & MOD_SHIFT) ? ntabs - 1 : 1)) % ntabs); continue; }
            if ((e.mods & MOD_ALT) && e.key == KEY_LEFT) { go_history(-1); continue; }
            if ((e.mods & MOD_ALT) && e.key == KEY_RIGHT) { go_history(1); continue; }
            if (url_focused) {
                if (e.key == KEY_ENTER) { char t[MAX_URL]; snprintf(t, sizeof t, "%s", url_field.text); load(t, true, 0); }
                else if (e.key == KEY_ESC) { url_focused = false; set_url_field(); }
                else ui_field_key(&url_field, &e);
            } else if (focus_ctl >= 0 && focus_ctl < nctls) {
                int fnode = ctls[focus_ctl].node;
                ctl_key(&e);
                if (J && e.key != KEY_ENTER) { js_dispatch(fnode, "input", 0); js_after_event(); }
            } else {
                int vh = win->h - TOP_TOTAL - STATUS_H;
                if (e.key == KEY_DOWN) scroll_y += 40;
                else if (e.key == KEY_UP) scroll_y -= 40;
                else if (e.key == KEY_HOME) scroll_y = 0;
                else if (e.key == KEY_END) scroll_y = doc_h;
                else if (e.key == KEY_CHAR && e.ch == ' ') scroll_y += (e.mods & MOD_SHIFT) ? -(vh - 40) : vh - 40;
                else if (e.key == KEY_BACKSPACE) go_history(-1);
            }
        }
        if (pending_nav[0]) js_follow_nav();
    }
    free_images();
    ui_close(win);
    return 0;
}
