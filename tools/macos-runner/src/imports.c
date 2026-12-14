// Import resolution for the Mach-O loader: our shims first, then (for libSystem and libc++abi names that
// have the same ABI on Android) bionic / libc++_shared, then trap stubs (functions) or zeroed blocks (data).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "m0.h"

// libSystem names that differ in ABI on Darwin and must never be passed straight to bionic.
static const char *const unsafe[] = {
    "stat", "fstat", "lstat", "readdir", "opendir", "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock",
    "pthread_mutex_trylock", "pthread_mutex_destroy", "pthread_cond_init", "pthread_cond_wait", "pthread_cond_timedwait",
    "pthread_cond_signal", "pthread_cond_broadcast", "pthread_cond_destroy", "pthread_mutexattr_init",
    "pthread_mutexattr_settype", "pthread_mutexattr_destroy", "pthread_attr_init", "pthread_once", "printf", "fprintf",
    "sprintf", "snprintf", "sscanf", "vsnprintf", "vprintf", "vfprintf", "setjmp", "longjmp", "__error", "setlocale",
    "clock_gettime", "sysctl", "sysctlbyname", "strerror", "open", "fcntl", "ioctl", "mmap", "signal", "sigaction",
    "pthread_setname_np", "dlsym", "dlopen", "pthread_key_create", NULL
};

static int is_unsafe(const char *n) {
    for (int i = 0; unsafe[i]; i++) if (!strcmp(unsafe[i], n)) return 1;
    return 0;
}

static void *libcxx;
extern const struct m0_shim m0_objc_shims[], m0_found_shims[], m0_mtl_shims[], m0_audio_shims[];
static const struct m0_shim *shim_find(const char *sym) {
    const struct m0_shim *tabs[] = { m0_dsys_shims, m0_objc_shims, m0_found_shims, m0_mtl_shims, m0_sdl_shims, m0_audio_shims };
    for (int t = 0; t < (int)(sizeof tabs / sizeof tabs[0]); t++)
        for (const struct m0_shim *s = tabs[t]; s->name; s++) if (!strcmp(s->name, sym)) return s;
    return NULL;
}
void *m0_objc_bind(const char *sym);
void *m0_found_data(const char *sym);

// --------------------------------------------------------- unresolved imports
#define MAXIMP 4096
static const char *imp_name[MAXIMP];
static const char *imp_lib[MAXIMP];
static int imp_kind[MAXIMP];   // 1 = trap stub, 2 = data block
static void *imp_addr[MAXIMP];
static int nimp;
static uint32_t *stubs;        // 6 words per stub
static uint8_t *blocks;        // 256 bytes per data block
#define BLK 256
static int strict = 1;

