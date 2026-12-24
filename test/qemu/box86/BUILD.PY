#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# BUILD.PY - 86Box's video adapters and GWXB.C as one object for QEMU's
# gwx-86box: every name of 86Box is local to it, only gwxb_* stays visible.
# Usage: python3 test/qemu/box86/BUILD.PY <86Box's source tree> <work-dir> <out.o>
# The 86Box tree needs src/include, src/cpu, src/codegen_new, src/video,
# src/timer.c and src/device/i2c.c, i2c_gpio.c, src/mem/i2c_eeprom.c; its files are used unchanged.
# Models of GPUWIN's own on 86Box's VGA core: CARD*.C next to this file.

import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
VIDEO = ["vid_s3.c", "vid_s3_virge.c", "vid_mga.c", "vid_tgui9440.c", "vid_chips_69000.c", "vid_voodoo.c",
         "vid_voodoo_banshee.c", "vid_voodoo_banshee_blitter.c", "vid_voodoo_blitter.c", "vid_voodoo_display.c",
         "vid_voodoo_fb.c", "vid_voodoo_fifo.c", "vid_voodoo_reg.c", "vid_voodoo_render.c", "vid_voodoo_setup.c",
         "vid_voodoo_texture.c", "vid_svga.c", "vid_svga_render.c", "vid_ddc.c", "vid_ddc_edid_custom.c",
         "vid_ati_eeprom.c", "vid_cl54xx.c"]

