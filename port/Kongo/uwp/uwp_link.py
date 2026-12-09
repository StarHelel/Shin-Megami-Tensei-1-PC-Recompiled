"""T075 phase 4: link Kongo.exe's objects as a UWP app.

Reads the Ninja build that CMake wrote for Kongo.exe, keeps its objects and project libraries, drops SDL3 and the
desktop system libraries, and writes a lld-link response file with the SDL3-for-UWP layer and WindowsApp.lib instead.
Usage: python uwp_link.py <build dir> <out.rsp> [extra objects/libs...]
"""
import re
import sys

bdir, out = sys.argv[1], sys.argv[2]
extra = sys.argv[3:]
lines = open(bdir + "/build.ninja", encoding="utf-8").read().split("\n")
i = next(k for k, l in enumerate(lines) if l.startswith("build Kongo.exe:"))
head = lines[i]
while head.endswith("$"):
    i += 1
    head = head[:-1] + lines[i]
deps = head.split(":", 1)[1].split("|")[0].split()[1:]  # drop the rule name
objs = [d.replace("$ ", " ") for d in deps if d.endswith((".obj", ".res"))]
libs = []
for l in lines[i + 1:i + 30]:
    m = re.match(r"\s+LINK_LIBRARIES = (.*)", l)
    if m:
        # project libraries: those with a path, or a bare *.lib that CMake built in the build dir
        libs = [x for x in m.group(1).split() if ("\\" in x or "/" in x or re.match(r"psx_.*\.lib$", x))]
        break
libs = [x for x in libs if "SDL3" not in x]
system = ["WindowsApp.lib", "d3d12.lib", "dxgi.lib", "xaudio2.lib"]
with open(out, "w") as f:
    for x in objs + libs + extra + system:
        f.write('"%s"\n' % x)
print(len(objs), "objects,", len(libs), "project libs")
