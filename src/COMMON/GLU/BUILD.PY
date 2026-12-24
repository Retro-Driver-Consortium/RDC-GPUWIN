#!/usr/bin/env python3
# src/COMMON/GLU/BUILD.PY - GLU32.DLL, x86 and x64: OpenGL's utility library 1.3
# for Windows versions that come without it (NT 3.1, 95) or with 1.1 of 1994
# (NT 3.5x): mip maps, polygons with holes, quadrics, NURBS.
#
# It is SGI's own code (SGI Free Software License B), as in Mesa 7.8.2's tree,
# compiled for a 486, with CRTDLL.DLL.
#
# Usage: python3 src/COMMON/GLU/BUILD.PY <mesa-7.8.2> <work-dir> <i386|amd64>
#   GW_MINGW: mingw-w64's source tree of the version that is installed (32 bit)
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import glob
import importlib.machinery
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader(name, loader))
    loader.exec_module(m)
    return m


def main():
    tree, work, arch = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3]
    x86 = arch == "i386"
    w = load("winedbuild", os.path.join(HERE, "..", "WINED3D", "BUILD.PY"))
    t, run = w.TRIPLE[arch], w.run
    glu = os.path.join(tree, "src", "glu", "sgi")
    obj, out = os.path.join(work, "obj"), os.path.join(work, "bin")
    os.makedirs(obj, exist_ok=True)
    os.makedirs(out, exist_ok=True)
    inc = ["-I" + os.path.join(glu, "include"), "-I" + os.path.join(tree, "include")] + \
          ["-I" + os.path.join(glu, "libnurbs", d) for d in ("interface", "internals", "nurbtess")]
    base = ["-c", "-O2", "-w", "-DNDEBUG", "-DRESOLVE_3D_TEXTURE_SUPPORT", "-DLIBRARYBUILD", "-DBUILD_GL32", "-include", os.path.join(HERE, "GWGLU.H")] + inc + \
           (["-march=i486", "-mtune=generic", "-mfpmath=387"] if x86 else [])
    files = [f for f in glob.glob(os.path.join(glu, "libtess", "*.c")) + glob.glob(os.path.join(glu, "libutil", "*.c")) if
             os.path.basename(f) not in ("priorityq-heap.c",)]
    files += glob.glob(os.path.join(glu, "libnurbs", "*", "*.cc"))
    objs = []
    for f in sorted(files):
        o = os.path.join(obj, os.path.basename(os.path.dirname(f)) + "_" + os.path.splitext(os.path.basename(f))[0] + ".o")
        cxx = f.endswith(".cc")
        run([t + ("-g++" if cxx else "-gcc")] + base + (["-fno-exceptions", "-fno-rtti", "-fpermissive", "-std=gnu++98"] if cxx else ["-std=gnu99"]) + [f, "-o", o])
        objs.append(o)
    names = re.findall(r"^\s+(glu\w+)", open(os.path.join(glu, "glu.def")).read(), re.M)
    d = os.path.join(obj, "glu32.def")
    sizes = {}
    for o in objs:
        for n, s in re.findall(r" T _(glu\w+)@(\d+)", run([t + "-nm", o])):
            sizes[n] = s
    names = sorted(set(names) | {"gluErrorUnicodeStringEXT"})
    g = os.path.join(obj, "gwglu.o")
    run([t + "-gcc"] + base + ["-std=gnu99", "-x", "c", os.path.join(HERE, "GWGLU.C"), "-o", g])
    sizes["gluErrorUnicodeStringEXT"] = "4"
    objs.append(g)
    with open(d, "w") as f:
        f.write("LIBRARY GLU32.DLL\nEXPORTS\n" + "".join("    %s%s\n" % (n, " = %s@%s" % (n, sizes[n]) if x86 else "") for n in names if not x86 or n in sizes))
    for f, n in [(os.path.join(HERE, "..", "WINED3D", "GWCOMPDD.C"), "gwcompdd")] + \
                ([(os.path.join(HERE, "..", "USER", "GWCOMPAT", "GWCRT.C"), "gwcrt")] if x86 else []):
        run([t + "-gcc", "-O2", "-w", "-c", "-x", "c"] + (["-march=i486", "-mtune=generic"] if x86 else []) + [f, "-o", os.path.join(obj, n + ".o")])
        objs.append(os.path.join(obj, n + ".o"))
    crt = [w.crt486(os.environ.get("GW_MINGW"), obj, ["stdio/mingw_vfprintf.c"])] if x86 else []
    o, m = os.path.join(out, "GLU32.DLL"), os.path.join(obj, "glu32.map")
    run([t + "-gcc", "-shared", "-static", "-s", "-Wl,-e," + ("_gw_dll_entry@12" if x86 else "gw_dll_entry"), "-Wl,-Map," + m, "-o", o, d] + objs + crt +
        ["-Wl,--enable-stdcall-fixup", "-Wl,--gc-sections", "-Wl,--no-insert-timestamp", "-lopengl32", "-lgdi32", "-luser32", "-ladvapi32", "-lntdll"] + (["-lmingwex", "-lmsvcrt"] + crt if x86 else []))
    if x86:
        load("mesabuild", os.path.join(HERE, "..", "MESA", "BUILD.PY")).crtdll(o, t + "-gcc")
        w.check486(o, t, m, ())
    print("built", o, os.path.getsize(o), "%d functions" % len(names))


main()
