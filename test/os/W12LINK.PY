#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# W12LINK.PY - put a display driver into the WIN100.BIN/.OVL or WIN200.BIN/.OVL
# of an installed Windows 1.0x or 2.x (what GWINST.EXE does on DOS; the file
# format is described there). For the tests: works on the files of a disk image.
# Usage: W12LINK.PY <driver> <in .BIN> <in .OVL> <out .BIN> <out .OVL>
import struct
import sys

PRELOAD, DISCARD, RELOCS = 0x40, 0x1000, 0x100


def w(b, o):
    return struct.unpack_from("<H", b, o)[0]


def put(b, o, v):
    struct.pack_into("<H", b, o, v)


def pad(b):
    b.extend(bytes(-len(b) & 15))


def display(b):
    ne = 0x400
    while b[ne:ne + 2] == b"NE":
        nxt = w(b, ne + 8) << 4
        if b[ne + w(b, ne + 0x26):][:8] == b"\x07DISPLAY":
            return ne, nxt
        if not nxt:
            break
        ne = nxt
    sys.exit("no DISPLAY module")


def shift(b, ne, delta):
    while ne and b[ne:ne + 2] == b"NE":
        nxt = w(b, ne + 8)
        if nxt:
            put(b, ne + 8, nxt + delta)
        for i in range(w(b, ne + 0x1C)):
            e = ne + w(b, ne + 0x22) + i * 8
            if w(b, e) and w(b, e + 4) & PRELOAD:
                put(b, e, w(b, e) + delta)
        q, end = ne + w(b, ne + 0x24) + 2, ne + w(b, ne + 0x26)
        while q + 8 <= end and w(b, q):
            n = w(b, q + 2)
            q += 8
            for _ in range(n):
                if w(b, q + 4) & PRELOAD:
                    put(b, q, w(b, q) + delta)
                q += 12
        ne = (nxt + delta) << 4 if nxt else 0


def main():
    drv, binf, ovl = (open(f, "rb").read() for f in sys.argv[1:4])
    ne = struct.unpack_from("<I", drv, 0x3C)[0]
    nonres = struct.unpack_from("<I", drv, ne + 0x2C)[0]
    hdr = bytearray(drv[ne:nonres])
    start, end = display(binf)
    ob, oo = bytearray(binf[:start]), bytearray(ovl)
    pad(oo)
    put(hdr, 0x2C, len(oo) >> 4)
    put(hdr, 0x2E, 0)
    oo += drv[nonres:nonres + w(hdr, 0x20)]
    pad(oo)
    body = bytearray(hdr)
    pad(body)
    for i in range(w(hdr, 0x1C)):
        e = w(hdr, 0x22) + i * 8
        pos = w(hdr, e) << 4
        if not pos:
            continue
        n = w(hdr, e + 2) or 0x10000
        if w(hdr, e + 4) & RELOCS:
            n += 2 + 8 * w(drv, pos + n)
        fl = w(hdr, e + 4)
        if fl & PRELOAD:
            put(hdr, e, (start + len(body)) >> 4)
            body += drv[pos:pos + n]
            pad(body)
            if fl & DISCARD:
                put(hdr, e + 6, len(oo) >> 4)
        else:
            put(hdr, e, len(oo) >> 4)
        if not fl & PRELOAD or fl & DISCARD:
            oo += drv[pos:pos + n]
            pad(oo)
    q, stop = w(hdr, 0x24) + 2, w(hdr, 0x26)
    while q + 8 <= stop and w(hdr, q):
        cnt = w(hdr, q + 2)
        q += 8
        for _ in range(cnt):
            data = drv[w(hdr, q) << 4:][:w(hdr, q + 2) << 4]
            if w(hdr, q + 4) & PRELOAD:
                put(hdr, q, (start + len(body)) >> 4)
                put(hdr, q + 8, len(oo) >> 4)
                body += data
            else:
                put(hdr, q, len(oo) >> 4)
                put(hdr, q + 8, 0)
            oo += data
            q += 12
    put(hdr, 8, (start + len(body)) >> 4)
    put(hdr, 0x0A, 0)
    body[:len(hdr)] = hdr
    ob += body
    nxt = len(ob)
    ob += binf[end:]
    shift(ob, nxt, (nxt - end) >> 4)
    struct.pack_into("<HH", ob, 2, len(ob) % 512, (len(ob) + 511) // 512)
    open(sys.argv[4], "wb").write(ob)
    open(sys.argv[5], "wb").write(oo)
    print("DISPLAY %d -> %d bytes, %s %d bytes" % (end - start, len(body), sys.argv[4], len(ob)))


main()
