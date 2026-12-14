// Win32 / baselib functions newer IL2CPP builds (Unity 2023.2: Megabonk) import that the 2020.3 set lacked.
#define _GNU_SOURCE
#include "shim.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <linux/futex.h>

static long fx(void* a, int op, int v, const struct timespec* t) { return syscall(SYS_futex, a, op, v, t, NULL, 0); }

// ---------------- fiber-local storage (no fibers here: per-thread slots) ----------------
#define NFLS 128
static _Atomic int fls_used[NFLS];
static __thread u64 fls_val[NFLS];
W(FlsAlloc)(u64 cb)
{
    for (int i = 0; i < NFLS; i++) { int z = 0; if (atomic_compare_exchange_strong(&fls_used[i], &z, 1)) return i; }
    set_last_error(8); return 0xFFFFFFFF;
}
W(FlsFree)(u64 i) { i = (u32)i; if (i < NFLS) atomic_store(&fls_used[i], 0); return 1; }
W(FlsGetValue)(u64 i) { i = (u32)i; return i < NFLS ? fls_val[i] : 0; }
W(FlsSetValue)(u64 i, u64 v) { i = (u32)i; if (i >= NFLS) return 0; fls_val[i] = v; return 1; }

// ---------------- SleepConditionVariableSRW (same lock word as shim_core's SRW locks: 0 free, -1 writer, >0 readers) ----------------
static void srw_lock(_Atomic int32_t* s, int shared)
{
    for (;;)
    {
        int32_t v = atomic_load(s);
        if (shared ? v >= 0 : v == 0) { if (atomic_compare_exchange_weak(s, &v, shared ? v + 1 : -1)) return; }
        else fx((void*)s, FUTEX_WAIT_PRIVATE, v, NULL);
    }
}
static void srw_unlock(_Atomic int32_t* s, int shared)
{
    if (shared) { if (atomic_fetch_sub(s, 1) == 1) fx((void*)s, FUTEX_WAKE_PRIVATE, INT_MAX, NULL); }
    else { atomic_store(s, 0); fx((void*)s, FUTEX_WAKE_PRIVATE, INT_MAX, NULL); }
}
W(SleepConditionVariableSRW)(u64 cv, u64 lock, u64 ms, u64 flags)
{
    int shared = (u32)flags & 1;   // CONDITION_VARIABLE_LOCKMODE_SHARED
    int32_t seq = atomic_load((_Atomic int32_t*)cv);
    srw_unlock((_Atomic int32_t*)lock, shared);
    struct timespec ts = {(u32)ms / 1000, ((u32)ms % 1000) * 1000000L};
    long r = fx((void*)cv, FUTEX_WAIT_PRIVATE, seq, (u32)ms == INFINITE ? NULL : &ts);
    int e = errno;
    srw_lock((_Atomic int32_t*)lock, shared);
    if (r < 0 && e == ETIMEDOUT) { set_last_error(ERROR_TIMEOUT); return 0; }
    return 1;
}

// ---------------- baselib ----------------
W(Baselib_SystemFutex_Wait)(u64 addr, u64 expected, u64 ms)
{
    struct timespec ts = {(u32)ms / 1000, ((u32)ms % 1000) * 1000000L};
    fx((void*)addr, FUTEX_WAIT_PRIVATE, (int)(int32_t)expected, (u32)ms == 0xFFFFFFFF ? NULL : &ts);
    return 0;
}
W(Baselib_SystemFutex_Notify)(u64 addr, u64 count, u64 strategy) { fx((void*)addr, FUTEX_WAKE_PRIVATE, (u32)count > INT_MAX ? INT_MAX : (int)(u32)count, NULL); return 0; }
W(Baselib_Timer_GetHighPrecisionTimerTicks)(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000000000ull + t.tv_nsec; }
W(Baselib_Thread_YieldExecution)(void) { sched_yield(); return 0; }
W(Baselib_ErrorState_Explain)(u64 err, u64 buf, u64 len, u64 verb) { if (buf && (u32)len) *(char*)buf = 0; return 1; }
// data imports: the IAT entry is the variable's address (peload binds "@@3" names that way)
static double tick_to_ns = 1.0;
static uint32_t cpuid_array[256];   // all zero: no optional CPU features reported
// Baselib_DynamicLibrary_*: handle = LoadLibrary handle; error state {u32 code, ...} set nonzero on failure
static u64 call_shim(const char* name, u64 a, u64 b)
{
    bx_import_t* im = shim_lookup("KERNEL32.dll", name);
    return im && im->fn ? ((u64 (*)(u64, u64))im->fn)(a, b) : 0;
}
static void err_set(u64 err) { if (err) { memset((void*)err, 0, 32); *(u32*)err = 0x01000006; } }
W(Baselib_DynamicLibrary_OpenUtf16)(u64 name, u64 err) { u64 h = call_shim("LoadLibraryW", name, 0); if (!h) err_set(err); return h; }
W(Baselib_DynamicLibrary_FromNativeHandle)(u64 h, u64 type, u64 err) { return h; }
W(Baselib_DynamicLibrary_GetFunction)(u64 h, u64 name, u64 err) { u64 f = call_shim("GetProcAddress", h, name); if (!f) err_set(err); return f; }
W(Baselib_DynamicLibrary_Close)(u64 h) { return 0; }

