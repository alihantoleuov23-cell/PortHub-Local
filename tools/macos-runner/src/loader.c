// Minimal Mach-O arm64 executable loader for Android (milestone M0).
// Maps an MH_EXECUTE image, applies DYLD_INFO rebase/bind opcodes against our shims, sets up Darwin TLVs,
// runs the static initializers and calls main.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <dirent.h>
#include <malloc.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "m0.h"

#define LC_SEGMENT_64 0x19
#define LC_SYMTAB 0x2
#define LC_LOAD_DYLIB 0xc
#define LC_LOAD_WEAK_DYLIB 0x80000018
#define LC_REEXPORT_DYLIB 0x8000001f
#define LC_LAZY_LOAD_DYLIB 0x20
#define LC_LOAD_UPWARD_DYLIB 0x80000023
#define LC_DYLD_INFO 0x22
#define LC_DYLD_INFO_ONLY 0x80000022
#define LC_MAIN 0x80000028

struct mh64 { uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved; };
struct lc { uint32_t cmd, cmdsize; };
struct seg64 { uint32_t cmd, cmdsize; char segname[16]; uint64_t vmaddr, vmsize, fileoff, filesize; uint32_t maxprot, initprot, nsects, flags; };
struct sect64 { char sectname[16], segname[16]; uint64_t addr, size; uint32_t offset, align, reloff, nreloc, flags, r1, r2, r3; };
struct dyldinfo { uint32_t cmd, cmdsize, rebase_off, rebase_size, bind_off, bind_size, weak_bind_off, weak_bind_size, lazy_bind_off, lazy_bind_size, export_off, export_size; };
struct symtab_cmd { uint32_t cmd, cmdsize, symoff, nsyms, stroff, strsize; };
struct nlist64 { uint32_t n_strx; uint8_t n_type, n_sect; uint16_t n_desc; uint64_t n_value; };
struct dylib_cmd { uint32_t cmd, cmdsize, name_off, timestamp, cur, compat; };
struct entry_cmd { uint32_t cmd, cmdsize; uint64_t entryoff, stacksize; };

static uint8_t *file;
static size_t file_size;
static uint64_t img_lo, img_hi;   // unslid vm range (without __PAGEZERO)
static int64_t slide;
static struct seg64 *segs[16];
static int nsegs;
static const char *dylibs[64];
static int ndylibs;
static struct dyldinfo *dinfo;
static struct symtab_cmd *symtab;
static uint64_t entryoff;

uint8_t *m0_base;      // slid address of the __TEXT segment start
uint64_t m0_text_vm;   // unslid __TEXT vmaddr

static void die(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr); exit(1);
}

static void *vm(uint64_t a) { return (void *)(uintptr_t)(a + slide); }

static struct sect64 *find_sect(const char *seg, const char *sect) {
    for (int i = 0; i < nsegs; i++) {
        if (strncmp(segs[i]->segname, seg, 16)) continue;
        struct sect64 *s = (struct sect64 *)(segs[i] + 1);
        for (uint32_t j = 0; j < segs[i]->nsects; j++)
            if (!strncmp(s[j].sectname, sect, 16)) return &s[j];
    }
    return NULL;
}

void *m0_section(const char *seg, const char *sect, size_t *size) {
    struct sect64 *s = find_sect(seg, sect);
    if (!s) return NULL;
    if (size) *size = s->size;
    return vm(s->addr);
}