# corrections of 86Box's models, made in a copy in the work folder
PATCH = {
    # the second dot clock can be programmed as well, and its registers make the clock anew
    "vid_chips_69000.c": [("    if (clock == 1)\n        return 28322000.0;\n\n    int m  = chips->ext_regs[0xc8];\n"
                           "    int n  = chips->ext_regs[0xc9];\n    int pl = ((chips->ext_regs[0xcb] >> 4) & 7);",
                           "    int c = clock == 1 ? 0xc4 : 0xc8;\n    if (clock == 1 && !chips->ext_regs[0xc4])\n        return 28322000.0;\n\n"
                           "    int m  = chips->ext_regs[c];\n    int n  = chips->ext_regs[c + 1];\n    int pl = ((chips->ext_regs[c + 3] >> 4) & 7);"),
                          ("    if (!(chips->ext_regs[0xcb] & 4))", "    if (!(chips->ext_regs[c + 3] & 4))"),
                          # a line is 5 characters longer than CR0, as Linux and XFree86 count
                          ("    if (chips->ext_regs[0x81] & 0x10) {\n        svga->htotal -= 5;\n    }\n", ""),
                          ("        if (!(chips->ext_regs[0x81] & 0x10))\n            svga->htotal -= 5;", "        svga->htotal -= 5;"),
                          ("        if (!(chips->ext_regs[0x81] & 0x10))\n            svga->htotal += 5;", "        svga->htotal += 5;"),
                          ("        case 0xC8:\n        case 0xC9:\n        case 0xCB:\n",
                           "        case 0xC4:\n        case 0xC5:\n        case 0xC7:\n        case 0xC8:\n        case 0xC9:\n        case 0xCB:\n")],
    # 256 colours at twice the clock (SR7's 011), not only in one of its modes
    "vid_cl54xx.c": [("            if ((svga->dispend == 512) && !svga->interlace && gd54xx_is_5434(svga)) {",
                      "            if (((svga->dispend == 512) || ((svga->seqregs[0x07] & 0x0e) == 0x06 && !(gd54xx->ramdac.ctrl & 0x80)))"
                      " && !svga->interlace && gd54xx_is_5434(svga)) {"),
                     ("        if (linedbl)\n            svga->render = svga_render_8bpp_lowres;\n        else {",
                      "        if (linedbl && !((svga->seqregs[0x07] & 0x0e) == 0x06 && !(gd54xx->ramdac.ctrl & 0x80) && gd54xx_is_5434(svga)))\n"
                      "            svga->render = svga_render_8bpp_lowres;\n        else {")],
    # the engine's line length is the screen's, as the registers are now
    "vid_tgui9440.c": [("    tgui->accel.pitch = svga->rowoffset;",
                        "    svga_recalctimings(svga);\n    tgui->accel.pitch = svga->rowoffset;"),
                       # bits 8 and 9 of the line length
                       ("        svga->rowoffset |= 0x100;",
                        "        svga->rowoffset |= svga->crtc[0x29] & 0x30 ? (svga->crtc[0x29] & 0x30) << 4 : 0x100;")],
    # the 2D engine's commands that still wait in the queue: the chip is busy
    "vid_voodoo_banshee.c": [("    int           busy         = (written - voodoo->cmd_read)",
                              "    int           busy         = !FIFO_EMPTY || (written - voodoo->cmd_read)"),
                             # the pointer's place: Linux and XFree86 add 63
                             ("(val & 0x7ff) - 64", "(val & 0x7ff) - 63"),
                             ("((val >> 16) & 0x7ff) - 64", "((val >> 16) & 0x7ff) - 63")],
    # the G400, G450 and G550 on the G100's model: their numbers, 32 MB of memory,
    # the reference clock of 27 MHz, the G450's clock registers and their formula.
    # Not here: the second display, the TV encoder and the warp engines.
    "vid_mga.c": [("    MGA_G100,  /*Productiva G100*/\n", "    MGA_G100,  /*Productiva G100*/\n    MGA_G400, MGA_G450, MGA_G550,\n"),
                  ("    } xpixpll[3];\n", "    } xpixpll[3];\n    uint8_t gwdac[256];\n"),
                  ("mystique_read_xreg(mystique_t *mystique, int reg)\n{\n    uint8_t ret = 0xff;\n",
                   "mystique_read_xreg(mystique_t *mystique, int reg)\n{\n    uint8_t ret = 0xff;\n\n"
                   "    if (mystique->type >= MGA_G400) {\n        if (reg == 0x8c || reg == 0x2f || reg == 0x4f)\n            return 0x40;\n"
                   "        if ((reg >= 0x2c && reg < 0x2f) || (reg >= 0x44 && reg < 0x4f) || reg > 0x7f)\n"
                   "            return mystique->gwdac[reg];\n    }\n"),
                  ("    svga_t *svga = &mystique->svga;\n\n    switch (reg) {\n        case XREG_XCURADDL:\n"
                   "            mystique->cursor.addr = (mystique->cursor.addr & 0x1f00) | val;",
                   "    svga_t *svga = &mystique->svga;\n\n    mystique->gwdac[reg & 0xff] = val;\n    switch (reg) {\n        case XREG_XCURADDL:\n"
                   "            mystique->cursor.addr = (mystique->cursor.addr & 0x7f00) | val;"),
                  ("(mystique->cursor.addr & 0x00ff) | ((val & 0x1f) << 8);",
                   "(mystique->cursor.addr & 0x00ff) | ((val & (mystique->type >= MGA_G400 ? 0x7f : 0x1f)) << 8);"),
                  ("    float fvco = 14318181.0f * ((float) n + 1.0f) / ((float) m + 1.0f);\n",
                   "    if (mystique->type >= MGA_G450) {\n        const uint8_t *g = mystique->gwdac + 0x4c;\n"
                   "        float v = 27000000.0f * (g[1] * 2.0f + 4.0f) / (g[0] + 1.0f);\n"
                   "        return g[2] & 0x40 ? v : v / (1 << ((g[2] & 3) + 1));\n    }\n"
                   "    float fvco = (mystique->type >= MGA_G400 ? 27000000.0f : 14318181.0f) * ((float) n + 1.0f) / ((float) m + 1.0f);\n"),
                  ("(mystique->type >= MGA_2164W) ? 0x1000000 : 0x800000);",
                   "(mystique->type >= MGA_G400) ? 0x2000000 : (mystique->type >= MGA_2164W) ? 0x1000000 : 0x800000);"),
                  ("                if (mystique->type == MGA_G100)\n                    ret = 0x01;",
                   "                if (mystique->type >= MGA_G400)\n                    ret = mystique->type == MGA_G550 ? 0x27 : 0x25;\n"
                   "                else if (mystique->type == MGA_G100)\n                    ret = 0x01;"),
                  ("                if (mystique->type == MGA_G100)\n                    ret = 0x10;\n",
                   "                if (mystique->type == MGA_G550)\n                    ret = 0x25;\n"
                   "                else if (mystique->type == MGA_G100)\n                    ret = 0x10;\n"),
                  ("                ret = (mystique->type == MGA_1164SG) ? 3 : 0;",
                   "                ret = (mystique->type == MGA_1164SG) ? 3 : mystique->type == MGA_G400 ? 4 : mystique->type == MGA_G450 ? 0x82\n"
                   "                    : mystique->type == MGA_G550 ? 1 : 0;"),
                  ("                    mystique->lfb_base = val << 24;", "                    mystique->lfb_base = (mystique->type >= MGA_G400 ? val & 0xfe : val) << 24;"),
                  ("    mystique->vram_size   = device_get_config_int(\"memory\");",
                   "    mystique->vram_size   = mystique->type >= MGA_G400 ? 32 : device_get_config_int(\"memory\");"),
                  ("    else if (mystique->type == MGA_G100)\n        romfn = ROM_G100;", "    else if (mystique->type >= MGA_G100)\n        romfn = ROM_G100;"),
                  ("    if (mystique->type == MGA_G100)\n        rom_init(", "    if (mystique->type >= MGA_G100)\n        rom_init("),
                  ("        if (mystique->type == MGA_G100)\n            mystique->svga.decode_mask = 0xffffff;",
                   "        if (mystique->type >= MGA_G100)\n            mystique->svga.decode_mask = mystique->type >= MGA_G400 ? 0x1ffffff : 0xffffff;"),
                  ("#ifdef USE_G100\nconst device_t productiva_g100_device = {\n",
                   "#define GWMGA(n, t, x) const device_t n##_device = { .name = \"Matrox Millennium \" x, .internal_name = #n, .flags = DEVICE_AGP, \\\n"
                   "    .local = t, .init = mystique_init, .close = mystique_close, .speed_changed = mystique_speed_changed, \\\n"
                   "    .force_redraw = mystique_force_redraw, .config = millennium_ii_config };\n"
                   "GWMGA(g400, MGA_G400, \"G400\")\nGWMGA(g450, MGA_G450, \"G450\")\nGWMGA(g550, MGA_G550, \"G550\")\n\n"
                   "#ifdef USE_G100\nconst device_t productiva_g100_device = {\n")],
}


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)


