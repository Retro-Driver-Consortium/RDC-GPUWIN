#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/OPENCL/LLVMCFG.PY - answers for PoCL's CMake what LLVM's llvm-config would, for
# the static LLVM 18 for MinGW: no program of the package has to run.
# Usage: LLVMCFG.PY <llvm-dir>/<i386|amd64> <folder of libz.a> <llvm-config options...>
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import glob
import os
import sys

root, more, args = sys.argv[1], sys.argv[2], sys.argv[3:]
arch = os.path.basename(root)
out = []
for a in args:
    if a == "--version": out.append("18.1.7")
    elif a == "--prefix": out.append(root)
    elif a == "--bindir": out.append("/usr/lib/llvm-18/bin")
    elif a == "--libdir": out.append(root + "/lib")
    elif a == "--includedir": out.append(root + "/include")
    elif a == "--cmakedir": out.append(root + "/lib/cmake/llvm")
    elif a in ("--cflags", "--cppflags"): out.append("-I%s/include -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS" % root)
    elif a == "--cxxflags": out.append("-I%s/include -std=c++17 -fno-exceptions -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS" % root)
    elif a == "--ldflags": out.append("-L%s/lib -L%s" % (root, more))
    elif a == "--targets-built": out.append("X86")
    elif a == "--host-target": out.append({"i386": "i686", "amd64": "x86_64"}[arch] + "-w64-windows-gnu")
    elif a == "--build-mode": out.append("Release")
    elif a == "--assertion-mode": out.append("OFF")
    elif a == "--has-rtti": out.append(os.environ.get("RTTI", "NO"))
    elif a == "--libs": out.append(" ".join("-l" + os.path.basename(x)[3:-2] for x in sorted(glob.glob(root + "/lib/libLLVM*.a"))))
    elif a == "--system-libs": out.append("-lws2_32 -lntdll -lz -lpsapi -lshell32 -lole32 -luuid -ladvapi32")
print(" ".join(out))
