#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# ELF2COFF.PY - turn an x86-64 ELF relocatable object into a PE-COFF one for
# the amd64 NT driver (src/COMMON/NT/BUILD.PY).
#
# The Linux code is built by the Linux GCC (LP64: long is 64 bits, as the
# Linux sources expect) with -mabi=ms -fpie and every symbol hidden
# (src/COMMON/NT/LIB/GWHIDDEN.H), then linked by the MinGW linker into gpuwin.sys.
# objcopy cannot be used for the conversion: it writes R_X86_64_PC32 as
# IMAGE_REL_AMD64_ADDR32 and points relocations at the wrong symbols (the
# file symbol, string labels), so the driver read and wrote wild addresses.
#
# Sections: every allocated one except .note*, .comment and .eh_frame, under
# its own name, ".rodata*" as ".rdata$<rest>" (the linker merges them);
# alignment and flags from the ELF section.
# Symbols: section symbols, local and global functions and data, undefined
# references. Relocations:
#
#   R_X86_64_PC32, R_X86_64_PLT32  ->  IMAGE_REL_AMD64_REL32, the field
#                                      holding the addend + 4
#   R_X86_64_64                    ->  IMAGE_REL_AMD64_ADDR64, the addend
#   R_X86_64_(REX_)GOTPCRELX       ->  relaxed as a static link does it
#                                      ("mov sym@GOTPCREL(%rip), r" becomes
#                                      "lea sym(%rip), r"; an indirect call
#                                      or jump a direct one), then REL32
#
# Anything else (32-bit absolute addresses, other GOT forms) cannot be loaded
# above 4 GB, where x64 Windows puts drivers, and stops the build.
#
# Usage: python3 tools/ELF2COFF.PY <elf-object> <coff-object>

import struct
import sys

SHT_PROGBITS, SHT_SYMTAB, SHT_RELA, SHT_NOBITS = 1, 2, 4, 8
SHF_WRITE, SHF_ALLOC, SHF_EXECINSTR = 1, 2, 4
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION, STT_FILE = 0, 1, 2, 3, 4
SHN_UNDEF, SHN_ABS, SHN_COMMON = 0, 0xfff1, 0xfff2

R_64, R_PC32, R_PLT32, R_GOTPCRELX, R_REX_GOTPCRELX = 1, 2, 4, 41, 42
NAMES = {3: "GOT32", 9: "GOTPCREL", 10: "32", 11: "32S", 24: "PC64"}

REL_ADDR64, REL_REL32 = 1, 4
SCN_CODE, SCN_IDATA, SCN_UDATA = 0x20, 0x40, 0x80
SCN_EXEC, SCN_READ, SCN_WRITE = 0x20000000, 0x40000000, 0x80000000
SCN_NRELOC_OVFL = 0x01000000
C_EXT, C_STAT = 2, 3


class Fail(Exception):
    pass


def cstr(d, off):
    return d[off:d.index(b"\0", off)].decode()


