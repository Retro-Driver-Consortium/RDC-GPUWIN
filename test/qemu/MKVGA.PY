#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# MKVGA.PY - build the video BIOS images of the GPUWIN QEMU models from
# SeaBIOS (SeaVGABIOS) with test/qemu/SEAVGA.DIF applied.
#
# Usage: python3 MKVGA.PY <seabios-src> <out-dir> [--all]
# (images built after the last change of SEAVGA.DIF are kept unless --all)

import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# name, vendor, device, tables (None: plain SeaVGABIOS), maximum pixel clock (MHz, Mach64;
# Radeon: the PPLL range, minimum and maximum in MHz)
ROMS = [
    ("vgabios-gwmach64ct.bin", 0x1002, 0x4354, "mach64", 135),
    ("vgabios-gwmach64vt.bin", 0x1002, 0x5654, "mach64", 170),
    ("vgabios-gwmach64gt.bin", 0x1002, 0x4754, "mach64", 200),
    ("vgabios-gwr128re.bin", 0x1002, 0x5245, "r128", 0),
    ("vgabios-gwr128pf.bin", 0x1002, 0x5046, "r128", 0),
    ("vgabios-gwr128tf.bin", 0x1002, 0x5446, "r128", 0),
    ("vgabios-gwradeon5144.bin", 0x1002, 0x5144, "radeon", (120, 350)),
    ("vgabios-gwradeon5159.bin", 0x1002, 0x5159, "radeon", (120, 350)),
    ("vgabios-gwradeon5157.bin", 0x1002, 0x5157, "radeon", (120, 350)),
    ("vgabios-gwradeon514c.bin", 0x1002, 0x514c, "radeon", (120, 350)),
    ("vgabios-gwradeon4966.bin", 0x1002, 0x4966, "radeon", (120, 350)),
    ("vgabios-gwradeon5961.bin", 0x1002, 0x5961, "radeon", (120, 350)),
    ("vgabios-gwradeon4e44.bin", 0x1002, 0x4e44, "radeon", (200, 400)),
    ("vgabios-gwradeon4150.bin", 0x1002, 0x4150, "radeon", (200, 400)),
    ("vgabios-gwradeon4e48.bin", 0x1002, 0x4e48, "radeon", (200, 400)),
    ("vgabios-gwradeon5b62.bin", 0x1002, 0x5b62, "radeon", (200, 400)),
    ("vgabios-gwradeon4a49.bin", 0x1002, 0x4a49, "radeon", (200, 400)),
    ("vgabios-gwnv0018.bin", 0x12d2, 0x0018, None, 0),
    ("vgabios-gwnv0020.bin", 0x10de, 0x0020, None, 0),
    ("vgabios-gwnv0100.bin", 0x10de, 0x0100, None, 0),
    ("vgabios-gwnv0110.bin", 0x10de, 0x0110, None, 0),
    ("vgabios-gwnv0150.bin", 0x10de, 0x0150, None, 0),
    ("vgabios-gwnv0171.bin", 0x10de, 0x0171, None, 0),
    ("vgabios-gwnv0200.bin", 0x10de, 0x0200, None, 0),
    ("vgabios-gwnv0250.bin", 0x10de, 0x0250, None, 0),
    ("vgabios-gwnv0312.bin", 0x10de, 0x0312, None, 0),
    ("vgabios-gwnv0322.bin", 0x10de, 0x0322, None, 0),
    ("vgabios-gwnv0331.bin", 0x10de, 0x0331, None, 0),
    ("vgabios-gwnv0040.bin", 0x10de, 0x0040, None, 0),
    ("vgabios-gwnv0141.bin", 0x10de, 0x0141, None, 0),
    ("vgabios-gwnv0161.bin", 0x10de, 0x0161, None, 0),
    ("vgabios-gwnv0091.bin", 0x10de, 0x0091, None, 0),
    ("vgabios-gwnv0391.bin", 0x10de, 0x0391, None, 0),
    ("vgabios-gwnv01d1.bin", 0x10de, 0x01d1, None, 0),
    ("vgabios-gwnv0028.bin", 0x10de, 0x0028, None, 0),
    ("vgabios-gwnv0029.bin", 0x10de, 0x0029, None, 0),
    ("vgabios-gwnv002c.bin", 0x10de, 0x002c, None, 0),
    ("vgabios-gwnv002d.bin", 0x10de, 0x002d, None, 0),
    ("vgabios-gwnv0402.bin", 0x10de, 0x0402, "nv50", 0x84),      # GeForce 8600 GT (G84)
    ("vgabios-gwnv0422.bin", 0x10de, 0x0422, "nv50", 0x86),      # GeForce 8500 GT (G86)
    ("vgabios-gwnv0611.bin", 0x10de, 0x0611, "nv50", 0x92),      # GeForce 8800 GT (G92)
    ("vgabios-gwnv0622.bin", 0x10de, 0x0622, "nv50", 0x94),      # GeForce 9600 GT (G94)
    ("vgabios-gwnv0640.bin", 0x10de, 0x0640, "nv50", 0x96),      # GeForce 9500 GT (G96)
    ("vgabios-gwnv06e4.bin", 0x10de, 0x06e4, "nv50", 0x98),      # GeForce 8400 GS (G98)
    ("vgabios-gwnv05e2.bin", 0x10de, 0x05e2, "nv50", 0xa0),      # GeForce GTX 260 (GT200)
    ("vgabios-gwnv0ca3.bin", 0x10de, 0x0ca3, "nv50", 0xa3),      # GeForce GT 240 (GT215)
    ("vgabios-gwnv0a20.bin", 0x10de, 0x0a20, "nv50", 0xa5),      # GeForce GT 220 (GT216)
    ("vgabios-gwnv0a65.bin", 0x10de, 0x0a65, "nv50", 0xa8),      # GeForce 210 (GT218)
    ("vgabios-gwnv06c0.bin", 0x10de, 0x06c0, "nv50", 0xc0),      # GeForce GTX 480 (GF100)
    ("vgabios-gwnv0e22.bin", 0x10de, 0x0e22, "nv50", 0xc4),      # GeForce GTX 460 (GF104)
    ("vgabios-gwnv0dc4.bin", 0x10de, 0x0dc4, "nv50", 0xc3),      # GeForce GTS 450 (GF106)
    ("vgabios-gwnv0de1.bin", 0x10de, 0x0de1, "nv50", 0xc1),      # GeForce GT 430 (GF108)
    ("vgabios-gwnv1080.bin", 0x10de, 0x1080, "nv50", 0xc8),      # GeForce GTX 580 (GF110)
    ("vgabios-gwnv1200.bin", 0x10de, 0x1200, "nv50", 0xce),      # GeForce GTX 560 Ti (GF114)
    ("vgabios-gwnv1244.bin", 0x10de, 0x1244, "nv50", 0xcf),      # GeForce GTX 550 Ti (GF116)
    ("vgabios-gwnv1040.bin", 0x10de, 0x1040, "nv50", 0xd9),      # GeForce GT 520 (GF119)
    ("vgabios-gwnv1180.bin", 0x10de, 0x1180, "nv50", 0xe4),      # GeForce GTX 680 (GK104)
    ("vgabios-gwnv11c0.bin", 0x10de, 0x11c0, "nv50", 0xe6),      # GeForce GTX 660 (GK106)
    ("vgabios-gwnv0fc6.bin", 0x10de, 0x0fc6, "nv50", 0xe7),      # GeForce GTX 650 (GK107)
    ("vgabios-gwnv1004.bin", 0x10de, 0x1004, "nv50", 0xf0),      # GeForce GTX 780 (GK110)
    ("vgabios-gwnv1287.bin", 0x10de, 0x1287, "nv50", 0x108),      # GeForce GT 730 (GK208)
    ("vgabios-gwnv1381.bin", 0x10de, 0x1381, "nv50", 0x117),      # GeForce GTX 750 (GM107)
    ("vgabios-gwnv17c8.bin", 0x10de, 0x17c8, "nv50", 0x120),      # GeForce GTX 980 Ti (GM200)
    ("vgabios-gwnv13c0.bin", 0x10de, 0x13c0, "nv50", 0x124),      # GeForce GTX 980 (GM204)
    ("vgabios-gwnv1401.bin", 0x10de, 0x1401, "nv50", 0x126),      # GeForce GTX 960 (GM206)
    ("vgabios-gwnv15f0.bin", 0x10de, 0x15f0, "nv50", 0x130),      # Quadro GP100 (GP100)
    ("vgabios-gwnv1b06.bin", 0x10de, 0x1b06, "nv50", 0x132),      # GeForce GTX 1080 Ti (GP102)
    ("vgabios-gwnv1b80.bin", 0x10de, 0x1b80, "nv50", 0x134),      # GeForce GTX 1080 (GP104)
    ("vgabios-gwnv1c03.bin", 0x10de, 0x1c03, "nv50", 0x136),      # GeForce GTX 1060 (GP106)
    ("vgabios-gwnv1c82.bin", 0x10de, 0x1c82, "nv50", 0x137),      # GeForce GTX 1050 Ti (GP107)
    ("vgabios-gwnv1d01.bin", 0x10de, 0x1d01, "nv50", 0x138),      # GeForce GT 1030 (GP108)
    ("vgabios-gwnv1d81.bin", 0x10de, 0x1d81, "nv50", 0x140),      # Titan V (GV100)
    ("vgabios-gwnv1e07.bin", 0x10de, 0x1e07, "nv50", 0x162),      # GeForce RTX 2080 Ti (TU102)
    ("vgabios-gwnv1e87.bin", 0x10de, 0x1e87, "nv50", 0x164),      # GeForce RTX 2080 (TU104)
    ("vgabios-gwnv1f08.bin", 0x10de, 0x1f08, "nv50", 0x166),      # GeForce RTX 2060 (TU106)
    ("vgabios-gwnv1f82.bin", 0x10de, 0x1f82, "nv50", 0x167),      # GeForce GTX 1650 (TU117)
    ("vgabios-gwnv2182.bin", 0x10de, 0x2182, "nv50", 0x168),      # GeForce GTX 1660 Ti (TU116)
    ("vgabios-gwnv2206.bin", 0x10de, 0x2206, "nv50", 0x172),      # GeForce RTX 3080 (GA102)
    ("vgabios-gwnv2420.bin", 0x10de, 0x2420, "nv50", 0x173),      # GeForce RTX 3080 Ti Mobile (GA103)
    ("vgabios-gwnv2484.bin", 0x10de, 0x2484, "nv50", 0x174),      # GeForce RTX 3070 (GA104)
    ("vgabios-gwnv2503.bin", 0x10de, 0x2503, "nv50", 0x176),      # GeForce RTX 3060 (GA106)
    ("vgabios-gwnv2582.bin", 0x10de, 0x2582, "nv50", 0x177),      # GeForce RTX 3050 (GA107)
    ("vgabios-gwi7407800.bin", 0x8086, 0x7800, None, 0),
    ("vgabios-gwi74000d1.bin", 0x8086, 0x00d1, None, 0),
    ("vgabios-gwi8107121.bin", 0x8086, 0x7121, None, 0),
    ("vgabios-gwi8303577.bin", 0x8086, 0x3577, None, 0),
    ("vgabios-gwi8302562.bin", 0x8086, 0x2562, None, 0),
    ("vgabios-gwi8303582.bin", 0x8086, 0x3582, None, 0),
    ("vgabios-gwi8302572.bin", 0x8086, 0x2572, None, 0),
    ("vgabios-gwi8302582.bin", 0x8086, 0x2582, None, 0),
    ("vgabios-gwi8302592.bin", 0x8086, 0x2592, None, 0),
    ("vgabios-gwi8302772.bin", 0x8086, 0x2772, None, 0),
    ("vgabios-gwi83027a2.bin", 0x8086, 0x27a2, None, 0),
    ("vgabios-gwi83029a2.bin", 0x8086, 0x29a2, None, 0),
    ("vgabios-gwi8302a02.bin", 0x8086, 0x2a02, None, 0),
    ("vgabios-gwi8300042.bin", 0x8086, 0x0042, None, 0),
    ("vgabios-gwi8300102.bin", 0x8086, 0x0102, None, 0),
    ("vgabios-gwi8300162.bin", 0x8086, 0x0162, None, 0),
    ("vgabios-gwi8300412.bin", 0x8086, 0x0412, None, 0),
    ("vgabios-gwi8301612.bin", 0x8086, 0x1612, None, 0),
    ("vgabios-gwi8301912.bin", 0x8086, 0x1912, None, 0),
    ("vgabios-gwi8305912.bin", 0x8086, 0x5912, None, 0),
    ("vgabios-gwi8303e92.bin", 0x8086, 0x3e92, None, 0),
    ("vgabios-gwi8308a52.bin", 0x8086, 0x8a52, None, 0),
    ("vgabios-gwi8309a49.bin", 0x8086, 0x9a49, None, 0),
    ("vgabios-gwi8304555.bin", 0x8086, 0x4555, None, 0),
    ("vgabios-gwi8304e61.bin", 0x8086, 0x4e61, None, 0),
    ("vgabios-gwi8304c8a.bin", 0x8086, 0x4c8a, None, 0),
    ("vgabios-gwi8304680.bin", 0x8086, 0x4680, "vbt", (1, 1, 2)),
    ("vgabios-gwi830a780.bin", 0x8086, 0xa780, "vbt", (1, 1, 2)),
    ("vgabios-gwi83046a6.bin", 0x8086, 0x46a6, None, 0),
    ("vgabios-gwi83046d0.bin", 0x8086, 0x46d0, None, 0),
    ("vgabios-gwi830a7a0.bin", 0x8086, 0xa7a0, None, 0),
    ("vgabios-gwi8304905.bin", 0x8086, 0x4905, None, 0),
    ("vgabios-gwi83056a0.bin", 0x8086, 0x56a0, None, 0),
    ("vgabios-gwi83056a5.bin", 0x8086, 0x56a5, None, 0),
    ("vgabios-gwi8305693.bin", 0x8086, 0x5693, None, 0),
    ("vgabios-gwi8307d45.bin", 0x8086, 0x7d45, None, 0),
    ("vgabios-gwi8307d55.bin", 0x8086, 0x7d55, None, 0),
    ("vgabios-gwi83064a0.bin", 0x8086, 0x64a0, None, 0),
    ("vgabios-gwi830e20b.bin", 0x8086, 0xe20b, "vbt", (14, 1, 3)),
    ("vgabios-gwi830b080.bin", 0x8086, 0xb080, None, 0),
    ("vgabios-gwi83029c2.bin", 0x8086, 0x29c2, None, 0),
    ("vgabios-gwavivo7142.bin", 0x1002, 0x7142, "atom", 0),
    ("vgabios-gwavivo94c3.bin", 0x1002, 0x94c3, "atom", 0),
    ("vgabios-gwavivo95c5.bin", 0x1002, 0x95c5, "atom", 0),
    ("vgabios-gwavivo954f.bin", 0x1002, 0x954f, "atom", 0),
    ("vgabios-gwavivo68f9.bin", 0x1002, 0x68f9, "atom", 40),
    ("vgabios-gwavivo9610.bin", 0x1002, 0x9610, "atom", 0),
    ("vgabios-gwavivo9715.bin", 0x1002, 0x9715, "atom", 0),
    ("vgabios-gwavivo9802.bin", 0x1002, 0x9802, "atom", (40, 6)),
    ("vgabios-gwavivo9640.bin", 0x1002, 0x9640, "atom", (40, 6)),
    ("vgabios-gwavivo9644.bin", 0x1002, 0x9644, "atom", (40, 6)),
    ("vgabios-gwavivo6779.bin", 0x1002, 0x6779, "atom", 50),
    ("vgabios-gwavivo6759.bin", 0x1002, 0x6759, "atom", 50),
    ("vgabios-gwavivo6738.bin", 0x1002, 0x6738, "atom", 50),
    ("vgabios-gwavivo6718.bin", 0x1002, 0x6718, "atom", 50),
    ("vgabios-gwavivo9901.bin", 0x1002, 0x9901, "atom", (50, 7)),
    ("vgabios-gwavivo683f.bin", 0x1002, 0x683f, "atom", 50),
    ("vgabios-gwavivo6818.bin", 0x1002, 0x6818, "atom", 50),
    ("vgabios-gwavivo6798.bin", 0x1002, 0x6798, "atom", 50),
    ("vgabios-gwavivo6613.bin", 0x1002, 0x6613, "atom", 50),
    ("vgabios-gwavivo665c.bin", 0x1002, 0x665c, "atom", 50),
    ("vgabios-gwavivo67b1.bin", 0x1002, 0x67b1, "atom", 50),
    ("vgabios-gwavivo130f.bin", 0x1002, 0x130f, "atom", 50),
    ("vgabios-gwavivo9830.bin", 0x1002, 0x9830, "atom", 50),
    ("vgabios-gwavivo9850.bin", 0x1002, 0x9850, "atom", 50),
    ("vgabios-gwgcn67ef.bin", 0x1002, 0x67ef, "gcn", "polaris11"),
    ("vgabios-gwgcn67df.bin", 0x1002, 0x67df, "gcn", "polaris10"),
    ("vgabios-gwgcn699f.bin", 0x1002, 0x699f, "gcn", "polaris12"),
    ("vgabios-gwgcn6939.bin", 0x1002, 0x6939, "gcn", "tonga"),
    ("vgabios-gwgcn7300.bin", 0x1002, 0x7300, "gcn", "fiji"),
    ("vgabios-gwi8302e22.bin", 0x8086, 0x2e22, None, 0),
    ("vgabios-gwi8302a42.bin", 0x8086, 0x2a42, None, 0),
    ("vgabios-gwi8107123.bin", 0x8086, 0x7123, None, 0),
    ("vgabios-gwi8107125.bin", 0x8086, 0x7125, None, 0),
    ("vgabios-gwi8101132.bin", 0x8086, 0x1132, None, 0),
]


