#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/MESA/LLVMCFG.PY - answers for meson what LLVM's llvm-config would,
# for a static LLVM built for Windows, on the machine that cross-compiles:
# version and library dependencies are read from the package's
# lib/cmake/llvm/LLVMConfig.cmake and LLVMExports.cmake (text), so no program
# of the package has to run.
#
# Usage: LLVMCFG.PY <llvm-dir> <llvm-config options...>
# zlib (for compressed debug sections only, which a JIT never makes) is not
# named: BUILD.PY links GWLLVM.C in its place.
# meson finds it as "llvm-config" through a one-line shell script that
# BUILD.PY writes.
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import re
import sys

# components that name more than one library (llvm-config's own rules)
GROUPS = {
    "native": ["X86CodeGen", "X86AsmParser", "X86Desc", "X86Disassembler", "X86Info"],
    "x86": ["X86CodeGen", "X86AsmParser", "X86Desc", "X86Disassembler", "X86Info"],
    "amdgpu": ["AMDGPUCodeGen", "AMDGPUAsmParser", "AMDGPUDesc", "AMDGPUDisassembler", "AMDGPUInfo", "AMDGPUUtils"],
    "engine": ["ExecutionEngine", "MCJIT", "Interpreter", "X86CodeGen", "X86AsmParser", "X86Desc", "X86Disassembler",
               "X86Info"],
    "mcjit": ["MCJIT"],
}


def main():
    root, args = sys.argv[1], sys.argv[2:]
    cm = os.path.join(root, "lib", "cmake", "llvm")
    conf = open(os.path.join(cm, "LLVMConfig.cmake")).read()
    exp = open(os.path.join(cm, "LLVMExports.cmake")).read()
    ver = re.search(r"set\(LLVM_PACKAGE_VERSION ([0-9.]+)", conf).group(1)
    rtti = re.search(r"set\(LLVM_ENABLE_RTTI (\w+)\)", conf).group(1)
    dep = {}
    for n in re.findall(r"^add_library\(LLVM(\w+) STATIC IMPORTED\)", exp, re.M):
        dep[n] = []
    for n, v in re.findall(r"set_target_properties\(LLVM(\w+) PROPERTIES\s+INTERFACE_LINK_LIBRARIES \"([^\"]*)\"", exp):
        dep[n] = [x[4:] for x in v.split(";") if x.startswith("LLVM")]
    low = {n.lower(): n for n in dep}
    static = "--link-static" in args or "--link-shared" not in args
    comps = [a.lower() for a in args if not a.startswith("-")]
    want = []
    for c in comps or ["core"]:
        for n in GROUPS.get(c, [c]):
            n = low.get(n.lower())
            if not n:
                sys.exit("LLVMCFG: no component " + c)
            want.append(n)
    out = []
    for a in args:
        if a == "--version":
            out.append(ver)
        elif a == "--has-rtti":
            out.append("YES" if rtti in ("ON", "1", "YES") else "NO")
        elif a == "--shared-mode":
            out.append("static")
        elif a == "--prefix":
            out.append(root)
        elif a == "--libdir":
            out.append(os.path.join(root, "lib"))
        elif a == "--includedir":
            out.append(os.path.join(root, "include"))
        elif a in ("--cppflags", "--cflags", "--cxxflags"):
            out.append("-I%s -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS" %
                       os.path.join(root, "include"))
        elif a == "--ldflags":
            out.append("-L" + os.path.join(root, "lib"))
        elif a == "--components":
            out.append(" ".join(sorted(low) + ["native", "engine", "x86", "amdgpu"]))
        elif a in ("--libs", "--libfiles", "--libnames"):
            seen, todo = [], list(want)
            while todo:
                n = todo.pop(0)
                if n in seen:
                    continue
                seen.append(n)
                todo += dep[n]
            if a == "--libs":
                out.append("-Wl,--start-group " + " ".join("-lLLVM" + n for n in seen) + " -Wl,--end-group")
            elif a == "--libfiles":
                out.append(" ".join(os.path.join(root, "lib", "libLLVM%s.a" % n) for n in seen))
            else:
                out.append(" ".join("libLLVM%s.a" % n for n in seen))
        elif a == "--system-libs":
            out.append("-lpsapi -lshell32 -lole32 -luuid -ladvapi32")
    if not static:
        sys.exit("LLVMCFG: only a static LLVM")
    print("\n".join(out))


if __name__ == "__main__":
    main()