void m0_imports_init(void) {
    libcxx = dlopen("libc++_shared.so", RTLD_NOW);
    if (!libcxx) fprintf(stderr, "m0: libc++_shared.so: %s\n", dlerror());
    stubs = mmap(NULL, MAXIMP * 24, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    blocks = mmap(NULL, (size_t)MAXIMP * BLK, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const char *t = getenv("M0_TRAP");
    if (t && !strcmp(t, "continue")) strict = 0;
}

extern void m0_trap_entry(void);
void m0_trap(long idx, uint64_t lr, uint64_t x0) {
    static unsigned cnt[8192];
    unsigned c = idx >= 0 && idx < 8192 ? ++cnt[idx] : 1;
    if (!strict && c > 3 && (c & 1023)) return;   // first 3 calls, then every 1024th
    if (c > 3) fprintf(stderr, "m0: (call %u)\n", c);
    fprintf(stderr, "m0: UNIMPLEMENTED %s (%s) called, x0=%#llx\n", idx >= 0 && idx < nimp ? imp_name[idx] : "?",
            idx >= 0 && idx < nimp ? imp_lib[idx] : "?", (unsigned long long)x0);
    m0_describe("from", lr);
    if (strict) { fflush(stderr); abort(); }
}

static void *new_import(const char *lib, const char *sym, int kind) {
    for (int i = 0; i < nimp; i++) if (!strcmp(imp_name[i], sym)) return imp_addr[i];
    if (nimp >= MAXIMP) { fprintf(stderr, "m0: too many imports\n"); abort(); }
    int i = nimp++;
    imp_name[i] = sym; imp_lib[i] = lib; imp_kind[i] = kind;
    if (kind == 1) {
        uint32_t *s = stubs + i * 6;
        s[0] = 0xD2800000u | ((uint32_t)i << 5) | 17;   // movz x17, #i
        s[1] = 0x58000070u;                              // ldr x16, #12
        s[2] = 0xD61F0200u;                              // br x16
        s[3] = 0xD503201Fu;                              // nop
        *(uint64_t *)(s + 4) = (uint64_t)(uintptr_t)m0_trap_entry;
        __builtin___clear_cache((char *)s, (char *)(s + 6));
        imp_addr[i] = s;
    } else {
        imp_addr[i] = blocks + (size_t)i * BLK;
    }
    return imp_addr[i];
}

const char *m0_import_block_name(uint64_t a) {
    uint64_t b = (uint64_t)(uintptr_t)blocks, s = (uint64_t)(uintptr_t)stubs;
    if (a >= b && a < b + (uint64_t)MAXIMP * BLK) { int i = (int)((a - b) / BLK); return i < nimp ? imp_name[i] : NULL; }
    if (a >= s && a < s + MAXIMP * 24) { int i = (int)((a - s) / 24); return i < nimp ? imp_name[i] : NULL; }
    return NULL;
}

static int looks_like_data(const char *sym) {
    static const char *const pre[] = { "_OBJC_CLASS_$_", "_OBJC_METACLASS_$_", "__ZTV", "__ZTI", "__ZTS", "_kCF", "_NS",
        "__objc_empty_cache", "___stack_chk_guard", "___stdinp", "___stdoutp", "___stderrp", "__DefaultRuneLocale",
        "__NSConcrete", "__dispatch_main_q", "_mach_task_self_", "_kSec", "_kIO", "_MTL", "_CA", NULL };
    for (int i = 0; pre[i]; i++) if (!strncmp(sym, pre[i], strlen(pre[i]))) return 1;
    if (!strncmp(sym, "_$s", 3)) {                 // Swift: metadata/descriptors are data, functions end in F..
        size_t n = strlen(sym);
        const char *suf[] = { "Mn", "Mp", "MV", "Mc", "WP", "N", "Tl", "Tq", "Tn", "Tb", "MQ", "WV", "Ml", NULL };
        for (int i = 0; suf[i]; i++) { size_t k = strlen(suf[i]); if (n > k && !strcmp(sym + n - k, suf[i])) return 1; }
    }
    return 0;
}

static int nshim, npass, ncxx, ntrap, ndata, nobjc, ndyl;

void *m0_resolve(const char *lib, const char *sym, int lazy, int weak_import) {
    (void)weak_import;
    void *d = m0_dylib_sym(lib, sym);   // a loaded game dylib (FMOD, Bink) exports it
    if (d) { ndyl++; return d; }
    const struct m0_shim *s = shim_find(sym);
    if (s) { nshim++; return s->addr; }
    void *o = m0_objc_bind(sym);
    if (!o) o = m0_found_data(sym);
    if (o) { nobjc++; return o; }
    if (sym[0] == '_') {
        const char *c = sym + 1;
        int sys = !strcmp(lib, "libSystem.B.dylib");
        int cxx = !strcmp(lib, "libc++.1.dylib");
        if (cxx && libcxx && !strstr(c, "St3__1") && !strstr(c, "NSt3__1")) {  // std::__1 names differ (__ndk1)
            void *v = dlsym(libcxx, c);
            if (v) { ncxx++; return v; }
        }
        if (sys && !is_unsafe(c)) {
            void *v = dlsym(RTLD_DEFAULT, c);
            if (v) { npass++; return v; }
        }
    }
    int data = !lazy && looks_like_data(sym);
    if (data) ndata++; else ntrap++;
    return new_import(lib, sym, data ? 2 : 1);
}

void *m0_resolve_weak(const char *sym) {
    const struct m0_shim *s = shim_find(sym);
    return s ? s->addr : NULL;
}

void m0_imports_report(void) {
    fprintf(stderr, "m0: imports: %d from game dylibs, %d shims, %d objc classes/data, %d bionic passthrough, %d libc++abi, %d trap stubs, %d data blocks\n",
            ndyl, nshim, nobjc, npass, ncxx, ntrap, ndata);
    if (getenv("M0_LIST_UNRESOLVED"))
        for (int i = 0; i < nimp; i++) fprintf(stderr, "  %s %s (%s)\n", imp_kind[i] == 1 ? "stub" : "data", imp_name[i], imp_lib[i]);
}
