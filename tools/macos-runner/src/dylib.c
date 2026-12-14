// Loads the game's own Mach-O arm64 dylibs (FMOD, Bink) next to the main image: maps them, applies
// DYLD_INFO rebases/binds (imports go to our shims or to other loaded dylibs), looks up exports via the
// export trie, runs their initializers.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "m0.h"

struct mh64 { uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved; };
struct lc { uint32_t cmd, cmdsize; };
struct seg64 { uint32_t cmd, cmdsize; char segname[16]; uint64_t vmaddr, vmsize, fileoff, filesize; uint32_t maxprot, initprot, nsects, flags; };
struct sect64 { char sectname[16], segname[16]; uint64_t addr, size; uint32_t offset, align, reloff, nreloc, flags, r1, r2, r3; };
struct dyldinfo { uint32_t cmd, cmdsize, rebase_off, rebase_size, bind_off, bind_size, weak_bind_off, weak_bind_size, lazy_bind_off, lazy_bind_size, export_off, export_size; };
struct symtab_cmd { uint32_t cmd, cmdsize, symoff, nsyms, stroff, strsize; };
struct nlist64 { uint32_t n_strx; uint8_t n_type, n_sect; uint16_t n_desc; uint64_t n_value; };
struct dylib_cmd { uint32_t cmd, cmdsize, name_off, timestamp, cur, compat; };

struct dimg {
    char name[64];
    uint8_t *file; size_t fsize;
    uint8_t *mem; uint64_t lo, hi; int64_t slide;
    struct seg64 *segs[16]; int nsegs;
    const char *deps[32]; int ndeps;
    struct dyldinfo *di; struct symtab_cmd *st;
};
static struct dimg g_img[8];
static int g_nimg;
static char g_dir[512];

static void *dvm(struct dimg *m, uint64_t a) { return (void *)(uintptr_t)(a + m->slide); }
static uint64_t uleb(const uint8_t **p) { uint64_t r = 0; int s = 0; uint8_t b; do { b = *(*p)++; r |= (uint64_t)(b & 0x7f) << s; s += 7; } while (b & 0x80); return r; }
static int64_t sleb(const uint8_t **p) {
    int64_t r = 0; int s = 0; uint8_t b;
    do { b = *(*p)++; r |= (int64_t)(b & 0x7f) << s; s += 7; } while (b & 0x80);
    if (s < 64 && (b & 0x40)) r |= -(1ll << s);
    return r;
}

// ---- export trie
static void *trie_find(struct dimg *m, const char *sym) {
    if (!m->di || !m->di->export_size) return NULL;
    const uint8_t *start = m->file + m->di->export_off, *end = start + m->di->export_size, *p = start;
    const char *s = sym;
    for (;;) {
        if (p >= end) return NULL;
        uint64_t tsize = uleb(&p);
        if (!*s && tsize) {
            uint64_t flags = uleb(&p);
            if (flags & 8) return NULL;                    // re-export: not used by these libraries
            uint64_t off = uleb(&p);
            return m->mem - m->lo + off;                   // offset from the image base (__TEXT at lo)
        }
        p += tsize;
        uint8_t nkids = *p++;
        const uint8_t *next = NULL;
        for (int i = 0; i < nkids; i++) {
            const char *e = (const char *)p; size_t n = strlen(e);
            p += n + 1;
            uint64_t node = uleb(&p);
            if (!next && !strncmp(s, e, n)) { s += n; next = start + node; }
        }
        if (!next) return NULL;
        p = next;
    }
}

static struct dimg *find_img(const char *name) {
    for (int i = 0; i < g_nimg; i++) if (!strcmp(g_img[i].name, name)) return &g_img[i];
    return NULL;
}
void *m0_dylib_sym(const char *lib, const char *sym) {
    struct dimg *m = find_img(lib);
    return m ? trie_find(m, sym) : NULL;
}

static uint64_t seg_addr(struct dimg *m, int seg, uint64_t off) {
    if (seg >= m->nsegs) { fprintf(stderr, "m0: dylib %s: bad segment %d\n", m->name, seg); abort(); }
    return m->segs[seg]->vmaddr + off;
}
static void rebase(struct dimg *m) {
    if (!m->di->rebase_size) return;
    const uint8_t *p = m->file + m->di->rebase_off, *end = p + m->di->rebase_size;
    int seg = 0; uint64_t off = 0;
#define RB() do { *(uint64_t *)dvm(m, seg_addr(m, seg, off)) += m->slide; } while (0)
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
        case 0x00: return;
        case 0x10: break;
        case 0x20: seg = imm; off = uleb(&p); break;
        case 0x30: off += uleb(&p); break;
        case 0x40: off += imm * 8; break;
        case 0x50: for (int i = 0; i < imm; i++) { RB(); off += 8; } break;
        case 0x60: { uint64_t n = uleb(&p); for (uint64_t i = 0; i < n; i++) { RB(); off += 8; } } break;
        case 0x70: RB(); off += 8 + uleb(&p); break;
        case 0x80: { uint64_t n = uleb(&p), skip = uleb(&p); for (uint64_t i = 0; i < n; i++) { RB(); off += 8 + skip; } } break;
        default: fprintf(stderr, "m0: dylib %s: rebase opcode %#x\n", m->name, b); abort();
        }
    }
