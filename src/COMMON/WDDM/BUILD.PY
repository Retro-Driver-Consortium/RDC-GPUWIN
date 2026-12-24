#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# WDDM/BUILD.PY - GWUMD.DLL (GWUMD.C), x86 and x64.
# Usage: python3 src/COMMON/WDDM/BUILD.PY <out-dir>   (<out-dir>/i386/GWUMD.DLL, amd64/GWUMD.DLL)
# The kernel driver is built by NT/BUILD.PY, the part that draws by MESA/BUILD.PY.
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
for a, triple, entry in (("i386", "i686-w64-mingw32", "_GwUmdEntry@12"), ("amd64", "x86_64-w64-mingw32", "GwUmdEntry")):
    d = os.path.join(sys.argv[1], a)
    os.makedirs(d, exist_ok=True)
    dll = os.path.join(d, "GWUMD.DLL")
    subprocess.check_call([triple + "-gcc", "-Os", "-Wall", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                           "-fno-asynchronous-unwind-tables", "-shared", "-nostdlib", "-Wl,--subsystem,windows:6.0",
                           "-Wl,--no-insert-timestamp", "-Wl,--enable-stdcall-fixup", "-s", "-Wl,-e," + entry, "-o", dll,
                           os.path.join(HERE, "GWUMD.DEF"), "-x", "c", os.path.join(HERE, "GWUMD.C"), "-x", "none",
                           "-ladvapi32", "-lkernel32", "-lgcc"])
    print("built", dll)
