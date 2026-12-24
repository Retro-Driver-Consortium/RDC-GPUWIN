#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/MESA/BUILD.PY - Mesa's OpenGL and Vulkan for Windows, 32 and 64 bit.
#
#   kind       what                                            result
#   gl-amd     radeonsi, r600, r300 on GPUWIN's DRM adapters   libgallium_wgl.dll
#   gl-intel   iris, crocus, i915                              libgallium_wgl.dll
#   gl-i915    i915 alone (GMA 900 to 3150)                    libgallium_wgl.dll
#   gl-nv      nouveau                                         libgallium_wgl.dll
#   gl-virt    virgl (virtio-gpu), svga (VMware)               libgallium_wgl.dll
#              (every gl- kind: and gwhw3d.dll, the same with
#              Direct3D 9, NINE)
#   gl-all     all of them in one, bin/GL's GWHW3D.DLL
#   vk-amd     radv                                            vulkan_radeon.dll
#   sw         llvmpipe, softpipe (OpenGL) and lavapipe        libgallium_wgl.dll,
#              (Vulkan) on the processor, no GPU               vulkan_lvp.dll, and
#                                                              gwsw3d.dll, both in one
#                                                              with Direct3D 9 (NINE)
#   sw-soft    softpipe alone, for processors without SSE2     libgallium_wgl.dll
#
#   1. for the GPU kinds: GWLIBDRM, GWDRMU and GWCOMPAT (libdrm and
#      libdrm_amdgpu over GWDRM, src/COMMON/USER/BUILD.PY) and elftoolchain's
#      libelf, behind pkg-config files in <work>/prefix
#   2. a meson cross file: GWCOMPAT (no API newer than the oldest Windows
#      NT is imported) linked into every binary; for the GPU kinds
#      GPUWIN_DRM and GWLIBDRM's gwposix.h force-included. The 32-bit DLLs
#      use CRTDLL.DLL, which every Windows has, in the place of MSVCRT.DLL
#      (GWCRT.C)
#   3. a copy of Mesa's tree with src/COMMON/MESA/PATCH.PY's changes
#   4. meson setup and ninja
#
# Usage: python3 src/COMMON/MESA/BUILD.PY <upstream-dir> <mesa-tree> <work-dir> <kind> <i386|amd64>
#   <upstream-dir>: libdrm, elftoolchain; <mesa-tree>: a full Mesa checkout
#   (tag mesa-26.3.2), patched in place.
#   GW_LLVM: folder with i386 and amd64: a static LLVM for MinGW (kind sw)
#   NATIVE_TOOLS on PATH: mesa_clc and vtn_bindgen2 (kinds gl-intel, vk-amd)
#   GW_JOBS: number of compilers at a time
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import glob
import json
import os
import shlex
import shutil
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
COMPAT = os.path.join(HERE, "GWCOMPAT.C")               # WINVBE has it beside this script
if not os.path.exists(COMPAT):
    COMPAT = os.path.join(ROOT, "src", "COMMON", "USER", "GWCOMPAT", "GWCOMPAT.C")
CRT = os.path.join(os.path.dirname(COMPAT), "GWCRT.C")
TRIPLE = {"i386": "i686-w64-mingw32", "amd64": "x86_64-w64-mingw32"}
LIBDRM_VERSION = "2.4.133"
COMMON = ["-Dplatforms=windows", "-Dbuildtype=release", "-Dglx=disabled", "-Degl=disabled", "-Dgbm=disabled",
          "-Dgles1=disabled", "-Dgles2=disabled", "-Dzlib=disabled", "-Dzstd=disabled", "-Dexpat=disabled",
          "-Dmicrosoft-clc=disabled", "-Dspirv-tools=disabled", "-Dmin-windows-version=7", "-Dbuild-tests=false",
          "-Dvideo-codecs=", "-Damd-use-llvm=false"]
