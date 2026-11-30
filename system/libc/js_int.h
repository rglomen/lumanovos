/* LumanovJS ic yapilar (js.c + js_lib.c) */
#ifndef LUM_JS_INT_H
#define LUM_JS_INT_H
#include "js.h"

/* ---------------------------------------------------------------- AST */
enum {
    N_NUM = 1, N_STR, N_TMPL, N_REGEX, N_IDENT, N_THIS, N_SUPER, N_TRUE, N_FALSE, N_NULL, N_UNDEF,
    N_ARRAY, N_OBJECT, N_PROP, N_GETTER, N_SETTER, N_SPREAD, N_HOLE,
    N_FUNC, N_CLASS, N_MEMBER, N_INDEX, N_CALL, N_NEW, N_UNARY, N_TYPEOF, N_DELETE, N_VOID,
    N_PREINC, N_PREDEC, N_POSTINC, N_POSTDEC, N_BIN, N_AND, N_OR, N_NULLISH, N_COND, N_ASSIGN, N_SEQ,
    N_AWAIT, N_TAGGED, N_OPTCHAIN,
    /* bildirimler */
    N_VAR, N_EXPR, N_BLOCK, N_IF, N_FOR, N_FORIN, N_FOROF, N_WHILE, N_DOWHILE, N_RETURN, N_BREAK, N_CONTINUE,
    N_THROW, N_TRY, N_SWITCH, N_CASE, N_EMPTY, N_FUNCDECL, N_CLASSDECL, N_LABEL,
    /* desenler */
    N_PAT_DEF, N_PAT_REST, N_PROGRAM, N_YIELD
};

/* ikili islecler (N_BIN/N_ASSIGN op) */
enum {
    OP_NONE, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_EXP, OP_SHL, OP_SHR, OP_USHR, OP_BAND, OP_BOR, OP_BXOR,
    OP_EQ, OP_NE, OP_SEQ, OP_SNE, OP_LT, OP_GT, OP_LE, OP_GE, OP_IN, OP_INSTANCEOF,
    OP_LAND, OP_LOR, OP_NULLISH, OP_NEG, OP_POS, OP_NOT, OP_BNOT
};

typedef struct N N;
struct N {
    uint8_t k, op, flags;          /* flags: FN_ARROW, FN_ASYNC, VAR_LET/CONST, static ... */
    int line;
    N *a, *b, *c, *d;
    N **list;
    int n;
    double num;
    jsstr *str;
    /* fonksiyon: */
    jsstr **vars;                  /* hoist edilen var adlari */
    int nvars;
    uint8_t uses_args, has_lex;    /* arguments kullanimi; blok let/const/fonksiyon icerir */
};
#define FN_ARROW  1
#define FN_ASYNC  2
#define FN_METHOD 4
#define FN_GEN    8
#define FN_STATIC 16
#define V_VAR   0
#define V_LET   1
#define V_CONST 2

/* ---------------------------------------------------------------- nesneler */
enum { O_OBJ, O_ARR, O_FUNC, O_NATIVE, O_HOST, O_BOUND, O_REGEX, O_DATE, O_MAP, O_SET, O_PROMISE, O_ERROR, O_BOX };

struct prop { jsstr *k; jsval v; jsobj *get, *set; uint8_t enumerable; };

typedef struct scope scope;
struct scope {
    scope *parent;
    jsstr **names;
    jsval *vals;
    uint8_t *konst;
    int n, cap;
    uint8_t func;                  /* fonksiyon kapsami (this icerir) */
    jsval thisv;
    jsobj *fnobj, *home;           /* super icin */
    jsobj *newtarget;
    jsval *args; int argc;
    jsobj *gen;                    /* uretec: yield degerleri */
};

struct jsobj {
    uint8_t kind, extensible;
    jsobj *proto;
    struct prop *p;
    int np, pcap;
    /* dizi */
    jsval *arr;
    int alen, acap;
    /* fonksiyon */
    N *fn;
    scope *env;
    jsval bthis;                   /* ok fonksiyonu / bind */
    jsobj *home;                   /* yontemin sahibi (super) */
    jsobj *target;                 /* bind hedefi */
    jsval *bargs; int nbargs;
    js_native native;
    void *data;
    int nargs;
    uint8_t is_ctor, is_class, derived;
    N *fields;                     /* sinif alanlari (N_CLASS) */
    scope *fields_env;
    /* ana bilgisayar */
    const struct js_hostclass *hc;
    int hostid;
    /* deger kutusu (Date, Number/String/Boolean, RegExp kaynak) */
    double num;
    jsstr *src;                    /* regexp desen */
    int rflags;                    /* g=1 i=2 m=4 */
    int lastindex;
    /* Promise */
    int pstate;                    /* 0 bekliyor 1 tamam 2 red */
    jsval pval;
    struct pcb { jsval ok, fail; jsobj *next; struct pcb *nx; } *cbs;
    uint8_t handled;
};

