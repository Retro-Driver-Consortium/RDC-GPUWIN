#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKINF.PY - installation files of GPUWIN:
#   WIN3X\WIN31\OEMSETUP.INF Windows 3.1, Windows for Workgroups 3.1/3.11
#   WIN9X\GPUWIN.INF         Windows 95, 98, ME
#   NT\NT3X\OEMSETUP.INF    Windows NT 3.1, 3.5, 3.51
#   NT\NT4\GPUWIN.INF       Windows NT 4.0
#   2KXP\I386\GPUWIN.INF    Windows 2000, XP, Server 2003 (x86)
#   2KXP\AMD64\GPUWIN.INF   Windows XP x64, Server 2003 x64
# Only the PCI IDs of the drivers GPUWIN builds are listed (data/GPUIDS.CSV),
# named after pci.ids. Usage: python3 tools/MKINF.PY <upstream-dir> <out-dir>

import csv
import importlib.machinery
import os
import sys
import importlib.util


def _load(name, path):
    """a tool module of GPUWIN (upper-case .PY names need an explicit loader)"""
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
gwsrc = _load("gwsrc", os.path.join(ROOT, "tools", "GWSRC.PY"))

VERSION = "0.1.0"
DATE = "12/19/2026"

# Linux driver of each driver set GPUWIN builds
DSET_LINUX = {"aty": "atyfb", "aty128": "aty128fb", "radeon": "radeonfb", "riva": "rivafb",
              "nvidia": "nvidiafb", "i740": "i740fb", "i810": "i810fb",
              "intelfb": "intelfb", "i915": "i915", "xe": "xe", "radeonkms": "radeon", "nouveau": "nouveau",
              "amdgpu": "amdgpu", "s3": "s3fb", "matrox": "matroxfb", "tdfx": "tdfxfb", "trident": "tridentfb",
              "cirrusl": "cirrusfb", "asiliant": "asiliantfb", "savage": "savagefb", "neo": "neofb", "ark": "arkfb",
              "kyro": "kyrofb", "pm2": "pm2fb", "pm3": "pm3fb", "sm712": "sm712fb", "via": "viafb",
              "sis": "sisfb", "chips": "chipsfb", "mgag200": "mgag200", "ast": "ast"}
# driver sets that list only the families verified so far (the inventory's
# family column)
DSET_FAMILIES = {# xe: what i915 does not drive; Battlemage is the one verified (gw-i830)
                 "xe": {"intel:BMG"},
                 "i915": {"intel:G33", "intel:PNV", "intel:G45", "intel:GM45", "intel:ILK", "intel:SNB", "intel:IVB", "intel:HSW", "intel:BDW", "intel:SKL", "intel:KBL", "intel:CFL", "intel:CML", "intel:AML", "intel:WHL", "intel:ICL", "intel:EHL", "intel:JSL", "intel:TGL",
                          # the ones with GuC firmware (GPUWIN.FW), and the cards with their own memory
                          "intel:RKL", "intel:ADLS", "intel:ADLP", "intel:ADLN", "intel:RPLS", "intel:RPLU",
                          "intel:RPLP", "intel:DG1", "intel:DG2", "intel:ATS_M"},
                 # nouveau: the GeForce 8 families verified on the gw-nv50 model;
                 # NV04 to G7x stay with rivafb and nvidiafb
                 "nouveau": {"nouveau:G84", "nouveau:G86", "nouveau:G92", "nouveau:G94",
                             "nouveau:G96", "nouveau:G98", "nouveau:GT200", "nouveau:GT215",
                             "nouveau:GT216", "nouveau:GT218", "nouveau:GF100", "nouveau:GF104",
                             "nouveau:GF106", "nouveau:GF108", "nouveau:GF110", "nouveau:GF114",
                             "nouveau:GF116", "nouveau:GF119", "nouveau:GK104", "nouveau:GK106",
                             "nouveau:GK107", "nouveau:GK110", "nouveau:GK208", "nouveau:GM107",
                             "nouveau:GM200", "nouveau:GM204", "nouveau:GM206", "nouveau:GP100",
                             "nouveau:GP102", "nouveau:GP104", "nouveau:GP106", "nouveau:GP107",
                             "nouveau:GP108", "nouveau:GV100", "nouveau:TU102", "nouveau:TU104",
                             "nouveau:TU106", "nouveau:TU116", "nouveau:TU117", "nouveau:GA102",
                             "nouveau:GA103", "nouveau:GA104", "nouveau:GA106", "nouveau:GA107"},
                 # radeon KMS: the R500 (AVIVO) chips, the discrete R600 family
                 # (DCE 2: R600, RV610, RV630, RV670; DCE 3: RV620, RV635), R700
                 # (DCE 3.2: RV770, RV730, RV710, RV740) and Evergreen (DCE 4:
                 # Cedar, Redwood, Juniper, Cypress, Hemlock), firmware from
                 # GPUWIN.FW; R100 to R420 stay with radeonfb
                 "radeonkms": {"radeon:RV515", "radeon:R520", "radeon:RV530", "radeon:RV560",
                               "radeon:RV570", "radeon:R580", "radeon:RS600", "radeon:RS690",
                               "radeon:RS740", "radeon:R600", "radeon:RV610", "radeon:RV630",
                               "radeon:RV670", "radeon:RV620", "radeon:RV635", "radeon:RV770",
                               "radeon:RV730", "radeon:RV710", "radeon:RV740", "radeon:CEDAR",
                               "radeon:REDWOOD", "radeon:JUNIPER", "radeon:CYPRESS", "radeon:HEMLOCK",
                               # the IGPs (RS780, RS880, Fusion, Trinity), Northern Islands
                               "radeon:RS780", "radeon:RS880", "radeon:PALM", "radeon:SUMO", "radeon:SUMO2",
                               "radeon:BARTS", "radeon:TURKS", "radeon:CAICOS", "radeon:CAYMAN", "radeon:ARUBA",
                               # and Southern Islands (DCE 6; amdgpu knows them too, GWAMDGPU.C)
                               "amdgpu:TAHITI", "amdgpu:PITCAIRN", "amdgpu:VERDE", "amdgpu:OLAND", "amdgpu:HAINAN"},
                 # amdgpu: the families verified on the gw-gcn model (DCE 11.2,
                 # firmware from GPUWIN.FW); Southern and Sea Islands stay with
                 # radeon (GWAMDGPU.C accept)
                 "amdgpu": {"amdgpu:TONGA", "amdgpu:FIJI", "amdgpu:POLARIS10", "amdgpu:POLARIS11",
                            "amdgpu:POLARIS12"}}


