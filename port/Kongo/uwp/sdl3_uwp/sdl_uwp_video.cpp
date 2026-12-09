// T075 phase 4, SDL3 for UWP: SDL_RunApp (CoreApplication), the one window (the app's CoreWindow), its events,
// keyboard, displays, window properties and paths.
#include "sdl_uwp_internal.h"
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL_main.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <io.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Graphics::Display;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::ViewManagement;

struct SDL_Window {
    std::string title;
    SDL_WindowFlags flags;
};

static SDL_Window s_window;
static bool s_window_made;
static CoreWindow s_core{nullptr};
static std::atomic<int> s_pw{1920}, s_ph{1080};  // CoreWindow size in pixels
static std::atomic<bool> s_focus{true}, s_visible{true};
static std::string s_pkg_dir, s_local_dir;
static std::wstring s_pkg_dir_w, s_local_dir_w;  // without the trailing backslash (std::filesystem anchors)
static bool s_keys[SDL_SCANCODE_COUNT];
static SDL_Keymod s_mod;

#define trace sdluwp_trace
// The layer's own trace, LocalState\uwp.log, written with Win32 calls (independent of the CRT streams).
void sdluwp_trace(const char *fmt, ...) {
    static HANDLE h = INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) {
        if (s_local_dir_w.empty()) return;
        h = CreateFile2((s_local_dir_w + L"\\uwp.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, CREATE_ALWAYS, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
    }
    char b[1024];
    va_list a;
    va_start(a, fmt);
    const int n = vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    DWORD w;
    if (n > 0) WriteFile(h, b, (DWORD)(n < (int)sizeof b ? n : (int)sizeof b - 1), &w, nullptr);
}

static std::string utf8(const wchar_t *w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

static void window_event(SDL_EventType t, int d1 = 0, int d2 = 0) {
    SDL_Event e{};
    e.window.type = t;
    e.window.timestamp = sdluwp::now_ns();
    e.window.windowID = 1;
    e.window.data1 = d1;
    e.window.data2 = d2;
    sdluwp::push_event(e);
}

static void update_size() {
    const auto b = s_core.Bounds();
    double scale = 1.0;
    try { scale = DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel(); } catch (...) {}
    const int w = (int)(b.Width * scale + 0.5), h = (int)(b.Height * scale + 0.5);
    if (w > 0 && h > 0 && (w != s_pw || h != s_ph)) {
        s_pw = w;
        s_ph = h;
        window_event(SDL_EVENT_WINDOW_RESIZED, w, h);
        window_event(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED, w, h);
    }
}

// ---------------------------------------------------------------- keyboard: VirtualKey -> SDL scancode / keycode / name
struct Key { int vk; SDL_Scancode sc; SDL_Keycode kc; const char *name; };
static const Key k_keys[] = {
    {0x0D, SDL_SCANCODE_RETURN, SDLK_RETURN, "Return"}, {0x1B, SDL_SCANCODE_ESCAPE, SDLK_ESCAPE, "Escape"},
    {0x08, SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE, "Backspace"}, {0x09, SDL_SCANCODE_TAB, SDLK_TAB, "Tab"},
    {0x20, SDL_SCANCODE_SPACE, SDLK_SPACE, "Space"}, {0x26, SDL_SCANCODE_UP, SDLK_UP, "Up"},
    {0x28, SDL_SCANCODE_DOWN, SDLK_DOWN, "Down"}, {0x25, SDL_SCANCODE_LEFT, SDLK_LEFT, "Left"},
    {0x27, SDL_SCANCODE_RIGHT, SDLK_RIGHT, "Right"}, {0x21, SDL_SCANCODE_PAGEUP, SDLK_PAGEUP, "PageUp"},
    {0x22, SDL_SCANCODE_PAGEDOWN, SDLK_PAGEDOWN, "PageDown"}, {0x24, SDL_SCANCODE_HOME, SDLK_HOME, "Home"},
    {0x23, SDL_SCANCODE_END, SDLK_END, "End"}, {0x2D, SDL_SCANCODE_INSERT, SDLK_INSERT, "Insert"},
    {0x2E, SDL_SCANCODE_DELETE, SDLK_DELETE, "Delete"}, {0xBD, SDL_SCANCODE_MINUS, SDLK_MINUS, "-"},
    {0xBB, SDL_SCANCODE_EQUALS, SDLK_EQUALS, "="}, {0xA0, SDL_SCANCODE_LSHIFT, SDLK_LSHIFT, "Left Shift"},
    {0xA1, SDL_SCANCODE_RSHIFT, SDLK_RSHIFT, "Right Shift"}, {0xA2, SDL_SCANCODE_LCTRL, SDLK_LCTRL, "Left Ctrl"},
    {0xA3, SDL_SCANCODE_RCTRL, SDLK_RCTRL, "Right Ctrl"}, {0xA4, SDL_SCANCODE_LALT, SDLK_LALT, "Left Alt"},
    {0xA5, SDL_SCANCODE_RALT, SDLK_RALT, "Right Alt"}, {0x10, SDL_SCANCODE_LSHIFT, SDLK_LSHIFT, "Left Shift"},
    {0x11, SDL_SCANCODE_LCTRL, SDLK_LCTRL, "Left Ctrl"}, {0x12, SDL_SCANCODE_LALT, SDLK_LALT, "Left Alt"},
};
static const char *k_digit_names[] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
static const char *k_letter_names[] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                       "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
static const char *k_f_names[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};

static bool vk_to_key(int vk, SDL_Scancode *sc, SDL_Keycode *kc) {
    if (vk >= 'A' && vk <= 'Z') { *sc = (SDL_Scancode)(SDL_SCANCODE_A + vk - 'A'); *kc = (SDL_Keycode)(SDLK_A + vk - 'A'); return true; }
    if (vk >= '1' && vk <= '9') { *sc = (SDL_Scancode)(SDL_SCANCODE_1 + vk - '1'); *kc = (SDL_Keycode)(SDLK_1 + vk - '1'); return true; }
    if (vk == '0') { *sc = SDL_SCANCODE_0; *kc = SDLK_0; return true; }
    if (vk >= 0x70 && vk <= 0x7B) { *sc = (SDL_Scancode)(SDL_SCANCODE_F1 + vk - 0x70); *kc = (SDL_Keycode)(SDLK_F1 + vk - 0x70); return true; }
    for (const Key &k : k_keys)
        if (k.vk == vk) { *sc = k.sc; *kc = k.kc; return true; }
    return false;
}

static SDL_Keymod mod_of(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_LSHIFT: return SDL_KMOD_LSHIFT;
    case SDL_SCANCODE_RSHIFT: return SDL_KMOD_RSHIFT;
    case SDL_SCANCODE_LCTRL: return SDL_KMOD_LCTRL;
    case SDL_SCANCODE_RCTRL: return SDL_KMOD_RCTRL;
    case SDL_SCANCODE_LALT: return SDL_KMOD_LALT;
    case SDL_SCANCODE_RALT: return SDL_KMOD_RALT;
    default: return 0;
    }
}

static void key_event(int vk, bool down, bool repeat) {
    SDL_Scancode sc;
    SDL_Keycode kc;
    if (!vk_to_key(vk, &sc, &kc)) return;
    s_keys[sc] = down;
    const SDL_Keymod m = mod_of(sc);
    s_mod = down ? (SDL_Keymod)(s_mod | m) : (SDL_Keymod)(s_mod & ~m);
    SDL_Event e{};
    e.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = sdluwp::now_ns();
    e.key.windowID = 1;
    e.key.scancode = sc;
    e.key.key = kc;
    e.key.mod = s_mod;
    e.key.down = down;
    e.key.repeat = repeat;
    sdluwp::push_event(e);
}

namespace sdluwp {

void video_attach(void *) {}

void video_pump() {
    if (s_core) s_core.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
}

}  // namespace sdluwp

// ---------------------------------------------------------------- LocalState seeding
// The runtime writes under mods/ (state.toml, .staging), so mods/ lives in LocalState: copied from the package on the
// first launch. Its texture pack stays in the package, whose folder changes with every version: each launch points
// the "pack = ..." values that name a textures/ folder at the current package.
static void seed_local_state() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path pkg(s_pkg_dir_w), local(s_local_dir_w);
    if (!fs::exists(local / L"mods", ec) && fs::is_directory(pkg / L"mods", ec))
        fs::copy(pkg / L"mods", local / L"mods", fs::copy_options::recursive, ec);
    // controller/keyboard layout: the package's (A/X key confirm, B/S key back, as the PC launcher sets for this
    // game) until the player changes it; the runtime would otherwise write its default (A = cross = back here)
    // a plain read/write: fs::copy_file (CopyFile2) is denied here, it carries the package file's security over
    auto copy_plain = [](const fs::path &from, const fs::path &to) {
        std::ifstream src(from, std::ios::binary);
        std::ofstream dst(to, std::ios::binary | std::ios::trunc);
        dst << src.rdbuf();
        trace("kongo-uwp: seed %ls: %s\n", to.filename().c_str(), src && dst ? "ok" : "failed");
    };
    for (const wchar_t *f : {L"input.ini", L"keybinds.ini"})
        if (!fs::exists(local / f, ec) && fs::is_regular_file(pkg / f, ec)) copy_plain(pkg / f, local / f);
    // The PC port's save (package saves_seed\, from port/Kongo/saves): a memory card goes to LocalState\saves when
    // the one there is missing or holds no save (no directory frame in use: first byte 0x51), so a save made on the
    // console is never overwritten; savestates only where the slot is empty.
    auto card_in_use = [](const fs::path &p) {
        std::ifstream in(p, std::ios::binary);
        char frame[128];
        if (!in.read(frame, sizeof frame)) return false;           // header frame
        for (int i = 1; i < 16; i++) {
            if (!in.read(frame, sizeof frame)) return false;
            if ((unsigned char)frame[0] == 0x51) return true;      // first block of a save
        }
        return false;
    };
    const fs::path seed = pkg / L"saves_seed", saves = local / L"saves";
    if (fs::is_directory(seed, ec)) {
        fs::create_directories(saves / L"openbios", ec);
        for (const wchar_t *c : {L"card1.mcd", L"card2.mcd"})
            if (fs::is_regular_file(seed / c, ec) && !card_in_use(saves / c) && card_in_use(seed / c))
                copy_plain(seed / c, saves / c);
        for (const auto &e : fs::directory_iterator(seed / L"openbios", ec))
            if (e.is_regular_file(ec) && !fs::exists(saves / L"openbios" / e.path().filename(), ec))
                copy_plain(e.path(), saves / L"openbios" / e.path().filename());
    }
    const fs::path state = local / L"mods" / L"state.toml";
    std::ifstream in(state, std::ios::binary);
    if (!in) return;
    std::stringstream ss;
    ss << in.rdbuf();
    in.close();
    std::string pkg_fwd = utf8(s_pkg_dir_w.c_str());
    for (char &c : pkg_fwd)
        if (c == '\\') c = '/';
    std::string out, line;
    bool changed = false;
    std::istringstream lines(ss.str());
    while (std::getline(lines, line)) {
        const size_t k = line.find("pack = \""), t = line.find("/textures/");
        if (k != std::string::npos && t != std::string::npos && t > k) {
            const std::string fixed = line.substr(0, k) + "pack = \"" + pkg_fwd + line.substr(t);
            changed |= fixed != line;
            line = fixed;
        }
        out += line + "\n";
    }
    if (!changed) return;
    std::ofstream o(state, std::ios::binary | std::ios::trunc);
    o << out;
}

