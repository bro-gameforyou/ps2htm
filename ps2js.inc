/* ps2js.inc - tiny JavaScript (ES6 subset) interpreter for the PS2 HTML viewer.
 * Single file; #include it once from main.c.
 * Supported: let/const/var, functions, arrows, closures, classes (fields, static, getters, super), destructuring, spread/rest,
 * template strings, for/for-in/for-of, switch, labels, try/catch/finally, optional chaining, ??, Map/Set, JSON, Math, Date, typed arrays (as arrays).
 * Not supported: regular expressions, async/await, generators, Symbol, modules, with, tagged templates. */
/* ps2js - tiny JavaScript (ES6 subset) interpreter for the PS2 HTML viewer */
#ifndef PS2JS_H
#define PS2JS_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#include <ctype.h>
#include <time.h>

typedef struct JStr JStr; typedef struct JObj JObj; typedef struct Env Env; typedef struct Node Node;
enum { V_UNDEF, V_NULL, V_BOOL, V_NUM, V_STR, V_OBJ };
typedef struct { unsigned char t; union { int b; double n; JStr *s; JObj *o; } u; } Val;
typedef Val (*NativeFn)(Val thisv, int argc, Val *argv);

struct JStr { JStr *next; int len; unsigned hash; unsigned char mark, atom; char s[1]; };
typedef struct { JStr *key; Val v; unsigned char acc; } Prop;
enum { C_OBJ, C_ARR, C_FUN, C_NAT, C_BOUND, C_MAP, C_SET, C_DATE, C_HOST };
struct JObj {
    JObj *next; unsigned char mark, cls, flags; JObj *proto;
    Prop *p; int np, cp; int *h; int hc;
    union {
        struct { Val *v; int len, cap; } arr;
        struct { Node *fn; Env *env; JObj *home; } fun;
        struct { NativeFn f; int magic; } nat;
        struct { Val f, t; int n; Val *a; } bound;
        struct { Val *k, *v; int n, cap, live; int *idx; int icap; } map;
        double num;
        struct { void *ptr; int id; } host;
    } d;
};
#define OF_CLASSCTOR 1
#define OF_ARROW 2
#define OF_DERIVED 4

struct Env { Env *next; unsigned char mark; Env *parent; JObj *gobj; int n, cap; JStr **names; Val *vals; };

extern Val V_UNDEFINED, V_NULLV;
static inline Val vnum(double n) { Val v; v.t = V_NUM; v.u.n = n; return v; }
static inline Val vbool(int b) { Val v; v.t = V_BOOL; v.u.b = b != 0; return v; }
static inline Val vobj(JObj *o) { Val v; v.t = V_OBJ; v.u.o = o; return v; }
static inline Val vstr(JStr *s) { Val v; v.t = V_STR; v.u.s = s; return v; }

/* ---- public engine API ---- */
void js_init(void *stack_base);
void js_set_limits(long steps_per_call, int stack_bytes);
int  js_eval(const char *src, int len, const char *name, Val *result);   /* 0 ok, 1 exception (message in js_errmsg) */
int  js_call(Val f, Val thisv, int argc, Val *argv, Val *result);        /* protected call */
extern char js_errmsg[256];
void js_gc(void);
extern JObj *js_global;
extern void (*js_log)(const char *s);

/* helpers used by the host glue */
JStr *js_atom(const char *s);
JStr *js_newstr(const char *s, int len);
Val   js_str(const char *s);
JObj *js_newobj(void);
JObj *js_newarr(void);
void  js_arr_push(JObj *a, Val v);
JObj *js_newfn(const char *name, NativeFn f, int magic);
void  js_setprop(JObj *o, const char *name, Val v);
Val   js_getprop(Val o, const char *name);
void  js_defn(JObj *o, const char *name, NativeFn f, int magic);
double js_tonum(Val v);
JStr  *js_tostr(Val v);
int    js_truthy(Val v);
int    js_isfn(Val v);
void   js_throw_error(const char *type, const char *fmt, ...);
int    js_current_magic(void);
JObj  *js_newhost(int id, void *ptr, JObj *proto);
#endif

#include <stdint.h>
#include <stdarg.h>

/* ================= core: values, strings, objects ================= */
Val V_UNDEFINED = {V_UNDEF}, V_NULLV = {V_NULL};
#define UNDEF V_UNDEFINED
#define NULLV V_NULLV

typedef struct { int type; int line; } Dummy_;
static struct {
    JObj *objs; JStr *strs; Env *envs;
    size_t bytes, gc_limit;
    JStr **atoms; int natoms, catoms;
    char *stack_base; long stack_limit; int depth;
    jmp_buf *jb; Val exc;
    int ctl; Val ret; JStr *label;
    long steps, step_limit;
    int is_new; int magic;
    JObj *P_obj, *P_fun, *P_arr, *P_str, *P_num, *P_bool, *P_err, *P_map, *P_set, *P_date;
    JObj *global; Env *genv;
    JStr *a_length, *a_prototype, *a_constructor, *a_name, *a_message, *a_this, *a_arguments, *a_fn, *a_proto, *a_get, *a_set, *a_empty, *a_undefined, *a_toString, *a_valueOf, *a_next, *a_done, *a_value, *a_callee;
} J;
JObj *js_global;
char js_errmsg[256];
void (*js_log)(const char *s);

/* ---- memory / strings ---- */
static unsigned hash_bytes(const char *s, int n) { unsigned h = 2166136261u; while (n--) { h ^= (unsigned char)*s++; h *= 16777619u; } return h; }
static void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) { fprintf(stderr, "out of memory\n"); exit(1); } return p; }
static void *xrealloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) { fprintf(stderr, "out of memory\n"); exit(1); } return p; }
static void throw_val(Val v);
JStr *js_newstr(const char *s, int len) {
    JStr *r = (JStr *)xmalloc(sizeof(JStr) + len);
    r->len = len; if (s) memcpy(r->s, s, len); r->s[len] = 0; r->hash = 0; r->mark = 0; r->atom = 0;
    r->next = J.strs; J.strs = r; J.bytes += sizeof(JStr) + len;
    return r;
}
static JStr *new_strh(const char *s, int len) { JStr *r = js_newstr(s, len); return r; }
static JStr *intern(const char *s, int len) {
    unsigned h = hash_bytes(s, len), i; JStr *r;
    if (J.catoms == 0 || J.natoms * 2 >= J.catoms) {
        int nc = J.catoms ? J.catoms * 2 : 1024, k; JStr **na = (JStr **)xmalloc(sizeof(JStr *) * nc);
        memset(na, 0, sizeof(JStr *) * nc);
        for (k = 0; k < J.catoms; k++) if (J.atoms[k]) { unsigned j = J.atoms[k]->hash & (nc - 1); while (na[j]) j = (j + 1) & (nc - 1); na[j] = J.atoms[k]; }
        free(J.atoms); J.atoms = na; J.catoms = nc;
    }
    i = h & (J.catoms - 1);
    while ((r = J.atoms[i]) != NULL) { if (r->hash == h && r->len == len && !memcmp(r->s, s, len)) return r; i = (i + 1) & (J.catoms - 1); }
    r = (JStr *)xmalloc(sizeof(JStr) + len);
    r->len = len; memcpy(r->s, s, len); r->s[len] = 0; r->hash = h; r->mark = 1; r->atom = 1; r->next = NULL;
    J.atoms[i] = r; J.natoms++;
    return r;
}
JStr *js_atom(const char *s) { return intern(s, (int)strlen(s)); }
static JStr *to_atom(JStr *s) { if (s->atom) return s; if (!s->hash) s->hash = hash_bytes(s->s, s->len); return intern(s->s, s->len); }
Val js_str(const char *s) { return vstr(js_newstr(s, (int)strlen(s))); }
static Val vstrn(const char *s, int n) { return vstr(js_newstr(s, n)); }
static Val vatom(const char *s) { return vstr(js_atom(s)); }

/* ---- objects ---- */
JObj *js_newobj_p(JObj *proto, int cls) {
    JObj *o = (JObj *)xmalloc(sizeof(JObj));
    memset(o, 0, sizeof *o);
    o->cls = (unsigned char)cls; o->proto = proto; o->next = J.objs; J.objs = o; J.bytes += sizeof(JObj);
    return o;
}
JObj *js_newobj(void) { return js_newobj_p(J.P_obj, C_OBJ); }
JObj *js_newarr(void) { return js_newobj_p(J.P_arr, C_ARR); }
JObj *js_newhost(int id, void *ptr, JObj *proto) { JObj *o = js_newobj_p(proto ? proto : J.P_obj, C_HOST); o->d.host.id = id; o->d.host.ptr = ptr; return o; }
static void arr_reserve(JObj *a, int n) {
    if (n > a->d.arr.cap) { int nc = a->d.arr.cap ? a->d.arr.cap * 2 : 8; if (nc < n) nc = n; a->d.arr.v = (Val *)xrealloc(a->d.arr.v, sizeof(Val) * nc); J.bytes += sizeof(Val) * (nc - a->d.arr.cap); a->d.arr.cap = nc; }
}
void js_arr_push(JObj *a, Val v) { arr_reserve(a, a->d.arr.len + 1); a->d.arr.v[a->d.arr.len++] = v; }
static void arr_setlen(JObj *a, int n) {
    int i;
    if (n < 0) n = 0;
    if (n > a->d.arr.len) { arr_reserve(a, n); for (i = a->d.arr.len; i < n; i++) a->d.arr.v[i] = UNDEF; }
    a->d.arr.len = n;
}
static Prop *find_prop(JObj *o, JStr *k) {
    int i;
    if (o->h) {
        unsigned j = (k->hash ? k->hash : (k->hash = hash_bytes(k->s, k->len))) & (o->hc - 1);
        while (o->h[j]) { Prop *p = &o->p[o->h[j] - 1]; if (p->key == k) return p; j = (j + 1) & (o->hc - 1); }
        return NULL;
    }
    for (i = 0; i < o->np; i++) if (o->p[i].key == k) return &o->p[i];
    return NULL;
}
static void rehash(JObj *o) {
    int i; unsigned j;
    free(o->h); o->h = NULL; o->hc = 0;
    if (o->np <= 8) return;
    o->hc = 16; while (o->hc < o->np * 2 + 2) o->hc *= 2;
    o->h = (int *)xmalloc(sizeof(int) * o->hc); memset(o->h, 0, sizeof(int) * o->hc);
    for (i = 0; i < o->np; i++) { j = o->p[i].key->hash & (o->hc - 1); while (o->h[j]) j = (j + 1) & (o->hc - 1); o->h[j] = i + 1; }
}
static Prop *add_prop(JObj *o, JStr *k, Val v) {
    Prop *p;
    if (o->np >= o->cp) { int nc = o->cp ? o->cp * 2 : 4; o->p = (Prop *)xrealloc(o->p, sizeof(Prop) * nc); J.bytes += sizeof(Prop) * (nc - o->cp); o->cp = nc; }
    if (!k->hash) k->hash = hash_bytes(k->s, k->len);
    p = &o->p[o->np++]; p->key = k; p->v = v; p->acc = 0;
    if (o->h) { if (o->np * 2 + 2 > o->hc) rehash(o); else { unsigned j = k->hash & (o->hc - 1); while (o->h[j]) j = (j + 1) & (o->hc - 1); o->h[j] = o->np; } }
    else if (o->np > 8) rehash(o);
    return p;
}
static void del_prop(JObj *o, JStr *k) {
    int i;
    for (i = 0; i < o->np; i++) if (o->p[i].key == k) { memmove(&o->p[i], &o->p[i + 1], sizeof(Prop) * (o->np - i - 1)); o->np--; rehash(o); return; }
}
static void def_own(JObj *o, JStr *k, Val v) { Prop *p = find_prop(o, k); if (p) { p->v = v; p->acc = 0; } else add_prop(o, k, v); }
void js_setprop(JObj *o, const char *name, Val v) { def_own(o, js_atom(name), v); }

/* ---- errors ---- */
static Val make_error(const char *type, const char *msg);
void js_throw_error(const char *type, const char *fmt, ...);
static void throw_val(Val v) {
    J.exc = v;
    if (J.jb) longjmp(*J.jb, 1);
    fprintf(stderr, "uncaught exception outside protected call\n"); exit(2);
}
#include <stdarg.h>
void js_throw_error(const char *type, const char *fmt, ...) {
    char buf[256]; va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    throw_val(make_error(type, buf));
}
#define THROW_TYPE(...) js_throw_error("TypeError", __VA_ARGS__)

/* ---- number <-> string ---- */
static JStr *num_to_str(double d) {
    char buf[64], dig[40]; int n, k, p, exp10, i, nd; char *e;
    if (d != d) return js_atom("NaN");
    if (d == 0) return js_atom("0");
    if (isinf(d)) return js_atom(d < 0 ? "-Infinity" : "Infinity");
    if (d == floor(d) && fabs(d) < 1e15) { snprintf(buf, sizeof buf, "%.0f", d); return js_newstr(buf, (int)strlen(buf)); }
    for (p = 1; p <= 17; p++) { snprintf(buf, sizeof buf, "%.*e", p - 1, fabs(d)); if (strtod(buf, NULL) == fabs(d)) break; }
    e = strchr(buf, 'e'); exp10 = atoi(e + 1);
    nd = 0; for (i = 0; buf[i] != 'e'; i++) if (buf[i] != '.') dig[nd++] = buf[i];
    while (nd > 1 && dig[nd - 1] == '0') nd--;
    dig[nd] = 0; k = nd; n = exp10 + 1;
    { char out[96]; int o = 0;
      if (d < 0) out[o++] = '-';
      if (k <= n && n <= 21) { memcpy(out + o, dig, k); o += k; for (i = 0; i < n - k; i++) out[o++] = '0'; }
      else if (0 < n && n <= 21) { memcpy(out + o, dig, n); o += n; out[o++] = '.'; memcpy(out + o, dig + n, k - n); o += k - n; }
      else if (-6 < n && n <= 0) { out[o++] = '0'; out[o++] = '.'; for (i = 0; i < -n; i++) out[o++] = '0'; memcpy(out + o, dig, k); o += k; }
      else { out[o++] = dig[0]; if (k > 1) { out[o++] = '.'; memcpy(out + o, dig + 1, k - 1); o += k - 1; } o += snprintf(out + o, 16, "e%c%d", n - 1 < 0 ? '-' : '+', abs(n - 1)); }
      return js_newstr(out, o); }
}
static double str_to_num(JStr *s) {
    const char *p = s->s, *end = s->s + s->len; char *e; double d;
    while (p < end && isspace((unsigned char)*p)) p++;
    while (end > p && isspace((unsigned char)end[-1])) end--;
    if (p == end) return 0;
    if (end - p > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { d = (double)strtoull(p + 2, &e, 16); return e == end ? d : NAN; }
    if (end - p > 2 && p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) { d = (double)strtoull(p + 2, &e, 2); return e == end ? d : NAN; }
    if (end - p > 2 && p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) { d = (double)strtoull(p + 2, &e, 8); return e == end ? d : NAN; }
    if (end - p == 8 && !memcmp(p, "Infinity", 8)) return INFINITY;
    if (end - p == 9 && !memcmp(p, "+Infinity", 9)) return INFINITY;
    if (end - p == 9 && !memcmp(p, "-Infinity", 9)) return -INFINITY;
    if (!(isdigit((unsigned char)*p) || *p == '.' || *p == '-' || *p == '+')) return NAN;
    { char tmp[128]; int n = (int)(end - p); if (n > 120) return NAN; memcpy(tmp, p, n); tmp[n] = 0; d = strtod(tmp, &e); return *e ? NAN : d; }
}

/* ---- conversions ---- */
static Val call_val(Val f, Val thisv, int argc, Val *argv);
static Val getp(Val o, JStr *k);
int js_isfn(Val v) { return v.t == V_OBJ && (v.u.o->cls == C_FUN || v.u.o->cls == C_NAT || v.u.o->cls == C_BOUND); }
static int is_arr(Val v) { return v.t == V_OBJ && v.u.o->cls == C_ARR; }
static Val to_prim(Val v, int hint_str) {
    if (v.t != V_OBJ) return v;
    { JStr *order[2]; int i; order[0] = hint_str ? J.a_toString : J.a_valueOf; order[1] = hint_str ? J.a_valueOf : J.a_toString;
      for (i = 0; i < 2; i++) { Val f = getp(v, order[i]); if (js_isfn(f)) { Val r = call_val(f, v, 0, NULL); if (r.t != V_OBJ) return r; } } }
    THROW_TYPE("Cannot convert object to primitive value");
    return UNDEF;
}
double js_tonum(Val v) {
    switch (v.t) {
        case V_UNDEF: return NAN; case V_NULL: return 0; case V_BOOL: return v.u.b; case V_NUM: return v.u.n;
        case V_STR: return str_to_num(v.u.s);
        default: return js_tonum(to_prim(v, 0));
    }
}
JStr *js_tostr(Val v) {
    switch (v.t) {
        case V_UNDEF: return J.a_undefined; case V_NULL: return js_atom("null");
        case V_BOOL: return js_atom(v.u.b ? "true" : "false");
        case V_NUM: return num_to_str(v.u.n);
        case V_STR: return v.u.s;
        default: return js_tostr(to_prim(v, 1));
    }
}
int js_truthy(Val v) {
    switch (v.t) {
        case V_UNDEF: case V_NULL: return 0; case V_BOOL: return v.u.b;
        case V_NUM: return !(v.u.n == 0 || v.u.n != v.u.n);
        case V_STR: return v.u.s->len > 0; default: return 1;
    }
}
static int32_t to_i32(double d) { if (d != d || isinf(d)) return 0; if (fabs(d) < 2147483648.0) return (int32_t)d; { double m = fmod(trunc(d), 4294967296.0); if (m < 0) m += 4294967296.0; return (int32_t)(uint32_t)m; } }
static uint32_t to_u32(double d) { return (uint32_t)to_i32(d); }
static int strict_eq(Val a, Val b) {
    if (a.t != b.t) return 0;
    switch (a.t) { case V_UNDEF: case V_NULL: return 1; case V_BOOL: return a.u.b == b.u.b; case V_NUM: return a.u.n == b.u.n;
        case V_STR: return a.u.s == b.u.s || (a.u.s->len == b.u.s->len && !memcmp(a.u.s->s, b.u.s->s, a.u.s->len)); default: return a.u.o == b.u.o; }
}
static int loose_eq(Val a, Val b) {
    if (a.t == b.t) return strict_eq(a, b);
    if ((a.t == V_UNDEF || a.t == V_NULL) && (b.t == V_UNDEF || b.t == V_NULL)) return 1;
    if (a.t == V_UNDEF || a.t == V_NULL || b.t == V_UNDEF || b.t == V_NULL) return 0;
    if (a.t == V_OBJ && b.t != V_OBJ) return loose_eq(to_prim(a, 0), b);
    if (b.t == V_OBJ && a.t != V_OBJ) return loose_eq(a, to_prim(b, 0));
    return js_tonum(a) == js_tonum(b);
}
static int same_value_zero(Val a, Val b) { if (a.t == V_NUM && b.t == V_NUM && a.u.n != a.u.n && b.u.n != b.u.n) return 1; return strict_eq(a, b); }
static const char *typeof_str(Val v) {
    switch (v.t) { case V_UNDEF: return "undefined"; case V_NULL: return "object"; case V_BOOL: return "boolean"; case V_NUM: return "number"; case V_STR: return "string"; default: return js_isfn(v) ? "function" : "object"; }
}
static JStr *str_concat(JStr *a, JStr *b) {
    JStr *r; if (!a->len) return b; if (!b->len) return a;
    r = js_newstr(NULL, a->len + b->len); memcpy(r->s, a->s, a->len); memcpy(r->s + a->len, b->s, b->len); r->s[a->len + b->len] = 0; return r;
}
static int is_index_str(JStr *s, int *out) {
    int i, n = 0; if (!s->len || s->len > 9) return 0; if (s->s[0] == '0' && s->len > 1) return 0;
    for (i = 0; i < s->len; i++) { if (!isdigit((unsigned char)s->s[i])) return 0; n = n * 10 + (s->s[i] - '0'); }
    *out = n; return 1;
}

/* ---- property get / set ---- */
static Val call_getter(Val getter, Val thisv) { return call_val(getter, thisv, 0, NULL); }
static Val make_proto_for(JObj *f);
static Val getp_obj(JObj *o, JStr *k, Val receiver) {
    JObj *c = o;
    while (c) {
        Prop *p = find_prop(c, k);
        if (p) {
            if (p->acc) { Val g = getp(p->v, J.a_get); return js_isfn(g) ? call_getter(g, receiver) : UNDEF; }
            return p->v;
        }
        if (c->cls == C_FUN && k == J.a_prototype) return make_proto_for(c);
        c = c->proto;
    }
    return UNDEF;
}
static Val getp(Val o, JStr *k) {
    int idx;
    switch (o.t) {
        case V_OBJ: {
            JObj *ob = o.u.o;
            if (ob->cls == C_ARR) {
                if (k == J.a_length) return vnum(ob->d.arr.len);
                if (is_index_str(k, &idx)) return idx < ob->d.arr.len ? ob->d.arr.v[idx] : UNDEF;
            }
            return getp_obj(ob, k, o);
        }
        case V_STR:
            if (k == J.a_length) return vnum(o.u.s->len);
            if (is_index_str(k, &idx)) return idx < o.u.s->len ? vstrn(o.u.s->s + idx, 1) : UNDEF;
            return getp_obj(J.P_str, k, o);
        case V_NUM: return getp_obj(J.P_num, k, o);
        case V_BOOL: return getp_obj(J.P_bool, k, o);
        default:
            THROW_TYPE("Cannot read properties of %s (reading '%s')", o.t == V_NULL ? "null" : "undefined", k->s);
    }
    return UNDEF;
}
static Val getv(Val o, Val key) {
    if (key.t == V_NUM && o.t == V_OBJ && o.u.o->cls == C_ARR) {
        double d = key.u.n; int i = (int)d;
        if (i == d && i >= 0) return i < o.u.o->d.arr.len ? o.u.o->d.arr.v[i] : UNDEF;
    }
    if (key.t == V_NUM && o.t == V_STR) { int i = (int)key.u.n; if (i == key.u.n && i >= 0 && i < o.u.s->len) return vstrn(o.u.s->s + i, 1); if (i == key.u.n) return UNDEF; }
    if (key.t == V_OBJ) key = vstr(js_tostr(key));
    return getp(o, to_atom(js_tostr(key)));
}
static void setp(Val o, JStr *k, Val v);
static void setp_obj(JObj *ob, JStr *k, Val v, Val receiver) {
    JObj *c; Prop *p = find_prop(ob, k);
    if (p && !p->acc) { p->v = v; return; }
    for (c = ob; c; c = c->proto) {
        Prop *q = find_prop(c, k);
        if (q && q->acc) { Val s = getp(q->v, J.a_set); if (js_isfn(s)) call_val(s, receiver, 1, &v); return; }
        if (q) break;
    }
    if (p) { p->v = v; return; }
    add_prop(ob, k, v);
}
static void setp(Val o, JStr *k, Val v) {
    int idx;
    if (o.t != V_OBJ) { if (o.t == V_UNDEF || o.t == V_NULL) THROW_TYPE("Cannot set properties of %s (setting '%s')", o.t == V_NULL ? "null" : "undefined", k->s); return; }
    if (o.u.o->cls == C_ARR) {
        JObj *a = o.u.o;
        if (k == J.a_length) { arr_setlen(a, (int)js_tonum(v)); return; }
        if (is_index_str(k, &idx)) { if (idx >= a->d.arr.len) arr_setlen(a, idx + 1); a->d.arr.v[idx] = v; return; }
    }
    setp_obj(o.u.o, k, v, o);
}
static void setv(Val o, Val key, Val v) {
    if (key.t == V_NUM && o.t == V_OBJ && o.u.o->cls == C_ARR) {
        double d = key.u.n; int i = (int)d; JObj *a = o.u.o;
        if (i == d && i >= 0 && i < 50000000) { if (i >= a->d.arr.len) arr_setlen(a, i + 1); a->d.arr.v[i] = v; return; }
    }
    if (key.t == V_OBJ) key = vstr(js_tostr(key));
    setp(o, to_atom(js_tostr(key)), v);
}
Val js_getprop(Val o, const char *name) { return getp(o, js_atom(name)); }
static int has_prop(Val o, JStr *k) {
    JObj *c; int idx;
    if (o.t == V_STR) { if (k == J.a_length) return 1; if (is_index_str(k, &idx)) return idx < o.u.s->len; return 0; }
    if (o.t != V_OBJ) THROW_TYPE("Cannot use 'in' operator");
    if (o.u.o->cls == C_ARR) { if (k == J.a_length) return 1; if (is_index_str(k, &idx)) return idx < o.u.o->d.arr.len; }
    for (c = o.u.o; c; c = c->proto) if (find_prop(c, k)) return 1;
    return 0;
}

/* ---- functions ---- */
JObj *js_newfn(const char *name, NativeFn f, int magic) {
    JObj *o = js_newobj_p(J.P_fun, C_NAT);
    o->d.nat.f = f; o->d.nat.magic = magic;
    if (name) def_own(o, J.a_name, js_str(name));
    return o;
}
void js_defn(JObj *o, const char *name, NativeFn f, int magic) { def_own(o, js_atom(name), vobj(js_newfn(name, f, magic))); }
int js_current_magic(void) { return J.magic; }
static Val make_proto_for(JObj *f) {
    JObj *p; Prop *pp;
    if (f->flags & OF_ARROW) return UNDEF;
    p = js_newobj(); def_own(p, J.a_constructor, vobj(f));
    pp = find_prop(p, J.a_constructor); (void)pp;
    add_prop(f, J.a_prototype, vobj(p));
    return vobj(p);
}

/* ================= lexer + parser ================= */
enum { N_NUM, N_STR, N_TEMPLATE, N_IDENT, N_THIS, N_BOOL, N_NULL, N_ARRAY, N_OBJECT, N_PROP, N_FUNC, N_CLASS, N_UNARY, N_UPDATE,
       N_BINARY, N_LOGICAL, N_ASSIGN, N_COND, N_CALL, N_NEW, N_MEMBER, N_DOT, N_SEQ, N_SPREAD, N_SUPERCALL, N_SUPERMEM, N_HOLE,
       N_ARRPAT, N_OBJPAT, N_DEFAULT, N_DECL,
       N_VAR, N_EXPR, N_BLOCK, N_IF, N_FOR, N_FORIN, N_FOROF, N_WHILE, N_DOWHILE, N_RETURN, N_BREAK, N_CONTINUE, N_THROW, N_TRY,
       N_SWITCH, N_CASE, N_FUNCDECL, N_CLASSDECL, N_EMPTY, N_LABELED, N_PROGRAM };
enum { OP_ADD = 1, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_EXP, OP_SHL, OP_SHR, OP_USHR, OP_BAND, OP_BOR, OP_BXOR, OP_LT, OP_GT, OP_LE, OP_GE,
       OP_EQ, OP_NE, OP_SEQ, OP_SNE, OP_IN, OP_INSTANCEOF, OP_AND, OP_OR, OP_NULLISH };
#define F_ARROW 1
#define F_EXPRBODY 2
#define F_USEARGS 4
#define F_USESUPER 8
#define F_CLASSCTOR 16
#define F_DERIVED 32
#define F_LEX 64
#define F_PREFIX 128
#define F_OPT 256
#define F_STATIC 512
#define F_LEXFOR 1024
#define F_METHOD 2048

struct Node { unsigned char t, op; unsigned short fl; int line; Node *a, *b, *c, *d, *next; JStr *name; double num; JStr **vars; int nvars; Node *hoist; };
enum { T_EOF, T_NUM, T_STR, T_TPL, T_NAME, T_PUNCT };
typedef struct { int type; char op[5]; JStr *name; double num; int nl, pos, end; } Tok;
typedef struct FnCtx { JStr **vars; int nvars, cap; int is_arrow; struct FnCtx *up; Node *fn; } FnCtx;
static struct { const char *src; int len, pos, line; Tok tok; FnCtx *fn; char err[200]; jmp_buf jb; const char *file; } P;

static void perr(const char *fmt, ...) {
    va_list ap; char m[150]; va_start(ap, fmt); vsnprintf(m, sizeof m, fmt, ap); va_end(ap);
    snprintf(P.err, sizeof P.err, "SyntaxError: %s (line %d)", m, P.line);
    longjmp(P.jb, 1);
}
static Node *mk(int t) { Node *n = (Node *)xmalloc(sizeof(Node)); memset(n, 0, sizeof *n); n->t = (unsigned char)t; n->line = P.line; return n; }
static int utf8_enc(unsigned cp, char *o) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 63)); o[2] = (char)(0x80 | (cp & 63)); return 3; }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 63)); o[2] = (char)(0x80 | ((cp >> 6) & 63)); o[3] = (char)(0x80 | (cp & 63)); return 4;
}
static int is_idstart(int c) { return isalpha(c) || c == '_' || c == '$' || c >= 0x80 || c == '#'; }
static int is_idpart(int c) { return isalnum(c) || c == '_' || c == '$' || c >= 0x80; }

