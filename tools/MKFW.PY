#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKFW.PY - pack GPU firmware from linux-firmware into GPUWIN.FW, the one
# firmware file every GPUWIN driver reads (request_firmware), and copy the
# licence texts beside it.
#
# GPUWIN.FW: "GWFW", version 1, the number of entries, 0; then per entry
# the name (56 bytes, NUL-padded, as request_firmware asks for it, e.g.
# "radeon/R600_pfp.bin"), its offset and its size (little-endian 32 bits);
# the data follows, every blob at a 16-byte boundary.
#
# Usage: python3 tools/MKFW.PY <linux-firmware> <out-dir> [dir-file-or-pattern ...]
# (default: radeon/ amdgpu/; a pattern such as "amdgpu/polaris*" takes the
# files it matches)

import glob
import os
import shutil
import struct
import sys

# the licence texts of the directories packed
LICENCES = {"radeon": ["LICENSES/LICENSE.radeon"], "amdgpu": ["LICENSES/LICENSE.amdgpu"],
            "nvidia": ["LICENSES/LICENCE.nvidia"], "i915": ["LICENSES/LICENSE.i915"], "xe": ["LICENSES/LICENSE.xe"]}


def aliases(lf, names):
    """the other names linux-firmware's WHENCE gives the files packed ("Link:"):
    (alias, name) pairs"""
    whence = os.path.join(lf, "WHENCE")
    have, out = set(names), []
    if not os.path.exists(whence):
        return out
    links = []
    for l in open(whence, encoding="utf-8", errors="replace"):
        if l.startswith("Link: ") and " -> " in l:
            a, b = l[6:].strip().split(" -> ")
            a = a.replace("\\", "")
            a, b = a.strip(), b.strip()
            links.append((a, os.path.normpath(os.path.join(os.path.dirname(a), b.replace("\\", ""))).replace(os.sep, "/")))
    to = dict(links)
    for a, b in links:
        while b in to:                          # a link to a link
            b = to[b]
        if b in have and a not in have:
            out.append((a, b))
        else:                                   # a link to a directory
            for n in names:
                if n.startswith(b + "/") and a + n[len(b):] not in have:
                    out.append((a + n[len(b):], n))
    return sorted(set(out))


def collect(lf, items):
    names = []
    for it in items:
        p = os.path.join(lf, it)
        if any(c in it for c in "*?["):
            for full in sorted(glob.glob(p)):
                if os.path.isfile(full):
                    names.append(os.path.relpath(full, lf).replace(os.sep, "/"))
        elif os.path.isdir(p):
            for root, _, files in os.walk(p):
                for f in sorted(files):
                    full = os.path.join(root, f)
                    names.append(os.path.relpath(full, lf).replace(os.sep, "/"))
        elif os.path.isfile(p):
            names.append(it)
    return sorted(set(n for n in names if not os.path.islink(os.path.join(lf, n))))


def pack(lf, names, out):
    also = aliases(lf, names)
    blobs = []
    for n in names + [a for a, _ in also]:
        if len(n.encode()) > 55:
            sys.exit("name too long: " + n)
    for n in names:
        with open(os.path.join(lf, n), "rb") as f:
            blobs.append((n, f.read()))
    off = 16 + 64 * (len(blobs) + len(also))
    off = (off + 15) & ~15
    table, data, at = bytearray(), bytearray(), {}
    for n, b in blobs:
        at[n] = (off + len(data), len(b))
        table += n.encode().ljust(56, b"\0") + struct.pack("<II", off + len(data), len(b))
        data += b
        data += bytes(-len(data) % 16)
    for a, n in also:                           # one more name for the same data
        table += a.encode().ljust(56, b"\0") + struct.pack("<II", *at[n])
    head = b"GWFW" + struct.pack("<III", 1, len(blobs) + len(also), 0)
    with open(out, "wb") as f:
        f.write(head + table + bytes(off - 16 - len(table)) + data)


def crlf(src, dst):
    """a licence text, with Windows line endings"""
    t = open(src, "rb").read().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
    open(dst, "wb").write(t)


def main():
    lf, out = sys.argv[1], sys.argv[2]
    items = sys.argv[3:] or ["radeon", "amdgpu"]
    os.makedirs(out, exist_ok=True)
    names = collect(lf, items)
    pack(lf, names, os.path.join(out, "GPUWIN.FW"))
    lic = os.path.join(out, "LICENSES")
    os.makedirs(lic, exist_ok=True)
    for it in items:
        for l in LICENCES.get(it.split("/")[0], []):
            if os.path.exists(os.path.join(lf, l)):
                crlf(os.path.join(lf, l), os.path.join(lic, os.path.basename(l).replace(".", "_").upper() + ".TXT"))
    print("GPUWIN.FW: %d blobs, %d bytes" % (len(names), os.path.getsize(os.path.join(out, "GPUWIN.FW"))))


if __name__ == "__main__":
    main()