// ---------------- kernel32 odds and ends ----------------
W(LocalAlloc)(u64 fl, u64 n) { return (u64)((fl & 0x40) ? calloc(1, n ? n : 1) : malloc(n ? n : 1)); }
W(LocalReAlloc)(u64 p, u64 n, u64 fl) { return (u64)realloc((void*)p, n ? n : 1); }
W(LocalFree)(u64 p) { free((void*)p); return 0; }
W(VirtualProtect)(u64 a, u64 n, u64 prot, u64 old) { if (old) *(u32*)old = 0x40; return 1; }
W(SetThreadErrorMode)(u64 m, u64 old) { if (old) *(u32*)old = 0; return 1; }
W(SetThreadDescription)(u64 h, u64 d) { return 0; }
W(GetThreadDescription)(u64 h, u64 out) { if (out) *(u64*)out = 0; return 0x80004001; }
W(OutputDebugStringW)(u64 s) { char* u = w2u((WCHAR16*)s, -1); fprintf(stderr, "[dbg] %s\n", u); free(u); return 0; }
static u64 wput(const char* s, u64 buf, u64 cap)   // returns chars written, or the size needed (with NUL) when it doesn't fit
{
    size_t n = u2w(s, NULL, 0);
    if (!buf || cap <= n) return n + 1;
    u2w(s, (WCHAR16*)buf, cap); ((WCHAR16*)buf)[n] = 0; return n;
}
W(GetTempPathW)(u64 cap, u64 buf) { return wput("C:\\tmp\\", buf, (u32)cap); }
W(GetComputerNameW)(u64 buf, u64 size) { u32 cap = *(u32*)size; u64 r = wput("RETROID", buf, cap); if (r >= cap) { *(u32*)size = (u32)r; set_last_error(111); return 0; } *(u32*)size = (u32)r; return 1; }
W(GetUserNameW)(u64 buf, u64 size) { u32 cap = *(u32*)size; u64 r = wput("player", buf, cap); if (r >= cap) { *(u32*)size = (u32)r; set_last_error(122); return 0; } *(u32*)size = (u32)r + 1; return 1; }
W(GetModuleFileNameA)(u64 mod, u64 buf, u64 n) { const char* p = "C:\\GameAssembly.dll"; size_t l = strlen(p); if ((u32)n <= l) return 0; memcpy((void*)buf, p, l + 1); return l; }
W(K32GetModuleBaseNameW)(u64 proc, u64 mod, u64 buf, u64 n) { u64 r = wput(mod ? "GameAssembly.dll" : "Game.exe", buf, (u32)n); return r; }
W(GetLongPathNameW)(u64 src, u64 dst, u64 cap) { size_t n = wlen((WCHAR16*)src); if ((u32)cap <= n) return n + 1; memmove((void*)dst, (void*)src, (n + 1) * 2); return n; }
W(GetLogicalDrives)(void) { return 4; }
W(DeleteVolumeMountPointW)(u64 p) { return 0; }
W(GetExitCodeProcess)(u64 h, u64 out) { if (out) *(u32*)out = 0; return 1; }
W(CreatePipe)(u64 r, u64 w, u64 sa, u64 n) { set_last_error(ERROR_NOT_SUPPORTED); return 0; }
W(CancelIoEx)(u64 h, u64 ov) { return 1; }
W(GetTimeZoneInformationForYear)(u64 y, u64 dtzi, u64 tzi) { memset((void*)tzi, 0, 172); return 1; }

