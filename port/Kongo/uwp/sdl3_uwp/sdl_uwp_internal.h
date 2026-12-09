// T075 phase 4: "SDL3 for UWP" — the SDL3 functions the PSXRecomp runtime calls (164), implemented over CoreWindow,
// Windows.Gaming.Input and XAudio2. Compiled against the real SDL3 3.4 headers, so types, enums and SDL_Event match;
// linked instead of SDL3 in the UWP build. What a console has no use for (OpenGL, the SDL 2D renderer, mouse cursor,
// haptic wheels) is a stub that fails cleanly.
#pragma once
#include <windows.h>
#include <unknwn.h>
#include <SDL3/SDL.h>
#include <mutex>
#include <string>

#include "kongo_uwp.h"

extern "C" void sdluwp_trace(const char *fmt, ...);  // LocalState\uwp.log (sdl_uwp_video.cpp)

namespace sdluwp {

// errors (SDL_GetError is per thread)
bool fail(const char *fmt, ...);

// events: one queue for the whole process; window/keyboard events come from the UI thread (the SDL main thread),
// gamepad hot-plug from Windows.Gaming.Input's threads
void push_event(const SDL_Event &e);
Uint64 now_ns();

// video (sdl_uwp_video.cpp)
void video_attach(void *core_window_abi);  // called on the UI thread by SDL_RunApp before main()
void video_pump();                         // CoreWindow dispatcher: runs window/keyboard handlers

// input (sdl_uwp_input.cpp)
void input_init();
void input_update();

}  // namespace sdluwp
