#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/GLES/BUILD.PY - OpenGL ES 1.0 to 3.2 and EGL 1.5 for every Windows,
# x86 and x64:
#   LIBEGL.DLL    (libEGL.dll)        EGL on wgl: GWEGL.C
#   LIBGLES1.DLL  (libGLESv1_CM.dll)  OpenGL ES 1.0 and 1.1
#   LIBGLES2.DLL  (libGLESv2.dll)     OpenGL ES 2.0 to 3.2
# The two GLES DLLs are one jump for each function, to OPENGL32.DLL's or the
# driver's own of the same name, and GWGLES.C, which has what a driver without
# OpenGL ES (OpenGL 2.1) lacks: fixed point numbers, the float forms, shaders in
# the ES language. The jumps are made here from Khronos' headers.
#
# Usage: python3 src/COMMON/GLES/BUILD.PY <mesa-tree> <out-dir>
#   <mesa-tree>: for include/GLES*, include/EGL
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ARCH = {"i386": ("i686-w64-mingw32", ["-march=i486", "-mtune=i686", "-mno-stack-arg-probe", "-Wl,--major-subsystem-version,3",
                                      "-Wl,--minor-subsystem-version,10", "-Wl,--major-os-version,1", "-Wl,--minor-os-version,0"]),
        "amd64": ("x86_64-w64-mingw32", ["-Wl,--major-subsystem-version,5", "-Wl,--minor-subsystem-version,2", "-Wl,--major-os-version,5"])}
EIGHT = ("GLint64", "GLuint64", "GLdouble", "GLclampd")


def prototypes(path, mark):
    """(name, bytes of arguments, returns something) of every function of a header"""
    s = re.sub(r"/\*.*?\*/", "", open(path).read(), flags=re.S)
    out = []
    for ret, name, args in re.findall(mark + r"\s+([\w\s\*]+?)\s*GL_APIENTRY\s+(gl\w+)\s*\(([^)]*)\)", s):
        n = 0
        for a in args.split(","):
            a = a.strip()
            if a in ("", "void"):
                continue
            n += 8 if "*" not in a and any(re.search(r"\b%s\b" % t, a) for t in EIGHT) else 4
        out.append((name, n, ret.strip() != "void"))
    return out


def stubs(funcs, x86, own):
    """the assembler part: a jump and a first-time entry for each function"""
    a = [".text"]
    for i, (n, size, _) in enumerate(funcs):
        s = "_%s@%d" % (n, size) if x86 else n
        a.append(".globl %s" % s)
        a.append("%s: jmp *%s" % (s, "_gw_gl+%d" % (i * 4) if x86 else "gw_gl+%d(%%rip)" % (i * 8)))
    for i, _ in enumerate(funcs):
        a.append("1: pushl $%d\n jmp gw_first" % i if x86 else "1: movl $%d,%%eax\n jmp gw_first" % i)
        a.append(".data\n .%s 1b\n.text" % ("long" if x86 else "quad"))
    if x86:
        a.append("gw_first: call _gw_find@4\n jmp *%eax")
        # nothing there: 0, and the arguments off the stack
        for n in sorted(set(f[1] for f in funcs)):
            a.append("gw_none%d: xorl %%eax,%%eax\n xorl %%edx,%%edx\n ret $%d" % (n, n))
    else:
        a.append("gw_first: subq $0x88,%rsp\n movq %rcx,0x20(%rsp)\n movq %rdx,0x28(%rsp)\n movq %r8,0x30(%rsp)\n movq %r9,0x38(%rsp)\n"
                 " movups %xmm0,0x40(%rsp)\n movups %xmm1,0x50(%rsp)\n movups %xmm2,0x60(%rsp)\n movups %xmm3,0x70(%rsp)\n"
                 " movl %eax,%ecx\n call gw_find\n"
                 " movq 0x20(%rsp),%rcx\n movq 0x28(%rsp),%rdx\n movq 0x30(%rsp),%r8\n movq 0x38(%rsp),%r9\n"
                 " movups 0x40(%rsp),%xmm0\n movups 0x50(%rsp),%xmm1\n movups 0x60(%rsp),%xmm2\n movups 0x70(%rsp),%xmm3\n"
                 " addq $0x88,%rsp\n jmp *%rax\ngw_none0: xorl %eax,%eax\n ret")
    head = ".data\n.balign 8\n.globl %s\n%s:\n" % (("_gw_gl",) * 2 if x86 else ("gw_gl",) * 2)
    a.append(".section .rdata\n.balign 8\n.globl %s\n%s:" % (("_gw_none",) * 2 if x86 else ("gw_none",) * 2))
    for _, size, _r in funcs:
        a.append(" .%s gw_none%d" % (("long", size) if x86 else ("quad", 0)))
    a.append(".globl %s\n%s:" % (("_gw_own",) * 2 if x86 else ("gw_own",) * 2))
    for n, size, _r in funcs:
        a.append(" .%s %s" % ("long" if x86 else "quad", ("_es_%s@%d" % (n[2:], size) if x86 else "es_" + n[2:]) if n in own else "0"))
    a.append(".globl %s\n%s:" % (("_gw_names",) * 2 if x86 else ("gw_names",) * 2))
    a.append(' .asciz "' + "\\0".join(f[0] for f in funcs) + '\\0"')
    return head + "\n".join(a) + "\n"


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode or r.stderr:
        sys.stdout.write(r.stdout + r.stderr)
    if r.returncode:
        sys.exit("command failed: " + " ".join(cmd[:4]))


