#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GWPANEL.EXE for 16-bit Windows with Open Watcom 2 and NASM:
#   win3x/  Windows 3.0 to 3.11
#   win1x/  Windows 1.0x    win2x/  Windows 2.x (OLDWIN: one program, marked
#           for each of the two with tools/NEFIX.PY)
# Usage: python3 src/COMMON/PANEL16/BUILD.PY <out-dir>
#   GW_VENDOR_BASE (GWAMD, GWINTEL, GWNV, GWVIRT): the package's colours

import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
WATCOM = os.environ.get("WATCOM", "/home/claude/tools/ow")
VENDOR = {"GWAMD": 1, "GWINTEL": 2, "GWNV": 3, "GWVIRT": 4, "GWOTHER": 7}.get(os.environ.get("GW_VENDOR_BASE", ""), 0)

# only what Windows 1.01 already has, under the same numbers up to 3.11
IMPORTS = {
    "KERNEL": {"INITTASK": 91, "WAITEVENT": 30, "GETVERSION": 3, "GETPROFILEINT": 57, "WRITEPROFILESTRING": 59,
               "OPENFILE": 74, "_LWRITE": 86, "_LCLOSE": 81, "MAKEPROCINSTANCE": 51, "FREEPROCINSTANCE": 52},
    "USER": {"MESSAGEBOX": 1, "EXITWIN": 2, "INITAPP": 5, "SETTIMER": 10, "KILLTIMER": 12, "GETTICKCOUNT": 13,
             "SETFOCUS": 22, "GETFOCUS": 23, "GETWINDOWRECT": 32, "GETCLIENTRECT": 33, "ENABLEWINDOW": 34,
             "ISWINDOWENABLED": 35, "BEGINPAINT": 39, "ENDPAINT": 40, "CREATEWINDOW": 41, "SHOWWINDOW": 42,
             "DESTROYWINDOW": 53, "MOVEWINDOW": 56, "REGISTERCLASS": 57, "SETSCROLLPOS": 62, "SETSCROLLRANGE": 64,
             "GETDC": 66, "RELEASEDC": 68, "DRAWTEXT": 85, "DIALOGBOX": 87, "ENDDIALOG": 88, "GETDLGITEM": 91,
             "SETDLGITEMTEXT": 92, "CHECKDLGBUTTON": 97, "ISDLGBUTTONCHECKED": 98, "SENDDLGITEMMESSAGE": 101,
             "MAPDIALOGRECT": 103, "DEFWINDOWPROC": 107, "PEEKMESSAGE": 109, "WAITMESSAGE": 112,
             "TRANSLATEMESSAGE": 113, "DISPATCHMESSAGE": 114, "UPDATEWINDOW": 124, "INVALIDATERECT": 125,
             "GETWINDOWWORD": 133, "LOADCURSOR": 173, "GETSYSTEMMETRICS": 179},
    "GDI": {"SETBKCOLOR": 1, "SETBKMODE": 2, "SETTEXTCOLOR": 9, "LINETO": 19, "MOVETO": 20, "ELLIPSE": 24, "PATBLT": 29,
            "TEXTOUT": 33, "POLYGON": 36, "ESCAPE": 38, "SELECTOBJECT": 45, "CREATEFONT": 56, "CREATEPEN": 61,
            "CREATESOLIDBRUSH": 66, "DELETEOBJECT": 69, "GETDEVICECAPS": 80, "GETSTOCKOBJECT": 87,
            "GETTEXTEXTENT": 91, "GETNEARESTCOLOR": 154},
}