def add_atom(rom_path, chip):
    """append the AtomBIOS (MKATOM.PY) to a built ROM: the header pointer at
    48h, the size in the ROM and PCI headers, the checksum"""
    import importlib.machinery
    import importlib.util
    import struct
    loader = importlib.machinery.SourceFileLoader("mkatom", os.path.join(HERE, "MKATOM.PY"))
    spec = importlib.util.spec_from_loader("mkatom", loader)
    mkatom = importlib.util.module_from_spec(spec)
    loader.exec_module(mkatom)
    with open(rom_path, "rb") as f:
        rom = bytearray(f.read())
    base = rom[2] * 512
    rom = rom[:base]
    blob, hdr = mkatom.atom_blob(base, *(chip if isinstance(chip, tuple) else (chip,)))
    rom += blob
    rom += bytes(-len(rom) % 512)
    if len(rom) > 0x10000:
        sys.exit("AtomBIOS ROM over 64 KB")
    struct.pack_into("<H", rom, 0x48, hdr)
    rom[2] = len(rom) // 512
    pcidata = struct.unpack_from("<H", rom, 0x18)[0]
    if pcidata:
        struct.pack_into("<H", rom, pcidata + 16, len(rom) // 512)
    rom[6] = 0
    rom[6] = (0x100 - sum(rom)) & 0xff
    with open(rom_path, "wb") as f:
        f.write(rom)


def add_gcn(rom_path, chip):
    """append the GCN AtomBIOS (MKGCN.PY) to a built ROM, as add_atom"""
    import importlib.machinery
    import importlib.util
    import struct
    loader = importlib.machinery.SourceFileLoader("mkgcn", os.path.join(HERE, "MKGCN.PY"))
    spec = importlib.util.spec_from_loader("mkgcn", loader)
    mkgcn = importlib.util.module_from_spec(spec)
    loader.exec_module(mkgcn)
    with open(rom_path, "rb") as f:
        rom = bytearray(f.read())
    base = rom[2] * 512
    rom = rom[:base]
    blob, hdr = mkgcn.gcn_blob(base, chip)
    rom += blob
    rom += bytes(-len(rom) % 512)
    if len(rom) > 0x10000:
        sys.exit("GCN ROM over 64 KB")
    struct.pack_into("<H", rom, 0x48, hdr)
    rom[2] = len(rom) // 512
    pcidata = struct.unpack_from("<H", rom, 0x18)[0]
    if pcidata:
        struct.pack_into("<H", rom, pcidata + 16, len(rom) // 512)
    rom[6] = 0
    rom[6] = (0x100 - sum(rom)) & 0xff
    with open(rom_path, "wb") as f:
        f.write(rom)


def add_vbt(rom_path, port):
    """append an Intel Video BIOS Table to a built ROM: one HDMI output
    (DVO port, handle, DDC pin). i915 finds it by its "$VBT" signature; it
    needs one where the DDIs' names are not their ports' (Alder Lake S)"""
    import struct
    dvo, _, pin = port
    with open(rom_path, "rb") as f:
        rom = bytearray(f.read())
    base = rom[2] * 512
    rom = rom[:base]
    child = bytearray(39)                       # struct child_device_config of version 249
    struct.pack_into("<HH", child, 0, 4, 0x60d2)        # handle, HDMI
    child[16] = dvo                             # DVO_PORT_HDMIx
    child[19] = pin                             # DDC pin
    child[24] = 1                               # hdmi_support
    defs = bytes([2, 0, 0, 0, len(child)]) + bytes(child)
    blocks = bytes([2]) + struct.pack("<H", len(defs)) + defs
    bdb = b"BIOS_DATA_BLOCK " + struct.pack("<HHH", 249, 22, 22 + len(blocks)) + blocks
    size = 48 + len(bdb)
    vbt = bytearray(b"$VBT GPUWIN         ") + struct.pack("<HHHBBI4I", 100, 48, size, 0, 0, 48, 0, 0, 0, 0) + bdb
    vbt[26] = (0x100 - sum(vbt)) & 0xff
    rom += vbt
    rom += bytes(-len(rom) % 512)
    rom[2] = len(rom) // 512
    pcidata = struct.unpack_from("<H", rom, 0x18)[0]
    if pcidata:
        struct.pack_into("<H", rom, pcidata + 16, len(rom) // 512)
    rom[6] = 0
    rom[6] = (0x100 - sum(rom)) & 0xff
    with open(rom_path, "wb") as f:
        f.write(rom)


def add_nvbios(rom_path, chip):
    """append the NVIDIA tables (MKNVBIOS.PY) to a built ROM: the DCB pointer
    at 36h, the size in the ROM and PCI headers, the checksum"""
    import importlib.machinery
    import importlib.util
    import struct
    loader = importlib.machinery.SourceFileLoader("mknvbios", os.path.join(HERE, "MKNVBIOS.PY"))
    spec = importlib.util.spec_from_loader("mknvbios", loader)
    mknv = importlib.util.module_from_spec(spec)
    loader.exec_module(mknv)
    with open(rom_path, "rb") as f:
        rom = bytearray(f.read())
    base = rom[2] * 512
    rom = rom[:base]
    blob, dcb = mknv.nv50_blob(base, chip)
    rom += blob
    rom += bytes(-len(rom) % 512)
    if len(rom) > 0x10000:
        sys.exit("NVIDIA ROM over 64 KB")
    struct.pack_into("<H", rom, 0x36, dcb)
    rom[2] = len(rom) // 512
    # nouveau reads the PCI data structure from the first 4 KB of the ROM:
    # a copy at 40h (the slot nv-tables.S leaves free)
    pcidata = struct.unpack_from("<H", rom, 0x18)[0]
    if pcidata:
        if any(rom[0x40:0x80]):
            sys.exit("NVIDIA ROM: 40h-7Fh not free")
        rom[0x40:0x40 + 0x20] = rom[pcidata:pcidata + 0x20]
        struct.pack_into("<H", rom, 0x18, 0x40)
    pcidata = struct.unpack_from("<H", rom, 0x18)[0]
    if pcidata:
        struct.pack_into("<H", rom, pcidata + 16, len(rom) // 512)
    rom[6] = 0
    rom[6] = (0x100 - sum(rom)) & 0xff
    with open(rom_path, "wb") as f:
        f.write(rom)


def main():
    src, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    os.makedirs(out, exist_ok=True)
    # the patch is kept with CRLF line endings like every GPUWIN file; SeaBIOS uses LF
    dif = os.path.join(out, "seavga.diff")
    with open(os.path.join(HERE, "SEAVGA.DIF"), "rb") as f, open(dif, "wb") as g:
        g.write(f.read().replace(b"\r\n", b"\n"))
    applied = subprocess.run(["git", "apply", "--reverse", "--check", dif], cwd=src,
                             capture_output=True).returncode == 0
    if not applied:
        # an older GPUWIN patch first comes off
        subprocess.run(["git", "checkout", "--", "vgasrc/Kconfig", "vgasrc/vgaentry.S"], cwd=src, check=True)
        for f in ("vgasrc/mach64-tables.S", "vgasrc/r128-tables.S", "vgasrc/radeon-tables.S",
                  "vgasrc/atom-tables.S", "vgasrc/nv-tables.S"):
            p = os.path.join(src, f)
            if os.path.exists(p):
                subprocess.run(["git", "rm", "-q", "--cached", "--ignore-unmatch", f], cwd=src)
                os.remove(p)
        subprocess.run(["git", "apply", dif], cwd=src, check=True)
    stamp = os.path.getmtime(os.path.join(HERE, "SEAVGA.DIF"))
    nv = None                                   # a plain NVIDIA image of this run
    for name, vid, did, tables, pclk in ROMS:
        rom = os.path.join(out, name)
        if os.path.exists(rom) and os.path.getmtime(rom) > stamp and "--all" not in sys.argv:
            continue                            # built after the last change of the patch
        if tables == "nv50" and nv:
            # the images differ in the device ID of the PCI data structure only
            img = bytearray(nv)
            at = img[0x18] | img[0x19] << 8
            assert img[at:at + 4] == b"PCIR"
            img[at + 6:at + 8] = bytes([did & 0xff, did >> 8])
            with open(rom, "wb") as f:
                f.write(img)
            add_nvbios(rom, pclk)
            print("built", name)
            continue
        bdir = os.path.join(out, "build-" + name.split(".")[0])
        os.makedirs(bdir, exist_ok=True)
        cfg = os.path.join(bdir, ".config")
        with open(cfg, "w") as f:
            f.write("CONFIG_QEMU=y\nCONFIG_BUILD_VGABIOS=y\nCONFIG_VGA_BOCHS=y\nCONFIG_VGA_PCI=y\n"
                    "CONFIG_OVERRIDE_PCI_ID=y\nCONFIG_VGA_VID=0x%04x\nCONFIG_VGA_DID=0x%04x\n" % (vid, did))
            if tables == "mach64":
                f.write("CONFIG_VGA_GWMACH64_TABLES=y\nCONFIG_VGA_GWMACH64_PCLK=%d\n" % pclk)
            elif tables == "r128":
                f.write("CONFIG_VGA_GWR128_TABLES=y\n")
            elif tables in ("atom", "gcn"):
                f.write("CONFIG_VGA_GWATOM_TABLES=y\n")
            elif tables == "nv50":
                f.write("CONFIG_VGA_GWNV50_TABLES=y\n")
            elif tables == "radeon":
                f.write("CONFIG_VGA_GWRADEON_TABLES=y\nCONFIG_VGA_GWRADEON_PPLL_MIN=%d\n"
                        "CONFIG_VGA_GWRADEON_PPLL_MAX=%d\n" % pclk)
        mk = ["make", "-s", "KCONFIG_CONFIG=" + cfg, "OUT=" + bdir + "/"]
        subprocess.run(mk + ["oldnoconfig"], cwd=src, check=True)
        subprocess.run(mk + ["all"], cwd=src, check=True)
        shutil.copy(os.path.join(bdir, "vgabios.bin"), os.path.join(out, name))
        if tables == "vbt":
            add_vbt(rom, pclk)
        if tables == "atom":
            add_atom(os.path.join(out, name), pclk)
        elif tables == "gcn":
            add_gcn(os.path.join(out, name), pclk)
        elif tables == "nv50":
            with open(os.path.join(out, name), "rb") as f:
                nv = f.read()
            add_nvbios(os.path.join(out, name), pclk)
        print("built", name)


if __name__ == "__main__":
    main()
