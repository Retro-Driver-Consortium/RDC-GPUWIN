#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# COFF2ELF.PY <in.obj> <out.o> - convert an i386 PE-COFF object (mingw) to
# ELF for the bare-metal test kernels. objcopy keeps the in-place addend of
# PC-relative relocations as COFF has it (relative to the end of the field),
# while ELF's R_386_PC32 adds it to S - P: every such addend gets -4.

import struct
import subprocess
import sys


def main():
    src, dst = sys.argv[1], sys.argv[2]
    subprocess.run(["objcopy", "-O", "elf32-i386", "--remove-section", ".rdata$zzz", src, dst], check=True)
    d = bytearray(open(dst, "rb").read())
    if d[:4] != b"\x7fELF" or d[4] != 1:
        sys.exit("not ELF32")
    shoff, = struct.unpack_from("<I", d, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", d, 0x2e)
    secs = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize) for i in range(shnum)]
    fixed = 0
    for s in secs:
        if s[1] != 9:                    # SHT_REL
            continue
        target = secs[s[7]]              # sh_info: section the relocations apply to
        for k in range(s[5] // 8):
            off, info = struct.unpack_from("<II", d, s[4] + k * 8)
            if info & 0xff == 2:         # R_386_PC32
                p = target[4] + off
                v, = struct.unpack_from("<i", d, p)
                struct.pack_into("<i", d, p, v - 4)
                fixed += 1
    open(dst, "wb").write(d)
    print("COFF2ELF: %d PC-relative relocation(s) adjusted" % fixed)


if __name__ == "__main__":
    main()
