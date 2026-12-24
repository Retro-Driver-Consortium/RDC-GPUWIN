#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build the GPUWIN bare-metal test kernel for one driver set.
# Usage: python3 test/bm/BUILD.PY <upstream-dir> <out-dir> <driver-set>

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
import importlib.machinery
import importlib.util


def _load(name, path):
    """a tool module of GPUWIN (upper-case .PY names need an explicit loader)"""
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod
gwsrc = _load("gwsrc", os.path.join(ROOT, "tools", "GWSRC.PY"))

GWOS = ["src/COMMON/GWOS/BM/GWOSBM.C"]
TEST = ["test/bm/BMMAIN.C"]


def main():
    up, out, dset = sys.argv[1], sys.argv[2], sys.argv[3]
    stub = os.path.join(out, "stub")
    objd = os.path.join(out, "obj")
    os.makedirs(objd, exist_ok=True)
    gwsrc.stubs(up, stub, [dset])
    cf = ["gcc", "-m32", "-march=i686", "-fno-pic"] + gwsrc.lkpi_flags(stub)
    # GW_BM_CFLAGS: extra compiler flags for a test build (-DGW_DRM_DEBUG=0x1ff)
    cf += os.environ.get("GW_BM_CFLAGS", "").split()
    # GWDRM's test (the path of user-mode drivers) for DRM driver sets
    test = TEST + (["test/bm/BMDRM.C"] if gwsrc.DRIVERS[dset].get("drm") else [])
    units = gwsrc.linux_units(up, [dset]) + [(os.path.join(ROOT, f), []) for f in GWOS + test]
    objs = []
    for s, extra in units:
        o = os.path.join(objd, gwsrc.obj_name(s))
        lang = ["-x", "c"] if s.endswith(".C") else []
        gwsrc.run(cf + extra + lang + ["-c", s, "-o", o])
        objs.append(o)
    so = os.path.join(objd, "start.o")
    gwsrc.run(["gcc", "-m32", "-c", os.path.join(HERE, "START.S"), "-o", so])
    libgcc = gwsrc.run(["gcc", "-m32", "-print-libgcc-file-name"]).stdout.strip()
    elf = os.path.join(out, "gwbm.elf")
    gwsrc.run(["ld", "-m", "elf_i386", "-T", os.path.join(HERE, "LINK.LD"), "-o", elf, so] + objs + [libgcc])
    print("built", elf)


if __name__ == "__main__":
    main()
