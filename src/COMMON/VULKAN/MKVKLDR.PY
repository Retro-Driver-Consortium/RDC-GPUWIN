#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKVKLDR.PY - from the Vulkan registry: the functions VULKAN-1.DLL exports
# (every core function up to Vulkan 1.4 and the window system functions, as
# the Khronos loader exports them) as trampolines in C, and the .def files.
#
# Usage: python3 MKVKLDR.PY <vk.xml> <out-dir>
#   <out-dir>/GWVKEXP.H, GWVKLD32.DEF, GWVKLD64.DEF
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import sys
import xml.etree.ElementTree as ET

WSI = ("VK_KHR_surface", "VK_KHR_swapchain", "VK_KHR_display", "VK_KHR_display_swapchain", "VK_KHR_win32_surface",
       "VK_EXT_headless_surface")
OWN = ("vkGetInstanceProcAddr", "vkCreateInstance", "vkDestroyInstance", "vkEnumerateInstanceVersion",
       "vkEnumerateInstanceExtensionProperties", "vkEnumerateInstanceLayerProperties",
       "vkEnumerateDeviceLayerProperties")
FAIL = {"void": "", "VkResult": "VK_ERROR_INITIALIZATION_FAILED"}


def ours(e):
    return e.get("api") is None or "vulkan" in e.get("api").split(",")


def main():
    root = ET.parse(sys.argv[1]).getroot()
    out = sys.argv[2]
    cmds, alias = {}, {}
    for c in root.find("commands"):
        if not ours(c):
            continue
        if c.get("alias"):
            alias[c.get("name")] = c.get("alias")
            continue
        params = [("".join(p.itertext()).split("//")[0].strip(), p.find("name").text)
                  for p in c.findall("param") if ours(p)]
        cmds[c.find("proto/name").text] = (c.find("proto/type").text, params)
    names = []
    for f in root.findall("feature"):
        if ours(f):
            names += [x.get("name") for r in f.findall("require") if ours(r) for x in r.findall("command")]
    for e in root.find("extensions"):
        if e.get("name") in WSI:
            names += [x.get("name") for r in e.findall("require") if ours(r) for x in r.findall("command")]
    names = list(dict.fromkeys(names))
    tramp = [n for n in names if n not in OWN]
    with open(os.path.join(out, "GWVKEXP.H"), "w") as f:
        f.write("/* made by MKVKLDR.PY from vk.xml: the functions VULKAN-1.DLL hands to the driver */\n")
        f.write("static PFN_vkVoidFunction tab[%d];\nstatic const char tab_names[] =\n" % len(tramp))
        for n in tramp:
            f.write('    "%s\\0"\n' % n)
        f.write(";\n")
        for i, n in enumerate(tramp):
            ret, params = cmds[alias.get(n, n)]
            fail = FAIL.get(ret, "0")
            f.write("VKAPI_ATTR %s VKAPI_CALL %s(%s)\n{\n    PFN_%s f = (PFN_%s)tab[%d];\n    if (!f) return%s;\n"
                    "    %sf(%s);\n}\n" % (ret, n, ", ".join(p for p, _ in params), n, n, i, " " + fail if fail else "",
                                          "" if ret == "void" else "return ", ", ".join(a for _, a in params)))
    for bits, tail in (("32", True), ("64", False)):
        with open(os.path.join(out, "GWVKLD%s.DEF" % bits), "w") as f:
            f.write("LIBRARY VULKAN-1.DLL\nEXPORTS\n")
            for n in sorted(names):
                f.write("    %s\n" % n)
    print("%d functions" % len(names))


main()