def pci_names(up):
    names = {}
    vendor = None
    with open(os.path.join(up, "pciids", "pci.ids"), encoding="utf-8", errors="replace") as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            if line[0] != "\t":
                vendor = line[:4].upper()
                continue
            if line.startswith("\t\t"):
                continue
            names[(vendor, line[1:5].upper())] = line[7:].strip()
    return names


def devices(up, dsets=None):
    """[(vendor, device, "RDC-GPUWIN name")] of every PCI ID a built driver set
    binds, under the names GWPANEL shows (tools/MKNAMES.PY)"""
    mknames = _load("mknames", os.path.join(ROOT, "tools", "MKNAMES.PY"))
    raw = raw_devices(up, dsets)
    nice = {(v, d): n for v, d, r, n in mknames.table(up, sorted({x[3] for x in raw})) if r < 0}
    return [(v, d, "RDC-GPUWIN " + nice[(v, d[:4])]) for v, d, _n, _s in raw]


def raw_devices(up, dsets=None):
    """[(vendor, device, pci.ids name or None, driver set)] of every PCI ID a
    built driver set binds: the inventory's rows for its Linux driver and the
    driver's own pci_device_id tables (the inventory files TNT and later
    under nouveau, rivafb still binds them)"""
    names = pci_names(up)
    gpuinv = _load("gpuinv", os.path.join(ROOT, "tools", "GPUINV.PY"))
    gpuinv.LINUX = os.path.join(up, "linux")
    keys = []
    # only the driver sets the Windows builds include (DSET_LINUX)
    sets = [d for d in DSET_LINUX if dsets is None or d in dsets]
    built = [gwsrc.DRIVERS[d] for d in sets]
    linux = set(DSET_LINUX[d] for d in sets)
    with open(os.path.join(ROOT, "data", "GPUIDS.CSV"), newline="") as f:
        for row in csv.DictReader(f):
            # a family two Linux drivers bind ("i915+xe") counts for each
            names_l = row["linux"].split("+")
            if linux & set(names_l):
                # the driver set whose list has the family, else one without a list
                here = [d for d in sets if DSET_LINUX[d] in names_l]
                take = [d for d in here if row["family"] in DSET_FAMILIES.get(d, ())] or \
                       [d for d in here if d not in DSET_FAMILIES]
                if take:
                    keys.append((row["vendor"].upper(), row["device"].upper(), take[0]))
    skip = set()
    for dset, d in zip(sets, built):
        skip |= {("%04X" % v, "%04X" % dev) for v, dev in d.get("ids_skip", [])}
        for rel in d["files"]:
            if rel.startswith("drivers/video/fbdev/"):
                for v, dev in gpuinv.pci_ids_from_file(rel):
                    keys.append(("%04X" % v, "%04X" % dev, dset))
    # drivers that match by class: the pci.ids devices of their chip families
    for dset, d in zip(sets, built):
        fam = d.get("ids_pciids")
        if not fam:
            continue
        for (v, dev) in sorted(names):
            # the whole device ID but its low four bits (0x0ff0 also took
            # 1040h, a Fermi, for the NV40 family 0040h)
            if v == fam["vendor"] and (int(dev, 16) & 0xfff0) in fam["families"]:
                keys.append((v, dev, dset))
    # virtual adapters: their own short tables (with the subsystem where the
    # driver binds only the emulated chip)
    for dset in [d for d in (dsets if dsets is not None else gwsrc.DRIVERS) if d in gwsrc.DRIVERS]:
        for v, dev, name in gwsrc.DRIVERS[dset].get("inf_ids", []):
            keys.append((v, dev, dset))
            names.setdefault((v, dev), name)
    seen, out = set(skip), []
    for v, dev, dset in keys:
        if (v, dev) in seen:
            continue
        seen.add((v, dev))
        out.append((v, dev, names.get((v, dev)), dset))
    out.sort(key=lambda x: x[:2])
    return out