/* skip a template literal starting after the opening backtick; returns pos after closing backtick */
static int skip_template(int pos) {
    while (pos < P.len) {
        char c = P.src[pos];
        if (c == '\\') { pos += 2; continue; }
        if (c == '`') return pos + 1;
        if (c == '$' && pos + 1 < P.len && P.src[pos + 1] == '{') {
            int depth = 1; pos += 2;
            while (pos < P.len && depth) {
                c = P.src[pos];
                if (c == '{') depth++; else if (c == '}') depth--;
                else if (c == '`') { pos = skip_template(pos + 1); continue; }
                else if (c == '"' || c == '\'') { char q = c; pos++; while (pos < P.len && P.src[pos] != q) { if (P.src[pos] == '\\') pos++; pos++; } }
                pos++;
            }
            continue;
        }
        if (c == '\n') P.line++;
        pos++;
    }
    perr("unterminated template literal"); return pos;
}
static int read_escape(int *pos, char *out) {   /* after backslash; returns bytes written */
    const char *s = P.src; int p = *pos; char c = s[p++]; unsigned cp;
    switch (c) {
        case 'n': *out = '\n'; break; case 't': *out = '\t'; break; case 'r': *out = '\r'; break; case 'b': *out = '\b'; break;
        case 'f': *out = '\f'; break; case 'v': *out = '\v'; break; case '0': *out = 0; break;
        case 'x': cp = (unsigned)strtoul((char[]){s[p], s[p + 1], 0}, NULL, 16); p += 2; *pos = p; return utf8_enc(cp, out);
        case 'u':
            if (s[p] == '{') { char *e; cp = (unsigned)strtoul(s + p + 1, &e, 16); p = (int)(e - s) + 1; }
            else { char h[5] = {s[p], s[p + 1], s[p + 2], s[p + 3], 0}; cp = (unsigned)strtoul(h, NULL, 16); p += 4;
                   if (cp >= 0xD800 && cp < 0xDC00 && s[p] == '\\' && s[p + 1] == 'u') { char h2[5] = {s[p + 2], s[p + 3], s[p + 4], s[p + 5], 0}; unsigned lo = (unsigned)strtoul(h2, NULL, 16); if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; } } }
            *pos = p; return utf8_enc(cp, out);
        case '\r': if (s[p] == '\n') p++; *pos = p; return 0;
        case '\n': P.line++; *pos = p; return 0;
        default: *out = c; break;
    }
    *pos = p; return 1;
}
static void next(void) {
    const char *s = P.src; int p = P.pos, nl = 0; Tok *t = &P.tok;
    for (;;) {
        while (p < P.len && isspace((unsigned char)s[p])) { if (s[p] == '\n') { P.line++; nl = 1; } p++; }
        if (p + 1 < P.len && s[p] == '/' && s[p + 1] == '/') { while (p < P.len && s[p] != '\n') p++; continue; }
        if (p + 1 < P.len && s[p] == '/' && s[p + 1] == '*') { p += 2; while (p + 1 < P.len && !(s[p] == '*' && s[p + 1] == '/')) { if (s[p] == '\n') { P.line++; nl = 1; } p++; } p += 2; continue; }
        break;
    }
    memset(t, 0, sizeof *t); t->nl = nl; t->pos = p;
    if (p >= P.len) { t->type = T_EOF; P.pos = p; return; }
    { unsigned char c = (unsigned char)s[p];
      if (is_idstart(c)) { int b = p++; while (p < P.len && is_idpart((unsigned char)s[p])) p++; t->type = T_NAME; t->name = intern(s + b, p - b); P.pos = p; return; }
      if (isdigit(c) || (c == '.' && p + 1 < P.len && isdigit((unsigned char)s[p + 1]))) {
          char tmp[80]; int n = 0; double d;
          if (c == '0' && p + 1 < P.len && strchr("xXbBoO", s[p + 1])) {
              int base = (s[p + 1] == 'x' || s[p + 1] == 'X') ? 16 : (s[p + 1] == 'b' || s[p + 1] == 'B') ? 2 : 8; char *e; p += 2;
              while (p < P.len && (isalnum((unsigned char)s[p]) || s[p] == '_')) { if (s[p] != '_' && n < 70) tmp[n++] = s[p]; p++; }
              tmp[n] = 0; d = (double)strtoull(tmp, &e, base);
          } else {
              while (p < P.len && (isdigit((unsigned char)s[p]) || s[p] == '_')) { if (s[p] != '_' && n < 70) tmp[n++] = s[p]; p++; }
              if (p < P.len && s[p] == '.') { tmp[n++] = '.'; p++; while (p < P.len && (isdigit((unsigned char)s[p]) || s[p] == '_')) { if (s[p] != '_' && n < 70) tmp[n++] = s[p]; p++; } }
              if (p < P.len && (s[p] == 'e' || s[p] == 'E') && (isdigit((unsigned char)s[p + 1]) || ((s[p + 1] == '+' || s[p + 1] == '-') && isdigit((unsigned char)s[p + 2])))) {
                  tmp[n++] = 'e'; p++; if (s[p] == '+' || s[p] == '-') tmp[n++] = s[p++]; while (p < P.len && isdigit((unsigned char)s[p])) tmp[n++] = s[p++]; }
              tmp[n] = 0; d = strtod(tmp, NULL);
          }
          if (p < P.len && s[p] == 'n') p++;   /* BigInt suffix: treated as number */
          t->type = T_NUM; t->num = d; P.pos = p; return;
      }
      if (c == '"' || c == '\'') {
          char *buf = (char *)xmalloc(P.len - p + 8); int n = 0; char q = (char)c; p++;
          while (p < P.len && s[p] != q) {
              if (s[p] == '\\') { p++; n += read_escape(&p, buf + n); }
              else { if (s[p] == '\n') perr("unterminated string"); buf[n++] = s[p++]; }
          }
          if (p >= P.len) perr("unterminated string");
          p++; t->type = T_STR; t->name = intern(buf, n); free(buf); P.pos = p; return;
      }
      if (c == '`') { t->type = T_TPL; t->end = skip_template(p + 1); P.pos = t->end; return; }
      { static const char *ops[] = {">>>=", "...", "===", "!==", "**=", "<<=", ">>=", ">>>", "&&=", "||=", "??=", "=>", "==", "!=", "<=", ">=", "&&", "||", "??", "?.", "++", "--", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "**", NULL };
        int i;
        for (i = 0; ops[i]; i++) { int l = (int)strlen(ops[i]); if (!strncmp(s + p, ops[i], l)) {
            if (!strcmp(ops[i], "?.") && p + 2 < P.len && isdigit((unsigned char)s[p + 2])) continue;
            strcpy(t->op, ops[i]); t->type = T_PUNCT; P.pos = p + l; return; } }
        t->op[0] = s[p]; t->op[1] = 0; t->type = T_PUNCT; P.pos = p + 1; return; }
    }
}
static int is_p(const char *op) { return P.tok.type == T_PUNCT && !strcmp(P.tok.op, op); }
static int is_n(const char *nm) { return P.tok.type == T_NAME && !strcmp(P.tok.name->s, nm); }
static int accept_p(const char *op) { if (is_p(op)) { next(); return 1; } return 0; }
static int accept_n(const char *nm) { if (is_n(nm)) { next(); return 1; } return 0; }
static void expect_p(const char *op) { if (!accept_p(op)) perr("expected '%s' near '%s'", op, P.tok.type == T_EOF ? "end of input" : P.tok.type == T_PUNCT ? P.tok.op : P.tok.name ? P.tok.name->s : "?"); }
static void semicolon(void) { if (accept_p(";")) return; if (is_p("}") || P.tok.type == T_EOF || P.tok.nl) return; perr("unexpected token '%s'", P.tok.type == T_PUNCT ? P.tok.op : P.tok.name ? P.tok.name->s : "?"); }
static int is_reserved(const char *n) {
    static const char *k[] = {"break","case","catch","class","const","continue","debugger","default","delete","do","else","export","extends","finally","for","function","if","import","in","instanceof","new","return","super","switch","this","throw","try","typeof","var","void","while","with","null","true","false",NULL};
    int i; for (i = 0; k[i]; i++) if (!strcmp(n, k[i])) return 1; return 0;
}

static void ctx_var(JStr *name) {
    FnCtx *f = P.fn; int i;
    for (i = 0; i < f->nvars; i++) if (f->vars[i] == name) return;
    if (f->nvars >= f->cap) { f->cap = f->cap ? f->cap * 2 : 8; f->vars = (JStr **)xrealloc(f->vars, sizeof(JStr *) * f->cap); }
    f->vars[f->nvars++] = name;
}
static void pattern_vars(Node *n) {
    if (!n) return;
    switch (n->t) {
        case N_IDENT: ctx_var(n->name); break;
        case N_DEFAULT: pattern_vars(n->a); break;
        case N_SPREAD: pattern_vars(n->a); break;
        case N_ARRPAT: { Node *e; for (e = n->a; e; e = e->next) pattern_vars(e); } break;
        case N_OBJPAT: { Node *e; for (e = n->a; e; e = e->next) { if (e->t == N_SPREAD) pattern_vars(e->a); else pattern_vars(e->a); } } break;
    }
}
static Node *parse_assign(void); static Node *parse_expr(void); static Node *parse_stmt(void); static Node *parse_func(int kind, int flags); static Node *parse_class(void);
static Node *parse_binding(void);

static Node *parse_template(Tok tk) {
    Node *head = NULL, **tail = &head; int p = tk.pos + 1, end = tk.end - 1; char *buf = (char *)xmalloc(end - p + 8); int n = 0;
    while (p < end) {
        char c = P.src[p];
        if (c == '\\') { p++; n += read_escape(&p, buf + n); continue; }
        if (c == '$' && P.src[p + 1] == '{') {
            Node *s = mk(N_STR); s->name = intern(buf, n); n = 0; *tail = s; tail = &s->next;
            P.pos = p + 2; next();
            { Node *e = parse_expr(); if (!is_p("}")) perr("expected '}' in template"); *tail = e; while (*tail) tail = &(*tail)->next;
              /* wrap to avoid clobbering e->next */ }
            p = P.pos; continue;
        }
        if (c == '\n') P.line++;
        buf[n++] = c; p++;
    }
    { Node *s = mk(N_STR); s->name = intern(buf, n); *tail = s; }
    free(buf);
    { Node *t = mk(N_TEMPLATE); t->a = head; return t; }
}

