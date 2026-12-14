// Foundation / CoreFoundation / AppKit stand-ins for the Hades II Mach-O loader (milestone M1).
// Only what the game's start-up path needs; unknown selectors fall through to nil (logged by objc.c).
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <android/log.h>
#include "m0.h"
#include "objc.h"

#define UNUSED (void)_c

// ------------------------------------------------------------------ configuration
static char g_root[PATH_MAX];     // directory holding "Hades II.app"
static char g_home[PATH_MAX];     // fake $HOME (Library/Application Support lives here)
static int g_w = 1920, g_h = 1080;

// ------------------------------------------------------------------ classes
static Cls *C_str, *C_mstr, *C_num, *C_arr, *C_marr, *C_dict, *C_mdict, *C_url, *C_data, *C_bundle;

struct nsstr { Cls *isa; uint64_t flags; const char *s; long len; };     // == __NSCFConstantString layout
struct nsnum { Cls *isa; int kind; long long i; double d; };            // kind: 0 int, 1 double, 2 bool
struct nsarr { Cls *isa; long n, cap; id *v; };
struct nsdict { Cls *isa; long n, cap; id *k, *v; };
struct nsurl { Cls *isa; id path; };
struct nsdata { Cls *isa; char *b; long n; };
struct nsbundle { Cls *isa; id path; };

static int is_kind(id o, Cls *k) { for (Cls *c = m0_isa(o); c; c = c->super) if (c == k) return 1; return 0; }

// ------------------------------------------------------------------ strings
static char *u16to8(const uint16_t *u, long n, long *outlen) {
    char *o = malloc(n * 3 + 1), *p = o;
    for (long i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) { c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00); i++; }
        if (c < 0x80) *p++ = (char)c;
        else if (c < 0x800) { *p++ = (char)(0xc0 | c >> 6); *p++ = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { *p++ = (char)(0xe0 | c >> 12); *p++ = (char)(0x80 | ((c >> 6) & 63)); *p++ = (char)(0x80 | (c & 63)); }
        else { *p++ = (char)(0xf0 | c >> 18); *p++ = (char)(0x80 | ((c >> 12) & 63)); *p++ = (char)(0x80 | ((c >> 6) & 63)); *p++ = (char)(0x80 | (c & 63)); }
    }
    *p = 0; *outlen = p - o;
    return o;
}

const char *m0_cstr(id o) {
    if (!o) return NULL;
    if (!is_kind(o, C_str)) {
        if (is_kind(o, C_url)) return m0_cstr(((struct nsurl *)o)->path);
        return "";
    }
    struct nsstr *s = o;
    if ((s->flags & 0x10) && s->flags != 0x7c8 && (s->flags & 0xffff) == 0x7d0) {   // UTF-16 constant string
        long n; char *u = u16to8((const uint16_t *)s->s, s->len, &n);
        s->s = u; s->len = n; s->flags = 0x7c8;
    }
    return s->s ? s->s : "";
}
static long slen(id o) { m0_cstr(o); return o ? ((struct nsstr *)o)->len : 0; }

static id mkstr(Cls *c, char *owned, long n) {
    struct nsstr *s = m0_alloc(c);
    s->flags = 0x7c8; s->s = owned; s->len = n;
    return s;
}
id m0_str(const char *s) { if (!s) return NULL; return mkstr(C_str, strdup(s), (long)strlen(s)); }
id m0_str_nocopy(const char *s) { return mkstr(C_str, (char *)s, (long)strlen(s)); }
static id strn(const char *s, long n) { char *b = malloc(n + 1); memcpy(b, s, n); b[n] = 0; return mkstr(C_str, b, n); }
static void str_set(id self, const char *s, long n) {
    struct nsstr *p = self; char *b = malloc(n + 1); memcpy(b, s, n); b[n] = 0; p->flags = 0x7c8; p->s = b; p->len = n;
}

// printf-style formatting with Darwin variadic args (8-byte stack slots) and %@
static char *vformat(const char *fmt, const uint64_t *a) {
    size_t cap = 256, n = 0;
    char *out = malloc(cap);
    int ai = 0;
#define PUT(str, len) do { size_t _l = (len); while (n + _l + 1 > cap) { cap *= 2; out = realloc(out, cap); } memcpy(out + n, (str), _l); n += _l; } while (0)
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') { PUT(f, 1); continue; }
        const char *st = f++;
        char spec[64]; int sl = 0; spec[sl++] = '%';
        while (*f && strchr("-+ #0'", *f)) { if (*f != '\'') spec[sl++] = *f; f++; }
        if (*f == '*') { sl += snprintf(spec + sl, sizeof spec - sl, "%d", (int)a[ai++]); f++; }
        else while (isdigit((unsigned char)*f)) spec[sl++] = *f++;
        if (*f == '.') {
            spec[sl++] = *f++;
            if (*f == '*') { sl += snprintf(spec + sl, sizeof spec - sl, "%d", (int)a[ai++]); f++; }
            else while (isdigit((unsigned char)*f)) spec[sl++] = *f++;
        }
        int lng = 0;
        while (*f && strchr("hlqLzjt", *f)) { if (*f != 'h') lng = 1; f++; }
        char conv = *f, tmp[512];
        if (!conv) break;
        int k = 0;
        switch (conv) {
        case '%': PUT("%", 1); continue;
        case '@': { char b[128]; id o = (id)a[ai++]; const char *s = o && (is_kind(o, C_str)) ? m0_cstr(o) : m0_describe_obj(o, b, sizeof b);
                    if (o && !is_kind(o, C_str) && is_kind(o, C_num)) { struct nsnum *nn = o; if (nn->kind == 1) snprintf(b, sizeof b, "%g", nn->d); else snprintf(b, sizeof b, "%lld", nn->i); s = b; }
                    spec[sl++] = 's'; spec[sl] = 0; k = snprintf(tmp, sizeof tmp, spec, s); break; }
        case 'd': case 'i': spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
                  k = snprintf(tmp, sizeof tmp, spec, lng ? (long long)a[ai] : (long long)(int)a[ai]); ai++; break;
        case 'u': case 'o': case 'x': case 'X': spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
                  k = snprintf(tmp, sizeof tmp, spec, lng ? (unsigned long long)a[ai] : (unsigned long long)(unsigned)a[ai]); ai++; break;
        case 'c': case 'C': spec[sl++] = 'c'; spec[sl] = 0; k = snprintf(tmp, sizeof tmp, spec, (int)a[ai++]); break;
        case 's': spec[sl++] = 's'; spec[sl] = 0; k = snprintf(tmp, sizeof tmp, spec, a[ai] ? (const char *)a[ai] : "(null)"); ai++; break;
        case 'p': spec[sl++] = 'p'; spec[sl] = 0; k = snprintf(tmp, sizeof tmp, spec, (void *)a[ai++]); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                  double d; memcpy(&d, &a[ai++], 8); spec[sl++] = conv; spec[sl] = 0; k = snprintf(tmp, sizeof tmp, spec, d); break; }
        case 'n': ai++; continue;
        default: PUT(st, (size_t)(f - st + 1)); continue;
        }
        if (k > (int)sizeof tmp - 1) k = sizeof tmp - 1;
        if (k > 0) PUT(tmp, (size_t)k);
    }
    out[n] = 0;
    return out;
#undef PUT
}

void m0_nslog_c(id fmt, const uint64_t *a) {
    char *s = vformat(m0_cstr(fmt), a);
    fprintf(stderr, "NSLog: %s\n", s);
    __android_log_print(ANDROID_LOG_INFO, "HadesII", "%s", s);
    free(s);
}
id m0_str_withFormat_c(id self, SEL _c, id fmt, const uint64_t *a) {
    UNUSED; char *s = vformat(m0_cstr(fmt), a);
    return mkstr(is_kind(self, C_str) ? m0_isa(self) : (Cls *)self == C_mstr ? C_mstr : C_str, s, (long)strlen(s));
}
id m0_str_initWithFormat_c(id self, SEL _c, id fmt, const uint64_t *a) {
    UNUSED; char *s = vformat(m0_cstr(fmt), a);
    struct nsstr *p = self; p->flags = 0x7c8; p->s = s; p->len = (long)strlen(s);
    return self;
}
extern void d_str_withFormat(void), d_str_initWithFormat(void), d_NSLog(void);

