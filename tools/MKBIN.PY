#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKBIN.PY - build GPUWIN's vendor packages and lay them out in bin/, vendor
# first, then the Windows family (each file named after the package: GWAMD,
# GWINTEL, GWNV, GWVIRT):
#   bin/<VENDOR>/NT/NT3X      Windows NT 3.1, 3.5, 3.51   <name>.SYS, <name>.DLL, OEMSETUP.INF
#   bin/<VENDOR>/NT/NT4       Windows NT 4.0              <name>.SYS, <name>.DLL, <name>.INF
#   bin/<VENDOR>/2KXP/I386    Windows 2000, XP, 2003      <name>.SYS, <name>.DLL, <name>.INF
#   bin/<VENDOR>/2KXP/AMD64   Windows XP x64, 2003 x64    <name>.SYS, <name>.DLL, <name>.INF, GWSETUP.EXE
#   bin/<VENDOR>/VISTA7/I386, AMD64  Windows Vista, 7, 8, 8.1  <name>.SYS (WDDM), <name>.INF
#   bin/<VENDOR>/WIN3X/WIN30  Windows 3.0                 <name>.DRV, <name>.386, <name>*.BIN, GWPANEL.EXE
#   bin/<VENDOR>/WIN3X/WIN31  Windows 3.1, WfW 3.1/3.11   the same and OEMSETUP.INF
#   bin/<VENDOR>/WIN1X        Windows 1.0x                <name>.DRV, GWPANEL.EXE
#   bin/<VENDOR>/WIN2X        Windows 2.x                 <name>.DRV, GWPANEL.EXE
#   bin/<VENDOR>/DOS          MS-DOS: GWINST.EXE (setup for Windows 1.x, 2.x and 3.x), GWDOS.COM and
#                             <name>*.BIN, the GPU drivers for Windows 1.x and 2.x
#   bin/<VENDOR>/WIN9X        Windows 95, 98, ME          <name>.DRV, <name>.386, <name>*.BIN, <name>*.INF
# <name>*.BIN: <name>.BIN, or one file per GPU generation (<name>1.BIN, ...;
# GWSRC.PY PARTS), of which a computer needs and loads its own
#   bin/<VENDOR>/GWSETUP.EXE  the package's installer (x86)
#   bin/<VENDOR>/GWPANEL.EXE  the GPUWIN Control Panel in the vendor's colours (x86; x64 in 2KXP/AMD64)
#   bin/<VENDOR>/FIRMWARE     <name>.FW, the vendor's GPU firmware from
#                             linux-firmware (tools/MKFW.PY), and its licences
#   bin/GL/I386, bin/GL/AMD64 the 3D interfaces, the same for every package: GWGL32.DLL with
#                             GWSW3D.DLL (OpenGL 4.6, Vulkan 1.4, Direct3D 9 on the processor), VULKAN-1.DLL,
#                             GWSW3D.JSN, D3D9.DLL, GW3D.EXE; DDRAW.DLL (DirectDraw and Direct3D 1 to 7), D3D8.DLL,
#                             GWD3D9W.DLL on GWINED3D.DLL (Wine's wined3d); D3D10.DLL, D3D10_1.DLL, D3D10COR.DLL,
#                             D3D11.DLL, DXGI.DLL (DXVK), D3D12.DLL, D3D12COR.DLL (vkd3d-proton), D3DCMP47.DLL;
#                             GWHW3D.DLL (OpenGL, Direct3D 9) and GWRADV.DLL, GWRADV.JSN (Vulkan) on the graphics chips;
#                             I386: GWGL21.DLL and GWGL21S.DLL (OpenGL 2.1 without SSE2 or with little memory),
#                             OPENGL32.DLL and GL31SYS.EXE for old Windows versions, WINSIMD 1.3;
#                             GWSETUP.EXE installs what the Windows it runs on does not have
# Vendors: AMD (ATI Mach64 to AMD Polaris), INTEL, NVIDIA, VIRTUAL (QEMU,
# Bochs; VMware, VirtualBox and the others follow). The packages can be
# installed side by side.
# Usage: python3 tools/MKBIN.PY <upstream-dir> <work-dir> [AMD INTEL NVIDIA VIRTUAL GL]
# GL: GW_MESA=<Mesa's tree>, GW_MESA78=<Mesa 7.8.2's tree>, GW_SW3D=<folder with i386 and amd64: gwsw3d.dll, made by
# src/COMMON/MESA/BUILD.PY>, GW_DX=<the same for DXVK/BUILD.PY's and WINED3D/BUILD.PY's>, GW_WINSIMD=<BIN folder of WINSIMD 1.3 or later>,
# GW_HW3D=<folder with i386 and amd64: GWHW3D.DLL (gwhw3d.dll of kind gl-all) and GWRADV.DLL (vulkan_radeon.dll of kind vk-amd)>