/* ---- parser helpers ---- */
static int noin;
static Tok peek_tok(void) { int pos = P.pos, line = P.line; Tok t = P.tok, r; next(); r = P.tok; P.pos = pos; P.line = line; P.tok = t; return r; }
static void fn_flag(unsigned short f) { FnCtx *c = P.fn; while (c && c->is_arrow) c = c->up; if (c && c->fn) c->fn->fl |= f; }
static Node *to_pattern(Node *e) {
    Node *n, *x, **tail;
    switch (e->t) {
        case N_IDENT: case N_DOT: case N_MEMBER: case N_ARRPAT: case N_OBJPAT: case N_DEFAULT: return e;
        case N_ARRAY: {
            n = mk(N_ARRPAT); tail = &n->a;
            for (x = e->a; x;) { Node *nx = x->next, *c; x->next = NULL;
                if (x->t == N_HOLE) c = x; else if (x->t == N_SPREAD) { x->a = to_pattern(x->a); c = x; }
                else if (x->t == N_ASSIGN && x->op == 0) { c = mk(N_DEFAULT); c->a = to_pattern(x->a); c->b = x->b; }
                else c = to_pattern(x);
                *tail = c; tail = &c->next; x = nx; }
            return n; }
        case N_OBJECT: {
            n = mk(N_OBJPAT); tail = &n->a;
            for (x = e->a; x;) { Node *nx = x->next, *c, *v; x->next = NULL;
                if (x->op == 2) { c = mk(N_SPREAD); c->a = to_pattern(x->a); }
                else { v = x->a; c = x;
                    if (v->t == N_ASSIGN && v->op == 0) { Node *d = mk(N_DEFAULT); d->a = to_pattern(v->a); d->b = v->b; c->a = d; } else c->a = to_pattern(v); }
                *tail = c; tail = &c->next; x = nx; }
            return n; }
        case N_ASSIGN: if (e->op == 0) { Node *d = mk(N_DEFAULT); d->a = to_pattern(e->a); d->b = e->b; return d; } /* fallthrough */
        default: perr("invalid assignment target"); return NULL;
    }
}
static Node *parse_binding(void) {
    Node *n;
    if (is_p("[")) {
        Node **tail; n = mk(N_ARRPAT); next(); tail = &n->a;
        while (!is_p("]")) {
            Node *e;
            if (is_p(",")) { e = mk(N_HOLE); *tail = e; tail = &e->next; next(); continue; }
            if (accept_p("...")) { e = mk(N_SPREAD); e->a = parse_binding(); }
            else { e = parse_binding(); if (accept_p("=")) { Node *d = mk(N_DEFAULT); d->a = e; d->b = parse_assign(); e = d; } }
            *tail = e; tail = &e->next;
            if (!is_p("]")) expect_p(",");
        }
        next(); return n;
    }
    if (is_p("{")) {
        Node **tail; n = mk(N_OBJPAT); next(); tail = &n->a;
        while (!is_p("}")) {
            Node *e;
            if (accept_p("...")) { e = mk(N_SPREAD); e->a = parse_binding(); }
            else {
                e = mk(N_PROP);
                if (accept_p("[")) { e->op = 1; e->b = parse_assign(); expect_p("]"); }
                else if (P.tok.type == T_NAME || P.tok.type == T_STR) { e->name = P.tok.name; next(); }
                else if (P.tok.type == T_NUM) { e->name = num_to_str(P.tok.num); e->name = to_atom(e->name); next(); }
                else perr("bad destructuring pattern");
                if (accept_p(":")) e->a = parse_binding();
                else { Node *id = mk(N_IDENT); id->name = e->name; e->a = id; }
                if (accept_p("=")) { Node *d = mk(N_DEFAULT); d->a = e->a; d->b = parse_assign(); e->a = d; }
            }
            *tail = e; tail = &e->next;
            if (!is_p("}")) expect_p(",");
        }
        next(); return n;
    }
    if (P.tok.type == T_NAME && !is_reserved(P.tok.name->s)) { n = mk(N_IDENT); n->name = P.tok.name; next(); return n; }
    perr("expected identifier");
    return NULL;
}
static Node *parse_params(void) {
    Node *head = NULL, **tail = &head;
    expect_p("(");
    while (!is_p(")")) {
        Node *e;
        if (accept_p("...")) { e = mk(N_SPREAD); e->a = parse_binding(); }
        else { e = parse_binding(); if (accept_p("=")) { Node *d = mk(N_DEFAULT); d->a = e; d->b = parse_assign(); e = d; } }
        *tail = e; tail = &e->next;
        if (!is_p(")")) expect_p(",");
    }
    next(); return head;
}
static void begin_fn(FnCtx *c, Node *fn, int arrow) { memset(c, 0, sizeof *c); c->is_arrow = arrow; c->up = P.fn; c->fn = fn; P.fn = c; }
static void end_fn(FnCtx *c, Node *fn) { fn->vars = c->vars; fn->nvars = c->nvars; P.fn = c->up; }
static Node *parse_stmt_list(Node **hoist, int *lex, int until_brace) {
    Node *head = NULL, **tail = &head, *hl = NULL, **ht = &hl;
    while (!(until_brace ? is_p("}") : P.tok.type == T_EOF)) {
        Node *s;
        if (P.tok.type == T_EOF) perr("unexpected end of input");
        if (is_n("case") || is_n("default")) break;
        s = parse_stmt();
        if (s->t == N_FUNCDECL) { *ht = s; ht = &s->b; if (lex) *lex = 1; }
        else if ((s->t == N_VAR && s->op >= 1) || s->t == N_CLASSDECL) { if (lex) *lex = 1; }
        *tail = s; tail = &s->next;
    }
    *hoist = hl; return head;
}
static Node *parse_block_body(void) {      /* after '{' consumed; consumes '}' */
    Node *b = mk(N_BLOCK); int lex = 0;
    b->a = parse_stmt_list(&b->hoist, &lex, 1);
    if (lex) b->fl |= F_LEX;
    expect_p("}"); return b;
}
static Node *parse_fn_rest(Node *fn, int arrow_params_given, Node *params) {
    FnCtx c; begin_fn(&c, fn, 0);
    fn->a = arrow_params_given ? params : parse_params();
    expect_p("{");
    { Node *b = mk(N_BLOCK); int lex = 0; b->a = parse_stmt_list(&b->hoist, &lex, 1); expect_p("}"); fn->b = b; fn->hoist = b->hoist; }
    end_fn(&c, fn); return fn;
}
static Node *parse_arrow_body(Node *params) {
    Node *fn = mk(N_FUNC); FnCtx c; fn->fl |= F_ARROW; fn->a = params; begin_fn(&c, fn, 1);
    if (is_p("{")) { Node *b = mk(N_BLOCK); int lex = 0; next(); b->a = parse_stmt_list(&b->hoist, &lex, 1); expect_p("}"); fn->b = b; fn->hoist = b->hoist; }
    else { int sv = noin; fn->fl |= F_EXPRBODY; fn->b = parse_assign(); noin = sv; }
    end_fn(&c, fn); return fn;
}
static int arrow_ahead(void) {     /* current token is '(' */
    int pos = P.pos, line = P.line, depth = 0, r; Tok t = P.tok;
    for (;;) {
        if (is_p("(")) depth++; else if (is_p(")")) { depth--; if (depth == 0) break; }
        else if (P.tok.type == T_EOF) break;
        next();
    }
    next(); r = is_p("=>") && !P.tok.nl;
    P.pos = pos; P.line = line; P.tok = t; return r;
}
static Node *parse_key_into(Node *p) {   /* property key for object/class members; sets p->name or p->b (computed) */
    if (accept_p("[")) { p->op = 1; p->b = parse_assign(); expect_p("]"); }
    else if (P.tok.type == T_NAME || P.tok.type == T_STR) { p->name = P.tok.name; next(); }
    else if (P.tok.type == T_NUM) { p->name = to_atom(num_to_str(P.tok.num)); next(); }
    else perr("bad property name");
    return p;
}
static Node *parse_object(void) {
    Node *o = mk(N_OBJECT), **tail = &o->a; int sv = noin; noin = 0;
    next();
    while (!is_p("}")) {
        Node *p = mk(N_PROP);
        if (accept_p("...")) { p->op = 2; p->a = parse_assign(); }
        else {
            int kind = 0;
            if ((is_n("get") || is_n("set"))) { Tok pk = peek_tok(); if (!(pk.type == T_PUNCT && (!strcmp(pk.op, "(") || !strcmp(pk.op, ":") || !strcmp(pk.op, ",") || !strcmp(pk.op, "}") || !strcmp(pk.op, "=")))) { kind = is_n("get") ? 3 : 4; next(); } }
            if (kind == 0 && is_n("async")) { Tok pk = peek_tok(); if (pk.type == T_NAME || pk.type == T_STR) perr("async functions are not supported"); }
            parse_key_into(p);
            if (kind) { Node *fn = mk(N_FUNC); fn->fl |= F_METHOD; parse_fn_rest(fn, 0, NULL); p->a = fn; p->op = (unsigned char)(p->op == 1 ? (kind + 4) : kind); }
            else if (is_p("(")) { Node *fn = mk(N_FUNC); fn->fl |= F_METHOD; fn->name = p->name; parse_fn_rest(fn, 0, NULL); p->a = fn; }
            else if (accept_p(":")) p->a = parse_assign();
            else {   /* shorthand */
                Node *id = mk(N_IDENT); id->name = p->name; p->fl |= 1;
                if (accept_p("=")) { Node *as = mk(N_ASSIGN); as->a = id; as->b = parse_assign(); p->a = as; } else p->a = id;
            }
        }
        *tail = p; tail = &p->next;
        if (!is_p("}")) expect_p(",");
    }
    next(); noin = sv; return o;
}
static Node *parse_args(void) {
    Node *head = NULL, **tail = &head; int sv = noin; noin = 0;
    expect_p("(");
    while (!is_p(")")) {
        Node *a;
        if (accept_p("...")) { a = mk(N_SPREAD); a->a = parse_assign(); } else a = parse_assign();
        *tail = a; tail = &a->next;
        if (!is_p(")")) expect_p(",");
    }
    next(); noin = sv; return head;
}
static Node *parse_chain(Node *e, int allow_call) {
    for (;;) {
        if (is_p(".")) { Node *n = mk(N_DOT); next(); if (P.tok.type != T_NAME) perr("expected property name"); n->a = e; n->name = P.tok.name; next(); e = n; }
        else if (is_p("?.")) {
            Node *n; next();
            if (is_p("(")) { n = mk(N_CALL); n->a = e; n->fl |= F_OPT; n->b = parse_args(); }
            else if (is_p("[")) { int sv = noin; noin = 0; n = mk(N_MEMBER); next(); n->a = e; n->b = parse_expr(); expect_p("]"); n->fl |= F_OPT; noin = sv; }
            else { n = mk(N_DOT); n->a = e; if (P.tok.type != T_NAME) perr("expected property name"); n->name = P.tok.name; n->fl |= F_OPT; next(); }
            e = n;
        }
        else if (is_p("[")) { int sv = noin; noin = 0; Node *n = mk(N_MEMBER); next(); n->a = e; n->b = parse_expr(); expect_p("]"); noin = sv; e = n; }
        else if (allow_call && is_p("(")) { Node *n = mk(N_CALL); n->a = e; n->b = parse_args(); e = n; }
        else if (P.tok.type == T_TPL) perr("tagged templates are not supported");
        else break;
    }
    return e;
}
static Node *parse_primary(void) {
    Node *n; Tok t = P.tok;
    switch (t.type) {
        case T_NUM: n = mk(N_NUM); n->num = t.num; next(); return n;
        case T_STR: n = mk(N_STR); n->name = t.name; next(); return n;
        case T_TPL: { int ln = P.line; n = parse_template(t); P.pos = t.end; P.line = ln; next(); return n; }
        case T_PUNCT:
            if (is_p("(")) {
                int sv = noin;
                if (arrow_ahead()) { Node *params = parse_params(); expect_p("=>"); return parse_arrow_body(params); }
                next(); noin = 0; n = parse_expr(); noin = sv; expect_p(")"); return n;
            }
            if (is_p("[")) {
                Node **tail; int sv = noin; noin = 0; n = mk(N_ARRAY); tail = &n->a; next();
                while (!is_p("]")) {
                    Node *e;
                    if (is_p(",")) { e = mk(N_HOLE); *tail = e; tail = &e->next; next(); continue; }
                    if (accept_p("...")) { e = mk(N_SPREAD); e->a = parse_assign(); } else e = parse_assign();
                    *tail = e; tail = &e->next;
                    if (!is_p("]")) expect_p(",");
                }
                next(); noin = sv; return n;
            }
            if (is_p("{")) return parse_object();
            if (is_p("/")) perr("regular expressions are not supported");
            perr("unexpected token '%s'", t.op); return NULL;
        case T_NAME: {
            const char *s = t.name->s;
            if (!strcmp(s, "function")) { Node *fn = mk(N_FUNC); next(); if (is_p("*")) perr("generators are not supported"); if (P.tok.type == T_NAME && !is_p("(")) { fn->name = P.tok.name; next(); } return parse_fn_rest(fn, 0, NULL); }
            if (!strcmp(s, "class")) { next(); return parse_class(); }
            if (!strcmp(s, "this")) { next(); return mk(N_THIS); }
            if (!strcmp(s, "true") || !strcmp(s, "false")) { n = mk(N_BOOL); n->num = s[0] == 't'; next(); return n; }
            if (!strcmp(s, "null")) { next(); return mk(N_NULL); }
            if (!strcmp(s, "async")) { Tok pk = peek_tok(); if (pk.type == T_NAME && !strcmp(pk.name->s, "function")) perr("async functions are not supported"); }
            if (!strcmp(s, "super")) {
                next(); fn_flag(F_USESUPER);
                if (is_p("(")) { n = mk(N_SUPERCALL); n->b = parse_args(); return n; }
                n = mk(N_SUPERMEM);
                if (accept_p(".")) { n->name = P.tok.name; next(); }
                else if (accept_p("[")) { n->op = 1; n->b = parse_expr(); expect_p("]"); }
                else perr("bad 'super'");
                return n;
            }
            if (is_reserved(s)) perr("unexpected keyword '%s'", s);
            if (!strcmp(s, "arguments")) fn_flag(F_USEARGS);
            { Tok pk = peek_tok();
              if (pk.type == T_PUNCT && !strcmp(pk.op, "=>") && !pk.nl) { Node *id = mk(N_IDENT); id->name = t.name; next(); { Node *pl = id; expect_p("=>"); return parse_arrow_body(pl); } } }
            n = mk(N_IDENT); n->name = t.name; next(); return n;
        }
        case T_EOF: perr("unexpected end of input"); return NULL;
    }
    perr("unexpected token"); return NULL;
}
static Node *parse_lhs(void) {
    Node *e;
    if (is_n("new")) {
        Node *n = mk(N_NEW); next();
        if (is_p(".")) perr("new.target is not supported");
        n->a = parse_chain(is_n("new") ? parse_lhs() : parse_primary(), 0);
        if (is_p("(")) n->b = parse_args();
        e = n;
    } else e = parse_primary();
    return parse_chain(e, 1);
}
static Node *parse_postfix(void) {
    Node *e = parse_lhs();
    if ((is_p("++") || is_p("--")) && !P.tok.nl) { Node *n = mk(N_UPDATE); n->op = (unsigned char)P.tok.op[0]; n->a = e; next(); return n; }
    return e;
}
static Node *parse_unary(void) {
    Node *n;
    if (P.tok.type == T_PUNCT) {
        char o = P.tok.op[0];
        if (!strcmp(P.tok.op, "++") || !strcmp(P.tok.op, "--")) { n = mk(N_UPDATE); n->op = (unsigned char)o; n->fl |= F_PREFIX; next(); n->a = parse_unary(); return n; }
        if (P.tok.op[1] == 0 && (o == '!' || o == '-' || o == '+' || o == '~')) { n = mk(N_UNARY); n->op = (unsigned char)o; next(); n->a = parse_unary(); return n; }
    } else if (P.tok.type == T_NAME) {
        if (is_n("typeof")) { n = mk(N_UNARY); n->op = 'T'; next(); n->a = parse_unary(); return n; }
        if (is_n("void")) { n = mk(N_UNARY); n->op = 'V'; next(); n->a = parse_unary(); return n; }
        if (is_n("delete")) { n = mk(N_UNARY); n->op = 'D'; next(); n->a = parse_unary(); return n; }
        if (is_n("await")) perr("await is not supported");
    }
    return parse_postfix();
}
static int binop_info(int *prec, int *right) {
    const char *o; *right = 0;
    if (P.tok.type == T_NAME) { if (is_n("instanceof")) { *prec = 8; return OP_INSTANCEOF; } if (is_n("in") && !noin) { *prec = 8; return OP_IN; } return 0; }
    if (P.tok.type != T_PUNCT) return 0;
    o = P.tok.op;
    if (!strcmp(o, "??")) { *prec = 1; return OP_NULLISH; } if (!strcmp(o, "||")) { *prec = 2; return OP_OR; } if (!strcmp(o, "&&")) { *prec = 3; return OP_AND; }
    if (!strcmp(o, "|")) { *prec = 4; return OP_BOR; } if (!strcmp(o, "^")) { *prec = 5; return OP_BXOR; } if (!strcmp(o, "&")) { *prec = 6; return OP_BAND; }
    if (!strcmp(o, "==")) { *prec = 7; return OP_EQ; } if (!strcmp(o, "!=")) { *prec = 7; return OP_NE; } if (!strcmp(o, "===")) { *prec = 7; return OP_SEQ; } if (!strcmp(o, "!==")) { *prec = 7; return OP_SNE; }
    if (!strcmp(o, "<")) { *prec = 8; return OP_LT; } if (!strcmp(o, ">")) { *prec = 8; return OP_GT; } if (!strcmp(o, "<=")) { *prec = 8; return OP_LE; } if (!strcmp(o, ">=")) { *prec = 8; return OP_GE; }
    if (!strcmp(o, "<<")) { *prec = 9; return OP_SHL; } if (!strcmp(o, ">>")) { *prec = 9; return OP_SHR; } if (!strcmp(o, ">>>")) { *prec = 9; return OP_USHR; }
    if (!strcmp(o, "+")) { *prec = 10; return OP_ADD; } if (!strcmp(o, "-")) { *prec = 10; return OP_SUB; }
    if (!strcmp(o, "*")) { *prec = 11; return OP_MUL; } if (!strcmp(o, "/")) { *prec = 11; return OP_DIV; } if (!strcmp(o, "%")) { *prec = 11; return OP_MOD; }
    if (!strcmp(o, "**")) { *prec = 12; *right = 1; return OP_EXP; }
    return 0;
}
static Node *parse_binary(int minprec) {
    Node *l = parse_unary();
    for (;;) {
        int prec, right, op = binop_info(&prec, &right); Node *n, *r;
        if (!op || prec < minprec) break;
        next();
        r = parse_binary(right ? prec : prec + 1);
        n = mk((op == OP_AND || op == OP_OR || op == OP_NULLISH) ? N_LOGICAL : N_BINARY); n->op = (unsigned char)op; n->a = l; n->b = r; l = n;
    }
    return l;
}
static int assign_op(void) {
    const char *o; if (P.tok.type != T_PUNCT) return -1; o = P.tok.op;
    if (!strcmp(o, "=")) return 0; if (!strcmp(o, "+=")) return OP_ADD; if (!strcmp(o, "-=")) return OP_SUB; if (!strcmp(o, "*=")) return OP_MUL;
    if (!strcmp(o, "/=")) return OP_DIV; if (!strcmp(o, "%=")) return OP_MOD; if (!strcmp(o, "**=")) return OP_EXP; if (!strcmp(o, "<<=")) return OP_SHL;
    if (!strcmp(o, ">>=")) return OP_SHR; if (!strcmp(o, ">>>=")) return OP_USHR; if (!strcmp(o, "&=")) return OP_BAND; if (!strcmp(o, "|=")) return OP_BOR;
    if (!strcmp(o, "^=")) return OP_BXOR; if (!strcmp(o, "&&=")) return OP_AND; if (!strcmp(o, "||=")) return OP_OR; if (!strcmp(o, "??=")) return OP_NULLISH;
    return -1;
}
static Node *parse_assign(void) {
    Node *l = parse_binary(1), *n; int op;
    if (is_p("?")) {
        int sv = noin; n = mk(N_COND); next(); n->a = l; noin = 0; n->b = parse_assign(); noin = sv; expect_p(":"); n->c = parse_assign(); return n;
    }
    op = assign_op();
    if (op >= 0) {
        n = mk(N_ASSIGN); n->op = (unsigned char)op; next();
        n->a = (op == 0 && (l->t == N_ARRAY || l->t == N_OBJECT)) ? to_pattern(l) : l;
        if (n->a->t != N_IDENT && n->a->t != N_DOT && n->a->t != N_MEMBER && n->a->t != N_ARRPAT && n->a->t != N_OBJPAT && n->a->t != N_SUPERMEM) perr("invalid assignment target");
        n->b = parse_assign(); return n;
    }
    return l;
}
static Node *parse_expr(void) {
    Node *e = parse_assign();
    while (is_p(",")) { Node *n = mk(N_SEQ); next(); n->a = e; n->b = parse_assign(); e = n; }
    return e;
}
static Node *parse_class(void) {
    Node *c = mk(N_CLASS), **tail = &c->c; FnCtx fc;
    if (P.tok.type == T_NAME && !is_n("extends")) { c->name = P.tok.name; next(); }
    if (accept_n("extends")) { c->a = parse_lhs(); }
    expect_p("{");
    while (!is_p("}")) {
        Node *m; int is_static = 0, kind = 0;
        if (accept_p(";")) continue;
        m = mk(N_PROP);
        if (is_n("static")) { Tok pk = peek_tok(); if (!(pk.type == T_PUNCT && (!strcmp(pk.op, "(") || !strcmp(pk.op, "=") || !strcmp(pk.op, ";") || !strcmp(pk.op, "}")))) { is_static = 1; next(); } }
        if (is_static && is_p("{")) perr("static blocks are not supported");
        if ((is_n("get") || is_n("set"))) { Tok pk = peek_tok(); if (!(pk.type == T_PUNCT && (!strcmp(pk.op, "(") || !strcmp(pk.op, "=") || !strcmp(pk.op, ";") || !strcmp(pk.op, "}")))) { kind = is_n("get") ? 3 : 4; next(); } }
        if (is_n("async")) { Tok pk = peek_tok(); if (pk.type == T_NAME || pk.type == T_STR) perr("async functions are not supported"); }
        if (is_p("*")) perr("generators are not supported");
        parse_key_into(m);
        if (is_static) m->fl |= F_STATIC;
        if (is_p("(")) {
            Node *fn = mk(N_FUNC); fn->fl |= F_METHOD; fn->name = m->name;
            if (!is_static && !kind && m->op == 0 && m->name && !strcmp(m->name->s, "constructor")) {
                fn->fl |= F_CLASSCTOR; if (c->a) fn->fl |= F_DERIVED;
                parse_fn_rest(fn, 0, NULL); c->b = fn; free(m); continue;
            }
            parse_fn_rest(fn, 0, NULL); m->a = fn;
            m->op = (unsigned char)(kind ? (m->op == 1 ? kind + 4 : kind) : (m->op == 1 ? 1 : 5));
        } else {   /* field */
            Node *init = NULL; Node *fn = mk(N_FUNC);
            if (m->op != 0) perr("computed fields are not supported");
            if (accept_p("=")) { begin_fn(&fc, fn, 1); fn->fl |= F_ARROW | F_EXPRBODY; init = parse_assign(); end_fn(&fc, fn); fn->b = init; }
            else fn = NULL;
            m->op = 6; m->a = fn; semicolon();
        }
        *tail = m; tail = &m->next;
    }
    next(); return c;
}
static Node *parse_var(int kind, int in_for) {
    Node *v = mk(N_VAR), **tail = &v->a; v->op = (unsigned char)kind;
    do {
        Node *d = mk(N_DECL);
        d->a = parse_binding();
        if (kind == 0) pattern_vars(d->a);
        if (accept_p("=")) d->b = parse_assign();
        else if (!in_for && (d->a->t != N_IDENT)) perr("destructuring requires an initializer");
        *tail = d; tail = &d->next;
    } while (accept_p(","));
    return v;
}
static Node *parse_stmt(void) {
    Node *n;
    if (is_p("{")) { next(); return parse_block_body(); }
    if (is_p(";")) { next(); return mk(N_EMPTY); }
    if (P.tok.type == T_NAME) {
        const char *s = P.tok.name->s;
        if (!strcmp(s, "var") || !strcmp(s, "const") || (!strcmp(s, "let") && (peek_tok().type == T_NAME || (peek_tok().type == T_PUNCT && (peek_tok().op[0] == '[' || peek_tok().op[0] == '{'))))) {
            int kind = s[0] == 'v' ? 0 : s[0] == 'l' ? 1 : 2; next(); n = parse_var(kind, 0); semicolon(); return n;
        }
        if (!strcmp(s, "function")) {
            Node *fn = mk(N_FUNC); next();
            if (is_p("*")) perr("generators are not supported");
            if (P.tok.type != T_NAME) perr("function name expected");
            fn->name = P.tok.name; next(); parse_fn_rest(fn, 0, NULL);
            n = mk(N_FUNCDECL); n->a = fn; n->name = fn->name; return n;
        }
        if (!strcmp(s, "async")) { Tok pk = peek_tok(); if (pk.type == T_NAME && !strcmp(pk.name->s, "function")) perr("async functions are not supported"); }
        if (!strcmp(s, "class")) { next(); n = mk(N_CLASSDECL); n->a = parse_class(); n->name = n->a->name; if (!n->name) perr("class name expected"); return n; }
        if (!strcmp(s, "if")) {
            n = mk(N_IF); next(); expect_p("("); n->a = parse_expr(); expect_p(")"); n->b = parse_stmt();
            if (accept_n("else")) n->c = parse_stmt();
            return n;
        }
        if (!strcmp(s, "while")) { n = mk(N_WHILE); next(); expect_p("("); n->a = parse_expr(); expect_p(")"); n->d = parse_stmt(); return n; }
        if (!strcmp(s, "do")) { n = mk(N_DOWHILE); next(); n->d = parse_stmt(); if (!accept_n("while")) perr("expected while"); expect_p("("); n->a = parse_expr(); expect_p(")"); accept_p(";"); return n; }
        if (!strcmp(s, "for")) {
            Node *init = NULL; int lexfor = 0;
            next(); if (is_n("await")) perr("for await is not supported");
            expect_p("(");
            if (is_p(";")) { }
            else if (is_n("var") || is_n("let") || is_n("const")) {
                int kind = P.tok.name->s[0] == 'v' ? 0 : P.tok.name->s[0] == 'l' ? 1 : 2; next();
                noin = 1; init = parse_var(kind, 1); noin = 0; lexfor = kind > 0;
                if (is_n("of") || is_n("in")) {
                    int isof = is_n("of"); next();
                    n = mk(isof ? N_FOROF : N_FORIN); n->a = init; n->b = isof ? parse_assign() : parse_expr(); expect_p(")"); n->d = parse_stmt();
                    if (lexfor) n->fl |= F_LEXFOR;
                    return n;
                }
            } else {
                Node *e; noin = 1; e = parse_expr(); noin = 0;
                if (is_n("of") || is_n("in")) {
                    int isof = is_n("of"); next();
                    n = mk(isof ? N_FOROF : N_FORIN); n->a = to_pattern(e); n->b = isof ? parse_assign() : parse_expr(); expect_p(")"); n->d = parse_stmt(); return n;
                }
                init = mk(N_EXPR); init->a = e;
            }
            n = mk(N_FOR); n->a = init; if (lexfor) n->fl |= F_LEXFOR;
            expect_p(";"); if (!is_p(";")) n->b = parse_expr();
            expect_p(";"); if (!is_p(")")) n->c = parse_expr();
            expect_p(")"); n->d = parse_stmt(); return n;
        }
        if (!strcmp(s, "return")) { n = mk(N_RETURN); next(); if (!is_p(";") && !is_p("}") && P.tok.type != T_EOF && !P.tok.nl) n->a = parse_expr(); semicolon(); return n; }
        if (!strcmp(s, "break") || !strcmp(s, "continue")) {
            n = mk(s[0] == 'b' ? N_BREAK : N_CONTINUE); next();
            if (P.tok.type == T_NAME && !P.tok.nl && !is_reserved(P.tok.name->s)) { n->name = P.tok.name; next(); }
            semicolon(); return n;
        }
        if (!strcmp(s, "throw")) { n = mk(N_THROW); next(); n->a = parse_expr(); semicolon(); return n; }
        if (!strcmp(s, "debugger")) { next(); semicolon(); return mk(N_EMPTY); }
        if (!strcmp(s, "try")) {
            n = mk(N_TRY); next(); expect_p("{"); n->a = parse_block_body();
            if (accept_n("catch")) {
                if (accept_p("(")) { n->b = parse_binding(); expect_p(")"); }
                expect_p("{"); n->c = parse_block_body();
            }
            if (accept_n("finally")) { expect_p("{"); n->d = parse_block_body(); }
            if (!n->c && !n->d) perr("missing catch or finally");
            return n;
        }
        if (!strcmp(s, "switch")) {
            Node **ct; int lex = 0; n = mk(N_SWITCH); next(); expect_p("("); n->a = parse_expr(); expect_p(")"); expect_p("{"); ct = &n->b;
            while (!is_p("}")) {
                Node *c = mk(N_CASE), *hoist = NULL;
                if (accept_n("case")) c->a = parse_expr(); else if (accept_n("default")) c->a = NULL; else perr("expected case");
                expect_p(":"); c->b = parse_stmt_list(&hoist, &lex, 1); c->hoist = hoist; if (hoist) lex = 1;
                *ct = c; ct = &c->next;
            }
            next(); if (lex) n->fl |= F_LEX; return n;
        }
        if (!strcmp(s, "import") || !strcmp(s, "export")) perr("modules are not supported");
        if (!strcmp(s, "with")) perr("'with' is not supported");
        if (!is_reserved(s)) { Tok pk = peek_tok(); if (pk.type == T_PUNCT && !strcmp(pk.op, ":")) { n = mk(N_LABELED); n->name = P.tok.name; next(); next(); n->a = parse_stmt(); return n; } }
    }
    n = mk(N_EXPR); n->a = parse_expr(); semicolon(); return n;
}
static Node *parse_program(const char *src, int len, const char *file) {
    Node *prog; FnCtx c; int lex = 0;
    memset(&P, 0, sizeof P); P.src = src; P.len = len; P.line = 1; P.file = file;
    if (setjmp(P.jb)) return NULL;
    prog = mk(N_PROGRAM); begin_fn(&c, prog, 0);
    next();
    prog->a = parse_stmt_list(&prog->hoist, &lex, 0);
    end_fn(&c, prog);
    return prog;
}

/* ================= interpreter ================= */
#define NOINL __attribute__((noinline))
enum { CTL_NONE, CTL_BREAK, CTL_CONTINUE, CTL_RETURN };
static Val eval(Node *n, Env *env);
static void exec(Node *n, Env *env);
static void exec_list(Node *l, Env *env);
static void bind_pattern(Node *pat, Val v, Env *env, int declare);
static Val make_closure(Node *fn, Env *env);
static Val make_class(Node *c, Env *env);

static Env *new_env(Env *parent) {
    Env *e = (Env *)xmalloc(sizeof(Env)); memset(e, 0, sizeof *e);
    e->parent = parent; e->next = J.envs; J.envs = e; J.bytes += sizeof(Env); return e;
}
static void env_declare(Env *e, JStr *name, Val v) {
    int i;
    if (e->gobj) { def_own(e->gobj, name, v); return; }
    for (i = 0; i < e->n; i++) if (e->names[i] == name) { e->vals[i] = v; return; }
    if (e->n >= e->cap) { int nc = e->cap ? e->cap * 2 : 4; e->names = (JStr **)xrealloc(e->names, sizeof(JStr *) * nc); e->vals = (Val *)xrealloc(e->vals, sizeof(Val) * nc); J.bytes += 24 * (nc - e->cap); e->cap = nc; }
    e->names[e->n] = name; e->vals[e->n++] = v;
}
static int env_has_own(Env *e, JStr *name) {
    int i; if (e->gobj) return find_prop(e->gobj, name) != NULL;
    for (i = 0; i < e->n; i++) if (e->names[i] == name) return 1; return 0;
}
static Val *env_lookup(Env *e, JStr *name) {
    for (; e; e = e->parent) {
        int i;
        if (e->gobj) { Prop *p = find_prop(e->gobj, name); if (p && !p->acc) return &p->v; continue; }
        for (i = e->n - 1; i >= 0; i--) if (e->names[i] == name) return &e->vals[i];
    }
    return NULL;
}
static Val ident_get(JStr *name, Env *env) {
    Val *p = env_lookup(env, name);
    if (!p) { Prop *q = find_prop(J.global, name); if (q && q->acc) return getp(vobj(J.global), name); js_throw_error("ReferenceError", "%s is not defined", name->s); }
    return *p;
}
static void ident_set(JStr *name, Val v, Env *env) {
    Val *p = env_lookup(env, name);
    if (p) { *p = v; return; }
    def_own(J.global, name, v);
}