def crlf(text):
    return text.replace("\r\n", "\n").replace("\n", "\r\n")


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(crlf(text).encode("ascii", "replace"))


def inf_pnp(devs, arch, nt4):
    """INF for NT 4.0 (Have Disk in the Display applet) and 2000/XP/x64 (Plug
    and Play)."""
    if nt4:
        title = "Windows NT 4.0 (x86)"
        how = ("; Windows NT 4.0 does not use Plug and Play for the display: install with\n"
               "; Control Panel > Display > Settings > Display Type > Change > Have Disk >\n"
               "; this folder, then choose the adapter.")
    elif arch == "amd64":
        title = "Windows XP x64 and Server 2003 x64 (Plug and Play)"
        how = ("; Device Manager > Display adapters > (adapter) > Update Driver >\n"
               ";   Install from a specific location > Don't search > Have Disk > this folder.")
    else:
        title = "Windows 2000, XP and Server 2003 (x86, Plug and Play)"
        how = ("; Device Manager > Display adapters > (adapter) > Update Driver >\n"
               ";   Install from a specific location > Don't search > Have Disk > this folder.")
    mfg = "GPUWIN.Mfg" + (".NTamd64" if arch == "amd64" else "")
    lines = ["; RDC-GPUWIN %s - GPU drivers ported from Linux" % VERSION,
             "; %s" % title, ";", how, "",
             "[Version]",
             'Signature="$%s$"' % ("Windows NT" if arch == "amd64" else "CHICAGO"),
             "Provider=%RDC%",
             "ClassGUID={4D36E968-E325-11CE-BFC1-08002BE10318}",
             "Class=Display",
             "DriverVer=%s,%s.0" % (DATE, VERSION), "",
             "[DestinationDirs]",
             "DefaultDestDir  = 11",
             "gpuwin.Miniport = 12",
             "gpuwin.Display  = 11", "",
             "[SourceDisksNames]",
             "1 = %Disk%,,,", "",
             "[SourceDisksFiles]",
             "gpuwin.sys = 1",
             "gpuwin.dll = 1", "",
             "[Manufacturer]",
             "%RDC% = GPUWIN.Mfg" + (", NTamd64" if arch == "amd64" else ""), "",
             "[%s]" % mfg]
    for i, (ven, dev, name) in enumerate(devs):
        lines.append("%%GW.%d%% = gpuwin, PCI\\VEN_%s&DEV_%s" % (i, ven, dev))
    lines += ["",
              "[gpuwin]",
              "CopyFiles = gpuwin.Miniport, gpuwin.Display"] + ([
              # Windows 2000 looks for the display driver's name in the subkey Settings of the device's
              # own key; its class installer writes it only when that key is there already
              "AddReg    = gpuwin_ClassSettings", "",
              "[gpuwin_ClassSettings]          ; Windows 2000",
              "HKR, Settings, InstalledDisplayDrivers,      %REG_MULTI_SZ%, gpuwin",
              "HKR, Settings, VgaCompatible,                %REG_DWORD%,    0",
              "HKR, Settings, DefaultSettings.BitsPerPel,   %REG_DWORD%,    16",
              "HKR, Settings, DefaultSettings.XResolution,  %REG_DWORD%,    800",
              "HKR, Settings, DefaultSettings.YResolution,  %REG_DWORD%,    600",
              "HKR, Settings, DefaultSettings.VRefresh,     %REG_DWORD%,    60"] if arch == "i386" else []) + ["",
              "[gpuwin.Miniport]",
              "gpuwin.sys", "",
              "[gpuwin.Display]",
              "gpuwin.dll", "",
              "[gpuwin.SoftwareSettings]",
              "AddReg = gpuwin_SoftwareDeviceSettings", "",
              "[gpuwin_SoftwareDeviceSettings]",
              "HKR,, MultiFunctionSupported,       %REG_DWORD%,    1    ; a card with an HDMI sound function:",
              "                                                         ; without this Windows does not start it",
              "HKR,, InstalledDisplayDrivers,      %REG_MULTI_SZ%, gpuwin",
              "HKR,, VgaCompatible,                %REG_DWORD%,    0",
              "HKR,, DefaultSettings.BitsPerPel,   %REG_DWORD%,    16",
              "HKR,, DefaultSettings.XResolution,  %REG_DWORD%,    800",
              "HKR,, DefaultSettings.YResolution,  %REG_DWORD%,    600",
              "HKR,, DefaultSettings.VRefresh,     %REG_DWORD%,    60", "",
              "[gpuwin.GeneralConfigData]",
              "MaximumDeviceMemoryConfiguration = 128", "",
              "[gpuwin.Services]",
              "AddService = gpuwin, 0x00000002, gpuwin_Service_Inst, gpuwin_EventLog_Inst", "",
              "[gpuwin_Service_Inst]",
              "ServiceType    = 1                  ; SERVICE_KERNEL_DRIVER",
              "StartType      = 1                  ; SERVICE_SYSTEM_START",
              "ErrorControl   = 0                  ; SERVICE_ERROR_IGNORE",
              "LoadOrderGroup = Video",
              "ServiceBinary  = %12%\\gpuwin.sys", "",
              "[gpuwin_EventLog_Inst]",
              "AddReg = gpuwin_EventLog_AddReg", "",
              "[gpuwin_EventLog_AddReg]",
              'HKR,,EventMessageFile,0x00020000,"%SystemRoot%\\System32\\IoLogMsg.dll;'
              '%SystemRoot%\\System32\\drivers\\gpuwin.sys"',
              "HKR,,TypesSupported,0x00010001,7", "",
              "[Strings]",
              'RDC          = "RDC"',
              'Disk         = "RDC-GPUWIN %s for Windows NT"' % VERSION]
    for i, (ven, dev, name) in enumerate(devs):
        lines.append('GW.%d = "%s"' % (i, name.replace('"', "'")))
    lines += ["REG_SZ       = 0x00000000",
              "REG_MULTI_SZ = 0x00010000",
              "REG_DWORD    = 0x00010001"]
    return "\n".join(lines) + "\n"


