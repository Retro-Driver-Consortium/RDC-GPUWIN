#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# MKATOM.PY - the AtomBIOS tables of the GPUWIN gw-avivo QEMU model.
#
# Radeon drivers (Linux radeon and amdgpu, the AMD Windows drivers) drive an
# R500 and later chip largely through the AtomBIOS in its video BIOS: data
# tables (clocks, connectors, DDC lines) and command tables, byte code the
# driver's interpreter runs (atom.c). GPUWIN's tables are its own: the
# data tables describe the model's one analog output (a CRT on DAC A, DDC
# on the AVIVO DDC1 GPIO pins), and every command table is the same short
# program. It copies the table's parameter space into the model's AtomBIOS
# mailbox (MBOX_DATA, eight dwords at FE00h), writes the table's index to
# MBOX_CMD (FE20h) and copies the mailbox back into the parameter space.
# The model carries the command out as the chip and its video BIOS would
# (timings into the CRTC registers, the pixel clock, DAC and CRTC enables)
# and leaves results (GetEngineClock, ...) in the mailbox.
#
# Usage (from MKVGA.PY): atom_blob(base, dce, igp) -> (bytes, header offset); every
# offset in the tables is relative to the start of the ROM, the blob is
# placed at "base".

import struct

MBOX_DATA = 0xfe00
MBOX_CMD = 0xfe20

# command tables (ATOM_MASTER_LIST_OF_COMMAND_TABLES index): (format
# revision, content revision, parameter dwords copied). The parameter
# space is the size of the driver's argument structure; the program
# copies no more than the smallest one the driver passes
COMMANDS = {
    6: (1, 1, 1),       # EnableCRTCMemReq: ucCRTC, ucEnable
    10: (1, 1, 1),      # SetEngineClock
    11: (1, 1, 1),      # SetMemoryClock
    12: (1, 1, 3),      # SetPixelClock v1: usPixelClock (10 kHz), ..., ucPpll, ucCRTC
    21: (1, 1, 1),      # DAC_LoadDetection: usDeviceID, ucDacType
    24: (1, 1, 1),      # DAC1EncoderControl: usPixelClock, ucDacStandard, ucAction
    25: (1, 1, 1),      # DAC2EncoderControl
    33: (1, 1, 1),      # EnableScaler
    34: (1, 1, 2),      # BlankCRTC: ucCRTC, ucBlanking
    35: (1, 1, 1),      # EnableCRTC: ucCRTC, ucEnable
    39: (1, 1, 5),      # SetCRTC_Timing: totals, displays, syncs, mode flags, ucCRTC
    40: (1, 1, 1),      # SetCRTC_OverScan
    42: (1, 1, 1),      # SelectCRTC_Source v1: ucCRTC, ucDevice
    44: (1, 1, 1),      # UpdateCRTC_DoubleBufferRegisters
    47: (1, 1, 1),      # GetMemoryClock: returns the clock (10 kHz)
    48: (1, 1, 1),      # GetEngineClock
    49: (1, 1, 6),      # SetCRTC_UsingDTDTiming: sizes, blankings, syncs, flags, ucCRTC
    65: (1, 1, 1),      # EnableSpreadSpectrumOnPPLL
    68: (1, 1, 1),      # DAC1OutputControl: ucAction
    69: (1, 1, 1),      # DAC2OutputControl
}

# ATOM op codes (atom.c opcode_table) and operand types
OP_MOVE_REG, OP_MOVE_PS, OP_EOT = 0x01, 0x02, 0x5b
ARG_REG, ARG_PS, ARG_IMM = 0, 1, 5

ENGINE_CLOCK = 50000    # 500 MHz (10 kHz units)
MEMORY_CLOCK = 40000    # 400 MHz


# newer display engines (DCE 4 and 5: ten times their number is atom_blob's
# "dce"): SetPixelClock takes the display engine's own PLL as well
DCE_COMMANDS = {
    40: {12: (1, 5, 4)},    # v5: ucCRTC (FFh: the display engine), usPixelClock at 2, ucPpll at 8
    50: {12: (1, 6, 4)},    # v6: the clock and ucCRTC (FFh) in one dword, ucPpll at 8
}


def commands(dce):
    c = dict(COMMANDS)
    for d in sorted(DCE_COMMANDS):
        if dce >= d:
            c.update(DCE_COMMANDS[d])
    return c


