#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - build GPUWIN.SYS, the video miniport for Windows NT 3.1 to XP x64.
# Usage: python3 src/COMMON/NT/BUILD.PY <upstream-dir> <out-dir> [i386|amd64 ...]
# Needs mingw-w64 (i686 and x86_64) and python3 with pefile.
#
# i386: everything is built with i686-w64-mingw32-gcc for the 486 (PCI
# graphics cards need a PCI machine, so no 386).
# amd64: Linux code assumes LP64 (long as wide as a pointer) and Windows is
# LLP64, so the Linux side (drivers, LKPI, GWCORE) is built with the
# x86_64 Linux compiler in the Microsoft calling convention (-mabi=ms) and
# its ELF objects are converted to PE-COFF; only the miniport and GWOS NT
# are built with mingw. GWCORE.H and GWOS.H use no "long" for this reason.

import os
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
elf2coff = _load("elf2coff", os.path.join(ROOT, "tools", "ELF2COFF.PY"))

DSETS = ["aty", "aty128", "radeon", "riva", "nvidia", "i740", "i810", "intelfb", "i915", "xe", "radeonkms", "nouveau",
         "amdgpu"]
if os.environ.get("GW_DSETS"):          # test builds with fewer drivers
    DSETS = os.environ["GW_DSETS"].split(",")

KFLAGS = (["-DGWNT_E9"] if os.environ.get("GW_E9") else []) + ["-O2", "-fno-common", "-fno-zero-initialized-in-bss", "-ffreestanding", "-fno-stack-protector",
          "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-mno-sse", "-mno-mmx",
          "-mno-stack-arg-probe", "-fno-builtin", "-Wall", "-Wno-unused-function", "-Wno-pointer-sign"]
NAME = "gpuwin"
if gwsrc.vendor_build():                # one vendor's package (tools/MKBIN.PY)
    DSETS, NAME = gwsrc.vendor_build()
if NAME != "gpuwin":
    KFLAGS.append('-DGW_BASE_NAME="%s"' % NAME.upper())


DDKINC = "/usr/share/mingw-w64/include/ddk"

ARCH = {
    "i386": {"cc": "i686-w64-mingw32-gcc", "ld": "i686-w64-mingw32-ld", "entry": "_DriverEntry@8",
             "af": ["-D_X86_=1", "-march=i486", "-mtune=i686"],
             "libs": ["-L/usr/i686-w64-mingw32/lib", "-lvideoprt", "-lntoskrnl", "-lhal"]},
    "amd64": {"cc": "x86_64-w64-mingw32-gcc", "ld": "x86_64-w64-mingw32-ld", "entry": "DriverEntry",
              "af": ["-D_AMD64_=1", "-mno-red-zone"],
              "libs": None},
}


def elf_to_pe(o):
    """x86_64 ELF object -> PE-COFF (tools/ELF2COFF.PY: objcopy gets the
    relocations wrong)"""
    open(o + ".pe", "wb").write(elf2coff.convert(open(o, "rb").read(), o))
    return o + ".pe"