static const char *s_UTF8String(id self, SEL _c) { UNUSED; return m0_cstr(self); }
static long s_length(id self, SEL _c) { UNUSED; return slen(self); }
static unsigned short s_charAt(id self, SEL _c, unsigned long i) { UNUSED; return (unsigned char)m0_cstr(self)[i]; }
static id s_self(id self, SEL _c) { UNUSED; return self; }
static id s_copy(id self, SEL _c) { UNUSED; return strn(m0_cstr(self), slen(self)); }
static id s_mcopy(id self, SEL _c) { UNUSED; const char *s = m0_cstr(self); id r = m0_alloc(C_mstr); str_set(r, s, slen(self)); return r; }
static id s_delLast(id self, SEL _c) {
    UNUSED; const char *s = m0_cstr(self); long n = slen(self);
    while (n > 1 && s[n - 1] == '/') n--;
    const char *sl = NULL; for (long i = 0; i < n; i++) if (s[i] == '/') sl = s + i;
    if (!sl) return m0_str("");
    long k = sl - s; if (k == 0) k = 1;
    return strn(s, k);
}
static id s_lastComp(id self, SEL _c) {
    UNUSED; const char *s = m0_cstr(self); long n = slen(self);
    while (n > 1 && s[n - 1] == '/') n--;
    long b = n; while (b > 0 && s[b - 1] != '/') b--;
    return strn(s + b, n - b);
}
static id s_appendComp(id self, SEL _c, id o) {
    UNUSED; const char *a = m0_cstr(self), *b = m0_cstr(o);
    size_t la = strlen(a); char *r = malloc(la + strlen(b) + 2);
    strcpy(r, a);
    if (la && a[la - 1] != '/' && *b) strcat(r, "/");
    strcat(r, *b == '/' && la ? b + 1 : b);
    return mkstr(C_str, r, (long)strlen(r));
}
static id s_append(id self, SEL _c, id o) {
    UNUSED; const char *a = m0_cstr(self), *b = o ? m0_cstr(o) : "";
    char *r = malloc(strlen(a) + strlen(b) + 1); strcpy(r, a); strcat(r, b);
    return mkstr(C_str, r, (long)strlen(r));
}
static id s_pathExt(id self, SEL _c) {
    UNUSED; const char *s = m0_cstr(self), *d = strrchr(s, '.'), *sl = strrchr(s, '/');
    return m0_str(d && (!sl || d > sl) ? d + 1 : "");
}
static id s_delExt(id self, SEL _c) {
    UNUSED; const char *s = m0_cstr(self), *d = strrchr(s, '.'), *sl = strrchr(s, '/');
    return d && (!sl || d > sl) ? strn(s, d - s) : s_copy(self, _c);
}
static long s_isEqStr(id self, SEL _c, id o) { UNUSED; return o && (o == self || (is_kind(o, C_str) && !strcmp(m0_cstr(self), m0_cstr(o)))); }
static unsigned long s_hash(id self, SEL _c) { UNUSED; unsigned long h = 5381; for (const char *s = m0_cstr(self); *s; s++) h = h * 33 + (unsigned char)*s; return h; }
static id s_split(id self, SEL _c, id sep) {
    UNUSED; const char *s = m0_cstr(self), *p = m0_cstr(sep); size_t lp = strlen(p);
    id a = m0_arr_new();
    for (;;) {
        const char *q = lp ? strstr(s, p) : NULL;
        if (!q) { m0_arr_add(a, m0_str(s)); break; }
        m0_arr_add(a, strn(s, q - s)); s = q + lp;
    }
    return a;
}
static long s_integerValue(id self, SEL _c) { UNUSED; return strtoll(m0_cstr(self), NULL, 10); }
static int s_intValue(id self, SEL _c) { UNUSED; return (int)strtol(m0_cstr(self), NULL, 10); }
static unsigned s_uintValue(id self, SEL _c) { UNUSED; return (unsigned)strtoul(m0_cstr(self), NULL, 10); }
static long s_boolValue(id self, SEL _c) { UNUSED; const char *s = m0_cstr(self); return *s == 'Y' || *s == 'y' || *s == 'T' || *s == 't' || (*s >= '1' && *s <= '9'); }
static double s_doubleValue(id self, SEL _c) { UNUSED; return strtod(m0_cstr(self), NULL); }
static float s_floatValue(id self, SEL _c) { UNUSED; return strtof(m0_cstr(self), NULL); }
static id s_lower(id self, SEL _c) { UNUSED; id r = s_copy(self, _c); for (char *p = (char *)m0_cstr(r); *p; p++) *p = (char)tolower((unsigned char)*p); return r; }
static id s_upper(id self, SEL _c) { UNUSED; id r = s_copy(self, _c); for (char *p = (char *)m0_cstr(r); *p; p++) *p = (char)toupper((unsigned char)*p); return r; }
static long s_contains(id self, SEL _c, id o) { UNUSED; return o && strstr(m0_cstr(self), m0_cstr(o)) != NULL; }
static long s_hasPrefix(id self, SEL _c, id o) { UNUSED; const char *p = m0_cstr(o); return o && !strncmp(m0_cstr(self), p, strlen(p)); }
static long s_hasSuffix(id self, SEL _c, id o) {
    UNUSED; const char *s = m0_cstr(self), *p = m0_cstr(o); size_t a = strlen(s), b = strlen(p);
    return o && a >= b && !strcmp(s + a - b, p);
}
static id s_tilde(id self, SEL _c) {
    UNUSED; const char *s = m0_cstr(self);
    if (s[0] != '~') return self;
    char b[PATH_MAX]; snprintf(b, sizeof b, "%s%s", g_home, s + 1); return m0_str(b);
}
static id s_replace(id self, SEL _c, id a, id b) {
    UNUSED; const char *s = m0_cstr(self), *p = m0_cstr(a), *r = b ? m0_cstr(b) : ""; size_t lp = strlen(p), lr = strlen(r);
    if (!lp) return s_copy(self, _c);
    size_t cap = strlen(s) + 1, n = 0; char *o = malloc(cap);
    while (*s) {
        if (!strncmp(s, p, lp)) { if (n + lr + 1 > cap) { cap = cap * 2 + lr; o = realloc(o, cap); } memcpy(o + n, r, lr); n += lr; s += lp; }
        else { if (n + 2 > cap) { cap *= 2; o = realloc(o, cap); } o[n++] = *s++; }
    }
    o[n] = 0; return mkstr(C_str, o, (long)n);
}
static id s_subFrom(id self, SEL _c, unsigned long i) { UNUSED; long n = slen(self); if ((long)i > n) i = n; return strn(m0_cstr(self) + i, n - i); }
static id s_subTo(id self, SEL _c, unsigned long i) { UNUSED; long n = slen(self); if ((long)i > n) i = n; return strn(m0_cstr(self), i); }
static id s_subRange(id self, SEL _c, NSRange r) { UNUSED; return strn(m0_cstr(self) + r.loc, r.len); }
static long s_compare(id self, SEL _c, id o) { UNUSED; int r = strcmp(m0_cstr(self), o ? m0_cstr(o) : ""); return r < 0 ? -1 : r > 0; }
static long s_icompare(id self, SEL _c, id o) { UNUSED; int r = strcasecmp(m0_cstr(self), o ? m0_cstr(o) : ""); return r < 0 ? -1 : r > 0; }
static long s_getCString(id self, SEL _c, char *buf, unsigned long max, unsigned long enc) {
    UNUSED; (void)enc; long n = slen(self); if (n + 1 > (long)max) return 0; memcpy(buf, m0_cstr(self), n + 1); return 1;
}
static id s_initUTF8(id self, SEL _c, const char *s) { UNUSED; if (!s) return NULL; str_set(self, s, (long)strlen(s)); return self; }
static id s_initCStrEnc(id self, SEL _c, const char *s, unsigned long e) { (void)e; return s_initUTF8(self, _c, s); }
static id s_initStr(id self, SEL _c, id o) { UNUSED; str_set(self, m0_cstr(o), slen(o)); return self; }
static id s_initBytes(id self, SEL _c, const char *b, unsigned long n, unsigned long e) { UNUSED; (void)e; str_set(self, b, (long)n); return self; }
static id s_initData(id self, SEL _c, id d, unsigned long e) { UNUSED; (void)e; struct nsdata *p = d; str_set(self, p ? p->b : "", p ? p->n : 0); return self; }
static id s_cls_utf8(Cls *self, SEL _c, const char *s) { UNUSED; return s ? mkstr(self == C_mstr ? C_mstr : C_str, strdup(s), (long)strlen(s)) : NULL; }
static id s_cls_cstrEnc(Cls *self, SEL _c, const char *s, unsigned long e) { (void)e; return s_cls_utf8(self, _c, s); }
static id s_cls_str(Cls *self, SEL _c, id o) { return s_cls_utf8(self, _c, o ? m0_cstr(o) : ""); }
static id s_cls_empty(Cls *self, SEL _c) { return s_cls_utf8(self, _c, ""); }
static long s_isAbs(id self, SEL _c) { UNUSED; return m0_cstr(self)[0] == '/'; }
static id s_trim(id self, SEL _c, id set) {
    UNUSED; (void)set; const char *s = m0_cstr(self); long n = slen(self), b = 0;
    while (b < n && isspace((unsigned char)s[b])) b++;
    while (n > b && isspace((unsigned char)s[n - 1])) n--;
    return strn(s + b, n - b);
}
static id s_pathComps(id self, SEL _c) {
    UNUSED; id a = m0_arr_new(); const char *s = m0_cstr(self);
    if (*s == '/') m0_arr_add(a, m0_str("/"));
    char *d = strdup(s), *save = NULL;
    for (char *t = strtok_r(d, "/", &save); t; t = strtok_r(NULL, "/", &save)) m0_arr_add(a, m0_str(t));
    return a;
}
static id s_dataUsing(id self, SEL _c, unsigned long e) {
    UNUSED; (void)e; struct nsdata *d = m0_alloc(C_data); d->n = slen(self); d->b = malloc(d->n + 1); memcpy(d->b, m0_cstr(self), d->n + 1); return d;
}
static void ms_appendString(id self, SEL _c, id o) { UNUSED; id r = s_append(self, _c, o); struct nsstr *p = self, *q = r; p->s = q->s; p->len = q->len; }
static void ms_setString(id self, SEL _c, id o) { UNUSED; str_set(self, m0_cstr(o), slen(o)); }