def inf_wddm(devs, arch):
    """INF for the WDDM driver: Windows Vista, 7, 8, 8.1 (Plug and Play)"""
    dec = {"i386": "NTx86", "amd64": "NTamd64"}[arch]
    lines = ["; RDC-GPUWIN %s - GPU drivers ported from Linux" % VERSION,
             "; Windows Vista, 7, 8 and 8.1 (%s, WDDM)" % {"i386": "x86", "amd64": "x64"}[arch], ";",
             "; GWSETUP installs it. By hand: Device Manager > Display adapters > (adapter) >",
             ";   Update Driver Software > Browse > Let me pick > Have Disk > this folder.",
             "; x64: Windows loads drivers without Microsoft's signature in its test mode only",
             ";   (bcdedit /set testsigning on; GWSETUP asks before it turns it on).", "",
             "[Version]",
             'Signature   = "$Windows NT$"',
             "Provider    = %RDC%",
             "ClassGUID   = {4D36E968-E325-11CE-BFC1-08002BE10318}",
             "Class       = Display",
             "DriverVer   = %s,%s.0" % (DATE, VERSION),
             "CatalogFile = gpuwin.cat", "",
             "[DestinationDirs]",
             "gpuwin.Miniport = 12",
             "gpuwin.UserMode = 11"] + (["gpuwin.UserWow  = 10,SysWOW64"] if arch == "amd64" else []) + ["",
             "[SourceDisksNames]",
             "1 = %Disk%", "",
             "[SourceDisksFiles]",
             "gpuwin.sys = 1",
             "gwumd.dll  = 1"] + (["gwumd32.dll = 1"] if arch == "amd64" else []) + ["",
             "[Manufacturer]",
             "%%RDC%% = GPUWIN.Mfg, %s.6.0" % dec, "",
             "[GPUWIN.Mfg.%s.6.0]" % dec]
    for i, (ven, dev, name) in enumerate(devs):
        lines.append("%%GW.%d%% = gpuwin, PCI\\VEN_%s&DEV_%s" % (i, ven, dev))
    lines += ["",
              "[gpuwin]",
              "CopyFiles    = gpuwin.Miniport, gpuwin.UserMode" + (", gpuwin.UserWow" if arch == "amd64" else ""),
              "AddReg       = gpuwin_SoftwareDeviceSettings",
              "FeatureScore = E6", "",
              "[gpuwin.Miniport]",
              "gpuwin.sys", "",
              "[gpuwin.UserMode]",
              "gwumd.dll", ""] + (["[gpuwin.UserWow]", "gwumd.dll, gwumd32.dll", ""] if arch == "amd64" else []) + [
              "[gpuwin_SoftwareDeviceSettings]",
              "HKR,, UserModeDriverName,      %REG_MULTI_SZ%, gwumd.dll"] + ([
              "HKR,, UserModeDriverNameWow,   %REG_MULTI_SZ%, gwumd.dll"] if arch == "amd64" else []) + [
              "HKR,, InstalledDisplayDrivers, %REG_MULTI_SZ%, gwumd",
              "HKR,, VgaCompatible,           %REG_DWORD%,    0", "",
              "[gpuwin.Services]",
              "AddService = gpuwin, 0x00000002, gpuwin_Service_Inst, gpuwin_EventLog_Inst", "",
              "[gpuwin_Service_Inst]",
              "ServiceType    = 1                  ; SERVICE_KERNEL_DRIVER",
              "StartType      = 3                  ; SERVICE_DEMAND_START",
              "ErrorControl   = 0                  ; SERVICE_ERROR_IGNORE",
              "LoadOrderGroup = Video",
              "ServiceBinary  = %12%\\gpuwin.sys", "",
              "[gpuwin_EventLog_Inst]",
              "AddReg = gpuwin_EventLog_AddReg", "",
              "[gpuwin_EventLog_AddReg]",
              'HKR,,EventMessageFile,0x00020000,"%SystemRoot%\\System32\\IoLogMsg.dll;'
              '%SystemRoot%\\System32\\drivers\\gpuwin.sys"',
              "HKR,,TypesSupported,0x00010001,7", "",
              "[Strings]",
              'RDC          = "RDC"',
              'Disk         = "RDC-GPUWIN %s for Windows Vista to 8.1"' % VERSION]
    for i, (ven, dev, name) in enumerate(devs):
        lines.append('GW.%d = "%s"' % (i, name.replace('"', "'")))
    lines += ["REG_MULTI_SZ = 0x00010000",
              "REG_DWORD    = 0x00010001"]
    return "\n".join(lines) + "\n"