/* ---- closures / calls ---- */
static Val make_closure(Node *fn, Env *env) {
    JObj *o = js_newobj_p(J.P_fun, C_FUN);
    o->d.fun.fn = fn; o->d.fun.env = env;
    if (fn->fl & F_ARROW) o->flags |= OF_ARROW;
    if (fn->name) def_own(o, J.a_name, vstr(fn->name));
    return vobj(o);
}
static Val arguments_obj(int argc, Val *argv) { JObj *a = js_newarr(); int i; for (i = 0; i < argc; i++) js_arr_push(a, argv[i]); return vobj(a); }
static JObj *iter_snapshot(Val v);
static Val call_fun(JObj *fo, Val thisv, int argc, Val *argv) {
    Node *fn = fo->d.fun.fn; Env *e; Node *p; int i; char probe;
    if ((size_t)(J.stack_base - &probe) > (size_t)J.stack_limit || J.depth > 300) js_throw_error("RangeError", "Maximum call stack size exceeded");
    J.depth++;
    e = new_env(fo->d.fun.env);
    if (!(fn->fl & F_ARROW)) {
        env_declare(e, J.a_this, thisv);
        if (fn->fl & F_USEARGS) env_declare(e, J.a_arguments, arguments_obj(argc, argv));
        if (fn->fl & F_USESUPER) env_declare(e, J.a_fn, vobj(fo));
    }
    for (p = fn->a, i = 0; p; p = p->next, i++) {
        if (p->t == N_IDENT) env_declare(e, p->name, i < argc ? argv[i] : UNDEF);
        else if (p->t == N_SPREAD) { JObj *r = js_newarr(); int k; for (k = i; k < argc; k++) js_arr_push(r, argv[k]); bind_pattern(p->a, vobj(r), e, 1); }
        else bind_pattern(p, i < argc ? argv[i] : UNDEF, e, 1);
    }
    for (i = 0; i < fn->nvars; i++) if (!env_has_own(e, fn->vars[i])) env_declare(e, fn->vars[i], UNDEF);
    { Node *h; for (h = fn->hoist; h; h = h->b) env_declare(e, h->name, make_closure(h->a, e)); }
    if (fn->fl & F_EXPRBODY) { Val r = eval(fn->b, e); J.depth--; return r; }
    if (!fn->b) { J.depth--; return UNDEF; }
    J.ctl = CTL_NONE;
    exec_list(fn->b->a, e);
    J.depth--;
    if (J.ctl == CTL_RETURN) { J.ctl = CTL_NONE; return J.ret; }
    J.ctl = CTL_NONE;
    return UNDEF;
}
static Val call_val(Val f, Val thisv, int argc, Val *argv) {
    JObj *o;
    if (f.t != V_OBJ) THROW_TYPE("%s is not a function", f.t == V_UNDEF ? "undefined" : f.t == V_NULL ? "null" : "value");
    o = f.u.o;
    switch (o->cls) {
        case C_NAT: { Val r; J.magic = o->d.nat.magic; J.is_new = 0; r = o->d.nat.f(thisv, argc, argv); return r; }
        case C_FUN:
            if (o->flags & OF_CLASSCTOR) THROW_TYPE("Class constructor cannot be invoked without 'new'");
            return call_fun(o, thisv, argc, argv);
        case C_BOUND: {
            int n = o->d.bound.n + argc, i; Val *a = (Val *)__builtin_alloca(sizeof(Val) * (n ? n : 1));
            for (i = 0; i < o->d.bound.n; i++) a[i] = o->d.bound.a[i];
            for (i = 0; i < argc; i++) a[o->d.bound.n + i] = argv[i];
            return call_val(o->d.bound.f, o->d.bound.t, n, a);
        }
    }
    THROW_TYPE("object is not a function");
    return UNDEF;
}
static void init_fields(JObj *ctor, Val thisv) {
    Prop *p = find_prop(ctor, js_atom("%fields")); JObj *arr; int i;
    if (!p) return;
    arr = p->v.u.o;
    for (i = 0; i + 1 < arr->d.arr.len; i += 2) {
        Val key = arr->d.arr.v[i], init = arr->d.arr.v[i + 1], v = UNDEF;
        if (init.t == V_OBJ) { JObj *fo = init.u.o; Env *e = new_env(fo->d.fun.env); env_declare(e, J.a_this, thisv); env_declare(e, J.a_fn, vobj(ctor)); v = eval(fo->d.fun.fn->b, e); }
        def_own(thisv.u.o, key.u.s, v);
    }
}
static void run_ctor(JObj *ctor, Val thisv, int argc, Val *argv) {
    if (ctor->cls == C_NAT) { J.magic = ctor->d.nat.magic; J.is_new = 1; ctor->d.nat.f(thisv, argc, argv); J.is_new = 0; return; }
    if (ctor->cls == C_BOUND) { run_ctor(ctor->d.bound.f.u.o, thisv, argc, argv); return; }
    if (ctor->cls != C_FUN) THROW_TYPE("not a constructor");
    if (!(ctor->flags & OF_DERIVED)) init_fields(ctor, thisv);
    if (ctor->d.fun.fn->b == NULL) {          /* implicit constructor */
        if (ctor->flags & OF_DERIVED) { if (ctor->proto && ctor->proto->cls != C_OBJ) run_ctor(ctor->proto, thisv, argc, argv); init_fields(ctor, thisv); }
    } else { Val r = call_fun(ctor, thisv, argc, argv); (void)r; }
}
static Val construct(Val f, int argc, Val *argv) {
    JObj *fo, *o; Val pv; Val r;
    if (f.t != V_OBJ || !(f.u.o->cls == C_FUN || f.u.o->cls == C_NAT || f.u.o->cls == C_BOUND)) THROW_TYPE("not a constructor");
    fo = f.u.o;
    if (fo->cls == C_FUN && (fo->flags & OF_ARROW)) THROW_TYPE("not a constructor");
    pv = getp(f, J.a_prototype);
    o = js_newobj_p(pv.t == V_OBJ ? pv.u.o : J.P_obj, C_OBJ);
    if (fo->cls == C_NAT) { J.magic = fo->d.nat.magic; J.is_new = 1; r = fo->d.nat.f(vobj(o), argc, argv); J.is_new = 0; return r.t == V_OBJ ? r : vobj(o); }
    if (fo->cls == C_BOUND) { run_ctor(fo, vobj(o), argc, argv); return vobj(o); }
    if (!(fo->flags & OF_DERIVED)) init_fields(fo, vobj(o));
    if (fo->d.fun.fn->b == NULL) { if (fo->flags & OF_DERIVED) { if (fo->proto && fo->proto->cls != C_OBJ) run_ctor(fo->proto, vobj(o), argc, argv); init_fields(fo, vobj(o)); } return vobj(o); }
    r = call_fun(fo, vobj(o), argc, argv);
    return r.t == V_OBJ ? r : vobj(o);
}
static int instance_of(Val v, Val c) {
    Val pv; JObj *p;
    if (!js_isfn(c)) THROW_TYPE("Right-hand side of 'instanceof' is not callable");
    if (v.t != V_OBJ) return 0;
    pv = getp(c, J.a_prototype); if (pv.t != V_OBJ) return 0;
    for (p = v.u.o->proto; p; p = p->proto) if (p == pv.u.o) return 1;
    return 0;
}

/* ---- accessors / classes ---- */
static void define_accessor(JObj *o, JStr *key, int isget, Val fn) {
    Prop *p = find_prop(o, key); JObj *pair;
    if (p && p->acc) pair = p->v.u.o;
    else { pair = js_newobj(); if (p) { p->v = vobj(pair); p->acc = 1; } else { p = add_prop(o, key, vobj(pair)); p->acc = 1; } }
    def_own(pair, isget ? J.a_get : J.a_set, fn);
}
static JStr *prop_key(Node *m, Env *env) {
    if (m->op == 1 || m->op == 4 + 3 || m->op == 4 + 4) { Val k = eval(m->b, env); return to_atom(js_tostr(k.t == V_OBJ ? vstr(js_tostr(k)) : k)); }
    return m->name;
}
static Val make_class(Node *c, Env *env) {
    static Node implicit_base, implicit_derived;
    JObj *ctor, *proto; Val parent = UNDEF; Env *ce = new_env(env); Node *m; JObj *fields = NULL;
    if (c->a) { parent = eval(c->a, env); if (!js_isfn(parent) && parent.t != V_NULL) THROW_TYPE("Class extends value is not a constructor"); }
    if (c->b) { ctor = make_closure(c->b, ce).u.o; }
    else { Node *dn = c->a ? &implicit_derived : &implicit_base; dn->t = N_FUNC; dn->fl = (unsigned short)(F_CLASSCTOR | (c->a ? F_DERIVED : 0)); ctor = make_closure(dn, ce).u.o; }
    ctor->flags |= OF_CLASSCTOR | (c->a ? OF_DERIVED : 0);
    if (c->name) { def_own(ctor, J.a_name, vstr(c->name)); env_declare(ce, c->name, vobj(ctor)); }
    proto = js_newobj_p(parent.t == V_OBJ ? (getp(parent, J.a_prototype).t == V_OBJ ? getp(parent, J.a_prototype).u.o : J.P_obj) : J.P_obj, C_OBJ);
    if (parent.t == V_NULL) proto->proto = NULL;
    if (parent.t == V_OBJ) ctor->proto = parent.u.o;
    def_own(ctor, J.a_prototype, vobj(proto)); def_own(proto, J.a_constructor, vobj(ctor));
    ctor->d.fun.home = proto;
    for (m = c->c; m; m = m->next) {
        JObj *target = (m->fl & F_STATIC) ? ctor : proto; JStr *key;
        if (m->op == 6) continue;
        key = prop_key(m, ce);
        { Val f = make_closure(m->a, ce); f.u.o->d.fun.home = target;
          if (m->op == 3 || m->op == 7) define_accessor(target, key, 1, f);
          else if (m->op == 4 || m->op == 8) define_accessor(target, key, 0, f);
          else def_own(target, key, f); }
    }
    for (m = c->c; m; m = m->next) {
        if (m->op != 6) continue;
        if (m->fl & F_STATIC) {
            Val v = UNDEF;
            if (m->a) { Env *e = new_env(ce); env_declare(e, J.a_this, vobj(ctor)); env_declare(e, J.a_fn, vobj(ctor)); v = eval(m->a->b, e); }
            def_own(ctor, m->name, v);
        } else {
            if (!fields) fields = js_newarr();
            js_arr_push(fields, vstr(m->name));
            { Val init = UNDEF; if (m->a) { init = make_closure(m->a, ce); } js_arr_push(fields, init); }
        }
    }
    if (fields) def_own(ctor, js_atom("%fields"), vobj(fields));
    return vobj(ctor);
}

/* ---- iteration ---- */
static JObj *iter_snapshot(Val v) {
    JObj *r = js_newarr(); int i;
    if (v.t == V_STR) {
        const char *s = v.u.s->s; int n = v.u.s->len;
        for (i = 0; i < n;) { int l = 1; unsigned char c = (unsigned char)s[i]; if (c >= 0xF0) l = 4; else if (c >= 0xE0) l = 3; else if (c >= 0xC0) l = 2; if (i + l > n) l = n - i; js_arr_push(r, vstrn(s + i, l)); i += l; }
        return r;
    }
    if (v.t == V_OBJ) {
        JObj *o = v.u.o;
        if (o->cls == C_ARR) { for (i = 0; i < o->d.arr.len; i++) js_arr_push(r, o->d.arr.v[i]); return r; }
        if (o->cls == C_SET) { for (i = 0; i < o->d.map.n; i++) if (o->d.map.k[i].t != 255) js_arr_push(r, o->d.map.k[i]); return r; }
        if (o->cls == C_MAP) { for (i = 0; i < o->d.map.n; i++) if (o->d.map.k[i].t != 255) { JObj *p = js_newarr(); js_arr_push(p, o->d.map.k[i]); js_arr_push(p, o->d.map.v[i]); js_arr_push(r, vobj(p)); } return r; }
        { Val len = getp(v, J.a_length);
          if (len.t == V_NUM) { for (i = 0; i < (int)len.u.n; i++) js_arr_push(r, getv(v, vnum(i))); return r; }
          { Val itf = getp(v, js_atom("@@iterator"));
            if (js_isfn(itf)) { Val it = call_val(itf, v, 0, NULL); int guard = 0; while (guard++ < 10000000) { Val nx = call_val(getp(it, J.a_next), it, 0, NULL); if (js_truthy(getp(nx, J.a_done))) break; js_arr_push(r, getp(nx, J.a_value)); } return r; } } }
    }
    THROW_TYPE("object is not iterable");
    return r;
}

/* ---- patterns ---- */
static void assign_target(Node *t, Val v, Env *env, int declare) {
    switch (t->t) {
        case N_IDENT: if (declare) env_declare(env, t->name, v); else ident_set(t->name, v, env); break;
        case N_DOT: setp(eval(t->a, env), t->name, v); break;
        case N_MEMBER: { Val o = eval(t->a, env); Val k = eval(t->b, env); setv(o, k, v); } break;
        default: bind_pattern(t, v, env, declare);
    }
}
static void bind_pattern(Node *pat, Val v, Env *env, int declare) {
    switch (pat->t) {
        case N_IDENT: case N_DOT: case N_MEMBER: assign_target(pat, v, env, declare); break;
        case N_DEFAULT: if (v.t == V_UNDEF) v = eval(pat->b, env); bind_pattern(pat->a, v, env, declare); break;
        case N_ARRPAT: {
            JObj *arr; Node *e; int i = 0;
            if (v.t == V_UNDEF || v.t == V_NULL) THROW_TYPE("%s is not iterable", v.t == V_NULL ? "null" : "undefined");
            arr = (v.t == V_OBJ && v.u.o->cls == C_ARR) ? v.u.o : iter_snapshot(v);
            for (e = pat->a; e; e = e->next, i++) {
                if (e->t == N_HOLE) continue;
                if (e->t == N_SPREAD) { JObj *r = js_newarr(); int k; for (k = i; k < arr->d.arr.len; k++) js_arr_push(r, arr->d.arr.v[k]); bind_pattern(e->a, vobj(r), env, declare); break; }
                bind_pattern(e, i < arr->d.arr.len ? arr->d.arr.v[i] : UNDEF, env, declare);
            }
            break; }
        case N_OBJPAT: {
            Node *e; JStr *used[32]; int nu = 0;
            if (v.t == V_UNDEF || v.t == V_NULL) THROW_TYPE("Cannot destructure '%s' as it is %s", v.t == V_NULL ? "null" : "undefined", v.t == V_NULL ? "null" : "undefined");
            for (e = pat->a; e; e = e->next) {
                if (e->t == N_SPREAD) {
                    JObj *r = js_newobj();
                    if (v.t == V_OBJ) { JObj *src = v.u.o; int i, k;
                        if (src->cls == C_ARR) for (i = 0; i < src->d.arr.len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); def_own(r, js_atom(b), src->d.arr.v[i]); }
                        for (i = 0; i < src->np; i++) { int skip = 0; if (src->p[i].key->s[0] == '%') continue; for (k = 0; k < nu; k++) if (used[k] == src->p[i].key) skip = 1; if (!skip) def_own(r, src->p[i].key, src->p[i].acc ? getp(v, src->p[i].key) : src->p[i].v); } }
                    bind_pattern(e->a, vobj(r), env, declare);
                } else {
                    JStr *key = prop_key(e, env); if (nu < 32) used[nu++] = key;
                    bind_pattern(e->a, getp(v, key), env, declare);
                }
            }
            break; }
        default: js_throw_error("SyntaxError", "invalid destructuring target");
    }
}

/* ---- operators ---- */
static Val binary_op(int op, Val a, Val b) {
    switch (op) {
        case OP_ADD:
            if (a.t == V_NUM && b.t == V_NUM) return vnum(a.u.n + b.u.n);
            a = to_prim(a, 0); b = to_prim(b, 0);
            if (a.t == V_STR || b.t == V_STR) return vstr(str_concat(js_tostr(a), js_tostr(b)));
            return vnum(js_tonum(a) + js_tonum(b));
        case OP_SUB: return vnum(js_tonum(a) - js_tonum(b));
        case OP_MUL: return vnum(js_tonum(a) * js_tonum(b));
        case OP_DIV: return vnum(js_tonum(a) / js_tonum(b));
        case OP_MOD: { double x = js_tonum(a), y = js_tonum(b); return vnum(fmod(x, y)); }
        case OP_EXP: { double x = js_tonum(a), y = js_tonum(b); if (y != y) return vnum(NAN); if (y == 0) return vnum(1); if ((x == 1 || x == -1) && isinf(y)) return vnum(NAN); return vnum(pow(x, y)); }
        case OP_SHL: return vnum((double)(to_i32(js_tonum(a)) << (to_u32(js_tonum(b)) & 31)));
        case OP_SHR: return vnum((double)(to_i32(js_tonum(a)) >> (to_u32(js_tonum(b)) & 31)));
        case OP_USHR: return vnum((double)(to_u32(js_tonum(a)) >> (to_u32(js_tonum(b)) & 31)));
        case OP_BAND: return vnum((double)(to_i32(js_tonum(a)) & to_i32(js_tonum(b))));
        case OP_BOR: return vnum((double)(to_i32(js_tonum(a)) | to_i32(js_tonum(b))));
        case OP_BXOR: return vnum((double)(to_i32(js_tonum(a)) ^ to_i32(js_tonum(b))));
        case OP_EQ: return vbool(loose_eq(a, b));
        case OP_NE: return vbool(!loose_eq(a, b));
        case OP_SEQ: return vbool(strict_eq(a, b));
        case OP_SNE: return vbool(!strict_eq(a, b));
        case OP_LT: case OP_GT: case OP_LE: case OP_GE: {
            if (a.t == V_NUM && b.t == V_NUM) { double x = a.u.n, y = b.u.n; return vbool(op == OP_LT ? x < y : op == OP_GT ? x > y : op == OP_LE ? x <= y : x >= y); }
            a = to_prim(a, 0); b = to_prim(b, 0);
            if (a.t == V_STR && b.t == V_STR) {
                int n = a.u.s->len < b.u.s->len ? a.u.s->len : b.u.s->len, c = memcmp(a.u.s->s, b.u.s->s, n);
                if (c == 0) c = a.u.s->len - b.u.s->len;
                return vbool(op == OP_LT ? c < 0 : op == OP_GT ? c > 0 : op == OP_LE ? c <= 0 : c >= 0);
            }
            { double x = js_tonum(a), y = js_tonum(b); return vbool(op == OP_LT ? x < y : op == OP_GT ? x > y : op == OP_LE ? x <= y : x >= y); }
        }
        case OP_IN: { Val k = a.t == V_OBJ ? vstr(js_tostr(a)) : a; return vbool(has_prop(b, to_atom(js_tostr(k)))); }
        case OP_INSTANCEOF: return vbool(instance_of(a, b));
    }
    return UNDEF;
}
static Val *eval_args(Node *args, Env *env, Val *buf, int *argc, JObj **hold) {
    Node *a; int n = 0, spread = 0, i = 0;
    for (a = args; a; a = a->next) { n++; if (a->t == N_SPREAD) spread = 1; }
    if (!spread && n <= 8) { for (a = args; a; a = a->next) buf[i++] = eval(a, env); *argc = n; return buf; }
    { JObj *arr = js_newarr(); *hold = arr;
      for (a = args; a; a = a->next) {
          if (a->t == N_SPREAD) { JObj *s = iter_snapshot(eval(a->a, env)); int k; for (k = 0; k < s->d.arr.len; k++) js_arr_push(arr, s->d.arr.v[k]); }
          else js_arr_push(arr, eval(a, env));
      }
      *argc = arr->d.arr.len; return arr->d.arr.v; }
}
static Val this_val(Env *env) { Val *p = env_lookup(env, J.a_this); return p ? *p : UNDEF; }
static Val super_proto_get(Node *n, Env *env, Val *thisv) {
    Val *fp = env_lookup(env, J.a_fn); JObj *home; Val key;
    *thisv = this_val(env);
    if (!fp || fp->t != V_OBJ) js_throw_error("SyntaxError", "'super' keyword unexpected here");
    home = fp->u.o->d.fun.home;
    if (!home) js_throw_error("SyntaxError", "'super' keyword unexpected here");
    key = n->op == 1 ? eval(n->b, env) : vstr(n->name);
    if (!home->proto) return UNDEF;
    return getp_obj(home->proto, to_atom(js_tostr(key)), *thisv);
}
static NOINL Val eval_call(Node *n, Env *env) {
    Node *c = n->a; Val f, thisv = UNDEF, buf[8]; int argc; JObj *hold = NULL; Val *argv; char probe;
    (void)probe;
    if (c->t == N_DOT) {
        thisv = eval(c->a, env);
        if ((c->fl & F_OPT) && (thisv.t == V_UNDEF || thisv.t == V_NULL)) return UNDEF;
        f = getp(thisv, c->name);
        if (!js_isfn(f)) { if ((n->fl & F_OPT) && (f.t == V_UNDEF || f.t == V_NULL)) return UNDEF; THROW_TYPE("%s.%s is not a function", thisv.t == V_OBJ ? "object" : typeof_str(thisv), c->name->s); }
    } else if (c->t == N_MEMBER) {
        Val k; thisv = eval(c->a, env);
        if ((c->fl & F_OPT) && (thisv.t == V_UNDEF || thisv.t == V_NULL)) return UNDEF;
        k = eval(c->b, env); f = getv(thisv, k);
        if (!js_isfn(f)) { if ((n->fl & F_OPT) && (f.t == V_UNDEF || f.t == V_NULL)) return UNDEF; THROW_TYPE("member is not a function"); }
    } else if (c->t == N_SUPERMEM) { f = super_proto_get(c, env, &thisv); if (!js_isfn(f)) THROW_TYPE("super method is not a function"); }
    else {
        f = eval(c, env);
        if (!js_isfn(f)) { if ((n->fl & F_OPT) && (f.t == V_UNDEF || f.t == V_NULL)) return UNDEF; THROW_TYPE("%s is not a function", c->t == N_IDENT ? c->name->s : "expression"); }
    }
    argv = eval_args(n->b, env, buf, &argc, &hold);
    return call_val(f, thisv, argc, argv);
}
static void check_steps(void) { if (++J.steps > J.step_limit) { J.steps = 0; js_throw_error("Error", "script timeout (too much work in one frame)"); } }