def main():
    b, w, out = sys.argv[1:4]
    s = os.path.join(b, "src")
    os.makedirs(w, exist_ok=True)
    cf = ["gcc", "-O2", "-fPIC", "-w", "-DUSE_NEW_DYNAREC", "-DUSE_G100", "-DEMU_BUILD_NUM=0", '-DEMU_VERSION="GPUWIN"',
          "-I" + s + "/include", "-I" + s + "/cpu", "-I" + s + "/codegen_new", "-I" + HERE]
    src = [os.path.join(s, "video", f) for f in VIDEO] + sorted(glob.glob(s + "/video/ramdac/*.c")) \
        + sorted(glob.glob(s + "/video/clockgen/*.c")) + [s + "/timer.c", s + "/device/i2c.c", s + "/device/i2c_gpio.c", s + "/mem/i2c_eeprom.c"] \
        + [os.path.join(HERE, "GWXB.C")] + sorted(glob.glob(os.path.join(HERE, "CARD*.C")))
    hdr = max(os.path.getmtime(f) for f in glob.glob(os.path.join(HERE, "*.H")))
    objs = []
    for f in src:
        o = os.path.join(w, os.path.splitext(os.path.basename(f))[0] + ".o")
        objs.append(o)
        if os.path.exists(o) and os.path.getmtime(o) > max(os.path.getmtime(f), hdr if f.endswith(".C") else 0):
            continue
        if os.path.basename(f) in PATCH:
            with open(f) as h:
                t = h.read()
            for a, b86 in PATCH[os.path.basename(f)]:
                if t.count(a) != 1:
                    sys.exit("%s: not the text to correct: %s" % (f, a))
                t = t.replace(a, b86)
            f = os.path.join(w, os.path.basename(f))
            with open(f, "w") as h:
                h.write(t)
        run(cf + (["-x", "c"] if f.endswith(".C") else []) + ["-c", f, "-o", o])
    run(["ld", "-r", "-o", out] + objs)
    run(["objcopy", "--wildcard", "--keep-global-symbol=gwxb_*", out])


main()
