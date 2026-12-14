#include "shim.h"
#include <malloc.h>
#include <errno.h>
#include <ctype.h>
#include <locale.h>
#include <wctype.h>

static unsigned initialized;

static u64 run_initializers(void **first, void **last, int check)
{
    for (; first < last; ++first) {
        if (!*first) continue;
        u32 result = bx_call(*first, 0);
        if (check && result) return result;
        ++initialized;
    }
    fprintf(stderr, "[hades] completed %u initializers\n", initialized);
    return 0;
}

static u64 init_c(void **a, void **b) { return run_initializers(a, b, 1); }
static u64 init_cpp(void **a, void **b) { return run_initializers(a, b, 0); }

typedef struct { void **first, **next, **end; } exits_t;
static int init_exits(exits_t *t)
{
    *t = (exits_t){0};
    return 0;
}

static int register_exit(exits_t *t, void *fn)
{
    if (t->next == t->end) {
        size_t used = t->first ? (size_t)(t->next - t->first) : 0;
        size_t capacity = used ? 2 * used : 32;
        void **p = reallocarray(t->first, capacity, sizeof *p);
        if (!p) return -1;
        t->first = p;
        t->next = p + used;
        t->end = p + capacity;
    }
    *t->next++ = fn;
    return 0;
}

static int execute_exits(exits_t *t)
{
    while (t->next != t->first) {
        void *fn = *--t->next;
        if (fn) bx_call(fn, 0);
    }
    free(t->first);
    return init_exits(t);
}

static void *aligned_malloc(size_t n, size_t alignment)
{
    void *p = NULL;
    if (posix_memalign(&p, alignment < sizeof p ? sizeof p : alignment, n)) return NULL;
    return p;
}

static void *aligned_resize(void *p, size_t n, size_t alignment)
{
    if (!n) { free(p); return NULL; }
    void *next = aligned_malloc(n, alignment);
    if (next && p) {
        size_t size = malloc_usable_size(p);
        memcpy(next, p, n < size ? n : size);
        free(p);
    }
    return next;
}

static int *get_errno_ptr(void) { return &errno; }

#define API(dll, name, fn) {dll, name, (void *)(fn), 0}
#define CRT(module, name, fn) API("api-ms-win-crt-" module "-l1-1-0.dll", name, fn)
#define VC(fn) API("VCRUNTIME140.dll", #fn, fn)
#define STRING(fn) CRT("string", #fn, fn)
void *checked_move(void *, const void *, size_t);
bx_import_t hades_crt[] = {
    CRT("runtime", "_initterm_e", init_c),
    CRT("runtime", "_initterm", init_cpp),
    CRT("runtime", "_initialize_onexit_table", init_exits),
    CRT("runtime", "_register_onexit_function", register_exit),
    CRT("runtime", "_execute_onexit_table", execute_exits),
    CRT("runtime", "_errno", get_errno_ptr),
    CRT("heap", "malloc", malloc), CRT("heap", "calloc", calloc),
    CRT("heap", "realloc", realloc), CRT("heap", "free", free),
    CRT("heap", "_msize", malloc_usable_size),
    CRT("heap", "_aligned_malloc", aligned_malloc),
    CRT("heap", "_aligned_free", free),
    CRT("heap", "_aligned_realloc", aligned_resize),
    VC(memcpy), API("VCRUNTIME140.dll", "memmove", checked_move), VC(memset), VC(memchr), VC(memcmp),
    VC(strchr), VC(strrchr), VC(strstr),
    STRING(strlen), STRING(strcmp), STRING(strncmp), STRING(strcpy), STRING(strncpy),
    STRING(strcat), STRING(strcspn), STRING(strspn), STRING(strpbrk),
    CRT("string", "_stricmp", strcasecmp), CRT("string", "_strnicmp", strncasecmp),
    {0}
};

