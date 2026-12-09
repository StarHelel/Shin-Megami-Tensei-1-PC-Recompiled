@echo off
rem T075 phase 4: build the UWP probe as a loose package in port\Kongo\build-uwp-probe (clang-cl + lld-link, store CRT).
rem Needs Visual Studio 2026 (C++ tools), Windows SDK 10.0.26100 and MSYS2 clang (C:\msys64\ucrt64\bin\clang-cl.exe).
setlocal
set HERE=%~dp0
set OUT=%HERE%..\..\build-uwp-probe
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 uwp 10.0.26100.0 >nul || exit /b 1
set PATH=C:\msys64\ucrt64\bin;%PATH%
if not exist "%OUT%\Assets" mkdir "%OUT%\Assets"
clang-cl /nologo /std:c++20 /EHsc /MD /O2 /W3 /DWINAPI_FAMILY=WINAPI_FAMILY_APP /DUNICODE /D_UNICODE ^
  /I"%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt" ^
  /c "%HERE%probe.cpp" /Fo"%OUT%\probe.obj" || exit /b 1
lld-link /nologo /APPCONTAINER /SUBSYSTEM:WINDOWS /OUT:"%OUT%\KongoProbe.exe" "%OUT%\probe.obj" ^
  WindowsApp.lib d3d12.lib dxgi.lib xaudio2.lib || exit /b 1
copy /y "%HERE%AppxManifest.xml" "%OUT%\" >nul
echo built %OUT%\KongoProbe.exe
