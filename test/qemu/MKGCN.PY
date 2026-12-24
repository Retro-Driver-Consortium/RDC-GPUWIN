#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# MKGCN.PY - the AtomBIOS of the GPUWIN gw-gcn QEMU model (Volcanic
# Islands: Polaris).
#
# The same scheme as MKATOM.PY (gw-avivo): GPUWIN's own data tables
# describe the model's chip and outputs, and every command table is the
# short mailbox program that hands its parameter space to the model
# (MBOX_DATA FE00h, MBOX_CMD FE20h), which carries the command out and
# leaves the results there. Table revisions are those of the Polaris video
# BIOS generation, as amdgpu and its DC display code expect them.
#
# Usage (from MKVGA.PY): gcn_blob(base, chip) -> (bytes, header offset).

import importlib.machinery
import importlib.util
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
_l = importlib.machinery.SourceFileLoader("mkatom", os.path.join(HERE, "MKATOM.PY"))
_s = importlib.util.spec_from_loader("mkatom", _l)
mkatom = importlib.util.module_from_spec(_s)
_l.exec_module(mkatom)
header = mkatom.header
mailbox_program = mkatom.mailbox_program

# chip data: engine and memory clocks at boot (10 kHz units)
CHIPS = {
    # gfx: shader engines, tile pipes, CUs per SH, SHs per SE, RBs per SE,
    # texture channel caches (Radeon RX 460: 2 x 8 CUs, 4 RBs, 128-bit)
    "polaris11": {"sclk": 120000, "mclk": 175000, "subsys": 0x0b04, "gfx": (2, 4, 8, 1, 2, 4), "gfxip": (8, 0)},
    # Radeon RX 480: 4 x 9 CUs, 8 RBs, 256-bit
    "polaris10": {"sclk": 126600, "mclk": 200000, "subsys": 0x0b37, "gfx": (4, 8, 9, 1, 2, 8), "gfxip": (8, 0)},
    # Radeon RX 550: 2 x 4 CUs, 4 RBs, 128-bit
    # Radeon R9 285: 4 x 7 CUs, 8 RBs (Tonga; GDDR5, 256-bit)
    # DCE 10 boards (Tonga, Fiji) carry SetPixelClock v1.6: DC drives v1.7
    # only with its DCE 11.2 helpers
    "tonga": {"cmds": {12: (1, 6, 4)}, "sclk": 91800, "mclk": 137500, "subsys": 0x0b2b, "gfx": (4, 8, 7, 1, 2, 8), "gfxip": (8, 0)},
    # Radeon R9 Fury X: 4 x 16 CUs, 16 RBs (Fiji; HBM, 4096-bit)
    "fiji": {"cmds": {12: (1, 6, 4)}, "sclk": 105000, "mclk": 50000, "subsys": 0x0b36, "gfx": (4, 16, 16, 1, 4, 16), "gfxip": (8, 0)},
    "polaris12": {"sclk": 118300, "mclk": 175000, "subsys": 0x0b04, "gfx": (2, 4, 4, 1, 2, 4), "gfxip": (8, 0)},
}

# command tables: index -> (format revision, content revision, parameter dwords)
COMMANDS = {
    0: (1, 2, 2),       # ASIC_Init v1.2: engine clock, memory clock
    4: (1, 5, 4),       # DIGxEncoderControl v1.5
    6: (1, 1, 1),       # EnableCRTCMemReq
    10: (1, 1, 4),      # SetEngineClock
    11: (1, 1, 4),      # SetMemoryClock
    12: (1, 7, 4),      # SetPixelClock v1.7: clock (100 Hz), PLL, transmitter, CRTC
    13: (2, 1, 1),      # EnableDispPowerGating v2.1
    17: (1, 3, 2),      # AdjustDisplayPll v1.3
    34: (1, 1, 2),      # BlankCRTC
    35: (1, 1, 1),      # EnableCRTC
    42: (1, 3, 1),      # SelectCRTC_Source v1.3
    49: (1, 3, 6),      # SetCRTC_UsingDTDTiming v1.3
    46: (2, 1, 2),      # SetDCEClock v2.1
    65: (1, 3, 4),      # EnableSpreadSpectrumOnPPLL v1.3
    76: (1, 6, 4),      # DIG1TransmitterControl (UNIPHY) v1.6
    60: (1, 7, 6),      # ComputeMemoryEnginePLL v1.7: clock in, dividers out
    63: (1, 1, 4),      # DynamicMemorySettings: engine and memory clock timings
    67: (1, 4, 4),      # SetVoltage v1.4
    70: (2, 2, 2),      # ComputeMemoryClockParam v2.2 (Tonga, Fiji)
    69: (1, 1, 2),      # ReadEfuseValue: index, shift, length in; value out
    80: (1, 2, 4),      # GetVoltageInfo v1.2
}

