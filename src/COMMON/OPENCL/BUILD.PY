#!/usr/bin/env python3
# src/COMMON/OPENCL/BUILD.PY - OPENCL.DLL, x86 and x64: OpenCL 3.0 on the processor for
# every Windows from NT 3.1 and 95 on (SSE2 needed; WINSIMD 1.3 where Windows does not
# keep its registers).
#
# It is PoCL 7.1 (MIT) with the OpenCL C compiler of LLVM and clang 18 (Apache 2.0 with the
# LLVM exception) in one DLL, no other file: the library of OpenCL C's functions, the
# headers and the two small objects every kernel is linked with are inside and are put
# into the folder for temporary files when they are needed first (GWOCL.C). Kernels
# become DLLs there, linked by LLVM's own linker, marked for Windows 3.10.
#
# Usage: python3 src/COMMON/OPENCL/BUILD.PY <pocl> <llvm-dir> <work-dir> <i386|amd64>
#   <llvm-dir>: folder with i386 and amd64: static LLVM, clang and lld 18 for MinGW
#   clang 18, llvm-link and so on of this machine make the library of functions
#   GW_JOBS: number of compilers at a time
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import glob
import importlib.machinery
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
MESA = os.path.join(HERE, "..", "MESA")
BIN = "/usr/lib/llvm-18/bin"
TRIPLE = {"i386": "i686-w64-mingw32", "amd64": "x86_64-w64-mingw32"}
CPU = {"i386": "pentium4", "amd64": "x86-64"}
FLAGS = {"i386": "-march=pentium4 -mfpmath=sse -mstackrealign -D_WIN32_WINNT=0x0601", "amd64": "-D_WIN32_WINNT=0x0601"}
# (file, old, new)
EDITS = [
    # functions of MinGW without aliases: the .DEF names them
    ("lib/CL/pocl_cl.h", "#elif defined(_WIN32) && !defined(__MINGW32__)", "#elif defined(_WIN32)"),
    # LLVM's linker in the library for MinGW too, not a linker program
    ("cmake/LLVM.cmake", "if(ENABLE_HOST_CPU_DEVICES AND MSVC AND ENABLE_LLVM AND STATIC_LLVM AND X86)",
     "if(ENABLE_HOST_CPU_DEVICES AND WIN32 AND ENABLE_LLVM AND STATIC_LLVM)"),
    ("lib/CL/pocl_llvm_build.cc", '      "/nodefaultlib", "/noentry", "/noimplib", OutArg.c_str(), InFile,',
     '      "/nodefaultlib", "/noentry", "/noimplib", "/subsystem:windows,3.10", "/osversion:1.0", "/dynamicbase:no", "/nxcompat:no",\n'
     '      "/safeseh:no", "/largeaddressaware:no", "/Brepro", "/lldmingw", OutArg.c_str(), InFile,'),
    ("lib/CL/pocl_llvm_build.cc", 'LibraryRootDir + "/libchkstk.obj"', 'LibraryRootDir + "/CHKSTK.OBJ"'),
    ("lib/CL/pocl_llvm_build.cc", 'LibraryRootDir + "/libmemory.obj"', 'LibraryRootDir + "/MEMORY.OBJ"'),
    # the files inside this DLL
    ("lib/CL/pocl_util.c", "int pocl_get_private_datadir(char* private_datadir)\n{\n",
     "int pocl_get_private_datadir(char* private_datadir)\n{\n  extern int gw_ocl_folder (char *, int);\n\n"
     "  if (1)\n    return gw_ocl_folder (private_datadir, POCL_MAX_PATHNAME_LENGTH);\n"),
    ("lib/CL/pocl_llvm_build.cc", "  BuiltinLibrary = BuiltinLibraryCommon + device->kernellib_name;\n  BuiltinLibrary += \".bc\";\n",
     "  BuiltinLibrary = BuiltinLibraryCommon + \"KERNEL.BC\";\n"),
    ("lib/CL/pocl_llvm_build.cc", '    addHeaderInclude(po, fe, "pocl_types.h", false);\n    addHeaderInclude(po, fe, "_builtin_renames.h", false);\n'
     '    addHeaderInclude(po, fe, "opencl-c-base.h", false);\n    addHeaderInclude(po, fe, "opencl-c.h", false);\n'
     '    addHeaderInclude(po, fe, "_kernel.h", false);\n', '    addHeaderInclude(po, fe, "OCL.H", false);\n'),
    ("lib/CL/pocl_llvm_build.cc", '    Result.append("/include/");\n', '    Result.append("/");\n'),
    ("lib/CL/pocl_cache.c", '      tmp_path = pocl_get_string_option ("LOCALAPPDATA", NULL);\n',
     '      extern int gw_ocl_folder (char *, int);\n      extern const char gw_ocl_id[];\n      static char gw_folder[POCL_MAX_PATHNAME_LENGTH];\n\n'
     '      tmp_path = gw_ocl_folder (gw_folder, sizeof (gw_folder)) ? NULL : gw_folder;\n'),
    # compiled kernels: a folder for each build of this DLL
    ("lib/CL/pocl_cache.c", '"%s\\\\pocl",\n                         tmp_path);', '"%s\\\\%s",\n                         tmp_path, gw_ocl_id);'),
    # kernels for the processor that the library of functions is made for: AVX and AVX-512 need
    # registers that Windows before 7 SP1 does not keep
    ("lib/CL/pocl_llvm_utils.cc", "StringRef(custom) : llvm::sys::getHostCPUName();", "StringRef(custom) : StringRef(sizeof(void *) == 8 ? \"x86-64\" : \"pentium4\");"),
    # a kernel is exported from its DLL whatever the compiler's name for Windows
    ("lib/llvmopencl/Workgroup.cc", "  if (TT.getEnvironment() == llvm::Triple::MSVC) {", "  if (TT.isOSWindows()) {"),
    # Sleef's functions are called by kernels in the same file, never exported
    ("lib/kernel/sleef/arch/misc.h", "#define EXPORT __stdcall __declspec(dllexport)", "#define EXPORT /* */"),
]
HEADERS = ("pocl_types.h", "_builtin_renames.h", "opencl-c-base.h", "opencl-c.h", "_kernel.h")
MATHS = ("fma", "floor", "ceil", "trunc", "rint", "nearbyint", "round", "fmin", "fmax", "copysign", "sin", "cos", "tan", "exp", "exp2", "log", "log2",
         "log10", "pow", "fmod", "ldexp", "sqrt", "frexp")