static NOINL Val eval_assign(Node *n, Env *env) {
    Node *t = n->a; Val v, o, k, cur;
    if (n->op == 0) {
        switch (t->t) {
            case N_IDENT: v = eval(n->b, env); ident_set(t->name, v, env); return v;
            case N_DOT: o = eval(t->a, env); v = eval(n->b, env); setp(o, t->name, v); return v;
            case N_MEMBER: o = eval(t->a, env); k = eval(t->b, env); v = eval(n->b, env); setv(o, k, v); return v;
            case N_SUPERMEM: v = eval(n->b, env); setp(this_val(env), to_atom(t->name), v); return v;
            default: v = eval(n->b, env); bind_pattern(t, v, env, 0); return v;
        }
    }
    switch (t->t) {
        case N_IDENT: cur = ident_get(t->name, env); o = UNDEF; k = UNDEF; break;
        case N_DOT: o = eval(t->a, env); cur = getp(o, t->name); k = UNDEF; break;
        case N_MEMBER: o = eval(t->a, env); k = eval(t->b, env); cur = getv(o, k); break;
        default: js_throw_error("SyntaxError", "invalid compound assignment target"); return UNDEF;
    }
    if (n->op == OP_AND) { if (!js_truthy(cur)) return cur; v = eval(n->b, env); }
    else if (n->op == OP_OR) { if (js_truthy(cur)) return cur; v = eval(n->b, env); }
    else if (n->op == OP_NULLISH) { if (cur.t != V_UNDEF && cur.t != V_NULL) return cur; v = eval(n->b, env); }
    else v = binary_op(n->op, cur, eval(n->b, env));
    switch (t->t) { case N_IDENT: ident_set(t->name, v, env); break; case N_DOT: setp(o, t->name, v); break; default: setv(o, k, v); }
    return v;
}
static NOINL Val eval_update(Node *n, Env *env) {
    Node *t = n->a; Val o = UNDEF, k = UNDEF, cur; double old, nv;
    switch (t->t) {
        case N_IDENT: cur = ident_get(t->name, env); break;
        case N_DOT: o = eval(t->a, env); cur = getp(o, t->name); break;
        case N_MEMBER: o = eval(t->a, env); k = eval(t->b, env); cur = getv(o, k); break;
        default: js_throw_error("SyntaxError", "invalid update target"); return UNDEF;
    }
    old = js_tonum(cur); nv = n->op == '+' ? old + 1 : old - 1;
    switch (t->t) { case N_IDENT: ident_set(t->name, vnum(nv), env); break; case N_DOT: setp(o, t->name, vnum(nv)); break; default: setv(o, k, vnum(nv)); }
    return vnum((n->fl & F_PREFIX) ? nv : old);
}
static NOINL Val eval_template(Node *n, Env *env) {
            Node *p; JStr *r = J.a_empty;
            for (p = n->a; p; p = p->next) r = str_concat(r, p->t == N_STR ? p->name : js_tostr(eval(p, env)));
            return vstr(r);
}
static NOINL Val eval_array(Node *n, Env *env) {
            JObj *a = js_newarr(); Node *e;
            for (e = n->a; e; e = e->next) {
                if (e->t == N_HOLE) js_arr_push(a, UNDEF);
                else if (e->t == N_SPREAD) { JObj *s = iter_snapshot(eval(e->a, env)); int i; for (i = 0; i < s->d.arr.len; i++) js_arr_push(a, s->d.arr.v[i]); }
                else js_arr_push(a, eval(e, env));
            }
            return vobj(a);
        }
static NOINL Val eval_object(Node *n, Env *env) {
            JObj *o = js_newobj(); Node *p;
            for (p = n->a; p; p = p->next) {
                if (p->op == 2) {
                    Val s = eval(p->a, env);
                    if (s.t == V_OBJ) { JObj *so = s.u.o; int i;
                        if (so->cls == C_ARR) for (i = 0; i < so->d.arr.len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); def_own(o, js_atom(b), so->d.arr.v[i]); }
                        for (i = 0; i < so->np; i++) if (so->p[i].key->s[0] != '%') def_own(o, so->p[i].key, so->p[i].acc ? getp(s, so->p[i].key) : so->p[i].v); }
                    else if (s.t == V_STR) { int i; for (i = 0; i < s.u.s->len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); def_own(o, js_atom(b), vstrn(s.u.s->s + i, 1)); } }
                    continue;
                }
                { JStr *key = prop_key(p, env); Val v = eval(p->a, env);
                  if (p->a->t == N_FUNC) v.u.o->d.fun.home = o;
                  if (p->op == 3 || p->op == 7) define_accessor(o, key, 1, v);
                  else if (p->op == 4 || p->op == 8) define_accessor(o, key, 0, v);
                  else def_own(o, key, v); }
            }
            return vobj(o);
        }
static NOINL Val eval_unary(Node *n, Env *env) {
            Val v;
            switch (n->op) {
                case 'T': if (n->a->t == N_IDENT) { Val *p = env_lookup(env, n->a->name); if (!p) { Prop *q = find_prop(J.global, n->a->name); return vstr(js_atom(q ? typeof_str(q->v) : "undefined")); } return vstr(js_atom(typeof_str(*p))); }
                          return vstr(js_atom(typeof_str(eval(n->a, env))));
                case 'V': eval(n->a, env); return UNDEF;
                case 'D': if (n->a->t == N_DOT) { Val o = eval(n->a->a, env); if (o.t == V_OBJ) del_prop(o.u.o, n->a->name); return vbool(1); }
                          if (n->a->t == N_MEMBER) { Val o = eval(n->a->a, env), k = eval(n->a->b, env); if (o.t == V_OBJ) { if (o.u.o->cls == C_ARR && k.t == V_NUM) { int i = (int)k.u.n; if (i >= 0 && i < o.u.o->d.arr.len) o.u.o->d.arr.v[i] = UNDEF; } else del_prop(o.u.o, to_atom(js_tostr(k))); } return vbool(1); }
                          return vbool(1);
                case '!': return vbool(!js_truthy(eval(n->a, env)));
                case '-': v = eval(n->a, env); return vnum(-js_tonum(v));
                case '+': return vnum(js_tonum(eval(n->a, env)));
                case '~': return vnum((double)(~to_i32(js_tonum(eval(n->a, env)))));
            }
            return UNDEF;
        }
static NOINL Val eval_new(Node *n, Env *env) { Val f = eval(n->a, env), buf[8]; int argc = 0; JObj *hold = NULL; Val *argv = eval_args(n->b, env, buf, &argc, &hold); return construct(f, argc, argv); }
static NOINL Val eval_supercall(Node *n, Env *env) {
            Val *fp = env_lookup(env, J.a_fn), thisv = this_val(env), buf[8]; int argc = 0; JObj *hold = NULL, *ctor, *parent; Val *argv;
            if (!fp || fp->t != V_OBJ) js_throw_error("SyntaxError", "'super' keyword unexpected here");
            ctor = fp->u.o; parent = ctor->proto;
            argv = eval_args(n->b, env, buf, &argc, &hold);
            if (parent && (parent->cls == C_FUN || parent->cls == C_NAT || parent->cls == C_BOUND)) run_ctor(parent, thisv, argc, argv);
            init_fields(ctor, thisv);
            return UNDEF;
        }
static Val eval(Node *n, Env *env) {
    check_steps();
    switch (n->t) {
        case N_NUM: return vnum(n->num);
        case N_STR: return vstr(n->name);
        case N_BOOL: return vbool((int)n->num);
        case N_NULL: return NULLV;
        case N_IDENT: {
            Val *p = env_lookup(env, n->name);
            if (p) return *p;
            return ident_get(n->name, env);
        }
        case N_THIS: return this_val(env);
        case N_TEMPLATE: return eval_template(n, env);
        case N_ARRAY: return eval_array(n, env);
        case N_OBJECT: return eval_object(n, env);
        case N_FUNC: return make_closure(n, env);
        case N_CLASS: return make_class(n, env);
        case N_UNARY: return eval_unary(n, env);
        case N_UPDATE: return eval_update(n, env);
        case N_BINARY: { Val a = eval(n->a, env), b = eval(n->b, env); if (a.t == V_NUM && b.t == V_NUM) { double x = a.u.n, y = b.u.n; switch (n->op) { case OP_ADD: return vnum(x + y); case OP_SUB: return vnum(x - y); case OP_MUL: return vnum(x * y); case OP_LT: return vbool(x < y); case OP_GT: return vbool(x > y); case OP_LE: return vbool(x <= y); case OP_GE: return vbool(x >= y); case OP_SEQ: return vbool(x == y); case OP_SNE: return vbool(x != y); } } return binary_op(n->op, a, b); }
        case N_LOGICAL: {
            Val a = eval(n->a, env);
            if (n->op == OP_AND) return js_truthy(a) ? eval(n->b, env) : a;
            if (n->op == OP_OR) return js_truthy(a) ? a : eval(n->b, env);
            return (a.t == V_UNDEF || a.t == V_NULL) ? eval(n->b, env) : a;
        }
        case N_ASSIGN: return eval_assign(n, env);
        case N_COND: return js_truthy(eval(n->a, env)) ? eval(n->b, env) : eval(n->c, env);
        case N_CALL: return eval_call(n, env);
        case N_NEW: return eval_new(n, env);
        case N_DOT: { Val o = eval(n->a, env); if ((n->fl & F_OPT) && (o.t == V_UNDEF || o.t == V_NULL)) return UNDEF; return getp(o, n->name); }
        case N_MEMBER: { Val o = eval(n->a, env), k; if ((n->fl & F_OPT) && (o.t == V_UNDEF || o.t == V_NULL)) return UNDEF; k = eval(n->b, env); return getv(o, k); }
        case N_SEQ: eval(n->a, env); return eval(n->b, env);
        case N_SUPERMEM: { Val t; return super_proto_get(n, env, &t); }
        case N_SUPERCALL: return eval_supercall(n, env);
        case N_SPREAD: js_throw_error("SyntaxError", "unexpected spread"); return UNDEF;
        case N_HOLE: return UNDEF;
    }
    js_throw_error("SyntaxError", "cannot evaluate node type %d", n->t);
    return UNDEF;
}

/* ---- statements ---- */
typedef struct { Node *n; Env *env; Val exc; } TryCtx;
static void do_try_block(void *p) { TryCtx *c = (TryCtx *)p; exec(c->n->a, c->env); }
static void do_catch_block(void *p) { TryCtx *c = (TryCtx *)p; Env *ce = new_env(c->env); if (c->n->b) bind_pattern(c->n->b, c->exc, ce, 1); exec(c->n->c, ce); }
static int run_prot(void (*fn)(void *), void *arg) {
    jmp_buf jb, *saved = J.jb; int depth = J.depth;
    J.jb = &jb;
    if (setjmp(jb) == 0) { fn(arg); J.jb = saved; return 0; }
    J.jb = saved; J.depth = depth; return 1;
}
static void hoist_funcs(Node *h, Env *env) { for (; h; h = h->b) env_declare(env, h->name, make_closure(h->a, env)); }
static int loop_ctl(JStr *mylabel, int *brk) {     /* returns 1 if loop must exit (propagate), sets *brk when plain break */
    *brk = 0;
    if (J.ctl == CTL_BREAK) { if (!J.label || J.label == mylabel) { J.ctl = CTL_NONE; J.label = NULL; *brk = 1; return 0; } return 1; }
    if (J.ctl == CTL_CONTINUE) { if (!J.label || J.label == mylabel) { J.ctl = CTL_NONE; J.label = NULL; return 0; } return 1; }
    return J.ctl != CTL_NONE;
}
static JStr *cur_label;
static void exec_loop(Node *n, Env *env, JStr *label);
static void exec_list(Node *l, Env *env) { for (; l; l = l->next) { exec(l, env); if (J.ctl) return; } }
static void exec_for_each(Node *n, Env *env, JStr *label, int isof) {
    Node *decl = n->a; Env *loopenv; Val coll = eval(n->b, env); JObj *arr = NULL; int i, brk;
    Node *target = decl->t == N_VAR ? decl->a->a : decl; int isdecl = decl->t == N_VAR, kind = isdecl ? decl->op : 0;
    if (isof) {
        if (coll.t == V_OBJ && coll.u.o->cls == C_ARR) arr = coll.u.o; else arr = iter_snapshot(coll);
    } else {
        arr = js_newarr();
        if (coll.t == V_STR) { for (i = 0; i < coll.u.s->len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); js_arr_push(arr, js_str(b)); } }
        else if (coll.t == V_OBJ) { JObj *o = coll.u.o; if (o->cls == C_ARR) for (i = 0; i < o->d.arr.len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); js_arr_push(arr, js_str(b)); }
            for (i = 0; i < o->np; i++) if (!o->p[i].acc && o->p[i].key->s[0] != '%' && o->p[i].key->s[0] != '#') js_arr_push(arr, vstr(o->p[i].key)); }
    }
    for (i = 0; i < arr->d.arr.len; i++) {
        Val item = arr->d.arr.v[i];
        loopenv = (isdecl && kind > 0) ? new_env(env) : env;
        if (isdecl) bind_pattern(target, item, loopenv, kind > 0 ? 1 : 0); else bind_pattern(target, item, loopenv, 0);
        exec(n->d, loopenv);
        if (loop_ctl(label, &brk)) return;
        if (brk) break;
    }
}
static void exec_loop(Node *n, Env *env, JStr *label) {
    int brk;
    switch (n->t) {
        case N_WHILE: while (js_truthy(eval(n->a, env))) { exec(n->d, env); if (loop_ctl(label, &brk)) return; if (brk) break; } break;
        case N_DOWHILE: do { exec(n->d, env); if (loop_ctl(label, &brk)) return; if (brk) break; } while (js_truthy(eval(n->a, env))); break;
        case N_FOR: {
            Env *le = env;
            if (n->fl & F_LEXFOR) le = new_env(env);
            if (n->a) exec(n->a, le);
            for (;;) {
                if (n->b && !js_truthy(eval(n->b, le))) break;
                exec(n->d, le);
                if (loop_ctl(label, &brk)) return;
                if (brk) break;
                if (n->fl & F_LEXFOR) { Env *ne = new_env(env); int i; for (i = 0; i < le->n; i++) env_declare(ne, le->names[i], le->vals[i]); le = ne; }
                if (n->c) eval(n->c, le);
            }
            break; }
        case N_FOROF: exec_for_each(n, env, label, 1); break;
        case N_FORIN: exec_for_each(n, env, label, 0); break;
    }
}
static void exec(Node *n, Env *env) {
    check_steps();
    switch (n->t) {
        case N_EXPR: eval(n->a, env); break;
        case N_VAR: {
            Node *d;
            for (d = n->a; d; d = d->next) {
                Val v = UNDEF;
                if (d->b) v = eval(d->b, env);
                else if (n->op == 0) continue;
                if (d->b && d->b->t == N_FUNC && !d->b->name && d->a->t == N_IDENT && v.t == V_OBJ) { if (!find_prop(v.u.o, J.a_name)) def_own(v.u.o, J.a_name, vstr(d->a->name)); }
                bind_pattern(d->a, v, env, n->op == 0 ? 0 : 1);
            }
            break; }
        case N_FUNCDECL: case N_EMPTY: break;
        case N_CLASSDECL: env_declare(env, n->name, make_class(n->a, env)); break;
        case N_BLOCK:
            if (n->fl & F_LEX) { Env *e = new_env(env); hoist_funcs(n->hoist, e); exec_list(n->a, e); }
            else exec_list(n->a, env);
            break;
        case N_IF: if (js_truthy(eval(n->a, env))) exec(n->b, env); else if (n->c) exec(n->c, env); break;
        case N_WHILE: case N_DOWHILE: case N_FOR: case N_FOROF: case N_FORIN: exec_loop(n, env, NULL); break;
        case N_LABELED: {
            Node *s = n->a;
            if (s->t == N_WHILE || s->t == N_DOWHILE || s->t == N_FOR || s->t == N_FOROF || s->t == N_FORIN) exec_loop(s, env, n->name);
            else exec(s, env);
            if (J.ctl == CTL_BREAK && J.label == n->name) { J.ctl = CTL_NONE; J.label = NULL; }
            break; }
        case N_RETURN: J.ret = n->a ? eval(n->a, env) : UNDEF; J.ctl = CTL_RETURN; break;
        case N_BREAK: J.ctl = CTL_BREAK; J.label = n->name; break;
        case N_CONTINUE: J.ctl = CTL_CONTINUE; J.label = n->name; break;
        case N_THROW: throw_val(eval(n->a, env)); break;
        case N_TRY: {
            TryCtx c; int th; Val exc;
            c.n = n; c.env = env; c.exc = UNDEF;
            th = run_prot(do_try_block, &c); exc = J.exc;
            if (th && n->c) { c.exc = exc; if (n->d) th = run_prot(do_catch_block, &c); else { do_catch_block(&c); th = 0; } if (th) exc = J.exc; }
            if (n->d) {
                int ctl = J.ctl; Val ret = J.ret; JStr *lab = J.label; J.ctl = CTL_NONE;
                exec(n->d, env);
                if (J.ctl == CTL_NONE) { J.ctl = ctl; J.ret = ret; J.label = lab; }
            }
            if (th && J.ctl == CTL_NONE) throw_val(exc);
            break; }
        case N_SWITCH: {
            Val d = eval(n->a, env); Node *c, *start = NULL; Env *e = env;
            if (n->fl & F_LEX) { e = new_env(env); for (c = n->b; c; c = c->next) hoist_funcs(c->hoist, e); }
            for (c = n->b; c; c = c->next) if (c->a && strict_eq(d, eval(c->a, e))) { start = c; break; }
            if (!start) for (c = n->b; c; c = c->next) if (!c->a) { start = c; break; }
            for (c = start; c; c = c->next) { exec_list(c->b, e); if (J.ctl) break; }
            if (J.ctl == CTL_BREAK && !J.label) J.ctl = CTL_NONE;
            break; }
        default: js_throw_error("SyntaxError", "cannot execute node type %d", n->t);
    }
}

/* ---- garbage collector (runs only between host callbacks) ---- */
typedef struct { void *p; int isenv; } GItem;
static GItem *gstack; static int gsp, gcap;
static void gpush(void *p, int isenv) { if (gsp >= gcap) { gcap = gcap ? gcap * 2 : 1024; gstack = (GItem *)xrealloc(gstack, sizeof(GItem) * gcap); } gstack[gsp].p = p; gstack[gsp++].isenv = isenv; }
static void mark_val(Val v) { if (v.t == V_STR) v.u.s->mark = 1; else if (v.t == V_OBJ && !v.u.o->mark) { v.u.o->mark = 1; gpush(v.u.o, 0); } }
static void mark_env(Env *e) { if (e && !e->mark) { e->mark = 1; gpush(e, 1); } }
static void mark_obj_children(JObj *o) {
    int i;
    if (o->proto) mark_val(vobj(o->proto));
    for (i = 0; i < o->np; i++) { o->p[i].key->mark = 1; mark_val(o->p[i].v); }
    switch (o->cls) {
        case C_ARR: for (i = 0; i < o->d.arr.len; i++) mark_val(o->d.arr.v[i]); break;
        case C_FUN: mark_env(o->d.fun.env); if (o->d.fun.home) mark_val(vobj(o->d.fun.home)); break;
        case C_BOUND: mark_val(o->d.bound.f); mark_val(o->d.bound.t); for (i = 0; i < o->d.bound.n; i++) mark_val(o->d.bound.a[i]); break;
        case C_MAP: case C_SET: for (i = 0; i < o->d.map.n; i++) { if (o->d.map.k[i].t != 255) { mark_val(o->d.map.k[i]); if (o->cls == C_MAP) mark_val(o->d.map.v[i]); } } break;
    }
}
void (*js_gc_hook)(void (*mark)(Val v));
void js_gc(void) {
    JObj **po, *o; JStr **ps, *s; Env **pe, *e; size_t live = 0; int i;
    if (J.depth) return;
    gsp = 0;
    mark_val(vobj(J.global)); mark_env(J.genv); mark_val(J.exc); mark_val(J.ret);
    if (js_gc_hook) js_gc_hook(mark_val);
    while (gsp) {
        GItem it = gstack[--gsp];
        if (it.isenv) { Env *en = (Env *)it.p; mark_env(en->parent); if (en->gobj) mark_val(vobj(en->gobj)); for (i = 0; i < en->n; i++) mark_val(en->vals[i]); }
        else mark_obj_children((JObj *)it.p);
    }
    for (po = &J.objs; (o = *po) != NULL;) {
        if (!o->mark) {
            *po = o->next; free(o->p); free(o->h);
            if (o->cls == C_ARR) free(o->d.arr.v);
            else if (o->cls == C_BOUND) free(o->d.bound.a);
            else if (o->cls == C_MAP || o->cls == C_SET) { free(o->d.map.k); free(o->d.map.v); free(o->d.map.idx); }
            else if (o->cls == C_HOST && o->flags & 0x80) free(o->d.host.ptr);
            free(o);
        } else { o->mark = 0; live += sizeof(JObj) + o->cp * sizeof(Prop); if (o->cls == C_ARR) live += o->d.arr.cap * sizeof(Val); po = &o->next; }
    }
    for (ps = &J.strs; (s = *ps) != NULL;) {
        if (!s->mark) { *ps = s->next; free(s); } else { s->mark = 0; live += sizeof(JStr) + s->len; ps = &s->next; }
    }
    for (pe = &J.envs; (e = *pe) != NULL;) {
        if (!e->mark) { *pe = e->next; free(e->names); free(e->vals); free(e); } else { e->mark = 0; live += sizeof(Env) + e->cap * 24; pe = &e->next; }
    }
    for (i = 0; i < J.catoms; i++) if (J.atoms[i]) J.atoms[i]->mark = 1;
    J.bytes = live; J.gc_limit = live * 2 > (size_t)4 * 1024 * 1024 ? live * 2 : (size_t)4 * 1024 * 1024;
}
int js_gc_needed(void) { return J.bytes > J.gc_limit; }

/* ================= builtins ================= */
#define ARG(i) ((i) < argc ? argv[i] : UNDEF)
#define NATIVE(name) static Val name(Val thisv, int argc, Val *argv)
static JStr *cstr(const char *s) { return js_newstr(s, (int)strlen(s)); }
static JObj *this_arr(Val t) { if (t.t != V_OBJ || t.u.o->cls != C_ARR) THROW_TYPE("not an array"); return t.u.o; }
static Val make_error(const char *type, const char *msg) {
    Val c = getp(vobj(J.global), js_atom(type)); JObj *o; Val pv = js_isfn(c) ? getp(c, J.a_prototype) : UNDEF; char buf[300];
    o = js_newobj_p(pv.t == V_OBJ ? pv.u.o : J.P_err, C_OBJ);
    def_own(o, J.a_message, js_str(msg));
    snprintf(buf, sizeof buf, "%s: %s", type, msg); def_own(o, js_atom("stack"), js_str(buf));
    return vobj(o);
}
static Val val_new_arr(void) { return vobj(js_newarr()); }
static int arg_int(Val v, int def) { double d; if (v.t == V_UNDEF) return def; d = js_tonum(v); if (d != d) return 0; if (d > 2e9) return 2000000000; if (d < -2e9) return -2000000000; return (int)d; }