// ---------------- advapi32: ETW tracing off, time zones ----------------
W(EventRegister)(u64 guid, u64 cb, u64 ctx, u64 h) { if (h) *(u64*)h = 1; return 0; }
W(EventUnregister)(u64 h) { return 0; }
W(EventSetInformation)(u64 h, u64 c, u64 i, u64 n) { return 0; }
W(EventWrite)(u64 h, u64 d, u64 n, u64 p) { return 0; }
W(EventWriteTransfer)(u64 h, u64 d, u64 a, u64 r, u64 n, u64 p) { return 0; }
W(EventWriteEx)(u64 h, u64 d, u64 f, u64 x, u64 a, u64 r, u64 n, u64 p) { return 0; }
W(EventWriteString)(u64 h, u64 l, u64 k, u64 s) { return 0; }
W(EventActivityIdControl)(u64 c, u64 id) { if (id) memset((void*)id, 0, 16); return 0; }
W(EnumerateTraceGuidsEx)(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) { return 50; }
W(GetDynamicTimeZoneInformationEffectiveYears)(u64 tz, u64 first, u64 last) { return 1; }
W(EnumDynamicTimeZoneInformation)(u64 i, u64 tz) { return 259; }

// ---------------- COM / WinRT: not available ----------------
W(CoGetApartmentType)(u64 t, u64 q) { return 0x800401F0; }
W(RoGetActivationFactory)(u64 c, u64 iid, u64 out) { if (out) *(u64*)out = 0; return 0x80040154; }
W(RoGetBufferMarshaler)(u64 out) { if (out) *(u64*)out = 0; return 0x80004001; }
// fast-pass HSTRING: the header (24 bytes, caller-owned) doubles as the handle; we keep {ptr, len} in it
W(WindowsCreateStringReference)(u64 s, u64 n, u64 hdr, u64 out) { if (hdr) { *(u64*)hdr = s; *(u32*)(hdr + 8) = (u32)n; } if (out) *(u64*)out = hdr; return 0; }
W(WindowsDeleteString)(u64 s) { return 0; }
W(WindowsDuplicateString)(u64 s, u64 out) { if (out) *(u64*)out = 0; return 0; }
W(WindowsGetStringRawBuffer)(u64 s, u64 n) { static WCHAR16 z; if (!s) { if (n) *(u32*)n = 0; return (u64)&z; } if (n) *(u32*)n = *(u32*)(s + 8); return *(u64*)s; }
W(GetRestrictedErrorInfo)(u64 out) { if (out) *(u64*)out = 0; return 1; }
W(RoSetErrorReportingFlags)(u64 f) { return 0; }

// ---------------- misc ----------------
W(BCryptGenRandom)(u64 alg, u64 buf, u64 n, u64 fl) { getrandom((void*)buf, (u32)n, 0); return 0; }
W(SymInitialize)(u64 p, u64 s, u64 i) { return 0; }
W(SymFromAddr)(u64 p, u64 a, u64 d, u64 s) { return 0; }