CLC = ["-Dmesa-clc=system", "-Dprecomp-compiler=system"]
NOLLVM = ["-Dllvm=disabled", "-Dshader-cache=disabled"]
WGL = "src/gallium/targets/wgl/libgallium_wgl.dll"
GDI = "src/gallium/targets/libgl-gdi/opengl32.dll"
LVP = "src/gallium/targets/lavapipe/vulkan_lvp.dll"
KINDS = {
    "gl-all": (["-Dgallium-drivers=radeonsi,r300,r600,nouveau,crocus,iris,i915", "-Dvulkan-drivers=", "-Dopengl=true"] +
               CLC + NOLLVM, [WGL, GDI]),
    "gl-amd": (["-Dgallium-drivers=radeonsi,r300,r600", "-Dvulkan-drivers=", "-Dopengl=true"] + CLC + NOLLVM,
               [WGL, GDI]),
    "gl-intel": (["-Dgallium-drivers=crocus,iris,i915", "-Dvulkan-drivers=", "-Dopengl=true"] + CLC + NOLLVM, [WGL, GDI]),
    "gl-i915": (["-Dgallium-drivers=i915", "-Dvulkan-drivers=", "-Dopengl=true"] + CLC + NOLLVM, [WGL, GDI]),
    "gl-nv": (["-Dgallium-drivers=nouveau", "-Dvulkan-drivers=", "-Dopengl=true"] + NOLLVM, [WGL, GDI]),
    "gl-virt": (["-Dgallium-drivers=virgl,svga", "-Dvulkan-drivers=", "-Dopengl=true"] + NOLLVM, [WGL, GDI]),
    "vk-amd": (["-Dgallium-drivers=", "-Dvulkan-drivers=amd", "-Dopengl=false"] + CLC + NOLLVM,
               ["src/amd/vulkan/vulkan_radeon.dll"]),
    "sw": (["-Dgallium-drivers=softpipe,llvmpipe", "-Dvulkan-drivers=swrast", "-Dopengl=true", "-Dllvm=enabled",
            "-Dshared-llvm=disabled", "-Dcpp_rtti=false", "-Dshader-cache=disabled"],
           [WGL, GDI, LVP]),
    "sw-soft": (["-Dgallium-drivers=softpipe", "-Dvulkan-drivers=", "-Dopengl=true"] + NOLLVM, [WGL, GDI]),
}
# Windows calls with a stack aligned to 4 bytes on i386: every function that
# needs 16 aligns it itself
SSE2 = ["-march=pentium4", "-mtune=generic", "-mfpmath=sse", "-mincoming-stack-boundary=2"]
I586 = ["-march=i586", "-mtune=pentium2"]


def run(cmd, cwd=None, out=None):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, errors="replace")
    if out:
        with open(out, "w") as f:
            f.write(r.stdout + r.stderr)
    if r.returncode:
        sys.stdout.write((r.stdout + r.stderr)[-4000:])
        sys.exit("command failed: " + " ".join(cmd[:4]))
    return r.stdout