# master data table slots (ATOM_MASTER_LIST_OF_DATA_TABLES, 34 entries)
DATA_FIRMWARE_INFO = 4
DATA_GFX_INFO = 14
DATA_POWERPLAY_INFO = 15
DATA_GPIO_I2C_INFO = 10
DATA_GPIO_PIN_LUT = 12
DATA_OBJECT_HEADER = 22

# DCE 11.2 display GPIOs (dce_11_2_d.h): the DDC1 pins, the HPD pins
mmDC_GPIO_DDC1_MASK = 0x4868
mmDC_GPIO_HPD_A = 0x488d
GPIO_ID_HPD1 = 0x20                     # this BIOS's GPIO id for HPD1

# graphics objects (ObjectID.h)
OBJ_GPU = 0x1101
OBJ_UNIPHY_A = 0x211e                   # internal UNIPHY, enum 1: transmitter A
OBJ_HDMI_A = 0x310c                     # HDMI type A connector, enum 1
ATOM_DEVICE_DFP1 = 0x0008


def firmware_info(chip):
    """ATOM_FIRMWARE_INFO_V2_2 (108 bytes); the fields amdgpu reads through
    the version 1 layout are filled where they overlap"""
    c = CHIPS[chip]
    b = bytearray(108)
    b[0:4] = header(108, 2, 2)
    struct.pack_into("<I", b, 4, 0x00020000)            # firmware revision
    struct.pack_into("<I", b, 8, c["sclk"])             # default engine clock
    struct.pack_into("<I", b, 12, c["mclk"])            # default memory clock
    struct.pack_into("<I", b, 16, 0)                    # SPLL output
    struct.pack_into("<I", b, 24, 150000)               # (v1: engine PLL output max) 1.5 GHz
    struct.pack_into("<I", b, 28, 200000)               # (v1: memory PLL output max) 2 GHz
    struct.pack_into("<I", b, 32, 120000)               # pixel PLL output max: 1.2 GHz
    struct.pack_into("<I", b, 40, 60000)                # default display engine clock: 600 MHz
    struct.pack_into("<H", b, 46, 1000)                 # boot VDDC (mV)
    struct.pack_into("<I", b, 56, 60000)                # pixel PLL output min: 600 MHz
    struct.pack_into("<HH", b, 74, 100, 1350)           # pixel PLL input min, max (10 kHz)
    struct.pack_into("<H", b, 78, 900)                  # boot VDDCI
    struct.pack_into("<H", b, 80, 0x0000)               # firmware capability
    struct.pack_into("<HH", b, 82, 10000, 10000)        # core and memory reference: 100 MHz
    struct.pack_into("<H", b, 86, 10000)                # UNIPHY DP mode external clock
    struct.pack_into("<H", b, 92, 1500)                 # boot MVDDC
    return bytes(b)


def gfx_info(chip):
    """ATOM_GFX_INFO_V2_1 (12 bytes): the graphics core's shape"""
    c = CHIPS[chip]
    return header(12, 2, 1) + bytes([c["gfxip"][1], c["gfxip"][0]]) + bytes(c["gfx"])