import os
import shutil
import re
import subprocess
import sys
import time

# amdgpu's firmware, for the families GPUWIN lists so far (Tonga, Fiji,
# Polaris)
AMDGPU_FW = ["amdgpu/tonga*", "amdgpu/fiji*", "amdgpu/polaris*"]

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def _load(name, path):
    import importlib.machinery
    import importlib.util
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


_gwsrc = _load("gwsrc", os.path.join(ROOT, "tools", "GWSRC.PY"))
VENDORS, PARTS = _gwsrc.VENDORS, _gwsrc.PARTS
# each package's firmware (tools/MKFW.PY), from linux-firmware
# nouveau: Maxwell 2 to Ampere, without the GSP's (up to 70 MB a file; those chips do without)
NOUVEAU_FW = ["nvidia/gm20[046]/*/*", "nvidia/gp10[0-8]/*/*", "nvidia/gv100/*/*", "nvidia/tu1*/[!g]*/*", "nvidia/tu1*/gr/*",
              "nvidia/ga10[2-7]/[!g]*/*", "nvidia/ga10[2-7]/gr/*"]
# i915: the display's DMC of every generation, the GuC and HuC from Tiger Lake on; xe's
I915_FW = (["i915/%s*" % n for n in "skl_dmc_ver1_27 kbl_dmc_ver1_04 bxt_dmc_ver1_07 glk_dmc_ver1_04 icl_dmc_ver1_09 "
           "tgl_dmc_ver2_12 tgl_guc_70.bin tgl_huc.bin rkl_dmc_ver2_03 adls_dmc_ver2_01 adlp_dmc.bin adlp_guc_70.bin "
           "dg1_dmc_ver2_02 dg1_guc_70.bin dg1_huc.bin dg2_dmc_ver2_08 dg2_guc_70.bin dg2_huc_gsc.bin bmg_dmc.bin".split()] +
           ["xe/bmg_guc_70.bin*", "xe/bmg_huc.bin*"])
FIRMWARE = {"AMD": ["radeon"] + AMDGPU_FW, "INTEL": I915_FW, "NVIDIA": NOUVEAU_FW, "VIRTUAL": [], "OTHER": []}


def run(cmd, cwd=None):
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)
    if r.returncode:
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit("command failed: " + " ".join(cmd[:4]))
    return r.stdout


def no_msvcrt(path):
    """a 32-bit file that asks for MSVCRT.DLL would not start on NT 3.1 and the first Windows 95"""
    r = subprocess.run(["i686-w64-mingw32-objdump", "-p", path], capture_output=True, text=True, errors="replace")
    if "dll name: msvcrt.dll" in r.stdout.lower():
        sys.exit(path + " needs MSVCRT.DLL, which NT 3.1 and Windows 95 do not have")


def run_env(cmd, env):
    e = dict(os.environ)
    e.update(env)
    r = subprocess.run(cmd, capture_output=True, text=True, env=e)
    if r.returncode:
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit("command failed: " + " ".join(cmd[:4]))
    return r.stdout


