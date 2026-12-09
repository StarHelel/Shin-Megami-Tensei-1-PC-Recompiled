"""[KONGO] T075 phase 4: the runtime's few desktop-only Win32 calls, for the UWP (Xbox) build.

A UWP app links against WindowsApp.lib, which leaves out:
  * ConvertThreadToFiber / CreateFiber      -> the Ex variants (in WindowsApp.lib, same behaviour; always)
  * CreateJobObjectA / TerminateJobObject   -> autocompile.c: no compile job (KONGO_UWP)
  * SymInitialize / SymFromAddr / ...       -> freeze_heartbeat.c: freeze dumps without symbols (KONGO_UWP)
  * GetOpenFileNameW                        -> main.cpp: no file picker, the paths come from game.toml (KONGO_UWP)

Only KONGO_UWP builds change behaviour; the fibers' Ex calls are equivalent on the desktop.
Idempotent. Usage: python patch_uwp_desktop_apis.py <psxrecomp>
"""
import pathlib
import sys

EDITS = {
    "runtime/src/psx_fiber.c": [
        ("    void* fib = ConvertThreadToFiber(NULL);",
         "    void* fib = ConvertThreadToFiberEx(NULL, 0); /* [KONGO] T075: Ex is also in WindowsApp.lib (UWP) */"),
        ("    return (psx_fiber_t)CreateFiber((SIZE_T)stack_size,\n"
         "                                    (LPFIBER_START_ROUTINE)entry, arg);",
         "    /* [KONGO] T075: CreateFiberEx (in WindowsApp.lib); commit = stack_size, reserve = default, as CreateFiber */\n"
         "    return (psx_fiber_t)CreateFiberEx((SIZE_T)stack_size, 0, 0,\n"
         "                                      (LPFIBER_START_ROUTINE)entry, arg);"),
    ],
    "runtime/src/autocompile.c": [
        ("    HANDLE job = CreateJobObjectA(NULL, NULL);",
         "#ifdef KONGO_UWP /* [KONGO] T075: no job objects in a UWP app; the child is still terminated on shutdown */\n"
         "    HANDLE job = NULL;\n"
         "#else\n"
         "    HANDLE job = CreateJobObjectA(NULL, NULL);\n"
         "#endif"),
        ("    if (s_job) TerminateJobObject(s_job, 1);\n    else if (proc_dup)",
         "#ifndef KONGO_UWP /* [KONGO] T075 */\n"
         "    if (s_job) TerminateJobObject(s_job, 1);\n"
         "    else\n"
         "#endif\n"
         "    if (proc_dup)"),
    ],
    "runtime/src/freeze_heartbeat.c": [
        ("#include <windows.h>\n#include <dbghelp.h>\n#endif",
         "#include <windows.h>\n#include <dbghelp.h>\n"
         "#ifdef KONGO_UWP /* [KONGO] T075: no DbgHelp in a UWP app: freeze dumps keep the addresses, without symbols */\n"
         "#define SymSetOptions(o) ((DWORD)0)\n"
         "#define SymInitialize(p, s, i) FALSE\n"
         "#define SymFromAddr(p, a, d, s) FALSE\n"
         "#define SymGetModuleInfo64(p, a, m) FALSE\n"
         "#endif\n"
         "#endif"),
    ],
    "runtime/src/main.cpp": [
        ("#ifdef _WIN32\n    // Wide API on purpose: `title` is UTF-8",
         "#if defined(_WIN32) && !defined(KONGO_UWP) /* [KONGO] T075: no file picker in a UWP app */\n"
         "    // Wide API on purpose: `title` is UTF-8"),
        # MSVC has no line buffering (_IOLBF = full buffering) and a UWP app is usually ended from outside (the
        # system, Stop-Process), so the log lost everything after the last full buffer: unbuffered in UWP
        ("    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);\n    std::setvbuf(stderr, nullptr, _IOLBF, BUFSIZ);",
         "#ifdef KONGO_UWP /* [KONGO] T075: MSVC's _IOLBF is full buffering; a killed UWP app lost its log tail */\n"
         "    std::setvbuf(stdout, nullptr, _IONBF, 0);\n    std::setvbuf(stderr, nullptr, _IONBF, 0);\n"
         "#else\n"
         "    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);\n    std::setvbuf(stderr, nullptr, _IOLBF, BUFSIZ);\n"
         "#endif"),
    ],
}


def main() -> int:
    root = pathlib.Path(sys.argv[1])
    for rel, edits in EDITS.items():
        p = root / rel
        raw = p.read_bytes()
        crlf = b"\r\n" in raw
        s = raw.decode("utf-8").replace("\r\n", "\n")
        changed = False
        for old, new in edits:
            if new in s:
                continue
            if s.count(old) != 1:
                print(f"patch_uwp_desktop_apis: anchor not found once in {rel}: {old[:60]!r}", file=sys.stderr)
                return 1
            s = s.replace(old, new)
            changed = True
        if changed:
            if crlf:
                s = s.replace("\n", "\r\n")
            p.write_bytes(s.encode("utf-8"))
            print(f"patched {rel}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
