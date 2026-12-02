#!/usr/bin/env bash
# Build the launcher: Kongo.exe at the repository root (SDL3 + Dear ImGui, SDL renderer), one static .exe that runs on
# a clean Windows (no SDL3.dll, no C++ runtime) because it is also the installer. MSYS2 UCRT64 g++ (C:\msys64).
cd "$(dirname "$0")/../.."
M=/c/msys64/ucrt64
export PATH="$M/bin:$PATH"
I=third_party/imgui
mkdir -p build/launcher
for f in $I/imgui.cpp $I/imgui_draw.cpp $I/imgui_tables.cpp $I/imgui_widgets.cpp $I/backends/imgui_impl_sdl3.cpp \
         $I/backends/imgui_impl_sdlrenderer3.cpp tools/launcher/launcher.cpp; do
  o=build/launcher/$(basename ${f%.cpp}).o
  [ "$f" -nt "$o" ] || [ ! -f "$o" ] || continue
  g++ -c $f -o $o -O2 -std=c++17 -I$I -I$I/backends -I$M/include -w || exit 1
done
windres tools/launcher/kongo.rc -O coff -o build/launcher/kongo_res.o || exit 1
g++ -o Kongo.exe build/launcher/*.o -static -mwindows $M/lib/libSDL3.a \
  -lsetupapi -lcfgmgr32 -limm32 -lversion -lwinmm -lole32 -loleaut32 -luuid -lshell32 -lgdi32 -luser32 -ladvapi32 \
  -ldxgi -ldinput8 -ldxguid -lhid -liconv 2> build/launcher/link.err
rc=$?; [ $rc = 0 ] || head -30 build/launcher/link.err; exit $rc
