#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# WDKHDR.PY - Microsoft's WDDM headers made ready for GCC.
# Usage: python3 WDKHDR.PY <wdk-dir> <out-dir>
# <wdk-dir>/inc and <wdk-dir>/sdkinc hold the headers of the NuGet packages
# Microsoft.Windows.WDK.x64 and Microsoft.Windows.SDK.CPP (docs/WDDM.MD). They are
# used for building only and are not part of GPUWIN.
#
# GCC makes an enumeration with -1 and 0x80000000 eight bytes wide, Microsoft's
# compilers always four: constants with the top bit set become (int).
# dispmprt.h's driver functions have no calling convention: drivers are built with
# __stdcall as the default (cl /Gz), GCC needs it said.
import os
import re
import sys

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
for d in ("sdkinc", "inc"):
    for f in sorted(os.listdir(os.path.join(src, d))):
        if not f.endswith((".h", ".hpp")):
            continue
        t = open(os.path.join(src, d, f), encoding="latin-1", newline="").read()
        t = re.sub(r"\benum\b[^;{}]*\{[^}]*\}",
                   lambda m: re.sub(r"(=\s*)(0[xX][89a-fA-F][0-9a-fA-F]{7})\b", r"\1(int)\2", m.group(0)), t)
        if f == "dispmprt.h":
            t, n = re.subn(r"(\n(?:NTSTATUS|VOID|BOOLEAN)\r?\n)(DXGKDDI_\w+\()", r"\1NTAPI \2", t)
            assert n > 15, n
        p = os.path.join(out, f)
        if not os.path.exists(p) or open(p, encoding="latin-1", newline="").read() != t:
            open(p, "w", encoding="latin-1", newline="").write(t)
