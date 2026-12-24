#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# RUN.PY - run the GPUWIN bare-metal test kernel in QEMU, take a screenshot
# whenever the kernel asks for one and check the colours it expects there.
#
# Usage: python3 test/bm/RUN.PY <qemu-system-i386> <gwbm.elf> <out-dir> -- <qemu device args>
# GW_FW: the firmware package (GPUWIN.FW, tools/MKFW.PY) as a multiboot module

import os
import re
import socket
import subprocess
import sys
import time


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = []
    pos = 0
    while len(parts) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            pos = data.index(b"\n", pos) + 1
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        parts.append(data[pos:end])
        pos = end
    pos += 1
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[pos:]


def main():
    qemu, elf, out = sys.argv[1:4]
    dev = sys.argv[sys.argv.index("--") + 1:]
    os.makedirs(out, exist_ok=True)
    log = os.path.join(out, "debug.log")
    mon = os.path.join(out, "mon.sock")
    for p in (log, mon):
        if os.path.exists(p):
            os.remove(p)
    roms = os.environ.get("GW_ROMS")
    # GW_MACHINE: q35 for Intel Ironlake and later (i915 takes the Q35 LPC as a virtual PCH)
    cmd = [qemu, "-M", os.environ.get("GW_MACHINE", "pc"), "-m", os.environ.get("GW_MEM", "128"), "-kernel", elf, "-vga", "none", "-display", "none",
           "-debugcon", "file:" + log, "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
           "-monitor", "unix:%s,server,nowait" % mon, "-no-reboot"] + \
          (["-initrd", os.environ["GW_FW"]] if os.environ.get("GW_FW") else []) + (["-L", roms, "-L", os.path.join(os.path.dirname(qemu), "pc-bios")] if roms else []) + dev
    qlog = open(os.path.join(out, "qemu.log"), "wb")
    p = subprocess.Popen(cmd, stdout=qlog, stderr=subprocess.STDOUT)
    s = None
    for _ in range(100):
        try:
            s = socket.socket(socket.AF_UNIX)
            s.connect(mon)
            break
        except OSError:
            time.sleep(0.1)
    s.settimeout(2)

    def hmp(c):
        s.sendall((c + "\n").encode())
        time.sleep(0.3)
        try:
            return s.recv(65536).decode(errors="replace")
        except socket.timeout:
            return ""

    done = 0
    shots = []
    expects = []
    deadline = time.time() + int(os.environ.get("GW_TIMEOUT", "900"))
    while p.poll() is None and time.time() < deadline:
        time.sleep(0.2)
        if not os.path.exists(log):
            continue
        with open(log, errors="replace") as f:
            lines = f.read().splitlines(True)
        while done < len(lines) and lines[done].endswith("\n"):
            line = lines[done].strip()
            done += 1
            if done == 1:       # the text screen seen once: vmware-svga keeps QEMU's "not active"
                #                 picture for a first mode of the same size (640x480) else
                hmp("screendump " + os.path.join(out, "start.ppm"))
            if line.startswith("EXPECTSIZE"):
                expects.append(("size",) + tuple(int(x) for x in line.split()[1:]))
            elif line.startswith("EXPECT"):
                expects.append(tuple(int(x) for x in line.split()[1:]))
            elif line.startswith("SHOT"):      # SHOT <name>, SHOT1 <name>: the second monitor of the device with id=gpu
                name = line.split(None, 1)[1].replace("@", "_")
                ppm = os.path.join(out, name + ".ppm")
                time.sleep(0.4)
                hmp("screendump " + ppm + (" gpu " + line[4] if line[4:5].isdigit() else ""))
                shots.append((name, ppm, expects))
                expects = []
    if p.poll() is None:
        # out of time: where the guest is (its instruction pointer, a few samples)
        with open(os.path.join(out, "eip.txt"), "w") as f:
            for _ in range(8):
                r = hmp("info registers")
                m = re.search(r"EIP=([0-9a-f]+)", r)
                f.write((m.group(1) if m else "?") + "\n")
        p.kill()
    rc = p.wait()
    with open(log, errors="replace") as f:
        sys.stdout.write(f.read())
    bad = 0
    for name, ppm, exp in shots:
        for _ in range(20):
            if os.path.exists(ppm) and os.path.getsize(ppm) > 0:
                break
            time.sleep(0.2)
        w, h, px = read_ppm(ppm)
        errs = []
        for e in exp:
            if e[0] == "size":
                if (w, h) != e[1:]:
                    errs.append("size %dx%d want %dx%d" % (w, h, e[1], e[2]))
                continue
            x, y, r, g, b = e
            if x >= w or y >= h:
                errs.append("(%d,%d) outside the screen" % (x, y))
                continue
            o = (y * w + x) * 3
            pr, pg, pb = px[o], px[o + 1], px[o + 2]
            if abs(pr - r) > 12 or abs(pg - g) > 12 or abs(pb - b) > 12:
                errs.append("(%d,%d)=%02x%02x%02x want %02x%02x%02x" % (x, y, pr, pg, pb, r, g, b))
        bad += len(errs)
        print("SCREEN %-20s %dx%d %s" % (name, w, h, "ok" if not errs else "; ".join(errs)))
    print("QEMU exit code", rc, "screen errors", bad)
    sys.exit(0 if rc == 33 and not bad else 1)


if __name__ == "__main__":
    main()
