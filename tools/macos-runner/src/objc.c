// Minimal Objective-C runtime for the Hades II Mach-O loader (milestone M1).
// Classes use Apple's arm64 layout so the game's own classes (in __objc_classlist) work unchanged; our
// per-class state hangs off the class's cache word. Selectors are interned C strings. Objects are never freed.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "m0.h"
#include "objc.h"

#define CINFO_MAGIC 0x4d304f424a43ull
#define CACHESZ 512

struct xmeth { SEL sel; IMP imp; };
struct centry { _Atomic(SEL) sel; IMP imp; };
struct cinfo {
    uint64_t magic;
    Cls *cls;
    const char *name;
    int meta, bag;
    uint32_t isize;
    const void *ro;               // game classes: class_ro_t
    struct xmeth *xm; int nxm, capxm;
    int ncache;
    struct centry cache[CACHESZ];
};

struct ro { uint32_t flags, istart, isize, res; const void *ivl; const char *name; const void *meth; const void *protos;
            const void *ivars; const void *wivl; const void *props; };
struct mlist { uint32_t esf, count; };

static pthread_mutex_t lk = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static int verbose_msgs;

// ------------------------------------------------------------------ selectors
#define SELTAB 16384
static const char *seltab[SELTAB];
static unsigned long strhash(const char *s) { unsigned long h = 5381; while (*s) h = h * 33 + (unsigned char)*s++; return h; }
SEL sel_intern(const char *s) {
    if (!s) return NULL;
    unsigned long h = strhash(s) & (SELTAB - 1);
    for (;;) {   // lock-free read of filled slots; inserts under the lock
        const char *e = __atomic_load_n(&seltab[h], __ATOMIC_ACQUIRE);
        if (!e) break;
        if (!strcmp(e, s)) return e;
        h = (h + 1) & (SELTAB - 1);
    }
    pthread_mutex_lock(&lk);
    h = strhash(s) & (SELTAB - 1);
    while (seltab[h] && strcmp(seltab[h], s)) h = (h + 1) & (SELTAB - 1);
    if (!seltab[h]) __atomic_store_n(&seltab[h], s, __ATOMIC_RELEASE);
    const char *r = seltab[h];
    pthread_mutex_unlock(&lk);
    return r;
}

// ------------------------------------------------------------------ classes
#define MAXCLS 1024
static struct cinfo *classes[MAXCLS];
static int nclasses;

static struct cinfo *ci(Cls *c) {
    struct cinfo *i = c ? (struct cinfo *)c->cache : NULL;
    return i && i->magic == CINFO_MAGIC ? i : NULL;
}

static struct cinfo *attach(Cls *c, const char *name, int meta, uint32_t isize, const void *ro) {
    struct cinfo *i = calloc(1, sizeof *i);
    i->magic = CINFO_MAGIC; i->cls = c; i->name = name; i->meta = meta; i->isize = isize; i->ro = ro;
    c->cache = i;
    c->vtable = NULL;
    if (!meta) { if (nclasses >= MAXCLS) abort(); classes[nclasses++] = i; }
    return i;
}

Cls *m0_objc_find(const char *name) {
    for (int i = 0; i < nclasses; i++) if (!strcmp(classes[i]->name, name)) return classes[i]->cls;
    return NULL;
}

static Cls *root, *rootmeta;
static Cls *define_locked(const char *name, Cls *sup, size_t isize) {
    Cls *c = calloc(1, sizeof *c), *m = calloc(1, sizeof *m);
    c->isa = m; c->super = sup;
    m->isa = rootmeta ? rootmeta : m;
    m->super = sup ? sup->isa : c;     // root metaclass's superclass is the root class
    attach(c, name, 0, (uint32_t)isize, NULL);
    attach(m, name, 1, 40, NULL);
    return c;
}

static void init_root(void) {
    if (root) return;
    root = define_locked("NSObject", NULL, 8);
    rootmeta = root->isa;
    rootmeta->isa = rootmeta;
}

// Superclasses for stand-ins the game names only by import.
static const char *known_super(const char *n) {
    static const char *const t[][2] = {
        { "NSMutableArray", "NSArray" }, { "NSMutableDictionary", "NSDictionary" }, { "NSMutableString", "NSString" },
        { "NSApplication", "NSResponder" }, { "NSWindow", "NSResponder" }, { "NSView", "NSResponder" },
        { "NSMutableData", "NSData" }, { "NSHTTPURLResponse", "NSURLResponse" }, { NULL, NULL } };
    for (int i = 0; t[i][0]; i++) if (!strcmp(t[i][0], n)) return t[i][1];
    return "NSObject";
}