// ------------------------------------------------------------------ numbers
static id mknum(int kind, long long i, double d) { struct nsnum *n = m0_alloc(C_num); n->kind = kind; n->i = i; n->d = d; return n; }
id m0_num_i(long long v) { return mknum(0, v, (double)v); }
static id n_withBool(Cls *s, SEL _c, long b) { (void)s; UNUSED; return mknum(2, !!(b & 0xff), !!(b & 0xff)); }
static id n_withInt(Cls *s, SEL _c, int v) { (void)s; UNUSED; return mknum(0, v, v); }
static id n_withUInt(Cls *s, SEL _c, unsigned v) { (void)s; UNUSED; return mknum(0, v, v); }
static id n_withLong(Cls *s, SEL _c, long long v) { (void)s; UNUSED; return mknum(0, v, (double)v); }
static id n_withFloat(Cls *s, SEL _c, float v) { (void)s; UNUSED; return mknum(1, (long long)v, v); }
static id n_withDouble(Cls *s, SEL _c, double v) { (void)s; UNUSED; return mknum(1, (long long)v, v); }
static long long n_i(id self, SEL _c) { UNUSED; struct nsnum *n = self; return n->kind == 1 ? (long long)n->d : n->i; }
static int n_int(id self, SEL _c) { return (int)n_i(self, _c); }
static long n_bool(id self, SEL _c) { return n_i(self, _c) != 0; }
static double n_double(id self, SEL _c) { UNUSED; struct nsnum *n = self; return n->kind == 1 ? n->d : (double)n->i; }
static float n_float(id self, SEL _c) { return (float)n_double(self, _c); }
static id n_string(id self, SEL _c) {
    UNUSED; struct nsnum *n = self; char b[64];
    if (n->kind == 1) snprintf(b, sizeof b, "%g", n->d); else snprintf(b, sizeof b, "%lld", n->i);
    return m0_str(b);
}
static long n_isEq(id self, SEL _c, id o) { UNUSED; return o && is_kind(o, C_num) && n_double(self, _c) == n_double(o, _c); }

// ------------------------------------------------------------------ arrays
id m0_arr_new(void) { return m0_alloc(C_marr); }
void m0_arr_add(id a, id o) {
    struct nsarr *p = a;
    if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 8; p->v = realloc(p->v, p->cap * sizeof(id)); }
    p->v[p->n++] = o;
}
static unsigned long g_mut;
static long a_count(id self, SEL _c) { UNUSED; return ((struct nsarr *)self)->n; }
static id a_at(id self, SEL _c, unsigned long i) {
    UNUSED; struct nsarr *p = self;
    if ((long)i >= p->n) { fprintf(stderr, "m0: NSArray index %lu beyond %ld\n", i, p->n); return NULL; }
    return p->v[i];
}
static id a_first(id self, SEL _c) { UNUSED; struct nsarr *p = self; return p->n ? p->v[0] : NULL; }
static id a_last(id self, SEL _c) { UNUSED; struct nsarr *p = self; return p->n ? p->v[p->n - 1] : NULL; }
static void a_add(id self, SEL _c, id o) { UNUSED; m0_arr_add(self, o); }
static void a_removeAll(id self, SEL _c) { UNUSED; ((struct nsarr *)self)->n = 0; }
static id a_cls_array(Cls *s, SEL _c) { UNUSED; return m0_alloc(s == C_arr ? C_marr : s); }
static id a_cls_withObj(Cls *s, SEL _c, id o) { id a = a_cls_array(s, _c); m0_arr_add(a, o); return a; }
static id a_cls_withObjsCount(Cls *s, SEL _c, id *v, unsigned long n) { id a = a_cls_array(s, _c); for (unsigned long i = 0; i < n; i++) m0_arr_add(a, v[i]); return a; }
id m0_arr_arrayWithObjects_c(Cls *s, SEL _c, id first, const uint64_t *rest) {
    id a = a_cls_array(s, _c);
    if (first) { m0_arr_add(a, first); for (int i = 0; rest[i]; i++) m0_arr_add(a, (id)rest[i]); }
    return a;
}
extern void d_arr_arrayWithObjects(void);
static id a_byAdding(id self, SEL _c, id o) {
    UNUSED; struct nsarr *p = self, *q = o; id a = m0_arr_new();
    for (long i = 0; i < p->n; i++) m0_arr_add(a, p->v[i]);
    for (long i = 0; q && i < q->n; i++) m0_arr_add(a, q->v[i]);
    return a;
}
static id a_copy(id self, SEL _c) { return a_byAdding(self, _c, NULL); }
struct fastenum { unsigned long state; id *items; unsigned long *mut; unsigned long extra[5]; };
static unsigned long a_enum(id self, SEL _c, struct fastenum *st, id *buf, unsigned long len) {
    UNUSED; (void)buf; (void)len; struct nsarr *p = self;
    if (st->state) return 0;
    st->state = 1; st->items = p->v; st->mut = &g_mut;
    return (unsigned long)p->n;
}
static long a_containsObject(id self, SEL _c, id o) {
    struct nsarr *p = self;
    for (long i = 0; i < p->n; i++) if (p->v[i] == o || MSG(long, p->v[i], "isEqual:", o)) return 1;
    UNUSED; return 0;
}
static id a_sortedUsingComparator(id self, SEL _c, void *block) {
    UNUSED; struct nsarr *p = self; id a = a_copy(self, _c); struct nsarr *q = a;
    long (*inv)(void *, id, id) = *(void **)((char *)block + 16);
    for (long i = 1; i < q->n; i++) for (long j = i; j > 0 && inv(block, q->v[j - 1], q->v[j]) > 0; j--) { id t = q->v[j]; q->v[j] = q->v[j - 1]; q->v[j - 1] = t; }
    (void)p; return a;
}

// ------------------------------------------------------------------ dictionaries
static int obj_eq(id a, id b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (is_kind(a, C_str) && is_kind(b, C_str)) return !strcmp(m0_cstr(a), m0_cstr(b));
    if (is_kind(a, C_num) && is_kind(b, C_num)) return n_double(a, NULL) == n_double(b, NULL);
    return 0;
}
id m0_dict_new(void) { return m0_alloc(C_mdict); }
void m0_dict_set(id d, id k, id v) {
    struct nsdict *p = d;
    for (long i = 0; i < p->n; i++) if (obj_eq(p->k[i], k)) { p->v[i] = v; return; }
    if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 8; p->k = realloc(p->k, p->cap * sizeof(id)); p->v = realloc(p->v, p->cap * sizeof(id)); }
    p->k[p->n] = k; p->v[p->n++] = v;
}
id m0_dict_get(id d, id k) {
    struct nsdict *p = d;
    if (!p) return NULL;
    for (long i = 0; i < p->n; i++) if (obj_eq(p->k[i], k)) return p->v[i];
    return NULL;
}
static id d_objForKey(id self, SEL _c, id k) { UNUSED; return m0_dict_get(self, k); }
static void d_setObjForKey(id self, SEL _c, id v, id k) { UNUSED; m0_dict_set(self, k, v); }
static long d_count(id self, SEL _c) { UNUSED; return ((struct nsdict *)self)->n; }
static id d_allKeys(id self, SEL _c) { UNUSED; struct nsdict *p = self; id a = m0_arr_new(); for (long i = 0; i < p->n; i++) m0_arr_add(a, p->k[i]); return a; }
static id d_allValues(id self, SEL _c) { UNUSED; struct nsdict *p = self; id a = m0_arr_new(); for (long i = 0; i < p->n; i++) m0_arr_add(a, p->v[i]); return a; }
static unsigned long d_enum(id self, SEL _c, struct fastenum *st, id *buf, unsigned long len) {
    UNUSED; (void)buf; (void)len; struct nsdict *p = self;
    if (st->state) return 0;
    st->state = 1; st->items = p->k; st->mut = &g_mut; return (unsigned long)p->n;
}
id m0_dict_initWithObjectsAndKeys_c(id self, SEL _c, id first, const uint64_t *rest) {
    UNUSED;
    if (!first) return self;
    m0_dict_set(self, (id)rest[0], first);
    for (int i = 1; rest[i] && rest[i + 1]; i += 2) m0_dict_set(self, (id)rest[i + 1], (id)rest[i]);
    return self;
}
extern void d_dict_initWithObjectsAndKeys(void);
static id d_cls_dict(Cls *s, SEL _c) { UNUSED; return m0_alloc(s == C_dict ? C_mdict : s); }
static id d_cls_withObjsKeysCount(Cls *s, SEL _c, id *v, id *k, unsigned long n) {
    id d = d_cls_dict(s, _c); for (unsigned long i = 0; i < n; i++) m0_dict_set(d, k[i], v[i]); return d;
}
static id d_cls_withObjForKey(Cls *s, SEL _c, id v, id k) { id d = d_cls_dict(s, _c); m0_dict_set(d, k, v); return d; }
static id d_initWithDict(id self, SEL _c, id o) { UNUSED; struct nsdict *p = o; for (long i = 0; p && i < p->n; i++) m0_dict_set(self, p->k[i], p->v[i]); return self; }
static id d_copy(id self, SEL _c) { return d_initWithDict(m0_dict_new(), _c, self); }