def mailbox_program(index, dwords):
    """index: the table's number, with its content revision << 8 above 1"""
    code = b""
    for i in range(dwords):     # MOVE REG[MBOX_DATA + i] <- PS[i]
        code += struct.pack("<BBHB", OP_MOVE_REG, ARG_PS, MBOX_DATA // 4 + i, i)
    # MOVE REG[MBOX_CMD] <- the table's index
    code += struct.pack("<BBHI", OP_MOVE_REG, ARG_IMM, MBOX_CMD // 4, index)
    for i in range(dwords):     # MOVE PS[i] <- REG[MBOX_DATA + i]
        code += struct.pack("<BBBH", OP_MOVE_PS, ARG_REG, i, MBOX_DATA // 4 + i)
    return code + bytes([OP_EOT])


def header(size, frev, crev):
    return struct.pack("<HBB", size, frev, crev)


def firmware_info(dce=0):
    """ATOM_FIRMWARE_INFO_V1_4 (89 bytes): clocks in 10 kHz units, the
    27 MHz reference"""
    b = bytearray(89)
    b[0:4] = header(89, 1, 4)
    struct.pack_into("<I", b, 4, 0x00010000)            # firmware revision
    struct.pack_into("<I", b, 8, ENGINE_CLOCK)
    struct.pack_into("<I", b, 12, MEMORY_CLOCK)
    struct.pack_into("<I", b, 24, 100000)               # engine PLL output max: 1 GHz
    struct.pack_into("<I", b, 28, 100000)               # memory PLL output max
    struct.pack_into("<I", b, 32, 120000)               # pixel PLL output max: 1.2 GHz
    struct.pack_into("<HH", b, 48, 0, 0)                # LCD PLL limits: as the pixel PLL's
    struct.pack_into("<I", b, 56, 64800)                # pixel PLL output min: 648 MHz
    struct.pack_into("<HHH", b, 60, 100, 1350, 64800 & 0xffff)  # engine PLL input min, max; output min
    struct.pack_into("<HHH", b, 66, 100, 1350, 64800 & 0xffff)  # memory PLL
    struct.pack_into("<H", b, 72, 40000)                # highest pixel clock: 400 MHz
    struct.pack_into("<HHH", b, 74, 100, 1350, 0)       # pixel PLL input min, max; output min (v1.4: the ULONG)
    struct.pack_into("<H", b, 80, 0)                    # firmware capability
    struct.pack_into("<H", b, 82, 2700)                 # reference clock: 27 MHz
    if dce >= 40:                                       # ATOM_FIRMWARE_INFO_V2_1
        b += bytes(7)
        b[0:4] = header(96, 2, 1)
        struct.pack_into("<I", b, 40, 60000)            # the display engine: 600 MHz
        struct.pack_into("<HH", b, 84, 2700, 0)         # memory reference clock; DisplayPort: no external clock
    return bytes(b)


def supported_devices():
    """ATOM_SUPPORTED_DEVICES_INFO (26 bytes): CRT1, a VGA connector on DAC A
    with DDC line 1 (I2C id 1), and CRT2, one on DAC B with line 2"""
    b = bytearray(26)
    b[0:4] = header(26, 1, 1)
    struct.pack_into("<H", b, 4, 0x0011)                # ATOM_DEVICE_CRT1_SUPPORT, CRT2
    b[6] = 0x11                                         # connector VGA (1) << 4 | DAC A (1)
    b[7] = 0x01                                         # I2C id: line 1
    b[6 + 4 * 2] = 0x12                                 # CRT2 (device 4): VGA, DAC B
    b[7 + 4 * 2] = 0x02
    return bytes(b)


def gpio_i2c_info():
    """ATOM_GPIO_I2C_INFO: two assignments (27 bytes each), the AVIVO DDC1 and
    DDC2 pins: clock bit 0, data bit 8 of DC_GPIO_DDCn_MASK/A/EN/Y (7E40h.., 7E50h..)"""
    a = b""
    for n in range(2):
        regs = [r + 16 * n for r in (0x7e40, 0x7e48, 0x7e4c, 0x7e44)]   # mask, enable, Y, A
        a += struct.pack("<8H", *[r // 4 for r in regs + regs])
        a += bytes([n + 1, 0, 0, 0, 0, 8, 8, 8, 8, 0, 0])   # I2C id, clock shifts, data shifts
    return header(4 + len(a), 1, 1) + a


# the Fusion chips' engine clocks (10 kHz units) and the voltage index of each
APU_SCLK = [(20000, 0), (40000, 1), (50000, 2), (60000, 3)]


def igp_info(crev):
    """ATOM_INTEGRATED_SYSTEM_INFO_V6 (Palm, Sumo) or V1_7 (Trinity), 512
    bytes: the clocks at the start, the engine clocks and their voltages"""
    b = bytearray(512)
    b[0:4] = header(512, 1, crev)
    struct.pack_into("<III", b, 4, ENGINE_CLOCK, 360000, MEMORY_CLOCK)  # engine, display PLL's VCO, memory
    for i in range(4):                                  # the display clock each voltage allows
        struct.pack_into("<II", b, 16 + i * 8, 20000 + 20000 * i, i)
    struct.pack_into("<I", b, 68, APU_SCLK[0][0])       # the lowest engine clock
    struct.pack_into("<H", b, 84, 2)                    # the voltage at the start
    b[90], b[91] = 3, 2                                 # DDR3, two channels
    for i, (clk, v) in enumerate(APU_SCLK):
        struct.pack_into("<IHH", b, 212 + i * 8, clk, v, 0x20 + 8 * v)
    if crev == 7:
        for i in range(4):
            struct.pack_into("<I", b, 324 + i * 4, MEMORY_CLOCK)
            struct.pack_into("<I", b, 344 + i * 4, MEMORY_CLOCK // 2)
    return bytes(b)


def apu_powerplay():
    """ATOM_PPLIB_POWERPLAYTABLE (revision 6) with three states: start (one
    level), performance (two) and video decoding (one)"""
    BOOT, PERFORMANCE, UVD = 0x0008, 0x0005, 0x0400
    states = [(BOOT, [2]), (PERFORMANCE, [0, 3]), (UVD, [2])]
    st = bytes([len(states)])
    for i, (_, levels) in enumerate(states):
        st += bytes([len(levels), i] + levels)
    ck = bytes([len(APU_SCLK), 16])                     # ATOM_PPLIB_SUMO_CLOCK_INFO
    for clk, v in APU_SCLK:
        ck += struct.pack("<HBBH", clk & 0xffff, clk >> 16, v, 0) + bytes(10)
    nc = bytes([len(states), 24])                       # ATOM_PPLIB_NONCLOCK_INFO
    for cls, _ in states:
        n = bytearray(24)
        struct.pack_into("<H", n, 0, cls)
        if cls == UVD:
            struct.pack_into("<II", n, 11, 40000, 30000)    # VCLK, DCLK
        nc += bytes(n)
    size = 46 + len(st) + len(ck) + len(nc)
    b = bytearray(46)
    b[0:4] = header(size, 6, 1)
    struct.pack_into("<HHH", b, 9, 46, 46 + len(st), 46 + len(st) + len(ck))
    struct.pack_into("<H", b, 19, size)
    return bytes(b) + st + ck + nc


def atom_blob(base, dce=0, igp=0):
    """the AtomBIOS at ROM offset base: ROM header, master tables, the
    data and command tables"""
    out = bytearray()

    def place(data):
        off = base + len(out)
        out.extend(data)
        if len(out) & 1:
            out.append(0)
        return off

    msg = place(b"GPUWIN gw-avivo AtomBIOS\r\n\0")
    datas = {4: place(firmware_info(dce)), 9: place(supported_devices()), 10: place(gpio_i2c_info())}
    extra = {}
    if igp:                                             # the table's revision: 6 or 7
        datas[15] = place(apu_powerplay())
        extra[60] = (1, 4, 1)                           # ComputeMemoryEnginePLL v4: the clock, its divider
        datas[30] = place(igp_info(igp))
    cmds = {}
    for idx, (frev, crev, dw) in sorted({**commands(dce), **extra}.items()):
        code = mailbox_program(idx | (crev << 8 if crev > 1 else 0), dw)
        # ATOM_COMMON_ROM_COMMAND_TABLE_HEADER: header, ucWS, ucPS
        cmds[idx] = place(header(6 + len(code), frev, crev) + bytes([0, dw * 4]) + code)
    mdata = place(header(4 + 2 * 34, 1, 1) + b"".join(struct.pack("<H", datas.get(i, 0)) for i in range(34)))
    mcmd = place(header(4 + 2 * 81, 1, 1) + b"".join(struct.pack("<H", cmds.get(i, 0)) for i in range(81)))
    # ATOM_ROM_HEADER (36 bytes)
    hdr = bytearray(36)
    hdr[0:4] = header(36, 1, 1)
    hdr[4:8] = b"ATOM"
    struct.pack_into("<H", hdr, 0x10, msg)               # usBIOS_BootupMessageOffset
    struct.pack_into("<HH", hdr, 0x1e, mcmd, mdata)
    h = place(bytes(hdr))
    return bytes(out), h


if __name__ == "__main__":
    blob, h = atom_blob(0x8000)
    print(len(blob), hex(h))
