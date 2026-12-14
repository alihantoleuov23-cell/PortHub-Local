// CoreAudio / AudioUnit / AudioQueue stand-ins on AAudio, plus the few libSystem / CoreFoundation calls
// the game's FMOD and Bink dylibs need.
#define _GNU_SOURCE
#include <aaudio/AAudio.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>
#include "m0.h"
#include "objc.h"

#define FCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define LOG(...) fprintf(stderr, "m0: audio: " __VA_ARGS__)
static int g_rate = 48000, g_chans = 2;

struct asbd { double rate; uint32_t fmt, flags, bpp, fpp, bpf, ch, bits, rsv; };
struct abuf { uint32_t ch, size; void *data; };
struct ablist { uint32_t n; uint32_t pad; struct abuf b[8]; };
struct ats { double sample; uint64_t host; double rate; uint64_t word; uint8_t smpte[24]; uint32_t flags, rsv; };   // 64 bytes
struct paddr { uint32_t sel, scope, elem; };

// ---------------------------------------------------------------- AudioObject (one output device, id 2)
enum { DEV = 2 };
static int ao_size(uint32_t obj, const struct paddr *a, uint32_t *size) {
    (void)obj;
    switch (a->sel) {
    case FCC('d','O','u','t'): case FCC('d','I','n',' '): case FCC('s','O','u','t'): *size = 4; return 0;
    case FCC('d','e','v','#'): *size = 4; return 0;
    case FCC('n','s','r','t'): *size = 8; return 0;
    case FCC('l','n','a','m'): case FCC('n','a','m','e'): case FCC('u','i','d',' '): case FCC('m','a','k','r'): *size = 8; return 0;
    case FCC('s','l','a','y'): *size = 8 + 16; return 0;          // AudioBufferList with one buffer
    case FCC('s','t','m','#'): *size = a->scope == FCC('o','u','t','p') ? 4 : 0; return 0;
    case FCC('f','s','i','z'): case FCC('l','t','n','c'): case FCC('s','a','f','e'): case FCC('t','r','a','n'): case FCC('g','o','n','e'): case FCC('l','i','v','n'): *size = 4; return 0;
    case FCC('f','s','z','#'): case FCC('n','s','r','#'): *size = 16; return 0;
    case FCC('d','c','h','s'): *size = 8; return 0;               // preferred stereo channels
    }
    LOG("AudioObjectGetPropertyDataSize(%u, '%.4s' scope '%.4s') unknown\n", obj, (char *)&(uint32_t){ __builtin_bswap32(a->sel) }, (char *)&(uint32_t){ __builtin_bswap32(a->scope) });
    *size = 0; return FCC('w','h','o','?');
}
static int ao_get(uint32_t obj, const struct paddr *a, uint32_t qs, const void *q, uint32_t *size, void *out) {
    (void)qs; (void)q;
    uint32_t need; if (ao_size(obj, a, &need)) return FCC('w','h','o','?');
    if (*size < need) need = *size;
    memset(out, 0, *size);
    switch (a->sel) {
    case FCC('d','O','u','t'): case FCC('s','O','u','t'): case FCC('d','e','v','#'): *(uint32_t *)out = DEV; break;
    case FCC('d','I','n',' '): *(uint32_t *)out = 0; break;
    case FCC('n','s','r','t'): *(double *)out = g_rate; break;
    case FCC('l','n','a','m'): case FCC('n','a','m','e'): *(id *)out = m0_str("Android Audio"); break;
    case FCC('u','i','d',' '): *(id *)out = m0_str("android-aaudio"); break;
    case FCC('m','a','k','r'): *(id *)out = m0_str("Android"); break;
    case FCC('s','l','a','y'): { uint32_t *b = out; b[0] = 1; b[2] = g_chans; } break;
    case FCC('s','t','m','#'): if (need) *(uint32_t *)out = 1; break;
    case FCC('f','s','i','z'): *(uint32_t *)out = 512; break;
    case FCC('f','s','z','#'): ((double *)out)[0] = 64; ((double *)out)[1] = 4096; break;
    case FCC('n','s','r','#'): ((double *)out)[0] = g_rate; ((double *)out)[1] = g_rate; break;
    case FCC('l','i','v','n'): *(uint32_t *)out = 1; break;
    case FCC('d','c','h','s'): ((uint32_t *)out)[0] = 1; ((uint32_t *)out)[1] = 2; break;
    }
    *size = need;
    return 0;
}
static int ao_getsize(uint32_t obj, const struct paddr *a, uint32_t qs, const void *q, uint32_t *size) { (void)qs; (void)q; return ao_size(obj, a, size); }
static int ao_listener(uint32_t obj, const struct paddr *a, void *fn, void *ud) { (void)obj; (void)a; (void)fn; (void)ud; return 0; }
static int ao_set(uint32_t obj, const struct paddr *a, uint32_t qs, const void *q, uint32_t size, const void *in) { (void)obj; (void)a; (void)qs; (void)q; (void)size; (void)in; return 0; }