// ------------------------------------------------------------------ data
static long long g_data_bytes, g_data_file_bytes;
long long m0_found_data_bytes(void) { return g_data_bytes + g_data_file_bytes; }
static id data_mk(const void *b, long n) { g_data_bytes += n; struct nsdata *d = m0_alloc(C_data); d->b = malloc(n + 1); if (n) memcpy(d->b, b, n); d->b[n] = 0; d->n = n; return d; }
static id data_file(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    struct nsdata *d = m0_alloc(C_data); d->b = malloc(n + 1); d->n = (long)fread(d->b, 1, n, f); d->b[d->n] = 0; fclose(f);
    g_data_file_bytes += n;
    if (n >= (4 << 20)) fprintf(stderr, "m0: NSData file %s: %ld MB (file data total %lld MB)\n", path, n >> 20, g_data_file_bytes >> 20);
    return d;
}
static id dt_withBytes(Cls *s, SEL _c, const void *b, unsigned long n) { (void)s; UNUSED; return data_mk(b, (long)n); }
static id dt_withFile(Cls *s, SEL _c, id p) { (void)s; UNUSED; return data_file(m0_cstr(p)); }
static id dt_initWithFile(id self, SEL _c, id p) { UNUSED; (void)self; return data_file(m0_cstr(p)); }
static const void *dt_bytes(id self, SEL _c) { UNUSED; return ((struct nsdata *)self)->b; }
static long dt_length(id self, SEL _c) { UNUSED; return ((struct nsdata *)self)->n; }

// ------------------------------------------------------------------ URL
static id url_mk(id path) { struct nsurl *u = m0_alloc(C_url); u->path = path; return u; }
static id u_fileURL(Cls *s, SEL _c, id p) { (void)s; UNUSED; return p ? url_mk(p) : NULL; }
static id u_withString(Cls *s, SEL _c, id p) {
    (void)s; UNUSED; if (!p) return NULL; const char *c = m0_cstr(p);
    return url_mk(!strncmp(c, "file://", 7) ? m0_str(c + 7) : p);
}
static id u_path(id self, SEL _c) { UNUSED; return ((struct nsurl *)self)->path; }
static id u_abs(id self, SEL _c) { UNUSED; char b[PATH_MAX]; snprintf(b, sizeof b, "file://%s", m0_cstr(((struct nsurl *)self)->path)); return m0_str(b); }
static const char *u_fsrep(id self, SEL _c) { UNUSED; return m0_cstr(((struct nsurl *)self)->path); }
static id u_appendComp(id self, SEL _c, id c) { return url_mk(s_appendComp(((struct nsurl *)self)->path, _c, c)); }
static id u_lastComp(id self, SEL _c) { return s_lastComp(((struct nsurl *)self)->path, _c); }
static id u_delLast(id self, SEL _c) { return url_mk(s_delLast(((struct nsurl *)self)->path, _c)); }
static long u_isFile(id self, SEL _c) { UNUSED; (void)self; return 1; }

// ------------------------------------------------------------------ bundle
static id g_main_bundle, g_info;
static id b_main(Cls *s, SEL _c) { (void)s; UNUSED; return g_main_bundle; }
static id b_path(id self, SEL _c) { UNUSED; return ((struct nsbundle *)self)->path; }
static id b_resPath(id self, SEL _c) { return s_appendComp(b_path(self, _c), _c, m0_str("Contents/Resources")); }
static id b_resURL(id self, SEL _c) { return url_mk(b_resPath(self, _c)); }
static id b_bundleURL(id self, SEL _c) { return url_mk(b_path(self, _c)); }
static id b_exePath(id self, SEL _c) { return s_appendComp(b_path(self, _c), _c, m0_str("Contents/MacOS/Hades II")); }
static id b_info(id self, SEL _c) { UNUSED; (void)self; return g_info; }
static id b_infoKey(id self, SEL _c, id k) { UNUSED; (void)self; return m0_dict_get(g_info, k); }
static id b_ident(id self, SEL _c) { UNUSED; (void)self; return m0_str("com.supergiantgames.macos.hades2"); }
static id b_pathForRes(id self, SEL _c, id name, id type) {
    char b[PATH_MAX]; const char *t = type ? m0_cstr(type) : "";
    snprintf(b, sizeof b, "%s/%s%s%s", m0_cstr(b_resPath(self, _c)), m0_cstr(name), *t ? "." : "", t);
    struct stat st; return stat(b, &st) ? NULL : m0_str(b);
}
static id b_urlForRes(id self, SEL _c, id name, id ext) { id p = b_pathForRes(self, _c, name, ext); return p ? url_mk(p) : NULL; }

// ------------------------------------------------------------------ singletons with trivial behaviour
static id singleton(Cls *c) {
    static struct { Cls *c; id o; } t[32]; static int n;
    for (int i = 0; i < n; i++) if (t[i].c == c) return t[i].o;
    id o = m0_alloc(c); if (n < 32) { t[n].c = c; t[n].o = o; n++; }
    return o;
}
static id sg_shared(Cls *s, SEL _c) { UNUSED; return singleton(s); }

