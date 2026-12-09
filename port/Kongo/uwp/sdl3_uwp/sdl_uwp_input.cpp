// T075 phase 4, SDL3 for UWP: gamepads (Windows.Gaming.Input), plus the joystick/haptic calls the runtime makes.
#include "sdl_uwp_internal.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>

#include <cstdlib>
#include <cstring>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::Gaming::Input;

struct SDL_Gamepad {
    SDL_JoystickID id;
    Gamepad pad{nullptr};
    GamepadReading reading{};
    Uint64 rumble_until_ns;
    bool open;
};

static std::mutex s_lock;
static std::vector<SDL_Gamepad *> s_pads;  // every pad seen; disconnected ones have pad == nullptr
static SDL_JoystickID s_next_id = 1;
static bool s_inited;

static void device_event(SDL_EventType t, SDL_JoystickID id) {
    SDL_Event e{};
    e.gdevice.type = t;
    e.gdevice.timestamp = sdluwp::now_ns();
    e.gdevice.which = id;
    sdluwp::push_event(e);
}

static SDL_Gamepad *find(SDL_JoystickID id) {
    for (SDL_Gamepad *g : s_pads)
        if (g->id == id && g->pad) return g;
    return nullptr;
}

static void added(Gamepad const &p) {
    SDL_JoystickID id;
    {
        std::lock_guard<std::mutex> l(s_lock);
        for (SDL_Gamepad *g : s_pads)
            if (g->pad == p) return;
        SDL_Gamepad *g = new SDL_Gamepad{};
        g->id = id = s_next_id++;
        g->pad = p;
        s_pads.push_back(g);
    }
    device_event(SDL_EVENT_GAMEPAD_ADDED, id);
}

static void removed(Gamepad const &p) {
    SDL_JoystickID id = 0;
    {
        std::lock_guard<std::mutex> l(s_lock);
        for (SDL_Gamepad *g : s_pads)
            if (g->pad == p) {
                id = g->id;
                g->pad = nullptr;  // the handle stays valid (SDL_GamepadConnected = false) until closed
            }
    }
    if (id) device_event(SDL_EVENT_GAMEPAD_REMOVED, id);
}

namespace sdluwp {

void input_init() {
    if (s_inited) return;
    s_inited = true;
    Gamepad::GamepadAdded([](auto const &, Gamepad const &p) { added(p); });
    Gamepad::GamepadRemoved([](auto const &, Gamepad const &p) { removed(p); });
    for (Gamepad const &p : Gamepad::Gamepads()) added(p);
}

void input_update() {
    if (!s_inited) return;
    const Uint64 now = now_ns();
    std::lock_guard<std::mutex> l(s_lock);
    for (SDL_Gamepad *g : s_pads) {
        if (!g->pad) continue;
        try {
            g->reading = g->pad.GetCurrentReading();
            if (g->rumble_until_ns && now >= g->rumble_until_ns) {
                g->pad.Vibration(GamepadVibration{});
                g->rumble_until_ns = 0;
            }
        } catch (...) {}
    }
}

}  // namespace sdluwp