// ---------------------------------------------------------------- symbols (diagnostics)
struct dsym { uint64_t addr; const char *name; };
static struct dsym *dsyms;
static size_t ndsyms;
static int dsym_cmp(const void *a, const void *b) {
    uint64_t x = ((const struct dsym *)a)->addr, y = ((const struct dsym *)b)->addr;
    return x < y ? -1 : x > y;
}
static void load_symbols(void) {
    if (!symtab) return;
    struct nlist64 *nl = (struct nlist64 *)(file + symtab->symoff);
    const char *str = (const char *)(file + symtab->stroff);
    dsyms = calloc(symtab->nsyms, sizeof *dsyms);
    for (uint32_t i = 0; i < symtab->nsyms; i++) {
        if ((nl[i].n_type & 0x0e) != 0x0e || (nl[i].n_type & 0xe0)) continue; // N_SECT, not stab
        dsyms[ndsyms].addr = nl[i].n_value;
        dsyms[ndsyms].name = str + nl[i].n_strx;
        ndsyms++;
    }
    qsort(dsyms, ndsyms, sizeof *dsyms, dsym_cmp);
}
const char *m0_symbolize(uint64_t addr, uint64_t *off) {
    uint64_t a = addr - slide;
    if (a < img_lo || a >= img_hi || !ndsyms) return NULL;
    size_t lo = 0, hi = ndsyms;
    while (hi - lo > 1) { size_t mid = (lo + hi) / 2; if (dsyms[mid].addr <= a) lo = mid; else hi = mid; }
    if (dsyms[lo].addr > a) return NULL;
    *off = a - dsyms[lo].addr;
    return dsyms[lo].name;
}
void m0_describe(const char *what, uint64_t addr) {
    uint64_t off = 0;
    const char *n = m0_symbolize(addr, &off);
    if (n) fprintf(stderr, "  %s %#llx = image+%#llx %s+%#llx\n", what, (unsigned long long)addr,
                   (unsigned long long)(addr - slide - m0_text_vm), n, (unsigned long long)off);
    else {
        const char *imp = m0_import_block_name(addr), *dl = NULL;
        const char *dn = m0_dylib_describe(addr, &off, &dl);
        Dl_info di;
        if (dl) fprintf(stderr, "  %s %#llx = %s %s+%#llx\n", what, (unsigned long long)addr, dl, dn ? dn : "?", (unsigned long long)off);
        else if (imp) fprintf(stderr, "  %s %#llx = data block of import %s\n", what, (unsigned long long)addr, imp);
        else if (dladdr((void *)(uintptr_t)addr, &di) && di.dli_fname)
            fprintf(stderr, "  %s %#llx = %s %s+%#lx\n", what, (unsigned long long)addr, di.dli_fname,
                    di.dli_sname ? di.dli_sname : "?", (long)(addr - (uint64_t)(uintptr_t)(di.dli_saddr ? di.dli_saddr : di.dli_fbase)));
        else fprintf(stderr, "  %s %#llx\n", what, (unsigned long long)addr);
    }
}

static void on_fault(int sig, siginfo_t *si, void *uc_) {
    ucontext_t *uc = uc_;
    mcontext_t *m = &uc->uc_mcontext;
    fprintf(stderr, "\n*** signal %d at fault addr %p (thread %d)\n", sig, si->si_addr, gettid());
    m0_describe("pc", m->pc);
    m0_describe("lr", m->regs[30]);
    for (int i = 0; i < 8; i++) fprintf(stderr, "  x%d=%#llx", i, (unsigned long long)m->regs[i]);
    fprintf(stderr, "\n  sp=%#llx fp=%#llx\n", (unsigned long long)m->sp, (unsigned long long)m->regs[29]);
    // walk the frame chain
    uint64_t fp = m->regs[29];
    for (int i = 0; i < 24 && fp && !(fp & 7); i++) {
        uint64_t *f = (uint64_t *)(uintptr_t)fp;
        if (msync((void *)(uintptr_t)(fp & ~0xfffull), 4096, MS_ASYNC)) break;
        char what[16]; snprintf(what, sizeof what, "#%d", i);
        m0_describe(what, f[1]);
        fp = f[0];
    }
    fflush(stderr);
    signal(sig, SIG_DFL);
    raise(sig);
}