def sign(d, base, arch):
    """the driver file's signature and the catalogue, with a certificate of the builder's own
    (GW_SIGN: a folder with sign.crt and sign.key; GW_GENCAT: LINBIT's generate-cat-file):
    64-bit Windows Vista and later load a driver with any signature in their test mode, and
    none without one"""
    crt, gen = os.environ.get("GW_SIGN"), os.environ.get("GW_GENCAT")
    if not crt or not gen:
        print("not signed:", d)
        return
    key = ["-certs", os.path.join(crt, "sign.crt"), "-key", os.path.join(crt, "sign.key"), "-n", "RDC-GPUWIN"]
    sysf, cat = os.path.join(d, base + ".SYS"), os.path.join(d, base + ".CAT")
    run(["osslsigncode", "sign", "-h", "sha1"] + key + ["-in", sysf, "-out", sysf + ".s"])
    os.replace(sysf + ".s", sysf)
    with open(os.path.join(d, base + ".INF"), encoding="latin-1") as f:
        ids = sorted(set(x.strip() for x in re.findall(r"PCI\\VEN_\w+&DEV_\w+", f.read())))
    oses = "VistaX86,Server2008X86,7X86,8X86,_v63" if arch == "i386" else "VistaX64,Server2008X64,7X64,Server2008R2X64,8X64,Server2012X64,_v63_X64"
    files = sorted(x for x in os.listdir(d) if x.endswith((".SYS", ".DLL", ".INF")))
    run(["bash", os.path.join(gen, "gencat.sh"), "-o", base + ".UN", "-h", ",".join(ids[:200]), "-O", oses, "-A", "2:6.0,2:6.1,2:6.2,2:6.3",
         "-T", time.strftime("%y%m%d%H%M%SZ", time.gmtime())] + files, cwd=d)
    run(["osslsigncode", "sign", "-h", "sha1"] + key + ["-in", os.path.join(d, base + ".UN"), "-out", cat])
    os.remove(os.path.join(d, base + ".UN"))


