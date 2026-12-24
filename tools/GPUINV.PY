#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# GPUINV.PY - build the GPUWIN device inventory from Linux kernel sources.
#
# Usage: python3 GPUINV.PY <linux-src> <FAMILY.CSV> <GPUIDS.CSV out> <GPULIST.MD out>
#
# Reads the PCI ID tables of every x86 display driver that GPUWIN ports
# (fbdev and DRM), maps each ID to a family row of FAMILY.CSV and writes a
# chronological (oldest to newest) family list plus a flat PCI ID list.

import csv
import os
import re
import sys

# set by main(), or by a tool that imports this module (tools/MKINF.PY)
LINUX = FAMCSV = IDSOUT = MDOUT = None

FBDEV = {
    "drivers/video/fbdev/arkfb.c": "arkfb",
    "drivers/video/fbdev/asiliantfb.c": "asiliantfb",
    "drivers/video/fbdev/aty/aty128fb.c": "aty128fb",
    "drivers/video/fbdev/aty/atyfb_base.c": "atyfb",
    "drivers/video/fbdev/cirrusfb.c": "cirrusfb",
    "drivers/video/fbdev/cyber2000fb.c": "cyber2000fb",
    "drivers/video/fbdev/geode/gx1fb_core.c": "gx1fb",
    "drivers/video/fbdev/geode/gxfb_core.c": "gxfb",
    "drivers/video/fbdev/geode/lxfb_core.c": "lxfb",
    "drivers/video/fbdev/i740fb.c": "i740fb",
    "drivers/video/fbdev/i810/i810_main.c": "i810fb",
    "drivers/video/fbdev/kyro/fbdev.c": "kyrofb",
    "drivers/video/fbdev/matrox/matroxfb_base.c": "matroxfb",
    "drivers/video/fbdev/neofb.c": "neofb",
    "drivers/video/fbdev/pm2fb.c": "pm2fb",
    "drivers/video/fbdev/pm3fb.c": "pm3fb",
    "drivers/video/fbdev/riva/fbdev.c": "rivafb",
    "drivers/video/fbdev/s3fb.c": "s3fb",
    "drivers/video/fbdev/savage/savagefb_driver.c": "savagefb",
    "drivers/video/fbdev/sis/sis_main.h": "sisfb",
    "drivers/video/fbdev/sm712fb.c": "sm712fb",
    "drivers/video/fbdev/sstfb.c": "sstfb",
    "drivers/video/fbdev/tdfxfb.c": "tdfxfb",
    "drivers/video/fbdev/tridentfb.c": "tridentfb",
    "drivers/video/fbdev/via/via-core.c": "viafb",
    "drivers/video/fbdev/vt8623fb.c": "vt8623fb",
    "drivers/staging/sm750fb/sm750.c": "sm750fb",
}

OTHER_DRM = {
    "drivers/gpu/drm/ast/ast_drv.c": "drm:ast",
    "drivers/gpu/drm/mgag200/mgag200_drv.c": "drm:mgag200",
    "drivers/gpu/drm/gma500/psb_drv.c": "drm:gma500",
    "drivers/gpu/drm/hisilicon/hibmc/hibmc_drm_drv.c": "drm:hibmc",
    "drivers/gpu/drm/vmwgfx/vmwgfx_drv.c": "drm:vmwgfx",
    "drivers/gpu/drm/tiny/bochs.c": "drm:bochs",
    "drivers/gpu/drm/tiny/cirrus-qemu.c": "drm:cirrus-qemu",
    "drivers/gpu/drm/vboxvideo/vbox_drv.c": "drm:vboxvideo",
    "drivers/gpu/drm/qxl/qxl_drv.c": "drm:qxl",
    "drivers/gpu/drm/hyperv/hyperv_drm_drv.c": "drm:hyperv",
}

# Driver-local wrapper macros that expand to a whole table entry.
# radeonfb: CHIP_DEF(id, family, flags) is PCI_DEVICE(PCI_VENDOR_ID_ATI, id)
WRAPPERS = {"CHIP": 0x1013, "AST_VGA_DEVICE": 0x1A03, "CHIP_DEF": 0x1002}

# Tables in the files above that describe host bridges or companion chips.
SKIP_TABLES = {"intel_82437"}