def build(up, out, arch):
    a = ARCH[arch]
    objd = os.path.join(out, arch)
    os.makedirs(objd, exist_ok=True)
    stub = os.path.join(out, "stub")
    gwsrc.stubs(up, stub, DSETS)
    objs = []
    # Linux side
    if arch == "i386":
        # Linux code lays out bit fields as GCC does on Linux (i915's SDVO
        # commands), not as Microsoft compilers do
        lcc = [a["cc"]] + a["af"] + gwsrc.lkpi_flags(stub) + ["-fno-common", "-mno-stack-arg-probe",
                                                             "-mno-ms-bitfields"]
    else:
        lcc = ["gcc", "-m64", "-mabi=ms", "-mno-red-zone", "-fpie", "-mcmodel=small", "-fno-ident",
               "-fcf-protection=none", "-D_WIN32=1",
               "-U__linux__", "-U__gnu_linux__", "-Ulinux", "-U__unix__", "-Uunix",
               "-include", os.path.join(HERE, "LIB", "GWHIDDEN.H")] + gwsrc.lkpi_flags(stub) + \
              ["-fno-common"]
    jobs = []
    for s, extra in gwsrc.linux_units(up, DSETS):
        o = os.path.join(objd, gwsrc.obj_name(s))
        lang = ["-x", "c"] if s.endswith(".C") else []
        jobs.append((lcc + extra + lang + ["-c", s, "-o", o], o))
    for (cmd, o), made in zip(jobs, gwsrc.cc_all(jobs)):
        if arch == "amd64":
            o = elf_to_pe(o) if made or not os.path.exists(o + ".pe") else o + ".pe"
        objs.append(o)
    # NT side, common to both images
    for s in ["src/COMMON/GWOS/NT/GWOSNT.C", "src/COMMON/NT/MINI/GWMINI.C"]:
        o = os.path.join(objd, gwsrc.obj_name(s))
        gwsrc.cc([a["cc"]] + KFLAGS + a["af"] + ["-x", "c", "-c", os.path.join(ROOT, s), "-o", o], o)
        objs.append(o)
    rc = os.path.join(objd, "gwminirc.o")
    run([a["cc"].replace("gcc", "windres"), os.path.join(HERE, "MINI", "GWMINI.RC"), "-o", rc])
    objs.append(rc)
    ldx = os.path.join(objd, "link.x")
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKLD.PY"), a["ld"], ldx])
    # the msi4nt header, ported to GCC (tools/MSI4NTGCC.PY keeps it in step)
    libgcc = run([a["cc"], "-print-libgcc-file-name"]).stdout.strip()
    # Two images: gpuwin.sys for 2000 and later (msi4nt's WDM image, ExSetTimerResolution)
    # and, on i386, gpuwinc.sys for NT 3.1 to 4.0 (msi4nt's classic image, the RTC clock)
    variants = [(NAME + ".sys", "GWNT_W2K")]
    if arch == "i386":
        variants.append((NAME + "c.sys", "GWNT_CLASSIC"))
    # gpuwinw.sys: the WDDM driver for Vista and later (WDDM/GWWDDM.C in GWMINI.C's place); needs
    # Microsoft's headers (docs/WDDM.MD), left out without them
    wdk = os.environ.get("GW_WDK", os.path.join(up, "wdk"))
    if os.path.isdir(os.path.join(wdk, "inc")):
        variants.append((NAME + "w.sys", "GWNT_WDDM"))
    for name, flavour in variants:
        vobjs = list(objs)
        if flavour == "GWNT_WDDM":
            winc = os.path.join(out, "wdkinc")
            run([sys.executable, "-I", os.path.join(ROOT, "src", "COMMON", "WDDM", "WDKHDR.PY"), wdk, winc])
            s = "src/COMMON/WDDM/GWWDDM.C"
            o = os.path.join(objd, gwsrc.obj_name(s))
            gwsrc.cc([a["cc"]] + KFLAGS + [x for x in a["af"] if not x.startswith("-march")] +
                     ["-isystem", winc, "-isystem", DDKINC, "-D_WIN32_WINNT=0x0600", "-DNTDDI_VERSION=0x06000000",
                      "-fms-extensions", "-Wno-unknown-pragmas", "-Wno-multichar", "-Wno-unused-result",
                      "-Wno-array-bounds", "-x", "c", "-c", os.path.join(ROOT, s), "-o", o], o)
            vobjs = [x for x in vobjs if os.path.basename(x) != gwsrc.obj_name("src/COMMON/NT/MINI/GWMINI.C")] + [o]
        for s in ["src/COMMON/GWOS/NT/GWNTSVC.C", "src/COMMON/GWOS/NT/GWMSI.C", "src/COMMON/GWOS/NT/GWDRMNT.C"]:
            o = os.path.join(objd, flavour.lower() + "_" + gwsrc.obj_name(s))
            tflags = ["-DGWNT_NO_SERVICE"] if os.environ.get("GW_NOSVC") else []
            gwsrc.cc([a["cc"]] + KFLAGS + a["af"] + tflags + ["-D" + {"GWNT_WDDM": "GWNT_W2K"}.get(flavour, flavour), "-isystem", DDKINC, "-Wno-multichar",
                                                      "-Wno-unknown-pragmas", "-Wno-array-bounds", "-x", "c", "-c",
                                                      os.path.join(ROOT, s), "-o", o], o)
            vobjs.append(o)
        libs = a["libs"]
        if libs is None:
            lib = os.path.join(objd, "libvideoprt64.a")
            run(["x86_64-w64-mingw32-dlltool", "-d", os.path.join(HERE, "LIB", "VIDEOPRT64.DEF"), "-l", lib])
            libs = ["-L" + objd, "-lvideoprt64", "-L/usr/x86_64-w64-mingw32/lib", "-lntoskrnl", "-lhal"]
        sysf = os.path.join(objd, name)
        run([a["ld"], "-T", ldx, "--subsystem", "native", "-e", a["entry"], "-shared", "--exclude-all-symbols",
             "--image-base", "0x10000", "--file-alignment", "0x200", "--section-alignment", "0x200",
             "--major-os-version", "1", "--minor-os-version", "0", "--major-subsystem-version", "1",
             "--minor-subsystem-version", "0", "-Map", sysf + ".map"] + vobjs + libs + [libgcc, "-o", sysf])
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "PEFIX.PY"), sysf, "nonpaged"])
        if flavour == "GWNT_CLASSIC":
            run([sys.executable, "-I", os.path.join(ROOT, "tools", "CHKIMP.PY"), sysf])
        print("built", sysf)