extern "C" {

void SDLCALL SDL_UpdateGamepads(void) { sdluwp::input_update(); }

SDL_JoystickID *SDLCALL SDL_GetJoysticks(int *count) {
    sdluwp::input_init();
    std::lock_guard<std::mutex> l(s_lock);
    std::vector<SDL_JoystickID> ids;
    for (SDL_Gamepad *g : s_pads)
        if (g->pad) ids.push_back(g->id);
    SDL_JoystickID *r = (SDL_JoystickID *)malloc((ids.size() + 1) * sizeof(SDL_JoystickID));
    if (!r) return nullptr;
    for (size_t i = 0; i < ids.size(); i++) r[i] = ids[i];
    r[ids.size()] = 0;
    if (count) *count = (int)ids.size();
    return r;
}
bool SDLCALL SDL_IsGamepad(SDL_JoystickID id) {
    std::lock_guard<std::mutex> l(s_lock);
    return find(id) != nullptr;
}
SDL_Gamepad *SDLCALL SDL_OpenGamepad(SDL_JoystickID id) {
    std::lock_guard<std::mutex> l(s_lock);
    SDL_Gamepad *g = find(id);
    if (!g) { sdluwp::fail("no gamepad %u", (unsigned)id); return nullptr; }
    g->open = true;
    return g;
}
SDL_Gamepad *SDLCALL SDL_GetGamepadFromID(SDL_JoystickID id) {
    std::lock_guard<std::mutex> l(s_lock);
    for (SDL_Gamepad *g : s_pads)
        if (g->id == id && g->open) return g;
    return nullptr;
}
void SDLCALL SDL_CloseGamepad(SDL_Gamepad *g) {
    if (!g) return;
    std::lock_guard<std::mutex> l(s_lock);
    g->open = false;
    if (g->pad) try { g->pad.Vibration(GamepadVibration{}); } catch (...) {}
}
bool SDLCALL SDL_GamepadConnected(SDL_Gamepad *g) {
    std::lock_guard<std::mutex> l(s_lock);
    return g && g->pad;
}
const char *SDLCALL SDL_GetGamepadName(SDL_Gamepad *g) { return g ? "Xbox Controller" : nullptr; }
Uint16 SDLCALL SDL_GetGamepadVendor(SDL_Gamepad *g) { return g ? 0x045E : 0; }   // Microsoft
Uint16 SDLCALL SDL_GetGamepadProduct(SDL_Gamepad *g) { return g ? 0x02EA : 0; }  // Xbox One controller
SDL_Joystick *SDLCALL SDL_GetGamepadJoystick(SDL_Gamepad *g) { return (SDL_Joystick *)g; }
SDL_JoystickID SDLCALL SDL_GetJoystickID(SDL_Joystick *j) { return j ? ((SDL_Gamepad *)j)->id : 0; }

static SDL_GUID guid_for(SDL_JoystickID id) {
    // the layout SDL uses for an XInput-style pad: bus 0x03 (USB), vendor 045E, product 02EA, then the id
    SDL_GUID g{};
    const Uint8 b[16] = {0x03, 0x00, 0x00, 0x00, 0x5E, 0x04, 0x00, 0x00, 0xEA, 0x02, 0x00, 0x00, 0x00, 0x00, 0x78, (Uint8)id};
    memcpy(g.data, b, 16);
    return g;
}
SDL_GUID SDLCALL SDL_GetJoystickGUID(SDL_Joystick *j) { return guid_for(SDL_GetJoystickID(j)); }
SDL_GUID SDLCALL SDL_GetJoystickGUIDForID(SDL_JoystickID id) { return guid_for(id); }

static GamepadButtons button_bit(SDL_GamepadButton b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return GamepadButtons::A;
    case SDL_GAMEPAD_BUTTON_EAST: return GamepadButtons::B;
    case SDL_GAMEPAD_BUTTON_WEST: return GamepadButtons::X;
    case SDL_GAMEPAD_BUTTON_NORTH: return GamepadButtons::Y;
    case SDL_GAMEPAD_BUTTON_BACK: return GamepadButtons::View;
    case SDL_GAMEPAD_BUTTON_START: return GamepadButtons::Menu;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return GamepadButtons::LeftThumbstick;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return GamepadButtons::RightThumbstick;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return GamepadButtons::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return GamepadButtons::RightShoulder;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return GamepadButtons::DPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return GamepadButtons::DPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return GamepadButtons::DPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return GamepadButtons::DPadRight;
    default: return GamepadButtons::None;  // (Guide belongs to the system)
    }
}
bool SDLCALL SDL_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b) {
    if (!g) return false;
    const GamepadButtons bit = button_bit(b);
    std::lock_guard<std::mutex> l(s_lock);
    return bit != GamepadButtons::None && g->pad && (g->reading.Buttons & bit) == bit;
}
static Sint16 stick(double v) {
    const double s = v * 32767.0;
    return (Sint16)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
}
Sint16 SDLCALL SDL_GetGamepadAxis(SDL_Gamepad *g, SDL_GamepadAxis a) {
    if (!g) return 0;
    std::lock_guard<std::mutex> l(s_lock);
    if (!g->pad) return 0;
    const GamepadReading &r = g->reading;
    switch (a) {  // SDL: +Y is down, triggers 0..32767
    case SDL_GAMEPAD_AXIS_LEFTX: return stick(r.LeftThumbstickX);
    case SDL_GAMEPAD_AXIS_LEFTY: return stick(-r.LeftThumbstickY);
    case SDL_GAMEPAD_AXIS_RIGHTX: return stick(r.RightThumbstickX);
    case SDL_GAMEPAD_AXIS_RIGHTY: return stick(-r.RightThumbstickY);
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return stick(r.LeftTrigger);
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return stick(r.RightTrigger);
    default: return 0;
    }
}
bool SDLCALL SDL_GamepadHasAxis(SDL_Gamepad *g, SDL_GamepadAxis a) {
    return g && a >= SDL_GAMEPAD_AXIS_LEFTX && a <= SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
}
bool SDLCALL SDL_RumbleGamepad(SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 ms) {
    if (!g) return false;
    std::lock_guard<std::mutex> l(s_lock);
    if (!g->pad) return false;
    GamepadVibration v{};
    v.LeftMotor = low / 65535.0;
    v.RightMotor = high / 65535.0;
    try { g->pad.Vibration(v); } catch (...) { return false; }
    g->rumble_until_ns = (low || high) && ms ? sdluwp::now_ns() + (Uint64)ms * 1000000ull : 0;
    return true;
}

