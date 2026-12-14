// Darwin libSystem / libc++ stand-ins for names whose ABI differs from bionic's.
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/futex.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include "m0.h"

#define LOG(...) fprintf(stderr, "m0: " __VA_ARGS__)

// ------------------------------------------------------------------ errno
static int lin2dar_errno(int e) {
    switch (e) {
    case EAGAIN: return 35; case EDEADLK: return 11; case EINPROGRESS: return 36; case EALREADY: return 37;
    case ENOTSOCK: return 38; case EADDRINUSE: return 48; case ECONNRESET: return 54; case ETIMEDOUT: return 60;
    case ECONNREFUSED: return 61; case ENAMETOOLONG: return 63; case ENOTEMPTY: return 66; case ENOSYS: return 78;
    case EOVERFLOW: return 84; case ENOTSUP: return 45; case ELOOP: return 62; case ENOLCK: return 77;
    default: return e;
    }
}
static int dar2lin_errno(int e) {
    switch (e) {
    case 35: return EAGAIN; case 11: return EDEADLK; case 36: return EINPROGRESS; case 60: return ETIMEDOUT;
    case 63: return ENAMETOOLONG; case 66: return ENOTEMPTY; case 78: return ENOSYS; case 45: return ENOTSUP;
    default: return e;
    }
}
static __thread int d_errno_val;
static int *d_error(void) { d_errno_val = lin2dar_errno(errno); return &d_errno_val; }
static char *d_strerror(int e) { return strerror(dar2lin_errno(e)); }

// ------------------------------------------------------------------ pthread mutex / cond (Darwin layouts)
// Darwin: pthread_mutex_t = { long sig; char opaque[56]; }, pthread_cond_t = { long sig; char opaque[40]; },
// pthread_mutexattr_t = { long sig; char opaque[8]; }. We keep a pointer to a heap bionic object at offset 8.
#define D_MUTEX_SIG_init 0x32AAABA7L
#define D_ERRCHK_MUTEX_SIG_init 0x32AAABA1L
#define D_RECURSIVE_MUTEX_SIG_init 0x32AAABA2L
#define D_FIRSTFIT_MUTEX_SIG_init 0x32AAABA3L
#define D_COND_SIG_init 0x3CB0B1BBL
#define OUR_MUTEX_SIG 0x4D30544DL
#define OUR_COND_SIG 0x4D30434EL
#define OUR_MATTR_SIG 0x4D304154L

struct dmutex { long sig; _Atomic(pthread_mutex_t *) m; char pad[48]; };
struct dcond { long sig; _Atomic(pthread_cond_t *) c; char pad[32]; };
struct dmattr { long sig; int type; int pad; };

static int dtype2lin(int t) { return t == 2 ? PTHREAD_MUTEX_RECURSIVE : t == 1 ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL; }

static pthread_mutex_t *mutex_get(struct dmutex *d) {
    pthread_mutex_t *m = atomic_load_explicit(&d->m, memory_order_acquire);
    if (m) return m;
    int type = PTHREAD_MUTEX_NORMAL;
    if (d->sig == D_RECURSIVE_MUTEX_SIG_init) type = PTHREAD_MUTEX_RECURSIVE;
    else if (d->sig == D_ERRCHK_MUTEX_SIG_init) type = PTHREAD_MUTEX_ERRORCHECK;
    pthread_mutex_t *n = malloc(sizeof *n);
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, type);
    pthread_mutex_init(n, &a); pthread_mutexattr_destroy(&a);
    pthread_mutex_t *exp = NULL;
    if (!atomic_compare_exchange_strong(&d->m, &exp, n)) { pthread_mutex_destroy(n); free(n); return exp; }
    return n;
}
static int d_mutex_init(struct dmutex *d, const struct dmattr *a) {
    pthread_mutex_t *n = malloc(sizeof *n);
    pthread_mutexattr_t la; pthread_mutexattr_init(&la);
    if (a && a->sig == OUR_MATTR_SIG) pthread_mutexattr_settype(&la, dtype2lin(a->type));
    pthread_mutex_init(n, &la); pthread_mutexattr_destroy(&la);
    d->sig = OUR_MUTEX_SIG;
    atomic_store(&d->m, n);
    return 0;
}
static int d_mutex_lock(struct dmutex *d) { return lin2dar_errno(pthread_mutex_lock(mutex_get(d))); }
static int d_mutex_trylock(struct dmutex *d) { return lin2dar_errno(pthread_mutex_trylock(mutex_get(d))); }
static int d_mutex_unlock(struct dmutex *d) { return lin2dar_errno(pthread_mutex_unlock(mutex_get(d))); }
static int d_mutex_destroy(struct dmutex *d) {
    pthread_mutex_t *m = atomic_exchange(&d->m, NULL);
    if (m) { pthread_mutex_destroy(m); free(m); }
    d->sig = 0; return 0;
}
static int d_mattr_init(struct dmattr *a) { a->sig = OUR_MATTR_SIG; a->type = 0; return 0; }
static int d_mattr_settype(struct dmattr *a, int t) { a->type = t; return 0; }
static int d_mattr_destroy(struct dmattr *a) { a->sig = 0; return 0; }

