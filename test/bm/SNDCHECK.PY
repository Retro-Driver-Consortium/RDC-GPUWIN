#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SNDCHECK.PY - what the bench played (BMMAIN.C, test_sound) as it arrived at the codec
# (test/qemu/gw_hda.c): the counting samples 1 to 96000, no gap, nothing twice.
# Usage: python3 test/bm/SNDCHECK.PY <file of gw-hdmi-codec>

import array
import sys

a = array.array("h", open(sys.argv[1], "rb").read())
left, right = a[0::2], a[1::2]
n = next((i for i, v in enumerate(left) if v), len(left))
bad = 0
for i in range(96000):
    w = (i + 1 + 32768) % 65536 - 32768
    j = n + i
    if j >= len(left) or left[j] != w or right[j] != ((-(i + 1)) + 32768) % 65536 - 32768:
        bad += 1
        if bad == 1:
            print("first difference at sample", i, "got", left[j] if j < len(left) else None, "want", w)
rest = sum(1 for v in left[n + 96000:] if v)
print("%d samples, %d of silence before, %d wrong, %d not silent after" % (len(left), n, bad, rest))
sys.exit(bool(bad or rest))
