#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/WINED3D/BUILD.PY - DirectDraw 1 to 7 with Direct3D 1 to 7, the
# shader compiler and Direct3D 10's effects, from Wine's sources (LGPL-2.1-or-later),
# for Windows versions that have none of their own:
#
#   GWINED3D.DLL        Wine's wined3d: Direct3D 1 to 9 on OpenGL (GPUWIN's or WINVBE's),
#                       with the shader translator vkd3d-shader
#   DDRAW.DLL           DirectDraw 1 to 7, Direct3D 1 to 7 on it
#   D3D8.DLL            Direct3D 8 on it
#   GWD3D9W.DLL         Direct3D 9 on it, for processors without SSE2
#   D3DCOMPILER_47.DLL  HLSL to DXBC and Direct3D 9's shader code (vkd3d-shader)
#   D3D10.DLL           what programs of Direct3D 10 call: the device (DXVK's
#   D3D10_1.DLL         D3D10CORE.DLL), effects, state blocks, reflection
#
#   1. a copy of the source folders in <work>, with this script's changes
#   2. GWWINE.H in front of every file; bison and flex for the two parsers
#   3. GWCOMPDX.C (functions older Windows versions do not have) and, 32 bit,
#      GWCRT.C (CRTDLL.DLL as the C runtime) linked in
#
#   4. 32 bit: every DLL but the ones for Direct3D 10 runs on any processor from
#      the 486 on; MinGW's own library asks for a Pentium Pro, so the parts of
#      it that end up in the DLLs are compiled here (CRT486)
#
# Usage: python3 src/COMMON/WINED3D/BUILD.PY <wine-tree> <work-dir> <i386|amd64>
#   <wine-tree>: Wine 10.0. GW_JOBS: number of compilers at a time; GW_WINEDEBUG=1: more messages;
#   GW_MINGW: mingw-w64's source tree of the version that is installed (32 bit)
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import glob
import importlib.machinery
import importlib.util
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
TRIPLE = {"i386": "i686-w64-mingw32", "amd64": "x86_64-w64-mingw32"}
CRT486 = ["gdtoa/%s.c" % x for x in ("arithchk", "dmisc", "dtoa", "g__fmt", "gdtoa", "gethex", "gmisc", "hd_init", "hexnan",
                                     "misc", "qnan", "smisc", "strtodg", "strtodnrp", "strtof", "strtopx", "sum", "ulp")
          if x not in ("arithchk", "qnan")] + ["stdio/mingw_pformat.c", "stdio/mingw_vsnprintf.c", "misc/mbrtowc.c",
          "misc/wcrtomb.c", "crt/pseudo-reloc.c", "crt/pesect.c", "stdio/mingw_vfscanf.c", "math/x86/pow.c", "math/powi.c", "math/x86/ldexp.c",
          "math/fmax.c", "math/fmaxf.c", "math/fmin.c", "math/fminf.c", "math/x86/exp.c", "math/sqrt.c", "math/sqrtf.c"]
NEWER = re.compile(r"\s(f?cmov|fu?comi|movap|movup|xorp|pxor|movd|movq|sfence|lfence|mfence|pause|cpuid)")
SPARE = ("    if (lock->DebugInfo != (RTL_CRITICAL_SECTION_DEBUG *)-1)\n        lock->DebugInfo->Spare[0] = (DWORD_PTR)name;\n",
         "    if (lock->DebugInfo != (RTL_CRITICAL_SECTION_DEBUG *)-1)\n        lock->DebugInfo->Spare[0] = 0;\n")
