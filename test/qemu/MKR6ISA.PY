#!/usr/bin/env python3
# GPUWIN - makes gw_avivo_r6isa.h, the ALU instructions of the R600 family
# (R600 to Cayman), from the table of Mesa's r600 driver.
#
# usage: MKR6ISA.PY <mesa>/src/gallium/drivers/r600/r600_isa.c
#
# Copyright (C) 2026 ages2001. Licensed under the GNU General Public License,
# version 2.
import os
import re
import sys

ROW = re.compile(r'\{"(\w+)",\s*(\d),\s*\{\s*([^}]*)\},\s*\{\s*([^}]*)\},\s*([^}]*)\}')
SLOT = {"0": 0, "AF_V": 1, "AF_S": 2, "AF_VS": 3, "AF_4V": 1, "AF_2V": 1}


def main():
    text = open(sys.argv[1]).read()
    text = text[text.index("r600_alu_op_table"):text.index("fetch_op_table")]
    names, tab = [], {}
    for name, src, opc, slots, flags in ROW.findall(text):
        if "AF_LDS" in flags:
            continue
        opc = [int(x, 0) for x in opc.split(",") if x.strip()]
        slots = [SLOT[x.strip()] for x in slots.split(",") if x.strip()]
        names.append(name)
        f = sum(v << (2 * i) for i, v in enumerate(slots))
        f |= 0x100 if "AF_INT_DST" in flags or "AF_UINT_DST" in flags or "AF_PRED" in flags or "AF_KILL" in flags else 0
        for c in range(2):
            if opc[c] >= 0:
                tab[(c, int(src) == 3, opc[c])] = (name, f)
    out = ["/* ALU instructions of the R600 family: made by MKR6ISA.PY from the opcode",
           " * table of Mesa's r600 driver (MIT licence, copyright 2012 Vadim Girlin),",
           " * do not edit. Slots: two bits for R600, R700, Evergreen and Cayman each",
           " * (1 the vector units, 2 the scalar unit); 0x100: an integer result. */", "",
           "enum {", "    R6A_NONE,"]
    out += ["    R6A_%s," % n for n in names]
    out += ["};", "", "struct r6_alu_op {", "    uint16_t op, flags;", "};", ""]
    for three in (False, True):
        out.append("/* [0 R600 and R700, 1 Evergreen and Cayman] */")
        out.append("static const struct r6_alu_op r6_alu_op%d[2][%d] = {" % (3 if three else 2, 32 if three else 256))
        for c in range(2):
            out.append("    {")
            out += ["        [0x%02x] = { R6A_%s, 0x%03x }," % (k[2], v[0], v[1])
                    for k, v in sorted(tab.items()) if k[0] == c and k[1] == three]
            out.append("    },")
        out += ["};", ""]
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "gw_avivo_r6isa.h"), "w", newline="") as f:
        f.write("\n".join(out))


main()
