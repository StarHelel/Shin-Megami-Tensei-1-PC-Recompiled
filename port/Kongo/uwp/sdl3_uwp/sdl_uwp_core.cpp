// T075 phase 4, SDL3 for UWP: init, errors, hints, events queue, time, threads, mutexes, atomics, CPU info, misc.
#include "sdl_uwp_internal.h"

#include <atomic>
#include <intrin.h>
#include <process.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>

namespace sdluwp {

static thread_local char t_err[512];

bool fail(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(t_err, sizeof t_err, fmt, a);
    va_end(a);
    return false;
}

static std::mutex s_evlock;
static std::deque<SDL_Event> s_events;

void push_event(const SDL_Event &e) {
    std::lock_guard<std::mutex> l(s_evlock);
    if (s_events.size() < 4096) s_events.push_back(e);
}

static LARGE_INTEGER qpc_freq() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    return f;
}
static const Uint64 s_qpc0 = [] { LARGE_INTEGER x; QueryPerformanceCounter(&x); return (Uint64)x.QuadPart; }();

Uint64 now_ns() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const Uint64 d = (Uint64)c.QuadPart - s_qpc0, f = (Uint64)qpc_freq().QuadPart;
    return d / f * 1000000000ull + d % f * 1000000000ull / f;
}

}  // namespace sdluwp

using namespace sdluwp;

// ---------------------------------------------------------------- init, errors, hints
static SDL_InitFlags s_init;

