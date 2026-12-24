#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# MKNVBIOS.PY - the NVIDIA video BIOS tables of the GPUWIN gw-nv50 QEMU model
# (GeForce 8, G84), appended by MKVGA.PY to a SeaVGABIOS image.
#
# nouveau (drivers/gpu/drm/nouveau) reads, besides the PCI ROM header:
#   - the BIT table ("\xff\xb8BIT"): 'i' (BIOS version 60.84), 'I' (init
#     script pointers: none, the VGA BIOS leaves the board initialised),
#     'C' (the PLL limits table: the two video PLLs and the core clocks),
#     'D' (display: no flat panel table);
#   - the DCB 4.0 at the word at 36h: one CRT on DAC 0, both heads, DDC on
#     I2C port 0 (NVIO bit-bang, the register at E138h), with its I2C table,
#     connector table (one VGA connector) and an empty GPIO table.
#
# From Pascal on (chip 130h and later) the board has no DAC: the output is a
# DVI-D connector on SOR 0 (macro A, both links). GM20x and later also need
# the PMU table (BIT 'p') with the DEVINIT application (a stub: the device
# model's PMU reports it done) and BIT 'I' with its table pointers.
#
# Every pointer is an offset into the ROM image: atom_blob-style, the blob is
# built for the offset it will sit at.

import struct


def le16(v):
    return struct.pack("<H", v)


def le32(v):
    return struct.pack("<I", v)


class Blob:
    def __init__(self, base):
        self.base = base
        self.data = bytearray()

    def here(self):
        return self.base + len(self.data)

    def add(self, b, align=1):
        self.data += bytes(-len(self.data) % align)
        off = self.here()
        self.data += b
        return off


# PLL limits (version 30h entry): VCO1/VCO2 ranges in MHz, input ranges,
# N/M ranges, the largest P, the reference clock in kHz
def pll_limits(vco1, vco2, in1, in2, n1, m1, n2, m2, maxp, refclk):
    b = bytearray(32)
    struct.pack_into("<HHHHHHHH", b, 0, vco1[0], vco1[1], vco2[0], vco2[1],
                     in1[0], in2[0], in1[1], in2[1])
    b[16:24] = bytes([n1[0], n1[1], m1[0], m1[1], n2[0], n2[1], m2[0], m2[1]])
    b[25] = maxp
    b[27] = 0                           # bias P
    struct.pack_into("<I", b, 28, refclk)
    return bytes(b)


