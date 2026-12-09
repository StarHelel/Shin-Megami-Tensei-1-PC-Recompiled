@echo off
rem T075 phase 4: build Kongo as a UWP app (x64, store CRT) into port\Kongo\build-uwp\Kongo.exe.
rem   build_uwp.cmd [configure]
rem Same CMake project as the desktop build, compiled with KONGO_UWP; the final link swaps SDL3 for uwp\sdl3_uwp.
rem (WindowsApp.lib in CMake's link flags: the store CRT's startup needs it, even in CMake's test programs.)
setlocal
set KONGO=%~dp0..
set BUILD=%KONGO%\build-uwp
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 uwp 10.0.26100.0 >nul 2>nul || exit /b 1
set PATH=C:\msys64\ucrt64\bin;%PATH%
rem line tables only (a PDB beside the exe, never packaged): the profiler (sdl_uwp_profile.cpp) names functions with it
rem -march=btver2: the Xbox One X CPU is a Jaguar (AVX, BMI1, F16C, MOVBE; no FMA, so float results do not change).
rem -flto=thin: the runtime calls many small functions across files at every guest basic block; ThinLTO inlines them.
set OPTFLAGS=-march=btver2 -flto=thin
set CFLAGS=-DKONGO_UWP %OPTFLAGS% -gcodeview -gline-tables-only
set CXXFLAGS=-DFMT_CONSTEVAL= -DKONGO_UWP %OPTFLAGS% -gcodeview -gline-tables-only /I%KONGO:\=/%/uwp/sdl3_uwp
if "%1"=="configure" (
  cmake -S "%KONGO%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_LINKER=lld-link "-DCMAKE_AR:FILEPATH=%KONGO:\=/%/uwp/llvm-lib.cmd" -DCMAKE_RC_COMPILER=llvm-rc -DCMAKE_MT=mt -DPSX_SDL3_FETCH=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=TRUE "-DCMAKE_IGNORE_PREFIX_PATH=C:/msys64/ucrt64;C:/msys64" -DZLIB_ROOT=%KONGO:\=/%/build-msvc-deps/zlib -DZLIB_USE_STATIC_LIBS=ON "-DCMAKE_C_FLAGS=%CFLAGS% /DWIN32 /D_WINDOWS" "-DCMAKE_CXX_FLAGS=%CXXFLAGS% /DWIN32 /D_WINDOWS /EHsc" -DCMAKE_EXE_LINKER_FLAGS=WindowsApp.lib -DCMAKE_SHARED_LINKER_FLAGS=WindowsApp.lib || exit /b 1
)
rem every object and library of Kongo.exe (its desktop link, against SDL3, is not needed)
ninja -C "%BUILD%" -k 0 Kongo.exe >"%BUILD%\ninja.log" 2>&1
rem only the desktop link may fail; a failed object or library would leave stale ones in the UWP link
findstr /R /C:"^FAILED:.*\.obj" /C:"^FAILED:.*\.lib" "%BUILD%\ninja.log" && (echo build failed: see %BUILD%\ninja.log & exit /b 1)
call "%~dp0sdl3_uwp\build_sdl3_uwp.cmd" "%BUILD%\_deps\sdl3-src\include" "%BUILD%\sdl3_uwp" || exit /b 1
python -I "%~dp0uwp_link.py" "%BUILD%" "%BUILD%\uwp.rsp" "%BUILD%\sdl3_uwp\sdl3_uwp.lib" || exit /b 1
cd /d "%BUILD%"
lld-link /nologo /APPCONTAINER /SUBSYSTEM:WINDOWS /STACK:67108864,67108864 /ERRORLIMIT:0 /OUT:Kongo.exe /DEBUG /PDB:Kongo.pdb /OPT:REF /OPT:ICF /opt:lldltojobs=all /lldltocache:lto.cache @uwp.rsp || exit /b 1
echo built %BUILD%\Kongo.exe
