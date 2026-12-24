#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GPUWIN.DRV, the display driver for Windows 1.0x, 2.x, 3.0,
# 3.1/3.11 and Windows 95/98/ME (from WINVBE.DRV), with Open Watcom 2 and NASM.
# Usage: python3 src/COMMON/W16/BUILD.PY <out-dir>     (WATCOM: the Open Watcom tree)
#
# One driver per Windows family, the same code with the OEM resources
# (bitmaps, cursors, icons) of that Windows' own VGA driver
# (tools/STOCKRES.PY). A missing msfiles/stock file stops the build: the
# default pointers and icons of Windows must stay (GW_ART=1: the generated
# artwork instead).
#   win1x/gpuwin.drv  Windows 1.0x     EGA1X.DRV (EGA driver of 1.0x)
#   win2x/gpuwin.drv  Windows 2.x      VGA2X.DRV (VGA driver of 2.1x)
#   win30/gpuwin.drv  Windows 3.0      VGA.DRV 3.0
#   win31/gpuwin.drv  Windows 3.1/WfW  VGA.DRV 3.1
#   win9x/gpuwin.drv  Windows 9x       none: USER uses its own, as with FRAMEBUF.DRV

import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
WATCOM = os.environ.get("WATCOM", "/home/claude/tools/ow")

SOURCES = ["UTIL", "VBE", "COLOR", "ROP", "SURF", "BLT", "CURSOR", "ENABLE", "ROBJ", "OUTPUT", "TEXT", "DIB",
           "DIBENG", "DDHAL", "GWDRV"]
# Windows 1.x and 2.x: real mode, no DIBs, no DIB engine and no DirectDraw
SOURCES_OLD = ["UTIL", "VBE", "COLOR", "ROP", "SURF", "BLT", "CURSOR", "ENABLE", "ROBJ", "OUTPUT", "TEXT", "GWDRV"]
# ... whose speed matters: -ox, the others -os (every byte comes from the 640 KB)
FAST_OLD = ("ROP", "SURF", "BLT", "TEXT")

VERSION_RC = """1 VERSIONINFO
FILEVERSION 0,1,0,0
PRODUCTVERSION 0,1,0,0
FILEFLAGSMASK 0x3F
FILEFLAGS 0
FILEOS 0x1
FILETYPE 3
FILESUBTYPE 4
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904E4"
        BEGIN
            VALUE "CompanyName", "RDC (Retro-Driver-Consortium)\\0"
            VALUE "FileDescription", "RDC-GPUWIN display driver\\0"
            VALUE "FileVersion", "0.1.0\\0"
            VALUE "InternalName", "DISPLAY\\0"
            VALUE "LegalCopyright", "GNU General Public License v2\\0"
            VALUE "OriginalFilename", "GPUWIN.DRV\\0"
            VALUE "ProductName", "GPUWIN\\0"
            VALUE "ProductVersion", "0.1.0\\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1252
    END
END
"""


def env():
    e = dict(os.environ)
    e["WATCOM"] = WATCOM
    e["PATH"] = os.pathsep.join([os.path.join(WATCOM, "binl64"), os.path.join(WATCOM, "binl"), e.get("PATH", "")])
    e["INCLUDE"] = os.pathsep.join([os.path.join(WATCOM, "h"), os.path.join(WATCOM, "h", "win")])
    e["EDPATH"] = os.path.join(WATCOM, "eddat")
    return e


def run(cmd, cwd=None):
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd, env=env())
    if r.returncode:
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit("command failed: " + " ".join(cmd[:6]))
    return r


def stock_file(name):
    f = os.path.join(ROOT, "msfiles", "stock", name)
    if not os.path.isfile(f) and os.environ.get("GW_ART") != "1":
        sys.exit("missing " + f + ": the pointers and icons of Windows (README.md, Building from source); "
                 "GW_ART=1 builds with generated artwork")
    return f