static pthread_cond_t *cond_get(struct dcond *d) {
    pthread_cond_t *c = atomic_load_explicit(&d->c, memory_order_acquire);
    if (c) return c;
    pthread_cond_t *n = malloc(sizeof *n);
    pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_REALTIME);
    pthread_cond_init(n, &a); pthread_condattr_destroy(&a);
    pthread_cond_t *exp = NULL;
    if (!atomic_compare_exchange_strong(&d->c, &exp, n)) { pthread_cond_destroy(n); free(n); return exp; }
    return n;
}
static int d_cond_init(struct dcond *d, void *attr) { (void)attr; d->sig = OUR_COND_SIG; atomic_store(&d->c, NULL); cond_get(d); return 0; }
static int d_cond_wait(struct dcond *d, struct dmutex *m) { return lin2dar_errno(pthread_cond_wait(cond_get(d), mutex_get(m))); }
static int d_cond_timedwait(struct dcond *d, struct dmutex *m, const struct timespec *t) {
    return lin2dar_errno(pthread_cond_timedwait(cond_get(d), mutex_get(m), t));
}
static int d_cond_signal(struct dcond *d) { return pthread_cond_signal(cond_get(d)); }
static int d_cond_broadcast(struct dcond *d) { return pthread_cond_broadcast(cond_get(d)); }
static int d_cond_destroy(struct dcond *d) {
    pthread_cond_t *c = atomic_exchange(&d->c, NULL);
    if (c) { pthread_cond_destroy(c); free(c); }
    d->sig = 0; return 0;
}

extern int m0_dattr_get(const void *attr, size_t *stack, int *detached);
static int d_pthread_create(pthread_t *t, void *attr, void *(*fn)(void *), void *arg) {
    size_t stack = 0; int det = 0;
    if (attr && m0_dattr_get(attr, &stack, &det)) {   // attributes set through our pthread_attr_* stand-ins
        pthread_attr_t a; pthread_attr_init(&a);
        if (stack >= 65536) pthread_attr_setstacksize(&a, stack);
        if (det) pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        int r = pthread_create(t, &a, fn, arg); pthread_attr_destroy(&a);
        return lin2dar_errno(r);
    }
    if (attr) LOG("pthread_create with attr (ignored)\n");
    return lin2dar_errno(pthread_create(t, NULL, fn, arg));
}
int m0_cond_timedwait_rel(struct dcond *d, struct dmutex *m, const struct timespec *rel) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += rel->tv_sec; t.tv_nsec += rel->tv_nsec;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return lin2dar_errno(pthread_cond_timedwait(cond_get(d), mutex_get(m), &t));
}
static int d_pthread_setname_np(const char *name) {
    char b[16]; strncpy(b, name, 15); b[15] = 0;
    return pthread_setname_np(pthread_self(), b);
}
static int d_pthread_threadid_np(pthread_t t, uint64_t *id) {
    if (id) *id = (t == 0 || pthread_equal(t, pthread_self())) ? (uint64_t)gettid() : (uint64_t)pthread_gettid_np(t);
    return 0;
}

// os_unfair_lock: a 32-bit word
static void d_unfair_lock(_Atomic int *l) {
    int z = 0;
    while (!atomic_compare_exchange_weak(l, &z, 1)) { z = 0; syscall(SYS_futex, l, FUTEX_WAIT_PRIVATE, 1, NULL, NULL, 0); }
}
static void d_unfair_unlock(_Atomic int *l) { atomic_store(l, 0); syscall(SYS_futex, l, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0); }

// ------------------------------------------------------------------ stat
struct dstat {
    int32_t st_dev; uint16_t st_mode, st_nlink; uint64_t st_ino; uint32_t st_uid, st_gid; int32_t st_rdev; int32_t pad;
    struct timespec st_atim, st_mtim, st_ctim, st_birthtim;
    int64_t st_size, st_blocks; int32_t st_blksize; uint32_t st_flags, st_gen; int32_t lspare; int64_t qspare[2];
};
static void conv_stat(const struct stat *s, struct dstat *d) {
    memset(d, 0, sizeof *d);
    d->st_dev = (int32_t)s->st_dev; d->st_mode = (uint16_t)s->st_mode; d->st_nlink = (uint16_t)s->st_nlink;
    d->st_ino = s->st_ino; d->st_uid = s->st_uid; d->st_gid = s->st_gid; d->st_rdev = (int32_t)s->st_rdev;
    d->st_atim = s->st_atim; d->st_mtim = s->st_mtim; d->st_ctim = s->st_ctim; d->st_birthtim = s->st_mtim;
    d->st_size = s->st_size; d->st_blocks = s->st_blocks; d->st_blksize = (int32_t)s->st_blksize;
}
static int d_stat(const char *p, struct dstat *d) { struct stat s; int r = stat(p, &s); if (!r) conv_stat(&s, d); return r; }

