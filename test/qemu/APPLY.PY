#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# APPLY.PY - add the GPUWIN device models to a QEMU source tree.
# Usage: python3 test/qemu/APPLY.PY <qemu-src>

import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FILES = ["gw_mach64.c", "gw_mach64_accel.inc", "gw_r128.c", "gw_r128_accel.inc", "gw_nv.c", "gw_nv_accel.inc", "gw_i740.c", "gw_i810.c", "gw_i810_blit.inc", "gw_radeon.c",
         "gw_radeon_accel.inc", "gw_i830.c", "gw_i830_guc.inc", "gw_avivo.c", "gw_avivo_gcn.inc", "gw_avivo_r600.inc", "gw_avivo_r6isa.h", "gw_nv50.c", "gw_gcn.c", "gw_gcn_cp.inc", "gw_gcn_sdma.inc", "gw_gcn_mm.inc", "gw_gcn_dce.inc", "gw_gcn_sh.inc", "gw_gcn_gfx.inc", "gw_gcn_tex.inc",
         "gw_gcn_isa.h", "gw_gcn_si.inc", "gw_gcn_si_ops.h"]


def patch(path, marker, text):
    with open(path, encoding="utf-8") as f:
        s = f.read()
    if text.strip() in s:
        return
    with open(path, "w", encoding="utf-8") as f:
        f.write(s.replace(marker, marker + text, 1) if marker else s + text)


def main():
    q = sys.argv[1]
    d = os.path.join(q, "hw", "display")
    for f in FILES:
        shutil.copy(os.path.join(HERE, f), os.path.join(d, f))
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_MACH64\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_MACH64', if_true: files('gw_mach64.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_I810\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_I810', if_true: files('gw_i810.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_I740\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_I740', if_true: files('gw_i740.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_NV\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_NV', if_true: files('gw_nv.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_R128\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_R128', if_true: files('gw_r128.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_RADEON\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_RADEON', if_true: files('gw_radeon.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_I830\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_I830', if_true: files('gw_i830.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_AVIVO\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_AVIVO', if_true: files('gw_avivo.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_NV50\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_NV50', if_true: files('gw_nv50.c'))\n")
    patch(os.path.join(d, "Kconfig"), "",
          "\nconfig GW_GCN\n    bool\n    default y if PCI_DEVICES\n    depends on PCI\n    select VGA\n"
          "    select BITBANG_I2C\n    select DDC\n")
    patch(os.path.join(d, "meson.build"), "",
          "\nsystem_ss.add(when: 'CONFIG_GW_GCN', if_true: files('gw_gcn.c'))\n")
    print("GPUWIN models added to", q)


if __name__ == "__main__":
    main()