enum { F_NONE, F_BREAK, F_CONTINUE, F_RETURN, F_THROW };

struct job { jsval fn; jsval arg; struct job *next; jsobj *prom; int mode; };

struct js {
    char *arena; size_t asz, aused;
    jsstr *itab[4096];
    jsobj *global, *object_proto, *function_proto, *array_proto, *string_proto, *number_proto, *boolean_proto,
          *regexp_proto, *date_proto, *error_proto, *map_proto, *set_proto, *promise_proto, *host_proto, *iter_proto;
    int flow;
    jsval exc;
    jsstr *label;
    jsval retv;
    long steps, max_steps;
    int depth;
    int abort;                     /* adim siniri / bellek: yakalanamaz */
    struct job *jobs, *jobs_tail;
    /* sik kullanilan anahtarlar */
    jsstr *s_length, *s_prototype, *s_constructor, *s_proto, *s_message, *s_name, *s_stack, *s_callee,
          *s_undefined, *s_null, *s_true, *s_false, *s_empty, *s_object, *s_function, *s_number, *s_string,
          *s_boolean, *s_toString, *s_valueOf, *s_then, *s_value, *s_done, *s_next, *s_get, *s_set,
          *s_arguments, *s_NaN, *s_Infinity, *s_lastIndex, *s_index, *s_input, *s_symbol, *s_bigint, *s_join;
    const char *src; int srclen;
};

/* bellek */
void  *ja(js_t *J, size_t n);
jsstr *jstr(js_t *J, const char *s, int len);
jsstr *jstr_cat(js_t *J, jsstr *a, jsstr *b);
jsval  jsv_s(jsstr *s);
jsobj *jnew(js_t *J, int kind, jsobj *proto);
struct prop *jfind(jsobj *o, jsstr *k);
struct prop *jfind_chain(jsobj *o, jsstr *k);
jsval  jget(js_t *J, jsval obj, jsstr *k);
void   jset(js_t *J, jsval obj, jsstr *k, jsval v);
jsval  jget_idx(js_t *J, jsval obj, jsval key);
void   jset_idx(js_t *J, jsval obj, jsval key, jsval v);
int    jdelete(js_t *J, jsobj *o, jsstr *k);
int    jhas(js_t *J, jsobj *o, jsstr *k);
jsstr *jkey(js_t *J, jsval v);                      /* ozellik anahtari */
int    jarr_index(jsstr *k);                         /* "12" -> 12, degilse -1 */
void   jarr_set(js_t *J, jsobj *a, int i, jsval v);
jsval  jcall(js_t *J, jsval fn, jsval self, jsval *args, int argc);
jsval  jconstruct(js_t *J, jsval fn, jsval *args, int argc);
int    jstrict_eq(jsval a, jsval b);
int    jloose_eq(js_t *J, jsval a, jsval b);
jsval  jtoprim(js_t *J, jsval v, int hint_num);
jsstr *jnum2str(js_t *J, double d);
double jstr2num(jsstr *s);
const char *jtypeof(jsval v);
int    jinstanceof(js_t *J, jsval v, jsval ctor);
jsval  jiter_collect(js_t *J, jsval it);             /* yinelenebilir -> dizi */
void   jlib_init(js_t *J);
jsval  jregex_new(js_t *J, jsstr *src, jsstr *flags);
void   jqueue(js_t *J, jsval fn, jsval arg);
double jfloor(double x);
double jfmod(double a, double b);
int    jsame_value_zero(jsval a, jsval b);

#define UNDEF ((jsval){JS_UNDEF, {0}})
#define JNULLV ((jsval){JS_NULL, {0}})
static inline jsval jn(double d) { jsval v; v.t = JS_NUM; v.u.n = d; return v; }
static inline jsval jb(int b) { jsval v; v.t = JS_BOOL; v.u.b = !!b; return v; }
static inline jsval jo(jsobj *o) { jsval v; v.t = JS_OBJ; v.u.o = o; return v; }
static inline int isobj(jsval v) { return v.t == JS_OBJ; }
static inline int isfn(jsval v) { return v.t == JS_OBJ && (v.u.o->kind == O_FUNC || v.u.o->kind == O_NATIVE || v.u.o->kind == O_BOUND); }

#endif