// ------------------------------------------------------------------ varargs (see thunks.S)
int d_printf(const char *, ...); int d_fprintf(FILE *, const char *, ...); int d_sprintf(char *, const char *, ...);
int d_snprintf(char *, size_t, const char *, ...); int d_sscanf(const char *, const char *, ...);
struct aapcs_va { void *stack, *gr_top, *vr_top; int gr_offs, vr_offs; };
static int d_vsnprintf(char *b, size_t n, const char *f, void *dva) {
    struct aapcs_va a = { dva, 0, 0, 0, 0 };
    va_list ap; memcpy(&ap, &a, sizeof a);
    return vsnprintf(b, n, f, ap);
}

// ------------------------------------------------------------------ setjmp
int d_setjmp(void *); void d_longjmp(void *, int); void d_chkstk_darwin(void);

// ------------------------------------------------------------------ time / mach
static int dclock2lin(int c) {
    switch (c) {
    case 0: return CLOCK_REALTIME; case 4: case 5: return CLOCK_MONOTONIC_RAW; case 6: return CLOCK_MONOTONIC;
    case 8: case 9: return CLOCK_MONOTONIC_RAW; case 12: return CLOCK_PROCESS_CPUTIME_ID; case 16: return CLOCK_THREAD_CPUTIME_ID;
    default: return CLOCK_MONOTONIC;
    }
}
static int d_clock_gettime(int c, struct timespec *t) { return clock_gettime(dclock2lin(c), t); }
static uint64_t d_mach_absolute_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC_RAW, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
static int d_mach_timebase_info(uint32_t *tb) { tb[0] = 1; tb[1] = 1; return 0; }
static unsigned d_mach_host_self(void) { return 0x103; }
static int d_mach_port_deallocate(unsigned t, unsigned p) { (void)t; (void)p; return 0; }
static int d_host_get_clock_service(unsigned h, int id, unsigned *svc) { (void)h; *svc = 0x200 + id; return 0; }
static int d_clock_get_time(unsigned svc, struct { unsigned sec; int nsec; } *t) {
    struct timespec ts; clock_gettime(svc == 0x201 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts);
    t->sec = (unsigned)ts.tv_sec; t->nsec = (int)ts.tv_nsec; return 0;
}

// ------------------------------------------------------------------ sysctl
static int put(void *old, size_t *oldlen, const void *v, size_t n) {
    if (old) { if (*oldlen < n) n = *oldlen; memcpy(old, v, n); }
    if (oldlen) *oldlen = n;
    return 0;
}
static int d_sysctlbyname(const char *name, void *old, size_t *oldlen, void *nw, size_t nl) {
    (void)nw; (void)nl;
    if (!strcmp(name, "hw.memsize")) { uint64_t v = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE); return put(old, oldlen, &v, 8); }
    if (!strcmp(name, "hw.ncpu") || !strcmp(name, "hw.logicalcpu") || !strcmp(name, "hw.physicalcpu") || !strcmp(name, "hw.activecpu")) {
        int v = (int)sysconf(_SC_NPROCESSORS_ONLN); return put(old, oldlen, &v, 4);
    }
    if (!strcmp(name, "hw.perflevel0.physicalcpu") || !strcmp(name, "hw.perflevel0.logicalcpu")) { int v = 4; return put(old, oldlen, &v, 4); }
    if (!strcmp(name, "hw.perflevel1.physicalcpu") || !strcmp(name, "hw.perflevel1.logicalcpu")) { int v = 4; return put(old, oldlen, &v, 4); }
    if (!strcmp(name, "hw.machine") || !strcmp(name, "hw.model")) return put(old, oldlen, "arm64", 6);
    if (!strcmp(name, "machdep.cpu.brand_string")) return put(old, oldlen, "Android arm64", 14);
    if (!strcmp(name, "kern.osversion")) return put(old, oldlen, "25A000", 7);
    if (!strcmp(name, "kern.osproductversion")) return put(old, oldlen, "26.0", 5);
    if (!strcmp(name, "kern.osrelease")) return put(old, oldlen, "25.0.0", 7);
    if (!strcmp(name, "sysctl.proc_translated")) { int v = 0; return put(old, oldlen, &v, 4); }
    LOG("sysctlbyname(%s) unknown\n", name);
    errno = ENOENT; return -1;
}
static int d_sysctl(int *mib, unsigned n, void *old, size_t *oldlen, void *nw, size_t nl) {
    (void)nw; (void)nl;
    if (n >= 2 && mib[0] == 6 /*CTL_HW*/ && mib[1] == 24 /*HW_MEMSIZE*/) return d_sysctlbyname("hw.memsize", old, oldlen, 0, 0);
    if (n >= 2 && mib[0] == 6 && (mib[1] == 3 /*HW_NCPU*/ || mib[1] == 25 /*HW_AVAILCPU*/)) return d_sysctlbyname("hw.ncpu", old, oldlen, 0, 0);
    if (n >= 4 && mib[0] == 1 /*CTL_KERN*/ && mib[1] == 14 /*KERN_PROC*/) { // used to detect a debugger: zero kinfo_proc
        if (old && oldlen) memset(old, 0, *oldlen);
        return 0;
    }
    LOG("sysctl(%d,%d) unknown\n", n > 0 ? mib[0] : -1, n > 1 ? mib[1] : -1);
    errno = ENOENT; return -1;
}