#undef RB
}

static void *bind_target(struct dimg *m, int ord, const char *sym, int lazy, int weak) {
    if (ord == 0) { void *v = trie_find(m, sym); if (v) return v; }
    const char *lib = ord > 0 && ord <= m->ndeps ? m->deps[ord - 1] : "?";
    void *v = m0_dylib_sym(lib, sym);
    if (v) return v;
    return m0_resolve(lib, sym, lazy, weak);
}
static void bind(struct dimg *m, uint32_t boff, uint32_t bsize, int kind) {
    if (!bsize) return;
    const uint8_t *p = m->file + boff, *end = p + bsize;
    int seg = 0, ord = 0, flags = 0; uint64_t off = 0; int64_t addend = 0; const char *sym = NULL;
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
        case 0x00: if (kind == 2) break; else return;
        case 0x10: ord = imm; break;
        case 0x20: ord = (int)uleb(&p); break;
        case 0x30: ord = imm ? (int)(int8_t)(0xf0 | imm) : 0; break;
        case 0x40: flags = imm; sym = (const char *)p; p += strlen(sym) + 1; break;
        case 0x50: break;
        case 0x60: addend = sleb(&p); break;
        case 0x70: seg = imm; off = uleb(&p); break;
        case 0x80: off += uleb(&p); break;
        case 0x90: case 0xa0: case 0xb0: {
            uint64_t *slot = dvm(m, seg_addr(m, seg, off));
            if (kind == 1) { void *v = m0_resolve_weak(sym); if (v) *slot = (uint64_t)(uintptr_t)v + addend; }
            else *slot = (uint64_t)(uintptr_t)bind_target(m, ord, sym, kind == 2, flags & 1) + addend;
            off += 8;
            if (op == 0xa0) off += uleb(&p);
            if (op == 0xb0) off += imm * 8;
        } break;
        case 0xc0: { uint64_t n = uleb(&p), skip = uleb(&p);
            for (uint64_t i = 0; i < n; i++) {
                uint64_t *slot = dvm(m, seg_addr(m, seg, off));
                *slot = (uint64_t)(uintptr_t)bind_target(m, ord, sym, kind == 2, flags & 1) + addend;
                off += 8 + skip;
            } } break;
        default: fprintf(stderr, "m0: dylib %s: bind opcode %#x\n", m->name, b); abort();
        }
    }
}

static struct sect64 *dsect(struct dimg *m, const char *seg, const char *sect) {
    for (int i = 0; i < m->nsegs; i++) {
        struct seg64 *s = m->segs[i];
        if (strncmp(s->segname, seg, 16)) continue;
        struct sect64 *x = (struct sect64 *)(s + 1);
        for (uint32_t j = 0; j < s->nsects; j++) if (!strncmp(x[j].sectname, sect, 16)) return &x[j];
    }
    return NULL;
}

static int prot(uint32_t p) { return (p & 1 ? PROT_READ : 0) | (p & 2 ? PROT_WRITE : 0) | (p & 4 ? PROT_EXEC : 0); }