// ---------------------------------------------------------------- AudioUnit (output unit -> AAudio stream)
struct au {
    struct asbd fmt;                 // format the client renders (input scope of the output unit)
    int (*proc)(void *ref, uint32_t *flags, const struct ats *ts, uint32_t bus, uint32_t frames, struct ablist *io);
    void *ref;
    AAudioStream *st;
    double t;
    uint32_t maxframes;
};
static int g_component;   // one "component" (the default output unit)
static void *ac_find(void *after, const void *desc) { (void)desc; return after ? NULL : &g_component; }
static int ac_new(void *comp, struct au **out) {
    (void)comp; struct au *u = calloc(1, sizeof *u);
    u->fmt = (struct asbd){ g_rate, FCC('l','p','c','m'), 1 | 8, 8, 1, 8, 2, 32, 0 };   // float, packed, interleaved stereo
    u->maxframes = 4096;
    *out = u; return 0;
}
static aaudio_data_callback_result_t au_cb(AAudioStream *s, void *ud, void *data, int32_t frames) {
    (void)s; struct au *u = ud;
    uint32_t ch = u->fmt.ch ? u->fmt.ch : 2;
    int nonint = (u->fmt.flags & 0x20) != 0;      // kAudioFormatFlagIsNonInterleaved
    struct ablist l; memset(&l, 0, sizeof l);
    static __thread float *planar; static __thread int32_t pcap;
    if (nonint) {
        if (pcap < frames * (int32_t)ch) { free(planar); pcap = frames * ch; planar = malloc(pcap * 4); }
        l.n = ch; for (uint32_t c = 0; c < ch && c < 8; c++) { l.b[c].ch = 1; l.b[c].size = frames * 4; l.b[c].data = planar + c * frames; }
    } else { l.n = 1; l.b[0].ch = ch; l.b[0].size = frames * ch * 4; l.b[0].data = data; }
    struct ats ts; memset(&ts, 0, sizeof ts); ts.sample = u->t; ts.flags = 1 | 2; ts.rate = 1;
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now); ts.host = (uint64_t)now.tv_sec * 1000000000ull + now.tv_nsec;
    uint32_t fl = 0;
    if (u->proc) u->proc(u->ref, &fl, &ts, 0, frames, &l); else memset(data, 0, frames * ch * 4);
    if (nonint) { float *o = data; for (int32_t f = 0; f < frames; f++) for (uint32_t c = 0; c < ch; c++) o[f * ch + c] = planar[c * frames + f]; }
    {   // loudness readout every ~5 s (debug)
        static double acc; static long n; static double next = 5 * 48000;
        float *o = data; for (int32_t i = 0; i < frames * (int32_t)ch; i++) acc += (double)o[i] * o[i];
        n += frames * ch;
        if (u->t >= next) { LOG("output level %.1f dBFS over the last 5 s\n", 10 * log10(acc / (n ? n : 1) + 1e-12)); acc = 0; n = 0; next += 5 * 48000; }
    }
    u->t += frames;
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static int au_setprop(struct au *u, uint32_t id, uint32_t scope, uint32_t el, const void *d, uint32_t n) {
    (void)el; (void)n;
    switch (id) {
    case 8: if (scope == 1) { u->fmt = *(const struct asbd *)d;   // kAudioUnitProperty_StreamFormat, input scope
                LOG("client format %.0f Hz, %u ch, %u bits, flags %#x\n", u->fmt.rate, u->fmt.ch, u->fmt.bits, u->fmt.flags); } return 0;
    case 23: { void *const *cb = d; u->proc = cb[0]; u->ref = cb[1]; } return 0;   // SetRenderCallback
    case 14: u->maxframes = *(const uint32_t *)d; return 0;                          // MaximumFramesPerSlice
    }
    return 0;   // CurrentDevice, EnableIO, BufferFrameSize, ...: accepted
}
static int au_getprop(struct au *u, uint32_t id, uint32_t scope, uint32_t el, void *d, uint32_t *n) {
    (void)el;
    switch (id) {
    case 8: { struct asbd f = scope == 2 ? (struct asbd){ g_rate, FCC('l','p','c','m'), 1 | 8, 8, 1, 8, 2, 32, 0 } : u->fmt;   // output scope = device format
              memcpy(d, &f, *n < sizeof f ? *n : sizeof f); *n = sizeof f; } return 0;
    case 14: *(uint32_t *)d = u->maxframes; *n = 4; return 0;
    case 2000: *(uint32_t *)d = DEV; *n = 4; return 0;
    case FCC('f','s','i','z'): *(uint32_t *)d = 512; *n = 4; return 0;
    }
    LOG("AudioUnitGetProperty(%u, scope %u) unknown\n", id, scope);
    return -10879;   // kAudioUnitErr_InvalidProperty
}
static int au_getinfo(struct au *u, uint32_t id, uint32_t scope, uint32_t el, uint32_t *n, uint8_t *w) { (void)u; (void)id; (void)scope; (void)el; if (n) *n = 40; if (w) *w = 1; return 0; }
static int au_init(struct au *u) { (void)u; return 0; }
static int au_start(struct au *u) {
    if (u->st) return AAudioStream_requestStart(u->st);
    AAudioStreamBuilder *b; if (AAudio_createStreamBuilder(&b)) return -1;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, u->fmt.ch ? u->fmt.ch : 2);
    AAudioStreamBuilder_setSampleRate(b, u->fmt.rate > 0 ? (int)u->fmt.rate : g_rate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, au_cb, u);
    int r = AAudioStreamBuilder_openStream(b, &u->st);
    AAudioStreamBuilder_delete(b);
    if (r) { LOG("AAudio open failed: %s\n", AAudio_convertResultToText(r)); return -1; }
    if (u->fmt.bits != 32 || !(u->fmt.flags & 1)) LOG("note: client format is not float32 (bits %u, flags %#x)\n", u->fmt.bits, u->fmt.flags);
    LOG("AAudio output: %d Hz, %d ch, burst %d frames\n", AAudioStream_getSampleRate(u->st), AAudioStream_getChannelCount(u->st), AAudioStream_getFramesPerBurst(u->st));
    return AAudioStream_requestStart(u->st);
}
static int au_stop(struct au *u) { if (u->st) AAudioStream_requestStop(u->st); return 0; }
static int au_uninit(struct au *u) { (void)u; return 0; }
static int au_dispose(struct au *u) { if (u) { if (u->st) AAudioStream_close(u->st); free(u); } return 0; }
static int au_render(struct au *u, uint32_t *fl, const struct ats *ts, uint32_t bus, uint32_t frames, struct ablist *l) { (void)u; (void)fl; (void)ts; (void)bus; (void)frames; (void)l; return 0; }