// ------------------------------------------------------------------ locale / ctype
static char *d_setlocale(int cat, const char *loc) {
    static const int map[] = { LC_ALL, LC_COLLATE, LC_CTYPE, LC_MONETARY, LC_NUMERIC, LC_TIME, LC_MESSAGES };
    return setlocale(cat >= 0 && cat < 7 ? map[cat] : LC_ALL, loc);
}
// Darwin _RuneLocale: magic[8], encoding[32], sgetrune, sputrune, invalid_rune(int), runetype[256] @60,
// maplower[256] @1084, mapupper[256] @2108.
static uint8_t d_rune_locale[4096] __attribute__((aligned(16)));
static uint32_t *runetype(void) { return (uint32_t *)(d_rune_locale + 60); }
static void init_runes(void) {
    memcpy(d_rune_locale, "RuneMagA", 8); memcpy(d_rune_locale + 8, "NONE", 4);
    uint32_t *rt = runetype(); int32_t *lo = (int32_t *)(d_rune_locale + 1084), *up = (int32_t *)(d_rune_locale + 2108);
    for (int c = 0; c < 256; c++) {
        uint32_t f = 0;
        if (c < 128) {
            if (isalpha(c)) f |= 0x100; if (iscntrl(c)) f |= 0x200; if (isdigit(c)) f |= 0x400 | 0x10000 * 0;
            if (isgraph(c)) f |= 0x800; if (islower(c)) f |= 0x1000; if (ispunct(c)) f |= 0x2000; if (isspace(c)) f |= 0x4000;
            if (isupper(c)) f |= 0x8000; if (isxdigit(c)) f |= 0x10000; if (isblank(c)) f |= 0x20000; if (isprint(c)) f |= 0x40000 | 0x40000000;
            if (isdigit(c)) f |= (uint32_t)(c - '0');
        }
        rt[c] = f; lo[c] = c < 128 ? tolower(c) : c; up[c] = c < 128 ? toupper(c) : c;
    }
}
static unsigned long d_maskrune(int c, unsigned long f) { return (c >= 0 && c < 256) ? (runetype()[c] & f) : 0; }
static int d_tolower(int c) { return (c >= 0 && c < 128) ? tolower(c) : c; }
static int d_toupper(int c) { return (c >= 0 && c < 128) ? toupper(c) : c; }

// ------------------------------------------------------------------ misc libSystem
static FILE *d_stdinp, *d_stdoutp, *d_stderrp;
static long d_stack_chk_guard = 0x7c3a5f2e9b1d4c60;
static void d_assert_rtn(const char *fn, const char *file, int line, const char *e) {
    fprintf(stderr, "m0: assertion failed: %s, function %s, file %s, line %d\n", e, fn, file, line); fflush(stderr); abort();
}
struct sc { double s, c; };
static struct sc d_sincos_stret(double x) { struct sc r = { sin(x), cos(x) }; return r; }
struct scf { float s, c; };
static struct scf d_sincosf_stret(float x) { struct scf r = { sinf(x), cosf(x) }; return r; }
static void d_memset_pattern16(void *b, const void *pat, size_t n) {
    uint8_t *p = b; while (n >= 16) { memcpy(p, pat, 16); p += 16; n -= 16; } memcpy(p, pat, n);
}
static void d_os_release(void *o) { (void)o; }
static void *d_voucher_adopt(void *v) { (void)v; return NULL; }
static void *d_dlsym(void *h, const char *s) {
    (void)h;
    char b[256]; snprintf(b, sizeof b, "_%s", s);
    void *v = m0_resolve_weak(b);
    if (!v) v = dlsym(RTLD_DEFAULT, s);
    LOG("dlsym(%s) -> %p\n", s, v);
    return v;
}
static int d_tlv_atexit(void (*fn)(void *), void *arg) { (void)fn; (void)arg; return 0; } // TODO: run at thread exit
extern int __cxa_atexit(void (*)(void *), void *, void *);