// debug: H2_STACKS=s[,s2...] dumps every thread's stack (pc, lr, frame chain) at those seconds after start
static pthread_mutex_t stk_lk = PTHREAD_MUTEX_INITIALIZER;
static void on_stack(int sig, siginfo_t *si, void *uc_) {
    (void)sig; (void)si;
    mcontext_t *m = &((ucontext_t *)uc_)->uc_mcontext;
    pthread_mutex_lock(&stk_lk);
    char nm[32] = "?"; pthread_getname_np(pthread_self(), nm, sizeof nm);
    fprintf(stderr, "--- thread %d (%s)\n", gettid(), nm);
    m0_describe("pc", m->pc); m0_describe("lr", m->regs[30]);
    uint64_t fp = m->regs[29];
    for (int i = 0; i < 20 && fp && !(fp & 7); i++) {
        uint64_t *f = (uint64_t *)(uintptr_t)fp;
        if (msync((void *)(uintptr_t)(fp & ~0xfffull), 4096, MS_ASYNC)) break;
        char what[16]; snprintf(what, sizeof what, "#%d", i);
        m0_describe(what, f[1]);
        fp = f[0];
    }
    fflush(stderr);
    pthread_mutex_unlock(&stk_lk);
}
static void *stack_timer(void *arg) {
    const char *q = arg;
    double last = 0;
    while (q && *q) {
        double t = atof(q);
        usleep((useconds_t)((t - last) * 1e6)); last = t;
        fprintf(stderr, "\n===== thread stacks at %.0f s =====\n", t);
        DIR *d = opendir("/proc/self/task");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            int tid = atoi(e->d_name);
            if (tid <= 0 || tid == gettid()) continue;
            syscall(SYS_tgkill, getpid(), tid, SIGURG);
            usleep(20000);
        }
        if (d) closedir(d);
        usleep(200000);
        {
            char l[256]; FILE *st = fopen("/proc/self/status", "r"); long rss0 = 0, rss1 = 0;
            while (st && fgets(l, sizeof l, st)) if (!strncmp(l, "VmRSS:", 6)) rss0 = atol(l + 6);
            if (st) fclose(st);
            mallopt(M_PURGE_ALL, 0);
            st = fopen("/proc/self/status", "r");
            while (st && fgets(l, sizeof l, st)) if (!strncmp(l, "VmRSS:", 6)) rss1 = atol(l + 6);
            if (st) fclose(st);
            fprintf(stderr, "===== RSS %ld MB -> after M_PURGE_ALL %ld MB =====\n", rss0 >> 10, rss1 >> 10);
            extern void m0_objc_stats(void); m0_objc_stats();
        }
        q = strchr(q, ','); if (q) q++;
    }
    return NULL;
}

// ---------------------------------------------------------------- opcode readers
static uint64_t uleb(const uint8_t **p) {
    uint64_t r = 0; int s = 0; uint8_t b;
    do { b = *(*p)++; r |= (uint64_t)(b & 0x7f) << s; s += 7; } while (b & 0x80);
    return r;
}
static int64_t sleb(const uint8_t **p) {
    int64_t r = 0; int s = 0; uint8_t b;
    do { b = *(*p)++; r |= (int64_t)(b & 0x7f) << s; s += 7; } while (b & 0x80);
    if (s < 64 && (b & 0x40)) r |= -(1ll << s);
    return r;
}

static uint64_t seg_addr(int seg, uint64_t off) {
    if (seg >= nsegs) die("bad segment index %d", seg);
    return segs[seg]->vmaddr + off;
}

static size_t nrebases;
static void do_rebase(void) {
    if (!dinfo || !dinfo->rebase_size) return;
    const uint8_t *p = file + dinfo->rebase_off, *end = p + dinfo->rebase_size;
    int seg = 0; uint64_t off = 0;
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
        case 0x00: return;                                   // DONE
        case 0x10: break;                                    // SET_TYPE_IMM (pointer only)
        case 0x20: seg = imm; off = uleb(&p); break;         // SET_SEGMENT_AND_OFFSET_ULEB
        case 0x30: off += uleb(&p); break;                   // ADD_ADDR_ULEB
        case 0x40: off += imm * 8; break;                    // ADD_ADDR_IMM_SCALED
        case 0x50: for (int i = 0; i < imm; i++) { *(uint64_t *)vm(seg_addr(seg, off)) += slide; off += 8; nrebases++; } break;
        case 0x60: { uint64_t n = uleb(&p); for (uint64_t i = 0; i < n; i++) { *(uint64_t *)vm(seg_addr(seg, off)) += slide; off += 8; nrebases++; } } break;
        case 0x70: *(uint64_t *)vm(seg_addr(seg, off)) += slide; nrebases++; off += 8 + uleb(&p); break;
        case 0x80: { uint64_t n = uleb(&p), skip = uleb(&p);
                     for (uint64_t i = 0; i < n; i++) { *(uint64_t *)vm(seg_addr(seg, off)) += slide; nrebases++; off += 8 + skip; } } break;
        default: die("unknown rebase opcode %#x", b);
        }
    }
}