# (file, old, new)
EDITS = [
    # a name for debuggers in a field only Wine's headers show
    ("dlls/wined3d/wined3d_private.h", SPARE[0], ""),
    ("dlls/wined3d/wined3d_private.h", SPARE[1], ""),
    ("dlls/wined3d/wined3d_private.h", "    InitializeCriticalSectionEx(lock, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);\n",
     "    InitializeCriticalSection(lock);\n"),
    # the command stream thread needs the loader lock's state and NT 10's thread
    # alerts: drawing is done in the program's thread
    ("dlls/wined3d/wined3d_main.c", ".cs_multithreaded = WINED3D_CSMT_ENABLE,", ".cs_multithreaded = 0,"),
    ("dlls/wined3d/cs.c", "            && !RtlIsCriticalSectionLockedByThread(NtCurrentTeb()->Peb->LoaderLock))\n", "            && 0)\n"),
    # device contexts of surfaces before Vista: GWCOMPDD.C
    ("dlls/wined3d/texture.c", "        desc.pMemory = data.addr;\n",
     "        extern void *gw_dib_adopt(void *mem, UINT format, UINT width, UINT height, UINT pitch);\n"
     "        void *dib = data.addr == texture->resource.heap_memory && sub_resource_idx == 0 && texture->level_count == 1\n"
     "                && texture->layer_count == 1 ? gw_dib_adopt(data.addr, format->ddi_format,\n"
     "                texture->resource.width, texture->resource.height, row_pitch) : NULL;\n\n"
     "        if (dib)\n        {\n            free(texture->resource.heap_pointer);\n            texture->resource.heap_pointer = NULL;\n"
     "            texture->resource.heap_memory = data.addr = dib;\n        }\n        desc.pMemory = data.addr;\n"),
    ("dlls/wined3d/resource.c", "        return;\n    resource->heap_memory = NULL;\n",
     "        return;\n    {\n        extern int gw_dib_free(void *mem);\n\n        gw_dib_free(resource->heap_memory);\n    }\n"
     "    resource->heap_memory = NULL;\n"),
    # Microsoft's OpenGL 1.1 will not do (the functions it lacks would be called)
    ("dlls/wined3d/adapter_gl.c", "    gl_version = wined3d_parse_gl_version(gl_version_str);\n",
     "    gl_version = wined3d_parse_gl_version(gl_version_str);\n    if (gl_version < MAKEDWORD_VERSION(2, 0))\n        return FALSE;\n"),
    # without OpenGL pictures go from the surface's memory to the window
    ("dlls/wined3d/swapchain.c", "    if (swapchain->palette)\n        wined3d_palette_apply_to_dc(swapchain->palette, front->dc);\n\n    if (swapchain->front_buffer->resource.map_count)",
     "    if (swapchain->palette && front->dc)\n        wined3d_palette_apply_to_dc(swapchain->palette, front->dc);\n\n    if (swapchain->front_buffer->resource.map_count)"),
    ("dlls/wined3d/swapchain.c", "    BitBlt(dst_dc, draw_rect.left - offset.x, draw_rect.top - offset.y,\n"
     "            draw_rect.right - draw_rect.left, draw_rect.bottom - draw_rect.top,\n"
     "            src_dc, draw_rect.left, draw_rect.top, SRCCOPY);\n",
     "    {\n        extern int gw_dib_show(HDC dc, const RECT *to, const void *mem, UINT format, UINT width, UINT height, UINT pitch,\n"
     "                const RECT *from, const RGBQUAD *pal);\n        unsigned int row_pitch, slice_pitch;\n        RECT to = draw_rect;\n\n"
     "        wined3d_texture_get_pitch(swapchain->front_buffer, 0, &row_pitch, &slice_pitch);\n"
     "        OffsetRect(&to, -offset.x, -offset.y);\n        GdiFlush();\n"
     "        gw_dib_show(dst_dc, &to, swapchain->front_buffer->resource.heap_memory, swapchain->front_buffer->resource.format->ddi_format,\n"
     "                swapchain->front_buffer->resource.width, swapchain->front_buffer->resource.height, row_pitch, &draw_rect,\n"
     "                swapchain->palette ? swapchain->palette->colors : NULL);\n    }\n"),
    # the card that is there
    ("dlls/wined3d/adapter_gl.c", "    TRACE(\"Reporting (fake) driver version 0x%08x-0x%08x.\\n\",\n",
     "    {\n        extern void gw_adapter(char *name, int size, UINT *vendor, UINT *device, const char *renderer);\n"
     "        extern UINT gw_texture_memory(void);\n"
     "        const char *renderer = (const char *)gl_info->gl_ops.gl.p_glGetString(GL_RENDERER);\n"
     "        UINT vendor = driver_info->vendor, device = driver_info->device;\n\n"
     "        gw_adapter(driver_info->description, sizeof(driver_info->description), &vendor, &device, renderer);\n"
     "        driver_info->vendor = vendor;\n        driver_info->device = device;\n        driver_info->name = \"gwined3d.dll\";\n"
     "        if (renderer && strstr(renderer, \"llvmpipe\"))\n"
     "            driver_info->vram_bytes = (UINT64)gw_texture_memory() << 20;\n    }\n"
     "    TRACE(\"Reporting (fake) driver version 0x%08x-0x%08x.\\n\",\n"),
    # Windows 95 looks for a window class in the program unless it is told where
    ("dlls/wined3d/adapter_gl.c", "WS_OVERLAPPEDWINDOW, 10, 10, 10, 10, NULL, NULL, NULL, NULL);",
     "WS_OVERLAPPEDWINDOW, 10, 10, 10, 10, NULL, NULL, GetModuleHandleA(\"GWINED3D.DLL\"), NULL);"),
    ("dlls/wined3d/device.c", "WS_OVERLAPPEDWINDOW, 10, 10, 10, 10, NULL, NULL, NULL, NULL)))",
     "WS_OVERLAPPEDWINDOW, 10, 10, 10, 10, NULL, NULL, GetModuleHandleA(\"GWINED3D.DLL\"), NULL)))"),
    ("dlls/ddraw/ddraw.c", "WS_DISABLED, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),\n                NULL, NULL, NULL, NULL);",
     "WS_DISABLED, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),\n                NULL, NULL, GetModuleHandleA(\"DDRAW.DLL\"), NULL);"),
    ("dlls/ddraw/ddraw.c", "WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),\n                    NULL, NULL, NULL, NULL);",
     "WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),\n                    NULL, NULL, GetModuleHandleA(\"DDRAW.DLL\"), NULL);"),
    # a renderer of the processor's is taken for the card nearest to it, but has none of its faults
    ("dlls/wined3d/adapter_gl.c", "    return card_vendor == HW_VENDOR_NVIDIA\n            && (device == CARD_NVIDIA_GEFORCEFX_5200",
     "    return card_vendor == HW_VENDOR_NVIDIA && gl_vendor == GL_VENDOR_NVIDIA\n            && (device == CARD_NVIDIA_GEFORCEFX_5200"),
    # OpenGL is loaded when it is needed (GWWINED.C), and may be missing
    ("dlls/wined3d/adapter_gl.c", 'HMODULE mod_gl = GetModuleHandleA("opengl32.dll");',
     'extern HMODULE gw_opengl(void);\n        HMODULE mod_gl = gw_opengl();\n\n        if (!mod_gl)\n            return FALSE;'),
    # settings under this project's name
    ("dlls/wined3d/wined3d_main.c", '"Software\\\\Wine\\\\Direct3D"', '"Software\\\\RDC\\\\Direct3D"'),
    ("dlls/wined3d/wined3d_main.c", '"Software\\\\Wine\\\\AppDefaults"', '"Software\\\\RDC\\\\Direct3D\\\\AppDefaults"'),
]
# Direct3D 10: every kind of device is the display's
for _f in ("dlls/d3d10/d3d10_main.c", "dlls/d3d10_1/d3d10_1_main.c"):
    EDITS += [(_f, "            case D3D10_DRIVER_TYPE_NULL:\n                FIXME(", "            case 100:\n                FIXME("),
              (_f, "            case D3D10_DRIVER_TYPE_REFERENCE:\n            {", "            case 101:\n            {"),
              (_f, "            case D3D10_DRIVER_TYPE_WARP:\n                FIXME(\"WARP driver not implemented, falling back to hardware.\\n\");",
               "            case D3D10_DRIVER_TYPE_NULL: case D3D10_DRIVER_TYPE_REFERENCE: case D3D10_DRIVER_TYPE_WARP:")]