// ------------------------------------------------------------------ Blocks runtime (minimal)
struct block_desc { unsigned long reserved, size; void (*copy)(void *, const void *); void (*dispose)(const void *); };
struct block { void *isa; int flags, reserved; void (*invoke)(void *, ...); struct block_desc *desc; };
#define BLOCK_NEEDS_FREE (1 << 24)
#define BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define BLOCK_IS_GLOBAL (1 << 28)
static uint8_t d_global_block_isa[64], d_stack_block_isa[64], d_malloc_block_isa[64];
static void *d_Block_copy(const void *arg) {
    const struct block *b = arg;
    if (!b) return NULL;
    if (b->flags & BLOCK_IS_GLOBAL) return (void *)b;
    if (b->flags & BLOCK_NEEDS_FREE) { __atomic_add_fetch(&((struct block *)b)->flags, 2, __ATOMIC_RELAXED); return (void *)b; }
    struct block *n = malloc(b->desc->size);
    memcpy(n, b, b->desc->size);
    n->isa = d_malloc_block_isa;
    n->flags = (n->flags & ~0xffff) | BLOCK_NEEDS_FREE | 2;
    if (b->flags & BLOCK_HAS_COPY_DISPOSE) b->desc->copy(n, b);
    return n;
}
static void d_Block_release(const void *arg) {
    struct block *b = (struct block *)arg;
    if (!b || !(b->flags & BLOCK_NEEDS_FREE)) return;
    if ((__atomic_sub_fetch(&b->flags, 2, __ATOMIC_ACQ_REL) & 0xfffe) == 0) {
        if (b->flags & BLOCK_HAS_COPY_DISPOSE) b->desc->dispose(b);
        free(b);
    }
}
void *m0_block_copy(const void *b) { return d_Block_copy(b); }
void m0_block_release(const void *b) { d_Block_release(b); }
// __block variables (libclosure Block_byref): moved to the heap on first copy, forwarding updated on both copies.
struct byref { void *isa; struct byref *forwarding; volatile int flags; unsigned size; };
struct byref2 { void (*keep)(void *, void *); void (*destroy)(void *); };
#define BYREF_NEEDS_FREE (1 << 24)
#define BYREF_HAS_COPY_DISPOSE (1 << 25)
#define BYREF_LAYOUT_EXTENDED (1 << 28)
static void *byref_copy(const void *arg) {
    struct byref *src = (struct byref *)arg;
    if (src->forwarding->flags & BYREF_NEEDS_FREE) { __atomic_add_fetch(&src->forwarding->flags, 2, __ATOMIC_RELAXED); return src->forwarding; }
    struct byref *c = malloc(src->size);
    c->isa = NULL;
    c->flags = src->flags | BYREF_NEEDS_FREE | 4;
    c->forwarding = c; src->forwarding = c; c->size = src->size;
    if (src->flags & BYREF_HAS_COPY_DISPOSE) {
        struct byref2 *s2 = (struct byref2 *)(src + 1), *c2 = (struct byref2 *)(c + 1);
        *c2 = *s2;
        if (src->flags & BYREF_LAYOUT_EXTENDED) *(void **)(c2 + 1) = *(void **)(s2 + 1);
        s2->keep(c, src);
    } else memmove(c + 1, src + 1, src->size - sizeof *src);
    return c;
}
static void d_Block_object_assign(void *dst, const void *obj, int flags) {
    if ((flags & 0x7) == 3 /*BLOCK*/ || (flags & 0x7) == 7) *(void **)dst = d_Block_copy(obj);
    else if ((flags & 0x8) && !(flags & 128)) *(void **)dst = byref_copy(obj);   // BLOCK_FIELD_IS_BYREF
    else *(const void **)dst = obj;   // objects (no retain yet), weak, caller-side byref
}
static void d_Block_object_dispose(const void *obj, int flags) { if ((flags & 0x7) == 3) d_Block_release(obj); }