def libelf(up, work, prefix, cc):
    """elftoolchain's libelf for mingw (radeonsi reads ELF shader binaries)"""
    src = os.path.join(up, "elftoolchain")
    o = os.path.join(work, "libelf")
    inc = os.path.join(o, "inc")
    os.makedirs(os.path.join(inc, "sys"), exist_ok=True)
    with open(os.path.join(inc, "sys", "elfdefinitions.h"), "w") as f:
        f.write(run(["m4", "-I.", "-D", "SRCDIR=.", "elfdefinitions.m4"], cwd=os.path.join(src, "common", "sys")))
    for q in ("/usr/include/x86_64-linux-gnu/sys/queue.h", "/usr/include/sys/queue.h"):
        if os.path.exists(q):
            shutil.copy(q, os.path.join(inc, "sys", "queue.h"))
            break
    with open(os.path.join(inc, "ar.h"), "w") as f:
        f.write('#ifndef _AR_H\n#define _AR_H\n#define ARMAG "!<arch>\\n"\n#define SARMAG 8\n#define ARFMAG "`\\n"\n'
                'struct ar_hdr { char ar_name[16], ar_date[12], ar_uid[6], ar_gid[6], ar_mode[8], ar_size[10],'
                ' ar_fmag[2]; };\n#endif\n')
    with open(os.path.join(inc, "elfw32.h"), "w") as f:
        f.write("/* libelf on Windows (GPUWIN build) */\n#include <stdint.h>\n#include <sys/types.h>\n"
                "typedef unsigned int uid_t;\ntypedef unsigned int gid_t;\n#define ELFTC_VCSID(ID)\n"
                "#define ELFTC_HAVE_MMAP 0\n#define LIBELF_CONFIG_ARCH EM_386\n"
                "#define LIBELF_CONFIG_BYTEORDER ELFDATA2LSB\n#define LIBELF_CONFIG_CLASS ELFCLASS32\n"
                "#define roundup2(x, y) (((x) + ((y) - 1)) & ~((y) - 1))\n"
                "#ifndef STN_UNDEF\n#define STN_UNDEF 0\n#endif\n")
    ld = os.path.join(src, "libelf")
    gen = []
    for m in ("libelf_fsize", "libelf_msize", "libelf_convert"):
        p = os.path.join(o, m + ".c")
        with open(p, "w") as f:
            f.write(run(["m4", "-D", "SRCDIR=.", m + ".m4"], cwd=ld))
        gen.append(p)
    mk = open(os.path.join(ld, "Makefile")).read()
    srcs = mk.split("SRCS=", 1)[1].split("\n\n", 1)[0].replace("\\", " ").split()
    objs = []
    for s in [os.path.join(ld, x) for x in srcs if x.endswith(".c")] + gen:
        ob = os.path.join(o, os.path.basename(s)[:-2] + ".o")
        run([cc, "-O2", "-c", "-include", os.path.join(inc, "elfw32.h"), "-I" + ld,
             "-I" + os.path.join(src, "common"), "-I" + o, "-I" + inc, s, "-o", ob])
        objs.append(ob)
    run([cc.replace("gcc", "ar"), "rcs", os.path.join(prefix, "lib", "libelf.a")] + objs)
    os.makedirs(os.path.join(prefix, "include", "sys"), exist_ok=True)
    for h in ("libelf.h", "gelf.h"):
        shutil.copy(os.path.join(ld, h), os.path.join(prefix, "include"))
    shutil.copy(os.path.join(inc, "sys", "elfdefinitions.h"), os.path.join(prefix, "include", "sys"))
    shutil.copy(os.path.join(inc, "elfw32.h"), os.path.join(prefix, "include"))


def pc(prefix, name, desc, libs, cflags, requires=""):
    with open(os.path.join(prefix, "lib", "pkgconfig", name + ".pc"), "w") as f:
        f.write("prefix=%s\nincludedir=${prefix}/include\nlibdir=${prefix}/lib\nName: %s\nDescription: %s\n"
                "Version: %s\n%sLibs: -L${libdir} %s\nCflags: %s\n" %
                (prefix, name, desc, "0.8.13" if name == "libelf" else LIBDRM_VERSION,
                 "Requires: %s\n" % requires if requires else "", libs, cflags))


def gpu_prefix(up, work, prefix, arch, cc, vk):
    """libdrm and libelf for the GPU kinds"""
    user = os.path.join(work, "user")
    run([sys.executable, "-I", os.path.join(ROOT, "src", "COMMON", "USER", "BUILD.PY"), up, user])
    for d in ("include/libdrm", "lib/pkgconfig"):
        os.makedirs(os.path.join(prefix, d), exist_ok=True)
    lib = os.path.join(user, arch, "libgwdrm-vk.a" if vk and arch == "i386" else "libgwdrm.a")
    for n in ("libdrm.a", "libdrm_amdgpu.a", "libdrm_intel.a"):
        shutil.copy(lib, os.path.join(prefix, "lib", n))
    ld = os.path.join(up, "libdrm")
    for h in glob.glob(os.path.join(ld, "include", "drm", "*.h")):
        shutil.copy(h, os.path.join(prefix, "include", "libdrm"))
    for h in ("xf86drm.h", "xf86drmMode.h", "amdgpu/amdgpu.h", "intel/intel_bufmgr.h", "intel/intel_aub.h",
              "intel/intel_debug.h"):
        shutil.copy(os.path.join(ld, h), os.path.join(prefix, "include"))
    pc(prefix, "libdrm", "libdrm on GPUWIN's GWDRM (GWLIBDRM)", "-ldrm -ladvapi32",
       "-I${includedir} -I${includedir}/libdrm -I%s -I%s" % (GL, GI))
    pc(prefix, "libdrm_amdgpu", "libdrm_amdgpu on GPUWIN's GWDRM", "-ldrm_amdgpu",
       "-I${includedir} -I${includedir}/libdrm", "libdrm")
    pc(prefix, "libdrm_intel", "libdrm_intel on GPUWIN's GWDRM", "-ldrm_intel",
       "-I${includedir} -I${includedir}/libdrm", "libdrm")
    libelf(up, work, prefix, cc)
    pc(prefix, "libelf", "elftoolchain libelf (GPUWIN build)", "-lelf",
       "-I${includedir} -include ${includedir}/elfw32.h")


