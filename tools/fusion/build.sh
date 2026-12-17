#!/usr/bin/env bash
# Build SMT1FusionCalculator.exe at the repository root. Needs disc/smt1_en.bin (the user's own disc, English patch),
# Python, git, curl and MSYS2 UCRT64 g++ (C:\msys64).  tools/fusion/validate.py checks the rules against the game.
set -e
cd "$(dirname "$0")/../.."
export PATH="/c/msys64/ucrt64/bin:$PATH"
B=build/fusion; W=third_party/webview; V=third_party/webview2; S=third_party/megaten-fusion-tool
mkdir -p $B $W $V
[ -s $W/webview.h ] || curl -fsSL -o $W/webview.h https://raw.githubusercontent.com/webview/webview/0.11.0/core/include/webview/webview.h
if [ ! -s $V/WebView2.h ]; then
  curl -fsSL -o $B/wv2.zip https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2792.45
  python -c "import zipfile;open('$V/WebView2.h','wb').write(zipfile.ZipFile('$B/wv2.zip').read('build/native/include/WebView2.h'))"
  rm -f $B/wv2.zip
fi
[ -d $S ] || git clone -q --depth 1 https://github.com/aqiu384/megaten-fusion-tool $S
python tools/fusion/extract.py disc/smt1_en.bin $S/src/app/smt1/data $B/data.json
python tools/fusion/make_html.py $B/data.json $B/app.html
(cd tools/fusion && windres fusion.rc -O coff -o ../../$B/fusion_res.o)
g++ -o SMT1FusionCalculator.exe tools/fusion/fusion.cpp $B/fusion_res.o -std=c++17 -O2 -s -static -mwindows -w \
  -DWEBVIEW_STATIC -I$W -I$V -ladvapi32 -lole32 -lshell32 -lshlwapi -luser32 -lversion -ldwmapi
ls -la SMT1FusionCalculator.exe
