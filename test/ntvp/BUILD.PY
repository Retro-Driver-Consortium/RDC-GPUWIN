#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# BUILD.PY - build the NT video port test bench: the bare-metal test kernel
# with the real GPUWIN.SYS (i386) inside and NTVP.C as its video port.
# Usage: python3 test/ntvp/BUILD.PY <upstream-dir> <out-dir>

import os
import shutil
import sys
import importlib.machinery
import importlib.util


def _load(name, path):
    """a tool module of GPUWIN (upper-case .PY names need an explicit loader)"""
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
gwsrc = _load("gwsrc", os.path.join(ROOT, "tools", "GWSRC.PY"))
run = gwsrc.run


def main():
    up, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    nt = os.path.join(out, "nt")
    run([sys.executable, "-I", os.path.join(ROOT, "src", "COMMON", "NT", "BUILD.PY"), up, nt, "i386"])
    objs = []
    # GPUWIN.SYS and GPUWIN.DLL as data (_binary_gpuwin_sys_start, ...)
    for f in ("gpuwin.sys", "gpuwin.dll"):
        shutil.copy(os.path.join(nt, "i386", f), os.path.join(out, f))
        o = os.path.join(out, f.replace(".", "_") + ".o")
        run(["objcopy", "-I", "binary", "-O", "elf32-i386", "-B", "i386", f, os.path.basename(o)], cwd=out)
        objs.append(o)
    # the video port and the GDI engine, compiled as Windows code, converted to ELF
    for f in ("NTVP.C", "NTENG.C"):
        o = os.path.join(out, f.lower().replace(".c", ".obj"))
        run(["i686-w64-mingw32-gcc", "-O2", "-march=i686", "-ffreestanding", "-fno-builtin", "-fno-leading-underscore",
             "-mno-stack-arg-probe", "-fno-asynchronous-unwind-tables", "-mno-sse", "-Wall", "-Wno-pointer-sign",
             "-I" + os.path.join(nt, "dstub"), "-D_X86_=1", "-x", "c", "-c", os.path.join(HERE, f), "-o", o])
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "COFF2ELF.PY"), o, o + ".o"])
        objs.append(o + ".o")
    # GWDRM's control device: kernel functions and a process's requests (DDK and DRM headers)
    o = os.path.join(out, "ntdrm.obj")
    run(["i686-w64-mingw32-gcc", "-O2", "-march=i686", "-ffreestanding", "-fno-builtin", "-fno-leading-underscore",
         "-mno-stack-arg-probe", "-fno-asynchronous-unwind-tables", "-mno-sse", "-Wall", "-Wno-pointer-sign",
         "-isystem", "/usr/share/mingw-w64/include/ddk", "-I" + os.path.join(ROOT, "src", "COMMON", "GWOS", "INC"),
         "-I" + os.path.join(up, "linux", "include", "uapi"),
         "-D_X86_=1", "-x", "c", "-c", os.path.join(HERE, "NTDRM.C"), "-o", o])
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "COFF2ELF.PY"), o, o + ".o"])
    objs.append(o + ".o")
    # bare-metal services
    o = os.path.join(out, "gwosbm.o")
    run(["gcc", "-m32", "-march=i686", "-ffreestanding", "-nostdinc", "-fno-builtin", "-fno-pic", "-fno-stack-protector",
         "-O2", "-x", "c", "-c", os.path.join(ROOT, "src", "COMMON", "GWOS", "BM", "GWOSBM.C"), "-o", o])
    objs.append(o)
    so = os.path.join(out, "start.o")
    run(["gcc", "-m32", "-c", os.path.join(ROOT, "test", "bm", "START.S"), "-o", so])
    libgcc = run(["gcc", "-m32", "-print-libgcc-file-name"]).stdout.strip()
    elf = os.path.join(out, "ntvp.elf")
    run(["ld", "-m", "elf_i386", "-T", os.path.join(ROOT, "test", "bm", "LINK.LD"), "-o", elf, so] + objs + [libgcc])
    print("built", elf)


if __name__ == "__main__":
    main()