def convert(elf, name=""):
    e = elf
    if e[:4] != b"\x7fELF" or e[4] != 2 or struct.unpack_from("<H", e, 0x12)[0] != 62:
        raise Fail("not an x86-64 ELF object")
    shoff, = struct.unpack_from("<Q", e, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", e, 0x3a)
    sh = []
    for i in range(shnum):
        f = struct.unpack_from("<IIQQQQIIQQ", e, shoff + i * shentsize)
        sh.append(dict(name=f[0], type=f[1], flags=f[2], off=f[4], size=f[5], link=f[6], info=f[7],
                       align=f[8], entsize=f[9]))
    for s in sh:
        s["name"] = cstr(e, sh[shstrndx]["off"] + s["name"])

    # the sections kept, in order: COFF numbers from 1
    secno = {}
    out = []
    for i, s in enumerate(sh):
        if not s["flags"] & SHF_ALLOC or s["type"] not in (SHT_PROGBITS, SHT_NOBITS):
            continue
        n = s["name"]
        if n.startswith(".note") or n in (".comment", ".eh_frame"):
            continue
        if n.startswith(".rodata"):
            rest = n[len(".rodata"):].replace(".", "_")
            n = ".rdata" + ("$" + rest if rest else "")
        if s["type"] == SHT_NOBITS:
            ch = SCN_UDATA | SCN_READ | SCN_WRITE
            data = None
        else:
            if s["flags"] & SHF_EXECINSTR:
                ch = SCN_CODE | SCN_EXEC | SCN_READ
            elif s["flags"] & SHF_WRITE:
                ch = SCN_IDATA | SCN_READ | SCN_WRITE
            else:
                ch = SCN_IDATA | SCN_READ
            data = bytearray(e[s["off"]:s["off"] + s["size"]])
        a = max(1, s["align"])
        lg = min(a.bit_length() - 1, 13)
        ch |= (lg + 1) << 20
        secno[i] = len(out) + 1
        out.append(dict(name=n, ch=ch, size=s["size"], data=data, relocs=[]))

    # symbols
    symtab = next((s for s in sh if s["type"] == SHT_SYMTAB), None)
    syms = []           # ELF index -> COFF index
    coff_syms = []      # (name, value, section number, class)
    if symtab:
        strtab = sh[symtab["link"]]["off"]
        for k in range(symtab["size"] // 24):
            st_name, info, other, shndx, value, size = struct.unpack_from("<IBBHQQ", e, symtab["off"] + 24 * k)
            typ, bind = info & 15, info >> 4
            nm = cstr(e, strtab + st_name) if st_name else ""
            if k == 0 or typ == STT_FILE:
                syms.append(None)
                continue
            if shndx == SHN_COMMON:
                raise Fail("common symbol %s (build with -fno-common)" % nm)
            if typ == STT_SECTION:
                if shndx not in secno:
                    syms.append(None)
                    continue
                nm = out[secno[shndx] - 1]["name"]
                syms.append(len(coff_syms))
                coff_syms.append((nm, 0, secno[shndx], C_STAT))
                continue
            if shndx == SHN_UNDEF:
                syms.append(len(coff_syms))
                coff_syms.append((nm, 0, 0, C_EXT))
                continue
            if shndx == SHN_ABS:
                syms.append(len(coff_syms))
                coff_syms.append((nm, value, 0xffff, C_STAT if bind == STB_LOCAL else C_EXT))
                continue
            if shndx not in secno:
                syms.append(None)      # in a section not kept (debug, notes)
                continue
            syms.append(len(coff_syms))
            # locals keep a name of their own, so that two files' statics
            # never meet; the linker does not merge C_STAT names
            coff_syms.append((nm, value, secno[shndx], C_STAT if bind == STB_LOCAL else C_EXT))

    # relocations
    for rs in sh:
        if rs["type"] != SHT_RELA or rs["info"] not in secno:
            continue
        o = out[secno[rs["info"]] - 1]
        d = o["data"]
        for k in range(rs["size"] // 24):
            off, info, addend = struct.unpack_from("<QQq", e, rs["off"] + 24 * k)
            typ, si = info & 0xffffffff, info >> 32
            ci = syms[si] if si < len(syms) else None
            if ci is None:
                raise Fail("relocation at %s+%x against a symbol not kept" % (o["name"], off))
            if typ in (R_GOTPCRELX, R_REX_GOTPCRELX):
                op, modrm = d[off - 2], d[off - 1]
                if op == 0x8b and modrm & 0xc7 == 0x05:          # mov m, r -> lea m, r
                    d[off - 2] = 0x8d
                elif op == 0xff and modrm == 0x15:               # call *m -> addr32 call rel32
                    d[off - 2], d[off - 1] = 0x67, 0xe8
                elif op == 0xff and modrm == 0x25:               # jmp *m -> jmp rel32; nop
                    d[off - 2], d[off + 3] = 0xe9, 0x90
                    off -= 1
                else:
                    raise Fail("GOT load %02x %02x at %s+%x cannot be relaxed" % (op, modrm, o["name"], off))
                typ = R_PC32
            if typ in (R_PC32, R_PLT32):
                struct.pack_into("<i", d, off, addend + 4)
                o["relocs"].append((off, ci, REL_REL32))
            elif typ == R_64:
                struct.pack_into("<q", d, off, addend)
                o["relocs"].append((off, ci, REL_ADDR64))
            else:
                raise Fail("relocation R_X86_64_%s at %s+%x cannot be loaded above 4 GB (build with -fpie)"
                           % (NAMES.get(typ, str(typ)), o["name"], off))

    # the COFF file: header, section table, raw data and relocations, symbols, strings
    strings = bytearray(b"\0\0\0\0")

    def name8(n, section):
        b = n.encode()
        if len(b) <= 8:
            return b.ljust(8, b"\0")
        at = len(strings)
        strings.extend(b + b"\0")
        if section:
            return ("/%d" % at).encode().ljust(8, b"\0")
        return struct.pack("<II", 0, at)

    nsec = len(out)
    pos = 20 + 40 * nsec
    body = bytearray()
    heads = []
    for o in out:
        rel = o["relocs"]
        praw = prel = 0
        if o["data"] is not None:
            praw = pos + len(body)
            body += o["data"]
            body += bytes(-len(body) % 4)
        if rel:
            prel = pos + len(body)
            n = len(rel)
            ch = o["ch"]
            if n >= 0xffff:
                ch |= SCN_NRELOC_OVFL
                body += struct.pack("<IIH", n + 1, 0, 0)
            for off, ci, t in rel:
                body += struct.pack("<IIH", off, ci, t)
            body += bytes(-len(body) % 4)
            o["ch"] = ch
        heads.append((o, praw, prel, min(len(rel) + (1 if len(rel) >= 0xffff else 0), 0xffff)))
    symoff = pos + len(body)
    syms_b = bytearray()
    for nm, value, sec, cls in coff_syms:
        syms_b += name8(nm, False) + struct.pack("<IhHBB", value & 0xffffffff, sec if sec != 0xffff else -1,
                                                 0x20 if cls == C_EXT and sec > 0 and
                                                 out[sec - 1]["ch"] & SCN_CODE else 0, cls, 0)
    sect_b = bytearray()
    for o, praw, prel, nrel in heads:
        sect_b += name8(o["name"], True) + struct.pack("<IIIIIIHHI", 0, 0, o["size"],
                                                       praw, prel, 0, nrel, 0, o["ch"])
    struct.pack_into("<I", strings, 0, len(strings))
    hdr = struct.pack("<HHIIIHH", 0x8664, nsec, 0, symoff, len(coff_syms), 0, 0)
    return bytes(hdr + sect_b + body + syms_b + strings)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    try:
        data = convert(open(src, "rb").read(), src)
    except Fail as x:
        sys.exit("%s: %s" % (src, x))
    open(dst, "wb").write(data)


if __name__ == "__main__":
    main()