/* ---- Object ---- */
static Val own_keys_arr(Val o, int what) {   /* 0 keys 1 values 2 entries */
    JObj *r = js_newarr(); int i;
    if (o.t == V_STR) { for (i = 0; i < o.u.s->len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); Val k = js_str(b), v = vstrn(o.u.s->s + i, 1); if (what == 0) js_arr_push(r, k); else if (what == 1) js_arr_push(r, v); else { JObj *p = js_newarr(); js_arr_push(p, k); js_arr_push(p, v); js_arr_push(r, vobj(p)); } } return vobj(r); }
    if (o.t != V_OBJ) return vobj(r);
    { JObj *ob = o.u.o;
      if (ob->cls == C_ARR) for (i = 0; i < ob->d.arr.len; i++) { char b[16]; snprintf(b, sizeof b, "%d", i); Val k = js_str(b), v = ob->d.arr.v[i]; if (what == 0) js_arr_push(r, k); else if (what == 1) js_arr_push(r, v); else { JObj *p = js_newarr(); js_arr_push(p, k); js_arr_push(p, v); js_arr_push(r, vobj(p)); } }
      for (i = 0; i < ob->np; i++) { Prop *p = &ob->p[i]; Val k, v; if (p->key->s[0] == '%' || p->key->s[0] == '#' || (ob->cls == C_FUN && (p->key == J.a_prototype || p->key == J.a_name))) continue;
          k = vstr(p->key); v = p->acc ? getp(o, p->key) : p->v;
          if (what == 0) js_arr_push(r, k); else if (what == 1) js_arr_push(r, v); else { JObj *pr = js_newarr(); js_arr_push(pr, k); js_arr_push(pr, v); js_arr_push(r, vobj(pr)); } } }
    return vobj(r);
}
NATIVE(obj_keys) { return own_keys_arr(ARG(0), J.magic); }
NATIVE(obj_assign) {
    int i; Val t = ARG(0);
    for (i = 1; i < argc; i++) { Val src = argv[i]; if (src.t == V_OBJ || src.t == V_STR) { Val en = own_keys_arr(src, 2); int k; for (k = 0; k < en.u.o->d.arr.len; k++) { Val pr = en.u.o->d.arr.v[k]; setv(t, pr.u.o->d.arr.v[0], pr.u.o->d.arr.v[1]); } } }
    return t;
}
NATIVE(obj_create) { Val p = ARG(0); JObj *o = js_newobj_p(p.t == V_OBJ ? p.u.o : NULL, C_OBJ); return vobj(o); }
NATIVE(obj_getproto) { Val o = ARG(0); if (o.t == V_OBJ) return o.u.o->proto ? vobj(o.u.o->proto) : NULLV; if (o.t == V_STR) return vobj(J.P_str); if (o.t == V_NUM) return vobj(J.P_num); return NULLV; }
NATIVE(obj_setproto) { Val o = ARG(0), p = ARG(1); if (o.t == V_OBJ) o.u.o->proto = p.t == V_OBJ ? p.u.o : NULL; return o; }
NATIVE(obj_identity) { return ARG(0); }
NATIVE(obj_is) { Val a = ARG(0), b = ARG(1); if (a.t == V_NUM && b.t == V_NUM) { if (a.u.n != a.u.n && b.u.n != b.u.n) return vbool(1); if (a.u.n == 0 && b.u.n == 0) return vbool(signbit(a.u.n) == signbit(b.u.n)); } return vbool(strict_eq(a, b)); }
NATIVE(obj_defprop) {
    Val o = ARG(0), k = ARG(1), d = ARG(2); JStr *key;
    if (o.t != V_OBJ || d.t != V_OBJ) THROW_TYPE("Object.defineProperty called on non-object");
    key = to_atom(js_tostr(k));
    { Val g = getp(d, J.a_get), s = getp(d, J.a_set);
      if (js_isfn(g)) define_accessor(o.u.o, key, 1, g);
      if (js_isfn(s)) define_accessor(o.u.o, key, 0, s);
      if (!js_isfn(g) && !js_isfn(s)) setp(o, key, getp(d, J.a_value)); }
    return o;
}
NATIVE(obj_fromentries) { JObj *r = js_newobj(); JObj *a = iter_snapshot(ARG(0)); int i; for (i = 0; i < a->d.arr.len; i++) { Val e = a->d.arr.v[i]; def_own(r, to_atom(js_tostr(getv(e, vnum(0)))), getv(e, vnum(1))); } return vobj(r); }
NATIVE(obj_hasown) {
    Val o = thisv, k = ARG(0); int idx;
    if (J.magic == 1) { o = ARG(0); k = ARG(1); }
    if (o.t == V_OBJ) { JStr *key = to_atom(js_tostr(k)); if (o.u.o->cls == C_ARR && (is_index_str(key, &idx))) return vbool(idx < o.u.o->d.arr.len); if (o.u.o->cls == C_ARR && key == J.a_length) return vbool(1); return vbool(find_prop(o.u.o, key) != NULL); }
    return vbool(0);
}
NATIVE(obj_tostring) { if (is_arr(thisv)) return js_str("[object Array]"); if (thisv.t == V_OBJ && js_isfn(thisv)) return js_str("[object Function]"); if (thisv.t == V_NULL) return js_str("[object Null]"); if (thisv.t == V_UNDEF) return js_str("[object Undefined]"); return js_str("[object Object]"); }
NATIVE(obj_valueof) { return thisv; }
NATIVE(obj_ctor) { Val a = ARG(0); if (a.t == V_UNDEF || a.t == V_NULL) return vobj(js_newobj()); return a; }
NATIVE(obj_proto_isproto) { Val o = ARG(0); JObj *p; if (o.t != V_OBJ || thisv.t != V_OBJ) return vbool(0); for (p = o.u.o->proto; p; p = p->proto) if (p == thisv.u.o) return vbool(1); return vbool(0); }

/* ---- Function ---- */
NATIVE(fn_call) { return call_val(thisv, ARG(0), argc > 0 ? argc - 1 : 0, argc > 1 ? argv + 1 : NULL); }
NATIVE(fn_apply) { JObj *a = NULL; Val al = ARG(1); if (al.t == V_OBJ) a = al.u.o->cls == C_ARR ? al.u.o : iter_snapshot(al); return call_val(thisv, ARG(0), a ? a->d.arr.len : 0, a ? a->d.arr.v : NULL); }
NATIVE(fn_bind) {
    JObj *b = js_newobj_p(J.P_fun, C_BOUND); int i;
    if (!js_isfn(thisv)) THROW_TYPE("Bind must be called on a function");
    b->d.bound.f = thisv; b->d.bound.t = ARG(0); b->d.bound.n = argc > 1 ? argc - 1 : 0;
    if (b->d.bound.n) { b->d.bound.a = (Val *)xmalloc(sizeof(Val) * b->d.bound.n); for (i = 0; i < b->d.bound.n; i++) b->d.bound.a[i] = argv[i + 1]; }
    return vobj(b);
}
NATIVE(fn_tostring) { return js_str("function () { [native code] }"); }
NATIVE(fn_ctor) { THROW_TYPE("Function constructor is not supported"); return UNDEF; }

/* ---- Error ---- */
NATIVE(err_ctor) {
    JObj *o; Val m = ARG(0);
    if (J.is_new && thisv.t == V_OBJ) o = thisv.u.o; else { o = js_newobj_p(J.P_err, C_OBJ); }
    if (m.t != V_UNDEF) def_own(o, J.a_message, vstr(js_tostr(m)));
    { Val opts = ARG(1); if (opts.t == V_OBJ) { Val c = getp(opts, js_atom("cause")); if (c.t != V_UNDEF) def_own(o, js_atom("cause"), c); } }
    { char buf[300]; Val nm = getp(vobj(o), J.a_name); snprintf(buf, sizeof buf, "%s: %s", js_tostr(nm)->s, m.t == V_UNDEF ? "" : js_tostr(m)->s); def_own(o, js_atom("stack"), js_str(buf)); }
    return vobj(o);
}
NATIVE(err_tostring) {
    JStr *n = js_tostr(getp(thisv, J.a_name)), *m = js_tostr(getp(thisv, J.a_message));
    if (!m->len) return vstr(n); if (!n->len) return vstr(m);
    return vstr(str_concat(str_concat(n, js_atom(": ")), m));
}

/* ---- Array ---- */
static double clamp_idx(Val v, int len, int def) { double d; if (v.t == V_UNDEF) return def; d = js_tonum(v); if (d != d) d = 0; if (d < 0) { d += len; if (d < 0) d = 0; } if (d > len) d = len; return trunc(d); }
NATIVE(arr_ctor) {
    JObj *a = js_newarr(); int i;
    if (argc == 1 && argv[0].t == V_NUM) { double n = argv[0].u.n; if (n < 0 || n != floor(n) || n > 50000000) js_throw_error("RangeError", "Invalid array length"); arr_setlen(a, (int)n); }
    else for (i = 0; i < argc; i++) js_arr_push(a, argv[i]);
    return vobj(a);
}
NATIVE(arr_isarray) { return vbool(is_arr(ARG(0))); }
NATIVE(arr_from) {
    Val src = ARG(0), fn = ARG(1); JObj *r = js_newarr(), *s; int i;
    if (src.t == V_OBJ && src.u.o->cls != C_ARR && src.u.o->cls != C_SET && src.u.o->cls != C_MAP) {
        Val len = getp(src, J.a_length);
        if (len.t == V_NUM) { for (i = 0; i < (int)len.u.n; i++) js_arr_push(r, getv(src, vnum(i))); goto mapit; }
    }
    if (src.t == V_UNDEF || src.t == V_NULL) THROW_TYPE("object is not iterable");
    s = iter_snapshot(src); for (i = 0; i < s->d.arr.len; i++) js_arr_push(r, s->d.arr.v[i]);
mapit:
    if (js_isfn(fn)) for (i = 0; i < r->d.arr.len; i++) { Val a[2]; a[0] = r->d.arr.v[i]; a[1] = vnum(i); r->d.arr.v[i] = call_val(fn, UNDEF, 2, a); }
    return vobj(r);
}
NATIVE(arr_of) { JObj *a = js_newarr(); int i; for (i = 0; i < argc; i++) js_arr_push(a, argv[i]); return vobj(a); }
NATIVE(arr_push) { JObj *a = this_arr(thisv); int i; for (i = 0; i < argc; i++) js_arr_push(a, argv[i]); return vnum(a->d.arr.len); }
NATIVE(arr_pop) { JObj *a = this_arr(thisv); if (!a->d.arr.len) return UNDEF; return a->d.arr.v[--a->d.arr.len]; }
NATIVE(arr_shift) { JObj *a = this_arr(thisv); Val r; if (!a->d.arr.len) return UNDEF; r = a->d.arr.v[0]; memmove(a->d.arr.v, a->d.arr.v + 1, sizeof(Val) * (a->d.arr.len - 1)); a->d.arr.len--; return r; }
NATIVE(arr_unshift) { JObj *a = this_arr(thisv); int n = a->d.arr.len; arr_reserve(a, n + argc); memmove(a->d.arr.v + argc, a->d.arr.v, sizeof(Val) * n); memcpy(a->d.arr.v, argv, sizeof(Val) * argc); a->d.arr.len = n + argc; return vnum(a->d.arr.len); }
NATIVE(arr_slice) {
    JObj *a = this_arr(thisv), *r = js_newarr(); int s = (int)clamp_idx(ARG(0), a->d.arr.len, 0), e = (int)clamp_idx(ARG(1), a->d.arr.len, a->d.arr.len), i;
    for (i = s; i < e; i++) js_arr_push(r, a->d.arr.v[i]);
    return vobj(r);
}
NATIVE(arr_splice) {
    JObj *a = this_arr(thisv), *r = js_newarr(); int len = a->d.arr.len, s = (int)clamp_idx(ARG(0), len, 0), dc, ni = argc > 2 ? argc - 2 : 0, i, nl;
    dc = argc == 0 ? 0 : argc == 1 ? len - s : arg_int(argv[1], 0); if (dc < 0) dc = 0; if (dc > len - s) dc = len - s;
    for (i = 0; i < dc; i++) js_arr_push(r, a->d.arr.v[s + i]);
    nl = len - dc + ni; arr_reserve(a, nl);
    memmove(a->d.arr.v + s + ni, a->d.arr.v + s + dc, sizeof(Val) * (len - s - dc));
    for (i = 0; i < ni; i++) a->d.arr.v[s + i] = argv[2 + i];
    a->d.arr.len = nl; return vobj(r);
}
NATIVE(arr_concat) {
    JObj *a = this_arr(thisv), *r = js_newarr(); int i, k;
    for (i = 0; i < a->d.arr.len; i++) js_arr_push(r, a->d.arr.v[i]);
    for (i = 0; i < argc; i++) { if (is_arr(argv[i])) for (k = 0; k < argv[i].u.o->d.arr.len; k++) js_arr_push(r, argv[i].u.o->d.arr.v[k]); else js_arr_push(r, argv[i]); }
    return vobj(r);
}
static JStr *join_arr(JObj *a, JStr *sep, int depth) {
    JStr *r = J.a_empty; int i;
    if (depth > 20) return r;
    for (i = 0; i < a->d.arr.len; i++) {
        Val v = a->d.arr.v[i]; JStr *s;
        if (i) r = str_concat(r, sep);
        if (v.t == V_UNDEF || v.t == V_NULL) continue;
        s = is_arr(v) ? join_arr(v.u.o, js_atom(","), depth + 1) : js_tostr(v);
        r = str_concat(r, s);
    }
    return r;
}
NATIVE(arr_join) { JObj *a = this_arr(thisv); return vstr(join_arr(a, ARG(0).t == V_UNDEF ? js_atom(",") : js_tostr(ARG(0)), 0)); }
NATIVE(arr_tostring) { if (!is_arr(thisv)) return js_str("[object Object]"); return vstr(join_arr(thisv.u.o, js_atom(","), 0)); }
NATIVE(arr_reverse) { JObj *a = this_arr(thisv); int i, n = a->d.arr.len; for (i = 0; i < n / 2; i++) { Val t = a->d.arr.v[i]; a->d.arr.v[i] = a->d.arr.v[n - 1 - i]; a->d.arr.v[n - 1 - i] = t; } return thisv; }
NATIVE(arr_indexof) {
    JObj *a = this_arr(thisv); int i, n = a->d.arr.len; Val x = ARG(0);
    if (J.magic == 1) { for (i = argc > 1 ? (int)clamp_idx(argv[1], n, 0) : 0; i < n; i++) if (same_value_zero(a->d.arr.v[i], x)) return vbool(1); return vbool(0); }
    if (J.magic == 2) { for (i = n - 1; i >= 0; i--) if (strict_eq(a->d.arr.v[i], x)) return vnum(i); return vnum(-1); }
    for (i = argc > 1 ? (int)clamp_idx(argv[1], n, 0) : 0; i < n; i++) if (strict_eq(a->d.arr.v[i], x)) return vnum(i);
    return vnum(-1);
}
NATIVE(arr_iter) {   /* magic: 0 forEach 1 map 2 filter 3 some 4 every 5 find 6 findIndex 7 findLast 8 findLastIndex 9 flatMap */
    JObj *a = this_arr(thisv), *r = NULL; Val fn = ARG(0), t = ARG(1); int i, mg = J.magic;
    if (!js_isfn(fn)) THROW_TYPE("callback is not a function");
    if (mg == 1 || mg == 2 || mg == 9) r = js_newarr();
    if (mg == 7 || mg == 8) { for (i = a->d.arr.len - 1; i >= 0; i--) { Val args[3]; args[0] = a->d.arr.v[i]; args[1] = vnum(i); args[2] = thisv; if (js_truthy(call_val(fn, t, 3, args))) return mg == 7 ? args[0] : vnum(i); } return mg == 7 ? UNDEF : vnum(-1); }
    for (i = 0; i < a->d.arr.len; i++) {
        Val args[3], res; args[0] = a->d.arr.v[i]; args[1] = vnum(i); args[2] = thisv;
        res = call_val(fn, t, 3, args);
        switch (mg) {
            case 1: js_arr_push(r, res); break;
            case 2: if (js_truthy(res)) js_arr_push(r, args[0]); break;
            case 3: if (js_truthy(res)) return vbool(1); break;
            case 4: if (!js_truthy(res)) return vbool(0); break;
            case 5: if (js_truthy(res)) return args[0]; break;
            case 6: if (js_truthy(res)) return vnum(i); break;
            case 9: if (is_arr(res)) { int k; for (k = 0; k < res.u.o->d.arr.len; k++) js_arr_push(r, res.u.o->d.arr.v[k]); } else js_arr_push(r, res); break;
        }
    }
    switch (mg) { case 1: case 2: case 9: return vobj(r); case 3: return vbool(0); case 4: return vbool(1); case 5: return UNDEF; case 6: return vnum(-1); }
    return UNDEF;
}
NATIVE(arr_reduce) {
    JObj *a = this_arr(thisv); Val fn = ARG(0), acc; int i, n = a->d.arr.len, right = J.magic;
    if (!js_isfn(fn)) THROW_TYPE("callback is not a function");
    if (right) { i = n - 1; if (argc >= 2) acc = argv[1]; else { if (!n) THROW_TYPE("Reduce of empty array with no initial value"); acc = a->d.arr.v[i--]; }
        for (; i >= 0; i--) { Val args[4]; args[0] = acc; args[1] = a->d.arr.v[i]; args[2] = vnum(i); args[3] = thisv; acc = call_val(fn, UNDEF, 4, args); } return acc; }
    i = 0; if (argc >= 2) acc = argv[1]; else { if (!n) THROW_TYPE("Reduce of empty array with no initial value"); acc = a->d.arr.v[i++]; }
    for (; i < a->d.arr.len; i++) { Val args[4]; args[0] = acc; args[1] = a->d.arr.v[i]; args[2] = vnum(i); args[3] = thisv; acc = call_val(fn, UNDEF, 4, args); }
    return acc;
}
NATIVE(arr_fill) { JObj *a = this_arr(thisv); int n = a->d.arr.len, s = (int)clamp_idx(ARG(1), n, 0), e = (int)clamp_idx(ARG(2), n, n), i; for (i = s; i < e; i++) a->d.arr.v[i] = ARG(0); return thisv; }
NATIVE(arr_at) { JObj *a = this_arr(thisv); int i = arg_int(ARG(0), 0); if (i < 0) i += a->d.arr.len; return (i >= 0 && i < a->d.arr.len) ? a->d.arr.v[i] : UNDEF; }
static void flatten(JObj *dst, JObj *src, int depth) { int i; for (i = 0; i < src->d.arr.len; i++) { Val v = src->d.arr.v[i]; if (is_arr(v) && depth > 0) flatten(dst, v.u.o, depth - 1); else js_arr_push(dst, v); } }
NATIVE(arr_flat) { JObj *r = js_newarr(); flatten(r, this_arr(thisv), ARG(0).t == V_UNDEF ? 1 : arg_int(ARG(0), 1)); return vobj(r); }
NATIVE(arr_keys) { JObj *a = this_arr(thisv), *r = js_newarr(); int i; for (i = 0; i < a->d.arr.len; i++) { if (J.magic == 0) js_arr_push(r, vnum(i)); else if (J.magic == 1) js_arr_push(r, a->d.arr.v[i]); else { JObj *p = js_newarr(); js_arr_push(p, vnum(i)); js_arr_push(p, a->d.arr.v[i]); js_arr_push(r, vobj(p)); } } return vobj(r); }
static Val sort_cmp_fn; static int sort_has_fn;
static int sort_less_eq(Val a, Val b) {   /* returns true if a should stay before-or-equal b */
    if (a.t == V_UNDEF) return b.t == V_UNDEF; if (b.t == V_UNDEF) return 1;
    if (sort_has_fn) { Val args[2]; double r; args[0] = a; args[1] = b; r = js_tonum(call_val(sort_cmp_fn, UNDEF, 2, args)); return !(r > 0); }
    { JStr *x = js_tostr(a), *y = js_tostr(b); int n = x->len < y->len ? x->len : y->len, c = memcmp(x->s, y->s, n); if (!c) c = x->len - y->len; return c <= 0; }
}
static void merge_sort(Val *v, Val *tmp, int n) {
    int mid, i, j, k;
    if (n < 2) return;
    mid = n / 2; merge_sort(v, tmp, mid); merge_sort(v + mid, tmp, n - mid);
    i = 0; j = mid; k = 0;
    while (i < mid && j < n) tmp[k++] = sort_less_eq(v[i], v[j]) ? v[i++] : v[j++];
    while (i < mid) tmp[k++] = v[i++]; while (j < n) tmp[k++] = v[j++];
    memcpy(v, tmp, sizeof(Val) * n);
}
NATIVE(arr_sort) {
    JObj *a = this_arr(thisv); Val *tmp; Val sf = sort_cmp_fn; int sh = sort_has_fn;
    sort_cmp_fn = ARG(0); sort_has_fn = js_isfn(sort_cmp_fn);
    if (a->d.arr.len > 1) { tmp = (Val *)xmalloc(sizeof(Val) * a->d.arr.len); merge_sort(a->d.arr.v, tmp, a->d.arr.len); free(tmp); }
    sort_cmp_fn = sf; sort_has_fn = sh; return thisv;
}