static void hook_window(CoreWindow const &w) {
    s_core = w;
    w.KeyDown([](CoreWindow const &, KeyEventArgs const &a) {
        key_event((int)a.VirtualKey(), true, a.KeyStatus().WasKeyDown);
        a.Handled(true);
    });
    w.KeyUp([](CoreWindow const &, KeyEventArgs const &a) {
        key_event((int)a.VirtualKey(), false, false);
        a.Handled(true);
    });
    w.Closed([](CoreWindow const &, CoreWindowEventArgs const &) {
        SDL_Event e{};
        e.type = SDL_EVENT_QUIT;
        e.common.timestamp = sdluwp::now_ns();
        sdluwp::push_event(e);
    });
    w.VisibilityChanged([](CoreWindow const &, VisibilityChangedEventArgs const &a) {
        s_visible = a.Visible();
        window_event(a.Visible() ? SDL_EVENT_WINDOW_SHOWN : SDL_EVENT_WINDOW_HIDDEN);
        window_event(a.Visible() ? SDL_EVENT_WINDOW_RESTORED : SDL_EVENT_WINDOW_MINIMIZED);
    });
    w.Activated([](CoreWindow const &, WindowActivatedEventArgs const &a) {
        const bool f = a.WindowActivationState() != CoreWindowActivationState::Deactivated;
        s_focus = f;
        window_event(f ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST);
    });
    w.SizeChanged([](CoreWindow const &, WindowSizeChangedEventArgs const &) { update_size(); });
    // Xbox: B on a controller is also the system "back" command, which would close the app
    try {
        SystemNavigationManager::GetForCurrentView().BackRequested(
            [](winrt::Windows::Foundation::IInspectable const &, BackRequestedEventArgs const &a) { a.Handled(true); });
    } catch (...) {}
}