// SDL's own mapping names (SDL_gamepad.c), including the legacy a/b/x/y
SDL_GamepadButton SDLCALL SDL_GetGamepadButtonFromString(const char *s) {
    static const struct { const char *n; SDL_GamepadButton b; } k[] = {
        {"a", SDL_GAMEPAD_BUTTON_SOUTH}, {"b", SDL_GAMEPAD_BUTTON_EAST}, {"x", SDL_GAMEPAD_BUTTON_WEST},
        {"y", SDL_GAMEPAD_BUTTON_NORTH}, {"south", SDL_GAMEPAD_BUTTON_SOUTH}, {"east", SDL_GAMEPAD_BUTTON_EAST},
        {"west", SDL_GAMEPAD_BUTTON_WEST}, {"north", SDL_GAMEPAD_BUTTON_NORTH}, {"back", SDL_GAMEPAD_BUTTON_BACK},
        {"guide", SDL_GAMEPAD_BUTTON_GUIDE}, {"start", SDL_GAMEPAD_BUTTON_START},
        {"leftstick", SDL_GAMEPAD_BUTTON_LEFT_STICK}, {"rightstick", SDL_GAMEPAD_BUTTON_RIGHT_STICK},
        {"leftshoulder", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rightshoulder", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {"dpup", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpdown", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {"dpleft", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpright", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {"misc1", SDL_GAMEPAD_BUTTON_MISC1}, {"touchpad", SDL_GAMEPAD_BUTTON_TOUCHPAD}};
    if (s)
        for (auto &e : k)
            if (!_stricmp(s, e.n)) return e.b;
    return SDL_GAMEPAD_BUTTON_INVALID;
}
SDL_GamepadAxis SDLCALL SDL_GetGamepadAxisFromString(const char *s) {
    static const struct { const char *n; SDL_GamepadAxis a; } k[] = {
        {"leftx", SDL_GAMEPAD_AXIS_LEFTX}, {"lefty", SDL_GAMEPAD_AXIS_LEFTY}, {"rightx", SDL_GAMEPAD_AXIS_RIGHTX},
        {"righty", SDL_GAMEPAD_AXIS_RIGHTY}, {"lefttrigger", SDL_GAMEPAD_AXIS_LEFT_TRIGGER},
        {"righttrigger", SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}};
    if (s) {
        if (*s == '+' || *s == '-') s++;
        for (auto &e : k)
            if (!_stricmp(s, e.n)) return e.a;
    }
    return SDL_GAMEPAD_AXIS_INVALID;
}

// ---------------------------------------------------------------- haptic: only the JogCon wheel uses it; none here
SDL_Haptic *SDLCALL SDL_OpenHapticFromJoystick(SDL_Joystick *) { sdluwp::fail("UWP: no haptic devices"); return nullptr; }
void SDLCALL SDL_CloseHaptic(SDL_Haptic *) {}
Uint32 SDLCALL SDL_GetHapticFeatures(SDL_Haptic *) { return 0; }
SDL_HapticEffectID SDLCALL SDL_CreateHapticEffect(SDL_Haptic *, const SDL_HapticEffect *) { return -1; }
bool SDLCALL SDL_UpdateHapticEffect(SDL_Haptic *, SDL_HapticEffectID, const SDL_HapticEffect *) { return false; }
bool SDLCALL SDL_RunHapticEffect(SDL_Haptic *, SDL_HapticEffectID, Uint32) { return false; }
bool SDLCALL SDL_StopHapticEffect(SDL_Haptic *, SDL_HapticEffectID) { return false; }
bool SDLCALL SDL_StopHapticEffects(SDL_Haptic *) { return false; }

}  // extern "C"
