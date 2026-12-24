#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKNAMES.PY - the names people know the adapters by, for the GPU driver
# files: "ATI Mobility Radeon X300", "NVIDIA GeForce4 Ti 4200". The Linux
# drivers' own labels ("ATY Mach64", "amdgpudrmfb", "ATI Radeon Y`" made of the
# device ID's bytes) are not meant for a control panel.
#
# Source: pci.ids (GPL-2.0-or-later or 3-clause BSD) and, for amdgpu, libdrm's
# amdgpu.ids (MIT), which names a card by device and revision.
# GWSRC.PY calls names_c() for the devices of each driver file; as a program
# it lists the names: python3 tools/MKNAMES.PY <upstream-dir> [driver sets...]
#
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import importlib.machinery
import importlib.util
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
# the virtual adapters
MAKERS = {"1234": "QEMU", "4321": "Bochs", "1013": "Cirrus Logic", "1B36": "Red Hat", "1AF4": "Red Hat", "15AD": "VMware",
          "80EE": "VirtualBox", "1414": "Microsoft", "5333": "S3", "102B": "Matrox", "121A": "3dfx", "1023": "Trident",
          "102C": "Chips & Technologies"}
# devices pci.ids has no name for: their driver's chips
UNNAMED = {"s3": "S3 ViRGE/GX2+", "matrox": "Matrox", "tdfx": "3dfx Voodoo", "trident": "Trident", "cirrusl": "Cirrus Logic",
           "aty": "ATI Mach64", "aty128": "ATI Rage 128", "radeon": "ATI Radeon", "radeonkms": "ATI Radeon",
           "amdgpu": "AMD Radeon", "i740": "Intel740", "i810": "Intel i810 Graphics", "intelfb": "Intel Graphics",
           "i915": "Intel Graphics", "xe": "Intel Arc Graphics", "riva": "NVIDIA RIVA", "nvidia": "NVIDIA GeForce", "nouveau": "NVIDIA GeForce"}
MAXLEN = 63                             # the drivers' name fields have 64 bytes


def _load(name, path):
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    loader.exec_module(mod)
    return mod


def shorten(s):
    """at most MAXLEN characters, cut where a list of models or a word ends"""
    if len(s) <= MAXLEN:
        return s
    c = s[:MAXLEN + 1]
    k = max(c.rfind("/"), c.rfind(" "))
    return c[:k].rstrip(" /,-(") if k > 20 else s[:MAXLEN]


def nice(vendor, name):
    """a pci.ids device name ("RV350 [Radeon 9550]") as the maker sells it, the
    chip behind it: "ATI Radeon 9550 (RV350)\""""
    m = re.search(r"\[([^\]]+)\]", name)
    s = m.group(1) if m else name
    chip = re.sub(r"\s+", " ", name[:m.start()]).strip() if m else ""
    s = s.replace("\u00ae", "").replace("\u2122", "").replace("(R)", "").replace("(TM)", "")
    s = s.encode("ascii", "ignore").decode()
    s = re.sub(r"\s+", " ", re.sub(r"\s*\((Secondary|rev [^)]*)\)", "", s)).strip()
    s = s.replace(" / ", "/")
    s = re.sub(r"^Geforce", "GeForce", s)
    if vendor == "1002":
        if not re.match(r"(ATI|AMD)\b", s):
            # the ATI name ended with the Radeon HD 5000 (2010)
            amd = re.match(r"(Radeon|Mobility Radeon|FirePro|FireStream|Instinct) (HD [6789]|R[3579X] |RX|Pro\b|[56]\d\d\b|VII|[SWDR]\d{3,4}|"
                           r"V[3-9]\d{3}\b|MI)", s) or s.startswith(("Radeon Pro", "Radeon RX", "FirePro", "Steam Deck"))
            s = ("AMD " if amd else "ATI ") + s
        s = s.replace("Mach64", "Mach64").replace("ATI Rage 128 (Rage 4) series", "ATI Rage 128")
    elif vendor == "8086":
        if not s.startswith("Intel"):
            s = "Intel " + s
        s = s.replace(" Integrated Graphics Controller", " Graphics").replace(" Express Graphics", " Express Graphics")
        s = s.replace("Graphics Media Accelerator 500 Graphics", "Graphics Media Accelerator 500")
        s = re.sub(r"Processors? Integrated Graphics$", "Processor Graphics", s)
    elif vendor in ("10DE", "12D2"):
        if not re.match(r"NVIDIA|nVidia", s, re.I):
            s = "NVIDIA " + s
    elif vendor in ("5333", "102B", "121A", "1023", "102C", "1013"):
        s = re.sub(r"^(86c\S+|MGA \S+|GD \S+) (?=\S)", "", s) if m is None else s
        if not s.lower().startswith(MAKERS[vendor].lower()):
            s = MAKERS[vendor] + " " + s
    s = shorten(s)
    if re.fullmatch(r"[A-Za-z0-9/ .+-]{2,24}", chip) and chip.lower() not in s.lower() and len(s) + len(chip) + 3 <= MAXLEN:
        s += " (%s)" % chip
    return s