def load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    mod = importlib.util.module_from_spec(importlib.util.spec_from_loader(name, loader))
    loader.exec_module(mod)
    return mod


def run(cmd, cwd=None):
    r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit("command failed: %s\n%s" % (" ".join(cmd[:3] + cmd[-3:]), r.stdout[-200000:]))
    return r.stdout


SIZE = {"long": 4, "ptr": 4, "str": 4, "wstr": 4, "float": 4, "double": 8, "int64": 8}


def exports(spec, name, path, x86, forward=None):
    """a .def of what a Wine .spec really has; <forward>: the DLL that has what the .spec sends on"""
    out = ["LIBRARY %s" % name, "EXPORTS"]
    for line in open(spec):
        m = re.match(r"@ (stdcall|cdecl) (?:-\w+ )*(\w+)\(([^)]*)\)(?:\s+(\S+))?", line)
        if m and (m.group(2)[:6] != "vkd3d_" or m.group(2)[:13] == "vkd3d_shader_"):   # Direct3D 12 is vkd3d-proton's
            n = sum(SIZE[a] for a in m.group(3).split())
            target = (m.group(4) or m.group(2)).split(".")[-1]
            if forward and m.group(4):
                out.append("    %s = %s.%s" % (m.group(2), forward, target))
                continue
            sym = "%s@%d" % (target, n) if x86 and m.group(1) == "stdcall" else target
            out.append("    %s%s" % (m.group(2), " = " + sym if sym != m.group(2) else ""))
    with open(path, "w") as f:
        f.write("\n".join(out) + "\n")