def main():
    out = os.path.abspath(sys.argv[1])
    objd = os.path.join(out, "obj")
    os.makedirs(objd, exist_ok=True)
    env = dict(os.environ)
    env["WATCOM"] = WATCOM
    env["PATH"] = os.pathsep.join([os.path.join(WATCOM, "binl64"), os.path.join(WATCOM, "binl"), env.get("PATH", "")])
    env["INCLUDE"] = os.pathsep.join([os.path.join(WATCOM, "h"), os.path.join(WATCOM, "h", "win")])

    def run(cmd, cwd=None):
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd, env=env)
        if r.returncode:
            sys.stdout.write(r.stdout + r.stderr)
            sys.exit("command failed: " + " ".join(cmd[:4]))
        return r

    ico = os.path.join(objd, "gwpanel.ico")
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKICON.PY"), str(VENDOR), ico, "old"])
    common = ["wcc", "-q", "-ml", "-zW", "-bt=windows", "-os", "-s", "-wx", "-wcd=303", "-wcd=202",
              "-dGW_PANEL_VENDOR=%d" % VENDOR, "-i=" + objd]
    rc = ["wrc", "-q", "-bt=windows", "-30"]
    rci = ["-i=" + os.path.join(WATCOM, "h", "win"), "-i=" + os.path.join(HERE, "..", "PANEL"), "-i=" + objd]
    libs = "libpath " + os.path.join(WATCOM, "lib286", "dos")

    # Windows 3.x
    for f in ("GWPANEL", "SPRINTF"):
        run(common + ["-2", "-fo=" + os.path.join(objd, f.lower() + "3.obj"), os.path.join(HERE, f + ".C")])
    run(rc + ["-r"] + rci + ["-fo=" + os.path.join(objd, "gwpanel3.res"), os.path.join(HERE, "GWPANEL3.RC")])
    os.makedirs(os.path.join(out, "win3x"), exist_ok=True)
    dst = os.path.join(out, "win3x", "GWPANEL.EXE")
    with open(os.path.join(objd, "gwpanel3.lnk"), "w") as fo:
        fo.write("system windows\noption quiet\nname %s\noption description 'GPUWIN Control Panel'\n"
                 "option stack=10k\noption heapsize=4k\nfile gwpanel3.obj,sprintf3.obj\n" % dst)
    run(["wlink", "@gwpanel3.lnk"], cwd=objd)
    run(rc + [os.path.join(objd, "gwpanel3.res"), dst, "-fe=" + dst])
    print("built", dst, os.path.getsize(dst))

    # Windows 1.x and 2.x
    for f in ("GWPANEL", "SPRINTF"):
        run(common + ["-0", "-zl", "-dOLDWIN", "-fo=" + os.path.join(objd, f.lower() + ".obj"),
                      os.path.join(HERE, f + ".C")])
    run(["nasm", "-f", "obj", "-o", os.path.join(objd, "start.obj"), os.path.join(HERE, "START.ASM")])
    lnk = ["format windows", "name gwpanel.exe", "option description 'GPUWIN Control Panel'", "option stack=16k",
           "option heapsize=2k", "option nodefaultlibs", "option quiet", "option map=gwpanel.map", libs,
           "library clibl.lib", "segment type CODE PRELOAD FIXED", "segment type DATA PRELOAD MOVEABLE"]
    lnk += ["import %s %s.%d" % (n, m, o) for m, t in IMPORTS.items() for n, o in t.items()]
    with open(os.path.join(objd, "gwpanel.lnk"), "w") as fo:
        fo.write("\n".join(lnk) + "\n")
    run(["wlink", "@gwpanel.lnk", "file", "start.obj,gwpanel.obj,sprintf.obj"], cwd=objd)
    run(rc + ["-r"] + rci + ["-fo=" + os.path.join(objd, "gwpanel1.res"), os.path.join(HERE, "GWPANEL1.RC")])
    exe = os.path.join(objd, "gwpanel.exe")
    run(rc + [os.path.join(objd, "gwpanel1.res"), exe, "-fe=" + exe])
    for d, ver in (("win1x", "0"), ("win2x", "0x201")):
        os.makedirs(os.path.join(out, d), exist_ok=True)
        dst = os.path.join(out, d, "GWPANEL.EXE")
        shutil.copy(exe, dst)
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "NEFIX.PY"), dst, ver])
        print("built", dst, os.path.getsize(dst))


if __name__ == "__main__":
    main()