// ---------------------------------------------------------------- SDL_RunApp: the UWP entry
struct View : implements<View, IFrameworkViewSource, IFrameworkView> {
    SDL_main_func main_fn;
    std::vector<std::string> args;
    int rc = 0;

    IFrameworkView CreateView() { return get_strong().as<IFrameworkView>(); }
    void Initialize(CoreApplicationView const &v) {
        trace("kongo-uwp: Initialize\n");
        // open in full screen (the runtime's default mode); its windowed mode leaves it (SDL_SetWindowBordered)
        try { ApplicationView::PreferredLaunchWindowingMode(ApplicationViewWindowingMode::FullScreen); } catch (...) {}
        v.Activated([this](CoreApplicationView const &, IActivatedEventArgs const &a) {
            if (a.Kind() == ActivationKind::Launch) {
                // arguments of a launch ("--renderer d3d12 ..."), split on spaces
                const std::string s = utf8(a.as<LaunchActivatedEventArgs>().Arguments().c_str());
                size_t i = 0;
                while (i < s.size()) {
                    while (i < s.size() && s[i] == ' ') i++;
                    size_t j = i;
                    while (j < s.size() && s[j] != ' ') j++;
                    if (j > i) args.push_back(s.substr(i, j - i));
                    i = j;
                }
            }
            CoreWindow::GetForCurrentThread().Activate();
        });
    }
    void SetWindow(CoreWindow const &w) {
        trace("kongo-uwp: SetWindow\n");
        hook_window(w);
    }
    void Load(hstring const &) {}
    void Uninitialize() {}
    void Run() {
        trace("kongo-uwp: Run (UI thread %lu)\n", GetCurrentThreadId());
        s_core.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);  // activation
        update_size();
        if (args.empty()) {
            // a plain launch (tile, Dev Home): what the PC launcher passes, with the disc in the package
            args = {"--no-launcher", "--renderer", "d3d12", "--disc", s_pkg_dir + "disc\\smt1_en.cue"};
        }
        std::vector<char *> argv;
        static char exe[] = "Kongo.exe";
        argv.push_back(exe);
        for (auto &a : args) argv.push_back(a.data());
        argv.push_back(nullptr);
        trace("kongo-uwp: package %s\nkongo-uwp: local %s\nkongo-uwp: window %dx%d, main(", s_pkg_dir.c_str(),
                s_local_dir.c_str(), s_pw.load(), s_ph.load());
        for (auto &a : args) trace(" %s", a.c_str());
        trace(" )\n");
        kongo_uwp_profile_start();   // KONGO_PROFILE=1: samples this thread (sdl_uwp_profile.cpp)
        try {
            rc = main_fn((int)argv.size() - 1, argv.data());
        } catch (std::exception const &e) {
            trace("kongo-uwp: main threw: %s\n", e.what());
            rc = 1;
        } catch (...) {
            trace("kongo-uwp: main threw\n");
            rc = 1;
        }
        fflush(nullptr);  // the runtime makes stderr _IOLBF (= fully buffered on MSVC) and CoreApplication::Exit skips the CRT
        trace("kongo-uwp: main returned %d\n", rc);
        CoreApplication::Exit();
    }
};