Cls *m0_objc_define(const char *name, const char *super, size_t isize) {
    pthread_mutex_lock(&lk);
    init_root();
    Cls *c = m0_objc_find(name);
    if (!c) {
        Cls *s = super ? m0_objc_class(super) : root;
        c = define_locked(strdup(name), s, isize);
    } else if (isize > ci(c)->isize) ci(c)->isize = (uint32_t)isize;
    pthread_mutex_unlock(&lk);
    return c;
}

Cls *m0_objc_class(const char *name) {
    pthread_mutex_lock(&lk);
    init_root();
    Cls *c = m0_objc_find(name);
    if (!c) c = m0_objc_define(name, strcmp(name, "NSObject") ? known_super(name) : NULL, 8);
    pthread_mutex_unlock(&lk);
    return c;
}
Cls *m0_objc_metaclass(const char *name) { return m0_objc_class(name)->isa; }

static void addx(Cls *c, const char *sel, void *imp) {
    struct cinfo *i = ci(c);
    pthread_mutex_lock(&lk);
    SEL s = sel_intern(sel);
    for (int k = 0; k < i->nxm; k++) if (i->xm[k].sel == s) { i->xm[k].imp = imp; goto out; }
    if (i->nxm == i->capxm) { i->capxm = i->capxm ? i->capxm * 2 : 16; i->xm = realloc(i->xm, i->capxm * sizeof *i->xm); }
    i->xm[i->nxm].sel = s; i->xm[i->nxm].imp = imp; i->nxm++;
out:
    pthread_mutex_unlock(&lk);
}
void m0_objc_addm(Cls *c, const char *sel, void *imp) { addx(c, sel, imp); }
void m0_objc_addc(Cls *c, const char *sel, void *imp) { addx(c->isa, sel, imp); }
void m0_objc_bag(Cls *c) { ci(c)->bag = 1; }

const char *m0_cls_name(Cls *c) { struct cinfo *i = ci(c); return i ? i->name : "?"; }
Cls *m0_isa(id o) { return o ? *(Cls **)o : NULL; }

// ------------------------------------------------------------------ method lookup
static IMP mlist_find(const struct mlist *ml, SEL sel) {
    if (!ml) return NULL;
    if (ml->esf & 0x80000000u) {                  // relative method list: {nameref, types, imp} int32 offsets
        const char *e = (const char *)(ml + 1);
        for (uint32_t k = 0; k < ml->count; k++, e += 12) {
            const int32_t *m = (const int32_t *)e;
            SEL s = *(SEL *)((const char *)&m[0] + m[0]);
            if (s == sel) return (IMP)((const char *)&m[2] + m[2]);
        }
    } else {
        uint32_t es = ml->esf & 0xfffc;
        const char *e = (const char *)(ml + 1);
        for (uint32_t k = 0; k < ml->count; k++, e += es) {
            const SEL *m = (const SEL *)e;
            if (m[0] == sel || (m[0] && !strcmp(m[0], sel))) return ((IMP *)e)[2];
        }
    }
    return NULL;
}

static IMP find_in(struct cinfo *i, SEL sel) {
    for (int k = 0; k < i->nxm; k++) if (i->xm[k].sel == sel) return i->xm[k].imp;
    if (i->ro) return mlist_find(((const struct ro *)i->ro)->meth, sel);
    return NULL;
}

static IMP cache_get(struct cinfo *i, SEL sel) {
    unsigned h = (unsigned)(((uintptr_t)sel >> 3) & (CACHESZ - 1));
    for (int n = 0; n < CACHESZ; n++, h = (h + 1) & (CACHESZ - 1)) {
        SEL s = atomic_load_explicit(&i->cache[h].sel, memory_order_acquire);
        if (s == sel) return i->cache[h].imp;
        if (!s) return NULL;
    }
    return NULL;
}
static void cache_put(struct cinfo *i, SEL sel, IMP imp) {
    if (i->ncache >= CACHESZ * 3 / 4) return;
    unsigned h = (unsigned)(((uintptr_t)sel >> 3) & (CACHESZ - 1));
    while (atomic_load_explicit(&i->cache[h].sel, memory_order_relaxed)) {
        if (i->cache[h].sel == sel) return;
        h = (h + 1) & (CACHESZ - 1);
    }
    i->cache[h].imp = imp;
    atomic_store_explicit(&i->cache[h].sel, sel, memory_order_release);
    i->ncache++;
}