static size_t nbinds;
// kind: 0 = normal, 1 = weak, 2 = lazy
static void do_bind(uint32_t boff, uint32_t bsize, int kind) {
    if (!bsize) return;
    const uint8_t *p = file + boff, *end = p + bsize;
    int seg = 0, ord = 0, flags = 0; uint64_t off = 0; int64_t addend = 0; const char *sym = NULL;
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
        case 0x00: if (kind == 2) break; else return;        // DONE (lazy streams use DONE as separator)
        case 0x10: ord = imm; break;                         // SET_DYLIB_ORDINAL_IMM
        case 0x20: ord = (int)uleb(&p); break;               // SET_DYLIB_ORDINAL_ULEB
        case 0x30: ord = imm ? (int)(int8_t)(0xf0 | imm) : 0; break; // SET_DYLIB_SPECIAL_IMM
        case 0x40: flags = imm; sym = (const char *)p; p += strlen(sym) + 1; break; // SET_SYMBOL_TRAILING_FLAGS_IMM
        case 0x50: break;                                    // SET_TYPE_IMM
        case 0x60: addend = sleb(&p); break;                 // SET_ADDEND_SLEB
        case 0x70: seg = imm; off = uleb(&p); break;         // SET_SEGMENT_AND_OFFSET_ULEB
        case 0x80: off += uleb(&p); break;                   // ADD_ADDR_ULEB
        case 0x90:                                           // DO_BIND
        case 0xa0:                                           // DO_BIND_ADD_ADDR_ULEB
        case 0xb0: {                                         // DO_BIND_ADD_ADDR_IMM_SCALED
            uint64_t *slot = vm(seg_addr(seg, off));
            if (kind == 1) {
                // weak bind: only libc++ new/delete style overrides; keep what the image has unless we provide it
                void *v = m0_resolve_weak(sym);
                if (v) *slot = (uint64_t)(uintptr_t)v + addend;
            } else {
                const char *lib = (ord > 0 && ord <= ndylibs) ? dylibs[ord - 1] : "?";
                *slot = (uint64_t)(uintptr_t)m0_resolve(lib, sym, kind == 2, (flags & 1) != 0) + addend;
            }
            nbinds++;
            off += 8;
            if (op == 0xa0) off += uleb(&p);
            if (op == 0xb0) off += imm * 8;
        } break;
        case 0xc0: { uint64_t n = uleb(&p), skip = uleb(&p);  // DO_BIND_ULEB_TIMES_SKIPPING_ULEB
            for (uint64_t i = 0; i < n; i++) {
                uint64_t *slot = vm(seg_addr(seg, off));
                const char *lib = (ord > 0 && ord <= ndylibs) ? dylibs[ord - 1] : "?";
                *slot = (uint64_t)(uintptr_t)m0_resolve(lib, sym, kind == 2, (flags & 1) != 0) + addend;
                nbinds++;
                off += 8 + skip;
            } } break;
        default: die("unknown bind opcode %#x", b);
        }
    }
}