// NSProcessInfo
struct osver { long major, minor, patch; };
static long pi_atLeast(id self, SEL _c, struct osver *v) { UNUSED; (void)self; (void)v; return 1; }
static struct osver pi_osver(id self, SEL _c) { UNUSED; (void)self; struct osver v = { 15, 0, 0 }; return v; }
static id pi_osverStr(id self, SEL _c) { UNUSED; (void)self; return m0_str("Version 15.0 (Build 24A335)"); }
static id pi_begin(id self, SEL _c, unsigned long opt, id reason) { UNUSED; (void)opt; (void)reason; return m0_alloc(m0_objc_class("NSObject")); (void)self; }
static unsigned long pi_ncpu(id self, SEL _c) { UNUSED; (void)self; return 8; }
static unsigned long long pi_mem(id self, SEL _c) { UNUSED; (void)self; return 8ull << 30; }
static id pi_args(id self, SEL _c) { UNUSED; (void)self; id a = m0_arr_new(); m0_arr_add(a, m0_str("Hades II")); return a; }
static id pi_env(id self, SEL _c) { UNUSED; (void)self; return m0_dict_new(); }
static id pi_name(id self, SEL _c) { UNUSED; (void)self; return m0_str("Hades II"); }
static double pi_uptime(id self, SEL _c) { UNUSED; (void)self; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static id pi_hostName(id self, SEL _c) { UNUSED; (void)self; return m0_str("retroid"); }

// NSUserDefaults (in-memory)
static id g_defaults;
static id ud_obj(id self, SEL _c, id k) { UNUSED; (void)self; return m0_dict_get(g_defaults, k); }
static long ud_bool(id self, SEL _c, id k) { id v = ud_obj(self, _c, k); return v ? MSG(long, v, "boolValue") : 0; }
static long ud_int(id self, SEL _c, id k) { id v = ud_obj(self, _c, k); return v ? MSG(long, v, "integerValue") : 0; }
static void ud_set(id self, SEL _c, id v, id k) { UNUSED; (void)self; m0_dict_set(g_defaults, k, v); }
static void ud_setBool(id self, SEL _c, long v, id k) { UNUSED; (void)self; m0_dict_set(g_defaults, k, mknum(2, v & 0xff, v & 0xff)); }
static void ud_register(id self, SEL _c, id d) {
    UNUSED; (void)self; struct nsdict *p = d;
    for (long i = 0; p && i < p->n; i++) if (!m0_dict_get(g_defaults, p->k[i])) m0_dict_set(g_defaults, p->k[i], p->v[i]);
}
static long ud_sync(id self, SEL _c) { UNUSED; (void)self; return 1; }

// NSNotificationCenter: remembers observers, never posts system notifications for now.
static void nc_add(id self, SEL _c, id obs, SEL s, id name, id obj) {
    UNUSED; (void)self; (void)obj; fprintf(stderr, "m0: observer %s for %s\n", s, name ? m0_cstr(name) : "(all)"); (void)obs;
}
static id nc_addBlock(id self, SEL _c, id name, id obj, id q, void *blk) { UNUSED; (void)self; (void)name; (void)obj; (void)q; (void)blk; return m0_alloc(m0_objc_class("NSObject")); }

// NSFileManager
static long fm_exists(id self, SEL _c, id p) { UNUSED; (void)self; struct stat st; return p && !stat(m0_cstr(p), &st); }
static long fm_existsDir(id self, SEL _c, id p, signed char *dir) {
    UNUSED; (void)self; struct stat st; if (!p || stat(m0_cstr(p), &st)) { if (dir) *dir = 0; return 0; }
    if (dir) *dir = S_ISDIR(st.st_mode); return 1;
}
static int mkdirs(const char *p) {
    char b[PATH_MAX]; snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(b, 0777); *s = '/'; }
    return mkdir(b, 0777) == 0 || errno == EEXIST;
}
static long fm_mkdir(id self, SEL _c, id p, long inter, id attrs, id *err) { UNUSED; (void)self; (void)inter; (void)attrs; if (err) *err = NULL; return mkdirs(m0_cstr(p)); }
static long fm_mkdirURL(id self, SEL _c, id u, long inter, id attrs, id *err) { return fm_mkdir(self, _c, ((struct nsurl *)u)->path, inter, attrs, err); }
static long fm_remove(id self, SEL _c, id p, id *err) { UNUSED; (void)self; if (err) *err = NULL; return remove(m0_cstr(p)) == 0; }
static long fm_move(id self, SEL _c, id a, id b, id *err) { UNUSED; (void)self; if (err) *err = NULL; return rename(m0_cstr(a), m0_cstr(b)) == 0; }
static long fm_copy(id self, SEL _c, id a, id b, id *err) {
    UNUSED; (void)self; if (err) *err = NULL;
    FILE *i = fopen(m0_cstr(a), "rb"); if (!i) return 0;
    FILE *o = fopen(m0_cstr(b), "wb"); if (!o) { fclose(i); return 0; }
    char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, i))) fwrite(buf, 1, n, o);
    fclose(i); fclose(o); return 1;
}
static id fm_contents(id self, SEL _c, id p) { UNUSED; (void)self; return data_file(m0_cstr(p)); }
static id fm_dirContents(id self, SEL _c, id p, id *err) {
    UNUSED; (void)self; if (err) *err = NULL; DIR *d = opendir(m0_cstr(p)); if (!d) return NULL;
    id a = m0_arr_new(); struct dirent *e;
    while ((e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) m0_arr_add(a, m0_str(e->d_name));
    closedir(d); return a;
}
static id fm_dirURL(id self, SEL _c, id u, id keys, unsigned long opt, id *err) {
    (void)keys; (void)opt; struct nsurl *pu = u; id names = fm_dirContents(self, _c, pu->path, err); if (!names) return NULL;
    struct nsarr *n = names; id a = m0_arr_new();
    for (long i = 0; i < n->n; i++) m0_arr_add(a, url_mk(s_appendComp(pu->path, _c, n->v[i])));
    return a;
}
// enumeratorAtURL: returned as an NSArray of NSURLs (the game only fast-enumerates it). Options: 1 skip descendants, 4 skip hidden.
static void fm_walk(id a, id dir, unsigned long opt, SEL _c, int depth) {
    DIR *d = opendir(m0_cstr(dir)); if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if ((opt & 4) && e->d_name[0] == '.') continue;
        id full = s_appendComp(dir, _c, m0_str(e->d_name));
        m0_arr_add(a, url_mk(full));
        struct stat st;
        if (!(opt & 1) && depth < 32 && !stat(m0_cstr(full), &st) && S_ISDIR(st.st_mode)) fm_walk(a, full, opt, _c, depth + 1);
    }
    closedir(d);
}
static id fm_enumURL(id self, SEL _c, id u, id keys, unsigned long opt, void *handler) {
    (void)self; (void)keys; (void)handler; struct nsurl *pu = u; if (!pu) return NULL;
    id a = m0_arr_new(); fm_walk(a, pu->path, opt, _c, 0); return a;
}
static id a_objectEnumerator(id self, SEL _c) { UNUSED; return self; }   // fast enumeration works on the array itself
static id fm_cwd(id self, SEL _c) { UNUSED; (void)self; char b[PATH_MAX]; return m0_str(getcwd(b, sizeof b) ? b : "/"); }
static id fm_urls(id self, SEL _c, unsigned long dir, unsigned long dom);

// NSLocale
static id lc_current(Cls *s, SEL _c) { return sg_shared(s, _c); }
static id lc_ident(id self, SEL _c) { UNUSED; (void)self; return m0_str("en"); }   // the game names text folders by bare language code
static id lc_lang(id self, SEL _c) { UNUSED; (void)self; return m0_str("en"); }
static id lc_region(id self, SEL _c) { UNUSED; (void)self; return m0_str("US"); }
static id lc_objForKey(id self, SEL _c, id k) { UNUSED; (void)self; const char *s = m0_cstr(k); return m0_str(strstr(s, "Country") ? "US" : "en"); }
static id lc_preferred(Cls *s, SEL _c) { UNUSED; (void)s; id a = m0_arr_new(); m0_arr_add(a, m0_str("en-US")); return a; }

// NSThread
extern long m0_main_tid;   // the thread that runs the game's main() (not the process's first thread inside an app)
static long th_isMain(Cls *s, SEL _c) { UNUSED; (void)s; return syscall(SYS_gettid) == (m0_main_tid ? m0_main_tid : getpid()); }

// NSDate
struct nsdate { Cls *isa; double t; };
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static id dt_mk(double t) { struct nsdate *d = m0_alloc(m0_objc_class("NSDate")); d->t = t; return d; }
static id date_now(Cls *s, SEL _c) { UNUSED; (void)s; return dt_mk(now_s()); }
static id date_past(Cls *s, SEL _c) { UNUSED; (void)s; return dt_mk(-63113904000.0); }
static id date_future(Cls *s, SEL _c) { UNUSED; (void)s; return dt_mk(63113904000.0); }
static double date_since1970(id self, SEL _c) { UNUSED; return ((struct nsdate *)self)->t; }
static double date_sinceNow(id self, SEL _c) { UNUSED; return ((struct nsdate *)self)->t - now_s(); }

// ------------------------------------------------------------------ AppKit shells
static id g_NSApp;
struct uiext { void *bag; NSRect frame; NSRect content; unsigned long style; };
static struct uiext *ux(id o) { struct objhdr *h = HDR(o); if (!h->ext) h->ext = calloc(1, 256); return h->ext; }

static id app_shared(Cls *s, SEL _c) {
    UNUSED;
    if (!g_NSApp) { g_NSApp = m0_alloc(s); fprintf(stderr, "m0: NSApp is a %s\n", m0_cls_name(s)); }
    return g_NSApp;
}
static id app_nextEvent(id self, SEL _c, unsigned long long mask, id until, id mode, long dq) { UNUSED; (void)self; (void)mask; (void)until; (void)mode; (void)dq; return NULL; }
static void app_terminate(id self, SEL _c, id sender) { UNUSED; (void)self; (void)sender; fprintf(stderr, "m0: -[NSApplication terminate:]\n"); exit(0); }
static long app_yes(id self, SEL _c) { UNUSED; (void)self; return 1; }
static long app_yes1(id self, SEL _c, long a) { UNUSED; (void)self; (void)a; return 1; }
static id app_windows(id self, SEL _c) { UNUSED; (void)self; return m0_arr_new(); }

static NSRect screen_rect(void) { NSRect r = { 0, 0, g_w, g_h }; return r; }
static id scr_main(Cls *s, SEL _c) { return sg_shared(s, _c); }
// cached: the game asks every frame (getNSScreenFromIndex), and objects here are never freed
static id scr_all(Cls *s, SEL _c) { static id a; if (!a) { a = m0_arr_new(); m0_arr_add(a, scr_main(s, _c)); } return a; }
static NSRect scr_frame(id self, SEL _c) { UNUSED; (void)self; return screen_rect(); }
static double scr_scale(id self, SEL _c) { UNUSED; (void)self; return 1.0; }
static double scr_edr(id self, SEL _c) { UNUSED; (void)self; return 1.0; }
static id scr_desc(id self, SEL _c) {
    UNUSED; (void)self; static id d;
    if (!d) { d = m0_dict_new(); m0_dict_set(d, m0_str("NSScreenNumber"), m0_num_i(1)); }
    return d;
}
static id scr_name(id self, SEL _c) { UNUSED; (void)self; static id n; if (!n) n = m0_str("Built-in Display"); return n; }