RESOLUTIONS = [(640, 480), (800, 600), (1024, 768), (1152, 864), (1280, 960), (1280, 1024), (1600, 1200)]


def oemsetup(template):
    """NT 3.x: the setup script of WINVBE's OEMSETUP.INF (by ages2001) with
    GPUWIN's files; the refresh rate is chosen later in the Display applet
    (NT 3.5x) or stays at 60 Hz."""
    head = ["; RDC-GPUWIN %s - GPU drivers ported from Linux, Windows NT 3.1, 3.5, 3.51" % VERSION,
            ";",
            "; Windows NT Setup (Main group) > Options > Change System Settings >",
            ";   Display > Other > path of this folder (e.g. A:\\ or C:\\GPUWIN\\NT\\NT3X).",
            "; Windows NT 3.5x: Control Panel > Display > Change Display Type > Change >",
            ";   Other > this folder.",
            "; GPUWIN.SYS and GPUWIN.DLL of this folder are the Windows NT 3.x ones.",
            ";",
            "; Tag 2: Windows NT 3.1 loads the Video group in the order of",
            "; GroupOrderList\\Video: 1 (VIDEOPRT itself), 2, 3, ... and VGA (tag 10)",
            "; last - GPUWIN after VIDEOPRT and before VGA gets \\Device\\Video0. VGA",
            "; stays installed for full-screen MS-DOS.",
            "",
            "[Identification]",
            "    OptionType = VIDEO",
            "",
            "[Options]"]
    for w, h in RESOLUTIONS:
        for bpp in (8, 15, 16, 24, 32):
            key = '"RDC-GPUWIN %dx%dx%d"' % (w, h, bpp)
            head.append("    %-30s = gpuwin, %2d, %4d, %4d, 60, 0" % (key, bpp, w, h))
    text = template.replace("\r\n", "\n")
    body = text[text.index("[MiniportDrivers]"):]
    # GPUWIN's files; no OpenGL ICD or settings program yet
    gl_start = body.index("        ; the OpenGL ICD")
    gl_end = body.index("        goto configdone")
    body = body[:gl_start] + body[gl_end:]
    # sections GPUWIN writes itself
    sections = {
        "[Source Media Descriptions]":
            '    1 = "RDC-GPUWIN %s for Windows NT 3.x", TAGFILE = gpuwin.sys\n' % VERSION,
        "[Files-DisplayDLLs]": "gpuwin = 1,GPUWIN.DLL\n",
        "[Files-DisplayMiniportDrivers]": "gpuwin = 1,GPUWIN.SYS\n",
        "[Files-Tools]": "",
        "[OptionsTextENG]": "".join(
            '    %-30s = "RDC-GPUWIN %4d x %4d, %2d bit (%s)"\n' %
            ('"RDC-GPUWIN %dx%dx%d"' % (w, h, bpp), w, h, bpp,
             {8: "256 colors", 15: "32768 colors", 16: "65536 colors"}.get(bpp, "16.7 million colors"))
            for w, h in RESOLUTIONS for bpp in (8, 15, 16, 24, 32)),
        "[ProgressCopyENG]": None,
        "[StringsENG]":
            '    String1 = "Display"\n'
            '    String2 = "Please enter the full path of the GPUWIN files for Windows NT 3.x "+\n'
            '              "(the folder NT\\NT3X of the GPUWIN package), then choose Continue."\n',
    }
    parts, cur = [], None
    for line in body.split("\n"):
        if line.startswith("["):
            cur = line.strip()
            parts.append([cur, []])
        parts[-1][1].append(line)
    out = []
    for name, lines in parts:
        rep = sections.get(name, False)
        if rep is False or rep is None:
            chunk = "\n".join(lines)
            if name == "[ProgressCopyENG]":
                chunk = chunk.replace('"WINVBE Setup"', '"RDC-GPUWIN Setup"')
            out.append(chunk)
        else:
            out.append(name + "\n" + rep)
    body = "\n".join(out)
    for a, b in (("winvbe.sys", "gpuwin.sys"), ("winvbe =", "gpuwin ="), ("{winvbe}", "{gpuwin}")):
        body = body.replace(a, b)
    if "WINVBE" in body or "wvb" in body.lower() or "winvbe" in body:
        raise SystemExit("OEMSETUP.INF: WINVBE names left")
    return "\n".join(head) + "\n\n" + body