extern void m0_nil_imp(void);
static IMP bag_imp(Cls *c, SEL sel);
static IMP slow_lookup(Cls *cls, SEL sel, id self) {
    for (Cls *c = cls; c; c = c->super) {
        struct cinfo *i = ci(c);
        if (!i) { fprintf(stderr, "m0: objc: class %p has no runtime info (sel %s)\n", (void *)c, sel); break; }
        IMP m = find_in(i, sel);
        if (m) return m;
    }
    IMP b = bag_imp(cls, sel);
    if (b) return b;
    struct cinfo *i = ci(cls);
    char buf[64];
    fprintf(stderr, "m0: objc: %c[%s %s] not implemented -> nil (self=%s)\n", i && i->meta ? '+' : '-',
            i ? i->name : "?", sel, m0_describe_obj(self, buf, sizeof buf));
    if (getenv("M0_OBJC_STRICT")) abort();
    return (IMP)m0_nil_imp;
}

static IMP lookup_cls(Cls *cls, SEL sel, id self) {
    struct cinfo *i = ci(cls);
    if (!i) {
        fprintf(stderr, "m0: objc: message %s to object %p with unknown isa %p\n", sel, self, (void *)cls);
        m0_describe("isa", (uint64_t)(uintptr_t)cls);
        abort();
    }
    IMP m = cache_get(i, sel);
    if (m) return m;
    pthread_mutex_lock(&lk);
    m = slow_lookup(cls, sel, self);
    cache_put(i, sel, m);
    pthread_mutex_unlock(&lk);
    if (verbose_msgs) fprintf(stderr, "m0: objc: %c[%s %s]\n", i->meta ? '+' : '-', i->name, sel);
    return m;
}

IMP m0_lookup(id self, SEL sel) { return lookup_cls(*(Cls **)self, sel, self); }
IMP m0_lookup_super(id *sup, SEL sel) {   // objc_msgSendSuper2: {receiver, current class}
    Cls *c = (Cls *)sup[1];
    return lookup_cls(c->super, sel, sup[0]);
}

int m0_responds(id o, SEL s) {
    if (!o) return 0;
    for (Cls *c = *(Cls **)o; c; c = c->super) { struct cinfo *i = ci(c); if (i && find_in(i, s)) return 1; }
    return 0;
}

// ------------------------------------------------------------------ property bag (stand-in UI classes)
struct bagent { SEL key; uint64_t v; struct bagent *next; };
struct bagobj { struct bagent *head; };
static struct bagent *bag_find(id self, SEL key, int create) {
    struct objhdr *h = HDR(self);
    struct bagobj *b = h->ext;
    if (!b) { if (!create) return NULL; b = h->ext = calloc(1, 256); }
    for (struct bagent *e = b->head; e; e = e->next) if (e->key == key) return e;
    if (!create) return NULL;
    struct bagent *e = calloc(1, sizeof *e); e->key = key; e->next = b->head; b->head = e;
    return e;
}
static void bag_set(id self, SEL cmd, uint64_t v) {
    char k[256]; snprintf(k, sizeof k, "%s", cmd + 3);
    k[0] = (char)(k[0] >= 'A' && k[0] <= 'Z' ? k[0] + 32 : k[0]);
    char *c = strchr(k, ':'); if (c) *c = 0;
    pthread_mutex_lock(&lk);
    bag_find(self, sel_intern(strdup(k)), 1)->v = v;
    pthread_mutex_unlock(&lk);
}
static uint64_t bag_get(id self, SEL cmd) {
    pthread_mutex_lock(&lk);
    struct bagent *e = bag_find(self, cmd, 0);
    pthread_mutex_unlock(&lk);
    return e ? e->v : 0;
}
uint64_t m0_bagv(id o, const char *key, uint64_t def) {
    if (!o) return def;
    pthread_mutex_lock(&lk);
    struct bagent *e = bag_find(o, sel_intern(key), 0);
    pthread_mutex_unlock(&lk);
    return e ? e->v : def;
}
void m0_bagset(id o, const char *key, uint64_t v) {
    pthread_mutex_lock(&lk);
    bag_find(o, sel_intern(key), 1)->v = v;
    pthread_mutex_unlock(&lk);
}
static IMP bag_imp(Cls *cls, SEL sel) {
    int bag = 0;
    for (Cls *c = cls; c; c = c->super) { struct cinfo *i = ci(c); if (i && i->bag && !i->meta) bag = 1; }
    if (!bag) return NULL;
    const char *colon = strchr(sel, ':');
    if (!strncmp(sel, "set", 3) && sel[3] >= 'A' && sel[3] <= 'Z' && colon && !colon[1]) {
        fprintf(stderr, "m0: objc: -[%s %s] stored as property\n", m0_cls_name(cls), sel);
        return (IMP)bag_set;
    }
    if (!colon) { fprintf(stderr, "m0: objc: -[%s %s] read as property\n", m0_cls_name(cls), sel); return (IMP)bag_get; }
    return NULL;
}