def crt486(tree, obj, more=()):
    """libcrt486.a: the parts of mingw-w64 that end up in the DLLs, for a 486"""
    if not tree:
        sys.exit("set GW_MINGW (mingw-w64's source tree)")
    t = TRIPLE["i386"]
    crt = os.path.join(tree, "mingw-w64-crt")
    parts = []
    for f in CRT486 + list(more):
        o = os.path.join(obj, "crt_" + os.path.basename(f).rsplit(".", 1)[0] + ".o")
        if not os.path.exists(o):
            run([t + "-gcc", "-O2", "-w", "-c", "-march=i486", "-mtune=generic", "-ffunction-sections", "-D_CRTBLD", "-D__LIBMSVCRT__",
                 "-D_WIN32_WINNT=0x0400", "-I" + os.path.join(crt, "include"), "-I" + os.path.join(crt, "gdtoa"), "-I" + os.path.join(crt, "math"),
                 os.path.join(crt, f), "-o", o])
        parts.append(o)
    a = os.path.join(obj, "libcrt486.a")
    if os.path.exists(a):
        os.remove(a)
    run([t + "-ar", "rcs", a] + parts)
    return a


def check486(dll, t, pe_map=None, fine=()):
    """instructions a 486 does not have, but for the object files named in <fine>"""
    bad = []
    parts = []
    if pe_map:
        base = int(re.search(r"ImageBase\s+([0-9a-f]+)", run([t + "-objdump", "-p", dll])).group(1), 16)
        text = open(pe_map).read()
        base0 = re.search(r"0x([0-9a-f]+)\s+__image_base__", text)
        base0 = int(base0.group(1), 16) if base0 else base
        for m in re.finditer(r"(?m)^ \.text\S*\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (\S+)", text):
            a, n = int(m.group(1), 16) - base0 + base, int(m.group(2), 16)
            if n:
                parts.append((a, a + n, m.group(3)))
    for x in run([t + "-objdump", "-d", dll]).split("\n"):
        if NEWER.search(x):
            where = ""
            if parts:
                a = int(x.split(":")[0], 16)
                where = next((os.path.basename(p[2]) for p in parts if p[0] <= a < p[1]), "?")
                if any(y in where for y in fine):
                    continue
            bad.append((where, x))
    if bad:
        print("%s: %d instructions a 486 does not have: %s %s" % (os.path.basename(dll), len(bad), bad[0][1], sorted(set(b[0] for b in bad))))


