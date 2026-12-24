#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# MKSH.PY - the shaders of GW3D as C arrays: GW3DSPV.H (SPIR-V, needs
# glslangValidator) and GW3DSM2.H (Direct3D 9 bytecode, needs mingw-w64 and
# Wine). Both results are in the repository; run it after a change of
# GW3D.VERT, GW3D.FRAG, GW3D.VSA or GW3D.PSA.
#
# Usage: python3 MKSH.PY [command that runs a Windows program, default wine]
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    with tempfile.TemporaryDirectory() as t:
        out = ["/* GW3D.VERT and GW3D.FRAG as SPIR-V, made by MKSH.PY */\n"]
        for stage in ("vert", "frag"):
            h = os.path.join(t, stage + ".h")
            subprocess.check_call(["glslangValidator", "-V", "-S", stage, "--vn", "spv_" + stage, "-o", h,
                                   os.path.join(HERE, "GW3D." + stage.upper())], stdout=subprocess.DEVNULL)
            out += [x.replace("const uint32_t", "static const uint32_t") for x in open(h)
                    if not x.lstrip().startswith(("//", "#pragma"))]
        open(os.path.join(HERE, "GW3DSPV.H"), "w").writelines(out)
        exe = os.path.join(t, "mksm2.exe")
        subprocess.check_call(["i686-w64-mingw32-gcc", "-O1", "-x", "c", os.path.join(HERE, "MKSM2.C"), "-o", exe])
        r = subprocess.run([sys.argv[1] if len(sys.argv) > 1 else "wine", exe, "GW3D.VSA", "d3d_vs", "GW3D.PSA", "d3d_ps"],
                           cwd=HERE, capture_output=True)
        if r.returncode or b"d3d_ps" not in r.stdout:
            sys.exit(r.stderr.decode())
        open(os.path.join(HERE, "GW3DSM2.H"), "wb").write(r.stdout.replace(b"\r", b""))
    print("GW3DSPV.H and GW3DSM2.H made")


main()