// ---------------------------------------------------------------- AudioQueue (Bink): enqueued buffers written to AAudio
struct aqbuf { uint32_t cap; void *data; uint32_t size; void *user; uint32_t pdcap; void *pd; uint32_t pdn; };
struct aq {
    struct asbd fmt; void (*cb)(void *ud, struct aq *q, struct aqbuf *b); void *ud;
    AAudioStream *st; pthread_t th; int run, quit;
    pthread_mutex_t m; pthread_cond_t c; struct aqbuf *q[64]; int qh, qt;
};
static void *aq_thread(void *arg) {
    struct aq *a = arg;
    for (;;) {
        pthread_mutex_lock(&a->m);
        while (!a->quit && (a->qh == a->qt || !a->run)) pthread_cond_wait(&a->c, &a->m);
        if (a->quit) { pthread_mutex_unlock(&a->m); break; }
        struct aqbuf *b = a->q[a->qh++ & 63];
        pthread_mutex_unlock(&a->m);
        uint32_t bpf = a->fmt.bpf ? a->fmt.bpf : 4;
        if (a->st && b->size) AAudioStream_write(a->st, b->data, b->size / bpf, 1000000000ll);
        if (a->cb) a->cb(a->ud, a, b);
    }
    return NULL;
}
static int aq_new(const struct asbd *f, void *cb, void *ud, void *rl, void *mode, uint32_t flags, struct aq **out) {
    (void)rl; (void)mode; (void)flags;
    struct aq *a = calloc(1, sizeof *a); a->fmt = *f; a->cb = cb; a->ud = ud;
    pthread_mutex_init(&a->m, NULL); pthread_cond_init(&a->c, NULL);
    AAudioStreamBuilder *b; AAudio_createStreamBuilder(&b);
    int isfloat = f->flags & 1;
    AAudioStreamBuilder_setFormat(b, isfloat ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, f->ch); AAudioStreamBuilder_setSampleRate(b, (int)f->rate);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    if (AAudioStreamBuilder_openStream(b, &a->st)) a->st = NULL;
    AAudioStreamBuilder_delete(b);
    LOG("AudioQueue: %.0f Hz, %u ch, %u bits%s\n", f->rate, f->ch, f->bits, a->st ? "" : " (AAudio open failed)");
    pthread_create(&a->th, NULL, aq_thread, a);
    *out = a; return 0;
}
static int aq_alloc(struct aq *a, uint32_t size, struct aqbuf **out) { (void)a; struct aqbuf *b = calloc(1, sizeof *b); b->cap = size; b->data = calloc(1, size); *out = b; return 0; }
static int aq_enqueue(struct aq *a, struct aqbuf *b, uint32_t npd, const void *pd) {
    (void)npd; (void)pd;
    pthread_mutex_lock(&a->m); a->q[a->qt++ & 63] = b; pthread_cond_signal(&a->c); pthread_mutex_unlock(&a->m); return 0;
}
static int aq_start(struct aq *a, const void *t) { (void)t; pthread_mutex_lock(&a->m); a->run = 1; if (a->st) AAudioStream_requestStart(a->st); pthread_cond_signal(&a->c); pthread_mutex_unlock(&a->m); return 0; }
static int aq_reset(struct aq *a) { pthread_mutex_lock(&a->m); a->qh = a->qt; pthread_mutex_unlock(&a->m); return 0; }
static int aq_dispose(struct aq *a, int imm) {
    (void)imm; pthread_mutex_lock(&a->m); a->quit = 1; pthread_cond_signal(&a->c); pthread_mutex_unlock(&a->m);
    pthread_join(a->th, NULL); if (a->st) AAudioStream_close(a->st); free(a); return 0;
}

