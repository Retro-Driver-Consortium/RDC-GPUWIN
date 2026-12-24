#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build the Windows 3.x/9x test bench: the bare-metal test kernel
# with the real GPUWIN.386 inside and W9XTB.C as its VMM and display driver.
# Usage: python3 test/w9x/BUILD.PY <upstream-dir> <out-dir>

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
    vxd = os.path.join(out, "w9x")
    sys.stdout.write(run([sys.executable, "-I", os.path.join(ROOT, "src", "COMMON", "W9X", "BUILD.PY"), up, vxd,
                          "DEBUGE9"]).stdout)
    shutil.copy(os.path.join(vxd, "gpuwin.386"), os.path.join(out, "gpuwin.386"))
    objs = [os.path.join(out, "gpuwin_386.o")]
    run(["objcopy", "-I", "binary", "-O", "elf32-i386", "-B", "i386", "gpuwin.386", "gpuwin_386.o"], cwd=out)
    cf = ["gcc", "-m32", "-march=i686", "-ffreestanding", "-nostdinc", "-fno-builtin", "-fno-pic", "-fno-stack-protector",
          "-fno-asynchronous-unwind-tables", "-O2", "-Wall"]
    for s in ("test/w9x/W9XTB.C", "src/COMMON/GWOS/BM/GWOSBM.C"):
        o = os.path.join(out, gwsrc.obj_name(s))
        run(cf + ["-x", "c", "-c", os.path.join(ROOT, s), "-o", o])
        objs.append(o)
    o = os.path.join(out, "vmmint.o")
    run(["gcc", "-m32", "-c", os.path.join(HERE, "VMMINT.S"), "-o", o])
    objs.append(o)
    so = os.path.join(out, "start.o")
    run(["gcc", "-m32", "-c", os.path.join(ROOT, "test", "bm", "START.S"), "-o", so])
    libgcc = run(["gcc", "-m32", "-print-libgcc-file-name"]).stdout.strip()
    elf = os.path.join(out, "w9xtb.elf")
    run(["ld", "-m", "elf_i386", "-T", os.path.join(ROOT, "test", "bm", "LINK.LD"), "-o", elf, so] + objs + [libgcc])
    print("built", elf)


if __name__ == "__main__":
    main()