def amd_ids(up):
    """(device, revision) -> name of libdrm's list"""
    r = {}
    p = os.path.join(up, "libdrm", "data", "amdgpu.ids")
    if os.path.exists(p):
        for line in open(p, encoding="utf-8", errors="replace"):
            f = [x.strip() for x in line.split(",\t" if ",\t" in line else ",")]
            if len(f) == 3 and re.fullmatch(r"[0-9A-Fa-f]{4}", f[0]) and re.fullmatch(r"[0-9A-Fa-f]{1,2}", f[1]):
                r[(f[0].upper(), int(f[1], 16))] = shorten(re.sub(r"\s+", " ", f[2].encode("ascii", "ignore").decode()))
    return r


def table(up, dsets):
    """[(vendor, device, revision or -1, name)] sorted, the exact revisions first"""
    mkinf = _load("mkinf", os.path.join(ROOT, "tools", "MKINF.PY"))
    names = mkinf.pci_names(up)
    own = {}
    for d in dsets:
        for v, dev, n in mkinf.gwsrc.DRIVERS[d].get("inf_ids", []):
            own[(v.upper(), dev.upper()[:4])] = "%s %s" % (MAKERS.get(v.upper(), ""), re.sub(r" \(.*\)$", "", n))
    out = {}
    devs = {(v, d[:4]): s for v, d, _n, s in mkinf.raw_devices(up, dsets)}
    for (v, d), s in devs.items():
        n = own.get((v, d)) or (nice(v, names[(v, d)]) if (v, d) in names else "%s (device %s)" % (UNNAMED.get(s, s), d))
        out[(v, d, -1)] = shorten(n.encode("ascii", "ignore").decode().strip())
    if "amdgpu" in dsets:
        for (d, rev), n in amd_ids(up).items():
            if ("1002", d) in devs:
                out[("1002", d, rev)] = n
    return [(v, d, r, n) for (v, d, r), n in sorted(out.items(), key=lambda x: (x[0][0], x[0][1], x[0][2] < 0, x[0][2]))]


def names_c(up, dsets):
    t = table(up, dsets)
    text, ofs = "", {}
    rows = []
    for v, d, r, n in t:
        if n not in ofs:
            ofs[n] = len(text.replace("\\0", "0").replace("\n", ""))
            ofs[n] = sum(len(x) + 1 for x in ofs if x != n)
        rows.append("\t{ 0x%s, 0x%s, %d, %d },\t/* %s */" % (v.lower(), d.lower(), r, ofs[n], n.replace("*/", "* /")))
    c = "/* made by tools/MKNAMES.PY from pci.ids and libdrm's amdgpu.ids */\n#include \"GWNAMES.H\"\n\n"
    c += "const struct gw_name gw_names[] = {\n" + "\n".join(rows) + ("\n" if rows else "") + "\t{ 0, 0, 0, 0 }\n};\n"
    c += "const unsigned int gw_names_n = %d;\nconst char gw_names_text[] =\n" % len(rows)
    c += "\n".join('\t"%s\\0"' % n.replace("\\", "\\\\").replace('"', '\\"') for n in ofs) + ('\n\t"";\n' if ofs else '\t"";\n')
    return c


if __name__ == "__main__":
    for row in table(sys.argv[1], sys.argv[2:] or ["aty", "aty128", "radeon", "radeonkms", "amdgpu", "i740", "i810",
                                                    "intelfb", "i915", "xe", "riva", "nvidia", "nouveau", "bochs", "cirrus",
                                                    "qxl", "virtio"]):
        print("%s:%s %s  %s" % (row[0], row[1], "  " if row[2] < 0 else "%02X" % row[2], row[3]))