#define E(n) {"KERNEL32.dll", #n, (void*)n, 0}
#define D(dll, n) {dll, #n, (void*)n, 0}
#define B(n, mangled) {"baselib.dll", mangled, (void*)n, 0}
bx_import_t shim_extra_table[] = {
    E(FlsAlloc), E(FlsFree), E(FlsGetValue), E(FlsSetValue), E(SleepConditionVariableSRW),
    E(LocalAlloc), E(LocalReAlloc), E(LocalFree), E(VirtualProtect), E(SetThreadErrorMode), E(SetThreadDescription), E(GetThreadDescription),
    E(OutputDebugStringW), E(GetTempPathW), E(GetComputerNameW), E(GetModuleFileNameA), E(K32GetModuleBaseNameW), E(GetLongPathNameW),
    E(GetLogicalDrives), E(DeleteVolumeMountPointW), E(GetExitCodeProcess), E(CreatePipe), E(CancelIoEx), E(GetTimeZoneInformationForYear),
    D("ADVAPI32.dll", GetUserNameW), D("ADVAPI32.dll", EventRegister), D("ADVAPI32.dll", EventUnregister), D("ADVAPI32.dll", EventSetInformation),
    D("ADVAPI32.dll", EventWrite), D("ADVAPI32.dll", EventWriteTransfer), D("ADVAPI32.dll", EventWriteEx), D("ADVAPI32.dll", EventWriteString),
    D("ADVAPI32.dll", EventActivityIdControl), D("ADVAPI32.dll", EnumerateTraceGuidsEx),
    D("ADVAPI32.dll", GetDynamicTimeZoneInformationEffectiveYears), D("ADVAPI32.dll", EnumDynamicTimeZoneInformation),
    D("ole32.dll", CoGetApartmentType),
    D("api-ms-win-core-winrt-l1-1-0.dll", RoGetActivationFactory), D("api-ms-win-core-winrt-robuffer-l1-1-0.dll", RoGetBufferMarshaler),
    D("api-ms-win-core-winrt-string-l1-1-0.dll", WindowsCreateStringReference), D("api-ms-win-core-winrt-string-l1-1-0.dll", WindowsDeleteString),
    D("api-ms-win-core-winrt-string-l1-1-0.dll", WindowsDuplicateString), D("api-ms-win-core-winrt-string-l1-1-0.dll", WindowsGetStringRawBuffer),
    D("api-ms-win-core-winrt-error-l1-1-0.dll", GetRestrictedErrorInfo), D("api-ms-win-core-winrt-error-l1-1-0.dll", RoSetErrorReportingFlags),
    D("bcrypt.dll", BCryptGenRandom), D("dbghelp.dll", SymInitialize), D("dbghelp.dll", SymFromAddr),
    B(Baselib_SystemFutex_Wait, "?Baselib_SystemFutex_Wait@il2cpp_baselib@@YAXPEAHHI@Z"),
    B(Baselib_SystemFutex_Notify, "?Baselib_SystemFutex_Notify@il2cpp_baselib@@YAXPEAHIW4Baselib_WakeupFallbackStrategy@1@@Z"),
    B(Baselib_Timer_GetHighPrecisionTimerTicks, "?Baselib_Timer_GetHighPrecisionTimerTicks@il2cpp_baselib@@YA_KXZ"),
    B(Baselib_Thread_YieldExecution, "?Baselib_Thread_YieldExecution@il2cpp_baselib@@YAXXZ"),
    B(Baselib_ErrorState_Explain, "?Baselib_ErrorState_Explain@il2cpp_baselib@@YAIPEBUBaselib_ErrorState@1@QEADIW4Baselib_ErrorState_ExplainVerbosity@1@@Z"),
    B(Baselib_DynamicLibrary_OpenUtf16, "?Baselib_DynamicLibrary_OpenUtf16@il2cpp_baselib@@YA?AUBaselib_DynamicLibrary_Handle@1@PEBGPEAUBaselib_ErrorState@1@@Z"),
    B(Baselib_DynamicLibrary_FromNativeHandle, "?Baselib_DynamicLibrary_FromNativeHandle@il2cpp_baselib@@YA?AUBaselib_DynamicLibrary_Handle@1@_KIPEAUBaselib_ErrorState@1@@Z"),
    B(Baselib_DynamicLibrary_GetFunction, "?Baselib_DynamicLibrary_GetFunction@il2cpp_baselib@@YAPEAXUBaselib_DynamicLibrary_Handle@1@PEBDPEAUBaselib_ErrorState@1@@Z"),
    B(Baselib_DynamicLibrary_Close, "?Baselib_DynamicLibrary_Close@il2cpp_baselib@@YAXUBaselib_DynamicLibrary_Handle@1@@Z"),
    {"baselib.dll", "?Baselib_Timer_TickToNanosecondsConversionFactor@il2cpp_baselib@@3NB", (void*)&tick_to_ns, 0},
    {"baselib.dll", "?Detail_Baselib_Cpu_FeatureData_CpuIdArray@il2cpp_baselib@@3QBUDetail_Baselib_Cpu_FeatureData_CpuId@1@B", (void*)cpuid_array, 0},
    {NULL, NULL, NULL, 0}
};
