#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# tools/PEVER.PY - give finished DLLs a version: the VERSIONINFO resource, in a section of its own.
#
# Windows 98 and ME put their own copy back when a system file such as DDRAW.DLL
# has none or an older one (WINDOWS\SYSBCKUP), and dxdiag and Explorer show it. The
# strings say whose files they are. A file that has resources already stays as it is.
#
# Usage: python3 tools/PEVER.PY <folder of DLLs>...
# By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).

import os
import struct
import sys

RDC = "Retro-Driver-Consortium"
# name in the package: (version, name programs know, what it is)
FILES = {
    "DDRAW.DLL": ((5, 3, 1, 904), "ddraw.dll", "DirectDraw and Direct3D 1 to 7 (Wine)"),
    "D3D8.DLL": ((5, 3, 1, 904), "d3d8.dll", "Direct3D 8 (Wine)"),
    "GWINED3D.DLL": ((10, 0, 0, 0), "gwined3d.dll", "Direct3D on OpenGL (Wine)"),
    "GWD3D9W.DLL": ((10, 0, 0, 0), "gwd3d9w.dll", "Direct3D 9 on OpenGL (Wine)"),
    "D3D10.DLL": ((10, 0, 17763, 1), "d3d10.dll", "Direct3D 10 (Wine)"),
    "D3D10_1.DLL": ((10, 0, 17763, 1), "d3d10_1.dll", "Direct3D 10.1 (Wine)"),
    "D3DCMP47.DLL": ((10, 0, 17763, 1), "d3dcompiler_47.dll", "HLSL compiler (Wine, vkd3d)"),
    "OPENGL32.DLL": ((5, 1, 2600, 0), "opengl32.dll", "OpenGL"),
    "GLU32.DLL": ((5, 1, 2600, 0), "glu32.dll", "OpenGL utility library 1.3 (SGI)"),
    "GWGL32.DLL": ((1, 0, 0, 0), "gwgl32.dll", "OpenGL loader"),
    "GWINIT.DLL": ((1, 0, 0, 0), "gwinit.dll", "DirectDraw, Direct3D 8 and 9 for programs on Windows 2000 and XP"),
    "GWGL21.DLL": ((7, 8, 2, 0), "gwgl21.dll", "OpenGL 2.1 (Mesa)"),
    "GWGL21S.DLL": ((7, 8, 2, 1), "gwgl21s.dll", "OpenGL 2.1 for SSE2 (Mesa)"),
    "GWHW3D.DLL": ((26, 3, 2, 0), "gwhw3d.dll", "OpenGL, Direct3D 9 on the graphics chip (Mesa)"),
    "GWRADV.DLL": ((26, 3, 2, 0), "gwradv.dll", "Vulkan 1.4 on AMD graphics chips (Mesa's radv)"),
    "GWSW3D.DLL": ((26, 3, 2, 0), "gwsw3d.dll", "OpenGL 4.6, Vulkan 1.4, Direct3D 9 on the processor (Mesa)"),
    "LIBEGL.DLL": ((1, 5, 0, 0), "libEGL.dll", "EGL 1.5"),
    "LIBGLES1.DLL": ((1, 1, 0, 0), "libGLESv1_CM.dll", "OpenGL ES 1.1"),
    "LIBGLES2.DLL": ((3, 2, 0, 0), "libGLESv2.dll", "OpenGL ES 2.0 to 3.2"),
    "OPENAL32.DLL": ((1, 19, 1, 0), "openal32.dll", "OpenAL 1.1 (OpenAL Soft)"),
    "OPENCL.DLL": ((3, 0, 7, 1), "opencl.dll", "OpenCL 3.0 (PoCL)"),
    "VULKAN-1.DLL": ((1, 4, 363, 0), "vulkan-1.dll", "Vulkan loader"),
}


def pad(b, n=4):
    return b + bytes(-len(b) % n)