// ---------------------------------------------------------------- TLV
struct tlv_desc { void *(*thunk)(struct tlv_desc *); uint64_t key; uint64_t offset; };
static uint8_t *tlv_template; static size_t tlv_init_size, tlv_total_size;
static pthread_key_t tlv_key;
void *m0_tlv_get(struct tlv_desc *);
void *m0_tlv_get_c(struct tlv_desc *d) {
    uint8_t *blk = pthread_getspecific(tlv_key);
    if (!blk) {
        blk = calloc(1, tlv_total_size ? tlv_total_size : 16);
        memcpy(blk, tlv_template, tlv_init_size);
        pthread_setspecific(tlv_key, blk);
    }
    return blk + d->offset;
}
static void setup_tlv(void) {
    struct sect64 *tv = find_sect("__DATA", "__thread_vars");
    struct sect64 *td = find_sect("__DATA", "__thread_data");
    struct sect64 *tb = find_sect("__DATA", "__thread_bss");
    if (!tv) return;
    uint64_t start = td ? td->addr : (tb ? tb->addr : 0);
    uint64_t end = tb ? tb->addr + tb->size : (td ? td->addr + td->size : 0);
    tlv_total_size = end - start;
    tlv_init_size = td ? td->size : 0;
    tlv_template = malloc(tlv_init_size + 1);
    if (td) memcpy(tlv_template, file + td->offset, td->size);
    pthread_key_create(&tlv_key, free);
    struct tlv_desc *d = vm(tv->addr);
    size_t n = tv->size / sizeof *d;
    for (size_t i = 0; i < n; i++) d[i].thunk = m0_tlv_get;
    fprintf(stderr, "m0: %zu TLVs, %zu bytes per thread\n", n, tlv_total_size);
}

// ---------------------------------------------------------------- main
static int prot(uint32_t p) { return (p & 1 ? PROT_READ : 0) | (p & 2 ? PROT_WRITE : 0) | (p & 4 ? PROT_EXEC : 0); }

