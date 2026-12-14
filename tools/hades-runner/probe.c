#include "shim.h"
#include "wsi.h"
#include <unistd.h>
#include <limits.h>
#include <math.h>

extern bx_import_t hades_crt[], hades_math[], hades_platform[], hades_jump[], hades_launch[];
extern bx_import_t hades_extra[], hades_kernel[], hades_display[], hades_stdio[], video_imports[];
int video_attach(void);
void *video_export(bx_import_t *im);
void *audio_import(const char *, const char *);
void *sdl_impl(const char *name);
int test_vulkan(void);
int launch(pe_image_t *img);
void shim_note_image(uint8_t *, size_t);

// The polygon solver initializes its minimum overlap from this MSVC data
// export. A callable bridge would make it read instruction bytes as a float.
static const float positive_infinity = INFINITY;
static bx_import_t finf = {"MSVCP140.dll", "_FInf", (void *)&positive_infinity, 0};

void *__real_bx_import_bridge(bx_import_t *);
void *__wrap_bx_import_bridge(bx_import_t *im)
{
    if (im == &finf) return im->fn;
    void *guest = video_export(im);
    return guest ? guest : __real_bx_import_bridge(im);
}

// The Unity fallback table has 512 slots. The Hades engine imports over 800
// symbols. Keep probe-owned records stable for the lifetime of Box64.
bx_import_t *__wrap_shim_lookup(const char *dll, const char *name)
{
    if (!strcasecmp(dll, finf.dll) && !strcmp(name, finf.name)) return &finf;
    bx_import_t *tables[] = {
        video_imports, hades_stdio, hades_display, hades_extra, hades_kernel, hades_jump, hades_launch,
        hades_crt, hades_math, hades_platform, shim_seh_table, shim_core_table,
        shim_misc_table, shim_extra_table
    };
    for (size_t i = 0; i < sizeof tables / sizeof tables[0]; ++i)
        for (bx_import_t *p = tables[i]; p->name; ++p)
            if (!strcasecmp(dll, p->dll) && !strcmp(name, p->name)) return p;
    bx_import_t *im = calloc(1, sizeof *im);
    if (!im) abort();
    if (!strcasecmp(dll, "SDL2.dll")) im->fn = sdl_impl(name);
    else im->fn = audio_import(dll, name);
    im->dll = strdup(dll);
    im->name = strdup(name);
    return im;
}

int hades_probe(int argc, char **argv)
{
    char stub[PATH_MAX], root[PATH_MAX];
    if (!realpath("stub-x64", stub) || !getcwd(root, sizeof root)) return 1;
    setenv("BOX64_NOBANNER", "1", 1);
    setenv("BOX64_SHOWSEGV", "1", 1);
    setenv("BOX64_DYNAREC_FASTNAN", "0", 1);
    setenv("BOX64_DYNAREC_FASTROUND", "0", 1);
    shim_set_root(root);
    shim_set_exe("Hades.exe");
    // Box64 temporarily replaces environ during initialization. Its setenv
    // calls can invalidate the saved array in an Android app process.
    extern char **environ;
    size_t count = 0;
    while (environ[count]) ++count;
    char **saved = calloc(count + 1, sizeof *saved);
    if (!saved) return 2;
    for (size_t i = 0; i < count; ++i)
        if (!(saved[i] = strdup(environ[i]))) return 2;
    int status = bx_init(stub);
    environ = saved;
    if (status) return 2;
    pe_image_t img = {0};
    if (pe_load("EngineWin64sv.dll", &img) || !img.export_rva) return 3;
    shim_set_image(img.base, img.size, img.tls_rva);
    shim_note_image(img.base, img.size);
    seh_set_image(&img);
    shim_thread_attach(1);
    void *bound = pe_export(&img, "LZ4_compressBound_native");
    if (!bound || !pe_export(&img, "AppMain") || !pe_export(&img, "InitWindow")) return 4;
    u32 n = bx_call(bound, 1, (u64)4096);
    fprintf(stderr, "[hades] LZ4 bound(4096) = %u\n", n);
    if (n != 4096 + 4096 / 255 + 16) return 5;
    extern int has_window;
    if (!has_window && test_vulkan()) return 10;
    if (argc == 1) return 0;
    if (argc != 2 || (strcmp(argv[1], "--attach") && strcmp(argv[1], "--launch"))) return 6;
    if (!video_attach()) return 15;
    if (img.tls_rva) {
        u64 *cb = *(u64 **)(img.base + img.tls_rva + 24);
        for (; cb && *cb; ++cb) bx_call((void *)*cb, 3, (u64)img.base, (u64)1, (u64)0);
    }
    fprintf(stderr, "[hades] process attach\n");
    u32 ok = bx_call(img.base + img.entry_rva, 3, (u64)img.base, (u64)1, (u64)0);
    fprintf(stderr, "[hades] DllMain returned %u\n", ok);
    if (!ok) return 7;
    return !strcmp(argv[1], "--launch") ? launch(&img) : 0;
}