def node(key, value, kids, text):
    """one block of a VERSIONINFO: its key, its value, the blocks in it"""
    head = pad(struct.pack("<HHH", 0, len(value) // 2 if text else len(value), text) + key.encode("utf-16le") + b"\0\0")
    b = head + value
    for k in kids:
        b = pad(b) + k
    return struct.pack("<H", len(b)) + b[2:]


def version_info(ver, name, what, company, product):
    a, b, c, d = ver
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, a << 16 | b, c << 16 | d, a << 16 | b, c << 16 | d, 0x3F, 0, 4, 2, 0, 0, 0)
    dots = "%d.%02d.%04d.%04d" % ver
    s = [("CompanyName", company), ("FileDescription", what), ("FileVersion", dots), ("InternalName", name), ("OriginalFilename", name),
         ("ProductName", product), ("ProductVersion", dots)]
    table = node("040904B0", b"", [node(k, (v + "\0").encode("utf-16le"), [], 1) for k, v in s], 1)
    var = node("Translation", struct.pack("<HH", 0x409, 1200), [], 0)
    return node("VS_VERSION_INFO", fixed, [node("StringFileInfo", b"", [table], 1), node("VarFileInfo", b"", [var], 1)], 0)


def add(path, ver, name, what, company=RDC, product="GPUWIN"):
    """1: written; 0: the file has resources"""
    d = bytearray(open(path, "rb").read())
    pe = struct.unpack_from("<I", d, 60)[0]
    n, opt = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    o = pe + 24
    plus = struct.unpack_from("<H", d, o)[0] == 0x20B
    dirs = o + (112 if plus else 96)
    if struct.unpack_from("<I", d, dirs + 16)[0]:
        return 0
    sa, fa = struct.unpack_from("<II", d, o + 32)
    image, headers = struct.unpack_from("<II", d, o + 56)
    s = o + opt + 40 * n
    first = min(struct.unpack_from("<I", d, o + opt + 40 * i + 20)[0] or len(d) for i in range(n))
    if s + 40 > min(headers, first):
        raise SystemExit("%s: no room for one more section" % path)
    va = (image + sa - 1) & ~(sa - 1)
    info = version_info(ver, name, what, company, product)
    r = struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 16, 0x80000000 | 24)
    r += struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 1, 0x80000000 | 48)
    r += struct.pack("<IIHHHH", 0, 0, 0, 0, 0, 1) + struct.pack("<II", 0x409, 72)
    r += struct.pack("<IIII", va + 88, len(info), 0, 0) + info
    raw = pad(r, fa)
    # what follows the sections (nothing in a stripped file) would lie in the way
    end = max(sum(struct.unpack_from("<II", d, o + opt + 40 * i + 16)) for i in range(n))
    end = (end + fa - 1) & ~(fa - 1)
    if len(d) > end:
        if struct.unpack_from("<I", d, pe + 12)[0]:     # the symbols of a file that is not stripped: gone
            struct.pack_into("<II", d, pe + 8 + 4, 0, 0)
        del d[end:]
    d += bytes(end - len(d)) + raw
    d[s:s + 40] = struct.pack("<8sIIIIIIHHI", b".rsrc", len(r), va, len(raw), end, 0, 0, 0, 0, 0x40000040)
    struct.pack_into("<H", d, pe + 6, n + 1)
    struct.pack_into("<II", d, dirs + 16, va, len(r))
    struct.pack_into("<I", d, o + 56, (va + len(r) + sa - 1) & ~(sa - 1))
    struct.pack_into("<I", d, o + 8, struct.unpack_from("<I", d, o + 8)[0] + len(raw))
    if struct.unpack_from("<I", d, o + 64)[0]:
        struct.pack_into("<I", d, o + 64, 0)            # the sum no longer fits; only drivers need one
    open(path, "wb").write(d)
    return 1


def folder(top, product="GPUWIN"):
    n = 0
    for f, (ver, name, what) in FILES.items():
        p = os.path.join(top, f)
        if os.path.exists(p):
            n += add(p, ver, name, what, RDC, product)
    return n


if __name__ == "__main__":
    for t in sys.argv[1:]:
        print(t, folder(t))
