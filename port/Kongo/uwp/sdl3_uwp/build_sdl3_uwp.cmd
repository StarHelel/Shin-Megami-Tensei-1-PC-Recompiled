@echo off
rem T075 phase 4: build the SDL3-for-UWP layer as a static library (clang-cl, store CRT). No WINAPI_FAMILY_APP:
rem SDL3's headers refuse it; the desktop headers are a superset and /APPCONTAINER + WindowsApp.lib at link time are
rem what keeps the app to UWP APIs.
rem   build_sdl3_uwp.cmd <SDL3 include dir> <output dir>
setlocal
set HERE=%~dp0
set SDLINC=%~1
set OUT=%~2
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 uwp 10.0.26100.0 >nul 2>nul || exit /b 1
set PATH=C:\msys64\ucrt64\bin;%PATH%
if not exist "%OUT%" mkdir "%OUT%"
for %%f in (core video input audio stubs profile) do (
  clang-cl /nologo /std:c++20 /EHsc /MD /O2 /W3 /DUNICODE /D_UNICODE ^
    /I"%SDLINC%" /I"%HERE%." /I"%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt" ^
    /c "%HERE%sdl_uwp_%%f.cpp" /Fo"%OUT%\sdl_uwp_%%f.obj" || exit /b 1
)
clang-cl /nologo /std:c++20 /EHsc /MD /O2 /W3 /DWINAPI_FAMILY=WINAPI_FAMILY_APP /DUNICODE /D_UNICODE ^
  /c "%HERE%sdl_uwp_xaudio.cpp" /Fo"%OUT%\sdl_uwp_xaudio.obj" || exit /b 1
llvm-lib /nologo /OUT:"%OUT%\sdl3_uwp.lib" "%OUT%\sdl_uwp_core.obj" "%OUT%\sdl_uwp_video.obj" "%OUT%\sdl_uwp_input.obj" "%OUT%\sdl_uwp_audio.obj" "%OUT%\sdl_uwp_stubs.obj" "%OUT%\sdl_uwp_profile.obj" "%OUT%\sdl_uwp_xaudio.obj" || exit /b 1
echo built %OUT%\sdl3_uwp.lib
