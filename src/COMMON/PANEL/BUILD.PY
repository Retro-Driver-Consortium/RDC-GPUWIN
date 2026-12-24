#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GWPANEL.EXE (x86 and x64), the GPUWIN Control Panel.
# Usage: python3 src/COMMON/PANEL/BUILD.PY <out-dir>
# GW_VENDOR_BASE (GWAMD, GWINTEL, GWNV, GWVIRT): a vendor package's build, in
# that vendor's colours until the adapter is known.
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TARGETS = {"i386": ("i686-w64-mingw32", "_gwpanel_start@0"), "amd64": ("x86_64-w64-mingw32", "gwpanel_start")}
THEME = {"GWAMD": 1, "GWINTEL": 2, "GWNV": 3, "GWVIRT": 4, "GWOTHER": 7}


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode or r.stderr:
        sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        sys.exit("command failed: " + " ".join(cmd[:4]))


def main():
    out = os.path.abspath(sys.argv[1])
    base = os.environ.get("GW_VENDOR_BASE", "").upper()
    theme = THEME.get(base, 0)
    for arch, (triple, entry) in TARGETS.items():
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        ico, res = os.path.join(d, "gwpanel.ico"), os.path.join(d, "gwpanel.res.o")
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKICON.PY"), str(theme), ico])
        run([triple + "-windres", "-I" + HERE, "-I" + d, "--input-format=rc", os.path.join(HERE, "GWPANEL.RC"), "-o", res])
        defs = ["-DGW_PANEL_VENDOR=%d" % theme]
        if base:
            defs.append('-DGW_SVC="%s"' % base.lower())
        # x86: NT 3.1 runs only images for subsystem 3.10 and earlier, and
        # Windows 95 and it load no image that names a newer one
        sub = ["-Wl,--major-subsystem-version,3,--minor-subsystem-version,10,--major-os-version,1,"
               "--minor-os-version,0", "-march=i386", "-mtune=i686", "-mno-stack-arg-probe",
               "-Wl,--disable-reloc-section"] if arch == "i386" else []
        run([triple + "-gcc"] + defs + sub + ["-Os", "-Wall", "-Wno-unused-function", "-s", "-x", "c", "-ffreestanding",
             "-fno-builtin", "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-nostdlib", "-nostartfiles",
             "-mwindows", "-Wl,-e," + entry, "-o", os.path.join(d, "GWPANEL.EXE"), os.path.join(HERE, "GWPANEL.C"),
             "-x", "none", res, "-lkernel32", "-luser32", "-lgdi32", "-ladvapi32", "-lgcc"])
        print("built", os.path.join(d, "GWPANEL.EXE"), os.path.getsize(os.path.join(d, "GWPANEL.EXE")))


if __name__ == "__main__":
    main()