// ------------------------------------------------------------------ libdispatch (minimal)
static pthread_mutex_t once_lock = PTHREAD_MUTEX_INITIALIZER;
static void d_dispatch_once_f(long *pred, void *ctx, void (*fn)(void *)) {
    if (__atomic_load_n(pred, __ATOMIC_ACQUIRE) == ~0L) return;
    pthread_mutex_lock(&once_lock);   // recursive dispatch_once on another predicate is fine, same one deadlocks (as Darwin)
    if (*pred != ~0L) { pthread_mutex_unlock(&once_lock); fn(ctx); pthread_mutex_lock(&once_lock); __atomic_store_n(pred, ~0L, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&once_lock);
}
static void block_tramp(void *b) { ((struct block *)b)->invoke(b); }
static void d_dispatch_once(long *pred, void *blk) { d_dispatch_once_f(pred, blk, block_tramp); }
static void d_dispatch_sync(void *q, void *blk) { (void)q; block_tramp(blk); }
struct dsem { sem_t s; };
static void *d_semaphore_create(long v) { struct dsem *s = malloc(sizeof *s); sem_init(&s->s, 0, (unsigned)v); return s; }
static long d_semaphore_signal(struct dsem *s) { sem_post(&s->s); return 0; }
static long d_semaphore_wait(struct dsem *s, uint64_t t) {
    if (t == ~0ull) { while (sem_wait(&s->s) && errno == EINTR); return 0; }
    if (t == 0) return sem_trywait(&s->s) ? 1 : 0;
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);    // TODO: dispatch_time encoding
    ts.tv_sec += 1;
    return sem_timedwait(&s->s, &ts) ? 1 : 0;
}
struct dgroup { pthread_mutex_t m; pthread_cond_t c; long n; };
static void *d_group_create(void) { struct dgroup *g = calloc(1, sizeof *g); pthread_mutex_init(&g->m, 0); pthread_cond_init(&g->c, 0); return g; }
static void d_group_enter(struct dgroup *g) { pthread_mutex_lock(&g->m); g->n++; pthread_mutex_unlock(&g->m); }
static void d_group_leave(struct dgroup *g) { pthread_mutex_lock(&g->m); if (--g->n == 0) pthread_cond_broadcast(&g->c); pthread_mutex_unlock(&g->m); }
static uint8_t d_dispatch_main_q[256], d_os_dispatch_queue_class[256];

// ------------------------------------------------------------------ libc++ std::__1 pieces
// std::mutex is a Darwin pthread_mutex_t; condition_variable a Darwin pthread_cond_t.
static void cxx_mutex_lock(struct dmutex *m) { d_mutex_lock(m); }
static void cxx_mutex_unlock(struct dmutex *m) { d_mutex_unlock(m); }
static void cxx_mutex_dtor(struct dmutex *m) { d_mutex_destroy(m); }
static void cxx_cv_dtor(struct dcond *c) { d_cond_destroy(c); }
struct shmut { struct dmutex mut; struct dcond g1, g2; unsigned state; };
#define WRITE_ENTERED (1u << 31)
#define NREADERS (~WRITE_ENTERED)
static void cxx_shm_ctor(struct shmut *s) {
    memset(s, 0, sizeof *s); s->mut.sig = D_MUTEX_SIG_init; s->g1.sig = D_COND_SIG_init; s->g2.sig = D_COND_SIG_init;
}
static void cxx_shm_lock(struct shmut *s) {
    d_mutex_lock(&s->mut);
    while (s->state & WRITE_ENTERED) d_cond_wait(&s->g1, &s->mut);
    s->state |= WRITE_ENTERED;
    while (s->state & NREADERS) d_cond_wait(&s->g2, &s->mut);
    d_mutex_unlock(&s->mut);
}
static void cxx_shm_unlock(struct shmut *s) {
    d_mutex_lock(&s->mut); s->state = 0; d_mutex_unlock(&s->mut); d_cond_broadcast(&s->g1);
}
static int cmp_u8(const void *a, const void *b) { return *(const uint8_t *)a - *(const uint8_t *)b; }
static void cxx_sort_u8(uint8_t *a, uint8_t *b, void *cmp) { (void)cmp; qsort(a, b - a, 1, cmp_u8); }

static void d_bzero(void *p, size_t n) { memset(p, 0, n); }
extern void *m0_pool_push(void); extern void m0_pool_pop(void *mark);
static void *d_pool_push(void) { return m0_pool_push(); }
static void d_pool_pop(void *p) { m0_pool_pop(p); }

// ------------------------------------------------------------------ table
__attribute__((constructor)) static void dsys_init(void) {
    d_stdinp = stdin; d_stdoutp = stdout; d_stderrp = stderr;
    init_runes();
}

