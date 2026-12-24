#!/usr/bin/env python3
"""MKGWBIN.PY blob0.bin blob1.bin link0 out.bin [ids.txt] (by ages2001;
SPDX-License-Identifier: GPL-2.0-or-later)
The GPU drivers for GPUWIN.386 (GWVXD.ASM) and GWDOS.COM: the C blob
linked at link0 (blob0.bin) and at link0 + 10000h (blob1.bin); the dwords
that differ by 10000h are its relocations. Layout (little endian):
  0   "GWBLOB1\\0"
  8   link address        12  size in memory
  16  size of the data    20  number of relocations
  24  number of PCI IDs   28  0 (reserved)
  32  relocations (dword offsets), then the data (the rest is zeros), then
      the PCI IDs of the adapters it drives (dwords, device << 16 | vendor;
      none: any); ids.txt has one "vendor device" pair in hex per line"""
import struct, sys

def build(a0, a1, link, ids=()):
    assert len(a0) == len(a1)
    rel = []
    i = 0
    while i + 4 <= len(a0):
        v0, = struct.unpack_from('<I', a0, i)
        v1, = struct.unpack_from('<I', a1, i)
        if (v1 - v0) & 0xFFFFFFFF == 0x10000:
            rel.append(i)
            i += 4
        else:
            if a0[i] != a1[i]:
                raise SystemExit('blob byte %x differs without a relocation' % i)
            i += 1
    data = a0.rstrip(b'\0')
    hdr = b'GWBLOB1\0' + struct.pack('<IIIIII', link, len(a0), len(data), len(rel), len(ids), 0)
    return hdr + struct.pack('<%dI' % len(rel), *rel) + data + struct.pack('<%dI' % len(ids), *ids), rel

if __name__ == '__main__':
    a0 = open(sys.argv[1], 'rb').read()
    a1 = open(sys.argv[2], 'rb').read()
    ids = []
    if len(sys.argv) > 5:
        for line in open(sys.argv[5]):
            v, d = line.split()
            ids.append(int(d, 16) << 16 | int(v, 16))
    out, rel = build(a0, a1, int(sys.argv[3], 0), ids)
    open(sys.argv[4], 'wb').write(out)
    print('%s: %d bytes, %d relocations, %d PCI IDs' % (sys.argv[4], len(out), len(rel), len(ids)))