OTHERS = ("AMDGPU", "NVPTX", "BPF", "AVR", "WebAssembly")


def run(cmd, cwd=None, ok=(0,)):
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode not in ok:
        sys.exit("command failed: %s\n%s" % (" ".join(cmd[:4]), r.stdout[-6000:]))
    return r.stdout


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    m = importlib.util.module_from_spec(importlib.util.spec_from_loader(name, loader))
    loader.exec_module(m)
    return m


def one_header(dirs):
    """PoCL's and clang's headers for OpenCL C in one, in the order PoCL names them"""
    def text(name, deep=0):
        p = next((os.path.join(d, name) for d in dirs if os.path.exists(os.path.join(d, name))), None)
        if not p or deep > 8:
            return None
        out = []
        for line in open(p, encoding="utf-8").read().split("\n"):
            m = re.match(r'\s*#\s*include\s+"([^"]+)"', line)
            t = text(m.group(1), deep + 1) if m else None
            out.append(line if t is None else t)
        return "\n".join(out)
    return "\n".join(text(h) for h in HEADERS) + "\n"


def main():
    pocl, llvm, work, arch = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3]), sys.argv[4]
    t, x86, llvm = TRIPLE[arch], arch == "i386", os.path.join(llvm, arch)
    src, bd, gen, out = (os.path.join(work, d) for d in ("src", "build", "gen", "bin"))
    for d in (bd, gen, out):
        os.makedirs(d, exist_ok=True)
    if not os.path.isdir(src):
        shutil.copytree(pocl, src, ignore=shutil.ignore_patterns(".git", "tests", "examples"))
        for d in ("tests", "examples"):
            shutil.copytree(os.path.join(pocl, d), os.path.join(src, d))
    for f, old, new in EDITS:
        p = os.path.join(src, f)
        s = open(p, encoding="latin-1", newline="").read()
        if new in s:
            continue
        if old not in s:
            sys.exit("BUILD.PY: %s changed, no %r" % (f, old))
        open(p, "w", encoding="latin-1", newline="").write(s.replace(old, new, 1))
    for f in glob.glob(os.path.join(src, "lib", "CL", "*.c")):
        # definitions without the calling convention of their declarations: the same on x64, not on x86
        s = o = open(f, encoding="latin-1", newline="").read()
        s = re.sub(r"CL_API_ENTRY (\w+) CL_API_ENTRY POname", r"CL_API_ENTRY \1 CL_API_CALL POname", s)
        s = re.sub(r"(CL_API_ENTRY\s+\w+(?:\s*\*)?)\s*\nPOname", r"\1 CL_API_CALL\nPOname", s)
        if s != o:
            open(f, "w", encoding="latin-1", newline="").write(s)
    # LLVM looks for zlib (debug sections only) and gets GWLLVM.C
    run([t + "-gcc", "-O2", "-c", "-x", "c", os.path.join(MESA, "GWLLVM.C"), "-o", os.path.join(gen, "z.o")])
    run([t + "-ar", "rcs", os.path.join(gen, "libz.a"), os.path.join(gen, "z.o")])
    cfg = os.path.join(work, "llvm-config")
    with open(cfg, "w") as f:
        f.write("#!/bin/sh\nexec '%s' -I '%s' '%s' '%s' \"$@\"\n" % (sys.executable, os.path.join(HERE, "LLVMCFG.PY"), llvm, gen))
    os.chmod(cfg, 0o755)
    if not os.path.exists(os.path.join(bd, "build.ninja")):
        run(["cmake", "-G", "Ninja", src, "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_FLAGS=" + FLAGS[arch], "-DCMAKE_CXX_FLAGS=" + FLAGS[arch],
             "-DCMAKE_SYSTEM_NAME=Windows", "-DCMAKE_SYSTEM_PROCESSOR=" + t.split("-")[0], "-DCMAKE_C_COMPILER=%s-gcc-posix" % t,
             "-DCMAKE_CXX_COMPILER=%s-g++-posix" % t, "-DLLC_HOST_CPU=" + CPU[arch], "-DCMAKE_RC_COMPILER=%s-windres" % t, "-DWITH_LLVM_CONFIG=" + cfg] +
            ["-D%s=%s/%s" % (k, BIN, v) for k, v in (("CLANG", "clang"), ("CLANGXX", "clang++"), ("LLVM_OPT", "opt"), ("LLVM_LLC", "llc"),
                                                    ("LLVM_AS", "llvm-as"), ("LLVM_LINK", "llvm-link"), ("LLVM_LLI", "lli"))] +
            ["-DENABLE_%s=OFF" % x for x in ("ICD", "HWLOC", "LOADABLE_DRIVERS", "TESTS", "EXAMPLES", "POCLCC", "CONFORMANCE")] +
            ["-DENABLE_LLVM=ON", "-DSTATIC_LLVM=ON", "-DKERNELLIB_HOST_CPU_VARIANTS=" + CPU[arch],
             "-DCMAKE_EXE_LINKER_FLAGS=-static -Wl,--start-group", "-DCMAKE_SHARED_LINKER_FLAGS=-static -Wl,--start-group"], cwd=bd)
    cmd = run(["ninja", "-C", bd, "-t", "commands", "lib/CL/OpenCL.dll"]).strip().split("\n")[-1].split()
    objs = [a for a in cmd if a.endswith(".obj")]
    libs = [a for a in cmd if a.endswith(".a") and "out-implib" not in a and not a.endswith(".dll.a")]
    host = os.path.join("lib", "kernel", "host")
    want = ["kernel_host_" + CPU[arch], "kernel_host_freestanding"]
    run(["ninja", "-C", bd, "-j", os.environ.get("GW_JOBS", "2")] + objs + want)
    # the files that go inside
    data = [("KERNEL.BC", glob.glob(os.path.join(bd, host, "kernel-*.bc"))[0]), ("MEMORY.OBJ", os.path.join(bd, host, "libmemory.obj"))]
    # what the compiler calls: 64-bit numbers and big stacks (libgcc), mathematics (MinGW and GWKMATH.C), one object
    k = os.path.join(gen, "chkstk.obj")
    names = ["___chkstk_ms", "___divdi3", "___moddi3", "___udivdi3", "___umoddi3", "___fixunsdfdi", "___fixunssfdi", "___fixdfdi", "___fixsfdi",
             "___floatdidf", "___floatdisf", "___floatundidf", "___floatundisf"] if x86 else ["___chkstk_ms", "__udivti3", "__umodti3", "__divti3", "__modti3"]
    names += [("_" if x86 else "") + n + f for n in MATHS for f in ("", "f")]
    m = os.path.join(gen, "gwkmath.o")
    run([t + "-gcc", "-O2", "-w", "-fno-builtin", "-c", "-x", "c"] + (["-march=pentium4"] if x86 else []) + [os.path.join(HERE, "GWKMATH.C"), "-o", m])
    run([t + "-ld", "-r", "-o", k] + [a for n in names for a in ("-u", n)] +
        [m] + [run([t + "-gcc"] + a).strip() for a in (["-print-file-name=libmingwex.a"], ["-print-libgcc-file-name"])])
    left = re.findall(r"^\s+U (\S+)", run([t + "-nm", k]), re.M)
    if left:
        sys.exit("kernels would need " + " ".join(left))
    run([t + "-strip", "--strip-unneeded", k], ok=(0, 1))
    data.append(("CHKSTK.OBJ", k))
    h = os.path.join(gen, "ocl.h")
    open(h, "w").write(one_header([os.path.join(src, "include"), glob.glob(os.path.join(llvm, "lib", "clang", "*", "include"))[0]]))
    data.append(("OCL.H", h))
    s = os.path.join(gen, "data.s")
    u = "_" if x86 else ""
    with open(s, "w") as f:
        f.write(".section .rdata\n.globl %sgw_ocl_data\n.balign 8\n%sgw_ocl_data:\n" % (u, u))
        for i, (n, p) in enumerate(data):
            f.write('.asciz "%s"\n.balign 16\n.long %d\n.long 0\n.balign 16\n.incbin "%s"\n.balign 16\n' % (n, os.path.getsize(p), p))
        f.write(".long 0\n.long 0\n")
        crc = 0
        for o in [os.path.join(bd, o) for o in objs] + [p for _, p in data]:
            crc = zlib.crc32(open(o, "rb").read(), crc)
        f.write('.globl %sgw_ocl_id\n%sgw_ocl_id:\n.asciz "%08X"\n' % (u, u, crc))
    c = os.path.join(gen, "targets.c")
    with open(c, "w") as f:
        for x in OTHERS:
            for y in ("TargetInfo", "Target", "TargetMC", "AsmPrinter", "AsmParser", "Disassembler"):
                f.write("void LLVMInitialize%s%s(void) { }\n" % (x, y))
    own = []
    for f, flags in ((s, []), (c, []), (os.path.join(HERE, "GWOCL.C"), ["-x", "c", "-I" + MESA]), (os.path.join(HERE, "GWOCLFS.C"), ["-x", "c"] + os.environ.get("GW_DEFS", "").split()),
                     (os.path.join(HERE, "..", "WINED3D", "GWCOMPDD.C"), ["-x", "c"]), (os.path.join(MESA, "GWONCE.CPP"), ["-x", "c++"]),
                     (os.path.join(HERE, "GWOCLVER.CPP"), ["-x", "c++", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-I" + os.path.join(llvm, "include")])) + \
            (((os.path.join(HERE, "..", "USER", "GWCOMPAT", "GWCRT.C"), ["-x", "c"]),) if x86 else ()):
        o = os.path.join(gen, os.path.basename(f).split(".")[0].lower() + ".o")
        run([t + ("-g++-posix" if f.endswith("CPP") else "-gcc-posix"), "-O2", "-w", "-c"] + (["-march=i586"] if x86 and flags else []) + flags + [f, "-o", o])
        own.append(o)
    names = {}
    for o in objs:
        if "/CL/" in "/" + o:
            for n in re.findall(r" T (_?cl[A-Z]\w*(?:@\d+)?)$", run([t + "-nm", os.path.join(bd, o)]), re.M):
                n = n[1:] if x86 else n
                names[n.split("@")[0]] = n
    d = os.path.join(gen, "opencl.def")
    with open(d, "w") as f:
        f.write("LIBRARY OPENCL.DLL\nEXPORTS\n" + "".join("    %s%s\n" % (n, " = " + names[n] if x86 else "") for n in sorted(names)))
    dll = os.path.join(out, "OPENCL.DLL")
    run([t + "-g++-posix", "-static", "-shared", "-s", "-o", dll, d] + own +
        ["-Wl,-e," + ("_gw_entry@12" if x86 else "gw_entry"), "-Wl,--allow-multiple-definition", "-Wl,--gc-sections", "-Wl,-Map," + os.path.join(gen, "opencl.map"), "-Wl,--start-group"] +
        [os.path.join(bd, o) for o in objs] + libs + ["-L" + gen, "-L" + os.path.join(llvm, "lib")] +
        ["-l" + x for x in ("ntdll", "z", "psapi", "shell32", "ole32", "uuid", "advapi32", "version", "gdi32", "user32")] +
        ["-Wl,--end-group", "-Wl,--no-insert-timestamp"])
    if x86:
        load("mesabuild", os.path.join(MESA, "BUILD.PY")).crtdll(dll, t + "-gcc")
    print("built", dll, os.path.getsize(dll), "%d functions" % len(names))


main()