GL = os.path.join(ROOT, "src", "COMMON", "USER", "GWLIBDRM", "INC")
GI = os.path.join(ROOT, "src", "COMMON", "GWOS", "INC")


def nine(bd, tree):
    """Direct3D 9 (nine, src/COMMON/NINE), compiled with the flags of Mesa's
    WGL frontend; the object files"""
    src = os.path.join(HERE, "NINE") if os.path.isdir(os.path.join(HERE, "NINE")) else os.path.join(HERE, "..", "NINE")
    src = os.path.normpath(src)
    with open(os.path.join(bd, "compile_commands.json")) as f:
        cmd = [x["command"] for x in json.load(f) if x["file"].endswith("stw_framebuffer.c")][0]
    cmd = shlex.split(cmd)
    cmd = [a for a in cmd[:cmd.index("-MD")] if a not in ("-Winvalid-pch", "-Wall") and not a.startswith("-Werror=missing")]
    # the condition variables of its worker are winpthread's, not GWLIBDRM's pthread.h
    cmd = [a for a in cmd if not (a.startswith("-I") and a.endswith("GWLIBDRM/INC"))]
    cmd += ["-w", "-include", os.path.join(src, "nine_win.h"), "-I" + src, "-Isrc/compiler", "-Isrc/compiler/nir",
            "-I" + os.path.join(tree, "src", "compiler", "nir")]
    out = os.path.join(bd, "nine")
    os.makedirs(out, exist_ok=True)
    newest = max(os.path.getmtime(os.path.join(src, f)) for f in os.listdir(src) if f.endswith(".h"))
    jobs, objs = [], []
    wdk = os.environ.get("GW_WDKINC", "")   # Microsoft's WDDM headers (WDDM/WDKHDR.PY): the user-mode driver
    for f in sorted(os.listdir(src)):
        if not f.endswith(".c") or (f == "gw_umd.c" and not wdk):
            continue
        s, o = os.path.join(src, f), os.path.join(out, f[:-2] + ".o")
        objs.append(o)
        if not os.path.exists(o) or os.path.getmtime(o) < max(newest, os.path.getmtime(s)):
            more = ["-idirafter", wdk, "-I" + os.path.join(src, "..", "WDDM")] if f == "gw_umd.c" else []
            jobs.append(cmd + more + ["-c", s, "-o", o])
    with ThreadPoolExecutor(int(os.environ.get("GW_JOBS", "2"))) as ex:
        list(ex.map(lambda c: run(c, cwd=bd), jobs))
    return objs


def one_dll(bd, arch, name, tree, targets=(WGL, LVP)):
    """OpenGL (Drv*), Vulkan (vk_icd*) and Direct3D 9 (GwNine*) in one DLL: they
    share LLVM, NIR and llvmpipe, so it is hardly bigger than any of them. For
    the graphics chips OpenGL and Direct3D 9 alone: radv's structures have
    another alignment on i386"""
    link = {}
    for t in targets:
        cmd = run(["ninja", "-C", bd, "-t", "commands", t]).strip().split("\n")[-1].split()
        link[t] = [a for a in cmd[1:] if a not in ("-o", t, "-shared") and "--out-implib" not in a and
                   "--whole-archive" not in a and "--no-whole-archive" not in a]
        cxx = cmd[0]
    whole = ["src/gallium/frontends/wgl/libwgl.a"] + (
        ["src/gallium/frontends/lavapipe/liblavapipe_st.a"] if LVP in targets else [])
    objs, libs, defs, flags = [], [], [], []
    for t in link:
        for a in link[t]:
            k = objs if a.endswith((".o", ".obj")) else defs if a.endswith(".def") else \
                libs if a.endswith(".a") or a[:2] in ("-l", "-L") else flags
            if a not in k and a not in whole:
                k.append(a)
    d = os.path.join(bd, name + ".def")
    with open(d, "w") as f:
        f.write("LIBRARY %s.dll\nEXPORTS\n" % name)
        for x in defs:
            f.write(open(os.path.join(bd, x)).read().split("EXPORTS", 1)[1] + "\n")
        for x, n in (("GwNineAdapter", 12), ("GwNineShow", 8)) + \
                ((("GwOpenAdapter", 4),) if os.environ.get("GW_WDKINC") else ()):
            f.write("    %s%s\n" % (x, " = %s@%d" % (x, n) if arch == "i386" else ""))
    out = os.path.join(bd, name + ".dll")
    flags = [a for a in flags if a not in ("-Wl,--start-group", "-Wl,--end-group", "-Wl,--gc-sections")]
    run([cxx, "-shared", "-Wl,-e," + ("_gw_dll_entry@12" if arch == "i386" else "gw_dll_entry"), "-o", out] + objs + nine(bd, tree) + [d] + flags + ["-Wl,--gc-sections", "-Wl,--whole-archive"] + whole +
        ["-Wl,--no-whole-archive", "-Wl,--start-group"] + libs + ["-lpthread", "-Wl,--end-group"], cwd=bd)
    return out


