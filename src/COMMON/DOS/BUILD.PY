#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GWDOS.COM, the DOS host of the GPU drivers for Windows
# 1.x, 2.x and real mode. The drivers themselves are the Windows 3.x image
# <BASE>.BIN (src/COMMON/W9X/BUILD.PY).
# Usage: python3 src/COMMON/DOS/BUILD.PY <out-dir>
#
# GWDOS32.C (32-bit) is linked twice, 64 KB apart, and tools/MKGWBIN.PY
# makes an image with relocations of it, which GWDOS.ASM carries. GWINST.EXE,
# the installer for MS-DOS, is built with Open Watcom 2.
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
CC = "i686-w64-mingw32-gcc"
BASE = 0x200000
WATCOM = os.environ.get("WATCOM", "/home/claude/tools/ow")


def run(cmd, env=None):
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if r.returncode:
        sys.exit(" ".join(cmd[:4]) + " ...\n" + r.stdout + r.stderr)
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    e, c = os.path.join(out, "gwdose.o"), os.path.join(out, "gwdos32.o")
    run(["i686-w64-mingw32-as", os.path.join(HERE, "GWDOSE.S"), "-o", e])
    run([CC, "-march=i386", "-mtune=i686", "-Os", "-ffreestanding", "--param=min-pagesize=0", "-fno-builtin", "-fno-stack-protector",
         "-fno-asynchronous-unwind-tables", "-fno-jump-tables", "-mno-stack-arg-probe", "-fno-common",
         "-mno-sse", "-mno-mmx", "-Wall", "-x", "c", "-c", os.path.join(HERE, "GWDOS32.C"), "-o", c])
    libgcc = run([CC, "-print-libgcc-file-name"]).strip()
    flat = []
    for i in (0, 1):
        base = BASE + i * 0x10000
        exe, bn = os.path.join(out, "h%d.exe" % i), os.path.join(out, "h%d.bin" % i)
        run(["i686-w64-mingw32-ld", "-e", "_gwd_entry", "--image-base", "0x%X" % (base - 0x1000),
             "--section-alignment", "0x1000", "--file-alignment", "0x200", "--disable-dynamicbase", "--no-seh",
             "-nostdlib", "-Map", exe + ".map", "-o", exe, e, c, libgcc])
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "PE2FLAT.PY"), exe, "0x%X" % base, bn])
        flat.append(bn)
    host = os.path.join(out, "host.bin")
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKGWBIN.PY"), flat[0], flat[1], "0x%X" % BASE, host])
    com = os.path.join(out, "GWDOS.COM")
    run(["nasm", "-f", "bin", '-DHOST="%s"' % host, "-l", os.path.join(out, "gwdos.lst"), "-o", com,
         os.path.join(HERE, "GWDOS.ASM")])
    print("built %s (%d bytes)" % (com, os.path.getsize(com)))
    env = dict(os.environ)
    env["WATCOM"] = WATCOM
    env["PATH"] = os.pathsep.join([os.path.join(WATCOM, "binl64"), os.path.join(WATCOM, "binl"), env.get("PATH", "")])
    env["INCLUDE"] = os.path.join(WATCOM, "h")
    obj, exe = os.path.join(out, "gwinst.obj"), os.path.join(out, "GWINST.EXE")
    run(["wcc", "-q", "-ml", "-bt=dos", "-0", "-os", "-wx", "-wcd=303", "-wcd=202", "-fo=" + obj,
         os.path.join(HERE, "GWINST.C")], env)
    run(["wlink", "system", "dos", "option", "quiet", "option", "stack=8k", "name", exe, "file", obj], env)
    print("built %s (%d bytes)" % (exe, os.path.getsize(exe)))


if __name__ == "__main__":
    main()