static id win_init(id self, SEL _c, NSRect r, unsigned long style, unsigned long backing, long defer, id screen) {
    UNUSED; (void)backing; (void)defer; (void)screen;
    struct uiext *e = ux(self); e->frame = r; e->content = r; e->style = style;
    fprintf(stderr, "m0: NSWindow %s init %gx%g style %#lx\n", m0_cls_name(m0_isa(self)), r.w, r.h, style);
    return self;
}
static NSRect win_frame(id self, SEL _c) { UNUSED; return ux(self)->frame; }
static NSRect win_contentRectForFrame(id self, SEL _c, NSRect r) { UNUSED; (void)self; return r; }
static NSRect win_frameRectForContent(Cls *s, SEL _c, NSRect r, unsigned long style) { UNUSED; (void)s; (void)style; return r; }
static NSRect win_contentLayout(id self, SEL _c) { UNUSED; NSRect r = ux(self)->frame; r.x = r.y = 0; return r; }
// showing the window makes it key + main: tell the delegate and the content view (the game tracks focus that way)
static void win_tell(id target, const char *sel, id note) {
    if (target && m0_responds(target, sel_intern(sel))) {
        fprintf(stderr, "m0: window -> [%s %s]\n", m0_cls_name(*(Cls **)target), sel);
        ((void (*)(id, SEL, id))m0_lookup(target, sel_intern(sel)))(target, sel_intern(sel), note);
    }
}
static void win_makeKey(id self, SEL _c, id sender) {
    UNUSED; (void)sender;
    id del = (id)(uintptr_t)m0_bagv(self, "delegate", 0), cv = (id)(uintptr_t)m0_bagv(self, "contentView", 0);
    id targets[2] = { del, cv != del ? cv : NULL };
    for (int i = 0; i < 2; i++) { win_tell(targets[i], "windowDidBecomeKey:", self); win_tell(targets[i], "windowDidBecomeMain:", self); }
}
static long win_yes(id self, SEL _c) { UNUSED; (void)self; return 1; }
static void win_setFrame(id self, SEL _c, NSRect r, long disp) { UNUSED; (void)disp; ux(self)->frame = r; }
static void win_setContentSize(id self, SEL _c, NSSize s) { UNUSED; ux(self)->frame.w = s.w; ux(self)->frame.h = s.h; }
static unsigned long win_style(id self, SEL _c) { UNUSED; return ux(self)->style; }
static void win_setStyle(id self, SEL _c, unsigned long s) { UNUSED; ux(self)->style = s; }
static double win_backing(id self, SEL _c) { UNUSED; (void)self; return 1.0; }
static id win_screen(id self, SEL _c) { UNUSED; (void)self; return scr_main(m0_objc_class("NSScreen"), _c); }
static NSRect win_toScreen(id self, SEL _c, NSRect r) { UNUSED; (void)self; return r; }
static NSPoint win_mouse(id self, SEL _c) { UNUSED; (void)self; NSPoint p = { 0, 0 }; return p; }

static id view_initFrame(id self, SEL _c, NSRect r) { UNUSED; ux(self)->frame = r; return self; }
static NSRect view_frame(id self, SEL _c) { UNUSED; return ux(self)->frame; }
static NSRect view_bounds(id self, SEL _c) { UNUSED; NSRect r = ux(self)->frame; r.x = r.y = 0; return r; }
static void view_setFrameSize(id self, SEL _c, NSSize s) { UNUSED; ux(self)->frame.w = s.w; ux(self)->frame.h = s.h; }
static NSPoint view_convertPoint(id self, SEL _c, NSPoint p, id v) { UNUSED; (void)self; (void)v; return p; }
static long view_no(id self, SEL _c) { UNUSED; (void)self; return 0; }

// ------------------------------------------------------------------ C functions
static id f_search_paths(unsigned long dir, unsigned long mask, long expand) {
    (void)mask; (void)expand;
    const char *sub = dir == 14 ? "Library/Application Support" : dir == 13 ? "Library/Caches" : dir == 9 ? "Documents"
                    : dir == 5 ? "Library" : dir == 15 ? "Downloads" : "Library";
    char b[PATH_MAX]; snprintf(b, sizeof b, "%s/%s", g_home, sub);
    mkdirs(b);
    id a = m0_arr_new(); m0_arr_add(a, m0_str(b));
    return a;
}
static id fm_urls(id self, SEL _c, unsigned long dir, unsigned long dom) {
    UNUSED; (void)self; struct nsarr *p = f_search_paths(dir, dom, 1); id a = m0_arr_new(); m0_arr_add(a, url_mk(p->v[0])); return a;
}
static id f_user_name(void) { return m0_str("player"); }
static id f_home(void) { return m0_str(g_home); }
static id f_temp(void) { char b[PATH_MAX]; snprintf(b, sizeof b, "%s/tmp/", g_home); mkdirs(b); return m0_str(b); }


static int f_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    fprintf(stderr, "m0: NSApplicationMain\n");
    Cls *pc = m0_objc_find("ForgeApplication");
    if (!pc) pc = m0_objc_class("NSApplication");
    id app = MSG(id, pc, "sharedApplication");
    Cls *dc = m0_objc_find("AppDelegate");
    id del = MSG(id, MSG(id, dc, "alloc"), "init");
    MSG(void, app, "setDelegate:", del);
    id note = NULL;
    if (m0_responds(del, sel_intern("applicationWillFinishLaunching:"))) MSG(void, del, "applicationWillFinishLaunching:", note);
    fprintf(stderr, "m0: -[AppDelegate applicationDidFinishLaunching:]\n");
    MSG(void, del, "applicationDidFinishLaunching:", note);
    fprintf(stderr, "m0: applicationDidFinishLaunching returned\n");
    if (m0_responds(del, sel_intern("applicationWillTerminate:"))) MSG(void, del, "applicationWillTerminate:", note);
    exit(0);
}

// CoreFoundation (toll-free bridged to our objects)
static id cf_retain(id o) { return o; }
static void cf_release(id o) { (void)o; }
static id cf_main_bundle(void) { return g_main_bundle; }
static id cf_res_url(id b) { return b_resURL(b, NULL); }
static long cf_url_fsrep(id u, long resolve, char *buf, long max) {
    (void)resolve; const char *p = m0_cstr(((struct nsurl *)u)->path); long n = (long)strlen(p);
    if (n + 1 > max) return 0; memcpy(buf, p, n + 1); return 1;
}
static id cf_url_bytes(void *alloc, const char *b, long n, unsigned enc, id base) {
    (void)alloc; (void)enc; (void)base; id s = strn(b, n); return u_withString(C_url, NULL, s);
}
static long cf_arr_count(id a) { return a ? ((struct nsarr *)a)->n : 0; }
static id cf_arr_at(id a, long i) { return a_at(a, NULL, (unsigned long)i); }
static id cf_dict_create(void *alloc, id *k, id *v, long n, void *kcb, void *vcb) {
    (void)alloc; (void)kcb; (void)vcb; id d = m0_dict_new(); for (long i = 0; i < n; i++) m0_dict_set(d, k[i], v[i]); return d;
}
static id cf_dict_get(id d, id k) { return m0_dict_get(d, k); }
static long cf_dict_has(id d, id k) { struct nsdict *p = d; for (long i = 0; p && i < p->n; i++) if (obj_eq(p->k[i], k)) return 1; return 0; }
static long cf_dict_hasv(id d, id v) { struct nsdict *p = d; for (long i = 0; p && i < p->n; i++) if (obj_eq(p->v[i], v)) return 1; return 0; }
static id cf_data(void *alloc, const void *b, long n) { (void)alloc; return data_mk(b, n); }
static id cf_plist(void *alloc, id data, unsigned long opt, void *fmt, id *err) {
    (void)alloc; (void)data; (void)opt; (void)fmt; if (err) *err = NULL;
    fprintf(stderr, "m0: CFPropertyListCreateWithData not implemented\n"); return NULL;
}
static id cf_str_mcopy(void *alloc, long max, id s) { (void)alloc; (void)max; return s_mcopy(s, NULL); }
static int iopm_create(id type, unsigned level, id name, unsigned *out) { (void)type; (void)level; (void)name; if (out) *out = 1; return 0; }
static int iopm_release(unsigned a) { (void)a; return 0; }

int m0_screen_w(void) { return g_w; }
int m0_screen_h(void) { return g_h; }

// ------------------------------------------------------------------ data symbols
static id v_NSApp_dummy;
static id v_true, v_false;
static void *v_alloc_default;
static id v_ver_key;
struct dslot { const char *name; id *slot; };
static struct dslot dslots[256];
static int ndslots;

void *m0_found_data(const char *sym) {
    if (!strcmp(sym, "_NSApp")) return &g_NSApp;
    if (!strcmp(sym, "___CFConstantStringClassReference")) return m0_objc_class("NSString");
    if (!strcmp(sym, "_kCFBooleanTrue")) return &v_true;
    if (!strcmp(sym, "_kCFBooleanFalse")) return &v_false;
    if (!strcmp(sym, "_kCFAllocatorDefault")) return &v_alloc_default;
    if (!strcmp(sym, "_kCFBundleVersionKey")) return &v_ver_key;
    // NSString * const constants (notification names, run loop modes, keys): a slot holding a string of that name
    if (!strncmp(sym, "_NS", 3)) {
        size_t n = strlen(sym);
        const char *suf[] = { "Notification", "Mode", "Key", NULL };
        for (int i = 0; suf[i]; i++) {
            size_t k = strlen(suf[i]);
            if (n > k && !strcmp(sym + n - k, suf[i]) && ndslots < 256) {
                dslots[ndslots].name = sym + 1; dslots[ndslots].slot = calloc(1, sizeof(id));
                return dslots[ndslots++].slot;
            }
        }
    }
    (void)v_NSApp_dummy;
    return m0_mtl_data(sym);
}

