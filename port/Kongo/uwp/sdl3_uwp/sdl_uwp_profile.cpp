// T075: a sampling profiler for the thread that runs main() (the emulation thread), usable on the Xbox: no profiler
// there reaches a Dev Mode app. KONGO_PROFILE=1 (LocalState\kongo_env.txt) starts it: about every millisecond the
// thread is suspended, its stack unwound (up to kMaxFrames return addresses) and resumed. Every 10 s the aggregate goes
// to LocalState\profile.txt:
//   module <base> <size> <path>          one per module seen
//   <count> <addr> <addr> ...            one per distinct stack, leaf first
//   window <start s> <samples>           then the stacks of that 10 s window alone (the cumulative ones come first), so
//                                        a slow stretch (the intros) can be told apart from the rest
// tools/dev/uwp_profile.py symbolizes it with the Kongo.map written by the link (build_uwp.cmd).
// Nothing is allocated while the thread is suspended (it may hold the heap lock): the stack goes to a local array.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "kongo_uwp.h"

extern "C" void sdluwp_trace(const char *fmt, ...);

namespace {
constexpr int kMaxFrames = 12;
struct Stack {
    DWORD64 pc[kMaxFrames];
    int n;
    bool operator==(const Stack &o) const {
        if (n != o.n) return false;
        for (int i = 0; i < n; i++)
            if (pc[i] != o.pc[i]) return false;
        return true;
    }
};
struct StackHash {
    size_t operator()(const Stack &s) const {
        size_t h = (size_t)s.n;
        for (int i = 0; i < s.n; i++) h = h * 1000003u ^ (size_t)s.pc[i];
        return h;
    }
};

HANDLE s_target = nullptr;
std::unordered_map<Stack, unsigned, StackHash> s_counts;
std::map<DWORD64, std::pair<DWORD, std::wstring>> s_modules;   // base -> (size, path)
unsigned s_samples = 0;
// one per 10 s window (the first kMaxWindows): the stacks sampled in it
constexpr size_t kMaxWindows = 30;
std::vector<std::pair<unsigned, std::unordered_map<Stack, unsigned, StackHash>>> s_windows;
bool s_windows_full = false;

void note_module(DWORD64 pc) {
    for (auto &m : s_modules)
        if (pc >= m.first && pc < m.first + m.second.first) return;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)pc, &mod) || !mod)
        return;
    const auto *dos = (const IMAGE_DOS_HEADER *)mod;
    const auto *nt = (const IMAGE_NT_HEADERS *)((const char *)mod + dos->e_lfanew);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(mod, path, MAX_PATH);
    s_modules[(DWORD64)mod] = {nt->OptionalHeader.SizeOfImage, path};
}

void write_report() {
    std::wstring file = std::wstring(kongo_uwp_local_dir_w()) + L"\\profile.txt";
    FILE *f = _wfopen(file.c_str(), L"w");
    if (!f) return;
    fprintf(f, "samples %u\n", s_samples);
    for (auto &m : s_modules) fprintf(f, "module %llx %lx %ls\n", m.first, m.second.first, m.second.second.c_str());
    for (auto &e : s_counts) {
        fprintf(f, "%u", e.second);
        for (int i = 0; i < e.first.n; i++) fprintf(f, " %llx", e.first.pc[i]);
        fputc('\n', f);
    }
    for (size_t w = 0; w < s_windows.size(); w++) {
        fprintf(f, "window %zu %u\n", w * 10, s_windows[w].first);
        for (auto &e : s_windows[w].second) {
            fprintf(f, "%u", e.second);
            for (int i = 0; i < e.first.n; i++) fprintf(f, " %llx", e.first.pc[i]);
            fputc('\n', f);
        }
    }
    fclose(f);
}

DWORD WINAPI profiler(void *) {
    ULONGLONG next_report = GetTickCount64() + 10000;
    s_windows.reserve(kMaxWindows);
    s_windows.emplace_back();
    for (;;) {
        Sleep(1);
        Stack s{};
        if (SuspendThread(s_target) == (DWORD)-1) break;
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(s_target, &ctx)) {
            // unwind while suspended (the stack must not move under us); no allocation here
            while (s.n < kMaxFrames && ctx.Rip) {
                s.pc[s.n++] = ctx.Rip;
                DWORD64 image = 0;
                PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &image, nullptr);
                if (!fn) {   // leaf function without unwind data: the return address is on top of the stack
                    ctx.Rip = *(DWORD64 *)ctx.Rsp;
                    ctx.Rsp += 8;
                } else {
                    void *handler_data = nullptr;
                    DWORD64 frame = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx.Rip, fn, &ctx, &handler_data, &frame, nullptr);
                }
            }
        }
        ResumeThread(s_target);
        if (!s.n) continue;
        s_samples++;
        s_counts[s]++;
        if (!s_windows_full) {
            s_windows.back().first++;
            s_windows.back().second[s]++;
        }
        note_module(s.pc[0]);
        for (int i = 1; i < s.n; i++) note_module(s.pc[i]);
        if (GetTickCount64() >= next_report) {
            if (s_windows.size() < kMaxWindows) s_windows.emplace_back();
            else s_windows_full = true;
            write_report();
            next_report += 10000;
        }
    }
    return 0;
}
}  // namespace

// called on the thread that is about to run main()
extern "C" void kongo_uwp_profile_start(void) {
    const char *on = std::getenv("KONGO_PROFILE");
    if (!on || on[0] != '1') return;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
        sdluwp_trace("kongo-uwp: profiler: DuplicateHandle failed %lu\n", GetLastError());
        return;
    }
    HANDLE t = CreateThread(nullptr, 0, profiler, nullptr, 0, nullptr);
    if (t) {
        SetThreadPriority(t, THREAD_PRIORITY_HIGHEST);
        CloseHandle(t);
    }
    sdluwp_trace("kongo-uwp: profiler on (thread %lu)\n", GetCurrentThreadId());
}
