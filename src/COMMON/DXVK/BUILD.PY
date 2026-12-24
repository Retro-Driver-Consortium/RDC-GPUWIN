#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/DXVK/BUILD.PY - Direct3D 10 to 11 and DXGI on Vulkan (DXVK), and
# Direct3D 12 (vkd3d-proton), for every Windows from NT 3.1 and 95 on.
#
#   dxvk    D3D10CORE.DLL, D3D11.DLL, DXGI.DLL
#   vkd3d   D3D12.DLL, D3D12CORE.DLL
#
# D3D10.DLL and D3D10_1.DLL, which programs of Direct3D 10 call, and Direct3D
# 1 to 8 come from WINED3D/BUILD.PY.
#
#   1. a copy of the source tree in <work>, with this script's changes
#   2. GWCOMPDX.C (functions older Windows versions do not have) and, 32 bit,
#      GWCRT.C (CRTDLL.DLL as the C runtime) linked into every DLL
#   3. meson, ninja, strip; the import table as MESA/BUILD.PY makes it
#
# Usage: python3 src/COMMON/DXVK/BUILD.PY <source-tree> <work-dir> <dxvk|vkd3d> <i386|amd64>
#   <source-tree>: DXVK 3.2.1 or vkd3d-proton 3 with their submodules
#   GW_JOBS: number of compilers at a time
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import importlib.machinery
import importlib.util
import os
import shutil
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TRIPLE = {"i386": "i686-w64-mingw32", "amd64": "x86_64-w64-mingw32"}
OUT = {"dxvk": ["src/d3d10/d3d10core.dll", "src/d3d11/d3d11.dll", "src/dxgi/dxgi.dll"],
       "vkd3d": ["libs/d3d12/d3d12.dll", "libs/d3d12core/d3d12core.dll"]}
# single changes: (file, old, new)
EDITS = {"dxvk": [
    # no log file beside every program, only where DXVK_LOG_PATH asks for one
    ("src/util/log/log.cpp", '    if (path == "none")\n      return std::string();', '    if (path.empty() || path == "none")\n      return std::string();'),
    # 5 seconds, then the device counts as lost: the processor may need longer for
    # the shaders of a first picture
    ("src/dxvk/dxvk_queue.h", "m_submissionTimeout = 5'000'000'000ull;", "m_submissionTimeout = ~0ull;"),
    # not on Windows before XP
    ("src/util/thread.cpp", "return RtlDllShutdownInProgress();", "return RtlDllShutdownInProgress && RtlDllShutdownInProgress();"),
], "vkd3d": [
    # no cache file in the current folder of every program, only where VKD3D_SHADER_CACHE_PATH names one
    ("libs/vkd3d/cache.c", '    vkd3d_get_env_var("VKD3D_SHADER_CACHE_PATH", path_buf, sizeof(path_buf));\n    path =',
     '    vkd3d_get_env_var("VKD3D_SHADER_CACHE_PATH", path_buf, sizeof(path_buf));\n    if (!*path_buf)\n        return S_OK;\n    path ='),
    # MinGW's headers do not have it
    ("libs/vkd3d-common/platform.c", "# include <pathcch.h>\n", "# include <pathcch.h>\n#ifndef PATHCCH_NONE\n#define PATHCCH_NONE 0\n#endif\n"),
]}


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    mod = importlib.util.module_from_spec(importlib.util.spec_from_loader(name, loader))
    loader.exec_module(mod)
    return mod


def run(cmd, cwd=None, log=None):
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if log:
        with open(log, "w") as f:
            f.write(r.stdout)
    if r.returncode:
        sys.exit("command failed: %s\n%s" % (" ".join(cmd[:4]), r.stdout[-4000:]))
    return r.stdout


def main():
    tree, work = (os.path.abspath(a) for a in sys.argv[1:3])
    kind, arch = sys.argv[3:5]
    mesa = load("mesabuild", os.path.join(HERE, "..", "MESA", "BUILD.PY"))
    os.makedirs(work, exist_ok=True)
    src = os.path.join(work, "src")
    if not os.path.exists(src):
        shutil.copytree(tree, src, symlinks=True, ignore=shutil.ignore_patterns(".git"))
    for f, old, new in EDITS[kind]:
        p = os.path.join(src, f)
        s = open(p, encoding="utf-8").read()
        if new in s:
            continue
        if old not in s:
            sys.exit("%s: text to change not found" % f)
        open(p, "w", encoding="utf-8").write(s.replace(old, new, 1))
    t = TRIPLE[arch]
    objs = []
    for name in ["GWCOMPDX.C"] + (["../USER/GWCOMPAT/GWCRT.C"] if arch == "i386" else []):
        o = os.path.join(work, os.path.basename(name)[:-2].lower() + ".o")
        run([t + "-gcc", "-O2", "-c", "-x", "c", os.path.join(HERE, name), "-o", o])
        objs.append(o)
    objs += ["-lgdi32", "-Wl,-e," + ("_gw_dll_entry@12" if arch == "i386" else "gw_dll_entry")]
    cross = os.path.join(work, "cross.txt")
    with open(cross, "w") as f:
        f.write("[binaries]\nc = '%s-gcc-posix'\ncpp = '%s-g++-posix'\nar = '%s-ar'\nstrip = '%s-strip'\nwindres = '%s-windres'\n"
                "widl = '%s-widl'\nwidl-mingw-tools-fallback = '%s-widl'\n\n[properties]\nneeds_exe_wrapper = true\n\n"
                "[host_machine]\nsystem = 'windows'\ncpu_family = '%s'\ncpu = '%s'\nendian = 'little'\n\n"
                "[built-in options]\nc_link_args = %s\ncpp_link_args = %s\n" %
                ((t,) * 7 + (("x86", "x86") if arch == "i386" else ("x86_64", "x86_64")) + (repr(objs), repr(objs))))
    bd = os.path.join(work, "build")
    if not os.path.exists(os.path.join(bd, "build.ninja")):
        run(["meson", "setup", bd, src, "--cross-file", cross, "--buildtype", "release"],
            log=os.path.join(work, "meson.log"))
    else:
        run(["meson", "configure", bd, "-Dc_link_args=" + repr(objs), "-Dcpp_link_args=" + repr(objs)])
    for f in OUT[kind]:                         # ninja does not know that the objects above changed
        if os.path.exists(os.path.join(bd, f)):
            os.remove(os.path.join(bd, f))
    run(["ninja", "-C", bd, "-j" + os.environ.get("GW_JOBS", "2")] + OUT[kind], log=os.path.join(work, "ninja.log"))
    out = os.path.join(work, "bin")
    os.makedirs(out, exist_ok=True)
    for f in OUT[kind]:
        name = os.path.basename(f).upper()
        o = os.path.join(out, name)
        run([t + "-strip", "--strip-unneeded", "-o", o, os.path.join(bd, f)])
        if arch == "i386":
            mesa.crtdll(o, t + "-gcc")
        d = bytearray(open(o, "rb").read())
        # no time stamp: GWSETUP tells GPUWIN's files from Microsoft's by it
        struct.pack_into("<I", d, struct.unpack_from("<I", d, 60)[0] + 8, 0)
        if name == "D3D12.DLL":                 # 8 letters: NT 3.1's disks
            if d.count(b"d3d12core.dll\0") < 1:
                sys.exit("D3D12.DLL: d3d12core.dll not found")
            d = d.replace(b"d3d12core.dll\0", b"D3D12COR.DLL\0\0")
        open(o, "wb").write(d)
        print("built", o, os.path.getsize(o))


if __name__ == "__main__":
    main()