// ---------------------------------------------------------------- Mach semaphores, clocks, threads
static sem_t *g_sems[4096]; static int g_nsem = 1; static pthread_mutex_t g_semm = PTHREAD_MUTEX_INITIALIZER;
static int sm_create(uint32_t task, uint32_t *s, int policy, int value) {
    (void)task; (void)policy;
    sem_t *x = malloc(sizeof *x); sem_init(x, 0, value);
    pthread_mutex_lock(&g_semm); int i = g_nsem < 4096 ? g_nsem++ : 0; g_sems[i] = x; pthread_mutex_unlock(&g_semm);
    *s = i; return i ? 0 : 6;
}
static int sm_signal(uint32_t s) { if (s < 4096 && g_sems[s]) sem_post(g_sems[s]); return 0; }
static int sm_wait(uint32_t s) { if (s < 4096 && g_sems[s]) while (sem_wait(g_sems[s]) && errno == EINTR) ; return 0; }
static int sm_destroy(uint32_t task, uint32_t s) { (void)task; if (s < 4096 && g_sems[s]) { sem_destroy(g_sems[s]); free(g_sems[s]); g_sems[s] = NULL; } return 0; }
static uint64_t ck_nsec(int clk) {
    struct timespec t; clock_gettime(clk == 0 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
}
// Darwin pthread_attr_t is 64 bytes; we keep our own fields in it (d_pthread_create in dsys.c reads them)
struct dattr { long sig; size_t stack; int detached; };
#define DATTR_SIG 0x4d304154l
static int pa_init(struct dattr *a) { memset(a, 0, 64); a->sig = DATTR_SIG; return 0; }
static int pa_destroy(struct dattr *a) { (void)a; return 0; }
static int pa_stack(struct dattr *a, size_t s) { a->stack = s; return 0; }
static int pa_detach(struct dattr *a, int d) { a->detached = d == 2; return 0; }   // Darwin PTHREAD_CREATE_DETACHED = 2
static int pa_noop2(void *a, long v) { (void)a; (void)v; return 0; }
int m0_dattr_get(const void *attr, size_t *stack, int *detached) {
    const struct dattr *a = attr;
    if (!a || a->sig != DATTR_SIG) return 0;
    *stack = a->stack; *detached = a->detached; return 1;
}
static int pt_getsched(pthread_t t, int *pol, void *p) { (void)t; *pol = 1; memset(p, 0, 8); return 0; }
static int pt_setsched(pthread_t t, int pol, const void *p) { (void)t; (void)pol; (void)p; return 0; }
static uint32_t pt_machthread(pthread_t t) { (void)t; return (uint32_t)gettid(); }
static int th_policy_set(uint32_t th, int flavor, void *info, uint32_t n) { (void)th; (void)flavor; (void)info; (void)n; return 0; }
extern int m0_cond_timedwait_rel(void *cond, void *mutex, const struct timespec *rel);
// open(): Darwin flag values differ; the mode argument (variadic, on the stack on Darwin) is only used with O_CREAT -> 0644
static int d_open(const char *path, int df) {
    int f = df & 3;
    if (df & 0x4) f |= O_NONBLOCK; if (df & 0x8) f |= O_APPEND; if (df & 0x200) f |= O_CREAT; if (df & 0x400) f |= O_TRUNC;
    if (df & 0x800) f |= O_EXCL; if (df & 0x1000000) f |= O_CLOEXEC;
    int r = open(path, f, 0644);

    return r;
}
static float d_exp10f(float x) { return powf(10.0f, x); }
static int fd_check(int fd, int n) { (void)fd; (void)n; return 1; }
static int avail_check(void *a, void *b) { (void)a; (void)b; return 1; }

// ---------------------------------------------------------------- CoreFoundation bits FMOD asks for
static id cf_strc(void *alloc, const char *s, uint32_t enc) { (void)alloc; (void)enc; return m0_str(s); }
static int cf_getc(id s, char *buf, long n, uint32_t enc) {
    (void)enc; const char *c = m0_cstr(s); if (!c || n <= 0) return 0;
    snprintf(buf, n, "%s", c); return 1;
}
static unsigned long cf_hash(id o) { return (unsigned long)(uintptr_t)o >> 4; }
static void *cf_null(void) { return NULL; }

#define S(n, f) { n, (void *)(f) }
const struct m0_shim m0_audio_shims[] = {
    S("_AudioObjectGetPropertyData", ao_get), S("_AudioObjectGetPropertyDataSize", ao_getsize),
    S("_AudioObjectSetPropertyData", ao_set),
    S("_AudioObjectAddPropertyListener", ao_listener), S("_AudioObjectRemovePropertyListener", ao_listener),
    S("_AudioComponentFindNext", ac_find), S("_AudioComponentInstanceNew", ac_new), S("_AudioComponentInstanceDispose", au_dispose),
    S("_AudioUnitSetProperty", au_setprop), S("_AudioUnitGetProperty", au_getprop), S("_AudioUnitGetPropertyInfo", au_getinfo),
    S("_AudioUnitInitialize", au_init), S("_AudioUnitUninitialize", au_uninit), S("_AudioUnitRender", au_render),
    S("_AudioOutputUnitStart", au_start), S("_AudioOutputUnitStop", au_stop),
    S("_AudioQueueNewOutput", aq_new), S("_AudioQueueAllocateBuffer", aq_alloc), S("_AudioQueueEnqueueBuffer", aq_enqueue),
    S("_AudioQueueStart", aq_start), S("_AudioQueueReset", aq_reset), S("_AudioQueueDispose", aq_dispose),
    S("_semaphore_create", sm_create), S("_semaphore_signal", sm_signal), S("_semaphore_wait", sm_wait), S("_semaphore_destroy", sm_destroy),
    S("_clock_gettime_nsec_np", ck_nsec),
    S("_pthread_attr_init", pa_init), S("_pthread_attr_destroy", pa_destroy), S("_pthread_attr_setstacksize", pa_stack),
    S("_pthread_attr_setdetachstate", pa_detach), S("_pthread_attr_setschedpolicy", pa_noop2), S("_pthread_attr_setschedparam", pa_noop2),
    S("_pthread_getschedparam", pt_getsched), S("_pthread_setschedparam", pt_setsched), S("_pthread_mach_thread_np", pt_machthread),
    S("_thread_policy_set", th_policy_set), S("_pthread_cond_timedwait_relative_np", m0_cond_timedwait_rel),
    S("___exp10f", d_exp10f), S("___darwin_check_fd_set_overflow", fd_check), S("__availability_version_check", avail_check),
    S("_select$1050", select), S("_open", d_open),
    S("_CFStringCreateWithCString", cf_strc), S("_CFStringGetCString", cf_getc), S("_CFHash", cf_hash),
    S("_CFBundleCreate", cf_null), S("_CFBundleCopyExecutableURL", cf_null), S("_CFBundleCopyPrivateFrameworksURL", cf_null),
    S("_CFURLCreateWithFileSystemPath", cf_null),
    { NULL, NULL }
};
