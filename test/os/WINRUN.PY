#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# WINRUN.PY - boot one of the user's Windows test images (NT 3.x to XP x64,
# 95 to ME) in QEMU on a GPUWIN GPU model, with screenshots and the serial
# port's output, optionally after copying files onto its C: drive.
#
# The image is never changed: without --put QEMU runs it with -snapshot;
# with --put each run works on a raw copy (FAT C: drive, through mtools).
# The disk is on IDE, or with --ahci on an AHCI controller (Windows 2000's
# test image).
#
# Usage: python3 test/os/WINRUN.PY <qemu-system-i386> <image> <out-dir>
#        [--device gw-gcn,model=rx460] [--ahci] [--roms build/roms]
#        [--mem 512] [--cpu pentium3] [--minutes 6] [--every 30]
#        [--boots 1] [--put SRC=DEST ...] [--keys "sendkey ...;..."] [--chs C/H/S]
# --put: SRC copied to DEST, an mtools path on C: ("::/WINNT/SYSTEM32/").
# --keys: QEMU monitor commands sent once the first screenshot is taken;
#   with --keys-at "S1,S2,...", at those seconds of each boot instead (a
#   logon after an in-guest restart, too).
# --until TEXT: the run ends a minute after TEXT is in the serial log (a
#   test program's last line), whatever --minutes says.
# Output: <out>/shot-NNN.ppm, <out>/serial-N.log, <out>/qemu-N.log.
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import argparse
import os
import socket
import struct
import subprocess
import sys
import time


def sh(*args):
    r = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit("failed: %s\n%s" % (" ".join(args), r.stdout))
    return r.stdout


def image_format(path):
    low = path.lower()
    if low.endswith(".vhd"):
        return "vpc"
    for ext in ("vmdk", "vdi", "qcow2"):
        if low.endswith("." + ext):
            return ext
    return "raw"


def part_offset(raw):
    """byte offset of the first partition of an MBR disk"""
    with open(raw, "rb") as f:
        mbr = f.read(512)
    for i in range(4):
        e = mbr[0x1be + 16 * i:0x1be + 16 * i + 16]
        if e[4]:
            return struct.unpack("<I", e[8:12])[0] * 512
    sys.exit("no partition on " + raw)


def monitor(path, cmd):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(path)
    s.recv(4096)
    s.sendall((cmd + "\n").encode())
    time.sleep(0.5)
    try:
        s.recv(65536)
    except OSError:
        pass
    s.close()


def boot(a, disk, fmt, snapshot, n_boot, shot0):
    mon = os.path.join(a.out, "mon.sock")
    if os.path.exists(mon):
        os.remove(mon)
    pcbios = os.path.join(os.path.dirname(a.qemu), "pc-bios")
    drive = "file=%s,format=%s,if=none,id=d0%s" % (disk, fmt, ",snapshot=on" if snapshot else "")
    cmd = [a.qemu, "-M", "pc", "-m", str(a.mem), "-vga", "none", "-display", "none",
           "-drive", drive,
           "-serial", "file:%s" % os.path.join(a.out, "serial-%d.log" % n_boot),
           "-debugcon", "file:%s" % os.path.join(a.out, "e9-%d.log" % n_boot),
           "-monitor", "unix:%s,server,nowait" % mon, "-rtc", "base=localtime"]
    if a.cpu:
        cmd += ["-cpu", a.cpu]
    chs = ""
    if a.chs:
        c, h, s = a.chs.split("/")
        chs = ",lcyls=%s,lheads=%s,lsecs=%s" % (c, h, s)
    if a.ahci:
        cmd += ["-device", "ahci,id=ahci0", "-device", "ide-hd,drive=d0,bus=ahci0.0" + chs]
    else:
        cmd += ["-device", "ide-hd,drive=d0,bus=ide.0,unit=0" + chs]
    if a.roms:
        cmd += ["-L", a.roms, "-L", pcbios]
    cmd += ["-device", a.device, "-d", "unimp,guest_errors",
            "-D", os.path.join(a.out, "qemu-%d.log" % n_boot)]
    q = subprocess.Popen(cmd)
    shots, t0, keyed, sent = shot0, time.time(), False, set()
    time.sleep(2)
    serial = os.path.join(a.out, "serial-%d.log" % n_boot)
    seen = None
    while q.poll() is None and time.time() - t0 < a.minutes * 60:
        time.sleep(a.every)
        if a.until and seen is None:
            try:
                with open(serial, "rb") as f:
                    if a.until.encode() in f.read():
                        seen = time.time()
            except OSError:
                pass
        if seen is not None and time.time() - seen >= 60:
            break
        shots += 1
        try:
            monitor(mon, "screendump %s" % os.path.join(a.out, "shot-%03d.ppm" % shots))
            if a.keys and a.keys_at:
                due = [x for x in a.keys_at if x <= time.time() - t0 and x not in sent]
                if due:
                    sent.update(due)
                    for k in a.keys.split(";"):
                        monitor(mon, k.strip())
                        time.sleep(1)
            elif a.keys and not keyed and n_boot == 1:
                keyed = True
                for k in a.keys.split(";"):
                    monitor(mon, k.strip())
                    time.sleep(1)
        except OSError:
            pass
    if q.poll() is None:
        try:
            monitor(mon, "quit")
        except OSError:
            pass
        try:
            q.wait(20)
        except subprocess.TimeoutExpired:
            q.kill()
    return shots


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu")
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--device", default="VGA")
    ap.add_argument("--ahci", action="store_true")
    ap.add_argument("--roms")
    ap.add_argument("--mem", type=int, default=512)
    ap.add_argument("--cpu")
    ap.add_argument("--minutes", type=float, default=6)
    ap.add_argument("--every", type=int, default=30)
    ap.add_argument("--boots", type=int, default=1)
    ap.add_argument("--put", action="append", default=[])
    ap.add_argument("--keys")
    ap.add_argument("--until")
    ap.add_argument("--keys-at", type=lambda v: [float(x) for x in v.split(",")], default=None)
    # the BIOS geometry the image was made with, C/H/S (old loaders use CHS)
    ap.add_argument("--chs")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for f in os.listdir(a.out):
        if f.startswith(("shot-", "serial-", "qemu-")):
            os.remove(os.path.join(a.out, f))
    disk, fmt, snapshot = os.path.abspath(a.image), image_format(a.image), True
    if a.put:
        raw = os.path.join(a.out, "disk.raw")
        sh(os.path.join(os.path.dirname(a.qemu), "qemu-img"), "convert", "-f", fmt, "-O", "raw", disk, raw)
        img = "%s@@%d" % (raw, part_offset(raw))
        for p in a.put:
            src, dst = p.split("=", 1)
            sh("mcopy", "-s", "-o", "-i", img, src, dst)
        disk, fmt, snapshot = raw, "raw", False
    shots = 0
    for n in range(1, a.boots + 1):
        shots = boot(a, disk, fmt, snapshot, n, shots)
        print("boot %d done, %d screenshots" % (n, shots), flush=True)


if __name__ == "__main__":
    main()