def main():
    tree, work = (os.path.abspath(a) for a in sys.argv[1:3])
    arch = sys.argv[3]
    x86, t = arch == "i386", TRIPLE[arch]
    cc = t + "-gcc"
    src, obj, gen, out = (os.path.join(work, d) for d in ("src", "obj", "gen", "bin"))
    for d in ("dlls/ddraw", "dlls/d3d8", "dlls/d3d9", "dlls/wined3d", "dlls/d3d10", "dlls/d3d10_1", "dlls/d3dcompiler_43", "libs/vkd3d"):
        if not os.path.isdir(os.path.join(src, d)):
            shutil.copytree(os.path.join(tree, d), os.path.join(src, d), ignore=shutil.ignore_patterns("tests"))
    for f, old, new in EDITS:
        p = os.path.join(src, f)
        s = open(p, encoding="utf-8").read()
        if new and new in s:
            continue
        if old in s:
            open(p, "w", encoding="utf-8").write(s.replace(old, new, 1))
        elif new:
            sys.exit("BUILD.PY: %s changed, no %r" % (f, old))
    # constants of the fixed functions, one by one: Mesa 7.8's shader compiler (GL21) cannot find those in structures
    p = os.path.join(src, "dlls/wined3d/glsl_shader.c")
    s = open(p, encoding="utf-8").read()

    def plain(m):
        name, array = re.search(r"\} (ffp_\w+)(\[%u\])?;", m.group(0)).groups()
        name += "s" if array else ""            # "ffp_light_ambient" is there already
        return re.sub(r'"\s*(\w+) (\w+);\\n"\)', lambda d: '"uniform %s %s_%s%s;\\n"%s)' % (
            d.group(1), name, d.group(2), array or "", ", WINED3D_MAX_ACTIVE_LIGHTS" if array else ""),
            "\n".join(m.group(0).split("\n")[1:-2])) + "\n"
    s = re.sub(r'(?m)^ *shader_addline\(buffer, "uniform struct\\n\{\\n"\);\n(?: *shader_addline\(buffer, "[^{}]*"\);\n)+'
               r' *shader_addline\(buffer, "\} ffp_[^\n]*\);\n', plain, s)
    s = re.sub(r"\b(ffp_(?:material|point|fog))\.(\w+)", r"\1_\2", s)
    s = re.sub(r"\bffp_light\[%u\]\.(\w+)", r"ffp_lights_\1[%u]", s)
    s = s.replace('"uniform struct\\n{\\n");\n        shader_addline(buffer, "    vec4 low, high;\\n");\n        shader_addline(buffer, "} colour_key;\\n");',
                  '"uniform vec4 colour_key_low, colour_key_high;\\n");')
    s = re.sub(r"\bcolour_key\.(low|high)\b", r"colour_key_\1", s)
    open(p, "w", encoding="utf-8").write(s)
    # locks ready made for Wine's own loader: made when the DLL loads
    for f in ("dlls/wined3d/wined3d_main.c", "dlls/d3dcompiler_43/compiler.c"):
        p = os.path.join(src, f)
        s = open(p, encoding="utf-8").read()
        names = []
        s = re.sub(r"((?:static )?CRITICAL_SECTION (\w+);\n)static CRITICAL_SECTION_DEBUG \2_debug =\n\{.*?\n\};\n"
                   r"(?:static )?CRITICAL_SECTION \2 = \{[^}]*\};\n", lambda m: names.append(m.group(2)) or m.group(1), s, flags=re.S)
        if names:
            s += "\nstatic void __attribute__((constructor)) gw_locks(void)\n{\n%s}\n" % "".join(
                "    InitializeCriticalSection(&%s);\n" % x for x in names)
            open(p, "w", encoding="utf-8").write(s)
    # of Wine's headers only those MinGW does not have
    inc = os.path.join(gen, "inc")
    for h in ("wine/debug.h", "wine/list.h", "wine/rbtree.h", "wine/wined3d.h", "wine/wgl.h", "wine/wgl_driver.h",
              "wine/vulkan.h", "wine/gdi_driver.h", "ddk/d3dkmthk.h", "d3dukmdt.h", "d3dkmdt.h", "d3dx9shader.h", "d3dx9math.h", "d3dx9math.inl", "d3dx9.h",
              "d3d11shader.h", "d3dcompiler.h", "d3d10_1shader.h", "d3d10misc.h"):
        s = os.path.join(tree, "include", h)
        if os.path.exists(s):
            os.makedirs(os.path.dirname(os.path.join(inc, h)), exist_ok=True)
            shutil.copy(s, os.path.join(inc, h))
    with open(os.path.join(inc, "wine", "exception.h"), "w") as f:
        f.write("/* memory a program gave may not be there: no handler, as with Windows' own DLLs */\n"
                "#define __TRY if (1) do {\n#define __EXCEPT_PAGE_FAULT } while (0); else do {\n#define __ENDTRY } while (0);\n")
    v = os.path.join(src, "libs", "vkd3d")
    for y, prefix in ((os.path.join(v, "libs/vkd3d-shader/hlsl.y"), "hlsl"), (os.path.join(v, "libs/vkd3d-shader/preproc.y"), "preproc"),
                      (os.path.join(src, "dlls/d3dcompiler_43/asmshader.y"), "asmshader")):
        run(["bison", "-Wno-yacc", "-d", "-o", os.path.join(gen, prefix + ".tab.c"), y])
        run(["flex", "-o", os.path.join(gen, prefix + ".yy.c"), y[:-1] + "l"])
        shutil.copy(os.path.join(gen, prefix + ".tab.h"), os.path.join(inc, prefix + ".tab.h"))
    vinc = ["-I" + os.path.join(v, "include"), "-I" + os.path.join(v, "include", "private"), "-I" + v]
    base = [cc, "-c", "-O2", "-w", "-std=gnu11", "-fno-strict-aliasing", "-D__WINESRC__", "-DWINE_NO_LONG_TYPES"] + (["-DGW_WINEDEBUG"] if os.environ.get("GW_WINEDEBUG") else []) + [
            "-include", os.path.join(HERE, "GWWINE.H"), "-I" + inc] + \
           (["-march=i486", "-mtune=generic", "-mincoming-stack-boundary=2"] if x86 else [])
    dv, d47 = os.path.join(v, "libs", "vkd3d-shader"), os.path.join(src, "dlls", "d3dcompiler_43")
    shader = [f for f in glob.glob(dv + "/*.c")] + glob.glob(os.path.join(v, "libs", "vkd3d-common", "*.c")) + \
             [os.path.join(gen, x) for x in ("hlsl.tab.c", "hlsl.yy.c", "preproc.tab.c", "preproc.yy.c")]
    asm = [os.path.join(gen, x) for x in ("asmshader.tab.c", "asmshader.yy.c")]
    sets = {
        "shader": (shader, ["-DWINE_NO_NAMELESS_EXTENSION", "-DLIBVKD3D_SHADER_SOURCE", "-D__D3DX9MATH_INL__", "-I" + dv] + vinc),
        "wined3d": (glob.glob(src + "/dlls/wined3d/*.c"), ["-I" + os.path.join(src, "dlls/wined3d")] + vinc),
        "ddraw": (glob.glob(src + "/dlls/ddraw/*.c"), ["-I" + os.path.join(src, "dlls/ddraw")]),
        "comp": (glob.glob(d47 + "/*.c") + asm, ["-DD3D_COMPILER_VERSION=47", "-I" + d47] + vinc),
        "d3d10": (glob.glob(src + "/dlls/d3d10/*.c") + [os.path.join(d47, x) for x in ("blob.c", "compiler.c", "reflection.c", "utils.c")],
                  ["-DD3D_COMPILER_VERSION=0", "-DD3DCompileFromMemory=D3DCompile", "-DD3DDisassembleCode=D3DDisassemble",
                   "-I" + os.path.join(src, "dlls/d3d10"), "-I" + d47] + vinc),
    }
    for d in ("d3d8", "d3d9", "d3d10_1"):
        sets[d] = (glob.glob(src + "/dlls/%s/*.c" % d), ["-I" + os.path.join(src, "dlls", d)])
    jobs, objs = [], {}
    for name, (files, flags) in sets.items():
        d = os.path.join(obj, name)
        os.makedirs(d, exist_ok=True)
        objs[name] = []
        for f in sorted(files):
            o = os.path.join(d, os.path.basename(f)[:-2] + ".o")
            objs[name].append(o)
            if not os.path.exists(o) or os.path.getmtime(o) < max(os.path.getmtime(f), os.path.getmtime(os.path.join(HERE, "GWWINE.H"))):
                jobs.append(base + flags + [f, "-o", o])
    with ThreadPoolExecutor(int(os.environ.get("GW_JOBS", "2"))) as ex:
        list(ex.map(run, jobs))
    own = []
    for f, name, flags in [(os.path.join(HERE, "GWCOMPDD.C"), "gwcompdd.o", []),
                           (os.path.join(HERE, "GWWINED.C"), "gwwined.o", []),
                           (os.path.join(HERE, "GWWINED.C"), "gwwined10.o", ["-DGW_D3D10"])] + \
                          ([(os.path.join(HERE, "..", "USER", "GWCOMPAT", "GWCRT.C"), "gwcrt.o", [])] if x86 else []):
        run([cc, "-O2", "-w", "-c", "-x", "c"] + (["-march=i486", "-mtune=generic"] if x86 else []) + flags + [f, "-o", os.path.join(obj, name)])
        own.append(os.path.join(obj, name))
    if x86:
        a = crt486(os.environ.get("GW_MINGW"), obj)
        own.append(a)
    os.makedirs(out, exist_ok=True)
    mesa = load("mesabuild", os.path.join(HERE, "..", "MESA", "BUILD.PY"))
    dlls = src + "/dlls/"
    wlib = os.path.join(gen, "libgwined3d.a")
    asmo = [os.path.join(obj, "comp", x + ".o") for x in ("asmparser", "bytecodewriter", "asmshader.tab", "asmshader.yy")]
    for name, parts, spec, libs in (
            ("GWINED3D.DLL", ("wined3d", "shader"), dlls + "wined3d/wined3d.spec", []),
            ("DDRAW.DLL", ("ddraw",), dlls + "ddraw/ddraw.spec", [wlib]),
            ("D3D8.DLL", ("d3d8",), dlls + "d3d8/d3d8.spec", [wlib]),
            ("GWD3D9W.DLL", ("d3d9",), dlls + "d3d9/d3d9.spec", [wlib]),
            ("D3DCOMPILER_47.DLL", ("comp", "shader"), os.path.join(tree, "dlls", "d3dcompiler_47", "d3dcompiler_47.spec"), []),
            ("D3D10.DLL", ("d3d10", "shader"), dlls + "d3d10/d3d10.spec", asmo + ["-ldxgi"]),
            ("D3D10_1.DLL", ("d3d10_1",), dlls + "d3d10_1/d3d10_1.spec", ["-ldxgi"])):
        d = os.path.join(gen, name[:-4].lower() + ".def")
        exports(spec, name, d, x86, "D3D10" if name == "D3D10_1.DLL" else None)
        o = os.path.join(out, name)
        run([cc, "-shared", "-static", "-s", "-Wl,-e," + ("_gw_dll_entry@12" if x86 else "gw_dll_entry"), "-Wl,-Map," + os.path.join(gen, name[:-4].lower() + ".map"), "-o", o, d] + [x for p in parts for x in objs[p]] +
            [x for x in own if "gwwined" not in x or x.endswith("gwwined10.o" if name.startswith("D3D10") else "gwwined.o")] +
            ["-Wl,--enable-stdcall-fixup", "-Wl,--gc-sections", "-Wl,--no-insert-timestamp"] + libs +
            ["-lgdi32", "-luser32", "-ladvapi32", "-lole32", "-luuid", "-ldxguid", "-lntdll"])
        if name == "GWINED3D.DLL":
            with open(wlib[:-2] + ".def", "w") as f:            # the names as the callers have them
                f.write(re.sub(r"(?m)^    \S+ = ", "    ", open(d).read()))
            run([t + "-dlltool", "-k", "-d", wlib[:-2] + ".def", "-l", wlib])
        if x86:
            mesa.crtdll(o, cc)
            if not name.startswith("D3D10"):
                check486(o, t)
        print("built", o, os.path.getsize(o))


if __name__ == "__main__":
    main()
