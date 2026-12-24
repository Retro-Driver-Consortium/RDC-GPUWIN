#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/USER/BUILD.PY - GPUWIN's user-mode parts for Windows NT (i386, amd64):
#   GWDRMU.DLL    GWDRM's user-mode library (libdrm's primitives)
#   GWDRMTST.EXE  GWDRM test: what Mesa's winsys does, on every adapter
#   libgwdrm.a    libdrm (core and amdgpu, upstream sources) on GWDRMU through
#                 GWLIBDRM's POSIX layer, with GWLIBDRM's device identity
#   AMDGPUTST.EXE libdrm_amdgpu test: the calls radeonsi's winsys makes
# Usage: python3 src/COMMON/USER/BUILD.PY <upstream-dir> <out-dir>
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys

# libdrm's functions that read sysfs and device nodes: GWLIBDRM has its own
XF86DRM_OWN = ["drmGetPrimaryDeviceNameFromFd", "drmGetRenderDeviceNameFromFd", "drmGetDeviceNameFromFd",
               "drmGetDeviceNameFromFd2", "drmGetNodeTypeFromFd", "drmGetDevice", "drmGetDevice2",
               "drmGetDevices", "drmGetDevices2", "drmGetDeviceFromDevId"]
HANDLE_TABLE = ["insert", "remove", "lookup", "fini"]
LIBDRM = ["xf86drm.c", "xf86drmHash.c", "xf86drmRandom.c", "xf86drmSL.c", "xf86drmMode.c"] + \
         ["amdgpu/" + f for f in ("amdgpu_asic_id.c", "amdgpu_bo.c", "amdgpu_cs.c", "amdgpu_device.c",
                                  "amdgpu_gpu_info.c", "amdgpu_userq.c", "amdgpu_vamgr.c", "amdgpu_vm.c",
                                  "handle_table.c")] + \
         ["intel/" + f for f in ("intel_bufmgr.c", "intel_bufmgr_gem.c", "intel_decode.c", "mm.c")]

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
CC = {"i386": "i686-w64-mingw32-gcc", "amd64": "x86_64-w64-mingw32-gcc"}


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if r.returncode:
        sys.stdout.write(r.stdout + r.stderr)
        sys.exit("command failed: " + " ".join(cmd[:4]))


def main():
    up, out = sys.argv[1], sys.argv[2]
    inc = ["-I" + os.path.join(ROOT, "src", "COMMON", "GWOS", "INC"), "-I" + os.path.join(up, "linux", "include", "uapi")]
    lib = os.path.join(ROOT, "src", "COMMON", "USER", "GWDRMU", "GWDRMU.C")
    for arch, cc in CC.items():
        d = os.path.join(out, arch)
        os.makedirs(d, exist_ok=True)
        cf = [cc, "-O2", "-Wall", "-static-libgcc"] + inc
        run(cf + ["-shared", "-x", "c", lib, "-o", os.path.join(d, "GWDRMU.DLL"),
                  "-Wl,--out-implib," + os.path.join(d, "libgwdrmu.a")])
        run(cf + ["-x", "c", os.path.join(ROOT, "test", "win", "GWDRMTST.C"), "-x", "c", lib,
                  "-o", os.path.join(d, "GWDRMTST.EXE"), "-ladvapi32"])
        # Linux i386 struct layout, as Mesa's OpenGL drivers are built
        # (src/COMMON/MESA/BUILD.PY): libdrm's structures pass between the two
        lay = ["-mno-ms-bitfields", "-mno-align-double"] if arch == "i386" else ["-mno-ms-bitfields"]
        build_libdrm(up, d, cc, lay, "libgwdrm.a", "gen")
        if arch == "i386":
            # Mesa's Vulkan drivers keep the Windows layout (8-byte aligned
            # 64-bit members), which Vulkan's API structures need on x86
            build_libdrm(up, d, cc, ["-mno-ms-bitfields"], "libgwdrm-vk.a", "gen-vk")
        print("built", d)


def build_libdrm(up, d, cc, lay, name, gendir):
    ld = os.path.join(up, "libdrm")
    gl = os.path.join(ROOT, "src", "COMMON", "USER", "GWLIBDRM")
    gen = os.path.join(d, gendir)
    os.makedirs(gen, exist_ok=True)
    tab = os.path.join(gen, "generated_static_table_fourcc.h")
    if not os.path.exists(tab):
        run([sys.executable, os.path.join(ld, "gen_table_fourcc.py"), os.path.join(ld, "include", "drm",
                                                                                     "drm_fourcc.h"), tab])
    with open(os.path.join(gen, "config.h"), "w") as f:
        f.write("#define HAVE_VISIBILITY 1\n#define MAJOR_IN_SYSMACROS 1\n")
    inc = ["-I" + gen, "-I" + os.path.join(gl, "INC"), "-I" + os.path.join(ROOT, "src", "COMMON", "GWOS", "INC"),
           "-I" + ld, "-I" + os.path.join(ld, "include", "drm"), "-I" + os.path.join(ld, "amdgpu")]
    cf = [cc, "-O2"] + lay + ["-include", os.path.join(gen, "config.h"), "-include", os.path.join(gl, "INC", "gwposix.h"),
          "-DHAVE_LIBDRM_ATOMIC_PRIMITIVES=1", "-DAMDGPU_ASIC_ID_TABLE=\"amdgpu.ids\""] + inc
    objs = []
    for s in LIBDRM:
        o = os.path.join(gen, os.path.basename(s).replace(".c", ".o"))
        extra = ["-D%s=lx_%s" % (n, n) for n in XF86DRM_OWN] if s == "xf86drm.c" else []
        # libdrm_amdgpu's handle table is static here: its names clash with Mesa's u_handle_table
        if s.startswith("amdgpu/"):
            extra = ["-Dhandle_table_%s=drm_amdgpu_handle_table_%s" % (n, n) for n in HANDLE_TABLE]
        run(cf + extra + ["-c", os.path.join(ld, s), "-o", o])
        objs.append(o)
    for s in ("GWPOSIX.C", "GWXF86DRM.C"):
        o = os.path.join(gen, s.lower().replace(".c", ".o"))
        run(cf + ["-x", "c", "-c", os.path.join(gl, s), "-o", o])
        objs.append(o)
    o = os.path.join(gen, "gwdrmu.o")
    run(cf + ["-x", "c", "-c", os.path.join(ROOT, "src", "COMMON", "USER", "GWDRMU", "GWDRMU.C"), "-o", o])
    objs.append(o)
    lib = os.path.join(d, name)
    if os.path.exists(lib):
        os.remove(lib)
    run([cc.replace("gcc", "ar"), "rcs", lib] + objs)
    if name != "libgwdrm.a":
        return
    run(cf + ["-static", "-x", "c", os.path.join(ROOT, "test", "win", "AMDGPUTST.C"), "-o",
              os.path.join(d, "AMDGPUTST.EXE"), "-x", "none", lib, "-ladvapi32"])


if __name__ == "__main__":
    main()
