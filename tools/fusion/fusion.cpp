// SMT1 Fusion Calculator: a window that shows the page embedded in this .exe (resource 1), through the WebView2
// runtime that Windows 10 and 11 already have. Nothing is downloaded and nothing goes online.
#include <webview.h>

#include <dwmapi.h>
#include <fstream>
#include <iterator>

static const char *kTitle = "SMT1 Fusion Calculator";

static std::string resource(int id) {
  HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10)); // 10 = RT_RCDATA
  HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
  return g ? std::string(static_cast<const char *>(LockResource(g)), SizeofResource(nullptr, r)) : std::string();
}

// Next to WebView2's own data: %APPDATA%\<name of this .exe>\settings.json
static std::wstring settings_path() {
  wchar_t exe[MAX_PATH], dir[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, dir))) return L"";
  std::wstring p = std::wstring(dir) + L"\\" + PathFindFileNameW(exe);
  CreateDirectoryW(p.c_str(), nullptr);
  return p + L"\\settings.json";
}

static void fail(const char *why) {
  std::string m = std::string("The window could not be opened.\n\n") + why +
                  "\n\nThis program needs the Microsoft Edge WebView2 Runtime. Windows 11 includes it. On Windows 10, "
                  "install it from https://developer.microsoft.com/microsoft-edge/webview2 and open this program again.";
  MessageBoxA(nullptr, m.c_str(), kTitle, MB_OK | MB_ICONERROR);
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  SetEnvironmentVariableW(L"WEBVIEW2_DEFAULT_BACKGROUND_COLOR", L"FF14151A"); // no white flash while it opens
  try {
    webview::webview w(false, nullptr);
    HWND h = static_cast<HWND>(w.window().value());
    BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    w.set_title(kTitle);

    std::wstring path = settings_path();
    std::ifstream in(path.c_str(), std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!s.empty() && s.size() < 4096) // the page ignores a damaged file
      w.init("try{window.SETTINGS=JSON.parse(" + webview::detail::json_escape(s) + ")}catch(e){}");
    w.bind("saveSettings", [path](const std::string &args) -> std::string {
      std::ofstream(path.c_str(), std::ios::binary) << webview::detail::json_parse(args, "", 0);
      return "";
    });

    // 1380 x 860 at 100% scaling, never larger than the desktop, in the middle of the screen
    UINT dpi = GetDpiForWindow(h);
    RECT a;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &a, 0);
    int W = std::min<int>(MulDiv(1380, dpi, 96), a.right - a.left), H = std::min<int>(MulDiv(860, dpi, 96), a.bottom - a.top);
    SetWindowPos(h, nullptr, a.left + (a.right - a.left - W) / 2, a.top + (a.bottom - a.top - H) / 2, W, H, SWP_NOZORDER);
    w.set_html(resource(1));
    w.run();
  } catch (const std::exception &e) {
    fail(e.what());
    return 1;
  }
  return 0;
}
