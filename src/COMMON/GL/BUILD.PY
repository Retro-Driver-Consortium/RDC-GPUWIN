#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/GL/BUILD.PY - the small parts of OpenGL, the same in every
# package:
#   i386/GWGL32.DLL, amd64/GWGL32.DLL  the ICD, which loads the renderer
#   i386/OPENGL32.DLL                  for NT 3.1 to 3.51 and the first 95
#   i386/GL31SYS.EXE                   NT 3.1: the pixel format functions of
#                                      GDI32.DLL, forwarded to OPENGL32.DLL
# Usage: python3 src/COMMON/GL/BUILD.PY <out-dir>
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DRV = [("DrvCopyContext", 12), ("DrvCreateContext", 4), ("DrvCreateLayerContext", 8), ("DrvDeleteContext", 4),
       ("DrvDescribeLayerPlane", 20), ("DrvDescribePixelFormat", 16), ("DrvGetLayerPaletteEntries", 20),
       ("DrvGetProcAddress", 4), ("DrvRealizeLayerPalette", 12), ("DrvReleaseContext", 4), ("DrvSetCallbackProcs", 8),
       ("DrvSetContext", 12), ("DrvSetLayerPaletteEntries", 20), ("DrvSetPixelFormat", 8), ("DrvShareLists", 8),
       ("DrvSwapBuffers", 4), ("DrvSwapLayerBuffers", 8), ("DrvValidateVersion", 4)]
WGL = [("wglCopyContext", 12), ("wglCreateContext", 4), ("wglCreateLayerContext", 8), ("wglDeleteContext", 4),
       ("wglDescribeLayerPlane", 20), ("wglGetCurrentContext", 0), ("wglGetCurrentDC", 0), ("wglGetLayerPaletteEntries", 20),
       ("wglGetProcAddress", 4), ("wglMakeCurrent", 8), ("wglRealizeLayerPalette", 12), ("wglSetLayerPaletteEntries", 20),
       ("wglShareLists", 8), ("wglSwapBuffers", 4), ("wglSwapLayerBuffers", 8), ("wglUseFontBitmapsA", 16),
       ("wglUseFontBitmapsW", 16), ("wglUseFontOutlinesA", 32), ("wglUseFontOutlinesW", 32)]
PF = [("ChoosePixelFormat", 8), ("DescribePixelFormat", 16), ("GetPixelFormat", 4), ("SetPixelFormat", 12)]
# NT 3.1 runs only images for subsystem 3.10 and earlier
SUB = ["-Wl,--major-subsystem-version,3,--minor-subsystem-version,10,--major-os-version,1,--minor-os-version,0"]
COMMON = ["-Os", "-Wall", "-Wno-attributes", "-s", "-fno-builtin", "-ffreestanding", "-fno-stack-protector",
          "-fno-asynchronous-unwind-tables", "-nostdlib", "-nostartfiles", "-Wl,--disable-dynamicbase",
          "-Wl,--disable-nxcompat", "-Wl,--no-insert-timestamp"]
OLD = ["-march=i386", "-mno-sse", "-mno-mmx"] + SUB


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    print("built", cmd[cmd.index("-o") + 1], os.path.getsize(cmd[cmd.index("-o") + 1]))


def main():
    out = os.path.abspath(sys.argv[1])
    src = lambda f: os.path.join(HERE, f)
    for arch, cc in (("i386", "i686-w64-mingw32-gcc"), ("amd64", "x86_64-w64-mingw32-gcc")):
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        x86 = arch == "i386"
        with open(os.path.join(d, "gwgl32.def"), "w") as f:
            f.write("LIBRARY GWGL32.DLL\nEXPORTS\n" + "".join(
                "    %s%s\n" % (n, " = %s@%d" % (n, a) if x86 else "") for n, a in DRV))
        run([cc] + COMMON + (OLD + ["-Wl,-e,_GwGlEntry@12", "-Wl,--enable-stdcall-fixup"] if x86 else ["-Wl,-e,GwGlEntry"]) +
            ["-shared", "-Wl,--image-base,0x69f00000", "-Wl,--subsystem,windows", "-o", os.path.join(d, "GWGL32.DLL"),
             os.path.join(d, "gwgl32.def"), "-x", "c", src("GWGL32.C"), "-x", "none", "-lkernel32"])
    d, cc = os.path.join(out, "i386"), "i686-w64-mingw32-gcc"
    names = re.findall(r"^ICD_ENTRY\((\w+)\)", open(src("ICDTABLE.H"), encoding="ascii").read(), re.M)
    with open(os.path.join(d, "stubs.s"), "w") as f:
        f.write(".text\n" + "".join(".globl _gwo_%d\n_gwo_%d: cmpl $0, _gwo_ready\n    jne 1f\n    call _gwo_init\n"
                                    "1:  jmp *_gwo_tab+4*%d\n" % (i, i, i) for i in range(len(names))))
    with open(os.path.join(d, "opengl32.def"), "w") as f:
        f.write("LIBRARY OPENGL32.DLL\nEXPORTS\n" + "".join("    gl%s = gwo_%d\n" % (n, i) for i, n in enumerate(names)) +
                "".join("    %s = %s@%d\n" % (n, n, a) for n, a in WGL) +
                # GDI32's pixel format functions look for these on NT 3.5x and 95
                "".join("    wgl%s = gwg_%s@%d\n" % (n, n, a) for n, a in PF) +
                # and NT 3.1's GDI32 gets them as forwarders (GL31SYS.C)
                "".join("    %s = gwg_%s@%d\n" % (n, n, a) for n, a in PF + [("SwapBuffers", 4)]))
    run([cc] + COMMON + OLD + ["-shared", "-Wl,-e,_GwOglEntry@12", "-Wl,--enable-stdcall-fixup", "-Wl,--image-base,0x69e00000",
                               "-Wl,--subsystem,windows", "-I" + HERE, "-o", os.path.join(d, "OPENGL32.DLL"),
                               os.path.join(d, "opengl32.def"), "-x", "c", src("GWOGL3X.C"), "-x", "none",
                               os.path.join(d, "stubs.s"), "-lgdi32", "-lkernel32"])
    run([cc] + COMMON + OLD + ["-mwindows", "-Wl,-e,_start@0", "-Wno-unused-function", "-Wno-unused-but-set-variable", "-o",
                               os.path.join(d, "GL31SYS.EXE"), "-x", "c", src("GL31SYS.C"), "-x", "none", "-luser32",
                               "-lkernel32", "-lgcc"])


if __name__ == "__main__":
    main()