RES9X = [(640, 480), (800, 600), (1024, 768), (1152, 864), (1280, 720), (1280, 768), (1280, 800), (1280, 960),
         (1280, 1024), (1360, 768), (1366, 768), (1400, 1050), (1440, 900), (1600, 900), (1600, 1200),
         (1680, 1050), (1920, 1080), (1920, 1200), (2048, 1536)]
# desktops over two monitors: side by side, then below each other
RES9X += [(1600, 600), (2048, 768), (2560, 720), (2560, 1024), (3840, 1080), (3840, 1200), (800, 1200), (1024, 1536),
          (1280, 2048), (1920, 2160)]
RATES9X = "60,70,72,75,85,100,120"


def parts_of(up):
    """[(file name without .BIN, needs firmware, the devices)] of the build's GPU
    driver files; a device two of them have belongs to the first, as for the
    loaders (GWDRV.C, GWDOS32.C)"""
    if not gwsrc.vendor_build():
        return [("gpuwin", True, devices(up))]
    out, seen = [], set()
    for sets, name in gwsrc.vendor_parts():
        devs = [d for d in devices(up, sets) if d[:2] not in seen]
        seen |= {d[:2] for d in devs}
        out.append((name.replace(gwsrc.vendor_build()[1], "gpuwin"),
                    bool({"radeonkms", "amdgpu", "nouveau"} & set(sets)), devs))
    return out


