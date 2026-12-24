#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKSTUBS.PY - create the empty Linux header names that imported Linux sources
# include, so that LKPI's own headers (forced with -include) provide every
# definition. Real upstream headers listed with --keep are copied instead.
#
# A --keep ending in "/" keeps every header under that directory (drm/).
#
# --inc <dir>: a directory quoted includes are also looked up in (-I); an
# angle include found there is the driver's own header (no stub).
# --overlay <dir>: headers there replace the stub (or kept header) of the same name.
#
# Usage: python3 MKSTUBS.PY <linux-src> <out-dir> [--keep video/mach64.h ...] [--inc dir] -- <c files>

import os
import re
import shutil
import sys

INC = re.compile(r'^\s*#\s*include\s*<([^>]+)>', re.M)
LOCAL = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)


def kept(name, keep):
    return name in keep or any(k.endswith("/") and name.startswith(k) for k in keep)


def header(linux, name):
    """a header by its include name: include/ first, then include/uapi/"""
    for d in ("include", os.path.join("include", "uapi")):
        p = os.path.join(linux, d, name)
        if os.path.isfile(p):
            return p
    return None


def main():
    args = sys.argv[1:]
    linux, out = args[0], args[1]
    keep, files, incdirs, overlay = [], [], [], None
    i = 2
    while i < len(args):
        if args[i] == "--keep":
            keep.append(args[i + 1])
            i += 2
        elif args[i] == "--overlay":
            overlay = args[i + 1]
            i += 2
        elif args[i] == "--inc":
            incdirs.append(args[i + 1])
            i += 2
        elif args[i] == "--":
            files = args[i + 1:]
            break
        else:
            i += 1
    seen = set()
    todo = list(files)
    while todo:
        f = todo.pop()
        if f in seen or not os.path.isfile(f):
            continue
        seen.add(f)
        with open(f, encoding="utf-8", errors="replace") as h:
            text = h.read()
        for name in LOCAL.findall(text):
            path = os.path.normpath(os.path.join(os.path.dirname(f), name))
            # "drm.h" inside a kept header: its sibling in the Linux tree
            if not os.path.isfile(path) and path.startswith(os.path.normpath(out) + os.sep):
                rel = os.path.relpath(path, out).replace(os.sep, "/")
                src = header(linux, rel)
                if src:
                    shutil.copy(src, path)
            todo.append(path)
            # "i915_drv.h" from display/: found through the -I directories
            for d in incdirs:
                alt = os.path.normpath(os.path.join(d, name))
                if alt != path and os.path.isfile(alt):
                    todo.append(alt)
        # "linux/mod_devicetable.h" written with quotes in a kept header: a header of
        # the include path, as with angle brackets
        names = INC.findall(text) + [n for n in LOCAL.findall(text) if "/" in n and
                                     not os.path.isfile(os.path.join(os.path.dirname(f), n)) and
                                     header(linux, n)]
        for name in names:
            dst = os.path.join(out, name)
            if os.path.exists(dst):
                continue
            # <core/device.h> in nouveau: a header of the driver's own -I
            # directories, not a stub
            own = [os.path.join(d, name) for d in incdirs if os.path.isfile(os.path.join(d, name))]
            if own:
                if own[0] not in seen:
                    todo.append(own[0])
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            ov = os.path.join(overlay, name) if overlay else None
            if ov and os.path.isfile(ov):
                # GPUWIN's own version of the header (src/COMMON/LKPI/INC)
                shutil.copy(ov, dst)
                todo.append(dst)
            elif kept(name, keep):
                src = header(linux, name)
                if not src:
                    sys.exit("kept header not found: " + name)
                shutil.copy(src, dst)
                todo.append(dst)
            else:
                open(dst, "w").close()
    print("stub headers in", out)


if __name__ == "__main__":
    main()
