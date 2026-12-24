#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# FETCH.PY - download the pinned upstream sources GPUWIN is built from.
# Usage: python3 tools/FETCH.PY [target-dir]   (default: ./upstream)

import os
import shutil
import subprocess
import sys

SPARSE = [
    ("https://github.com/torvalds/linux.git", "v7.3", "linux",
     ["/drivers/gpu/", "/drivers/video/", "/drivers/staging/sm750fb/",
      "/include/drm/", "/include/uapi/drm/", "/include/video/",
      "/include/linux/pci_ids.h", "/include/linux/fb.h", "/LICENSES/",
      "/include/linux/agp_backend.h", "/drivers/char/agp/",
      # the DRM core: the kernel headers some parts keep real, the library
      # code (rbtree, ...) and the dma-buf fences LKPI builds from upstream
      "/include/linux/", "/include/uapi/linux/", "/include/uapi/asm-generic/",
      "/include/trace/events/", "/drivers/platform/x86/intel_ips.h",
      "/lib/", "/drivers/dma-buf/",
      # virtio-gpu: the virtio core and its PCI transport
      "/drivers/virtio/",
      "/COPYING", "/Makefile"]),
    ("https://gitlab.freedesktop.org/mesa/mesa.git", "mesa-26.3.2", "mesa",
     ["/src/gallium/drivers/", "/src/gallium/winsys/", "/src/gallium/frontends/",
      "/src/intel/", "/src/amd/", "/src/nouveau/", "/docs/", "/meson.build",
      "/VERSION", "/README.rst"]),
    ("https://github.com/freebsd/freebsd-src.git", "release/15.2.0", "fbsd",
     ["/sys/compat/linuxkpi/", "/COPYRIGHT"]),
    ("https://github.com/86Box/86Box.git", "v6.0", "box86",
     ["/src/video/", "/src/include/86box/vid_*", "/COPYING"]),
    # drivers Linux has since removed, from their last release
    ("https://github.com/torvalds/linux.git", "v6.7", "linux-6.7",
     ["/drivers/video/fbdev/intelfb/"]),
]

# removed drivers put back into the Linux tree GPUWIN builds from:
# (source checkout, path) - intelfb (Intel 830 to 945) left Linux in 6.8
OVERLAY = [
    ("linux-6.7", "drivers/video/fbdev/intelfb"),
]

FULL = [
    ("https://github.com/doitsujin/dxvk.git", "v3.2.1", "dxvk"),
    ("https://github.com/HansKristian-Work/vkd3d-proton.git", "v3.2", "vkd3d"),
    ("https://gitlab.com/qemu-project/qemu.git", "v11.2.0", "qemu"),
    ("https://gitlab.com/qemu-project/seabios.git", "rel-1.17.0", "seabios"),
]

# pinned by commit: PCI device names for the installation files
# (pci.ids: GPL-2.0-or-later or BSD-3-Clause)
COMMITS = [
    ("https://github.com/pciutils/pciids.git", "7ee17872000bb86239b3ab1cf980c4399a330907", "pciids"),
]


# GPU firmware (linux-firmware, pinned by commit, the directories GPUWIN
# packs into GPUWIN.FW with tools/MKFW.PY; the licences in LICENSES/)
FIRMWARE = ("https://gitlab.com/kernel-firmware/linux-firmware.git",
            "8ac1360fee2a2144c9ece5a629fc868562ac5985", "linux-firmware",
            ["radeon", "amdgpu", "i915", "xe", "LICENSES"] +
            # nouveau: Maxwell 2 to Ampere, without the GSP's
            ["nvidia/" + d for d in "gm200 gm204 gm206 gp100 gp102 gp104 gp106 gp107 gp108 gv100".split()] +
            ["nvidia/tu%d/%s" % (c, d) for c in (102, 104, 106, 116, 117) for d in ("acr", "gr", "nvdec", "sec2")] +
            ["nvidia/ga%d/%s" % (c, d) for c in (102, 103, 104, 106, 107) for d in ("acr", "gr", "nvdec", "sec2")])


def git(*args, cwd=None):
    subprocess.run(["git"] + list(args), cwd=cwd, check=True)


def main():
    dest = sys.argv[1] if len(sys.argv) > 1 else "upstream"
    os.makedirs(dest, exist_ok=True)
    for url, tag, name, paths in SPARSE:
        d = os.path.join(dest, name)
        if not os.path.isdir(d):
            git("clone", "-q", "--depth", "1", "--branch", tag,
                "--filter=blob:none", "--sparse", url, d)
        git("sparse-checkout", "set", "--no-cone", *paths, cwd=d)
    for url, tag, name in FULL:
        d = os.path.join(dest, name)
        if not os.path.isdir(d):
            git("clone", "-q", "--depth", "1", "--branch", tag, url, d)
    for url, sha, name in COMMITS:
        d = os.path.join(dest, name)
        if not os.path.isdir(os.path.join(d, ".git")):
            os.makedirs(d, exist_ok=True)
            git("init", "-q", cwd=d)
            git("fetch", "-q", "--depth", "1", url, sha, cwd=d)
            git("checkout", "-q", "FETCH_HEAD", cwd=d)
    url, sha, name, paths = FIRMWARE
    d = os.path.join(dest, name)
    if not os.path.isdir(os.path.join(d, ".git")):
        os.makedirs(d, exist_ok=True)
        git("init", "-q", cwd=d)
        git("sparse-checkout", "set", *paths, cwd=d)
        git("fetch", "-q", "--depth", "1", "--filter=blob:none", url, sha, cwd=d)
        git("checkout", "-q", "FETCH_HEAD", cwd=d)
    for name, path in OVERLAY:
        src, dst = os.path.join(dest, name, path), os.path.join(dest, "linux", path)
        if os.path.isdir(dst):
            shutil.rmtree(dst)
        shutil.copytree(src, dst)
    print("Upstream sources ready in", os.path.abspath(dest))


if __name__ == "__main__":
    main()