def disp_stub(out):
    """headers the mingw DDK lacks (DirectDraw driver interface, from ReactOS)"""
    d = os.path.join(out, "dstub")
    os.makedirs(d, exist_ok=True)
    for src, dst in (("DDRAWINT.H", "ddrawint.h"), ("DVP.H", "dvp.h")):
        with open(os.path.join(HERE, "DISP", "INC", src), "rb") as f, open(os.path.join(d, dst), "wb") as g:
            g.write(f.read())
    open(os.path.join(d, "d3dnthal.h"), "w").close()
    return d


def build_disp(out, arch):
    """GPUWIN.DLL: kernel mode for Windows 2000 and later (i386, amd64), and on
    i386 the ones for NT 4.0 (GPUWIN4.DLL) and NT 3.x (GPUWIN3.DLL: user mode
    in CSRSS, GDI engine WINSRV.DLL)."""
    a = ARCH[arch]
    objd = os.path.join(out, arch)
    os.makedirs(objd, exist_ok=True)
    inc = ["-I" + disp_stub(out)]
    src = os.path.join(HERE, "DISP", "GWDISP.C")
    cf = [a["cc"]] + KFLAGS + a["af"] + inc + ["-Wno-unused-variable", "-Wno-unused-but-set-variable"]
    if os.environ.get("GW_DEVDEBUG"):
        cf.append("-DDEVDEBUG")         # trace the display driver to the miniport's debug output
    cf += ["-D" + d for d in os.environ.get("GW_DLLDEFS", "").split()]   # test builds
    o = os.path.join(objd, "gwdisp.o")
    run(cf + ["-x", "c", "-c", src, "-o", o])
    rc = os.path.join(objd, "gwdisprc.o")
    run([a["cc"].replace("gcc", "windres"), os.path.join(HERE, "DISP", "GWDISP.RC"), "-o", rc])
    ldx = os.path.join(objd, "link.x")
    if not os.path.exists(ldx):
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKLD.PY"), a["ld"], ldx])
    if arch == "i386":
        w32k = ["-L/usr/i686-w64-mingw32/lib", "-lwin32k"]
        ent = "_DrvEnableDriver@12"
    else:
        lib = os.path.join(objd, "libwin32k64.a")
        run(["x86_64-w64-mingw32-dlltool", "-d", os.path.join(HERE, "LIB", "WIN32K64.DEF"), "-l", lib])
        w32k = ["-L" + objd, "-lwin32k64"]
        ent = "DrvEnableDriver"
    libgcc = run([a["cc"], "-print-libgcc-file-name"]).stdout.strip()
    dll = os.path.join(objd, NAME + ".dll")
    run([a["ld"], "-T", ldx, "--subsystem", "native", "-e", ent, "-shared", "--exclude-all-symbols",
         "--image-base", "0x10000", "--file-alignment", "0x200", "--section-alignment", "0x200",
         "--major-os-version", "4", "--minor-os-version", "0", "--major-subsystem-version", "4",
         "--minor-subsystem-version", "0", o, rc] + w32k + [libgcc, "-o", dll])
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "PEFIX.PY"), dll, "nonpaged"])
    print("built", dll)
    if arch != "i386":
        return
    # NT 4.0: without what only Windows 2000's win32k has
    o4 = os.path.join(objd, "gwdisp4.o")
    run(cf + ["-DNT4", "-x", "c", "-c", src, "-o", o4])
    dll4 = os.path.join(objd, NAME + "4.dll")
    run([a["ld"], "-T", ldx, "--subsystem", "native", "-e", ent, "-shared", "--exclude-all-symbols",
         "--image-base", "0x10000", "--file-alignment", "0x200", "--section-alignment", "0x200",
         "--major-os-version", "4", "--minor-os-version", "0", "--major-subsystem-version", "4",
         "--minor-subsystem-version", "0", o4, rc] + w32k + [libgcc, "-o", dll4])
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "PEFIX.PY"), dll4, "nonpaged"])
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "CHKIMP.PY"), dll4, "nt4"])
    print("built", dll4)
    # NT 3.1, 3.5, 3.51
    o3 = os.path.join(objd, "gwdisp3.o")
    run(cf + ["-DNT3X", "-x", "c", "-c", src, "-o", o3])
    res = os.path.join(out, "res")
    if not os.path.exists(os.path.join(res, "nt3.rc")):
        run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKRES.PY"), res])
    # the stock cursors, icons and bitmaps of NT 3.1's VGA.DLL when
    # msfiles/stock has it, else the generated artwork
    res3 = os.path.join(out, "res3")
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "STOCKRES.PY"), "nt3",
         os.path.join(ROOT, "msfiles", "stock", "VGANT31.DLL"), res, res3])
    rc3 = os.path.join(objd, "gwdisp3rc.o")
    run(["i686-w64-mingw32-windres", "--include-dir", res3, os.path.join(HERE, "DISP", "GWDISP3.RC"), "-o", rc3])
    lib = os.path.join(objd, "libwinsrv.a")
    run(["i686-w64-mingw32-dlltool", "-k", "-d", os.path.join(HERE, "LIB", "WINSRV31.DEF"), "-l", lib])
    dll3 = os.path.join(objd, NAME + "3.dll")
    run(["i686-w64-mingw32-ld", "-T", ldx, "--subsystem", "native", "-e", "_DrvEnableDriver@12", "-shared",
         "--image-base", "0x6F000000", "--file-alignment", "0x200", "--section-alignment", "0x1000",
         "--major-os-version", "1", "--minor-os-version", "0", "--major-subsystem-version", "1",
         "--minor-subsystem-version", "0", "--kill-at", o3, rc3, "-L" + objd, "-lwinsrv",
         "-L/usr/i686-w64-mingw32/lib", "-lkernel32", libgcc, "-o", dll3])
    run([sys.executable, "-I", os.path.join(ROOT, "tools", "PEFIX.PY"), dll3, "noentry"])
    print("built", dll3)


def main():
    up, out = sys.argv[1], sys.argv[2]
    for arch in sys.argv[3:] or ["i386", "amd64"]:
        build(up, out, arch)
        build_disp(out, arch)


if __name__ == "__main__":
    main()
