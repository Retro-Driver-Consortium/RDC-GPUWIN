#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# CRLF.PY - give every text file of the GPUWIN tree Windows line endings
# (the project's convention, see .gitattributes). Binary files are left alone.

import os
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SKIP_DIRS = {".git", "upstream", "out", "obj", "bin", "work", "graphify-out", "msfiles", "__pycache__"}
BINARY = {".png", ".bin", ".zip", ".ico", ".bmp", ".exe", ".dll", ".sys", ".drv", ".386", ".vxd",
          ".o", ".a", ".lib", ".obj", ".res", ".ppm", ".gz"}


def main():
    changed = 0
    for top, dirs, files in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for f in files:
            if os.path.splitext(f)[1].lower() in BINARY:
                continue
            p = os.path.join(top, f)
            with open(p, "rb") as h:
                data = h.read()
            if b"\0" in data:
                continue
            new = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            if new != data:
                with open(p, "wb") as h:
                    h.write(new)
                changed += 1
    print("CRLF: %d file(s) converted" % changed)


if __name__ == "__main__":
    sys.exit(main())
