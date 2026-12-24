#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/SETUP/BUILD.PY - build GWSETUP.EXE, the GPUWIN installer, for x86
# (Windows NT 3.1 and later, Windows 95 and later) and x64 (XP x64, 2003
# x64), without a C runtime.
# Usage: python3 src/COMMON/SETUP/BUILD.PY <out-dir>
# (GW_VENDOR_BASE=GWAMD and so on: the installer of that vendor package; GW_WINVBE=<icon>:
# SETUP3D.EXE, WINVBE's 3D parts for the display driver that is installed)
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
THEME = {"GWAMD": 1, "GWINTEL": 2, "GWNV": 3, "GWVIRT": 4, "GWOTHER": 7}
TARGETS = {"i386": ("i686-w64-mingw32-gcc", "_gwsetup_start@0"),
           "amd64": ("x86_64-w64-mingw32-gcc", "gwsetup_start")}


def main():
    out = sys.argv[1]
    for arch, (cc, entry) in TARGETS.items():
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        base = os.environ.get("GW_VENDOR_BASE")   # a vendor package: GWAMD, ...
        names = ['-DGW_BASE="%s"' % base.upper(), '-DGW_SVC="%s"' % base.lower()] if base else []
        theme = THEME.get((base or "").upper(), 0)
        name = "GWSETUP.EXE"
        if os.environ.get("GW_WINVBE"):           # WINVBE's 3D parts: its colours, no display driver
            names, theme, name = ["-DGW_WINVBE"], 6, "SETUP3D.EXE"
        ico, res = os.path.join(d, "gwsetup.ico"), os.path.join(d, "gwsetup.res.o")
        for c in (["cp", os.environ["GW_WINVBE"], ico] if theme == 6 else
                  [sys.executable, "-I", os.path.join(ROOT, "tools", "MKICON.PY"), str(theme), ico],
                  [cc[:-3] + "windres", "-I" + HERE, "-I" + d, "--input-format=rc", os.path.join(HERE, "GWSETUP.RC"), "-o", res]):
            r = subprocess.run(c, capture_output=True, text=True)
            if r.returncode:
                sys.exit(r.stdout + r.stderr)
        names.append("-DGW_PANEL_VENDOR=%d" % theme)
        # x86: NT 3.1 runs only images for subsystem 3.10 and earlier
        sub = ["-Wl,--major-subsystem-version,3,--minor-subsystem-version,10,--major-os-version,1,"
               "--minor-os-version,0", "-march=i386", "-mtune=i686", "-mno-stack-arg-probe",
               "-Wl,--disable-reloc-section"] if arch == "i386" else []
        cmd = [cc] + names + sub + ["-Os", "-Wall", "-Wno-unused-function", "-Wno-unknown-pragmas", "-Wno-cast-function-type", "-s", "-x", "c",
               "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-nostdlib", "-mwindows",
               "-nostartfiles", "-Wl,-e," + entry, "-o", os.path.join(d, name),
               os.path.join(HERE, "GWSETUP.C"), "-x", "none", res, "-lgdi32", "-lkernel32", "-ladvapi32", "-luser32", "-lgcc"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout + r.stderr)
        print("built", os.path.join(d, name))


if __name__ == "__main__":
    main()