#define S(n, f) { n, (void *)(f) }
const struct m0_shim m0_found_shims[] = {
    S("_NSLog", d_NSLog), S("_NSSearchPathForDirectoriesInDomains", f_search_paths), S("_NSUserName", f_user_name),
    S("_NSHomeDirectory", f_home), S("_NSTemporaryDirectory", f_temp), S("_NSApplicationMain", f_app_main),
    S("_CFRetain", cf_retain), S("_CFRelease", cf_release), S("_CFBundleGetMainBundle", cf_main_bundle),
    S("_CFBundleCopyResourcesDirectoryURL", cf_res_url), S("_CFURLGetFileSystemRepresentation", cf_url_fsrep),
    S("_CFURLCreateWithBytes", cf_url_bytes), S("_CFArrayGetCount", cf_arr_count), S("_CFArrayGetValueAtIndex", cf_arr_at),
    S("_CFDictionaryCreate", cf_dict_create), S("_CFDictionaryGetValue", cf_dict_get), S("_CFDictionaryContainsKey", cf_dict_has),
    S("_CFDictionaryContainsValue", cf_dict_hasv), S("_CFDataCreate", cf_data), S("_CFPropertyListCreateWithData", cf_plist),
    S("_CFStringCreateMutableCopy", cf_str_mcopy), S("_IOPMAssertionCreateWithName", iopm_create),
    S("_IOPMAssertionRelease", iopm_release),
    { NULL, NULL }
};

// ------------------------------------------------------------------ registration
#define IM(c, s, f) m0_objc_addm(c, s, (void *)(f))
#define CM(c, s, f) m0_objc_addc(c, s, (void *)(f))

