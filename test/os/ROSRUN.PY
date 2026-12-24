#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# ROSRUN.PY - boot the ReactOS test install (ROSINST.PY) on a GPUWIN QEMU
# GPU model with the GPUWIN 2000/XP driver files placed in C:\ReactOS\inf,
# where Plug and Play finds them for the new display adapter.
#
# The base image is not changed: each run works on a raw copy. The kernel
# debug output (the installed default boot entry sends it to COM1) goes to
# <out>/serial.log, screenshots to <out>/shot-NNN.ppm.
#
# Usage: python3 test/os/ROSRUN.PY <qemu-system-i386> <reactos.qcow2> <out-dir>
#        --device gw-i830,model=i865g [--bin bin/2KXP/I386] [--roms build/roms]
#        [--boots 2] [--minutes 6] [--every 30] [--mem 512]
# --boots: the machine is started this many times on the same copy (the
# first boot installs the driver, the next ones use it).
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
    time.sleep(1)
    try:
        s.recv(4096)
    except (socket.timeout, OSError):
        pass
    s.close()


def kdb_prompt(log):
    """whether the kernel debugger waits on the serial port"""
    try:
        with open(log, "rb") as f:
            return b"kdb:>" in f.read()
    except OSError:
        return False


def kdb_send(sock, cmds):
    """answers the debugger: each ';'-separated command, then 'cont'"""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(sock)
    for c in cmds.split(";") + ["cont"]:
        s.sendall(c.strip().encode() + b"\r")
        time.sleep(3)
    s.close()


def boot(a, raw, n_boot, shot0):
    mon = os.path.join(a.out, "mon.sock")
    slog = os.path.join(a.out, "serial-%d.log" % n_boot)
    for f in (mon, os.path.join(a.out, "ser.sock")):
        if os.path.exists(f):
            os.remove(f)
    pcbios = os.path.join(os.path.dirname(a.qemu), "pc-bios")
    cmd = [a.qemu, "-M", "pc", "-m", str(a.mem), "-vga", "none", "-display", "none",
           "-drive", "file=%s,if=ide,format=raw" % raw,
           "-chardev", "socket,id=ser0,path=%s,server=on,wait=off,logfile=%s" %
           (os.path.join(a.out, "ser.sock"), slog), "-serial", "chardev:ser0",
           "-monitor", "unix:%s,server,nowait" % mon, "-rtc", "base=localtime"]
    if a.roms:
        cmd += ["-L", a.roms, "-L", pcbios]
    cmd += ["-device", a.device, "-d", "unimp,guest_errors",
            "-D", os.path.join(a.out, "qemu-%d.log" % n_boot)]
    q = subprocess.Popen(cmd)
    shots, t0 = shot0, time.time()
    time.sleep(2)
    kdb_done = False
    while q.poll() is None and time.time() - t0 < a.minutes * 60:
        for _ in range(a.every):
            time.sleep(1)
            if a.kdb and not kdb_done and kdb_prompt(slog):
                kdb_done = True
                kdb_send(os.path.join(a.out, "ser.sock"), a.kdb)
        shots += 1
        try:
            monitor(mon, "screendump %s" % os.path.join(a.out, "shot-%03d.ppm" % shots))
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
    ap.add_argument("base")
    ap.add_argument("out")
    ap.add_argument("--device", required=True)
    ap.add_argument("--bin")
    ap.add_argument("--roms")
    ap.add_argument("--boots", type=int, default=2)
    ap.add_argument("--minutes", type=float, default=6)
    ap.add_argument("--every", type=int, default=30)
    ap.add_argument("--mem", type=int, default=512)
    # more files for the disk: SRC=DEST (an mtools path, "::/..."), repeatable
    ap.add_argument("--put", action="append", default=[])
    ap.add_argument("--kdb", help="kernel debugger commands to send at its prompt, ';'-separated")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for f in os.listdir(a.out):
        if f.startswith(("shot-", "serial-", "qemu-")):
            os.remove(os.path.join(a.out, f))
    raw = os.path.join(a.out, "disk.raw")
    sh(os.path.join(os.path.dirname(a.qemu), "qemu-img"), "convert", "-O", "raw", a.base, raw)
    img = "%s@@%d" % (raw, part_offset(raw))
    if a.bin:
        files = [os.path.join(a.bin, f) for f in sorted(os.listdir(a.bin))]
        sh("mcopy", "-o", "-i", img, *files, "::/ReactOS/inf/")
    for p in a.put:
        src, dst = p.split("=", 1)
        sh("mcopy", "-o", "-i", img, src, dst)
    shots = 0
    for n in range(1, a.boots + 1):
        shots = boot(a, raw, n, shots)
        print("boot %d done, %d screenshots" % (n, shots), flush=True)


if __name__ == "__main__":
    main()
