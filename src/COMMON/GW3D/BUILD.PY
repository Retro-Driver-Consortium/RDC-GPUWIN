#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/GW3D/BUILD.PY - GW3D.EXE, the 3D test (x86 and x64).
#
# Usage: python3 src/COMMON/GW3D/BUILD.PY <mesa-tree> <out-dir>
#   <mesa-tree>: for include/vulkan
#   GW_VENDOR_BASE (GWAMD, GWINTEL, GWNV, GWVIRT): that vendor's colours
#   GW3D_WINVBE=<folder of wvbui.h>, GW3D_ICON=<file>: WVB3D.EXE of WINVBE
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TARGETS = {"i386": ("i686-w64-mingw32", "_gw3d_start@0"), "amd64": ("x86_64-w64-mingw32", "gw3d_start")}
THEME = {"GWAMD": 1, "GWINTEL": 2, "GWNV": 3, "GWVIRT": 4, "GWOTHER": 7}
PARTS = ("GW3D.C", "GW3DGL.C", "GW3DES.C", "GW3DVK.C", "GW3DCL.C", "GW3DDD.C", "GW3DD7.C", "GW3DD8.C", "GW3DD9.C", "GW3DD10.C", "GW3DD11.C", "GW3DD12.C", "GW3DAL.C")


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode or r.stderr:
        sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        sys.exit("command failed: " + " ".join(cmd[:4]))


def main():
    mesa, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    winvbe = os.environ.get("GW3D_WINVBE")
    theme = THEME.get(os.environ.get("GW_VENDOR_BASE", "").upper(), 0)
    name = "WVB3D.EXE" if winvbe else "GW3D.EXE"
    defs = ["-DGW3D_WINVBE", "-I" + winvbe] if winvbe else ["-DGW_PANEL_VENDOR=%d" % theme]
    for arch, (triple, entry) in TARGETS.items():
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        ico, res = os.path.join(d, "gw3d.ico"), os.path.join(d, "gw3d.res.o")
        if os.environ.get("GW3D_ICON"):
            open(ico, "wb").write(open(os.environ["GW3D_ICON"], "rb").read())
        else:
            run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKICON.PY"), str(theme), ico])
        run([triple + "-windres", "-I" + HERE, "-I" + d] + defs[:1] +
            ["--input-format=rc", os.path.join(HERE, "GW3D.RC"), "-o", res])
        sub = ["-Wl,--major-subsystem-version,3,--minor-subsystem-version,10,--major-os-version,1,--minor-os-version,0",
               "-march=i386", "-mtune=i686", "-mno-stack-arg-probe", "-Wl,--disable-reloc-section"] if arch == "i386" else []
        exe = os.path.join(d, name)
        run([triple + "-gcc"] + defs + sub + ["-Os", "-Wall", "-Wno-unused-function", "-Wno-unknown-pragmas", "-Wno-cast-function-type",
             "-s", "-x", "c", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
             "-I" + os.path.join(mesa, "include"), "-I" + HERE, "-I" + os.path.join(HERE, "..", "MESA"),
             "-I" + os.path.join(HERE, "..", "gl", "mesa26"), "-I" + os.path.join(HERE, "..", "PANEL"), "-nostdlib", "-nostartfiles", "-mwindows", "-Wl,-e," + entry,
             "-Wl,--gc-sections", "-Wl,--no-insert-timestamp", "-o", exe] + [os.path.join(HERE, p) for p in PARTS] +
            ["-x", "none", res, "-lkernel32", "-luser32", "-lgdi32", "-lgcc"])
        print("built", exe, os.path.getsize(exe))


main()