def nv50_blob(base, chip=0x84):
    """(the tables, the DCB's offset) for a blob placed at ROM offset base"""
    t = Blob(base)

    # --- DCB 4.0 and its tables -------------------------------------------
    # I2C table 4.0: header (version, header size, count, entry size), then
    # entries of 4 bytes: drive port, share, -, type 5 (NVIO bit-bang)
    i2c = t.add(bytes([0x40, 5, 2, 4, 0]) +
                bytes([0x00, 0x00, 0x00, 0x05]) +       # port 0: E138h
                bytes([0x01, 0x00, 0x00, 0x05]), 2)     # port 1: E150h
    # GPIO table 4.0, no entries
    gpio = t.add(bytes([0x40, 6, 0, 5, 0, 0]), 2)
    digital = chip >= 0x130
    # connector table 4.0: one VGA (type 00h) or DVI-D connector (31h), no hot plug
    conn = t.add(bytes([0x40, 5, 1, 4, 0]) + bytes([0x31 if digital else 0x00, 0x00, 0x00, 0x00]), 2)
    # DCB header: version, header size, entries, entry size, I2C table,
    # signature, GPIO table, input devices, personality, GPIO assignment,
    # I2C assignment, connector table (at 14h)
    hdr = bytearray(0x17)
    hdr[0:4] = bytes([0x40, 0x17, 2, 8])
    struct.pack_into("<H", hdr, 4, i2c)
    struct.pack_into("<I", hdr, 6, 0x4edcbdcb)
    struct.pack_into("<H", hdr, 10, gpio)
    struct.pack_into("<H", hdr, 0x14, conn)
    # entry: type 0 (CRT), I2C index 0, heads 1|2, connector 0, location on
    # chip, OR mask 1 (DAC 0); configuration: the largest pixel clock (MHz/10)
    crt = (1 << 24) | (0 << 20) | (0 << 16) | (0 << 12) | (3 << 8) | (0 << 4) | 0
    out, conf = crt, 40
    if digital:
        # type 2 (TMDS), I2C index 0, all heads, connector 0, OR mask 1; the
        # configuration: SOR links A and B (bits 4-5), external: none
        out, conf = (1 << 24) | (0xf << 8) | 2, 0x30
    ents = le32(out) + le32(conf) + le32(0x0000000e) + le32(0)   # then end of list
    dcb = t.add(bytes(hdr) + ents, 4)

    # --- PLL limits table (BIT 'C' version 1, pointer at +8) -------------
    lim_vpll = t.add(pll_limits((300, 1200), (500, 1400), (5, 50), (10, 400),
                                (1, 255), (1, 255), (1, 31), (1, 4), 7, 27000), 2)
    lim_core = t.add(pll_limits((300, 1200), (500, 1400), (5, 50), (10, 400),
                                (1, 255), (1, 255), (1, 31), (1, 4), 7, 27000), 2)
    plls = [(0x80, 0x614100, lim_vpll), (0x81, 0x614900, lim_vpll),   # VPLL0, VPLL1
            (0x01, 0x004028, lim_core), (0x02, 0x004020, lim_core),   # core, shader
            (0x04, 0x004008, lim_core), (0x05, 0x004030, lim_core)]   # memory, video
    if chip >= 0xc0:
        # Fermi: the memory clock's reference and main PLLs at 132000h
        plls = plls[:4] + [(0x0c, 0x132020, lim_core), (0x04, 0x132000, lim_core)]
    pll = bytearray([0x30, 4, 7, len(plls)])
    for typ, reg, lim in plls:
        pll += bytes([typ]) + le16(lim) + le32(reg)
    pll_tab = t.add(bytes(pll), 2)
    bit_c = t.add(bytes(8) + le16(pll_tab), 2)

    # --- BIT 'i': BIOS version (micro, minor, chip, major, patch), feature
    # byte at 5, no DAC load detection table (13)
    bit_i = t.add(bytes([0x01, 0x00, chip & 0xff, 0x60, 0x00, 0x00]) + bytes(9) + bytes(2), 2)
    # BIT 'I': init script, macro index, macro, condition, IO condition, IO
    # flag condition tables, init functions: none
    if chip >= 0x120:
        # ... and the opcode tables and boot scripts for the PMU (offset, length at 14h, 18h)
        z = t.add(bytes(16), 4)
        bit_init = t.add(bytes(20) + le16(z) + le16(16) + le16(z) + le16(16), 2)
    else:
        bit_init = t.add(bytes(16), 2)
    # BIT 'D': display (no flat panel table)
    bit_d = t.add(bytes(4), 2)

    entries = [(ord('i'), 2, 17, bit_i), (ord('I'), 1, 28 if chip >= 0x120 else 16, bit_init),
               (ord('C'), 1, 10, bit_c), (ord('D'), 1, 4, bit_d)]
    if chip >= 0xe0:
        # Kepler and later: BIT 'P' version 2 with a memory map table
        # (version 10h, 15h header bytes, no entries, no init scripts):
        # nouveau's GK104 memory set-up runs its scripts from there
        rmap = bytearray(0x15)
        rmap[0:6] = bytes([0x10, 0x15, 0x10, 0x00, 0x00, 0x00])
        rammap = t.add(bytes(rmap), 4)
        # voltage table (version 40h, GPIO type, ranged): 1.0 V, no steps,
        # no VID lines. Every Kepler board has one, and nouveau's GK104
        # volt constructor gives no subdevice without it (then the device
        # constructor writes through a NULL subdevice)
        vt = bytearray(0x12)
        vt[0:4] = bytes([0x40, 0x12, 0, 0])
        struct.pack_into("<IHB", vt, 4, 1000000, 0, 0)
        struct.pack_into("<I", vt, 0x0e, 1000000)
        volt = t.add(bytes(vt), 4)
        bit_p = t.add(le32(0) + le32(rammap) + le32(0) + le32(volt), 4)
        entries.append((ord('P'), 2, 16, bit_p))
    if chip >= 0x120:
        # BIT 'p' version 2: the PMU table (version 1, 4 header bytes, 6 bytes
        # an entry: type, -, pointer), DEVINIT (4) and PRE_OS (1)
        app = bytearray(0x30 + 0x300)
        struct.pack_into("<IIIIIIIIII", app, 8, 0, 0, 0, 0, 0, 0x100, 0x100, 0x200, 0, 0x100)
        apps = t.add(bytes(app), 4)
        pmu = t.add(bytes([1, 4, 6, 2]) + bytes([4, 0]) + le32(apps) + bytes([1, 0]) + le32(apps), 4)
        entries.append((ord('p'), 2, 4, t.add(le32(pmu), 4)))
    bit = bytearray(b"\xff\xb8BIT\x00" + le16(0x0100) + bytes([12, 6, len(entries), 0]))
    for ident, ver, length, off in entries:
        bit += bytes([ident, ver]) + le16(length) + le16(off)
    t.add(bytes(bit), 2)
    return bytes(t.data), dcb


if __name__ == "__main__":
    blob, dcb = nv50_blob(0x8000)
    print("%d bytes, DCB at %04x" % (len(blob), dcb))
