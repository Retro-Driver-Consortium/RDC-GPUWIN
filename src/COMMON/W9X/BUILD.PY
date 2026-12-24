#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GPUWIN.386, the GPUWIN VxD for Windows 3.x 386 enhanced
# mode and Windows 95/98/ME, and the GPU drivers it runs (GPUWIN.BIN).
# Usage: python3 src/COMMON/W9X/BUILD.PY <upstream-dir> <out-dir> [DEBUGE9]
# Output: <base>.386 and <base>.bin, or <base>1.bin, <base>2.bin, ... for a
# vendor whose drivers are divided by generation (GWSRC.PY PARTS).
#
# The C part (ported drivers, LKPI, GWCORE, GWOS VxD backend, GWVXDC.C) is
# built with i686-w64-mingw32-gcc for the 486, linked by mingw ld as a PE
# image at a fixed base twice (10000h apart) and turned into flat binaries
# (tools/PE2FLAT.PY); tools/MKGWBIN.PY makes the .BIN file from the two.
# NASM assembles GWVXD.ASM twice in the same way for tools/MKVXD32.PY.

import os
import re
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
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
gwsrc = _load("gwsrc", os.path.join(ROOT, "tools", "GWSRC.PY"))
run = gwsrc.run

DSETS = ["aty", "aty128", "radeon", "riva", "nvidia", "i740", "i810", "intelfb", "i915", "xe", "radeonkms", "nouveau",
         "amdgpu"]
if os.environ.get("GW_DSETS"):          # test builds with fewer drivers
    DSETS = os.environ["GW_DSETS"].split(",")
NAME = "gpuwin"
PARTS = [(DSETS, NAME)]
if gwsrc.vendor_build():                # one vendor's package (tools/MKBIN.PY)
    DSETS, NAME = gwsrc.vendor_build()
    PARTS = gwsrc.vendor_parts()
# the VxD's device number (GWVXDAPI.H) and name
VXD_ID = {"gwintel": 0x3C48, "gwnv": 0x3C49, "gwvirt": 0x3C4A, "gwother": 0x3C4B}.get(NAME, 0x3C47)
VXD_DEFS = ["-DVXD_ID=0x%X" % VXD_ID, "-DVXD_NAME='%s'" % NAME.upper().ljust(8)]
CC = "i686-w64-mingw32-gcc"
AF = ["-march=i486", "-mtune=i686", "-fno-jump-tables", "-mno-stack-arg-probe", "-fno-common"]


LINK = 0x2000                           # link address of the C blob; the loader moves it


def drivers(up, out, part, sets, name, debug):
    """the driver file of some driver sets"""
    objd = os.path.join(out, "obj%d" % part)
    os.makedirs(objd, exist_ok=True)
    stub = os.path.join(out, "stub%d" % part)
    gwsrc.stubs(up, stub, sets)
    objs = []
    entry = os.path.join(objd, "gwvxde.o")
    run(["i686-w64-mingw32-as", os.path.join(HERE, "VXD", "GWVXDE.S"), "-o", entry])
    objs.append(entry)      # first: the jump table starts the blob
    lcc = [CC] + AF + gwsrc.lkpi_flags(stub) + ["-mno-ms-bitfields"]  # Linux bit field layout
    jobs = []
    for s, extra in gwsrc.linux_units(up, sets):
        o = os.path.join(objd, gwsrc.obj_name(s))
        lang = ["-x", "c"] if s.endswith(".C") else []
        jobs.append((lcc + extra + lang + ["-c", s, "-o", o], o))
    gwsrc.cc_all(jobs)
    objs += [o for _, o in jobs]
    pcc = [CC] + AF + (['-DGW_BASE_NAME="%s"' % NAME.upper()] if NAME != "gpuwin" else []) + \
        ["-O2", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
         "-mno-sse", "-mno-mmx", "-Wall", "-Wno-unused-function"]
    for s in ("src/COMMON/GWOS/VXD/GWOSVXD.C", "src/COMMON/W9X/VXD/GWVXDC.C"):
        o = os.path.join(objd, gwsrc.obj_name(s))
        run(pcc + ["-x", "c", "-c", os.path.join(ROOT, s), "-o", o])
        objs.append(o)
    libgcc = run([CC, "-print-libgcc-file-name"]).stdout.strip()
    flats = []
    for i, base in enumerate((LINK, LINK + 0x10000)):
        exe = os.path.join(objd, "blob%d.exe" % i)
        run(["i686-w64-mingw32-ld", "-e", "_gwv_entry", "--image-base", "0x%X" % (base - 0x1000),
             "--section-alignment", "0x1000", "--file-alignment", "0x200", "--disable-dynamicbase", "--no-seh",
             "-nostdlib", "-Map", exe + ".map", "-o", exe] + objs + [libgcc])
        flat = os.path.join(objd, "blob%d.bin" % i)
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "PE2FLAT.PY"), exe, "0x%X" % base, flat])
        flats.append(flat)
    # the adapters of this file, when the package has several
    ids = []
    if len(PARTS) > 1:
        mkinf = _load("mkinf", os.path.join(ROOT, "tools", "MKINF.PY"))
        txt = os.path.join(objd, "ids.txt")
        with open(txt, "w") as f:
            for ven, dev, _ in mkinf.devices(up, sets):
                f.write("%s %s\n" % (ven, dev))
        ids = [txt]
    r = run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKGWBIN.PY"), flats[0], flats[1],
             "0x%X" % LINK, os.path.join(out, name + ".bin")] + ids)
    sys.stdout.write(r.stdout)


def main():
    up, out = sys.argv[1], sys.argv[2]
    debug = "DEBUGE9" in sys.argv[3:]
    objd = os.path.join(out, "obj")
    os.makedirs(objd, exist_ok=True)
    for i, (sets, name) in enumerate(PARTS):
        drivers(up, out, i + 1, sets, name, debug)
    bins = []
    for i, org in enumerate((0, 0x10000)):
        b = os.path.join(objd, "a%d.bin" % i)
        nasm = ["nasm", "-f", "bin", "-DORG=0x%X" % org] + VXD_DEFS
        if debug:
            nasm.append("-DDEBUGE9")
            if os.environ.get("GW_DEBUGLVL"):
                nasm.append("-DDEBUGLVL=" + os.environ["GW_DEBUGLVL"])
        run(nasm + ["-o", b, os.path.join(HERE, "VXD", "GWVXD.ASM")])
        bins.append(b)
    vxd = os.path.join(out, NAME + ".386")
    r = run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKVXD32.PY"), NAME.upper(), bins[0], bins[1], vxd])
    sys.stdout.write(r.stdout)


if __name__ == "__main__":
    main()
