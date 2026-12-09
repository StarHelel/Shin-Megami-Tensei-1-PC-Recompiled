// T075 phase 4, SDL3 for UWP: XAudio2's engine, created with the app-partition xaudio2.h (a direct import of
// XAudio2Create from the system's XAudio2 2.9). The desktop header, which the SDL-facing files get because SDL3 refuses
// WINAPI_FAMILY_APP, would LoadLibraryEx it instead. No SDL here, so this file builds as an app.
#include <windows.h>
#include <xaudio2.h>

extern "C" HRESULT kongo_uwp_xaudio2_create(IXAudio2 **out) {
    return XAudio2Create(out, 0, XAUDIO2_DEFAULT_PROCESSOR);
}