DEFINE_RE = re.compile(r"^\s*#\s*define\s+(\w+)\s+(\(?\s*0[xX][0-9a-fA-F]+\s*\)?|\(?\s*\d+\s*\)?)\s*(?:/[*/].*)?$")


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def load_defines(paths):
    d = {}
    for p in paths:
        if not os.path.isfile(p):
            continue
        for line in read(p).splitlines():
            m = DEFINE_RE.match(line)
            if m:
                tok = m.group(2).strip("() ")
                try:
                    d[m.group(1)] = int(tok, 0)
                except ValueError:
                    d[m.group(1)] = int(tok, 10)
    return d


BASE_DEFS = None


def base_defs():
    """pci_ids.h and include/video/*.h, read on first use"""
    global BASE_DEFS
    if BASE_DEFS is None:
        BASE_DEFS = load_defines(
            [os.path.join(LINUX, "include/linux/pci_ids.h")]
            + [os.path.join(LINUX, "include/video", n)
               for n in sorted(os.listdir(os.path.join(LINUX, "include/video")))])
    return BASE_DEFS


def resolve(tok, defs):
    tok = tok.strip().strip("()").strip()
    if re.fullmatch(r"0[xX][0-9a-fA-F]+|\d+", tok):
        return int(tok, 0)
    if tok in defs:
        return defs[tok]
    if tok in base_defs():
        return base_defs()[tok]
    return None


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def tables(text):
    """Yield (name, body) of every pci_device_id array in text."""
    for m in re.finditer(r"pci_device_id\s+(\w+)\s*\[\s*\w*\s*\]\s*[^=;{]*=\s*\{", text):
        start = m.end()
        depth, i = 1, start
        while depth and i < len(text):
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
            i += 1
        yield m.group(1), text[start:i - 1]


def entries(body):
    depth, cur, out = 0, "", []
    for ch in body:
        if ch == "{":
            depth += 1
            if depth == 1:
                cur = ""
                continue
        elif ch == "}":
            depth -= 1
            if depth == 0:
                out.append(cur)
                continue
        if depth >= 1:
            cur += ch
    return out


def parse_entry(e, defs):
    e = " ".join(e.split())
    m = re.search(r"PCI_VDEVICE\(\s*(\w+)\s*,\s*([\w()]+)\s*\)", e)
    if m:
        return resolve("PCI_VENDOR_ID_" + m.group(1), defs), resolve(m.group(2), defs)
    m = re.search(r"PCI_DEVICE(?:_SUB)?\(\s*([\w()]+)\s*,\s*([\w()]+)", e)
    if m:
        return resolve(m.group(1), defs), resolve(m.group(2), defs)
    m = re.search(r"\.vendor\s*=\s*([\w()]+).*?\.device\s*=\s*([\w()]+)", e)
    if m:
        return resolve(m.group(1), defs), resolve(m.group(2), defs)
    parts = [p.strip() for p in e.split(",")]
    if len(parts) >= 2:
        return resolve(parts[0], defs), resolve(parts[1], defs)
    return None, None


def pci_ids_from_file(rel):
    path = os.path.join(LINUX, rel)
    d = os.path.dirname(path)
    local = [os.path.join(d, n) for n in sorted(os.listdir(d)) if n.endswith(".h")]
    defs = load_defines(local + [path])
    text = strip_comments(read(path))
    wanted = set(re.findall(r"\.id_table\s*=\s*(\w+)", text))
    found = []
    for name, body in tables(text):
        if name in SKIP_TABLES or (wanted and name not in wanted):
            continue
        for e in entries(body):
            v, dev = parse_entry(e, defs)
            if v is not None and dev is not None and v not in (0, 0xFFFFFFFF) and dev != 0xFFFFFFFF:
                found.append((v, dev))
        for macro, vend in WRAPPERS.items():
            for tok in re.findall(r"\b" + macro + r"\(\s*(\w+)", body):
                dev = resolve(tok, defs)
                if dev is not None:
                    found.append((vend, dev))
    return found


def intel_ids():
    text = read(os.path.join(LINUX, "include/drm/intel/pciids.h"))
    text = re.sub(r"\\\n", " ", text)
    macros = {}
    for m in re.finditer(r"#define\s+INTEL_(\w+)_IDS\(MACRO__, \.\.\.\)(.*)", text):
        items = []
        for it in re.finditer(r"MACRO__\(\s*(0x[0-9a-fA-F]+)|INTEL_(\w+)_IDS\(MACRO__", m.group(2)):
            items.append(int(it.group(1), 16) if it.group(1) else it.group(2))
        macros[m.group(1)] = items

    def expand(name, leaf=None):
        out = []
        for it in macros.get(name, []):
            if isinstance(it, int):
                out.append((it, name))
            else:
                out.extend(expand(it))
        return out

    users = {}
    for drv, rel in (("i915", "drivers/gpu/drm/i915/i915_pci.c"), ("xe", "drivers/gpu/drm/xe/xe_pci.c")):
        src = read(os.path.join(LINUX, rel))
        for name in re.findall(r"INTEL_(\w+)_IDS\(\s*INTEL_(?:VGA|PCI)_DEVICE", src):
            for dev, leaf in expand(name):
                users.setdefault((dev, leaf), set()).add(drv)
    return users