def main():
    inc, out = os.path.join(os.path.abspath(sys.argv[1]), "include"), os.path.abspath(sys.argv[2])
    src = open(os.path.join(HERE, "GWGLES.C")).read()
    es1 = prototypes(os.path.join(inc, "GLES", "gl.h"), "GL_API")
    es2 = prototypes(os.path.join(inc, "GLES3", "gl32.h"), "GL_APICALL")
    egl = re.findall(r"^EGLAPI.*?EGLAPIENTRY\s+(egl\w+)", open(os.path.join(inc, "EGL", "egl.h")).read(), re.M)
    for a, (triple, flags) in ARCH.items():
        x86 = a == "i386"
        d = os.path.join(out, a)
        os.makedirs(d, exist_ok=True)
        base = [triple + "-gcc", "-std=gnu99", "-Os", "-Wall", "-Wno-unused-function", "-Wno-cast-function-type", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                "-fno-asynchronous-unwind-tables", "-shared", "-nostdlib", "-nostartfiles", "-Wl,--subsystem,windows", "-Wl,--disable-dynamicbase",
                "-Wl,--disable-nxcompat", "-Wl,--no-insert-timestamp", "-Wl,--enable-stdcall-fixup", "-s", "-I" + inc] + flags
        for name, funcs, es in (("LIBGLES1.DLL", es1, 1), ("LIBGLES2.DLL", es2, 2)):
            block = re.search(r"#if GW_ES == %d\n(.*?)\n#endif /\* %d \*/" % (es, es), src, re.S).group(1)
            both = src.split("/* ---- both ---- */")[1].split("/* ---- end ---- */")[0]
            own = set("gl" + x for x in re.findall(r"\bES\(\s*[\w \*]+,\s*(\w+)", block + both))
            own &= set(f[0] for f in funcs)
            s, df = os.path.join(d, name[:-4] + ".s"), os.path.join(d, name[:-4] + ".def")
            open(s, "w").write(stubs(funcs, x86, own))
            with open(df, "w") as f:
                f.write("LIBRARY %s\nEXPORTS\n" % {1: "libGLESv1_CM.dll", 2: "libGLESv2.dll"}[es])
                for n, size, _ in funcs:
                    f.write("    %s = %s\n" % (n, "%s@%d" % (n, size) if x86 else n))
            dll = os.path.join(d, name)
            run(base + ["-DGW_ES=%d" % es, "-DGW_FUNCS=%d" % len(funcs), "-Wl,-e," + ("_GwEntry@12" if x86 else "GwEntry"), "-o", dll, df, s,
                        "-x", "c", os.path.join(HERE, "GWGLES.C"), "-x", "none", "-lkernel32", "-lgcc"])
            print("%s: %d bytes, %d functions, %d of its own" % (dll, os.path.getsize(dll), len(funcs), len(own)))
        df = os.path.join(d, "LIBEGL.def")
        with open(df, "w") as f:
            f.write("LIBRARY libEGL.dll\nEXPORTS\n" + "".join("    %s\n" % n for n in egl) + "    GwEglNative\n")
        dll = os.path.join(d, "LIBEGL.DLL")
        run(base + ["-Wl,-e," + ("_GwEntry@12" if x86 else "GwEntry"), "-o", dll, df, "-x", "c", os.path.join(HERE, "GWEGL.C"), "-x", "none",
                    "-lkernel32", "-luser32", "-lgdi32", "-lgcc"])
        print("%s: %d bytes, %d functions" % (dll, os.path.getsize(dll), len(egl)))


main()
