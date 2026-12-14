// Translate the Steam build's MSVC methods to the Android FMOD C API.
// Integer and pointer arguments already arrive in order via bx_import_bridge.
#include "shim.h"
#include "voice.h"
#include <dlfcn.h>
#include <limits.h>
#include <ctype.h>
#include <stdatomic.h>

static void *core, *studio;
static void *prepared, *mixer, *studio_system;
static int suspended;
void audio_pause(int pause)
{
    if (!mixer || suspended == pause) return;
    int (*change)(void *) = dlsym(core, pause ? "FMOD_System_MixerSuspend" : "FMOD_System_MixerResume");
    if (change && !change(mixer)) {
        suspended = pause;
        fprintf(stderr, "[audio] suspended %d\n", suspended);
    }
}
static int running;
int audio_ready(void) { return running; }
void audio_init(void)
{
    core = dlopen("libfmod.so", RTLD_NOW | RTLD_NOLOAD);
    studio = dlopen("libfmodstudio.so", RTLD_NOW | RTLD_NOLOAD);
    if (core && studio) {
        int (*prepare)(void **, u32) = dlsym(studio, "FMOD_Studio_System_Create");
        int r = prepare ? prepare(&prepared, 0x20200) : -1;
        int (*init)(void *, int, u32, u32, void *) = dlsym(studio, "FMOD_Studio_System_Initialize");
        if (!r && init) {
            r = init(prepared, 512, 4 /* synchronous Studio updates */, 0, NULL);
            running = !r;
            int (*get_core)(void *, void **) = dlsym(studio, "FMOD_Studio_System_GetCoreSystem");
            if (running && get_core) get_core(prepared, &mixer);
        }
        fprintf(stderr, "[audio] prepare %d\n", r);
    }
}