def intel_family(leaf, keys):
    best = None
    for k in keys:
        if leaf == k or (leaf.startswith(k) and (len(leaf) == len(k) or leaf[len(k)] in "_0123456789")):
            if best is None or len(k) > len(best):
                best = k
    return best


def main():
    global LINUX, FAMCSV, IDSOUT, MDOUT
    LINUX, FAMCSV, IDSOUT, MDOUT = sys.argv[1:5]
    fam = list(csv.DictReader(open(FAMCSV, encoding="utf-8")))
    famkeys = {r["key"] for r in fam}
    ids = []  # (vendor, device, key, driver, detail)
    unmapped = []

    for rel, drv in FBDEV.items():
        for v, dev in pci_ids_from_file(rel):
            if drv == "rivafb" and v != 0x12D2:
                continue  # TNT and newer belong to nouveau
            ids.append((v, dev, "fbdev:" + drv, drv, ""))
    ids.append((0x126F, 0x0501, "fbdev:sm501fb", "sm501fb", "mfd/sm501"))
    ids.append((0x1AF4, 0x1050, "drm:virtio", "virtio-gpu", "virtio bus"))
    ids.append((0x1414, 0x5353, "drm:hyperv", "hyperv_drm", "VMBus; PCI legacy VGA"))

    for rel, key in OTHER_DRM.items():
        for v, dev in pci_ids_from_file(rel):
            ids.append((v, dev, key, key.split(":")[1], ""))

    rtext = read(os.path.join(LINUX, "include/drm/drm_pciids.h"))
    amd_si_cik = {"TAHITI", "PITCAIRN", "VERDE", "OLAND", "HAINAN", "BONAIRE",
                  "HAWAII", "KAVERI", "KABINI", "MULLINS"}
    radeon_seen = set()
    for m in re.finditer(r"\{0x([0-9a-fA-F]+),\s*0x([0-9a-fA-F]+),[^}]*?CHIP_(\w+)", rtext):
        chip = m.group(3)
        key = ("amdgpu:" if chip in amd_si_cik else "radeon:") + chip
        dev = int(m.group(2), 16)
        radeon_seen.add(dev)
        ids.append((int(m.group(1), 16), dev, key, "radeon", chip))

    atext = read(os.path.join(LINUX, "drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c"))
    for m in re.finditer(r"PCI_DEVICE\(0x1002,\s*0x([0-9a-fA-F]+)\)[^}]*?CHIP_(\w+)", atext):
        dev = int(m.group(1), 16)
        drv = "amdgpu+radeon" if dev in radeon_seen else "amdgpu"
        ids.append((0x1002, dev, "amdgpu:" + m.group(2), drv, m.group(2)))
    ids = [i for i in ids if not (i[3] == "radeon" and i[2].startswith("amdgpu:"))]

    ikeys = [k.split(":", 1)[1] for k in famkeys if k.startswith("intel:")]
    for (dev, leaf), drvs in sorted(intel_ids().items()):
        f = intel_family(leaf, ikeys)
        if f is None:
            unmapped.append(("intel", leaf))
            continue
        ids.append((0x8086, dev, "intel:" + f, "+".join(sorted(drvs)), leaf))

    ntext = read(os.path.join(LINUX, "drivers/gpu/drm/nouveau/nvkm/engine/device/base.c"))
    names = dict(re.findall(r"\n(nv[0-9a-f]+)_chipset = \{\s*\.name = \"([^\"]+)\"", ntext))
    nv_chips = {}
    for chip, sym in re.findall(r"case 0x([0-9a-f]+): device->chip = &(nv[0-9a-f]+)_chipset", ntext):
        nv_chips.setdefault(names.get(sym, sym), []).append(int(chip, 16))

    for v, dev, key, drv, det in ids:
        if key not in famkeys:
            unmapped.append((key, "%04X:%04X" % (v, dev)))

    order = {r["key"]: n for n, r in enumerate(fam)}
    fam_sorted = sorted(fam, key=lambda r: (priority(r), int(r["year"]), order[r["key"]]))
    rank = {r["key"]: n for n, r in enumerate(fam_sorted)}
    ids = sorted(set(ids), key=lambda i: (rank.get(i[2], 9999), i[0], i[1]))

    with open(IDSOUT, "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f, lineterminator="\r\n")
        w.writerow(["vendor", "device", "family", "linux", "detail"])
        for v, dev, key, drv, det in ids:
            w.writerow(["%04X" % v, "%04X" % dev, key, drv, det])

    count = {}
    for i in ids:
        count[i[2]] = count.get(i[2], 0) + 1

    tiers = {"F": "fbdev 2D", "K": "DRM/KMS", "V": "virtual", "U": "USB display", "C": "compute only"}
    out = []
    out.append("# GPUWIN device families, in implementation order")
    out.append("")
    out.append("Intel, AMD/ATI and NVIDIA families come first, oldest to newest; the other vendors")
    out.append("follow, also oldest to newest.")
    out.append("")
    out.append("Generated by `tools/GPUINV.PY` from Linux %s, Mesa and the curated `data/FAMILY.CSV`." % kver())
    out.append("Years are first-release years and approximate. `IDs` counts PCI device IDs found in the Linux")
    out.append("tables (`data/GPUIDS.CSV`); nouveau and AMD IP-discovery parts are matched by PCI class instead.")
    out.append("")
    out.append("Tiers: F = fbdev-based 2D driver, K = DRM/KMS driver, V = virtual GPU, U = USB display,")
    out.append("C = compute-only part without a display engine (lowest priority).")
    out.append("")
    out.append("| # | Year | Vendor | Family | Linux | OpenGL (Mesa) | Vulkan | Emulation | Tier | IDs |")
    out.append("|---|------|--------|--------|-------|---------------|--------|-----------|------|-----|")
    split_done = False
    for n, r in enumerate(fam_sorted, 1):
        k = r["key"]
        if priority(r) and not split_done:
            out.append("| | | | **Other vendors** | | | | | | |")
            split_done = True
        idc = count.get(k, 0)
        if k.startswith("nouveau:"):
            chips = nv_chips.get(k.split(":", 1)[1], [])
            idc = "class (NV%s)" % ",".join("%02X" % c for c in chips) if chips else "class"
        elif k.startswith("amdgpu:IPD-"):
            idc = "class"
        elif r["tier"] == "U":
            idc = "USB"
        fam_txt = r["family"].replace("|", "/")
        if r["notes"]:
            fam_txt += " - " + r["notes"]
        out.append("| %d | %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            n, r["year"], r["vendor"], fam_txt, r["linux"], r["gl"], r["vk"],
            r["emul"], r["tier"], idc))
    out.append("")
    out.append("Totals: %d families, %d PCI IDs listed." % (len(fam_sorted), len(ids)))
    if unmapped:
        out.append("")
        out.append("Unmapped entries (need a FAMILY.CSV row): " + ", ".join(sorted({"%s %s" % u for u in unmapped})))
    with open(MDOUT, "w", encoding="utf-8", newline="") as f:
        f.write("\r\n".join(out) + "\r\n")

    print("families", len(fam_sorted), "ids", len(ids), "unmapped", len(unmapped))
    for u in sorted(set(unmapped))[:40]:
        print("UNMAPPED", u)
    zero = [r["key"] for r in fam_sorted if count.get(r["key"], 0) == 0
            and not r["key"].startswith(("nouveau:", "amdgpu:IPD-"))]
    print("families without IDs:", zero)


PRIORITY_VENDORS = ("Intel", "AMD", "ATI", "NVIDIA")


def priority(r):
    """0 for Intel, AMD/ATI and NVIDIA families (done first), 1 for the rest."""
    v = r["vendor"].replace("/", " ").replace("(", " ").split()
    return 0 if any(x in PRIORITY_VENDORS for x in v) else 1


def kver():
    mk = read(os.path.join(LINUX, "Makefile")) if os.path.isfile(os.path.join(LINUX, "Makefile")) else ""
    v = dict(re.findall(r"^(VERSION|PATCHLEVEL|SUBLEVEL) = (\d+)", mk, flags=re.M))
    return "%s.%s" % (v.get("VERSION", "?"), v.get("PATCHLEVEL", "?")) if v else "7.3"


if __name__ == "__main__":
    main()