def inf_9x(part):
    """Windows 95/98/ME: Device Manager > Update Driver > Have Disk. GPUWIN.386
    is loaded from SYSTEM.INI; the refresh rates the GPU, its driver and the
    monitor allow are offered by GPUWIN.DRV (ValidateMode). One .INF for each
    of the GPU driver files (GPUWIN1.INF for GPUWIN1.BIN, ...), so that only what
    the adapter needs is copied. None: more than the 64 KB Windows 9x reads
    (infs_9x divides the devices)."""
    binf, fw, devs = part
    lines = ["; RDC-GPUWIN %s - GPU drivers ported from Linux, Windows 95/98/ME" % VERSION,
             "; Device Manager > Display adapters > (adapter) > Properties > Driver >",
             ";   Change Driver (Update Driver) > Have Disk > path of this folder", "",
             "[Version]",
             'Signature="$CHICAGO$"',
             "Class=Display",
             "Provider=%RDC%", "",
             "[DestinationDirs]",
             "DefaultDestDir=11", "",
             "[SourceDisksNames]",
             '1="RDC-GPUWIN %s",,0' % VERSION, "",
             "[SourceDisksFiles]",
             "gpuwin.drv=1",
             "gpuwin.386=1",
             "%s.bin=1" % binf]
    if fw:
        lines.append("gpuwin.fw=1,..\\FIRMWARE")
    lines += ["",
             "[Manufacturer]",
             "%RDC%=GPUWIN.Models", "",
             "[GPUWIN.Models]"]
    for i, (ven, dev, name) in enumerate(devs):
        lines.append("%%GW.%d%%=GPUWIN.Install, PCI\\VEN_%s&DEV_%s" % (i, ven, dev))
    lines += ["",
              "[GPUWIN.Install]",
              "CopyFiles=GPUWIN.Copy",
              "DelReg=GPUWIN.DelReg",
              "AddReg=GPUWIN.AddReg",
              "UpdateInis=GPUWIN.Inis"]
    lines += ["",
              "[GPUWIN.Copy]",
              "gpuwin.drv",
              "gpuwin.386",
              "%s.bin" % binf] + (["gpuwin.fw"] if fw else []) + ["",
              "; GPUWIN.386 runs the GPU drivers",
              "[GPUWIN.Inis]",
              'system.ini,386Enh,,"device=gpuwin.386"', "",
              "[GPUWIN.DelReg]",
              "HKR,,Ver",
              "HKR,,DevLoader",
              "HKR,DEFAULT",
              "HKR,MODES",
              "HKR,CURRENT", "",
              "[GPUWIN.AddReg]",
              "HKR,,Ver,,4.0",
              "HKR,,DevLoader,,*vdd",
              'HKR,DEFAULT,Mode,,"16,800,600"',
              "HKR,DEFAULT,drv,,gpuwin.drv",
              "HKR,DEFAULT,vdd,,*vdd",
              "HKR,DEFAULT,RefreshRate,,0"]
    for bpp in (8, 16, 24, 32):
        for w, h in RES9X:
            lines.append('HKR,"MODES\\%d\\%d,%d",,,"%s"' % (bpp, w, h, RATES9X))
    lines += ["", "[Strings]", 'RDC="RDC"']
    for i, (ven, dev, name) in enumerate(devs):
        lines.append('GW.%d="%s"' % (i, name.replace('"', "'")))
    text = "\n".join(lines) + "\n"
    return text if len(text) + len(lines) <= 64000 else None


def infs_9x(parts):
    """[(name, text)] of the .INF files: GPUWINn.INF for GPUWINn.BIN; the devices
    of a file that would pass 64 KB go on in further ones, numbered behind the
    last .BIN and naming the same .BIN"""
    out, more, last = [], [], len(parts)
    for binf, fw, devs in parts:
        n = 1
        while True:
            k = (len(devs) + n - 1) // n
            texts = [inf_9x((binf, fw, devs[i:i + k])) for i in range(0, len(devs), k)]
            if None not in texts:
                break
            n += 1
        out.append((binf, texts[0]))
        for t in texts[1:]:
            last += 1
            more.append((binf.rstrip("0123456789") + str(last), t))
    return out + more


