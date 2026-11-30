/* =============================================================================
 *  LumanovJS - kucuk JavaScript yorumlayicisi (agac yuruten)
 *  ES5 + yaygin ES6 (let/const, ok fonksiyonlar, sinif, sablon metni, yayma,
 *  yikici atama, for-of, Promise, Map/Set) - JIT yok, toplayici yok: her
 *  sayfanin bellegi tek bir alandan verilir ve sayfa degisince birakilir.
 * ============================================================================= */
#ifndef LUM_JS_H
#define LUM_JS_H
#include "lum.h"

typedef struct js js_t;
typedef struct jsobj jsobj;
typedef struct jsstr { int len; uint32_t hash; struct jsstr *inext; char s[]; } jsstr;

enum { JS_UNDEF, JS_NULL, JS_BOOL, JS_NUM, JS_STR, JS_OBJ };
typedef struct { uint8_t t; union { double n; jsstr *s; jsobj *o; int b; } u; } jsval;

typedef jsval (*js_native)(js_t *J, jsval self, jsval *args, int argc, void *data);

/* ana bilgisayar (tarayici) nesneleri: ozellik okuma/yazma kancalari.
 * get/set 1 dondururse islendi; 0 ise siradan ozellik gibi davranilir. */
struct js_hostclass {
    const char *name;
    int (*get)(js_t *J, jsobj *o, jsstr *key, jsval *out);
    int (*set)(js_t *J, jsobj *o, jsstr *key, jsval v);
};

js_t  *js_new(size_t arena_bytes);
void   js_free(js_t *J);
/* 0: basarili; <0: hata (err doldurulur) */
int    js_eval(js_t *J, const char *src, int len, char *err, int errmax);
int    js_eval_value(js_t *J, const char *src, int len, jsval *out, char *err, int errmax);
void   js_set_log_hook(void (*h)(const char *msg, int len));
void   js_run_jobs(js_t *J);                       /* Promise is kuyrugu */
jsobj *js_global(js_t *J);
void   js_set_step_limit(js_t *J, long steps);

jsval  js_undef(void);
jsval  js_null(void);
jsval  js_bool(int b);
jsval  js_num(double n);
jsval  js_str(js_t *J, const char *s, int len);    /* len<0: strlen */
jsval  js_obj(jsobj *o);
jsstr *js_intern(js_t *J, const char *s, int len);

jsobj *js_newobj(js_t *J);
jsobj *js_newarr(js_t *J);
void   js_arr_push(js_t *J, jsobj *a, jsval v);
int    js_arr_len(jsobj *a);
jsval  js_arr_get(jsobj *a, int i);
jsobj *js_newfunc(js_t *J, js_native fn, void *data, const char *name, int nargs);
jsobj *js_newhost(js_t *J, const struct js_hostclass *cls, int id, jsobj *proto);
int    js_hostid(jsval v, const struct js_hostclass *cls);   /* -1: degil */
jsobj *js_hostproto(js_t *J);

void   js_setp(js_t *J, jsobj *o, const char *key, jsval v);
jsval  js_getp(js_t *J, jsobj *o, const char *key);
void   js_setk(js_t *J, jsobj *o, jsstr *key, jsval v);       /* kancasiz */
jsval  js_getk(js_t *J, jsobj *o, jsstr *key);                /* kancasiz, proto zinciri */
void   js_defn(js_t *J, jsobj *o, const char *name, js_native fn, int nargs);

int    js_call(js_t *J, jsval fn, jsval self, jsval *args, int argc, jsval *ret);
int    js_isfunc(jsval v);
int    js_truthy(jsval v);
double js_tonum(js_t *J, jsval v);
jsstr *js_tostr(js_t *J, jsval v);
int    js_streq(jsstr *a, const char *s);
jsval  js_throw(js_t *J, const char *type, const char *msg);
int    js_failed(js_t *J);                         /* bekleyen istisna */
void   js_clear_exc(js_t *J, char *err, int errmax);
jsval  js_json_parse(js_t *J, const char *s, int n);

/* Promise yardimcilari (fetch icin) */
jsobj *js_promise_new(js_t *J);
void   js_promise_settle(js_t *J, jsobj *p, int ok, jsval v);

#endif