// MS x64 jump buffer. Only the nonvolatile registers survive longjmp.
// The two offsets match the Win64 CONTEXT populated by bx_capture.
typedef struct {
    u64 frame, rbx, rsp, rbp, rsi, rdi, r12, r13, r14, r15, rip;
    u32 mxcsr;
    uint16_t fp_control, spare;
    uint8_t xmm[10][16];
} jump_t;
_Static_assert(sizeof(jump_t) == 256, "Win64 jump buffer size");

static int save_jump(jump_t *j, u64 frame)
{
    u64 ctx[0x4d0 / 8];
    bx_capture(ctx);
    u64 *r = ctx + 0x78 / 8;
    *j = (jump_t){ .frame = frame, .rbx = r[3], .rsp = r[4], .rbp = r[5],
        .rsi = r[6], .rdi = r[7], .r12 = r[12], .r13 = r[13], .r14 = r[14],
        .r15 = r[15], .rip = ctx[0xf8 / 8], .fp_control = 0x27f };
    memcpy(&j->mxcsr, (uint8_t *)ctx + 0x34, 4);
    memcpy(j->xmm, (uint8_t *)ctx + 0x1a0 + 6 * 16, sizeof j->xmm);
    return 0;
}

static void restore_jump(const jump_t *j, int value)
{
    u64 ctx[0x4d0 / 8];
    bx_capture(ctx);
    u64 *r = ctx + 0x78 / 8;
    r[0] = value ? (u32)value : 1;
    r[3] = j->rbx; r[4] = j->rsp; r[5] = j->rbp; r[6] = j->rsi; r[7] = j->rdi;
    r[12] = j->r12; r[13] = j->r13; r[14] = j->r14; r[15] = j->r15;
    ctx[0xf8 / 8] = j->rip;
    memcpy((uint8_t *)ctx + 0x34, &j->mxcsr, 4);
    memcpy((uint8_t *)ctx + 0x1a0 + 6 * 16, j->xmm, sizeof j->xmm);
    bx_resume(ctx);
}

bx_import_t hades_jump[] = {
    API("VCRUNTIME140.dll", "__intrinsic_setjmp", save_jump),
    API("VCRUNTIME140.dll", "longjmp", restore_jump),
    {0}
};

