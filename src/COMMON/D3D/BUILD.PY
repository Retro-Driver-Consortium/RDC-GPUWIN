#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/D3D/BUILD.PY - D3D9.DLL (GWD3D9.C), x86 and x64.
#
# Usage: python3 src/COMMON/D3D/BUILD.PY <out-dir>
#   <out-dir>/i386/D3D9.DLL, <out-dir>/amd64/D3D9.DLL
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
INC = [os.path.join(HERE, "..", "MESA"), os.path.join(HERE, "..", "NINE", "d3dadapter"),
       os.path.join(HERE, "d3dadapter")]                # the last one: in WINVBE
ARCH = {"i386": ("i686-w64-mingw32", ["-march=i586", "-mno-stack-arg-probe", "-Wl,-e,_GwD3D9Entry@12", "-Wl,--enable-stdcall-fixup",
                                      "-Wl,--major-subsystem-version,3", "-Wl,--minor-subsystem-version,10",
                                      "-Wl,--major-os-version,3", "-Wl,--minor-os-version,10", "-Wl,--image-base,0x69a00000"]),
        "amd64": ("x86_64-w64-mingw32", ["-Wl,-e,GwD3D9Entry", "-Wl,--major-subsystem-version,5",
                                         "-Wl,--minor-subsystem-version,2", "-Wl,--major-os-version,5"])}


def main():
    out = os.path.abspath(sys.argv[1])
    for a, (triple, flags) in ARCH.items():
        d = os.path.join(out, a)
        os.makedirs(d, exist_ok=True)
        res, dll = os.path.join(d, "gwd3d9.res.o"), os.path.join(d, "D3D9.DLL")
        subprocess.check_call([triple + "-windres", "--input-format=rc", os.path.join(HERE, "GWD3D9.RC"), "-o", res])
        subprocess.check_call([triple + "-gcc", "-std=gnu99", "-Os", "-Wall", "-Wno-unused-function", "-ffreestanding", "-fno-builtin",
                               "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-shared", "-nostdlib", "-nostartfiles",
                               "-Wl,--subsystem,windows", "-Wl,--disable-dynamicbase", "-Wl,--disable-nxcompat",
                               "-Wl,--no-insert-timestamp", "-s"] + ["-I" + i for i in INC] + flags +
                              ["-o", dll, os.path.join(HERE, "GWD3D9.DEF"), "-x", "c", os.path.join(HERE, "GWD3D9.C"), "-x", "none", res,
                               "-lgdi32", "-luser32", "-lkernel32", "-lgcc"])
        print("%s: %d bytes" % (dll, os.path.getsize(dll)))


main()