// loads <dir>/<name> (and the @rpath dylibs it depends on); returns 0 on success
int m0_dylib_load(const char *name) {
    if (find_img(name)) return 0;
    if (g_nimg >= 8) return -1;
    if (!g_dir[0]) {
        const char *d = getenv("H2_FRAMEWORKS");
        if (d) snprintf(g_dir, sizeof g_dir, "%s", d);
        else snprintf(g_dir, sizeof g_dir, "%s/Hades II.app/Contents/Frameworks", getenv("H2_ROOT") ? getenv("H2_ROOT") : ".");
    }
    char path[640]; snprintf(path, sizeof path, "%s/%s", g_dir, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { fprintf(stderr, "m0: dylib %s not found\n", path); return -1; }
    struct stat sb; fstat(fd, &sb);
    struct dimg *m = &g_img[g_nimg];
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name);
    m->fsize = sb.st_size;
    m->file = mmap(NULL, m->fsize, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m->fsize > 8 && m->file[0] == 0xca && m->file[1] == 0xfe && m->file[2] == 0xba && m->file[3] == 0xbe) {   // universal: pick arm64
        uint32_t n = __builtin_bswap32(*(uint32_t *)(m->file + 4));
        for (uint32_t i = 0; i < n; i++) {
            uint32_t *fa = (uint32_t *)(m->file + 8 + i * 20);   // cputype, cpusubtype, offset, size, align (big endian)
            if (__builtin_bswap32(fa[0]) == 0x0100000c) { m->file += __builtin_bswap32(fa[2]); m->fsize = __builtin_bswap32(fa[3]); break; }
        }
    }
    struct mh64 *mh = (struct mh64 *)m->file;
    if (mh->magic != 0xfeedfacf || mh->cputype != 0x0100000c || mh->filetype != 6) { fprintf(stderr, "m0: %s: not an arm64 dylib\n", path); return -1; }
    m->lo = ~0ull;
    struct lc *c = (struct lc *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++, c = (struct lc *)((uint8_t *)c + c->cmdsize)) {
        switch (c->cmd) {
        case 0x19: { struct seg64 *s = (struct seg64 *)c; m->segs[m->nsegs++] = s;
                     if (s->vmaddr < m->lo) m->lo = s->vmaddr;
                     if (s->vmaddr + s->vmsize > m->hi) m->hi = s->vmaddr + s->vmsize; } break;
        case 0xc: case 0x80000018: case 0x8000001f: case 0x20: case 0x80000023: {
            const char *n = (const char *)c + ((struct dylib_cmd *)c)->name_off, *b = strrchr(n, '/');
            m->deps[m->ndeps++] = b ? b + 1 : n; } break;
        case 0x22: case 0x80000022: m->di = (struct dyldinfo *)c; break;
        case 0x2: m->st = (struct symtab_cmd *)c; break;
        }
    }
    if (!m->di) { fprintf(stderr, "m0: %s: no LC_DYLD_INFO\n", path); return -1; }
    size_t span = (m->hi - m->lo + 0xffff) & ~0xffffull;
    m->mem = mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    m->slide = (int64_t)((uintptr_t)m->mem - m->lo);
    for (int i = 0; i < m->nsegs; i++) if (m->segs[i]->filesize && strcmp(m->segs[i]->segname, "__LINKEDIT"))
        memcpy(dvm(m, m->segs[i]->vmaddr), m->file + m->segs[i]->fileoff, m->segs[i]->filesize);
    g_nimg++;
    fprintf(stderr, "m0: dylib %s mapped at %p (%zu KB)\n", name, m->mem, span >> 10);
    // dependencies that ship next to it (@rpath) first, so binds can find their exports
    for (int i = 0; i < m->ndeps; i++) {
        if (!strcmp(m->deps[i], name)) continue;
        char p2[640]; snprintf(p2, sizeof p2, "%s/%s", g_dir, m->deps[i]);
        if (!access(p2, R_OK)) m0_dylib_load(m->deps[i]);
    }
    rebase(m);
    bind(m, m->di->bind_off, m->di->bind_size, 0);
    bind(m, m->di->lazy_bind_off, m->di->lazy_bind_size, 2);
    bind(m, m->di->weak_bind_off, m->di->weak_bind_size, 1);
    for (int i = 0; i < m->nsegs; i++) {
        struct seg64 *s = m->segs[i];
        if (!strcmp(s->segname, "__LINKEDIT")) continue;
        int p = prot(s->initprot);
        if (!strcmp(s->segname, "__DATA_CONST")) p = PROT_READ | PROT_WRITE;
        mprotect(dvm(m, s->vmaddr), (s->vmsize + 4095) & ~4095ull, p);
        if (p & PROT_EXEC) __builtin___clear_cache((char *)dvm(m, s->vmaddr), (char *)dvm(m, s->vmaddr + s->vmsize));
    }
    // initializers
    struct sect64 *ini = dsect(m, "__DATA_CONST", "__mod_init_func");
    if (!ini) ini = dsect(m, "__DATA", "__mod_init_func");
    if (ini) {
        typedef void (*initfn)(int, char **, char **, const char **, void *);
        initfn *f = dvm(m, ini->addr);
        static char *argv0[] = { "Hades II", NULL }; static char *envp0[] = { NULL }; static const char *apple[] = { "executable_path=", NULL };
        for (size_t i = 0; i < ini->size / 8; i++) f[i](1, argv0, envp0, apple, NULL);
        fprintf(stderr, "m0: dylib %s: %zu initializers run\n", name, (size_t)(ini->size / 8));
    }
    return 0;
}

// symbolization for crash reports: nearest symtab symbol inside a loaded dylib
const char *m0_dylib_describe(uint64_t a, uint64_t *off, const char **lib) {
    for (int k = 0; k < g_nimg; k++) {
        struct dimg *m = &g_img[k];
        uint64_t base = (uint64_t)(uintptr_t)m->mem;
        if (a < base || a >= base + (m->hi - m->lo)) continue;
        *lib = m->name;
        uint64_t u = a - m->slide, best = 0; const char *bn = NULL;
        if (m->st) {
            struct nlist64 *nl = (struct nlist64 *)(m->file + m->st->symoff);
            const char *str = (const char *)m->file + m->st->stroff;
            for (uint32_t i = 0; i < m->st->nsyms; i++)
                if ((nl[i].n_type & 0x0e) == 0x0e && nl[i].n_value <= u && nl[i].n_value >= best) { best = nl[i].n_value; bn = str + nl[i].n_strx; }
        }
        *off = bn ? u - best : u - m->lo;
        return bn;
    }
    return NULL;
}