def package(up, work, vendor, binv):
    """one vendor's package in bin/<VENDOR>"""
    sets, base = VENDORS[vendor]
    low = base.lower()
    # the GPU drivers for Windows 3.x/9x and MS-DOS: one file, or one per generation
    n = len(PARTS.get(vendor, [0]))
    bins = [low] if n == 1 else [low + str(i + 1) for i in range(n)]
    env = {"GW_VENDOR": vendor}
    py = [sys.executable, "-I"]
    src = os.path.join(ROOT, "src", "COMMON")
    w = os.path.join(work, "vendor", low)
    nt, inf, w9x, w16, setup = (os.path.join(w, d) for d in ("nt", "inf", "w9x", "w16", "setup"))
    sys.stdout.write(run_env(py + [os.path.join(src, "NT", "BUILD.PY"), up, nt], env))
    sys.stdout.write(run_env(py + [os.path.join(ROOT, "tools", "MKINF.PY"), up, inf], env))
    sys.stdout.write(run_env(py + [os.path.join(src, "W9X", "BUILD.PY"), up, w9x], env))
    sys.stdout.write(run_env(py + [os.path.join(src, "W16", "BUILD.PY"), w16], env))
    sys.stdout.write(run_env(py + [os.path.join(src, "SETUP", "BUILD.PY"), setup], {"GW_VENDOR_BASE": base}))
    panel = os.path.join(w, "panel")
    sys.stdout.write(run_env(py + [os.path.join(src, "PANEL", "BUILD.PY"), panel], {"GW_VENDOR_BASE": base}))
    panel16 = os.path.join(w, "panel16")
    sys.stdout.write(run_env(py + [os.path.join(src, "PANEL16", "BUILD.PY"), panel16], {"GW_VENDOR_BASE": base}))
    snd = os.path.join(w, "snd")
    sys.stdout.write(run(py + [os.path.join(src, "SND", "BUILD.PY"), snd]))
    dos = os.path.join(w, "dos")
    sys.stdout.write(run(py + [os.path.join(src, "DOS", "BUILD.PY"), dos]))
    if os.path.isdir(binv):
        shutil.rmtree(binv)
    up_ = base
    layout = [
        # NT 3.1 to 4.0: the image with msi4nt's classic build (src/COMMON/NT/BUILD.PY)
        ("NT/NT3X", [("i386/%sc.sys" % low, up_ + ".SYS"), ("i386/%s3.dll" % low, up_ + ".DLL")],
         "NT/NT3X/OEMSETUP.INF"),
        ("NT/NT4", [("i386/%sc.sys" % low, up_ + ".SYS"), ("i386/%s4.dll" % low, up_ + ".DLL")],
         "NT/NT4/%s.INF" % up_),
        ("2KXP/I386", [("i386/%s.sys" % low, up_ + ".SYS"), ("i386/%s.dll" % low, up_ + ".DLL"), ("../snd/i386/GWSND.DLL", "GWSND.DLL")],
         "2KXP/I386/%s.INF" % up_),
        ("2KXP/AMD64", [("amd64/%s.sys" % low, up_ + ".SYS"), ("amd64/%s.dll" % low, up_ + ".DLL"), ("../snd/amd64/GWSND.DLL", "GWSND.DLL")],
         "2KXP/AMD64/%s.INF" % up_),
    ]
    # the 16-bit display driver is the same for every vendor: under the
    # package's name it loads that package's GPU drivers (<name>*.BIN, .386)
    for d, drv, inff in (("WIN3X/WIN30", "win30", None), ("WIN3X/WIN31", "win31", "WIN3X/WIN31/OEMSETUP.INF"),
                         ("WIN9X", "win9x", None)):
        dst = os.path.join(binv, *d.split("/"))
        os.makedirs(dst, exist_ok=True)
        shutil.copy(os.path.join(w16, drv, "gpuwin.drv"), os.path.join(dst, up_ + ".DRV"))
        shutil.copy(os.path.join(w9x, low + ".386"), os.path.join(dst, up_ + ".386"))
        for b in bins:
            shutil.copy(os.path.join(w9x, b + ".bin"), os.path.join(dst, b.upper() + ".BIN"))
        if d == "WIN9X":            # an .INF for each, and more where one would pass 64 KB
            for f in sorted(os.listdir(os.path.join(inf, "WIN9X"))):
                shutil.copy(os.path.join(inf, "WIN9X", f), os.path.join(dst, f))
        if d.startswith("WIN3X"):
            shutil.copy(os.path.join(panel16, "win3x", "GWPANEL.EXE"), os.path.join(dst, "GWPANEL.EXE"))
        if inff:
            shutil.copy(os.path.join(inf, *inff.split("/")), os.path.join(dst, os.path.basename(inff)))
    for d in ("win1x", "win2x"):
        dst = os.path.join(binv, d.upper())
        os.makedirs(dst, exist_ok=True)
        shutil.copy(os.path.join(w16, d, "gpuwin.drv"), os.path.join(dst, up_ + ".DRV"))
        shutil.copy(os.path.join(panel16, d, "GWPANEL.EXE"), os.path.join(dst, "GWPANEL.EXE"))
    dst = os.path.join(binv, "DOS")
    os.makedirs(dst, exist_ok=True)
    for f in ("GWINST.EXE", "GWDOS.COM"):
        shutil.copy(os.path.join(dos, f), os.path.join(dst, f))
    for b in bins:
        shutil.copy(os.path.join(w9x, b + ".bin"), os.path.join(dst, b.upper() + ".BIN"))
    for d, files, inff in layout:
        dst = os.path.join(binv, *d.split("/"))
        os.makedirs(dst, exist_ok=True)
        for srcf, name in files:
            shutil.copy(os.path.join(nt, *srcf.split("/")), os.path.join(dst, name))
        shutil.copy(os.path.join(inf, *inff.split("/")), os.path.join(dst, os.path.basename(inff)))
        if d.startswith("2KXP"):
            shutil.copy(os.path.join(src, "SND", "GWSND.INF"), os.path.join(dst, "GWSND.INF"))
    # Windows Vista to 8.1: the WDDM driver, where Microsoft's headers were there to build it
    umd = os.path.join(w, "umd")
    sys.stdout.write(run(py + [os.path.join(src, "WDDM", "BUILD.PY"), umd]))
    for arch, d in (("i386", "I386"), ("amd64", "AMD64")):
        sysf = os.path.join(nt, arch, low + "w.sys")
        if not os.path.exists(sysf):
            continue
        dst = os.path.join(binv, "VISTA7", d)
        os.makedirs(dst, exist_ok=True)
        shutil.copy(sysf, os.path.join(dst, up_ + ".SYS"))
        shutil.copy(os.path.join(inf, "VISTA7", d, up_ + ".INF"), os.path.join(dst, up_ + ".INF"))
        shutil.copy(os.path.join(umd, arch, "GWUMD.DLL"), os.path.join(dst, "GWUMD.DLL"))
        if arch == "amd64":         # for 32-bit programs
            shutil.copy(os.path.join(umd, "i386", "GWUMD.DLL"), os.path.join(dst, "GWUMD32.DLL"))
        sign(dst, up_, arch)
    shutil.copy(os.path.join(setup, "i386", "GWSETUP.EXE"), os.path.join(binv, "GWSETUP.EXE"))
    shutil.copy(os.path.join(setup, "amd64", "GWSETUP.EXE"), os.path.join(binv, "2KXP", "AMD64", "GWSETUP.EXE"))
    shutil.copy(os.path.join(panel, "i386", "GWPANEL.EXE"), os.path.join(binv, "GWPANEL.EXE"))
    shutil.copy(os.path.join(panel, "amd64", "GWPANEL.EXE"), os.path.join(binv, "2KXP", "AMD64", "GWPANEL.EXE"))
    lf = os.path.join(up, "linux-firmware")
    if FIRMWARE[vendor] and os.path.isdir(lf):
        fw = os.path.join(binv, "FIRMWARE")
        sys.stdout.write(run([sys.executable, "-I", os.path.join(ROOT, "tools", "MKFW.PY"), lf, fw]
                             + FIRMWARE[vendor]))
        os.rename(os.path.join(fw, "GPUWIN.FW"), os.path.join(fw, up_ + ".FW"))


