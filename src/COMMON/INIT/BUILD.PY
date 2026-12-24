#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/INIT/BUILD.PY - GWINIT.DLL, which leads programs on Windows 2000, XP
# and Server 2003 to this package's DirectDraw, Direct3D 8 and 9 (GWINIT.C).
#
# Usage: python3 src/COMMON/INIT/BUILD.PY <out-dir> [<file name> [<compiler flags>]]
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def build(out, name="GWINIT.DLL", flags=()):
    for arch, cc, opt in (("i386", "i686-w64-mingw32-gcc", ["-march=i486", "-Wl,-e,_start@12", "-Wl,--image-base,0x6E100000", "-Wl,--kill-at"]),
                          ("amd64", "x86_64-w64-mingw32-gcc", ["-Wl,-e,start", "-Wl,--image-base,0x6E100000"])):
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        subprocess.run([cc, "-shared", "-Os", "-Wall", "-Wno-unknown-pragmas", "-Wno-cast-function-type", "-fno-builtin", "-fno-asynchronous-unwind-tables",
                        "-fno-stack-protector", "-nostdlib", "-s", *flags, *opt, "-Wl,--major-subsystem-version,5", "-Wl,--minor-subsystem-version,0",
                        "-Wl,--major-os-version,5", "-Wl,--minor-os-version,0", "-o", os.path.join(d, name), "-x", "c", os.path.join(HERE, "GWINIT.C"),
                        "-x", "none", "-lkernel32", "-lntdll"], check=True)
        print("built", os.path.join(d, name))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: BUILD.PY <out-dir> [<file name> [<compiler flags>]]")
    build(sys.argv[1], *(sys.argv[2:3] or ["GWINIT.DLL"]), flags=sys.argv[3:])