// ------------------------------------------------------------------ objects
// allocation counts per class (debug: m0_objc_stats prints the top classes)
static struct { Cls *c; long n; long long bytes; } as_tab[512]; static int as_n;
void m0_objc_stats(void) {
    for (int t = 0; t < 12; t++) {
        int best = -1;
        for (int j = 0; j < as_n; j++) if (as_tab[j].n > 0 && (best < 0 || as_tab[j].bytes > as_tab[best].bytes)) best = j;
        if (best < 0) break;
        fprintf(stderr, "m0: objc allocs: %-40s %8ld objects, %lld MB\n", m0_cls_name(as_tab[best].c), as_tab[best].n, as_tab[best].bytes >> 20);
        as_tab[best].n = -as_tab[best].n;
    }
    for (int j = 0; j < as_n; j++) if (as_tab[j].n < 0) as_tab[j].n = -as_tab[j].n;
}
id m0_alloc(Cls *c) {
    struct cinfo *i = ci(c);
    size_t n = i ? i->isize : 8;
    {
        int j; for (j = 0; j < as_n; j++) if (as_tab[j].c == c) break;
        if (j == as_n && as_n < 512) as_tab[as_n++].c = c;
        if (j < 512) {
            long cnt = __atomic_add_fetch(&as_tab[j].n, 1, __ATOMIC_RELAXED); __atomic_add_fetch(&as_tab[j].bytes, (long long)(n + 24), __ATOMIC_RELAXED);
            if (cnt == 100000 && i && !strcmp(i->name, "NSMutableDictionary")) {   // who makes so many?
                fprintf(stderr, "m0: 100000th NSMutableDictionary from:\n");
                uint64_t *fp = __builtin_frame_address(0);
                for (int k = 0; k < 16 && fp && !((uintptr_t)fp & 7); k++) { char w[8]; snprintf(w, sizeof w, "#%d", k); m0_describe(w, fp[1]); fp = (uint64_t *)fp[0]; }
            }
        }
    }
    if (n < 8) n = 8;
    char *p = calloc(1, sizeof(struct objhdr) + n + 8);
    id o = p + sizeof(struct objhdr);
    *(Cls **)o = c;
    // C++ ivars: run .cxx_construct from the root down (objc4 object_cxxConstructFromClass)
    Cls *chain[32]; int nc = 0;
    for (Cls *k = c; k && nc < 32; k = k->super) chain[nc++] = k;
    SEL cc = sel_intern(".cxx_construct");
    for (int k = nc - 1; k >= 0; k--) {
        struct cinfo *ki = ci(chain[k]);
        IMP m = ki && ki->ro ? mlist_find(((const struct ro *)ki->ro)->meth, cc) : NULL;
        if (m) ((id (*)(id, SEL))m)(o, cc);
    }
    return o;
}