def build_old(out, drv, xcf):
    """Windows 1.0x and 2.x: the same objects, linked twice (export list,
    resources and expected version differ)"""
    res = os.path.join(out, "res")
    objd = os.path.join(out, "objold")
    os.makedirs(objd, exist_ok=True)
    cflags = ["-q", "-ml", "-zu", "-s", "-3", "-ox", "-zl", "-zls", "-wx", "-we", "-wcd=303", "-wcd=202",
              "-bt=windows", "-fpi", "-zq", "-i=" + drv, "-DOLDWIN", "-wcd=201", "-wcd=111"] + xcf
    objs = ["entry.obj"]
    for f in SOURCES_OLD:
        cf = cflags if f in FAST_OLD else ["-os" if c == "-ox" else c for c in cflags]
        run(["wcc"] + cf + ["-fo=" + os.path.join(objd, f.lower() + ".obj"), os.path.join(drv, f + ".C")])
        objs.append(f.lower() + ".obj")
    run(["nasm", "-f", "obj", "-DOLDWIN", "-o", os.path.join(objd, "entry.obj"), os.path.join(drv, "ENTRY.ASM")])
    for n, stockf, ver in (("2", "VGA2X.DRV", "0x201"), ("1", "EGA1X.DRV", "0")):
        rdir = os.path.join(out, "res_win%sx" % n)
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKRES2.PY"), res, rdir] +
            (["oldwin1"] if n == "1" else []))
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "STOCKRES.PY"), "old", stock_file(stockf), rdir])
        with open(os.path.join(drv, "DISPLAY%s.LNK" % n)) as f:
            lnk = f.read().replace("\r\n", "\n").replace("libpath /opt/watcom/lib286/dos",
                                                           "libpath " + os.path.join(WATCOM, "lib286", "dos"))
        with open(os.path.join(objd, "display%s.lnk" % n), "w") as f:
            f.write(lnk)
        run(["wlink", "@display%s.lnk" % n, "file", ",".join(objs)], cwd=objd)
        resf = os.path.join(objd, "win%sx.res" % n)
        run(["wrc", "-q", "-r", "-bt=windows", "-30", "-i=" + rdir, "-fo=" + resf, os.path.join(rdir, "gwold.rc")])
        d = os.path.join(out, "win%sx" % n)
        os.makedirs(d, exist_ok=True)
        dst = os.path.join(d, "gpuwin.drv")
        shutil.copy(os.path.join(objd, "gpuwin%s.drv" % n), dst)
        run(["wrc", "-q", "-bt=windows", "-30", resf, dst, "-fe=" + dst])
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "NEFIX.PY"), dst, ver])
        print("built", dst, os.path.getsize(dst))


def main():
    out = os.path.abspath(sys.argv[1])
    xcf = sys.argv[2:]
    objd = os.path.join(out, "obj")
    os.makedirs(objd, exist_ok=True)
    drv = os.path.join(HERE, "DRV")
    # -zc: string literals in the code segment (DGROUP is full)
    cflags = ["-q", "-ml", "-zc", "-zu", "-s", "-3", "-ox", "-zl", "-zls", "-wx", "-we", "-wcd=303", "-wcd=202",
              "-bt=windows", "-fpi", "-zq", "-i=" + drv] + xcf
    objs = []
    for f in SOURCES:
        o = os.path.join(objd, f.lower() + ".obj")
        run(["wcc"] + cflags + ["-fo=" + o, os.path.join(drv, f + ".C")])
        objs.append(o)
    o = os.path.join(objd, "entry.obj")
    run(["nasm", "-f", "obj", "-o", o, os.path.join(drv, "ENTRY.ASM")])
    objs.insert(0, o)
    with open(os.path.join(drv, "DISPLAY.LNK")) as f:
        lnk = f.read().replace("\r\n", "\n").replace("libpath /opt/watcom/lib286/dos",
                                                       "libpath " + os.path.join(WATCOM, "lib286", "dos"))
    with open(os.path.join(objd, "display.lnk"), "w") as f:
        f.write(lnk)
    run(["wlink", "@display.lnk", "file", ",".join(os.path.basename(x) for x in objs)], cwd=objd)
    base = os.path.join(objd, "gpuwin.drv")
    res = os.path.join(out, "res")
    if not os.path.exists(os.path.join(res, "gw16.rc")):
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKRES.PY"), res])
    build_old(out, drv, xcf)
    for name, mode, stockf in (("win30", "w3", "VGA30.DRV"), ("win31", "w3", "VGA31.DRV"), ("win9x", "w9", "-")):
        rdir = os.path.join(out, "res_" + name)
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "STOCKRES.PY"), mode, 
             stockf if stockf == "-" else stock_file(stockf), res, rdir])
        rc = os.path.join(rdir, "gw16.rc")
        if name != "win30":             # Windows 3.0 has no version resources
            with open(rc, "a") as f:
                f.write(VERSION_RC)
        resf = os.path.join(out, name + ".res")
        run(["wrc", "-q", "-r", "-bt=windows", "-30", "-i=" + rdir, "-fo=" + resf, rc])
        d = os.path.join(out, name)
        os.makedirs(d, exist_ok=True)
        dst = os.path.join(d, "gpuwin.drv")
        shutil.copy(base, dst)
        run(["wrc", "-q", "-bt=windows", "-30", resf, dst, "-fe=" + dst])
        print("built", dst, os.path.getsize(dst))


if __name__ == "__main__":
    main()
