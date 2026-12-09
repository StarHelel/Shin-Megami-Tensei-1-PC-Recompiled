// T075 phase 4: what the UWP layer adds to SDL3 for Kongo's own code (the D3D12 renderer and the data paths).
#pragma once

// SDL_GetPointerProperty(SDL_GetWindowProperties(win), KONGO_PROP_WINDOW_COREWINDOW_POINTER, NULL): the window's
// Windows.UI.Core.CoreWindow as an IUnknown* (ABI), for IDXGIFactory2::CreateSwapChainForCoreWindow.
#define KONGO_PROP_WINDOW_COREWINDOW_POINTER "kongo.window.uwp.corewindow"

#ifdef __cplusplus
extern "C" {
#endif
// UTF-8 folders of the running package (read only: game data) and of its LocalState (writable: settings, saves,
// caches), each ending in a backslash. Valid after SDL_RunApp has started main().
const char *kongo_uwp_package_dir(void);
const char *kongo_uwp_local_dir(void);
// The same two folders as UTF-16, without the trailing backslash (the runtime's file anchors, patch_uwp_file_anchors.py).
#include <wchar.h>
const wchar_t *kongo_uwp_package_dir_w(void);
const wchar_t *kongo_uwp_local_dir_w(void);
// KONGO_PROFILE=1: sample the calling thread into LocalState\profile.txt (sdl_uwp_profile.cpp)
void kongo_uwp_profile_start(void);
#ifdef __cplusplus
}
#endif