static float xmm(int index)
{
    float f;
    memcpy(&f, bx_emu_xmm(bx_current_emu()) + index * 16, sizeof f);
    return f;
}
typedef int (*volume_t)(void *, float);
static volume_t bus_volume, event_volume, pitch;
static int set_bus(void *p) { return bus_volume(p, xmm(1)); }
static int set_volume(void *p) { return event_volume(p, xmm(1)); }
static int set_pitch(void *p) { return pitch(p, xmm(1)); }
static int (*parameter)(void *, const char *, float, int);
static int set_parameter(void *p, const char *name, u64 unused, unsigned char immediate)
{
    return parameter(p, name, xmm(2), immediate);
}
static int (*dsp_float)(void *, int, float);
static int set_dsp(void *p, int index) { return dsp_float(p, index, xmm(2)); }
static int (*settings)(void *, float, float, float);
static int three_d(void *p) { return settings(p, xmm(1), xmm(2), xmm(3)); }
static int (*distance)(void *, float *, float *);
static int maximum(void *p, float *out) { return distance(p, NULL, out); }
typedef int (*bool_query)(void *, int *);
static bool_query paused, virtualized;
// FMOD_BOOL is four bytes in the C API. The guest C++ bool is one.
static int query_bool(bool_query query, void *p, unsigned char *out)
{
    int value = 0;
    int r = query(p, &value);
    if (!r) *out = !!value;
    return r;
}
static int get_paused(void *p, unsigned char *out) { return query_bool(paused, p, out); }
static int is_virtual(void *p, unsigned char *out) { return query_bool(virtualized, p, out); }
static void *meter;
struct levels { int samples; float peak[32], rms[32]; short channels; };
static int (*read_meter)(void *, struct levels *, struct levels *);
static int (*update)(void *);
static int tick(void *system)
{
    static unsigned frames;
    int r = update(system);
    if (meter && !(++frames % 300)) {
        struct levels info = {0};
        if (!read_meter(meter, NULL, &info))
            fprintf(stderr, "[audio] master peak %.4f %.4f\n", info.peak[0], info.peak[1]);
    }
    return r;
}
static int create_studio(void **out, u32 version)
{
    if (!prepared) return 28;
    *out = prepared;
    prepared = NULL;
    return 0;
}
static int start_studio(void *p, int channels, u32 flags, u32 low, void *extra)
{
    studio_system = p;
    int (*system)(void *, void **) = dlsym(studio, "FMOD_Studio_System_GetCoreSystem");
    int (*master)(void *, void **) = dlsym(core, "FMOD_System_GetMasterChannelGroup");
    int (*dsp)(void *, int, void **) = dlsym(core, "FMOD_ChannelGroup_GetDSP");
    int (*enable)(void *, int, int) = dlsym(core, "FMOD_DSP_SetMeteringEnabled");
    read_meter = dlsym(core, "FMOD_DSP_GetMeteringInfo");
    void *sys, *group, *head;
    if (system && master && dsp && enable && read_meter && !system(p, &sys) &&
        !master(sys, &group) && !dsp(group, 0, &head) && !enable(head, 0, 1)) meter = head;
    return 0;
}
static int (*sound)(void *, const char *, u32, void *, void **);
static int voice(void *p, const char *data, u32 mode, void *info, void **out)
{
    // Only the voice archive uses CreateSound. Avoid passing the desktop
    // CREATESOUNDEXINFO or any guest file callbacks into the Android mixer.
    // Preserve FMOD_3D and CREATECOMPRESSEDSAMPLE. Forcing one shared
    // stream prevents overlapping lines from playing independently.
    const u32 spatial = 0x8, compressed = 0x200;
    return sound(p, "Content/Audio/FMOD/Build/Desktop/VO.fsb",
                 mode & (spatial | compressed), NULL, out);
}
static int (*state)(void *, int *, u32 *, int *, int *);
static int get_state(void *p, int *open, u32 *percent, unsigned char *starving, unsigned char *busy)
{
    int s = 0, b = 0;
    int r = state(p, open, percent, &s, &b);
    if (starving) *starving = !!s;
    if (busy) *busy = !!b;
    return r;
}
typedef int (*event_fn)(u32, void *, void *);
static int (*subscribe)(void *, event_fn, u32);
// Each distinct callback needs a stable address, including the programmer
// sound callback that resolves dialogue from the voice archive.
static _Atomic(void *) handlers[8];
#define CALLBACK(i) static int event_##i(u32 type, void *instance, void *params) { \
    shim_thread_attach(0); \
    return bx_call(atomic_load(&handlers[i]), 3, (u64)type, (u64)instance, (u64)params); \
}
CALLBACK(0) CALLBACK(1) CALLBACK(2) CALLBACK(3)
CALLBACK(4) CALLBACK(5) CALLBACK(6) CALLBACK(7)
#undef CALLBACK
static int callback(void *p, void *fn, u32 mask)
{
    static const event_fn slots[] = {event_0, event_1, event_2, event_3, event_4, event_5, event_6, event_7};
    if (!fn) return subscribe(p, NULL, 0);
    for (unsigned i = 0; i < sizeof slots / sizeof slots[0]; ++i) {
        void *empty = NULL;
        if (atomic_compare_exchange_strong(&handlers[i], &empty, fn)) {
            fprintf(stderr, "[audio] event callback %u mask %x\n", i, mask);
        } else if (empty != fn) continue;
        return subscribe(p, slots[i], mask);
    }
    return 68;
}
static int (*load_bank)(void *, const char *, u32, void **);
static int bank(void *p, const char *name, u32 flags, void **out)
{
    char path[PATH_MAX];
    const char *file = name;
    for (const char *s = name; *s; ++s) if (*s == '/' || *s == '\\') file = s + 1;
    int n = snprintf(path, sizeof path, "Content/Audio/FMOD/Build/Desktop/%s", file);
    if (n < 0 || n >= (int)sizeof path) return 18;
    int r = load_bank(p, path, flags, out);
    if (r == 70 && out) {
        // A room transition may request the same loaded bank twice.
        int (*get)(void *, const char *, void **) = dlsym(studio, "FMOD_Studio_System_GetBank");
        const char *end = strrchr(file, '.');
        if (get && end && !strcmp(end, ".bank")) {
            snprintf(path, sizeof path, "bank:/%.*s", (int)(end - file), file);
            if (!get(p, path, out) && *out) {
                fprintf(stderr, "[audio] reused %s\n", path);
                return 0;
            }
        }
    }
    fprintf(stderr, "[audio] bank %s result %d\n", file, r);
    return r;
}
static int (*create_instance)(void *, void **);
static voice_api voice_position;

