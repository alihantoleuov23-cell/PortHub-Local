#include "shim.h"
#include "../macos-runner/src/m0.h"
#include <android/native_activity.h>
#include <android/keycodes.h>
#include <android/input.h>
#include <android/looper.h>
#include <math.h>

static u32 buttons, hat;
// The SDL event loop can drain both down and up before the game samples
// the controller. Cover two presentations for the fixed-rate update loop.
static u32 pending;
static u32 previous;
void input_frame(void)
{
    u32 state = __atomic_fetch_and(&pending, 0xffff, __ATOMIC_ACQ_REL);
    u32 extra = __atomic_exchange_n(&previous, state >> 16, __ATOMIC_ACQ_REL);
    __atomic_store_n(&m0_pad.buttons, (state & 0xffff) | (state >> 16) | extra, __ATOMIC_RELEASE);
}
static int16_t analog[2];
static unsigned digital[2];
static void trigger(int i)
{
    __atomic_store_n(&m0_pad.axis[4 + i], digital[i] ? 32767 : analog[i], __ATOMIC_RELAXED);
}
void input_focus(ANativeActivity *app, int focused)
{
    (void)app;
    if (focused) return;
    buttons = hat = 0;
    __atomic_store_n(&pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&previous, 0, __ATOMIC_RELEASE);
    memset(analog, 0, sizeof analog);
    memset(digital, 0, sizeof digital);
    for (int i = 0; i < 6; ++i) __atomic_store_n(&m0_pad.axis[i], 0, __ATOMIC_RELAXED);
    __atomic_store_n(&m0_pad.buttons, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&m0_pad.latched, 0, __ATOMIC_RELAXED);
}
static int key(int k)
{
    switch (k) {
        case AKEYCODE_BUTTON_A: case AKEYCODE_ENTER: case AKEYCODE_DPAD_CENTER: return 0;
        case AKEYCODE_BUTTON_B: case AKEYCODE_ESCAPE: return 1;
        case AKEYCODE_BUTTON_X: return 2;
        case AKEYCODE_BUTTON_Y: return 3;
        case AKEYCODE_BUTTON_SELECT: return 4;
        case AKEYCODE_BUTTON_START: return 6;
        case AKEYCODE_BUTTON_THUMBL: return 7;
        case AKEYCODE_BUTTON_THUMBR: return 8;
        case AKEYCODE_BUTTON_L1: return 9;
        case AKEYCODE_BUTTON_R1: return 10;
        case AKEYCODE_DPAD_UP: return 11;
        case AKEYCODE_DPAD_DOWN: return 12;
        case AKEYCODE_DPAD_LEFT: return 13;
        case AKEYCODE_DPAD_RIGHT: return 14;
        default: return -1;
    }
}
static int handle(AInputEvent *e)
{
    if (AInputEvent_getType(e) == AINPUT_EVENT_TYPE_KEY) {
        int code = AKeyEvent_getKeyCode(e);
        int down = AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_DOWN;
        if (code == AKEYCODE_BUTTON_L2 || code == AKEYCODE_BUTTON_R2) {
            int i = code == AKEYCODE_BUTTON_R2;
            digital[i] = down;
            trigger(i);
            return 1;
        }
        int bit = key(code);
        if (bit < 0) return 0;
        if (down) buttons |= 1u << bit;
        else buttons &= ~(1u << bit);
    } else if (AInputEvent_getType(e) == AINPUT_EVENT_TYPE_MOTION &&
               (AInputEvent_getSource(e) & AINPUT_SOURCE_CLASS_JOYSTICK)) {
        static const int axes[] = {AMOTION_EVENT_AXIS_X, AMOTION_EVENT_AXIS_Y,
            AMOTION_EVENT_AXIS_Z, AMOTION_EVENT_AXIS_RZ, AMOTION_EVENT_AXIS_LTRIGGER,
            AMOTION_EVENT_AXIS_RTRIGGER};
        for (int i = 0; i < 6; ++i) {
            float v = AMotionEvent_getAxisValue(e, axes[i], 0);
            v = fmaxf(i < 4 ? -1.f : 0.f, fminf(1.f, v));
            if (i < 4) {
                __atomic_store_n(&m0_pad.axis[i], (int16_t)(v * 32767), __ATOMIC_RELAXED);
            } else {
                int fallback = i == 4 ? AMOTION_EVENT_AXIS_BRAKE : AMOTION_EVENT_AXIS_GAS;
                v = fmaxf(v, fminf(1.f, AMotionEvent_getAxisValue(e, fallback, 0)));
                analog[i - 4] = (int16_t)(v * 32767);
                trigger(i - 4);
            }
        }
        float x = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
        float y = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
        hat = (x < -.5f) << 13 | (x > .5f) << 14 | (y < -.5f) << 11 | (y > .5f) << 12;
    } else return 0;
    u32 next = buttons | hat;
    u32 old = __atomic_load_n(&pending, __ATOMIC_RELAXED);
    u32 state;
    do {
        state = (old & 0xffff0000u) | ((next & ~old) << 16) | next;
    } while (!__atomic_compare_exchange_n(&pending, &old, state, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    return 1;
}

static int drain(int fd, int events, void *data)
{
    (void)fd; (void)events;
    AInputQueue *queue = data;
    AInputEvent *event;
    while (AInputQueue_getEvent(queue, &event) >= 0) {
        if (AInputQueue_preDispatchEvent(queue, event)) continue;
        AInputQueue_finishEvent(queue, event, handle(event));
    }
    return 1;
}
void attach_input(ANativeActivity *app, AInputQueue *queue)
{
    (void)app;
    __atomic_store_n(&m0_pad.connected, 1, __ATOMIC_RELAXED);
    AInputQueue_attachLooper(queue, ALooper_forThread(), ALOOPER_POLL_CALLBACK, drain, queue);
}
void detach_input(ANativeActivity *app, AInputQueue *queue)
{
    (void)app;
    AInputQueue_detachLooper(queue);
    input_focus(app, 0);
    __atomic_store_n(&m0_pad.connected, 0, __ATOMIC_RELAXED);
}

static const unsigned char guid[16] = {3,0,0,0,0x5e,4,0,0,0x8e,2,0,0,0,0,0x72,0};
// Win64 returns a 16-byte SDL GUID through a hidden result pointer.
static void *get_guid(void *dest) { return memcpy(dest, guid, sizeof guid); }
static void guid_string(const unsigned char *src, char *dest, int length)
{
    for (int i = 0; i < 16 && length >= 3; ++i, dest += 2, length -= 2)
        snprintf(dest, 3, "%02x", src[i]);
}
void *sdl_impl(const char *name)
{
    if (!strcmp(name, "SDL_JoystickGetGUID")) return get_guid;
    if (!strcmp(name, "SDL_JoystickGetGUIDString")) return guid_string;
    for (const struct m0_shim *s = m0_sdl_shims; s->name; ++s)
        if (!strcmp(name, s->name + 1)) return s->addr;
    return NULL;
}