static int copy_n(char *dst, size_t cap, const char *src, size_t count)
{
    if (!dst || !cap || (!src && count)) return EINVAL;
    size_t n = count ? strnlen(src, count < cap ? count : cap) : 0;
    if (n >= cap && count != SIZE_MAX) { dst[0] = 0; return ERANGE; }
    size_t bytes = n < cap ? n : cap - 1;
    if (bytes) memcpy(dst, src, bytes);
    dst[bytes] = 0;
    return n < cap ? 0 : 80;
}
static int copy_wn(WCHAR16 *dst, size_t cap, const WCHAR16 *src, size_t count)
{
    if (!dst || !cap || (!src && count)) return EINVAL;
    size_t i = 0;
    while (i < count && i < cap && src[i]) { dst[i] = src[i]; ++i; }
    if (i < cap) { dst[i] = 0; return 0; }
    if (count == SIZE_MAX) { dst[cap - 1] = 0; return 80; }
    dst[0] = 0;
    return ERANGE;
}
static int convert_wide(size_t *written, WCHAR16 *dst, size_t cap, const char *src, size_t n)
{
    if (!src) return EINVAL;
    WCHAR16 *s = u2w_dup(src);
    int rc = dst ? copy_wn(dst, cap, s, n) : 0;
    if (written) *written = rc && rc != 80 ? 0 : wlen(dst ? dst : s) + 1;
    free(s);
    return rc;
}
static int copy_checked(char *dest, size_t cap, const char *src)
{
    if (!dest || !cap) return EINVAL;
    if (!src || strlen(src) >= cap) {
        dest[0] = 0;
        return src ? ERANGE : EINVAL;
    }
    strcpy(dest, src);
    return 0;
}
static size_t to_wide(WCHAR16 *out, const char *in, size_t limit)
{
    WCHAR16 *w = u2w_dup(in);
    size_t n = wlen(w);
    if (out) {
        if (n > limit) n = limit;
        memcpy(out, w, (n + (n < limit)) * sizeof *w);
    }
    free(w);
    return n;
}
static exits_t global_exits;
static int crt_atexit(void *fn) { return register_exit(&global_exits, fn); }
static void guest_exit(int code)
{
    fprintf(stderr, "[hades] guest exit %d before game loop\n", code);
    _Exit(9);
}
static char **initial_env(void)
{
    static char *empty[] = {NULL};
    return empty;
}
static _Thread_local void *comparator;
static int compare(const void *a, const void *b)
{
    return (int)bx_call(comparator, 2, (u64)a, (u64)b);
}
static void sort(void *base, size_t count, size_t size, void *fn)
{
    void *old = comparator;
    comparator = fn;
    qsort(base, count, size, compare);
    comparator = old;
}
// Windows returns floating-point values in XMM0, not RAX.
static u64 parse_double(const char *s, char **end)
{
    double d = strtod(s, end);
    memcpy(bx_emu_xmm(bx_current_emu()), &d, sizeof d);
    return 0;
}
static u64 parse_float(const char *s, char **end)
{
    float f = strtof(s, end);
    memcpy(bx_emu_xmm(bx_current_emu()), &f, sizeof f);
    return 0;
}
static u64 ascii_double(const char *s) { return parse_double(s, NULL); }
static char *c_locale(int category, const char *locale)
{
    (void)category;
    return !locale || !*locale || !strcmp(locale, "C") ? "C" : NULL;
}
static int32_t parse_long(const char *s, char **end, int base)
{
    long n = strtol(s, end, base);
    if (n < INT32_MIN || n > INT32_MAX) {
        errno = ERANGE;
        return n < 0 ? INT32_MIN : INT32_MAX;
    }
    return n;
}
// MSVC passes the type_info data after the vtable. Its first pointer caches
// the display name. Compare the decorated names following that pointer.
static int compare_type_info(const char *a, const char *b)
{
    if (a == b) return 0;
    return strcmp(a + sizeof(void *) + 1, b + sizeof(void *) + 1);
}

bx_import_t hades_extra[] = {
    API("VCRUNTIME140.dll", "__std_type_info_compare", compare_type_info),
    CRT("convert", "strtod", parse_double), CRT("convert", "strtof", parse_float),
    CRT("convert", "atof", ascii_double), CRT("convert", "atoi", atoi),
    CRT("convert", "atol", atoi), CRT("convert", "strtol", parse_long),
    CRT("convert", "strtoll", strtoll), CRT("convert", "strtoul", strtoul),
    CRT("locale", "localeconv", localeconv), CRT("locale", "setlocale", c_locale),
    STRING(isupper), STRING(islower), STRING(isxdigit), STRING(ispunct), STRING(isgraph),
    STRING(iscntrl), STRING(isspace), STRING(isprint), STRING(strcoll), STRING(strtok),
    STRING(towupper), STRING(towlower), STRING(iswdigit), STRING(iswspace),
    CRT("string", "_strdup", strdup), CRT("string", "strtok_s", strtok_r),
    CRT("utility", "rand", rand), CRT("utility", "srand", srand),
    CRT("utility", "qsort", sort),
    STRING(strncat), STRING(isalpha), STRING(isalnum), STRING(isdigit), STRING(toupper), STRING(tolower),
    CRT("string", "strncpy_s", copy_n), CRT("string", "wcsncpy_s", copy_wn),
    CRT("convert", "mbstowcs_s", convert_wide),
    CRT("string", "strcpy_s", copy_checked),
    CRT("convert", "mbstowcs", to_wide),
    CRT("runtime", "strerror", strerror),
    CRT("runtime", "_crt_atexit", crt_atexit),
    CRT("runtime", "_get_initial_narrow_environment", initial_env),
    CRT("runtime", "exit", guest_exit),
    CRT("runtime", "_exit", guest_exit),
    {0}
};