void m0_found_init(void) {
    const char *r = getenv("H2_ROOT");
    snprintf(g_root, sizeof g_root, "%s", r ? r : "/data/local/tmp/h2m0");
    const char *h = getenv("H2_HOME");
    if (h) snprintf(g_home, sizeof g_home, "%s", h); else snprintf(g_home, sizeof g_home, "%s/home", g_root);
    if (getenv("H2_W")) g_w = atoi(getenv("H2_W"));
    if (getenv("H2_H")) g_h = atoi(getenv("H2_H"));
    mkdirs(g_home);

    C_str = m0_objc_define("NSString", "NSObject", sizeof(struct nsstr));
    C_mstr = m0_objc_define("NSMutableString", "NSString", sizeof(struct nsstr));
    C_num = m0_objc_define("NSNumber", "NSObject", sizeof(struct nsnum));
    C_arr = m0_objc_define("NSArray", "NSObject", sizeof(struct nsarr));
    C_marr = m0_objc_define("NSMutableArray", "NSArray", sizeof(struct nsarr));
    C_dict = m0_objc_define("NSDictionary", "NSObject", sizeof(struct nsdict));
    C_mdict = m0_objc_define("NSMutableDictionary", "NSDictionary", sizeof(struct nsdict));
    C_url = m0_objc_define("NSURL", "NSObject", sizeof(struct nsurl));
    C_data = m0_objc_define("NSData", "NSObject", sizeof(struct nsdata));
    C_bundle = m0_objc_define("NSBundle", "NSObject", sizeof(struct nsbundle));
    m0_objc_define("NSDate", "NSObject", sizeof(struct nsdate));

    Cls *c = C_str;
    IM(c, "UTF8String", s_UTF8String); IM(c, "fileSystemRepresentation", s_UTF8String); IM(c, "length", s_length);
    IM(c, "cStringUsingEncoding:", s_UTF8String); IM(c, "characterAtIndex:", s_charAt); IM(c, "description", s_self);
    IM(c, "copy", s_copy); IM(c, "mutableCopy", s_mcopy); IM(c, "stringByDeletingLastPathComponent", s_delLast);
    IM(c, "lastPathComponent", s_lastComp); IM(c, "stringByAppendingPathComponent:", s_appendComp);
    IM(c, "stringByAppendingString:", s_append); IM(c, "pathExtension", s_pathExt); IM(c, "stringByDeletingPathExtension", s_delExt);
    IM(c, "isEqualToString:", s_isEqStr); IM(c, "isEqual:", s_isEqStr); IM(c, "hash", s_hash);
    IM(c, "componentsSeparatedByString:", s_split); IM(c, "integerValue", s_integerValue); IM(c, "longLongValue", s_integerValue);
    IM(c, "intValue", s_intValue); IM(c, "unsignedIntValue", s_uintValue); IM(c, "boolValue", s_boolValue);
    IM(c, "doubleValue", s_doubleValue); IM(c, "floatValue", s_floatValue); IM(c, "lowercaseString", s_lower);
    IM(c, "uppercaseString", s_upper); IM(c, "containsString:", s_contains); IM(c, "hasPrefix:", s_hasPrefix);
    IM(c, "hasSuffix:", s_hasSuffix); IM(c, "stringByExpandingTildeInPath", s_tilde); IM(c, "stringByStandardizingPath", s_tilde);
    IM(c, "stringByResolvingSymlinksInPath", s_tilde);
    IM(c, "stringByReplacingOccurrencesOfString:withString:", s_replace); IM(c, "substringFromIndex:", s_subFrom);
    IM(c, "substringToIndex:", s_subTo); IM(c, "substringWithRange:", s_subRange); IM(c, "compare:", s_compare);
    IM(c, "caseInsensitiveCompare:", s_icompare); IM(c, "getCString:maxLength:encoding:", s_getCString);
    IM(c, "initWithUTF8String:", s_initUTF8); IM(c, "initWithCString:encoding:", s_initCStrEnc); IM(c, "initWithString:", s_initStr);
    IM(c, "initWithBytes:length:encoding:", s_initBytes); IM(c, "initWithData:encoding:", s_initData);
    IM(c, "initWithFormat:", d_str_initWithFormat); IM(c, "isAbsolutePath", s_isAbs);
    IM(c, "stringByTrimmingCharactersInSet:", s_trim); IM(c, "pathComponents", s_pathComps); IM(c, "dataUsingEncoding:", s_dataUsing);
    CM(c, "stringWithUTF8String:", s_cls_utf8); CM(c, "stringWithCString:encoding:", s_cls_cstrEnc);
    CM(c, "stringWithString:", s_cls_str); CM(c, "string", s_cls_empty); CM(c, "stringWithFormat:", d_str_withFormat);
    IM(C_mstr, "appendString:", ms_appendString); IM(C_mstr, "setString:", ms_setString);

    c = C_num;
    CM(c, "numberWithBool:", n_withBool); CM(c, "numberWithInt:", n_withInt); CM(c, "numberWithInteger:", n_withLong);
    CM(c, "numberWithUnsignedInt:", n_withUInt); CM(c, "numberWithLongLong:", n_withLong); CM(c, "numberWithUnsignedLongLong:", n_withLong);
    CM(c, "numberWithUnsignedInteger:", n_withLong); CM(c, "numberWithLong:", n_withLong); CM(c, "numberWithFloat:", n_withFloat);
    CM(c, "numberWithDouble:", n_withDouble);
    IM(c, "boolValue", n_bool); IM(c, "intValue", n_int); IM(c, "integerValue", n_i); IM(c, "unsignedIntValue", n_int);
    IM(c, "unsignedIntegerValue", n_i); IM(c, "longValue", n_i); IM(c, "longLongValue", n_i); IM(c, "unsignedLongLongValue", n_i);
    IM(c, "floatValue", n_float); IM(c, "doubleValue", n_double); IM(c, "stringValue", n_string); IM(c, "description", n_string);
    IM(c, "isEqual:", n_isEq); IM(c, "isEqualToNumber:", n_isEq);

    c = C_arr;
    IM(c, "count", a_count); IM(c, "objectAtIndex:", a_at); IM(c, "objectAtIndexedSubscript:", a_at);
    IM(c, "firstObject", a_first); IM(c, "lastObject", a_last); IM(c, "arrayByAddingObjectsFromArray:", a_byAdding);
    IM(c, "copy", a_copy); IM(c, "mutableCopy", a_copy); IM(c, "countByEnumeratingWithState:objects:count:", a_enum);
    IM(c, "containsObject:", a_containsObject); IM(c, "objectEnumerator", a_objectEnumerator); IM(c, "sortedArrayUsingComparator:", a_sortedUsingComparator);
    CM(c, "array", a_cls_array); CM(c, "arrayWithObject:", a_cls_withObj); CM(c, "arrayWithObjects:count:", a_cls_withObjsCount);
    CM(c, "arrayWithObjects:", d_arr_arrayWithObjects);
    IM(C_marr, "addObject:", a_add); IM(C_marr, "removeAllObjects", a_removeAll);

    c = C_dict;
    IM(c, "objectForKey:", d_objForKey); IM(c, "objectForKeyedSubscript:", d_objForKey); IM(c, "valueForKey:", d_objForKey);
    IM(c, "count", d_count); IM(c, "allKeys", d_allKeys); IM(c, "allValues", d_allValues);
    IM(c, "countByEnumeratingWithState:objects:count:", d_enum); IM(c, "initWithObjectsAndKeys:", d_dict_initWithObjectsAndKeys);
    IM(c, "initWithDictionary:", d_initWithDict); IM(c, "copy", d_copy); IM(c, "mutableCopy", d_copy);
    CM(c, "dictionary", d_cls_dict); CM(c, "dictionaryWithObjects:forKeys:count:", d_cls_withObjsKeysCount);
    CM(c, "dictionaryWithObject:forKey:", d_cls_withObjForKey);
    IM(C_mdict, "setObject:forKey:", d_setObjForKey); IM(C_mdict, "setObject:forKeyedSubscript:", d_setObjForKey);
    IM(C_mdict, "setValue:forKey:", d_setObjForKey);

    c = C_data;
    CM(c, "dataWithBytes:length:", dt_withBytes); CM(c, "dataWithContentsOfFile:", dt_withFile);
    IM(c, "initWithContentsOfFile:", dt_initWithFile); IM(c, "bytes", dt_bytes); IM(c, "length", dt_length);

    c = C_url;
    CM(c, "fileURLWithPath:", u_fileURL); CM(c, "URLWithString:", u_withString); IM(c, "path", u_path);
    IM(c, "absoluteString", u_abs); IM(c, "fileSystemRepresentation", u_fsrep); IM(c, "URLByAppendingPathComponent:", u_appendComp);
    IM(c, "lastPathComponent", u_lastComp); IM(c, "URLByDeletingLastPathComponent", u_delLast); IM(c, "isFileURL", u_isFile);
    IM(c, "description", u_abs);

    c = C_bundle;
    CM(c, "mainBundle", b_main); IM(c, "bundlePath", b_path); IM(c, "resourcePath", b_resPath); IM(c, "resourceURL", b_resURL);
    IM(c, "bundleURL", b_bundleURL); IM(c, "executablePath", b_exePath); IM(c, "infoDictionary", b_info);
    IM(c, "objectForInfoDictionaryKey:", b_infoKey); IM(c, "bundleIdentifier", b_ident);
    IM(c, "pathForResource:ofType:", b_pathForRes); IM(c, "URLForResource:withExtension:", b_urlForRes);

    c = m0_objc_class("NSProcessInfo");
    CM(c, "processInfo", sg_shared); IM(c, "isOperatingSystemAtLeastVersion:", pi_atLeast);
    IM(c, "operatingSystemVersion", pi_osver); IM(c, "operatingSystemVersionString", pi_osverStr);
    IM(c, "beginActivityWithOptions:reason:", pi_begin); IM(c, "processorCount", pi_ncpu); IM(c, "activeProcessorCount", pi_ncpu);
    IM(c, "physicalMemory", pi_mem); IM(c, "arguments", pi_args); IM(c, "environment", pi_env); IM(c, "processName", pi_name);
    IM(c, "systemUptime", pi_uptime); IM(c, "hostName", pi_hostName);

    c = m0_objc_class("NSUserDefaults");
    CM(c, "standardUserDefaults", sg_shared); IM(c, "objectForKey:", ud_obj); IM(c, "stringForKey:", ud_obj);
    IM(c, "boolForKey:", ud_bool); IM(c, "integerForKey:", ud_int); IM(c, "setObject:forKey:", ud_set);
    IM(c, "setBool:forKey:", ud_setBool); IM(c, "registerDefaults:", ud_register); IM(c, "synchronize", ud_sync);

    c = m0_objc_class("NSNotificationCenter");
    CM(c, "defaultCenter", sg_shared); IM(c, "addObserver:selector:name:object:", nc_add);
    IM(c, "addObserverForName:object:queue:usingBlock:", nc_addBlock);

    c = m0_objc_class("NSFileManager");
    CM(c, "defaultManager", sg_shared); IM(c, "fileExistsAtPath:", fm_exists); IM(c, "fileExistsAtPath:isDirectory:", fm_existsDir);
    IM(c, "createDirectoryAtPath:withIntermediateDirectories:attributes:error:", fm_mkdir);
    IM(c, "createDirectoryAtURL:withIntermediateDirectories:attributes:error:", fm_mkdirURL);
    IM(c, "removeItemAtPath:error:", fm_remove); IM(c, "moveItemAtPath:toPath:error:", fm_move);
    IM(c, "copyItemAtPath:toPath:error:", fm_copy); IM(c, "contentsAtPath:", fm_contents);
    IM(c, "contentsOfDirectoryAtPath:error:", fm_dirContents);
    IM(c, "contentsOfDirectoryAtURL:includingPropertiesForKeys:options:error:", fm_dirURL);
    IM(c, "enumeratorAtURL:includingPropertiesForKeys:options:errorHandler:", fm_enumURL);
    IM(c, "currentDirectoryPath", fm_cwd); IM(c, "URLsForDirectory:inDomains:", fm_urls);

    c = m0_objc_class("NSLocale");
    CM(c, "currentLocale", lc_current); CM(c, "autoupdatingCurrentLocale", lc_current); CM(c, "preferredLanguages", lc_preferred);
    IM(c, "localeIdentifier", lc_ident); IM(c, "languageCode", lc_lang); IM(c, "countryCode", lc_region);
    IM(c, "regionCode", lc_region); IM(c, "objectForKey:", lc_objForKey);

    c = m0_objc_class("NSThread");
    CM(c, "isMainThread", th_isMain); IM(c, "isMainThread", th_isMain);

    c = m0_objc_class("NSDate");
    CM(c, "date", date_now); CM(c, "distantPast", date_past); CM(c, "distantFuture", date_future);
    IM(c, "timeIntervalSince1970", date_since1970); IM(c, "timeIntervalSinceNow", date_sinceNow);

    // AppKit
    Cls *resp = m0_objc_class("NSResponder");
    m0_objc_bag(resp);
    c = m0_objc_class("NSApplication");
    CM(c, "sharedApplication", app_shared); IM(c, "nextEventMatchingMask:untilDate:inMode:dequeue:", app_nextEvent);
    IM(c, "terminate:", app_terminate); IM(c, "isActive", app_yes); IM(c, "setActivationPolicy:", app_yes1);
    IM(c, "windows", app_windows);
    c = m0_objc_class("NSScreen");
    CM(c, "mainScreen", scr_main); CM(c, "screens", scr_all); IM(c, "frame", scr_frame); IM(c, "visibleFrame", scr_frame);
    IM(c, "backingScaleFactor", scr_scale); IM(c, "deviceDescription", scr_desc); IM(c, "localizedName", scr_name);
    IM(c, "maximumExtendedDynamicRangeColorComponentValue", scr_edr);
    IM(c, "maximumPotentialExtendedDynamicRangeColorComponentValue", scr_edr);
    c = m0_objc_class("NSWindow");
    IM(c, "initWithContentRect:styleMask:backing:defer:screen:", win_init);
    IM(c, "initWithContentRect:styleMask:backing:defer:", win_init);
    IM(c, "frame", win_frame); IM(c, "contentRectForFrameRect:", win_contentRectForFrame);
    CM(c, "frameRectForContentRect:styleMask:", win_frameRectForContent); IM(c, "frameRectForContentRect:", win_contentRectForFrame);
    IM(c, "contentLayoutRect", win_contentLayout); IM(c, "setFrame:display:", win_setFrame); IM(c, "setContentSize:", win_setContentSize);
    IM(c, "styleMask", win_style); IM(c, "setStyleMask:", win_setStyle); IM(c, "backingScaleFactor", win_backing);
    IM(c, "screen", win_screen); IM(c, "convertRectToScreen:", win_toScreen); IM(c, "mouseLocationOutsideOfEventStream", win_mouse);
    IM(c, "isZoomed", view_no); IM(c, "inLiveResize", view_no);
    IM(c, "makeKeyAndOrderFront:", win_makeKey); IM(c, "isKeyWindow", win_yes); IM(c, "isMainWindow", win_yes); IM(c, "isVisible", win_yes);
    IM(m0_objc_class("NSApplication"), "isActive", win_yes);
    c = m0_objc_class("NSView");
    IM(c, "initWithFrame:", view_initFrame); IM(c, "frame", view_frame); IM(c, "bounds", view_bounds);
    IM(c, "setFrameSize:", view_setFrameSize); IM(c, "convertPoint:toView:", view_convertPoint); IM(c, "inLiveResize", view_no);
    IM(c, "isFlipped", view_no);

    m0_mtl_init();

    // bundle + Info.plist values the game reads
    g_main_bundle = m0_alloc(C_bundle);
    char b[PATH_MAX]; snprintf(b, sizeof b, "%s/Hades II.app", g_root);
    ((struct nsbundle *)g_main_bundle)->path = m0_str(b);
    g_info = m0_dict_new();
    static const char *const info[][2] = {
        { "CFBundleExecutable", "Hades II" }, { "CFBundleIdentifier", "com.supergiantgames.macos.hades2" },
        { "CFBundleName", "Hades II" }, { "CFBundleShortVersionString", "1.143476" }, { "CFBundleVersion", "143476" },
        { "LSMinimumSystemVersion", "11.0" }, { "NSMainNibFile", "MainMenu" }, { NULL, NULL } };
    for (int i = 0; info[i][0]; i++) m0_dict_set(g_info, m0_str(info[i][0]), m0_str(info[i][1]));
    g_defaults = m0_dict_new();
    v_true = mknum(2, 1, 1); v_false = mknum(2, 0, 0);
    v_ver_key = m0_str("CFBundleVersion");
    for (int i = 0; i < ndslots; i++) *dslots[i].slot = m0_str(dslots[i].name);
    fprintf(stderr, "m0: foundation: bundle %s, home %s, screen %dx%d\n", b, g_home, g_w, g_h);
}
