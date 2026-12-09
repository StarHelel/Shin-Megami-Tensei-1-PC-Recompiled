"""T075: reads the UWP sampling profile (LocalState\\profile.txt, written with KONGO_PROFILE=1 by
port/Kongo/uwp/sdl3_uwp/sdl_uwp_profile.cpp) and names the addresses with the build's PDB.

    python tools/dev/uwp_profile.py <profile.txt> [--exe port/Kongo/build-uwp/Kongo.exe] [--top 40] [--window S]
                                    [--windows]

--windows lists the 10 s windows (start second, samples, share of time in Kongo.exe); --window S reads only the window
that starts at second S (from 0.1.5.0 on), so a slow stretch such as the intros can be profiled apart from the rest.

Prints the share of samples per module, the functions where the thread was (self) and the functions on the stack
(inclusive: counted once per sample). Addresses outside Kongo.exe are reported by module only.
"""
import argparse
import collections
import os
import shutil
import subprocess
import sys

PREFERRED_BASE = 0x140000000


def find_symbolizer():
    for name in ("llvm-symbolizer", "llvm-symbolizer.exe"):
        p = shutil.which(name)
        if p:
            return p
    sys.exit("llvm-symbolizer not found on PATH")


def symbolize(exe, addrs):
    """address (preferred-base VA) -> function name"""
    addrs = sorted(addrs)
    if not addrs:
        return {}
    out = subprocess.run([find_symbolizer(), "--obj=" + exe, "--no-inlines", "--functions=short", "--demangle"],
                         input="\n".join(hex(a) for a in addrs) + "\n", capture_output=True, text=True).stdout
    names = {}
    blocks = [b for b in out.split("\n\n") if b.strip()]
    for a, b in zip(addrs, blocks):
        lines = b.strip().splitlines()
        fn = lines[0] if lines else "??"
        where = os.path.basename(lines[1].rsplit(":", 2)[0]) if len(lines) > 1 else ""
        names[a] = fn if fn != "??" else "?? %s" % hex(a)
        if where and where != "??":
            names[a] += "  [%s]" % where
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("--exe", default=os.path.join("port", "Kongo", "build-uwp", "Kongo.exe"))
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--window", type=int, default=None)
    ap.add_argument("--windows", action="store_true")
    a = ap.parse_args()

    modules, windows = [], {None: []}
    current = None
    for line in open(a.profile, encoding="utf-8", errors="replace"):
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "samples":
            continue
        if parts[0] == "module":
            modules.append((int(parts[1], 16), int(parts[2], 16), " ".join(parts[3:])))
            continue
        if parts[0] == "window":
            current = int(parts[1])
            windows[current] = []
            continue
        windows[current].append((int(parts[0]), [int(x, 16) for x in parts[1:]]))
    if a.windows:
        exe = next(((b, s) for b, s, p in modules if os.path.basename(p).lower() == "kongo.exe"), (0, 0))
        for w, st in windows.items():
            if w is None:
                continue
            n = sum(c for c, _ in st)
            inexe = sum(c for c, s in st if s and exe[0] <= s[0] < exe[0] + exe[1])
            print("window %4ds  %6d samples  %5.1f%% in Kongo.exe" % (w, n, 100.0 * inexe / max(n, 1)))
        return
    if a.window not in windows:
        sys.exit("no window %s (see --windows)" % a.window)
    stacks = windows[a.window]
    total = sum(n for n, _ in stacks)

    def module_of(pc):
        for base, size, path in modules:
            if base <= pc < base + size:
                return base, os.path.basename(path)
        return None, "?"

    exe_base = next((b for b, s, p in modules if os.path.basename(p).lower() == "kongo.exe"), None)

    def key(pc):
        base, name = module_of(pc)
        if base is not None and base == exe_base:
            return ("exe", pc - exe_base + PREFERRED_BASE)
        return ("mod", name)

    exe_addrs = set()
    for n, st in stacks:
        for pc in st:
            k = key(pc)
            if k[0] == "exe":
                exe_addrs.add(k[1])
    names = symbolize(a.exe, exe_addrs)

    def label(k):
        return names.get(k[1], hex(k[1])) if k[0] == "exe" else "<%s>" % k[1]

    by_module, self_c, incl_c = collections.Counter(), collections.Counter(), collections.Counter()
    for n, st in stacks:
        by_module[module_of(st[0])[1]] += n
        self_c[label(key(st[0]))] += n
        seen = set()
        for pc in st:
            seen.add(label(key(pc)))
        for s in seen:
            incl_c[s] += n

    print("samples: %d" % total)
    print("\n== by module (where the thread was)")
    for m, n in by_module.most_common(12):
        print("%6.1f%%  %s" % (100.0 * n / total, m))
    print("\n== self (top %d)" % a.top)
    for f, n in self_c.most_common(a.top):
        print("%6.1f%%  %s" % (100.0 * n / total, f))
    print("\n== inclusive (top %d)" % a.top)
    for f, n in incl_c.most_common(a.top):
        print("%6.1f%%  %s" % (100.0 * n / total, f))


if __name__ == "__main__":
    main()