def crtdll(path, gcc):
    """CRTDLL.DLL in the place of MSVCRT.DLL (GWCRT.C): the import table's name
    of the DLL, after a look at every function in MinGW's list of CRTDLL.DLL.
    And no TLS directory: Windows 95 refuses to load a DLL with one at run time
    (error 1114). It only lists MinGW's callbacks, which no Windows before Vista
    runs in such a DLL; thread variables are emutls's (TlsAlloc)"""
    lib = run([gcc, "-print-file-name=libcrtdll.a"]).strip()
    r = subprocess.run([gcc.replace("-gcc", "-nm"), lib], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    has = {w[-1][7:] for w in (l.split() for l in r.stdout.split("\n")) if w and w[-1].startswith("__imp__")}
    d = bytearray(open(path, "rb").read())
    pe = struct.unpack_from("<I", d, 60)[0]
    n, opt = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    sect = [struct.unpack_from("<IIII", d, pe + 24 + opt + 40 * i + 8) for i in range(n)]

    def at(v):
        return next(v - va + ra for vs, va, rs, ra in sect if va <= v < va + max(vs, rs))

    def text(o):
        return bytes(d[o:d.index(0, o)]).decode("latin1")

    io = at(struct.unpack_from("<I", d, pe + 24 + 96 + 8)[0])
    while True:
        oft, _, _, name, ft = struct.unpack_from("<IIIII", d, io)
        if not name:
            break
        if text(at(name)).lower() == "msvcrt.dll":
            t, missing = at(oft or ft), []
            while struct.unpack_from("<I", d, t)[0]:
                f = text(at(struct.unpack_from("<I", d, t)[0]) + 2)
                if f not in has:
                    missing.append(f)
                t += 4
            if missing:
                sys.exit("%s: CRTDLL.DLL does not have %s" % (path, " ".join(missing)))
            d[at(name):at(name) + 10] = b"CRTDLL.DLL"
        io += 20
    d[pe + 24 + 96 + 8 * 9:pe + 24 + 96 + 8 * 10] = bytes(8)
    open(path, "wb").write(d)


def main():
    up, tree, work, kind, arch = [os.path.abspath(a) if i < 3 else a for i, a in enumerate(sys.argv[1:6])]
    options, results = KINDS[kind]
    gpu = not kind.startswith("sw")
    vk = kind.startswith("vk")
    # LLVM's libraries are built with GCC's POSIX threads: so is what they are linked with
    sfx = "-posix" if kind == "sw" else ""
    cc, cxx = TRIPLE[arch] + "-gcc", TRIPLE[arch] + "-g++"
    prefix = os.path.join(work, "prefix")
    os.makedirs(os.path.join(prefix, "lib", "pkgconfig"), exist_ok=True)
    if gpu:
        gpu_prefix(up, work, prefix, arch, cc, vk)
    compat = os.path.join(work, "gwcompat.o")
    run([cc, "-O2", "-Wall", "-c", "-x", "c", COMPAT, "-o", compat])
    # winpthread, libstdc++ and libgcc go into the DLLs
    args, objs, cxxobjs = [], ["-static", compat], []
    if arch == "i386":
        crt = os.path.join(work, "gwcrt.o")
        run([cc, "-O2", "-Wall", "-c", "-x", "c", CRT, "-o", crt])
        objs.append(crt)
    if gpu:
        # GCC's bit-field layout and 4-byte alignment of 64-bit members, as on
        # Linux i386 (the Intel compilers check their structures' layout, and
        # the DRM structures then match the kernel side's exactly); Vulkan's
        # API structures keep Windows' alignment
        args = ["-mno-ms-bitfields"] + (["-mno-align-double"] if arch == "i386" and not vk else []) + \
               ["-DGPUWIN_DRM", "-include", os.path.join(GL, "gwposix.h"), "-I" + GL, "-I" + GI]
    elif arch == "i386":
        args = SSE2 if kind == "sw" else I586
    exe = {"c": cc + sfx, "cpp": cxx + sfx, "ar": TRIPLE[arch] + "-ar", "strip": TRIPLE[arch] + "-strip",
           "windres": TRIPLE[arch] + "-windres", "pkg-config": "pkg-config"}
    if kind == "sw":
        llvm = os.path.join(os.environ["GW_LLVM"], arch)
        stub = os.path.join(work, "gwllvm.o")
        run([cc, "-O2", "-Wall", "-c", "-x", "c", os.path.join(HERE, "GWLLVM.C"), "-o", stub])
        once = os.path.join(work, "gwonce.o")
        run([cxx + sfx, "-O2", "-Wall", "-c", "-x", "c++", os.path.join(HERE, "GWONCE.CPP"),
             "-o", once])
        objs.append(stub)
        cxxobjs.append(once)
        exe["llvm-config"] = os.path.join(work, "llvm-config")
        with open(exe["llvm-config"], "w") as f:
            f.write("#!/bin/sh\nexec '%s' -I '%s' '%s' \"$@\"\n" % (
                sys.executable, os.path.join(HERE, "LLVMCFG.PY"), llvm))
        os.chmod(exe["llvm-config"], 0o755)
    cross = os.path.join(work, "mingw.cross")
    with open(cross, "w") as f:
        f.write("[binaries]\n" + "".join("%s = '%s'\n" % kv for kv in exe.items()))
        f.write("[properties]\npkg_config_libdir = '%s'\ngpuwin_drm = %s\n" %
                (os.path.join(prefix, "lib", "pkgconfig"), "true" if gpu else "false"))
        f.write("[host_machine]\nsystem = 'windows'\ncpu_family = '%s'\ncpu = '%s'\nendian = 'little'\n" %
                (("x86", "i686") if arch == "i386" else ("x86_64", "x86_64")))
        a, o, x = ["[" + ", ".join("'%s'" % x for x in l) + "]" for l in (args, objs, objs + cxxobjs)]
        f.write("[built-in options]\nc_args = %s\ncpp_args = %s\nc_link_args = %s\ncpp_link_args = %s\n" %
                (a, a, o, x))
    run([sys.executable, "-I", os.path.join(HERE, "PATCH.PY"), tree])
    bd = os.path.join(work, "mesa")
    if not os.path.exists(os.path.join(bd, "build.ninja")):
        if os.path.exists(bd):
            shutil.rmtree(bd)
        run(["meson", "setup", bd, "--cross-file", cross] + COMMON + options, cwd=tree,
            out=os.path.join(work, "meson-setup.log"))
    else:
        # a build folder of before: meson reads the cross file's arguments only once
        run(["meson", "configure", bd, "-Dc_link_args=" + o, "-Dcpp_link_args=" + x], cwd=tree)
    run(["ninja", "-C", bd, "-j" + os.environ.get("GW_JOBS", "2")] + results, out=os.path.join(work, "ninja.log"))
    out = os.path.join(work, "bin")
    os.makedirs(out, exist_ok=True)
    if kind == "sw":
        results = results + [os.path.basename(one_dll(bd, arch, "gwsw3d", tree))]
    elif WGL in results:
        results = results + [os.path.basename(one_dll(bd, arch, "gwhw3d", tree, (WGL,)))]
    for f in results:
        o = os.path.join(out, os.path.basename(f))
        run([TRIPLE[arch] + "-strip", "--strip-unneeded", "-o", o, os.path.join(bd, f)])
        if arch == "i386":
            crtdll(o, cc)
    print("built", out)


if __name__ == "__main__":
    main()