extern "C" {

const char *kongo_uwp_package_dir(void) { return s_pkg_dir.c_str(); }
const char *kongo_uwp_local_dir(void) { return s_local_dir.c_str(); }
const wchar_t *kongo_uwp_package_dir_w(void) { return s_pkg_dir_w.c_str(); }
const wchar_t *kongo_uwp_local_dir_w(void) { return s_local_dir_w.c_str(); }

// Environment (a UWP app gets none from a launcher). Defaults: the runtime's frame report every 5 s (FPS, emulation
// and render thread busy share) in kongo.out.log, the only way to see the One X's speed. Then LocalState\kongo_env.txt,
// one KEY=VALUE per line (# comments), uploaded through the Device Portal: KONGO_UPSCALER=fsr, KONGO_FSR_MODE=quality,
// PSX_FRAME_REPORT_MS=0 ... without rebuilding the package.
static void load_env() {
    _putenv_s("PSX_FRAME_REPORT_MS", "5000");
    // no replay recording from power-on: a developer tool (SHA-256 and checkpoints of every frame) that took ~10% of
    // the One X's emulation thread (profile 2026-12-09). PSX_REPLAY_RECORD_BOOT=1 in kongo_env.txt brings it back.
    _putenv_s("PSX_REPLAY_RECORD_BOOT", "0");
    // no display history: the debug server's ring copies the whole 1 MB VRAM every frame (2.2% of the One X's
    // emulation thread, profile 2026-12-09) for a lookback nobody reads on a console. PSX_DISPLAY_RING=1 brings it back.
    _putenv_s("PSX_DISPLAY_RING", "0");
    // the package's kongo_env.txt (this build's defaults, e.g. the profiler on in test builds), then LocalState's,
    // which wins: nothing has to be uploaded for a test build
    for (const std::wstring &dir : {s_pkg_dir_w, s_local_dir_w}) {
        std::ifstream in(dir + L"\\kongo_env.txt");
        std::string line;
        while (std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            const size_t eq = line.find('=');
            if (line.empty() || line[0] == '#' || eq == std::string::npos || eq == 0) continue;
            const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
            _putenv_s(key.c_str(), value.c_str());
            fprintf(stderr, "kongo-uwp: env %s=%s (%s)\n", key.c_str(), value.c_str(),
                    dir == s_pkg_dir_w ? "package" : "LocalState");
        }
    }
}

int SDLCALL SDL_RunApp(int, char *[], SDL_main_func mainFunction, void *) {
    init_apartment();
    s_pkg_dir_w = Package::Current().InstalledLocation().Path().c_str();
    s_local_dir_w = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str();
    s_pkg_dir = utf8(s_pkg_dir_w.c_str()) + "\\";
    s_local_dir = utf8(s_local_dir_w.c_str()) + "\\";
    trace("kongo-uwp: start\n");
    seed_local_state();
    trace("kongo-uwp: seeded\n");
    // no console in a UWP app: stderr (almost all of the runtime's output) goes to LocalState\kongo.log, stdout to
    // kongo.out.log. One file each: the store CRT opens files without write sharing, so a second stream cannot reopen
    // the same file (EACCES), and a GUI process has no fd 2 for _dup2. Unbuffered, so a crash keeps the last lines.
    FILE *f;
    const errno_t e1 = _wfreopen_s(&f, (s_local_dir_w + L"\\kongo.out.log").c_str(), L"w", stdout);
    if (e1 == 0) setvbuf(stdout, nullptr, _IONBF, 0);
    const errno_t e2 = _wfreopen_s(&f, (s_local_dir_w + L"\\kongo.log").c_str(), L"w", stderr);
    if (e2 == 0) setvbuf(stderr, nullptr, _IONBF, 0);
    trace("kongo-uwp: freopen stdout %d, stderr %d\n", (int)e1, (int)e2);
    trace("kongo-uwp: stdio ready\n");
    fprintf(stderr, "kongo-uwp: stderr works\n");
    atexit([] { trace("kongo-uwp: process exit\n"); });  // the runtime may exit() from anywhere
    load_env();
    auto v = make_self<View>();
    v->main_fn = mainFunction;
    trace("kongo-uwp: CoreApplication::Run\n");
    try {
        CoreApplication::Run(v.as<IFrameworkViewSource>());
    } catch (winrt::hresult_error const &e) {
        trace("kongo-uwp: CoreApplication::Run failed 0x%08x %ls\n", (unsigned)e.code(), e.message().c_str());
    }
    return v->rc;
}

const char *SDLCALL SDL_GetBasePath(void) { return s_pkg_dir.c_str(); }

// ---------------------------------------------------------------- the window
SDL_Window *SDLCALL SDL_CreateWindow(const char *title, int, int, SDL_WindowFlags flags) {
    trace("sdl: CreateWindow '%s'\n", title ? title : "");
    if (s_window_made) { sdluwp::fail("UWP: only one window"); return nullptr; }
    s_window_made = true;
    s_window.title = title ? title : "";
    s_window.flags = flags & ~(SDL_WindowFlags)(SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    return &s_window;
}
void SDLCALL SDL_DestroyWindow(SDL_Window *) { s_window_made = false; }
SDL_WindowID SDLCALL SDL_GetWindowID(SDL_Window *w) { return w ? 1 : 0; }
SDL_WindowFlags SDLCALL SDL_GetWindowFlags(SDL_Window *w) {
    if (!w) return 0;
    SDL_WindowFlags f = w->flags;
    if (s_focus) f |= SDL_WINDOW_INPUT_FOCUS;
    if (!s_visible) f |= SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED;
    return f;
}
const char *SDLCALL SDL_GetWindowTitle(SDL_Window *w) { return w ? w->title.c_str() : ""; }
bool SDLCALL SDL_SetWindowTitle(SDL_Window *w, const char *t) {
    if (w) w->title = t ? t : "";
    try { ApplicationView::GetForCurrentView().Title(winrt::to_hstring(w->title)); } catch (...) {}
    return true;
}
bool SDLCALL SDL_GetWindowSize(SDL_Window *, int *w, int *h) {
    if (w) *w = s_pw;
    if (h) *h = s_ph;
    return true;
}
bool SDLCALL SDL_GetWindowSizeInPixels(SDL_Window *win, int *w, int *h) { return SDL_GetWindowSize(win, w, h); }
bool SDLCALL SDL_GetWindowPosition(SDL_Window *, int *x, int *y) {
    if (x) *x = 0;
    if (y) *y = 0;
    return true;
}
// Full screen. On Windows the runtime's "borderless" mode (the default, window_fullscreen.h) is a borderless window the
// size of the desktop, never SDL_SetWindowFullscreen(true): here a borderless window is the full-screen view, and
// bringing the borders back (windowed mode) leaves it. SDL_SetWindowFullscreen(false) alone leaves the view as it is,
// since the runtime calls it first on every mode change. (A console is always full screen; this is for the PC.)
static void view_fullscreen(bool on) {
    try {
        auto v = ApplicationView::GetForCurrentView();
        if (on == v.IsFullScreenMode()) return;
        if (on) v.TryEnterFullScreenMode();
        else v.ExitFullScreenMode();
    } catch (...) {}
}
bool SDLCALL SDL_SetWindowFullscreen(SDL_Window *w, bool on) {
    if (w) w->flags = on ? (w->flags | SDL_WINDOW_FULLSCREEN) : (w->flags & ~(SDL_WindowFlags)SDL_WINDOW_FULLSCREEN);
    if (on) view_fullscreen(true);
    return true;
}
bool SDLCALL SDL_SetWindowBordered(SDL_Window *w, bool bordered) {
    if (w) w->flags = bordered ? (w->flags & ~(SDL_WindowFlags)SDL_WINDOW_BORDERLESS) : (w->flags | SDL_WINDOW_BORDERLESS);
    view_fullscreen(!bordered);
    return true;
}
// the rest of the window API has no meaning for a UWP view: accepted and ignored
bool SDLCALL SDL_SetWindowFullscreenMode(SDL_Window *, const SDL_DisplayMode *) { return true; }
bool SDLCALL SDL_SetWindowSize(SDL_Window *, int, int) { return true; }
bool SDLCALL SDL_SetWindowPosition(SDL_Window *, int, int) { return true; }
bool SDLCALL SDL_SetWindowResizable(SDL_Window *, bool) { return true; }
bool SDLCALL SDL_SetWindowIcon(SDL_Window *, SDL_Surface *) { return true; }
bool SDLCALL SDL_MaximizeWindow(SDL_Window *) { return true; }
bool SDLCALL SDL_RestoreWindow(SDL_Window *) { return true; }
bool SDLCALL SDL_SyncWindow(SDL_Window *) { return true; }

SDL_PropertiesID SDLCALL SDL_GetWindowProperties(SDL_Window *w) { return w ? 1 : 0; }
void *SDLCALL SDL_GetPointerProperty(SDL_PropertiesID props, const char *name, void *def) {
    if (props == 1 && name && !strcmp(name, KONGO_PROP_WINDOW_COREWINDOW_POINTER) && s_core)
        return winrt::get_abi(s_core);
    return def;
}

// ---------------------------------------------------------------- displays: one, the size of the view
static SDL_DisplayMode s_mode;
static const SDL_DisplayMode *cur_mode() {
    s_mode = SDL_DisplayMode{};
    s_mode.displayID = 1;
    s_mode.format = SDL_PIXELFORMAT_XRGB8888;
    s_mode.w = s_pw;
    s_mode.h = s_ph;
    s_mode.pixel_density = 1.0f;
    s_mode.refresh_rate = 60.0f;
    s_mode.refresh_rate_numerator = 60;
    s_mode.refresh_rate_denominator = 1;
    return &s_mode;
}
SDL_DisplayID SDLCALL SDL_GetPrimaryDisplay(void) { return 1; }
SDL_DisplayID SDLCALL SDL_GetDisplayForWindow(SDL_Window *) { return 1; }
const SDL_DisplayMode *SDLCALL SDL_GetCurrentDisplayMode(SDL_DisplayID) { return cur_mode(); }
const SDL_DisplayMode *SDLCALL SDL_GetDesktopDisplayMode(SDL_DisplayID) { return cur_mode(); }
SDL_DisplayMode **SDLCALL SDL_GetFullscreenDisplayModes(SDL_DisplayID, int *count) {
    // one block: two pointers (mode, NULL) then the mode, freed by the caller with SDL_free
    void *b = malloc(2 * sizeof(SDL_DisplayMode *) + sizeof(SDL_DisplayMode));
    if (!b) return nullptr;
    SDL_DisplayMode **list = (SDL_DisplayMode **)b;
    SDL_DisplayMode *m = (SDL_DisplayMode *)(list + 2);
    *m = *cur_mode();
    list[0] = m;
    list[1] = nullptr;
    if (count) *count = 1;
    return list;
}
bool SDLCALL SDL_GetClosestFullscreenDisplayMode(SDL_DisplayID, int, int, float, bool, SDL_DisplayMode *closest) {
    if (closest) *closest = *cur_mode();
    return true;
}
bool SDLCALL SDL_GetDisplayBounds(SDL_DisplayID, SDL_Rect *r) {
    if (r) *r = SDL_Rect{0, 0, s_pw, s_ph};
    return true;
}
bool SDLCALL SDL_GetDisplayUsableBounds(SDL_DisplayID id, SDL_Rect *r) { return SDL_GetDisplayBounds(id, r); }

// ---------------------------------------------------------------- keyboard API
const bool *SDLCALL SDL_GetKeyboardState(int *numkeys) {
    if (numkeys) *numkeys = SDL_SCANCODE_COUNT;
    return s_keys;
}
SDL_Keymod SDLCALL SDL_GetModState(void) { return s_mod; }
SDL_Window *SDLCALL SDL_GetKeyboardFocus(void) { return s_window_made && s_focus ? &s_window : nullptr; }

const char *SDLCALL SDL_GetScancodeName(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return k_letter_names[sc - SDL_SCANCODE_A];
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return k_digit_names[sc - SDL_SCANCODE_1 + 1];
    if (sc == SDL_SCANCODE_0) return "0";
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return k_f_names[sc - SDL_SCANCODE_F1];
    for (const Key &k : k_keys)
        if (k.sc == sc) return k.name;
    return "";
}
SDL_Scancode SDLCALL SDL_GetScancodeFromName(const char *name) {
    if (!name || !*name) return SDL_SCANCODE_UNKNOWN;
    for (int i = SDL_SCANCODE_A; i <= SDL_SCANCODE_F12; i++)
        if (!_stricmp(SDL_GetScancodeName((SDL_Scancode)i), name)) return (SDL_Scancode)i;
    for (const Key &k : k_keys)
        if (!_stricmp(k.name, name)) return k.sc;
    if (!_stricmp(name, "Enter")) return SDL_SCANCODE_RETURN;
    return SDL_SCANCODE_UNKNOWN;
}
SDL_Keycode SDLCALL SDL_GetKeyFromScancode(SDL_Scancode sc, SDL_Keymod, bool) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return (SDL_Keycode)(SDLK_A + sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return (SDL_Keycode)(SDLK_1 + sc - SDL_SCANCODE_1);
    if (sc == SDL_SCANCODE_0) return SDLK_0;
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return (SDL_Keycode)(SDLK_F1 + sc - SDL_SCANCODE_F1);
    for (const Key &k : k_keys)
        if (k.sc == sc) return k.kc;
    return SDLK_UNKNOWN;
}
const char *SDLCALL SDL_GetKeyName(SDL_Keycode key) {
    for (int i = SDL_SCANCODE_A; i <= SDL_SCANCODE_F12; i++)
        if (SDL_GetKeyFromScancode((SDL_Scancode)i, 0, false) == key) return SDL_GetScancodeName((SDL_Scancode)i);
    for (const Key &k : k_keys)
        if (k.kc == key) return k.name;
    return "";
}
SDL_Keycode SDLCALL SDL_GetKeyFromName(const char *name) {
    return SDL_GetKeyFromScancode(SDL_GetScancodeFromName(name), 0, false);
}

}  // extern "C"