# radv, Vulkan on AMD's graphics chips (GWRADV.DLL)
JSN_RADV = """{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": ".\\\\GWRADV.DLL",
        "api_version": "1.4.363"
    }
}
"""
JSN = """{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": ".\\\\GWSW3D.DLL",
        "api_version": "1.4.363"
    },
    "gpuwin_software": true
}
"""


# DirectX: the names in the package fit the disks of DOS and NT 3.1; GWSETUP
# gives the longer ones back
DX = [(x + ".DLL", x + ".DLL") for x in ("DDRAW", "D3D8", "D3D10", "D3D10_1", "D3D11", "D3D12", "DXGI", "GWINED3D", "GWD3D9W")] + \
     [("D3D10CORE.DLL", "D3D10COR.DLL"), ("D3D12CORE.DLL", "D3D12COR.DLL"), ("D3DCOMPILER_47.DLL", "D3DCMP47.DLL")] + \
     [("OPENAL32.DLL", "OPENAL32.DLL"), ("GLU32.DLL", "GLU32.DLL"), ("OPENCL.DLL", "OPENCL.DLL")]


def gl(work, dst):
    """the 3D interfaces, bin/GL"""
    hw3d = os.environ.get("GW_HW3D")
    mesa, sw3d, dx, simd = (os.environ.get(k) for k in ("GW_MESA", "GW_SW3D", "GW_DX", "GW_WINSIMD"))
    if not (mesa and sw3d and dx and simd):
        sys.exit("GL: set GW_MESA, GW_SW3D, GW_DX and GW_WINSIMD (see the head of this file)")
    py, src, w = [sys.executable, "-I"], os.path.join(ROOT, "src", "COMMON"), os.path.join(work, "gl")
    for d, args in (("GL", []), ("GLES", [mesa]), ("VULKAN", [mesa]), ("D3D", []), ("INIT", []), ("GW3D", [mesa])):
        sys.stdout.write(run(py + [os.path.join(src, d, "BUILD.PY")] + args + [os.path.join(w, d.lower())]))
    old = os.environ.get("GW_MESA78")
    if not old:
        sys.exit("GL: set GW_MESA78 (Mesa 7.8.2's tree)")
    for k in ([], ["sse2"]):
        run(["sh", os.path.join(src, "GL21", "BUILD.SH"), old, os.path.join(w, "gl21")] + k)
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    shutil.copytree(os.path.join(ROOT, "LICENSES", "3D"), os.path.join(dst, "LICENSES"))
    for arch in ("i386", "amd64"):
        o = os.path.join(dst, arch.upper())
        os.makedirs(o)
        files = [("gl", "GWGL32.DLL"), ("gles", "LIBEGL.DLL"), ("gles", "LIBGLES1.DLL"), ("gles", "LIBGLES2.DLL"), ("vulkan", "VULKAN-1.DLL"), ("d3d", "D3D9.DLL"), ("init", "GWINIT.DLL"), ("gw3d", "GW3D.EXE")]
        if arch == "i386":
            files += [("gl", "OPENGL32.DLL"), ("gl", "GL31SYS.EXE")]
        for d, f in files:
            shutil.copy(os.path.join(w, d, arch, f), os.path.join(o, f))
        run([("i686" if arch == "i386" else "x86_64") + "-w64-mingw32-strip", os.path.join(sw3d, arch, "gwsw3d.dll"), "-o", os.path.join(o, "GWSW3D.DLL")])
        for f, n in DX:
            if f == "OPENCL.DLL" and not os.path.exists(os.path.join(dx, arch, f)):
                print("GL: without OpenCL (%s)" % arch)
                continue
            shutil.copy(os.path.join(dx, arch, f), os.path.join(o, n))
        with open(os.path.join(o, "GWSW3D.JSN"), "w", newline="\r\n") as f:
            f.write(JSN)
        # the graphics chips: OpenGL and Direct3D 9 (every vendor's in one), Vulkan (AMD)
        for f in ("GWHW3D.DLL", "GWRADV.DLL"):
            if hw3d and os.path.exists(os.path.join(hw3d, arch, f)):
                shutil.copy(os.path.join(hw3d, arch, f), os.path.join(o, f))
            else:
                print("GL: without %s (%s)" % (f, arch))
        if os.path.exists(os.path.join(o, "GWRADV.DLL")):
            with open(os.path.join(o, "GWRADV.JSN"), "w", newline="\r\n") as f:
                f.write(JSN_RADV)
    o = os.path.join(dst, "I386")
    shutil.copy(os.path.join(w, "gl21", "x87", "gwgl21.dll"), os.path.join(o, "GWGL21.DLL"))
    shutil.copy(os.path.join(w, "gl21", "sse2", "gwgl21s.dll"), os.path.join(o, "GWGL21S.DLL"))
    for f in ("i386/WINSIMD.EXE", "i386/WINSIMD.SYS", "i386/WINSINFO.EXE", "9x/WINSIMD.VXD"):
        shutil.copy(os.path.join(simd, *f.split("/")), o)
    for f in sorted(os.listdir(o)):
        if f[-4:] in (".DLL", ".EXE"):
            no_msvcrt(os.path.join(o, f))
    pever = _load("pever", os.path.join(ROOT, "tools", "PEVER.PY"))
    for arch in ("I386", "AMD64"):
        pever.folder(os.path.join(dst, arch))


def main():
    up, work = sys.argv[1], sys.argv[2]
    binp = os.path.join(ROOT, "bin")
    only = sys.argv[3:] or list(VENDORS) + ["GL"]
    for vendor in only:
        if vendor == "GL":
            gl(work, os.path.join(binp, "GL"))
            continue
        package(up, work, vendor, os.path.join(binp, vendor))
    for top, _, fs in sorted(os.walk(binp)):
        for f in sorted(fs):
            p = os.path.join(top, f)
            print("%8d  %s" % (os.path.getsize(p), os.path.relpath(p, ROOT)))


if __name__ == "__main__":
    main()