/* ---- String ---- */
static JStr *this_str(Val t) { if (t.t == V_STR) return t.u.s; if (t.t == V_UNDEF || t.t == V_NULL) THROW_TYPE("String.prototype method called on null or undefined"); return js_tostr(t); }
NATIVE(str_ctor) { JStr *s = argc ? js_tostr(argv[0]) : J.a_empty; if (J.is_new && thisv.t == V_OBJ) return thisv; return vstr(s); }
NATIVE(str_fromcc) { char buf[16 * 8]; int i, n = 0; for (i = 0; i < argc && n < 100; i++) n += utf8_enc((unsigned)to_u32(js_tonum(argv[i])), buf + n); return vstrn(buf, n); }
NATIVE(str_charat) { JStr *s = this_str(thisv); int i = arg_int(ARG(0), 0); if (J.magic == 1) return (i >= 0 && i < s->len) ? vnum((unsigned char)s->s[i]) : vnum(NAN); return (i >= 0 && i < s->len) ? vstrn(s->s + i, 1) : js_str(""); }
NATIVE(str_indexof) {
    JStr *s = this_str(thisv), *x = js_tostr(ARG(0)); int i, from = arg_int(ARG(1), J.magic == 2 ? s->len : 0);
    if (J.magic == 2) { for (i = (from > s->len - x->len ? s->len - x->len : from); i >= 0; i--) if (!memcmp(s->s + i, x->s, x->len)) return vnum(i); return vnum(-1); }
    if (from < 0) from = 0;
    for (i = from; i + x->len <= s->len; i++) if (!memcmp(s->s + i, x->s, x->len)) return J.magic == 1 ? vbool(1) : vnum(i);
    return J.magic == 1 ? vbool(0) : vnum(-1);
}
NATIVE(str_startswith) {
    JStr *s = this_str(thisv), *x = js_tostr(ARG(0));
    if (J.magic == 0) { int p = arg_int(ARG(1), 0); if (p < 0) p = 0; return vbool(p + x->len <= s->len && !memcmp(s->s + p, x->s, x->len)); }
    { int e = ARG(1).t == V_UNDEF ? s->len : arg_int(ARG(1), s->len); if (e > s->len) e = s->len; return vbool(e - x->len >= 0 && !memcmp(s->s + e - x->len, x->s, x->len)); }
}
NATIVE(str_slice) {
    JStr *s = this_str(thisv); int len = s->len, a, b;
    if (J.magic == 1) { a = arg_int(ARG(0), 0); b = ARG(1).t == V_UNDEF ? len : arg_int(ARG(1), len); if (a < 0) a = 0; if (b < 0) b = 0; if (a > len) a = len; if (b > len) b = len; if (a > b) { int t = a; a = b; b = t; } }
    else if (J.magic == 2) { a = (int)clamp_idx(ARG(0), len, 0); b = ARG(1).t == V_UNDEF ? len - a : arg_int(ARG(1), len); if (b < 0) b = 0; b += a; if (b > len) b = len; }
    else { a = (int)clamp_idx(ARG(0), len, 0); b = (int)clamp_idx(ARG(1), len, len); }
    if (a >= b) return js_str("");
    return vstrn(s->s + a, b - a);
}
NATIVE(str_case) { JStr *s = this_str(thisv); JStr *r = js_newstr(s->s, s->len); int i; for (i = 0; i < r->len; i++) r->s[i] = (char)(J.magic ? toupper((unsigned char)r->s[i]) : tolower((unsigned char)r->s[i])); return vstr(r); }
NATIVE(str_trim) { JStr *s = this_str(thisv); int a = 0, b = s->len; if (J.magic != 2) while (a < b && isspace((unsigned char)s->s[a])) a++; if (J.magic != 1) while (b > a && isspace((unsigned char)s->s[b - 1])) b--; return vstrn(s->s + a, b - a); }
NATIVE(str_pad) {
    JStr *s = this_str(thisv), *f = ARG(1).t == V_UNDEF ? js_atom(" ") : js_tostr(ARG(1)); int tl = arg_int(ARG(0), 0), pad, i; JStr *r;
    if (tl <= s->len || !f->len) return vstr(s);
    pad = tl - s->len; r = js_newstr(NULL, tl);
    if (J.magic == 0) { for (i = 0; i < pad; i++) r->s[i] = f->s[i % f->len]; memcpy(r->s + pad, s->s, s->len); }
    else { memcpy(r->s, s->s, s->len); for (i = 0; i < pad; i++) r->s[s->len + i] = f->s[i % f->len]; }
    r->s[tl] = 0; return vstr(r);
}
NATIVE(str_repeat) { JStr *s = this_str(thisv); int n = arg_int(ARG(0), 0), i; JStr *r; if (n < 0 || (double)n * s->len > 50000000) js_throw_error("RangeError", "Invalid count value"); r = js_newstr(NULL, n * s->len); for (i = 0; i < n; i++) memcpy(r->s + i * s->len, s->s, s->len); r->s[n * s->len] = 0; return vstr(r); }
NATIVE(str_split) {
    JStr *s = this_str(thisv); JObj *r = js_newarr(); Val sp = ARG(0); int lim = ARG(1).t == V_UNDEF ? 0x7fffffff : arg_int(ARG(1), 0x7fffffff), i, st = 0;
    if (sp.t == V_UNDEF) { js_arr_push(r, vstr(s)); return vobj(r); }
    { JStr *x = js_tostr(sp);
      if (!x->len) { for (i = 0; i < s->len && r->d.arr.len < lim; i++) js_arr_push(r, vstrn(s->s + i, 1)); return vobj(r); }
      for (i = 0; i + x->len <= s->len && r->d.arr.len < lim;) { if (!memcmp(s->s + i, x->s, x->len)) { js_arr_push(r, vstrn(s->s + st, i - st)); i += x->len; st = i; } else i++; }
      if (r->d.arr.len < lim) js_arr_push(r, vstrn(s->s + st, s->len - st)); }
    return vobj(r);
}
NATIVE(str_replace) {
    JStr *s = this_str(thisv), *x = js_tostr(ARG(0)); Val rep = ARG(1); int i, all = J.magic, done = 0; JStr *r = J.a_empty; int st = 0;
    if (ARG(0).t == V_OBJ) THROW_TYPE("regular expressions are not supported");
    for (i = 0; i + x->len <= s->len;) {
        if ((!done || all) && !memcmp(s->s + i, x->s, x->len) && (x->len || i <= s->len)) {
            JStr *rs; r = str_concat(r, js_newstr(s->s + st, i - st));
            if (js_isfn(rep)) { Val a[3]; a[0] = vstr(x); a[1] = vnum(i); a[2] = vstr(s); rs = js_tostr(call_val(rep, UNDEF, 3, a)); } else rs = js_tostr(rep);
            r = str_concat(r, rs); done = 1;
            if (x->len == 0) { if (i < s->len) r = str_concat(r, js_newstr(s->s + i, 1)); i++; st = i; } else { i += x->len; st = i; }
            if (!all) break;
        } else i++;
    }
    return vstr(str_concat(r, js_newstr(s->s + st, s->len - st)));
}
NATIVE(str_concat_m) { JStr *r = this_str(thisv); int i; for (i = 0; i < argc; i++) r = str_concat(r, js_tostr(argv[i])); return vstr(r); }
NATIVE(str_localecmp) { JStr *a = this_str(thisv), *b = js_tostr(ARG(0)); int n = a->len < b->len ? a->len : b->len, c = memcmp(a->s, b->s, n); if (!c) c = a->len - b->len; return vnum(c < 0 ? -1 : c > 0 ? 1 : 0); }
NATIVE(str_at) { JStr *s = this_str(thisv); int i = arg_int(ARG(0), 0); if (i < 0) i += s->len; return (i >= 0 && i < s->len) ? vstrn(s->s + i, 1) : UNDEF; }
NATIVE(str_tostring) { if (thisv.t == V_STR) return thisv; return vstr(js_tostr(thisv)); }
NATIVE(str_codepoint) { JStr *s = this_str(thisv); int i = arg_int(ARG(0), 0); const unsigned char *p; unsigned cp; if (i < 0 || i >= s->len) return UNDEF; p = (const unsigned char *)s->s + i; cp = p[0]; if (cp >= 0xF0 && i + 3 < s->len) cp = ((cp & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63); else if (cp >= 0xE0 && i + 2 < s->len) cp = ((cp & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); else if (cp >= 0xC0 && i + 1 < s->len) cp = ((cp & 31) << 6) | (p[1] & 63); return vnum(cp); }

/* ---- Number / Boolean / Math ---- */
NATIVE(num_ctor) { double d = argc ? js_tonum(argv[0]) : 0; if (J.is_new && thisv.t == V_OBJ) return thisv; return vnum(d); }
NATIVE(bool_ctor) { int b = argc ? js_truthy(argv[0]) : 0; if (J.is_new && thisv.t == V_OBJ) return thisv; return vbool(b); }
static double this_num(Val t) { if (t.t == V_NUM) return t.u.n; THROW_TYPE("not a number"); return 0; }
NATIVE(num_tofixed) {
    double d = this_num(thisv); int p = arg_int(ARG(0), 0); char buf[400];
    if (p < 0 || p > 100) js_throw_error("RangeError", "toFixed() digits argument must be between 0 and 100");
    if (d != d) return js_str("NaN"); if (isinf(d)) return js_str(d < 0 ? "-Infinity" : "Infinity");
    if (fabs(d) >= 1e21) return vstr(num_to_str(d));
    snprintf(buf, sizeof buf, "%.*f", p, d);
    if (p <= 20) {   /* JS rounds exact ties up (away from zero); printf rounds to even */
        char ex[512]; char *dot; double ad = fabs(d); snprintf(ex, sizeof ex, "%.60f", ad); dot = strchr(ex, '.');
        if (dot && strlen(dot + 1) > (size_t)p + 1 && dot[1 + p] == '5' && strspn(dot + 2 + p, "0") == strlen(dot + 2 + p)) {
            char dg[600]; int o = 0, n, il = (int)(dot - ex);
            memcpy(dg, ex, il); memcpy(dg + il, dot + 1, p); n = il + p; dg[n] = 0;
            { int k = n - 1; while (k >= 0) { if (dg[k] == '9') { dg[k] = '0'; k--; } else { dg[k]++; break; } } if (k < 0) { memmove(dg + 1, dg, n + 1); dg[0] = '1'; n++; } }
            if (d < 0) buf[o++] = '-';
            memcpy(buf + o, dg, n - p); o += n - p; if (p) { buf[o++] = '.'; memcpy(buf + o, dg + n - p, p); o += p; } buf[o] = 0;
        }
    }
    if (d == 0 || (buf[0] == '-' && strspn(buf + 1, "0.") == strlen(buf + 1))) { if (buf[0] == '-') memmove(buf, buf + 1, strlen(buf)); }
    return js_str(buf);
}
NATIVE(num_tostring) {
    double d = this_num(thisv); int radix = arg_int(ARG(0), 10);
    if (radix == 10 || radix < 2 || radix > 36) return vstr(num_to_str(d));
    if (d != d) return js_str("NaN"); if (isinf(d)) return js_str(d < 0 ? "-Infinity" : "Infinity");
    { char buf[128]; int n = 0, neg = d < 0, i; double ip, fp; char tmp[80]; int tn = 0; d = fabs(d); fp = modf(d, &ip);
      if (ip == 0) tmp[tn++] = '0'; while (ip >= 1 && tn < 70) { int dg = (int)fmod(ip, radix); tmp[tn++] = "0123456789abcdefghijklmnopqrstuvwxyz"[dg]; ip = floor(ip / radix); }
      if (neg) buf[n++] = '-'; for (i = tn - 1; i >= 0; i--) buf[n++] = tmp[i];
      if (fp > 0) { int k = 0; buf[n++] = '.'; while (fp > 0 && k < 20) { fp *= radix; int dg = (int)fp; buf[n++] = "0123456789abcdefghijklmnopqrstuvwxyz"[dg]; fp -= dg; k++; } }
      return vstrn(buf, n); }
}
NATIVE(num_toprecision) { double d = this_num(thisv); int p = arg_int(ARG(0), 6); char buf[128]; if (ARG(0).t == V_UNDEF) return vstr(num_to_str(d)); snprintf(buf, sizeof buf, "%.*g", p, d); return js_str(buf); }
NATIVE(g_parseint) {
    JStr *s = js_tostr(ARG(0)); int radix = arg_int(ARG(1), 0); const char *p = s->s; char *e; double r; int neg = 0;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if ((radix == 0 || radix == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; radix = 16; }
    if (radix == 0) radix = 10; if (radix < 2 || radix > 36) return vnum(NAN);
    { const char *q = p; double acc = 0; int any = 0; for (; *q; q++) { int d; if (isdigit((unsigned char)*q)) d = *q - '0'; else if (isalpha((unsigned char)*q)) d = tolower((unsigned char)*q) - 'a' + 10; else break; if (d >= radix) break; acc = acc * radix + d; any = 1; } (void)e; if (!any) return vnum(NAN); r = neg ? -acc : acc; }
    return vnum(r);
}
NATIVE(g_parsefloat) {
    JStr *s = js_tostr(ARG(0)); const char *p = s->s; char *e; double d;
    while (isspace((unsigned char)*p)) p++;
    if (!strncmp(p, "Infinity", 8)) return vnum(INFINITY); if (!strncmp(p, "-Infinity", 9)) return vnum(-INFINITY);
    if (!(isdigit((unsigned char)*p) || *p == '.' || *p == '-' || *p == '+')) return vnum(NAN);
    d = strtod(p, &e); if (e == p) return vnum(NAN); return vnum(d);
}
NATIVE(g_isnan) { double d = js_tonum(ARG(0)); return vbool(d != d); }
NATIVE(g_isfinite) { double d = js_tonum(ARG(0)); return vbool(d == d && !isinf(d)); }
NATIVE(num_isint) { Val v = ARG(0); if (v.t != V_NUM) return vbool(0); if (J.magic == 0) return vbool(v.u.n == floor(v.u.n) && !isinf(v.u.n)); if (J.magic == 1) return vbool(v.u.n == v.u.n && !isinf(v.u.n)); if (J.magic == 2) return vbool(v.u.n != v.u.n); return vbool(v.u.n == floor(v.u.n) && fabs(v.u.n) <= 9007199254740991.0); }
static unsigned rng_s[2] = {0x12345678u, 0x9abcdef1u};
static double js_random(void) { unsigned x = rng_s[0], y = rng_s[1]; rng_s[0] = y; x ^= x << 11; x ^= x >> 8; rng_s[1] = x ^ y ^ (y >> 19); return (double)(rng_s[1] >> 5) / 134217728.0 + (double)(rng_s[0] & 0x1fffff) / 134217728.0 / 67108864.0; }
NATIVE(math_fn) {
    double a = js_tonum(ARG(0)), b, r; int i;
    switch (J.magic) {
        case 0: r = fabs(a); break; case 1: r = floor(a); break; case 2: r = ceil(a); break; case 3: if (a != a || isinf(a)) r = a; else { r = floor(a); if (a - r >= 0.5) r += 1; } break;
        case 4: r = trunc(a); break; case 5: r = a > 0 ? 1 : a < 0 ? -1 : a; break; case 6: r = sqrt(a); break; case 7: r = cbrt(a); break;
        case 8: b = js_tonum(ARG(1)); r = binary_op(OP_EXP, vnum(a), vnum(b)).u.n; break;
        case 9: r = exp(a); break; case 10: r = log(a); break; case 11: r = log2(a); break; case 12: r = log10(a); break;
        case 13: r = sin(a); break; case 14: r = cos(a); break; case 15: r = tan(a); break; case 16: r = atan(a); break; case 17: r = asin(a); break; case 18: r = acos(a); break;
        case 19: r = atan2(a, js_tonum(ARG(1))); break;
        case 20: r = js_random(); break;
        case 21: r = argc ? -INFINITY : INFINITY; for (i = 0; i < argc; i++) { double v = js_tonum(argv[i]); if (v != v) return vnum(NAN); if (v > r || r == -INFINITY) r = v; } if (!argc) r = -INFINITY; break;
        case 22: r = argc ? INFINITY : INFINITY; for (i = 0; i < argc; i++) { double v = js_tonum(argv[i]); if (v != v) return vnum(NAN); if (v < r) r = v; } break;
        case 23: r = 0; for (i = 0; i < argc; i++) { double v = js_tonum(argv[i]); r += v * v; } r = sqrt(r); break;
        case 24: r = (double)(to_i32(a) * to_i32(js_tonum(ARG(1)))); break;
        case 25: r = (double)(float)a; break;
        case 26: r = sinh(a); break; case 27: r = cosh(a); break; case 28: r = tanh(a); break;
        case 29: { uint32_t u = to_u32(a); r = u ? __builtin_clz(u) : 32; break; }
        case 30: r = log1p(a); break; case 31: r = expm1(a); break;
        default: r = NAN;
    }
    return vnum(r);
}

/* ---- Map / Set ---- */
static unsigned val_hash(Val v) {
    switch (v.t) { case V_NUM: { double d = v.u.n == 0 ? 0 : v.u.n; unsigned long long b; memcpy(&b, &d, 8); return (unsigned)(b ^ (b >> 32)) * 2654435761u; }
        case V_STR: return v.u.s->hash ? v.u.s->hash : (v.u.s->hash = hash_bytes(v.u.s->s, v.u.s->len)); case V_OBJ: return (unsigned)((size_t)v.u.o >> 3) * 2654435761u;
        case V_BOOL: return 7 + v.u.b; default: return v.t; }
}
static void map_rebuild(JObj *m) {
    int i, ic = 16; unsigned j;
    free(m->d.map.idx);
    while (ic < m->d.map.n * 2 + 2) ic *= 2;
    m->d.map.idx = (int *)xmalloc(sizeof(int) * ic); memset(m->d.map.idx, 0, sizeof(int) * ic); m->d.map.icap = ic;
    for (i = 0; i < m->d.map.n; i++) if (m->d.map.k[i].t != 255) { j = val_hash(m->d.map.k[i]) & (ic - 1); while (m->d.map.idx[j]) j = (j + 1) & (ic - 1); m->d.map.idx[j] = i + 1; }
}
static int map_find(JObj *m, Val k) {
    unsigned j; if (!m->d.map.icap) return -1;
    j = val_hash(k) & (m->d.map.icap - 1);
    while (m->d.map.idx[j]) { int i = m->d.map.idx[j] - 1; if (m->d.map.k[i].t != 255 && same_value_zero(m->d.map.k[i], k)) return i; j = (j + 1) & (m->d.map.icap - 1); }
    return -1;
}
static void map_set(JObj *m, Val k, Val v) {
    int i = map_find(m, k);
    if (k.t == V_NUM && k.u.n == 0) k = vnum(0);
    if (i >= 0) { m->d.map.v[i] = v; return; }
    if (m->d.map.n >= m->d.map.cap) {
        int nc = m->d.map.cap ? m->d.map.cap * 2 : 8;
        if (m->d.map.live < m->d.map.n / 2) { int a, b = 0; for (a = 0; a < m->d.map.n; a++) if (m->d.map.k[a].t != 255) { m->d.map.k[b] = m->d.map.k[a]; m->d.map.v[b] = m->d.map.v[a]; b++; } m->d.map.n = b; map_rebuild(m); nc = m->d.map.cap; }
        if (m->d.map.n >= m->d.map.cap) { m->d.map.k = (Val *)xrealloc(m->d.map.k, sizeof(Val) * nc); m->d.map.v = (Val *)xrealloc(m->d.map.v, sizeof(Val) * nc); m->d.map.cap = nc; }
    }
    m->d.map.k[m->d.map.n] = k; m->d.map.v[m->d.map.n] = v; m->d.map.n++; m->d.map.live++;
    if (m->d.map.n * 2 + 2 > m->d.map.icap) map_rebuild(m);
    else { unsigned j = val_hash(k) & (m->d.map.icap - 1); while (m->d.map.idx[j]) j = (j + 1) & (m->d.map.icap - 1); m->d.map.idx[j] = m->d.map.n; }
}
static JObj *this_coll(Val t, int cls) { if (t.t != V_OBJ || t.u.o->cls != cls) THROW_TYPE("incompatible receiver"); return t.u.o; }
NATIVE(map_ctor) {
    JObj *m; int isset = J.magic;
    if (!J.is_new || thisv.t != V_OBJ) THROW_TYPE("Constructor requires 'new'");
    m = thisv.u.o; m->cls = isset ? C_SET : C_MAP;
    if (ARG(0).t != V_UNDEF && ARG(0).t != V_NULL) { JObj *a = iter_snapshot(ARG(0)); int i; for (i = 0; i < a->d.arr.len; i++) { if (isset) map_set(m, a->d.arr.v[i], UNDEF); else map_set(m, getv(a->d.arr.v[i], vnum(0)), getv(a->d.arr.v[i], vnum(1))); } }
    return thisv;
}
NATIVE(map_get) { JObj *m = this_coll(thisv, C_MAP); int i = map_find(m, ARG(0)); return i >= 0 ? m->d.map.v[i] : UNDEF; }
NATIVE(map_setm) { JObj *m = this_coll(thisv, C_MAP); map_set(m, ARG(0), ARG(1)); return thisv; }
NATIVE(set_add) { JObj *m = this_coll(thisv, C_SET); map_set(m, ARG(0), UNDEF); return thisv; }
NATIVE(coll_has) { JObj *m = (thisv.t == V_OBJ && (thisv.u.o->cls == C_MAP || thisv.u.o->cls == C_SET)) ? thisv.u.o : (THROW_TYPE("incompatible receiver"), (JObj *)0); return vbool(map_find(m, ARG(0)) >= 0); }
NATIVE(coll_delete) { JObj *m = thisv.u.o; int i; if (thisv.t != V_OBJ) THROW_TYPE("incompatible receiver"); i = map_find(m, ARG(0)); if (i < 0) return vbool(0); m->d.map.k[i].t = 255; m->d.map.live--; return vbool(1); }
NATIVE(coll_clear) { JObj *m = thisv.u.o; m->d.map.n = 0; m->d.map.live = 0; if (m->d.map.icap) memset(m->d.map.idx, 0, sizeof(int) * m->d.map.icap); return UNDEF; }
NATIVE(coll_size) { return vnum(thisv.t == V_OBJ ? thisv.u.o->d.map.live : 0); }
NATIVE(coll_foreach) {
    JObj *m = thisv.u.o; Val fn = ARG(0); int i;
    for (i = 0; i < m->d.map.n; i++) { Val a[3]; if (m->d.map.k[i].t == 255) continue; a[0] = m->cls == C_MAP ? m->d.map.v[i] : m->d.map.k[i]; a[1] = m->d.map.k[i]; a[2] = thisv; call_val(fn, ARG(1), 3, a); }
    return UNDEF;
}
NATIVE(coll_iter) {   /* magic 0 keys 1 values 2 entries */
    JObj *m = thisv.u.o, *r = js_newarr(); int i;
    for (i = 0; i < m->d.map.n; i++) { Val k, v; if (m->d.map.k[i].t == 255) continue; k = m->d.map.k[i]; v = m->cls == C_MAP ? m->d.map.v[i] : k;
        if (J.magic == 0) js_arr_push(r, k); else if (J.magic == 1) js_arr_push(r, v); else { JObj *p = js_newarr(); js_arr_push(p, k); js_arr_push(p, v); js_arr_push(r, vobj(p)); } }
    return vobj(r);
}

/* ---- JSON ---- */
static void json_quote(JStr **out, JStr *s) {
    char *b = (char *)xmalloc(s->len * 6 + 3); int n = 0, i; b[n++] = '"';
    for (i = 0; i < s->len; i++) { unsigned char c = (unsigned char)s->s[i];
        if (c == '"' || c == '\\') { b[n++] = '\\'; b[n++] = (char)c; } else if (c == '\n') { b[n++] = '\\'; b[n++] = 'n'; } else if (c == '\r') { b[n++] = '\\'; b[n++] = 'r'; } else if (c == '\t') { b[n++] = '\\'; b[n++] = 't'; }
        else if (c < 32) n += sprintf(b + n, "\\u%04x", c); else b[n++] = (char)c; }
    b[n++] = '"'; *out = str_concat(*out, js_newstr(b, n)); free(b);
}
static int json_str(JStr **out, Val v, int indent, int level, Val replacer, int depth) {
    if (depth > 100) THROW_TYPE("Converting circular structure to JSON");
    if (v.t == V_OBJ) { Val tj = getp(v, js_atom("toJSON")); if (js_isfn(tj)) v = call_val(tj, v, 0, NULL); }
    switch (v.t) {
        case V_UNDEF: return 0; case V_NULL: *out = str_concat(*out, js_atom("null")); return 1;
        case V_BOOL: *out = str_concat(*out, js_atom(v.u.b ? "true" : "false")); return 1;
        case V_NUM: *out = str_concat(*out, (v.u.n != v.u.n || isinf(v.u.n)) ? js_atom("null") : num_to_str(v.u.n)); return 1;
        case V_STR: json_quote(out, v.u.s); return 1;
        default: break;
    }
    if (js_isfn(v)) return 0;
    {   JObj *o = v.u.o; int i, first = 1; char pad[128] = "\n"; int pl = 1;
        if (indent > 0) { int k; for (k = 0; k < (level + 1) * indent && pl < 120; k++) pad[pl++] = ' '; pad[pl] = 0; }
        if (o->cls == C_ARR) {
            *out = str_concat(*out, js_atom("["));
            for (i = 0; i < o->d.arr.len; i++) {
                if (!first) *out = str_concat(*out, js_atom(","));
                first = 0; if (indent > 0) *out = str_concat(*out, cstr(pad));
                if (!json_str(out, o->d.arr.v[i], indent, level + 1, replacer, depth + 1)) *out = str_concat(*out, js_atom("null"));
            }
            if (indent > 0 && !first) { int k; char p2[128] = "\n"; int l2 = 1; for (k = 0; k < level * indent && l2 < 120; k++) p2[l2++] = ' '; p2[l2] = 0; *out = str_concat(*out, cstr(p2)); }
            *out = str_concat(*out, js_atom("]")); return 1;
        }
        if (o->cls == C_MAP || o->cls == C_SET) { *out = str_concat(*out, js_atom("{}")); return 1; }
        *out = str_concat(*out, js_atom("{"));
        for (i = 0; i < o->np; i++) {
            Prop *p = &o->p[i]; Val pv; JStr *save;
            if (p->key->s[0] == '%' || p->key->s[0] == '#') continue;
            pv = p->acc ? getp(v, p->key) : p->v; save = *out;
            if (!first) *out = str_concat(*out, js_atom(","));
            if (indent > 0) *out = str_concat(*out, cstr(pad));
            json_quote(out, p->key); *out = str_concat(*out, js_atom(indent > 0 ? ": " : ":"));
            if (!json_str(out, pv, indent, level + 1, replacer, depth + 1)) { *out = save; continue; }
            first = 0;
        }
        if (indent > 0 && !first) { int k; char p2[128] = "\n"; int l2 = 1; for (k = 0; k < level * indent && l2 < 120; k++) p2[l2++] = ' '; p2[l2] = 0; *out = str_concat(*out, cstr(p2)); }
        *out = str_concat(*out, js_atom("}")); return 1; }
}
NATIVE(json_stringify) { JStr *out = J.a_empty; int indent = 0; Val sp = ARG(2); if (sp.t == V_NUM) indent = (int)sp.u.n; if (indent > 10) indent = 10; if (!json_str(&out, ARG(0), indent, 0, ARG(1), 0)) return UNDEF; return vstr(out); }
typedef struct { const char *s; int p, n; } JP;
static void jp_ws(JP *j) { while (j->p < j->n && isspace((unsigned char)j->s[j->p])) j->p++; }
static Val jp_val(JP *j, int depth);
static Val jp_val(JP *j, int depth) {
    jp_ws(j);
    if (depth > 100 || j->p >= j->n) js_throw_error("SyntaxError", "Unexpected end of JSON input");
    { char c = j->s[j->p];
      if (c == '{') { JObj *o = js_newobj(); j->p++; jp_ws(j); if (j->s[j->p] == '}') { j->p++; return vobj(o); }
          for (;;) { Val k, v; jp_ws(j); if (j->s[j->p] != '"') js_throw_error("SyntaxError", "Unexpected token in JSON at position %d", j->p); k = jp_val(j, depth + 1); jp_ws(j); if (j->s[j->p] != ':') js_throw_error("SyntaxError", "Unexpected token in JSON at position %d", j->p); j->p++; v = jp_val(j, depth + 1); def_own(o, to_atom(k.u.s), v); jp_ws(j);
              if (j->s[j->p] == ',') { j->p++; continue; } if (j->s[j->p] == '}') { j->p++; break; } js_throw_error("SyntaxError", "Unexpected token in JSON at position %d", j->p); }
          return vobj(o); }
      if (c == '[') { JObj *a = js_newarr(); j->p++; jp_ws(j); if (j->s[j->p] == ']') { j->p++; return vobj(a); }
          for (;;) { js_arr_push(a, jp_val(j, depth + 1)); jp_ws(j); if (j->s[j->p] == ',') { j->p++; continue; } if (j->s[j->p] == ']') { j->p++; break; } js_throw_error("SyntaxError", "Unexpected token in JSON at position %d", j->p); }
          return vobj(a); }
      if (c == '"') { char *b = (char *)xmalloc(j->n - j->p + 4); int n = 0; Val r; j->p++;
          while (j->p < j->n && j->s[j->p] != '"') { if (j->s[j->p] == '\\') { int q = j->p + 1; const char *save = P.src; P.src = j->s; n += read_escape(&q, b + n); P.src = save; j->p = q; } else b[n++] = j->s[j->p++]; }
          if (j->p >= j->n) js_throw_error("SyntaxError", "Unterminated string in JSON"); j->p++; r = vstrn(b, n); free(b); return r; }
      if (!strncmp(j->s + j->p, "true", 4)) { j->p += 4; return vbool(1); } if (!strncmp(j->s + j->p, "false", 5)) { j->p += 5; return vbool(0); } if (!strncmp(j->s + j->p, "null", 4)) { j->p += 4; return NULLV; }
      if (c == '-' || isdigit((unsigned char)c)) { char *e; double d = strtod(j->s + j->p, &e); j->p = (int)(e - j->s); return vnum(d); } }
    js_throw_error("SyntaxError", "Unexpected token %c in JSON at position %d", j->s[j->p], j->p); return UNDEF;
}
NATIVE(json_parse) { JStr *s = js_tostr(ARG(0)); JP j; Val r; j.s = s->s; j.p = 0; j.n = s->len; r = jp_val(&j, 0); jp_ws(&j); if (j.p < j.n) js_throw_error("SyntaxError", "Unexpected token in JSON at position %d", j.p); return r; }

/* ---- Date ---- */
static double (*host_now_ms)(void);
static double now_epoch_ms(void) { return host_now_ms ? host_now_ms() + 1.7e12 : (double)time(NULL) * 1000.0; }
NATIVE(date_ctor) {
    double t = argc ? js_tonum(argv[0]) : now_epoch_ms();
    if (!J.is_new) { return js_str("Thu Jan 01 2026 00:00:00 GMT+0000"); }
    thisv.u.o->cls = C_DATE; thisv.u.o->d.num = t; return thisv;
}
NATIVE(date_now) { return vnum(floor(now_epoch_ms())); }
NATIVE(date_get) {
    double t; time_t tt; struct tm *tmv;
    if (thisv.t != V_OBJ || thisv.u.o->cls != C_DATE) THROW_TYPE("this is not a Date object");
    t = thisv.u.o->d.num; tt = (time_t)(t / 1000.0); tmv = gmtime(&tt); if (!tmv) return vnum(NAN);
    switch (J.magic) { case 0: return vnum(t); case 1: return vnum(tmv->tm_year + 1900); case 2: return vnum(tmv->tm_mon); case 3: return vnum(tmv->tm_mday); case 4: return vnum(tmv->tm_wday);
        case 5: return vnum(tmv->tm_hour); case 6: return vnum(tmv->tm_min); case 7: return vnum(tmv->tm_sec); case 8: return vnum(fmod(t, 1000.0)); }
    return UNDEF;
}

/* ---- console / globals ---- */
static void inspect(JStr **out, Val v, int depth, int top);
static void inspect(JStr **out, Val v, int depth, int top) {
    int i;
    if (v.t == V_STR) { if (top) *out = str_concat(*out, v.u.s); else { JStr *q = J.a_empty; json_quote(&q, v.u.s); *out = str_concat(*out, q); } return; }
    if (v.t != V_OBJ) { if (v.t == V_NUM && v.u.n == 0 && 1 / v.u.n < 0) *out = str_concat(*out, js_atom("-0")); else *out = str_concat(*out, js_tostr(v)); return; }
    if (js_isfn(v)) { Val nm = getp(v, J.a_name); *out = str_concat(*out, cstr(v.u.o->cls == C_FUN && (v.u.o->flags & OF_CLASSCTOR) ? "[class " : "[Function")); if (nm.t == V_STR && nm.u.s->len) { *out = str_concat(*out, js_atom(v.u.o->cls == C_FUN && (v.u.o->flags & OF_CLASSCTOR) ? "" : ": ")); *out = str_concat(*out, nm.u.s); } else if (!(v.u.o->cls == C_FUN && (v.u.o->flags & OF_CLASSCTOR))) *out = str_concat(*out, js_atom(" (anonymous)")); if (v.u.o->cls == C_FUN && (v.u.o->flags & OF_CLASSCTOR)) *out = str_concat(*out, js_atom("]")); else *out = str_concat(*out, js_atom("]")); return; }
    if (depth > 2) { *out = str_concat(*out, js_atom(is_arr(v) ? "[Array]" : "[Object]")); return; }
    if (is_arr(v)) { JObj *a = v.u.o; if (!a->d.arr.len) { *out = str_concat(*out, js_atom("[]")); return; } *out = str_concat(*out, js_atom("[ ")); for (i = 0; i < a->d.arr.len && i < 100; i++) { if (i) *out = str_concat(*out, js_atom(", ")); inspect(out, a->d.arr.v[i], depth + 1, 0); } if (a->d.arr.len > 100) *out = str_concat(*out, js_atom(", ...")); *out = str_concat(*out, js_atom(" ]")); return; }
    if (v.u.o->cls == C_MAP || v.u.o->cls == C_SET) { JObj *m = v.u.o; int first = 1; char hd[32]; snprintf(hd, sizeof hd, "%s(%d) { ", m->cls == C_MAP ? "Map" : "Set", m->d.map.live); *out = str_concat(*out, cstr(hd)); for (i = 0; i < m->d.map.n; i++) { if (m->d.map.k[i].t == 255) continue; if (!first) *out = str_concat(*out, js_atom(", ")); first = 0; inspect(out, m->d.map.k[i], depth + 1, 0); if (m->cls == C_MAP) { *out = str_concat(*out, js_atom(" => ")); inspect(out, m->d.map.v[i], depth + 1, 0); } } *out = str_concat(*out, js_atom(first ? "}" : " }")); return; }
    { JObj *o = v.u.o; Val msg = getp(v, J.a_message); int first = 1;
      if (msg.t == V_STR && instance_of(v, getp(vobj(J.global), js_atom("Error")))) { *out = str_concat(*out, js_tostr(getp(v, js_atom("stack")))); return; }
      *out = str_concat(*out, js_atom("{ "));
      for (i = 0; i < o->np; i++) { Prop *p = &o->p[i]; if (p->key->s[0] == '%') continue; if (!first) *out = str_concat(*out, js_atom(", ")); first = 0; *out = str_concat(*out, p->key); *out = str_concat(*out, js_atom(": ")); inspect(out, p->acc ? UNDEF : p->v, depth + 1, 0); }
      *out = str_concat(*out, js_atom(first ? "}" : " }")); if (first) { /* "{ }" -> "{}" */ JStr *s = *out; if (s->len >= 3 && !memcmp(s->s + s->len - 3, "{ }", 3)) { s->s[s->len - 2] = '}'; s->s[s->len - 1] = 0; s->len--; } } }
}
NATIVE(console_log) {
    JStr *out = J.a_empty; int i;
    for (i = 0; i < argc; i++) { if (i) out = str_concat(out, js_atom(" ")); inspect(&out, argv[i], 0, 1); }
    if (js_log) js_log(out->s); else { fputs(out->s, stdout); fputc('\n', stdout); }
    return UNDEF;
}
NATIVE(g_noop) { return UNDEF; }
NATIVE(g_string_fn) { return vstr(js_tostr(ARG(0))); }
NATIVE(sym_ctor) { return vstr(js_tostr(ARG(0))); }

static JObj *mkctor(const char *name, NativeFn f, int magic, JObj *proto) {
    JObj *c = js_newfn(name, f, magic);
    if (proto) { def_own(c, J.a_prototype, vobj(proto)); def_own(proto, J.a_constructor, vobj(c)); }
    def_own(J.global, js_atom(name), vobj(c));
    return c;
}
static void def_math(JObj *m, const char *n, int magic) { js_defn(m, n, math_fn, magic); }
void js_set_limits(long steps, int stack_bytes) { J.step_limit = steps; J.stack_limit = stack_bytes; }
void js_init(void *stack_base) {
    JObj *o, *c; int i;
    memset(&J, 0, sizeof J);
    J.stack_base = (char *)stack_base; J.stack_limit = 80 * 1024; J.step_limit = 3000000; J.gc_limit = 4 * 1024 * 1024;
    J.a_length = js_atom("length"); J.a_prototype = js_atom("prototype"); J.a_constructor = js_atom("constructor"); J.a_name = js_atom("name"); J.a_message = js_atom("message");
    J.a_this = js_atom("this"); J.a_arguments = js_atom("arguments"); J.a_fn = js_atom("%fn"); J.a_proto = js_atom("__proto__"); J.a_get = js_atom("get"); J.a_set = js_atom("set");
    J.a_empty = js_atom(""); J.a_undefined = js_atom("undefined"); J.a_toString = js_atom("toString"); J.a_valueOf = js_atom("valueOf"); J.a_next = js_atom("next"); J.a_done = js_atom("done"); J.a_value = js_atom("value");
    J.P_obj = js_newobj_p(NULL, C_OBJ); J.P_fun = js_newobj_p(J.P_obj, C_OBJ); J.P_arr = js_newobj_p(J.P_obj, C_OBJ); J.P_str = js_newobj_p(J.P_obj, C_OBJ); J.P_num = js_newobj_p(J.P_obj, C_OBJ);
    J.P_bool = js_newobj_p(J.P_obj, C_OBJ); J.P_err = js_newobj_p(J.P_obj, C_OBJ); J.P_map = js_newobj_p(J.P_obj, C_OBJ); J.P_set = js_newobj_p(J.P_obj, C_OBJ); J.P_date = js_newobj_p(J.P_obj, C_OBJ);
    J.global = js_newobj_p(J.P_obj, C_OBJ); js_global = J.global; J.genv = new_env(NULL); J.genv->gobj = J.global;
    def_own(J.global, js_atom("globalThis"), vobj(J.global)); def_own(J.global, js_atom("window"), vobj(J.global)); def_own(J.global, js_atom("self"), vobj(J.global));
    def_own(J.global, js_atom("undefined"), UNDEF); def_own(J.global, js_atom("NaN"), vnum(NAN)); def_own(J.global, js_atom("Infinity"), vnum(INFINITY));
    env_declare(J.genv, J.a_this, vobj(J.global));
    /* Object */
    c = mkctor("Object", obj_ctor, 0, J.P_obj);
    js_defn(c, "keys", obj_keys, 0); js_defn(c, "values", obj_keys, 1); js_defn(c, "entries", obj_keys, 2); js_defn(c, "assign", obj_assign, 0); js_defn(c, "create", obj_create, 0);
    js_defn(c, "getPrototypeOf", obj_getproto, 0); js_defn(c, "setPrototypeOf", obj_setproto, 0); js_defn(c, "freeze", obj_identity, 0); js_defn(c, "is", obj_is, 0); js_defn(c, "seal", obj_identity, 0);
    js_defn(c, "preventExtensions", obj_identity, 0); js_defn(c, "defineProperty", obj_defprop, 0); js_defn(c, "fromEntries", obj_fromentries, 0); js_defn(c, "hasOwn", obj_hasown, 1);
    js_defn(c, "getOwnPropertyNames", obj_keys, 0); js_defn(c, "isFrozen", g_noop, 0);
    js_defn(J.P_obj, "hasOwnProperty", obj_hasown, 0); js_defn(J.P_obj, "toString", obj_tostring, 0); js_defn(J.P_obj, "valueOf", obj_valueof, 0); js_defn(J.P_obj, "isPrototypeOf", obj_proto_isproto, 0);
    js_defn(J.P_obj, "toLocaleString", obj_tostring, 0);
    /* Function */
    c = mkctor("Function", fn_ctor, 0, J.P_fun);
    js_defn(J.P_fun, "call", fn_call, 0); js_defn(J.P_fun, "apply", fn_apply, 0); js_defn(J.P_fun, "bind", fn_bind, 0); js_defn(J.P_fun, "toString", fn_tostring, 0);
    /* Error types */
    c = mkctor("Error", err_ctor, 0, J.P_err); def_own(J.P_err, J.a_name, js_str("Error")); def_own(J.P_err, J.a_message, js_str("")); js_defn(J.P_err, "toString", err_tostring, 0);
    { static const char *et[] = {"TypeError", "RangeError", "SyntaxError", "ReferenceError", "EvalError", "URIError"};
      for (i = 0; i < 6; i++) { JObj *p = js_newobj_p(J.P_err, C_OBJ); JObj *ec = mkctor(et[i], err_ctor, 0, p); def_own(p, J.a_name, js_str(et[i])); ec->proto = c; } }
    /* Array */
    c = mkctor("Array", arr_ctor, 0, J.P_arr);
    js_defn(c, "isArray", arr_isarray, 0); js_defn(c, "from", arr_from, 0); js_defn(c, "of", arr_of, 0);
    o = J.P_arr;
    js_defn(o, "push", arr_push, 0); js_defn(o, "pop", arr_pop, 0); js_defn(o, "shift", arr_shift, 0); js_defn(o, "unshift", arr_unshift, 0); js_defn(o, "slice", arr_slice, 0);
    js_defn(o, "splice", arr_splice, 0); js_defn(o, "concat", arr_concat, 0); js_defn(o, "join", arr_join, 0); js_defn(o, "toString", arr_tostring, 0); js_defn(o, "reverse", arr_reverse, 0);
    js_defn(o, "indexOf", arr_indexof, 0); js_defn(o, "includes", arr_indexof, 1); js_defn(o, "lastIndexOf", arr_indexof, 2);
    js_defn(o, "forEach", arr_iter, 0); js_defn(o, "map", arr_iter, 1); js_defn(o, "filter", arr_iter, 2); js_defn(o, "some", arr_iter, 3); js_defn(o, "every", arr_iter, 4);
    js_defn(o, "find", arr_iter, 5); js_defn(o, "findIndex", arr_iter, 6); js_defn(o, "findLast", arr_iter, 7); js_defn(o, "findLastIndex", arr_iter, 8); js_defn(o, "flatMap", arr_iter, 9);
    js_defn(o, "reduce", arr_reduce, 0); js_defn(o, "reduceRight", arr_reduce, 1); js_defn(o, "fill", arr_fill, 0); js_defn(o, "at", arr_at, 0); js_defn(o, "flat", arr_flat, 0);
    js_defn(o, "sort", arr_sort, 0); js_defn(o, "keys", arr_keys, 0); js_defn(o, "values", arr_keys, 1); js_defn(o, "entries", arr_keys, 2);
    { static const char *ta[] = {"Uint8Array", "Int8Array", "Uint16Array", "Int16Array", "Uint32Array", "Int32Array", "Float32Array", "Float64Array", "Uint8ClampedArray"};
      for (i = 0; i < 9; i++) mkctor(ta[i], arr_ctor, 0, J.P_arr); }
    /* String */
    c = mkctor("String", str_ctor, 0, J.P_str); js_defn(c, "fromCharCode", str_fromcc, 0); js_defn(c, "fromCodePoint", str_fromcc, 0);
    o = J.P_str;
    js_defn(o, "charAt", str_charat, 0); js_defn(o, "charCodeAt", str_charat, 1); js_defn(o, "indexOf", str_indexof, 0); js_defn(o, "includes", str_indexof, 1); js_defn(o, "lastIndexOf", str_indexof, 2);
    js_defn(o, "startsWith", str_startswith, 0); js_defn(o, "endsWith", str_startswith, 1); js_defn(o, "slice", str_slice, 0); js_defn(o, "substring", str_slice, 1); js_defn(o, "substr", str_slice, 2);
    js_defn(o, "toLowerCase", str_case, 0); js_defn(o, "toUpperCase", str_case, 1); js_defn(o, "toLocaleLowerCase", str_case, 0); js_defn(o, "toLocaleUpperCase", str_case, 1);
    js_defn(o, "trim", str_trim, 0); js_defn(o, "trimStart", str_trim, 1); js_defn(o, "trimEnd", str_trim, 2); js_defn(o, "padStart", str_pad, 0); js_defn(o, "padEnd", str_pad, 1);
    js_defn(o, "repeat", str_repeat, 0); js_defn(o, "split", str_split, 0); js_defn(o, "replace", str_replace, 0); js_defn(o, "replaceAll", str_replace, 1); js_defn(o, "concat", str_concat_m, 0);
    js_defn(o, "localeCompare", str_localecmp, 0); js_defn(o, "at", str_at, 0); js_defn(o, "toString", str_tostring, 0); js_defn(o, "valueOf", str_tostring, 0); js_defn(o, "codePointAt", str_codepoint, 0);
    /* Number / Boolean */
    c = mkctor("Number", num_ctor, 0, J.P_num);
    js_defn(c, "isInteger", num_isint, 0); js_defn(c, "isFinite", num_isint, 1); js_defn(c, "isNaN", num_isint, 2); js_defn(c, "isSafeInteger", num_isint, 3);
    js_defn(c, "parseFloat", g_parsefloat, 0); js_defn(c, "parseInt", g_parseint, 0);
    js_setprop(c, "MAX_SAFE_INTEGER", vnum(9007199254740991.0)); js_setprop(c, "MIN_SAFE_INTEGER", vnum(-9007199254740991.0)); js_setprop(c, "EPSILON", vnum(2.220446049250313e-16));
    js_setprop(c, "MAX_VALUE", vnum(1.7976931348623157e308)); js_setprop(c, "MIN_VALUE", vnum(5e-324)); js_setprop(c, "POSITIVE_INFINITY", vnum(INFINITY)); js_setprop(c, "NEGATIVE_INFINITY", vnum(-INFINITY)); js_setprop(c, "NaN", vnum(NAN));
    js_defn(J.P_num, "toFixed", num_tofixed, 0); js_defn(J.P_num, "toString", num_tostring, 0); js_defn(J.P_num, "toPrecision", num_toprecision, 0); js_defn(J.P_num, "valueOf", obj_valueof, 0);
    js_defn(J.P_num, "toLocaleString", num_tostring, 0);
    mkctor("Boolean", bool_ctor, 0, J.P_bool);
    /* globals */
    js_defn(J.global, "parseInt", g_parseint, 0); js_defn(J.global, "parseFloat", g_parsefloat, 0); js_defn(J.global, "isNaN", g_isnan, 0); js_defn(J.global, "isFinite", g_isfinite, 0);
    mkctor("Symbol", sym_ctor, 0, NULL);
    /* Math */
    o = js_newobj(); def_own(J.global, js_atom("Math"), vobj(o));
    { static const char *mn[] = {"abs","floor","ceil","round","trunc","sign","sqrt","cbrt","pow","exp","log","log2","log10","sin","cos","tan","atan","asin","acos","atan2","random","max","min","hypot","imul","fround","sinh","cosh","tanh","clz32","log1p","expm1"};
      for (i = 0; i < 32; i++) def_math(o, mn[i], i); }
    js_setprop(o, "PI", vnum(3.141592653589793)); js_setprop(o, "E", vnum(2.718281828459045)); js_setprop(o, "LN2", vnum(0.6931471805599453)); js_setprop(o, "LN10", vnum(2.302585092994046));
    js_setprop(o, "SQRT2", vnum(1.4142135623730951)); js_setprop(o, "SQRT1_2", vnum(0.7071067811865476)); js_setprop(o, "LOG2E", vnum(1.4426950408889634)); js_setprop(o, "LOG10E", vnum(0.4342944819032518));
    /* JSON */
    o = js_newobj(); def_own(J.global, js_atom("JSON"), vobj(o)); js_defn(o, "stringify", json_stringify, 0); js_defn(o, "parse", json_parse, 0);
    /* Map / Set */
    mkctor("Map", map_ctor, 0, J.P_map); mkctor("Set", map_ctor, 1, J.P_set); mkctor("WeakMap", map_ctor, 0, J.P_map); mkctor("WeakSet", map_ctor, 1, J.P_set);
    js_defn(J.P_map, "get", map_get, 0); js_defn(J.P_map, "set", map_setm, 0); js_defn(J.P_set, "add", set_add, 0);
    { JObj *ps[2]; ps[0] = J.P_map; ps[1] = J.P_set;
      for (i = 0; i < 2; i++) { js_defn(ps[i], "has", coll_has, 0); js_defn(ps[i], "delete", coll_delete, 0); js_defn(ps[i], "clear", coll_clear, 0); js_defn(ps[i], "forEach", coll_foreach, 0);
          js_defn(ps[i], "keys", coll_iter, 0); js_defn(ps[i], "values", coll_iter, 1); js_defn(ps[i], "entries", coll_iter, 2);
          { JObj *g = js_newobj(); def_own(g, J.a_get, vobj(js_newfn("size", coll_size, 0))); { Prop *p = add_prop(ps[i], js_atom("size"), vobj(g)); p->acc = 1; } } } }
    /* Date */
    c = mkctor("Date", date_ctor, 0, J.P_date); js_defn(c, "now", date_now, 0);
    { static const char *dn[] = {"getTime","getFullYear","getMonth","getDate","getDay","getHours","getMinutes","getSeconds","getMilliseconds"}; for (i = 0; i < 9; i++) js_defn(J.P_date, dn[i], date_get, i); js_defn(J.P_date, "valueOf", date_get, 0); }
    /* console */
    o = js_newobj(); def_own(J.global, js_atom("console"), vobj(o));
    js_defn(o, "log", console_log, 0); js_defn(o, "info", console_log, 0); js_defn(o, "warn", console_log, 0); js_defn(o, "error", console_log, 0); js_defn(o, "debug", console_log, 0); js_defn(o, "assert", g_noop, 0);
}

/* ================= top-level run API ================= */
static int protected_run(void (*fn)(void *), void *arg, Val *result) {
    jmp_buf jb, *saved = J.jb; int depth = J.depth;
    J.jb = &jb; J.steps = 0;
    if (setjmp(jb) == 0) { fn(arg); J.jb = saved; return 0; }
    J.jb = saved; J.depth = depth; J.ctl = CTL_NONE; (void)result;
    { Val e = J.exc; JStr *s;
      if (e.t == V_OBJ) { Val st = getp(e, js_atom("stack")); s = st.t == V_STR ? st.u.s : js_tostr(getp(e, J.a_message)); } else s = js_tostr(e);
      snprintf(js_errmsg, sizeof js_errmsg, "%s", s->s); }
    return 1;
}
typedef struct { Node *prog; Val result; } RunCtx;
static void do_run(void *p) {
    RunCtx *c = (RunCtx *)p; Node *prog = c->prog, *h; int i; Env *e = J.genv;
    for (i = 0; i < prog->nvars; i++) if (!find_prop(J.global, prog->vars[i])) def_own(J.global, prog->vars[i], UNDEF);
    for (h = prog->hoist; h; h = h->b) env_declare(e, h->name, make_closure(h->a, e));
    J.ctl = CTL_NONE; c->result = UNDEF;
    { Node *s; for (s = prog->a; s; s = s->next) { if (s->t == N_EXPR) c->result = eval(s->a, e); else exec(s, e); if (J.ctl) break; } }
    J.ctl = CTL_NONE;
}
int js_eval(const char *src, int len, const char *name, Val *result) {
    Node *prog; RunCtx c; char *copy = (char *)xmalloc(len + 1);
    memcpy(copy, src, len); copy[len] = 0;
    prog = parse_program(copy, len, name);
    if (!prog) { snprintf(js_errmsg, sizeof js_errmsg, "%s: %s", name ? name : "script", P.err); return 1; }
    c.prog = prog; c.result = UNDEF;
    if (protected_run(do_run, &c, NULL)) return 1;
    if (result) *result = c.result;
    return 0;
}
typedef struct { Val f, t; int argc; Val *argv; Val r; } CallCtx;
static void do_call(void *p) { CallCtx *c = (CallCtx *)p; c->r = call_val(c->f, c->t, c->argc, c->argv); }
int js_call(Val f, Val thisv, int argc, Val *argv, Val *result) {
    CallCtx c; c.f = f; c.t = thisv; c.argc = argc; c.argv = argv; c.r = UNDEF;
    if (protected_run(do_call, &c, NULL)) return 1;
    if (result) *result = c.r;
    return 0;
}
