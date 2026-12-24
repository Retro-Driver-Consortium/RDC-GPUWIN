#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# ROSINST.PY - install ReactOS (the free NT-compatible test system for the
# 2000/XP display driver path) onto a QEMU disk image without user input.
#
# The official release ISO is remastered with xorriso: the boot menu starts
# text-mode setup, the unattended answer file is switched on, and the first
# logon powers the machine off, which tells this script the install is done.
#
# Usage: python3 test/os/ROSINST.PY <qemu-system-i386> <release.iso> <out-dir>
#        [--mem MB] [--disk GB] [--timeout MIN]
# Output: <out-dir>/reactos.qcow2, <out-dir>/setup.iso, progress screenshots
#         <out-dir>/shot-NNN.ppm (one a minute) and <out-dir>/serial.log.
# By ages2001, part of GPUWIN (Retro-Driver-Consortium).

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time


def crlf(text):
    return text.replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii")


def sh(*args):
    r = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit("failed: %s\n%s" % (" ".join(args), r.stdout))
    return r.stdout


def iso_file(iso, path, out):
    """one file from the ISO, by its ISO path"""
    sh("xorriso", "-osirrox", "on", "-indev", iso, "-extract", path, out)
    with open(out, "rb") as f:
        return f.read().decode("latin-1").replace("\r\n", "\n")


def set_key(text, section, key, value):
    """set key = value in [section] of an INI text, adding it if missing"""
    out, in_sec, done = [], False, False
    for line in text.split("\n"):
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            if in_sec and not done:
                out.append("%s = %s" % (key, value))
                done = True
            in_sec = s[1:-1].lower() == section.lower()
        elif in_sec and not done and s.split("=")[0].strip().lower() == key.lower() and not s.startswith(";"):
            out.append("%s = %s" % (key, value))
            done = True
            continue
        out.append(line)
    if not done:
        if not in_sec:
            out.append("[%s]" % section)
        out.append("%s = %s" % (key, value))
    return "\n".join(out)


def remaster(iso, out_iso, work):
    ini = iso_file(iso, "/freeldr.ini", os.path.join(work, "freeldr.ini"))
    ini = set_key(ini, "FREELOADER", "DefaultOS", "Setup")
    ini = set_key(ini, "FREELOADER", "TimeOut", "1")
    una = iso_file(iso, "/i386/unattend.inf", os.path.join(work, "unattend.inf"))
    una = set_key(una, "Unattend", "UnattendSetupEnabled", "yes")
    una = set_key(una, "Unattend", "FullName", '"GPUWIN Test"')
    una = set_key(una, "Unattend", "ComputerName", '"GPUWINTEST"')
    una = set_key(una, "Unattend", "InstallationType", "1")
    # the first logon ends the install: power off, so the script sees it
    una = una.rstrip("\n") + "\n\n[GuiRunOnce]\n%SystemRoot%\\system32\\shutdown.exe -s -t 0\n"
    for name, text in (("freeldr.ini", ini), ("unattend.inf", una)):
        with open(os.path.join(work, name), "wb") as f:
            f.write(crlf(text))
    if os.path.exists(out_iso):
        os.remove(out_iso)
    sh("xorriso", "-indev", iso, "-outdev", out_iso, "-boot_image", "any", "replay",
       "-update", os.path.join(work, "freeldr.ini"), "/freeldr.ini",
       "-update", os.path.join(work, "unattend.inf"), "/i386/unattend.inf", "-commit")


def monitor(path, cmd):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(path)
    s.recv(4096)
    s.sendall((cmd + "\n").encode())
    time.sleep(1)
    try:
        s.recv(4096)
    except socket.timeout:
        pass
    s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu")
    ap.add_argument("iso")
    ap.add_argument("out")
    ap.add_argument("--mem", type=int, default=512)
    ap.add_argument("--disk", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=120)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    setup_iso = os.path.join(a.out, "setup.iso")
    with tempfile.TemporaryDirectory() as work:
        remaster(a.iso, setup_iso, work)
    disk = os.path.join(a.out, "reactos.qcow2")
    img = os.path.join(os.path.dirname(a.qemu), "qemu-img")
    if os.path.exists(disk):
        os.remove(disk)
    sh(img, "create", "-q", "-f", "qcow2", disk, "%dG" % a.disk)
    mon = os.path.join(a.out, "monitor.sock")
    # -no-reboot is not used: setup reboots twice; the CD stays in, and
    # isoboot starts the hard disk when nobody presses a key
    q = subprocess.Popen([a.qemu, "-M", "pc", "-m", str(a.mem), "-vga", "std",
                          "-drive", "file=%s,if=ide,index=0,media=disk,format=qcow2" % disk,
                          "-drive", "file=%s,if=ide,index=2,media=cdrom,format=raw,readonly=on" % setup_iso,
                          "-boot", "order=d", "-display", "none",
                          "-serial", "file:%s" % os.path.join(a.out, "serial.log"),
                          "-monitor", "unix:%s,server,nowait" % mon, "-rtc", "base=localtime"])
    start, n = time.time(), 0
    while q.poll() is None:
        time.sleep(60)
        n += 1
        try:
            monitor(mon, "screendump %s" % os.path.join(a.out, "shot-%03d.ppm" % n))
        except OSError:
            pass
        print("minute %d" % n, flush=True)
        if time.time() - start > a.timeout * 60:
            q.kill()
            sys.exit("timed out after %d minutes (see the screenshots)" % a.timeout)
    print("QEMU stopped after %d minutes: install finished" % n)


if __name__ == "__main__":
    main()