def oemsetup_w31(parts):
    """Windows 3.1 and WfW 3.1/3.11 Setup: the display entries with GPUWIN.DRV
    and the standard VGA VDD, grabbers and fonts from the Windows disks;
    GPUWIN.386 goes into [386Enh]."""
    lines = ["; RDC-GPUWIN %s - GPU drivers ported from Linux" % VERSION,
             "; OEMSETUP.INF for Windows 3.1 and Windows for Workgroups 3.1/3.11 Setup:",
             ';   Display -> "Other display (Requires disk from OEM)" -> path of this folder',
             "; GPUWIN.DRV needs 386 enhanced mode and GPUWIN.386 for the GPU drivers (in",
             "; the .BIN files, which GPUWIN.DRV hands to GPUWIN.386); in standard mode it",
             "; works through the video BIOS (VBE) only.", "",
             "[disks]",
             '1 =. ,"Microsoft Windows 3.1 Disk #1",disk1',
             '2 =. ,"Microsoft Windows 3.1 Disk #2",disk2',
             '3 =. ,"Microsoft Windows 3.1 Disk #3",disk3',
             'G =. ,"RDC-GPUWIN %s Display Driver Disk",gpuwin.drv' % VERSION, "",
             "[display]",
             ";profile = driver, description, resolution, 286 grabber, logo code, VDD, 386 grabber, ega.sys, logo data, optional section"]
    for key, desc, dpi, depth in (("gpuwin", "Auto Mode (Small fonts)", "100,96,96", 0),
                                  ("gpuwin8", "256 Colors (Small fonts)", "100,96,96", 8),
                                  ("gpuwin16", "64K Colors (Small fonts)", "100,96,96", 16),
                                  ("gpuwin32", "16M Colors (Small fonts)", "100,96,96", 32),
                                  ("gpuwinl", "Auto Mode (Large fonts)", "100,120,120", 0)):
        lines.append('%-9s= G:gpuwin.drv, "RDC-GPUWIN %s", "%s", 2:vgacolor.2gr, 2:vgalogo.lgo, 2:vddvga30.386, '
                     '2:vga30.3gr,, 2:vgalogo.rle, %s' % (key, desc, dpi, key))
    lines += ["", "; file, destination, .ini file, section, old line, new line"]
    for key, desc, dpi, depth in (("gpuwin", "", 96, 0), ("gpuwin8", "", 96, 8), ("gpuwin16", "", 96, 16),
                                  ("gpuwin32", "", 96, 32), ("gpuwinl", "", 120, 0)):
        lines += ["", "[%s]" % key,
                  'G:gpuwin.386, 0:system, system.ini, 386Enh, "device=gpuwin.386", "device=gpuwin.386"',
                  *['G:%s.bin, 0:system' % p[0] for p in parts],
                  ',, system.ini, GPUWIN, "Depth=", "Depth=%d"' % depth,
                  ',, system.ini, GPUWIN, "DPI=", "DPI=%d"' % dpi]
    return "\n".join(lines) + "\n"


PROTECT = ("RDC-GPUWIN", "system.ini, GPUWIN", "system.ini,GPUWIN", "[GPUWIN]")


def vendorize(text, base):
    """one vendor package's file, service and section names (GWAMD, ...);
    the product name and the 16-bit driver's SYSTEM.INI section stay"""
    for i, p in enumerate(PROTECT):
        text = text.replace(p, "\x01%d\x01" % i)
    text = text.replace("GPUWIN", base.upper()).replace("gpuwin", base.lower())
    for i, p in enumerate(PROTECT):
        text = text.replace("\x01%d\x01" % i, p)
    return text


def main():
    up, out = sys.argv[1], sys.argv[2]
    vb = gwsrc.vendor_build()             # GW_VENDOR: one vendor package
    devs = devices(up, vb[0] if vb else None)
    out_write = write
    if vb:
        base = vb[1].upper()

        def out_write(path, text):
            d, f = os.path.split(path)
            write(os.path.join(d, f.replace("GPUWIN", base)), vendorize(text, base))
    parts = parts_of(up)
    for name, text in infs_9x(parts):
        out_write(os.path.join(out, "WIN9X", name.upper() + ".INF"), text)
    out_write(os.path.join(out, "WIN3X", "WIN31", "OEMSETUP.INF"), oemsetup_w31(parts))
    out_write(os.path.join(out, "NT", "NT4", "GPUWIN.INF"), inf_pnp(devs, "i386", True))
    out_write(os.path.join(out, "2KXP", "I386", "GPUWIN.INF"), inf_pnp(devs, "i386", False))
    out_write(os.path.join(out, "2KXP", "AMD64", "GPUWIN.INF"), inf_pnp(devs, "amd64", False))
    out_write(os.path.join(out, "VISTA7", "I386", "GPUWIN.INF"), inf_wddm(devs, "i386"))
    out_write(os.path.join(out, "VISTA7", "AMD64", "GPUWIN.INF"), inf_wddm(devs, "amd64"))
    tpl = os.path.join(ROOT, "src", "COMMON", "NT", "INF", "OEMSETUP.TPL")
    with open(tpl, encoding="ascii") as f:
        out_write(os.path.join(out, "NT", "NT3X", "OEMSETUP.INF"), oemsetup(f.read()))
    print("MKINF: %d devices" % len(devs))


if __name__ == "__main__":
    main()