long m0_main_tid;
int main(int argc, char **argv, char **envp) {
    m0_main_tid = gettid();
    // scudo keeps freed pages resident by default; loading churns through gigabytes, so release them after 1 s
    mallopt(M_DECAY_TIME, 1);
    if (argc < 2) die("usage: %s <mach-o executable> [args]", argv[0]);
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGILL, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL); sigaction(SIGTRAP, &sa, NULL);
    if (getenv("H2_STACKS")) {
        struct sigaction ss = {0}; ss.sa_sigaction = on_stack; ss.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGURG, &ss, NULL);
        pthread_t th; pthread_create(&th, NULL, stack_timer, (void *)getenv("H2_STACKS"));
    }

    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) die("open %s: %s", argv[1], strerror(errno));
    struct stat st; fstat(fd, &st); file_size = st.st_size;
    file = mmap(NULL, file_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (file == MAP_FAILED) die("mmap file");
    struct mh64 *mh = (struct mh64 *)file;
    if (mh->magic != 0xfeedfacf || mh->cputype != 0x0100000c) die("not an arm64 Mach-O (magic %#x cpu %#x)", mh->magic, mh->cputype);
    if (mh->filetype != 2) die("not MH_EXECUTE");

    img_lo = ~0ull; img_hi = 0;
    struct lc *c = (struct lc *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++, c = (struct lc *)((uint8_t *)c + c->cmdsize)) {
        switch (c->cmd) {
        case LC_SEGMENT_64: {
            struct seg64 *s = (struct seg64 *)c;
            segs[nsegs++] = s;
            if (!strcmp(s->segname, "__PAGEZERO")) break;
            if (s->vmaddr < img_lo) img_lo = s->vmaddr;
            if (s->vmaddr + s->vmsize > img_hi) img_hi = s->vmaddr + s->vmsize;
            if (!strcmp(s->segname, "__TEXT")) m0_text_vm = s->vmaddr;
        } break;
        case LC_LOAD_DYLIB: case LC_LOAD_WEAK_DYLIB: case LC_REEXPORT_DYLIB: case LC_LAZY_LOAD_DYLIB: case LC_LOAD_UPWARD_DYLIB: {
            struct dylib_cmd *d = (struct dylib_cmd *)c;
            const char *n = (const char *)c + d->name_off;
            const char *b = strrchr(n, '/');
            dylibs[ndylibs++] = b ? b + 1 : n;
        } break;
        case LC_DYLD_INFO: case LC_DYLD_INFO_ONLY: dinfo = (struct dyldinfo *)c; break;
        case LC_SYMTAB: symtab = (struct symtab_cmd *)c; break;
        case LC_MAIN: entryoff = ((struct entry_cmd *)c)->entryoff; break;
        }
    }
    if (!dinfo) die("no LC_DYLD_INFO (chained fixups not supported yet)");

    size_t span = img_hi - img_lo;
    void *want = (void *)(uintptr_t)img_lo;
    uint8_t *mem = mmap(want, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mem == MAP_FAILED || mem != want) {
        if (mem != MAP_FAILED) munmap(mem, span);
        mem = mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) die("mmap image %zu bytes", span);
    }
    slide = (int64_t)((uintptr_t)mem - img_lo);
    m0_base = vm(m0_text_vm);
    for (int i = 0; i < nsegs; i++) {
        struct seg64 *s = segs[i];
        if (!strcmp(s->segname, "__PAGEZERO") || !s->filesize) continue;
        memcpy(vm(s->vmaddr), file + s->fileoff, s->filesize);
    }
    fprintf(stderr, "m0: image %#llx-%#llx mapped at %p (slide %#llx), %d dylibs\n",
            (unsigned long long)img_lo, (unsigned long long)img_hi, mem, (long long)slide, ndylibs);

    load_symbols();
    m0_imports_init();
    // the game's own FMOD and Bink dylibs (from its Frameworks folder), loaded before the game binds to them
    if (!getenv("H2_NO_DYLIBS")) {
        static const char *const want[] = { "libfmod.dylib", "libfmodstudio.dylib", "libBink2MacArm64.dylib", NULL };
        for (int i = 0; i < ndylibs; i++) for (int w = 0; want[w]; w++) if (!strcmp(dylibs[i], want[w])) m0_dylib_load(want[w]);
    }
    do_rebase();
    do_bind(dinfo->bind_off, dinfo->bind_size, 0);
    do_bind(dinfo->lazy_bind_off, dinfo->lazy_bind_size, 2);
    do_bind(dinfo->weak_bind_off, dinfo->weak_bind_size, 1);
    fprintf(stderr, "m0: %zu rebases, %zu binds\n", nrebases, nbinds);
    m0_imports_report();
    setup_tlv();
    m0_objc_image();

    for (int i = 0; i < nsegs; i++) {
        struct seg64 *s = segs[i];
        if (!strcmp(s->segname, "__PAGEZERO")) continue;
        int p = prot(s->initprot);
        if (!strcmp(s->segname, "__DATA_CONST")) p = PROT_READ | PROT_WRITE; // keep writable (objc fixups)
        if (mprotect(vm(s->vmaddr), (s->vmsize + 4095) & ~4095ull, p)) die("mprotect %s", s->segname);
    }
    __builtin___clear_cache((char *)m0_base, (char *)m0_base + segs[1]->vmsize);

    // Darwin main/initializer arguments: argv[0] is the executable path.
    int dargc = argc - 1;
    char **dargv = argv + 1;
    static const char *apple[] = { "executable_path=", NULL, NULL };
    struct { void *mh; int *argc; char ***argv; char ***envp; char **progname; } progvars;
    progvars.mh = m0_base; progvars.argc = &dargc; progvars.argv = &dargv; progvars.envp = &envp;
    char *pn = dargv[0]; progvars.progname = &pn;

    struct sect64 *ini = find_sect("__DATA_CONST", "__mod_init_func");
    if (!ini) ini = find_sect("__DATA", "__mod_init_func");
    if (ini) {
        typedef void (*initfn)(int, char **, char **, const char **, void *);
        initfn *f = vm(ini->addr);
        size_t n = ini->size / 8;
        fprintf(stderr, "m0: running %zu initializers\n", n);
        for (size_t i = 0; i < n; i++) {
            if (getenv("M0_VERBOSE")) m0_describe("init", (uint64_t)(uintptr_t)f[i]);
            f[i](dargc, dargv, envp, apple, &progvars);
        }
    }
    fprintf(stderr, "m0: initializers done\n");
    if (getenv("M0_STOP_BEFORE_MAIN")) { fprintf(stderr, "m0: reached main at %p (stopping)\n", m0_base + entryoff); return 0; }
    int (*dmain)(int, char **, char **, const char **) = (void *)(m0_base + entryoff);
    fprintf(stderr, "m0: calling main at image+%#llx\n", (unsigned long long)entryoff);
    int r = dmain(dargc, dargv, envp, apple);
    fprintf(stderr, "m0: main returned %d\n", r);
    return r;
}