static int new_instance(void *description, void **out)
{
    int result = create_instance(description, out);
    if (!result) position_voice(&voice_position, studio_system, description, *out);
    return result;
}

static int (*event_start)(void *);
static int play(void *p)
{
    static unsigned count;
    int r = event_start(p);
    if (__atomic_fetch_add(&count, 1, __ATOMIC_RELAXED) < 12)
        fprintf(stderr, "[audio] event start %d\n", r);
    return r;
}
// Guest callbacks and Windows driver settings cannot be passed to ARM code.
static int defaults(void) { return 0; }
static int unsupported(void) { return 68; }
void *audio_import(const char *dll, const char *name)
{
    if (!audio_ready()) return NULL;
    int st = !strcasecmp(dll, "fmodstudio.dll");
    if (!st && strcasecmp(dll, "fmod.dll")) return NULL;
    if (!strcmp(name, "FMOD_Studio_ParseID")) return dlsym(studio, name);
    if (!strcmp(name, "FMOD_Memory_Initialize")) return defaults;
    char method[64], type[64], api[160];
    if (sscanf(name, "?%63[a-zA-Z0-9]@%63[a-zA-Z0-9]@", method, type) != 2) return NULL;
    method[0] = (char)toupper((unsigned char)method[0]);
    if (!strcmp(type, "ChannelControl")) strcpy(type, "ChannelGroup");
    if (!strcmp(method, "TriggerCue")) strcpy(method, "KeyOff");
    if (!strcmp(method, "GetMaximumDistance")) strcpy(method, "GetMinMaxDistance");
    if (!strcmp(method, "SetSoftwareFormat") || !strcmp(method, "SetSoftwareChannels") ||
        !strcmp(method, "SetStreamBufferSize") ||
        (!strcmp(method, "SetCallback") && strcmp(type, "EventInstance")) || !strcmp(method, "SetOutput") ||
        !strcmp(method, "SetAdvancedSettings")) return defaults;
    if (st && !strcmp(type, "System") && !strcmp(method, "Create")) return create_studio;
    if (st && !strcmp(type, "System") && !strcmp(method, "Initialize")) return start_studio;
    snprintf(api, sizeof api, "%s%s_%s", st ? "FMOD_Studio_" : "FMOD_", type, method);
    void *fn = dlsym(st ? studio : core, api);
    if (!fn) { fprintf(stderr, "[audio] missing %s\n", api); return unsupported; }
#define MAP(symbol, slot, wrapper) if (!strcmp(api, "FMOD_" #symbol)) { slot = fn; return wrapper; }
    MAP(Studio_System_Update, update, tick)
    MAP(System_CreateSound, sound, voice)
    MAP(Sound_GetOpenState, state, get_state)
    MAP(Studio_EventInstance_SetCallback, subscribe, callback)
    MAP(Studio_System_LoadBankFile, load_bank, bank)
    MAP(Studio_EventInstance_Start, event_start, play)
    MAP(Studio_EventInstance_SetVolume, event_volume, set_volume)
    MAP(Studio_EventInstance_SetPitch, pitch, set_pitch)
    MAP(Studio_EventInstance_SetParameterByName, parameter, set_parameter)
    MAP(Studio_EventInstance_GetPaused, paused, get_paused)
    MAP(Studio_EventInstance_IsVirtual, virtualized, is_virtual)
    MAP(Studio_Bus_SetVolume, bus_volume, set_bus)
    if (!strcmp(api, "FMOD_Studio_EventDescription_CreateInstance")) {
        create_instance = fn;
        voice_position.is_3d = dlsym(studio, "FMOD_Studio_EventDescription_Is3D");
        voice_position.path = dlsym(studio, "FMOD_Studio_EventDescription_GetPath");
        voice_position.listener = dlsym(studio, "FMOD_Studio_System_GetListenerAttributes");
        voice_position.set = dlsym(studio, "FMOD_Studio_EventInstance_Set3DAttributes");
        return new_instance;
    }
    MAP(Studio_EventDescription_GetMinMaxDistance, distance, maximum)
    MAP(DSP_SetParameterFloat, dsp_float, set_dsp)
    MAP(System_Set3DSettings, settings, three_d)
#undef MAP
    return fn;
}