def powerplay(chip):
    """ATOM_Tonga_POWERPLAYTABLE, format 7 with the Polaris sub-tables
    (pptable_v1_0.h): engine clock levels on four VDDC steps, two memory
    clock levels, the PCIe links, the PowerTune limits, a boot and a
    performance state. Clocks in 10 kHz, voltages in mV."""
    c = CHIPS[chip]
    vddc = [800, 900, 1000, 1100]
    sclk = [(30000, 0), (60000, 1), (90000, 2), (c["sclk"], 3)]
    mclk = [(30000, 0), (c["mclk"], 3)]
    subs = []

    def lookup():
        return bytes([1, len(vddc)]) + b"".join(struct.pack("<HHHH", v, 0, 0, 0) for v in vddc)

    def sclk_dep():                     # Polaris records (revision 1)
        return bytes([1, len(sclk)]) + b"".join(struct.pack("<BHIHBBI", i, 0, f, 0, 0, 0, 0) for f, i in sclk)

    def mclk_dep():                     # Tonga records: VDDC index, VDDCI, VDDGFX offset, MVDD, clock
        return bytes([0, len(mclk)]) + b"".join(struct.pack("<BHHHIH", i, 900, 0, 1500, f, 0) for f, i in mclk)

    def mm_dep():                       # UVD, VCE, ACP, SAMU clocks at the lowest VDDC
        return bytes([0, 1]) + struct.pack("<BHIIIII", 0, 0, 60000, 60000, 60000, 60000, 60000)

    def power_tune():                   # Polaris (revision 4)
        b = bytearray(53)
        b[0] = 4
        struct.pack_into("<HHHHHHHHHHHHH", b, 1, 75, 75, 60, 0, 0, 0, 0, 0, 90, 0, 0, 104, 0)
        return bytes(b)

    def hard_limit():
        return bytes([0, 1]) + struct.pack("<IIHHH", c["sclk"], c["mclk"], 1150, 950, 0)

    def pcie():                         # Polaris records: speed (0: gen1 .. 2: gen3), lanes, engine clock
        return bytes([1, 2]) + struct.pack("<BBBBI", 0, 16, 0, 0, sclk[0][0]) + \
            struct.pack("<BBBBI", 2, 16, 0, 0, c["sclk"])

    def vce_states():                   # one VCE state: VCE clock 0, lowest engine and memory clocks
        return bytes([1, 1]) + bytes([0, 0, 0, 0])

    def thermal():                      # no thermal controller, no fan
        return bytes([1, 0, 0, 0, 0x80, 0, 0, 0, 0])

    def states():                       # boot (low), performance (high)
        def st(sh, sl, mh, ml, cls):
            return bytes([sh, sl, mh, ml, 0, 2, 16, 16]) + struct.pack("<HIH", cls, 0, 0) + bytes(4)
        return bytes([1, 2]) + st(0, 0, 0, 0, 0x0008) + st(len(sclk) - 1, 0, len(mclk) - 1, 0, 0x0005)

    hdr_size = 77
    body = bytearray()
    offs = {}
    for name, fn in (("state", states), ("thermal", thermal), ("mclk", mclk_dep), ("sclk", sclk_dep),
                     ("vddc", lookup), ("vddgfx", lookup), ("mm", mm_dep), ("tune", power_tune), ("limit", hard_limit), ("vce", vce_states),
                     ("pcie", pcie)):
        offs[name] = hdr_size + len(body)
        body += fn()
    total = hdr_size + len(body)
    h = bytearray(hdr_size)
    h[0:4] = header(total, 7, 1)
    h[4] = 7                            # table revision
    struct.pack_into("<H", h, 5, hdr_size)
    struct.pack_into("<H", h, 17, 150)  # voltage change time (us)
    struct.pack_into("<I", h, 19, 0)    # platform caps
    struct.pack_into("<II", h, 23, c["sclk"] * 5 // 4, c["mclk"] * 5 // 4)   # overdrive limits
    struct.pack_into("<HH", h, 31, 50, 0)                                     # power control limit (%), ULV offset
    struct.pack_into("<HHH", h, 35, offs["state"], 0, offs["thermal"])
    struct.pack_into("<HHHH", h, 43, offs["mclk"], offs["sclk"], offs["vddc"], offs["vddgfx"])
    struct.pack_into("<HHHHHHH", h, 51, offs["mm"], offs["vce"], 0, offs["tune"], offs["limit"], offs["pcie"], 0)
    return bytes(h + body)


def object_header():
    """ATOM_OBJECT_HEADER_V3: one display path, HDMI connector <- UNIPHY A;
    the connector's records: DDC1 (software I2C), HPD1 active high, its
    device tag (DFP1)"""
    out = bytearray(18)
    out[0:4] = header(0, 1, 3)

    def table(objs):                    # ATOM_OBJECT_TABLE then the objects' records and src/dst
        t = bytearray([len(objs), 0, 0, 0])
        t += bytes(8 * len(objs))
        return t

    # layout: header, path table, connector table, encoder table, records
    path = bytearray([1, 1, 0, 0]) + struct.pack("<HHHHH", ATOM_DEVICE_DFP1, 10, OBJ_HDMI_A, OBJ_GPU, OBJ_UNIPHY_A)
    path_off = len(out)
    out += path
    conn_off = len(out)
    out += table([OBJ_HDMI_A])
    enc_off = len(out)
    out += table([OBJ_UNIPHY_A])
    # connector: src list (the encoder), records
    conn_src = len(out)
    out += bytes([1]) + struct.pack("<H", OBJ_UNIPHY_A) + bytes([0])
    conn_rec = len(out)
    out += bytes([1, 4, 0x00, 0xa0])                    # I2C record: line 0 (DDC1), no HW engine, address A0h
    out += bytes([2, 4, GPIO_ID_HPD1, 1])               # HPD record: HPD1, plugged = high
    out += bytes([4, 12, 1, 0]) + struct.pack("<IHH", 0, ATOM_DEVICE_DFP1, 0)   # device tag record
    out += bytes([0xff, 0])                             # last record
    enc_src = len(out)
    out += bytes([1]) + struct.pack("<H", OBJ_GPU) + bytes([1]) + struct.pack("<H", OBJ_HDMI_A)
    enc_rec = len(out)
    out += bytes([20, 4]) + struct.pack("<H", 0x0002)   # encoder caps: HBR2
    out += bytes([0xff, 0])
    struct.pack_into("<HHHH", out, conn_off + 4, OBJ_HDMI_A, conn_src, conn_rec, 0)
    struct.pack_into("<HHHH", out, enc_off + 4, OBJ_UNIPHY_A, enc_src, enc_rec, 0)
    struct.pack_into("<HHHHHHH", out, 4, ATOM_DEVICE_DFP1, conn_off, 0, enc_off, 0, path_off, 0)
    struct.pack_into("<H", out, 0, len(out))
    return bytes(out)


def gpio_i2c_info():
    """ATOM_GPIO_I2C_INFO: line 0 is DDC1 (clock bit 0, data bit 8 of the
    MASK, EN, Y, A registers)"""
    m = mmDC_GPIO_DDC1_MASK
    e = struct.pack("<HHHHHHHH", m, m + 2, m + 3, m + 1, m, m + 2, m + 3, m + 1) + \
        bytes([0x00, 0, 0, 0, 0, 8, 8, 8, 8, 0, 0])
    return header(4 + len(e), 1, 1) + e


def gpio_pin_lut():
    """ATOM_GPIO_PIN_LUT: HPD1-HPD6 on DC_GPIO_HPD_A bits 0, 8, 16, 24,
    26, 28 (as dce_11_2_sh_mask.h)"""
    e = b"".join(struct.pack("<HBB", mmDC_GPIO_HPD_A, sh, GPIO_ID_HPD1 + i)
                 for i, sh in enumerate((0, 8, 16, 24, 26, 28)))
    return header(4 + len(e), 1, 1) + e


def gcn_blob(base, chip):
    """the AtomBIOS at ROM offset base"""
    out = bytearray()

    def place(data):
        off = base + len(out)
        out.extend(data)
        if len(out) & 1:
            out.append(0)
        return off

    msg = place(b"GPUWIN gw-gcn AtomBIOS\r\n\0")
    datas = {DATA_FIRMWARE_INFO: place(firmware_info(chip)), DATA_GFX_INFO: place(gfx_info(chip)),
             DATA_POWERPLAY_INFO: place(powerplay(chip)), DATA_OBJECT_HEADER: place(object_header()),
             DATA_GPIO_I2C_INFO: place(gpio_i2c_info()), DATA_GPIO_PIN_LUT: place(gpio_pin_lut())}
    cmds = {}
    for idx, (frev, crev, dw) in sorted({**COMMANDS, **CHIPS[chip].get("cmds", {})}.items()):
        code = mailbox_program(idx, dw)
        cmds[idx] = place(header(6 + len(code), frev, crev) + bytes([0, dw * 4]) + code)
    mdata = place(header(4 + 2 * 34, 1, 1) + b"".join(struct.pack("<H", datas.get(i, 0)) for i in range(34)))
    mcmd = place(header(4 + 2 * 81, 1, 1) + b"".join(struct.pack("<H", cmds.get(i, 0)) for i in range(81)))
    hdr = bytearray(36)
    hdr[0:4] = header(36, 1, 1)
    hdr[4:8] = b"ATOM"
    struct.pack_into("<H", hdr, 16, msg)
    struct.pack_into("<HH", hdr, 24, 0x1002, CHIPS[chip]["subsys"])
    struct.pack_into("<HH", hdr, 30, mcmd, mdata)
    h = place(bytes(hdr))
    return bytes(out), h


if __name__ == "__main__":
    blob, h = gcn_blob(0x8000, "polaris11")
    print(len(blob), hex(h))
