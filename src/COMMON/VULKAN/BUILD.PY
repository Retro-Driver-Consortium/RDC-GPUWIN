#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# src/COMMON/VULKAN/BUILD.PY - VULKAN-1.DLL, the Vulkan loader for old Windows.
#
# Usage: python3 src/COMMON/VULKAN/BUILD.PY <mesa-tree> <out-dir>
#   <mesa-tree>: for include/vulkan and src/vulkan/registry/vk.xml
#   <out-dir>/i386/VULKAN-1.DLL, <out-dir>/amd64/VULKAN-1.DLL
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OLD = ["-Wl,--disable-dynamicbase", "-Wl,--disable-nxcompat", "-Wl,--no-insert-timestamp"]
ARCH = {
    "i386": ("i686-w64-mingw32-", ["-march=i386", "-mno-sse", "-Wl,-e,_GwVkEntry@12", "-Wl,--enable-stdcall-fixup",
                                   "-Wl,--major-subsystem-version,3", "-Wl,--minor-subsystem-version,10",
                                   "-Wl,--major-os-version,3", "-Wl,--minor-os-version,10",
                                   "-Wl,--image-base,0x69c00000"], "GWVKLD32.DEF"),
    "amd64": ("x86_64-w64-mingw32-", ["-Wl,-e,GwVkEntry", "-Wl,--major-subsystem-version,5",
                                      "-Wl,--minor-subsystem-version,2", "-Wl,--major-os-version,5"], "GWVKLD64.DEF"),
}


def main():
    mesa, out = sys.argv[1:3]
    os.makedirs(out, exist_ok=True)
    subprocess.check_call([sys.executable, "-I", os.path.join(HERE, "MKVKLDR.PY"),
                           os.path.join(mesa, "src/vulkan/registry/vk.xml"), out])
    for a, (pre, flags, d) in ARCH.items():
        os.makedirs(os.path.join(out, a), exist_ok=True)
        dll = os.path.join(out, a, "VULKAN-1.DLL")
        subprocess.check_call([pre + "gcc", "-std=gnu99", "-Os", "-Wall", "-Wno-unknown-pragmas", "-ffreestanding",
                               "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-builtin",
                               "-I" + out, "-I" + os.path.join(mesa, "include"), "-I" + os.path.join(HERE, "..", "MESA"),
                               "-I" + os.path.join(HERE, "..", "mesa26"), "-shared", "-nostdlib",
                               "-nostartfiles", "-Wl,--subsystem,windows"] + flags + OLD +
                              ["-o", dll, os.path.join(out, d), "-x", "c", os.path.join(HERE, "GWVKLDR.C"),
                               "-ladvapi32", "-lkernel32", "-lgcc"])
        subprocess.check_call([pre + "strip", dll])
        print("%s: %d bytes" % (dll, os.path.getsize(dll)))


main()