// ------------------------------------------------------------------ libobjc entry points
// reference counts only for classes that asked for it (Metal buffers): HDR(o)->rsv = extra retains; release at 0 calls the hook
static struct { Cls *c; void (*fn)(id); } rc_cls[8]; static int n_rc_cls;
void m0_objc_set_dealloc(Cls *c, void (*fn)(id)) { if (n_rc_cls < 8) { rc_cls[n_rc_cls].c = c; rc_cls[n_rc_cls].fn = fn; n_rc_cls++; } }
static void (*rc_hook(id o))(id) {
    if (!o || !n_rc_cls || ((uintptr_t)o & 7)) return NULL;
    Cls *c = *(Cls **)o;
    for (int i = 0; i < n_rc_cls; i++) if (rc_cls[i].c == c) return rc_cls[i].fn;
    return NULL;
}
id m0_rc_retain(id o) { if (rc_hook(o)) __atomic_add_fetch(&HDR(o)->rsv, 1, __ATOMIC_RELAXED); return o; }
void m0_rc_release(id o) {
    void (*fn)(id) = rc_hook(o);
    if (!fn) return;
    uintptr_t v = __atomic_load_n(&HDR(o)->rsv, __ATOMIC_RELAXED);
    for (;;) {
        if (v == 0) { if (__atomic_compare_exchange_n(&HDR(o)->rsv, &v, (uintptr_t)-1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) { fn(o); return; } }
        else if (v == (uintptr_t)-1) return;   // already gone
        else if (__atomic_compare_exchange_n(&HDR(o)->rsv, &v, v - 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    }
}
// autorelease pools (per thread) for reference-counted objects only; others are not tracked
static __thread id *pool_v; static __thread long pool_n, pool_cap;
void *m0_pool_push(void) { return (void *)(uintptr_t)(pool_n + 1); }
void m0_pool_pop(void *mark) {
    long m = (long)(uintptr_t)mark - 1;
    if (m < 0) m = 0;
    while (pool_n > m) m0_rc_release(pool_v[--pool_n]);
}
id m0_autorelease(id o) {
    if (!rc_hook(o)) return o;
    if (pool_n == pool_cap) { pool_cap = pool_cap ? pool_cap * 2 : 256; pool_v = realloc(pool_v, pool_cap * sizeof(id)); }
    pool_v[pool_n++] = o;
    return o;
}
// frees a bag object (properties + the object itself); the caller frees anything the properties own
void m0_obj_free(id o) {
    if (!o) return;
    struct bagobj *b = HDR(o)->ext;
    if (b) { for (struct bagent *e = b->head, *n; e; e = n) { n = e->next; free(e); } free(b); }
    free(HDR(o));
}
static id o_autorelease(id o) { return m0_autorelease(o); }
static id o_retainAutorelease(id o) { return m0_autorelease(m0_rc_retain(o)); }
static id o_retain(id o) { return m0_rc_retain(o); }
static void o_release(id o) { m0_rc_release(o); }
static id o_alloc(Cls *c) { return c ? MSG(id, c, "alloc") : NULL; }
static id o_allocWithZone(Cls *c, void *z) { (void)z; return o_alloc(c); }
static id o_alloc_init(Cls *c) { id o = o_alloc(c); return o ? MSG(id, o, "init") : NULL; }
static id o_opt_new(Cls *c) { return c ? MSG(id, c, "new") : NULL; }
static id o_opt_self(id o) { return o; }
static void o_storeStrong(id *loc, id o) { id old = *loc; if (old == o) return; m0_rc_retain(o); *loc = o; m0_rc_release(old); }
static id o_storeWeak(id *loc, id o) { *loc = o; return o; }
static id o_loadWeakRetained(id *loc) { return *loc; }
static void o_destroyWeak(id *loc) { *loc = NULL; }
static id o_initWeak(id *loc, id o) { *loc = o; return o; }
static void o_enumMutation(id o) { fprintf(stderr, "m0: objc: collection %p mutated while enumerating\n", o); abort(); }
static id o_getClass(const char *n) { return m0_objc_find(n); }
static Cls *o_object_getClass(id o) { return m0_isa(o); }
static const char *o_class_getName(Cls *c) { return m0_cls_name(c); }
static SEL o_sel_registerName(const char *s) { return sel_intern(strdup(s)); }
static const char *o_sel_getName(SEL s) { return s; }

// NSObject root methods
static id n_alloc(Cls *self, SEL _c) { (void)_c; return m0_alloc(self); }
static id n_allocWithZone(Cls *self, SEL _c, void *z) { (void)_c; (void)z; return m0_alloc(self); }
static id n_new(Cls *self, SEL _c) { (void)_c; return MSG(id, m0_alloc(self), "init"); }
static id n_self(id self, SEL _c) { (void)_c; return self; }
static void n_void(id self, SEL _c) { (void)self; (void)_c; }
static Cls *n_class(id self, SEL _c) { (void)_c; struct cinfo *i = ci(m0_isa(self)); return i && i->meta ? (Cls *)self : m0_isa(self); }
static Cls *n_superclass(id self, SEL _c) { (void)_c; return n_class(self, _c)->super; }
static long n_respondsTo(id self, SEL _c, SEL s) { (void)_c; return m0_responds(self, s); }
static long n_instancesRespond(Cls *self, SEL _c, SEL s) {
    (void)_c; for (Cls *c = self; c; c = c->super) { struct cinfo *i = ci(c); if (i && find_in(i, s)) return 1; } return 0;
}
static long n_isKindOf(id self, SEL _c, Cls *k) { (void)_c; for (Cls *c = m0_isa(self); c; c = c->super) if (c == k) return 1; return 0; }
static long n_isMemberOf(id self, SEL _c, Cls *k) { (void)_c; return m0_isa(self) == k; }
static long n_isEqual(id self, SEL _c, id o) { (void)_c; return self == o; }
static unsigned long n_hash(id self, SEL _c) { (void)_c; return (uintptr_t)self >> 4; }
static id n_description(id self, SEL _c) { (void)_c; char b[128]; return m0_str(m0_describe_obj(self, b, sizeof b)); }
static long n_conformsTo(id self, SEL _c, void *p) { (void)self; (void)_c; (void)p; return 0; }
static id n_perform(id self, SEL _c, SEL s) { (void)_c; return ((id (*)(id, SEL))m0_lookup(self, s))(self, s); }
static id n_perform1(id self, SEL _c, SEL s, id a) { (void)_c; return ((id (*)(id, SEL, id))m0_lookup(self, s))(self, s, a); }
static unsigned long n_retainCount(id self, SEL _c) { (void)self; (void)_c; return 1; }
static void *n_zone(id self, SEL _c) { (void)self; (void)_c; return NULL; }

const char *m0_describe_obj(id o, char *buf, size_t n) {
    if (!o) return "nil";
    Cls *c = m0_isa(o);
    struct cinfo *i = ci(c);
    if (i && !i->meta) {
        const char *s = NULL;
        for (Cls *k = c; k; k = k->super) if (!strcmp(m0_cls_name(k), "NSString")) { s = m0_cstr(o); break; }
        if (s) { snprintf(buf, n, "@\"%s\"", s); return buf; }
        snprintf(buf, n, "<%s %p>", i->name, o);
    } else if (i) snprintf(buf, n, "class %s", i->name);
    else snprintf(buf, n, "%p", o);
    return buf;
}

// ------------------------------------------------------------------ image registration
void *m0_section(const char *seg, const char *sect, size_t *size);

static void realize_image_class(Cls *c) {
    if (ci(c)) return;
    const struct ro *r = (const struct ro *)(c->data & 0x00007ffffffffff8ull);
    Cls *m = c->isa;
    const struct ro *mr = (const struct ro *)(m->data & 0x00007ffffffffff8ull);
    attach(c, r->name, 0, r->isize, r);
    if (!ci(m)) attach(m, mr->name, 1, mr->isize, mr);
    // metaclass isa: always the root metaclass (bind may have left it pointing at our NSObject metaclass already)
    if (!m->isa) m->isa = rootmeta;
}

void m0_objc_image(void) {
    pthread_mutex_lock(&lk);
    init_root();
    verbose_msgs = getenv("M0_OBJC_VERBOSE") != NULL;
    size_t n;
    SEL *refs = m0_section("__DATA", "__objc_selrefs", &n);
    if (!refs) refs = m0_section("__DATA_CONST", "__objc_selrefs", &n);
    size_t nsel = refs ? n / 8 : 0;
    for (size_t i = 0; i < nsel; i++) refs[i] = sel_intern(refs[i]);
    Cls **cl = m0_section("__DATA_CONST", "__objc_classlist", &n);
    if (!cl) cl = m0_section("__DATA", "__objc_classlist", &n);
    size_t ncl = cl ? n / 8 : 0;
    for (size_t i = 0; i < ncl; i++) realize_image_class(cl[i]);
    // superclasses may be image classes realised later in the list: nothing to fix, lookup walks c->super.
    size_t ncat = 0;
    if (m0_section("__DATA_CONST", "__objc_catlist", &n)) ncat = n / 8;
    pthread_mutex_unlock(&lk);
    m0_found_init();
    fprintf(stderr, "m0: objc: %zu selectors, %zu image classes, %zu categories (ignored), %d classes total\n",
            nsel, ncl, ncat, nclasses);
}

// Called during binding for OBJC class symbols.
void *m0_objc_bind(const char *sym) {
    if (!strncmp(sym, "_OBJC_CLASS_$_", 14)) return m0_objc_class(sym + 14);
    if (!strncmp(sym, "_OBJC_METACLASS_$_", 18)) return m0_objc_metaclass(sym + 18);
    return NULL;
}

#define S(n, f) { n, (void *)(f) }
extern void d_objc_msgSend_super2(void);
const struct m0_shim m0_objc_shims[] = {
    S("_objc_msgSend", d_objc_msgSend), S("_objc_msgSendSuper2", d_objc_msgSend_super2),
    S("_objc_retain", o_retain), S("_objc_release", o_release), S("_objc_autorelease", o_autorelease),
    S("_objc_retainAutorelease", o_retainAutorelease), S("_objc_autoreleaseReturnValue", o_autorelease),
    S("_objc_retainAutoreleaseReturnValue", o_retainAutorelease), S("_objc_retainAutoreleasedReturnValue", o_retain),
    S("_objc_unsafeClaimAutoreleasedReturnValue", o_opt_self), S("_objc_claimAutoreleasedReturnValue", o_retain),
    S("_objc_retainBlock", o_opt_self),
    S("_objc_alloc", o_alloc), S("_objc_allocWithZone", o_allocWithZone), S("_objc_alloc_init", o_alloc_init),
    S("_objc_opt_new", o_opt_new), S("_objc_opt_self", o_opt_self), S("_objc_storeStrong", o_storeStrong),
    S("_objc_storeWeak", o_storeWeak), S("_objc_loadWeakRetained", o_loadWeakRetained), S("_objc_destroyWeak", o_destroyWeak),
    S("_objc_initWeak", o_initWeak), S("_objc_enumerationMutation", o_enumMutation), S("_objc_getClass", o_getClass),
    S("_object_getClass", o_object_getClass), S("_class_getName", o_class_getName),
    S("_sel_registerName", o_sel_registerName), S("_sel_getName", o_sel_getName), S("_sel_getUid", o_sel_registerName),
    { NULL, NULL }
};

__attribute__((constructor)) static void root_methods(void) {
    init_root();
    Cls *o = root;
    m0_objc_addc(o, "alloc", n_alloc); m0_objc_addc(o, "allocWithZone:", n_allocWithZone); m0_objc_addc(o, "new", n_new);
    m0_objc_addc(o, "instancesRespondToSelector:", n_instancesRespond);
    m0_objc_addm(o, "init", n_self); m0_objc_addm(o, "self", n_self); m0_objc_addm(o, "retain", n_self);
    m0_objc_addm(o, "autorelease", n_self); m0_objc_addm(o, "copy", n_self); m0_objc_addm(o, "mutableCopy", n_self);
    m0_objc_addm(o, "release", n_void); m0_objc_addm(o, "dealloc", n_void); m0_objc_addm(o, "class", n_class);
    m0_objc_addm(o, "superclass", n_superclass); m0_objc_addm(o, "respondsToSelector:", n_respondsTo);
    m0_objc_addm(o, "isKindOfClass:", n_isKindOf); m0_objc_addm(o, "isMemberOfClass:", n_isMemberOf);
    m0_objc_addm(o, "isEqual:", n_isEqual); m0_objc_addm(o, "hash", n_hash); m0_objc_addm(o, "description", n_description);
    m0_objc_addm(o, "debugDescription", n_description); m0_objc_addm(o, "conformsToProtocol:", n_conformsTo);
    m0_objc_addm(o, "performSelector:", n_perform); m0_objc_addm(o, "performSelector:withObject:", n_perform1);
    m0_objc_addm(o, "retainCount", n_retainCount); m0_objc_addm(o, "zone", n_zone);
    m0_objc_addm(o, "_tryRetain", n_self);
}