extern "C" {

const char *SDLCALL SDL_GetError(void) { return t_err; }

bool SDLCALL SDL_Init(SDL_InitFlags flags) { return SDL_InitSubSystem(flags); }
bool SDLCALL SDL_InitSubSystem(SDL_InitFlags flags) {
    sdluwp_trace("sdl: InitSubSystem 0x%x\n", (unsigned)flags);
    if (flags & (SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC)) input_init();
    s_init |= flags;
    return true;
}
SDL_InitFlags SDLCALL SDL_WasInit(SDL_InitFlags flags) { return flags ? (s_init & flags) : s_init; }
void SDLCALL SDL_Quit(void) {
    sdluwp_trace("sdl: Quit\n"); s_init = 0; }

static std::mutex s_hlock;
static std::map<std::string, std::string> s_hints;
bool SDLCALL SDL_SetHintWithPriority(const char *name, const char *value, SDL_HintPriority) {
    if (!name) return false;
    std::lock_guard<std::mutex> l(s_hlock);
    s_hints[name] = value ? value : "";
    return true;
}
bool SDLCALL SDL_SetHint(const char *name, const char *value) {
    return SDL_SetHintWithPriority(name, value, SDL_HINT_NORMAL);
}

void SDLCALL SDL_free(void *mem) { free(mem); }

// ---------------------------------------------------------------- events
void SDLCALL SDL_PumpEvents(void) {
    video_pump();
    input_update();
}
bool SDLCALL SDL_PollEvent(SDL_Event *event) {
    SDL_PumpEvents();
    std::lock_guard<std::mutex> l(s_evlock);
    if (s_events.empty()) return false;
    if (event) {
        *event = s_events.front();
        s_events.pop_front();
    }
    return true;
}
bool SDLCALL SDL_PushEvent(SDL_Event *event) {
    if (!event) return false;
    SDL_Event e = *event;
    if (!e.common.timestamp) e.common.timestamp = now_ns();
    push_event(e);
    return true;
}
void SDLCALL SDL_FlushEvent(Uint32 type) {
    std::lock_guard<std::mutex> l(s_evlock);
    for (auto it = s_events.begin(); it != s_events.end();) it = it->type == type ? s_events.erase(it) : it + 1;
}

// ---------------------------------------------------------------- time
Uint64 SDLCALL SDL_GetPerformanceCounter(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (Uint64)c.QuadPart;
}
Uint64 SDLCALL SDL_GetPerformanceFrequency(void) { return (Uint64)qpc_freq().QuadPart; }
Uint64 SDLCALL SDL_GetTicksNS(void) { return now_ns(); }
Uint64 SDLCALL SDL_GetTicks(void) { return now_ns() / 1000000ull; }
void SDLCALL SDL_Delay(Uint32 ms) { Sleep(ms); }

// ---------------------------------------------------------------- threads
struct SDL_Thread {
    HANDLE h;
    SDL_ThreadFunction fn;
    void *data;
    int status;
    char name[64];
};

static unsigned __stdcall thread_start(void *p) {
    SDL_Thread *t = (SDL_Thread *)p;
    if (t->name[0]) {
        wchar_t w[64];
        MultiByteToWideChar(CP_UTF8, 0, t->name, -1, w, 64);
        SetThreadDescription(GetCurrentThread(), w);
    }
    t->status = t->fn(t->data);
    return 0;
}

SDL_Thread *SDLCALL SDL_CreateThreadRuntime(SDL_ThreadFunction fn, const char *name, void *data, SDL_FunctionPointer,
                                            SDL_FunctionPointer) {
    SDL_Thread *t = (SDL_Thread *)calloc(1, sizeof(SDL_Thread));
    if (!t) return nullptr;
    t->fn = fn;
    t->data = data;
    if (name) strncpy_s(t->name, name, _TRUNCATE);
    t->h = (HANDLE)_beginthreadex(nullptr, 0, thread_start, t, 0, nullptr);
    if (!t->h) {
        free(t);
        fail("could not create thread");
        return nullptr;
    }
    return t;
}
void SDLCALL SDL_WaitThread(SDL_Thread *thread, int *status) {
    if (!thread) return;
    WaitForSingleObject(thread->h, INFINITE);
    CloseHandle(thread->h);
    if (status) *status = thread->status;
    free(thread);
}
bool SDLCALL SDL_SetCurrentThreadPriority(SDL_ThreadPriority p) {
    static const int map[] = {THREAD_PRIORITY_LOWEST, THREAD_PRIORITY_NORMAL, THREAD_PRIORITY_HIGHEST,
                              THREAD_PRIORITY_TIME_CRITICAL};
    return SetThreadPriority(GetCurrentThread(), map[p < 0 ? 0 : p > 3 ? 3 : p]) != 0;
}

// ---------------------------------------------------------------- mutexes (recursive, as SDL's), conditions
struct SDL_Mutex { CRITICAL_SECTION cs; };
struct SDL_Condition { CONDITION_VARIABLE cv; };

SDL_Mutex *SDLCALL SDL_CreateMutex(void) {
    SDL_Mutex *m = (SDL_Mutex *)malloc(sizeof(SDL_Mutex));
    if (m) InitializeCriticalSectionEx(&m->cs, 2000, 0);
    return m;
}
void SDLCALL SDL_DestroyMutex(SDL_Mutex *m) {
    if (!m) return;
    DeleteCriticalSection(&m->cs);
    free(m);
}
void SDLCALL SDL_LockMutex(SDL_Mutex *m) { if (m) EnterCriticalSection(&m->cs); }
void SDLCALL SDL_UnlockMutex(SDL_Mutex *m) { if (m) LeaveCriticalSection(&m->cs); }

SDL_Condition *SDLCALL SDL_CreateCondition(void) {
    SDL_Condition *c = (SDL_Condition *)malloc(sizeof(SDL_Condition));
    if (c) InitializeConditionVariable(&c->cv);
    return c;
}
void SDLCALL SDL_DestroyCondition(SDL_Condition *c) { free(c); }
void SDLCALL SDL_SignalCondition(SDL_Condition *c) { if (c) WakeConditionVariable(&c->cv); }
void SDLCALL SDL_BroadcastCondition(SDL_Condition *c) { if (c) WakeAllConditionVariable(&c->cv); }
void SDLCALL SDL_WaitCondition(SDL_Condition *c, SDL_Mutex *m) {
    if (c && m) SleepConditionVariableCS(&c->cv, &m->cs, INFINITE);
}

// ---------------------------------------------------------------- atomics, spinlocks
int SDLCALL SDL_AddAtomicInt(SDL_AtomicInt *a, int v) { return (int)InterlockedExchangeAdd((volatile LONG *)&a->value, v); }
int SDLCALL SDL_GetAtomicInt(SDL_AtomicInt *a) { return (int)InterlockedOr((volatile LONG *)&a->value, 0); }
int SDLCALL SDL_SetAtomicInt(SDL_AtomicInt *a, int v) { return (int)InterlockedExchange((volatile LONG *)&a->value, v); }
void SDLCALL SDL_LockSpinlock(SDL_SpinLock *lock) {
    while (InterlockedCompareExchange((volatile LONG *)lock, 1, 0) != 0) YieldProcessor();
}
void SDLCALL SDL_UnlockSpinlock(SDL_SpinLock *lock) { InterlockedExchange((volatile LONG *)lock, 0); }

// ---------------------------------------------------------------- CPU features
static bool cpuid_bit(int leaf, int reg, int bit) {
    int r[4];
    __cpuidex(r, leaf, 0);
    return (r[reg] >> bit) & 1;
}
bool SDLCALL SDL_HasSSE2(void) { return cpuid_bit(1, 3, 26); }
bool SDLCALL SDL_HasSSE3(void) { return cpuid_bit(1, 2, 0); }
bool SDLCALL SDL_HasSSE41(void) { return cpuid_bit(1, 2, 19); }
bool SDLCALL SDL_HasSSE42(void) { return cpuid_bit(1, 2, 20); }
bool SDLCALL SDL_HasAVX(void) { return cpuid_bit(1, 2, 28) && (_xgetbv(0) & 6) == 6; }
bool SDLCALL SDL_HasAVX2(void) { return SDL_HasAVX() && cpuid_bit(7, 1, 5); }
bool SDLCALL SDL_HasAVX512F(void) { return SDL_HasAVX() && cpuid_bit(7, 1, 16) && (_xgetbv(0) & 0xE6) == 0xE6; }
bool SDLCALL SDL_HasAltiVec(void) { return false; }
bool SDLCALL SDL_HasNEON(void) { return false; }
bool SDLCALL SDL_HasLSX(void) { return false; }
bool SDLCALL SDL_HasLASX(void) { return false; }

// ---------------------------------------------------------------- misc
void SDLCALL SDL_GUIDToString(SDL_GUID guid, char *psz, int cb) {
    if (!psz || cb <= 0) return;
    int o = 0;
    for (int i = 0; i < 16 && o + 2 < cb; i++) o += snprintf(psz + o, (size_t)(cb - o), "%02x", guid.data[i]);
    psz[o < cb ? o : cb - 1] = 0;
}

bool SDLCALL SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char *title, const char *message, SDL_Window *) {
    // no modal dialogs on a console: it goes to the log (stderr is LocalState\kongo.log)
    fprintf(stderr, "[%s] %s\n", title ? title : "", message ? message : "");
    sdluwp_trace("sdl: MessageBox [%s] %s\n", title ? title : "", message ? message : "");
    fflush(stderr);
    return true;
}

}  // extern "C"