#define S(n, f) { n, (void *)(f) }
// ---- malloc accounting (H2_MALLOC_LOG=1): live bytes per call site; summary every +256 MB
#include <malloc.h>
static int ml_on = -1;
#define ML_N 4096
static struct { uintptr_t site; long long bytes; long n; } ml_tab[ML_N];
static pthread_mutex_t ml_lk = PTHREAD_MUTEX_INITIALIZER;
static long long ml_live, ml_next = 256ll << 20;
static int ml_enabled(void) { if (ml_on < 0) ml_on = getenv("H2_MALLOC_LOG") != NULL; return ml_on; }
// header in front of each block (32 bytes): original pointer, call site, size
struct mlh { void *orig; uintptr_t site; size_t n; uintptr_t magic; };
static void ml_add(uintptr_t site, long long d) {
    pthread_mutex_lock(&ml_lk);
    unsigned i = (unsigned)((site >> 2) * 2654435761u) % ML_N;
    for (int k = 0; k < ML_N; k++, i = (i + 1) % ML_N) if (!ml_tab[i].site || ml_tab[i].site == site) break;
    ml_tab[i].site = site; ml_tab[i].bytes += d; ml_tab[i].n += d > 0 ? 1 : -1;
    ml_live += d;
    if (ml_live > ml_next) {
        ml_next = ml_live + (256ll << 20);
        fprintf(stderr, "m0: malloc live %lld MB; top sites:\n", ml_live >> 20);
        for (int t = 0; t < 8; t++) {
            int best = -1;
            for (int j = 0; j < ML_N; j++) if (ml_tab[j].site && ml_tab[j].bytes > 0 && (best < 0 || ml_tab[j].bytes > ml_tab[best].bytes)) {
                int seen = 0; (void)seen; best = j; }
            if (best < 0) break;
            fprintf(stderr, "m0:   %lld MB in %ld blocks\n", ml_tab[best].bytes >> 20, ml_tab[best].n);
            m0_describe("at", ml_tab[best].site);
            ml_tab[best].bytes = -ml_tab[best].bytes;   // exclude while listing
        }
        for (int j = 0; j < ML_N; j++) if (ml_tab[j].bytes < 0 && ml_tab[j].site) ml_tab[j].bytes = -ml_tab[j].bytes;
    }
    pthread_mutex_unlock(&ml_lk);
}
static void *ml_alloc(size_t n, size_t al, int zero, uintptr_t site) {
    if (al < 32) al = 32;
    void *p = zero ? calloc(1, n + al + 32) : malloc(n + al + 32);
    if (!p) return NULL;
    uintptr_t u = ((uintptr_t)p + 32 + al - 1) & ~(uintptr_t)(al - 1);
    struct mlh *h = (struct mlh *)u - 1; h->orig = p; h->site = site; h->n = n; h->magic = 0x4d4c4831;
    ml_add(site, (long long)n);
    return (void *)u;
}
static void *d_malloc(size_t n) { if (!ml_enabled()) return malloc(n); return ml_alloc(n, 0, 0, (uintptr_t)__builtin_return_address(0)); }
static void *d_calloc(size_t a, size_t b) { if (!ml_enabled()) return calloc(a, b); return ml_alloc(a * b, 0, 1, (uintptr_t)__builtin_return_address(0)); }
static void d_free(void *p) {
    if (!ml_enabled() || !p) { free(p); return; }
    struct mlh *h = (struct mlh *)p - 1;
    if (h->magic != 0x4d4c4831) { free(p); return; }   // allocated before tracking / by bionic directly
    h->magic = 0; ml_add(h->site, -(long long)h->n); free(h->orig);
}
static size_t d_malloc_size(const void *p) {
    if (!p) return 0;
    if (ml_enabled() && ((const struct mlh *)p - 1)->magic == 0x4d4c4831) return ((const struct mlh *)p - 1)->n;
    return malloc_usable_size((void *)p);
}
static void *d_realloc(void *p, size_t n) {
    if (!ml_enabled()) return realloc(p, n);
    if (!p) return d_malloc(n);
    size_t old = d_malloc_size(p);
    void *q = ml_alloc(n, 0, 0, (uintptr_t)__builtin_return_address(0));
    if (!q) return NULL;
    memcpy(q, p, old < n ? old : n); d_free(p);
    return q;
}
static int d_posix_memalign(void **out, size_t al, size_t n) {
    if (!ml_enabled()) return posix_memalign(out, al, n);
    void *p = ml_alloc(n, al, 0, (uintptr_t)__builtin_return_address(0)); if (!p) return 12; *out = p; return 0;
}
static void *d_aligned_alloc(size_t al, size_t n) {
    if (!ml_enabled()) return aligned_alloc(al, n);
    return ml_alloc(n, al, 0, (uintptr_t)__builtin_return_address(0));
}
// operator new/delete: same accounting when H2_MALLOC_LOG is set (otherwise plain malloc/free, like libc++)
static void *d_new(size_t n) { void *p = ml_enabled() ? ml_alloc(n ? n : 1, 0, 0, (uintptr_t)__builtin_return_address(0)) : malloc(n ? n : 1); if (!p) abort(); return p; }
static void d_delete(void *p) { d_free(p); }
static void d_delete_al(void *p, size_t al) { (void)al; d_free(p); }
const struct m0_shim m0_dsys_shims[] = {
    { "__Znwm", (void *)d_new }, { "__Znam", (void *)d_new }, { "__ZdlPv", (void *)d_delete }, { "__ZdaPv", (void *)d_delete },
    { "__ZdlPvSt11align_val_t", (void *)d_delete_al },
    { "_malloc", (void *)d_malloc }, { "_calloc", (void *)d_calloc }, { "_free", (void *)d_free }, { "_realloc", (void *)d_realloc },
    { "_posix_memalign", (void *)d_posix_memalign }, { "_aligned_alloc", (void *)d_aligned_alloc },
    S("_bzero", d_bzero), S("_objc_autoreleasePoolPush", d_pool_push), S("_objc_autoreleasePoolPop", d_pool_pop),
    S("___error", d_error), S("_strerror", d_strerror),
    S("_pthread_mutex_init", d_mutex_init), S("_pthread_mutex_lock", d_mutex_lock), S("_pthread_mutex_trylock", d_mutex_trylock),
    S("_pthread_mutex_unlock", d_mutex_unlock), S("_pthread_mutex_destroy", d_mutex_destroy),
    S("_pthread_mutexattr_init", d_mattr_init), S("_pthread_mutexattr_settype", d_mattr_settype), S("_pthread_mutexattr_destroy", d_mattr_destroy),
    S("_pthread_cond_init", d_cond_init), S("_pthread_cond_wait", d_cond_wait), S("_pthread_cond_timedwait", d_cond_timedwait),
    S("_pthread_cond_signal", d_cond_signal), S("_pthread_cond_broadcast", d_cond_broadcast), S("_pthread_cond_destroy", d_cond_destroy),
    S("_pthread_create", d_pthread_create), S("_pthread_setname_np", d_pthread_setname_np), S("_pthread_threadid_np", d_pthread_threadid_np),
    S("_os_unfair_lock_lock", d_unfair_lock), S("_os_unfair_lock_unlock", d_unfair_unlock),
    S("_stat", d_stat), S("_stat$INODE64", d_stat),
    S("_printf", d_printf), S("_fprintf", d_fprintf), S("_sprintf", d_sprintf), S("_snprintf", d_snprintf), S("_sscanf", d_sscanf),
    S("_vsnprintf", d_vsnprintf),
    S("_setjmp", d_setjmp), S("_longjmp", d_longjmp), S("___chkstk_darwin", d_chkstk_darwin),
    S("_clock_gettime", d_clock_gettime), S("_mach_absolute_time", d_mach_absolute_time), S("_mach_timebase_info", d_mach_timebase_info),
    S("_mach_host_self", d_mach_host_self), S("_mach_port_deallocate", d_mach_port_deallocate),
    S("_host_get_clock_service", d_host_get_clock_service), S("_clock_get_time", d_clock_get_time),
    S("_sysctl", d_sysctl), S("_sysctlbyname", d_sysctlbyname),
    S("_setlocale", d_setlocale), S("__DefaultRuneLocale", d_rune_locale), S("___maskrune", d_maskrune),
    S("___tolower", d_tolower), S("___toupper", d_toupper),
    S("___stdinp", &d_stdinp), S("___stdoutp", &d_stdoutp), S("___stderrp", &d_stderrp),
    S("___stack_chk_guard", &d_stack_chk_guard), S("___assert_rtn", d_assert_rtn),
    S("___sincos_stret", d_sincos_stret), S("___sincosf_stret", d_sincosf_stret), S("_memset_pattern16", d_memset_pattern16),
    S("_malloc_size", d_malloc_size), S("_os_release", d_os_release), S("_voucher_adopt", d_voucher_adopt), S("_dlsym", d_dlsym),
    S("__tlv_atexit", d_tlv_atexit), S("___cxa_atexit", __cxa_atexit),
    S("__Block_copy", d_Block_copy), S("__Block_release", d_Block_release), S("__Block_object_assign", d_Block_object_assign),
    S("__Block_object_dispose", d_Block_object_dispose),
    S("__NSConcreteGlobalBlock", d_global_block_isa), S("__NSConcreteStackBlock", d_stack_block_isa),
    S("_dispatch_once", d_dispatch_once), S("_dispatch_once_f", d_dispatch_once_f), S("_dispatch_sync", d_dispatch_sync),
    S("_dispatch_semaphore_create", d_semaphore_create), S("_dispatch_semaphore_signal", d_semaphore_signal),
    S("_dispatch_semaphore_wait", d_semaphore_wait), S("_dispatch_group_create", d_group_create),
    S("_dispatch_group_enter", d_group_enter), S("_dispatch_group_leave", d_group_leave),
    S("__dispatch_main_q", d_dispatch_main_q), S("_OBJC_CLASS_$_OS_dispatch_queue", d_os_dispatch_queue_class),
    S("__ZNSt3__15mutex4lockEv", cxx_mutex_lock), S("__ZNSt3__15mutex6unlockEv", cxx_mutex_unlock), S("__ZNSt3__15mutexD1Ev", cxx_mutex_dtor),
    S("__ZNSt3__118condition_variableD1Ev", cxx_cv_dtor),
    S("__ZNSt3__119__shared_mutex_baseC1Ev", cxx_shm_ctor), S("__ZNSt3__119__shared_mutex_base4lockEv", cxx_shm_lock),
    S("__ZNSt3__119__shared_mutex_base6unlockEv", cxx_shm_unlock),
    S("__ZNSt3__16__sortIRNS_6__lessIhhEEPhEEvT0_S5_T_", cxx_sort_u8),
    { NULL, NULL }
};


