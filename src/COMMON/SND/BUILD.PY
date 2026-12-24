#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - GWSND.DLL, the wave driver of Windows NT (32 and 64 bit).
# Usage: python3 -I src/COMMON/SND/BUILD.PY <out-dir>       (out-dir/i386, out-dir/amd64)

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ARCH = {
    "i386": ("i686-w64-mingw32-", ["-march=i486", "-mtune=i686", "-Wl,-e,_DllMainCRTStartup@12", "-Wl,--enable-stdcall-fixup",
                                   "-Wl,--major-os-version,3,--minor-os-version,10,--major-subsystem-version,3,--minor-subsystem-version,10"]),
    "amd64": ("x86_64-w64-mingw32-", ["-Wl,-e,DllMainCRTStartup",
                                      "-Wl,--major-os-version,5,--minor-os-version,2,--major-subsystem-version,5,--minor-subsystem-version,2"]),
}


def main():
    out = sys.argv[1]
    for a, (p, f) in ARCH.items():
        os.makedirs(os.path.join(out, a), exist_ok=True)
        dll = os.path.join(out, a, "GWSND.DLL")
        res = os.path.join(out, a, "gwsnd.o")
        subprocess.run([p + "windres", os.path.join(HERE, "GWSND.RC"), "-o", res], check=True)
        subprocess.run([p + "gcc", "-shared", "-nostdlib", "-s", "-O2", "-Wall", "-Wextra", "-Wno-cast-function-type", "-fno-builtin",
                        "-Wl,--image-base,0x6E700000", "-Wl,--disable-dynamicbase", "-Wl,--disable-nxcompat", "-Wl,--no-insert-timestamp",
                        "-Wl,--file-alignment,0x200", "-Wl,--section-alignment,0x1000",
                        "-o", dll, "-x", "c", os.path.join(HERE, "GWSNDNT.C"), "-x", "none",
                        os.path.join(HERE, "GWSND.DEF"), res] + f +
                       ["-lwinmm", "-luser32", "-lkernel32", "-lgcc"], check=True)
        os.remove(res)
        print("built", dll, os.path.getsize(dll))


if __name__ == "__main__":
    main()
