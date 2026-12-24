/*
 * QEMU ATI Rage 128 (Rage 128 GL/VR, Rage 128 Pro, Rage 128 Pro Ultra)
 * emulation for GPUWIN.
 *
 * Register file, CRTC, PLL (PPLL_DIV_0..3 with the reference divider), DAC
 * with the palette applied to direct-colour modes, the monochrome hardware
 * cursor, vertical blank status and interrupt and the 2D engine
 * (gw_r128_accel.inc), following the Rage 128 programming interface as
 * Linux aty128fb, the XFree86 r128 driver and QEMU's ati-vga use it
 * (include/video/aty128.h). Registers without a modelled function keep
 * what is written.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_R128 "gw-r128"
OBJECT_DECLARE_SIMPLE_TYPE(GWR128State, GW_R128)

#define R_MM_INDEX              0x0000
#define R_MM_DATA               0x0004
#define R_CLOCK_CNTL_INDEX      0x0008
#define R_CLOCK_CNTL_DATA       0x000c
#define R_GEN_INT_CNTL          0x0040
#define R_GEN_INT_STATUS        0x0044
#define R_CRTC_GEN_CNTL         0x0050
#define R_CRTC_EXT_CNTL         0x0054
#define R_DAC_CNTL              0x0058
#define R_CRTC_STATUS           0x005c
#define R_PALETTE_INDEX         0x00b0
#define R_PALETTE_DATA          0x00b4
#define R_CNFG_CNTL             0x00e0
#define R_GEN_RESET_CNTL        0x00f0
#define R_CNFG_MEMSIZE          0x00f8
#define R_CONFIG_APER_0_BASE    0x0100
#define R_CONFIG_APER_SIZE      0x0108
#define R_MEM_CNTL              0x0140
#define R_PC_NGUI_CTLSTAT       0x0184
#define R_CRTC_H_TOTAL_DISP     0x0200
#define R_CRTC_V_TOTAL_DISP     0x0208
#define R_CRTC_VLINE_CRNT_VLINE 0x0210
#define R_CRTC_CRNT_FRAME       0x0214
#define R_CRTC_OFFSET           0x0224
#define R_CRTC_PITCH            0x022c
#define R_CUR_OFFSET            0x0260
#define R_CUR_HORZ_VERT_POSN    0x0264
#define R_CUR_HORZ_VERT_OFF     0x0268
#define R_CUR_CLR0              0x026c
#define R_CUR_CLR1              0x0270
#define R_GUI_STAT              0x1740

#define CRTC_CUR_EN             0x00010000
#define CRTC_EXT_DISP_EN        0x01000000
#define CRTC_EN                 0x02000000
#define CRTC_DISPLAY_DIS        0x00000400      /* CRTC_EXT_CNTL */
#define DAC_8BIT_EN             0x00000100
#define CRTC_VBLANK_STAT        0x00000001
#define PLL_WR_EN               0x00000080

/* PLL registers */
#define P_PPLL_REF_DIV          0x03
#define P_PPLL_DIV_0            0x04

#define REF_CLK_MHZ             29.5

enum { VGA_MODE, EXT_MODE };

struct GWR128State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion fb_bar;
    MemoryRegion mmio;
    MemoryRegion io;

    char *model;
    uint16_t dev_id;
    uint32_t chip_rev;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_offset, ext_pitch;     /* bytes */
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint32_t regs[0x4000 / 4];          /* everything as written */
    uint32_t pll[64];
    uint32_t mm_index;
    uint8_t pal_windex, pal_rindex;

    /* host data blit in progress */
    bool host_active;
    int host_row, host_col;
    uint64_t host_acc;
    int host_bits;
};

static inline uint32_t gw_r_reg(GWR128State *s, hwaddr r)
{
    return s->regs[(r & 0x3fff) >> 2];
}

#include "gw_r128_accel.inc"

/* ---- display ------------------------------------------------------------------ */

static int gw_r_bpp(GWR128State *s)
{
    switch ((gw_r_reg(s, R_CRTC_GEN_CNTL) >> 8) & 7) {
    case 2: return 8;
    case 3: return 15;
    case 4: return 16;
    case 5: return 24;
    case 6: return 32;
    }
    return 0;
}

static double gw_r_pixclock_mhz(GWR128State *s)
{
    static const int post[8] = { 1, 2, 4, 8, 3, 0, 6, 12 };
    int sel = (gw_r_reg(s, R_CLOCK_CNTL_INDEX) >> 8) & 3;
    uint32_t div = s->pll[P_PPLL_DIV_0 + sel];
    int ref = s->pll[P_PPLL_REF_DIV] & 0x3ff;
    int fb = div & 0x7ff;
    int pd = post[(div >> 16) & 7];

    if (!ref || !pd || !fb) {
        return 0;
    }
    return REF_CLK_MHZ * fb / (ref * pd);
}

static void gw_r_switch_mode(GWR128State *s)
{
    VGACommonState *vga = &s->vga;
    uint32_t want = CRTC_EXT_DISP_EN | CRTC_EN;

    if ((gw_r_reg(s, R_CRTC_GEN_CNTL) & want) == want) {
        int bpp = gw_r_bpp(s);

        if (!bpp) {
            qemu_log_mask(LOG_UNIMP, "gw-r128: unsupported pixel width\n");
            return;
        }
        s->ext_w = (((gw_r_reg(s, R_CRTC_H_TOTAL_DISP) >> 16) & 0x1ff) + 1) * 8;
        s->ext_h = ((gw_r_reg(s, R_CRTC_V_TOTAL_DISP) >> 16) & 0x7ff) + 1;
        s->ext_bpp = bpp;
        s->ext_offset = gw_r_reg(s, R_CRTC_OFFSET) & 0x07ffffff;
        s->ext_pitch = (gw_r_reg(s, R_CRTC_PITCH) & 0x3ff) * 8 * DIV_ROUND_UP(bpp, 8);
        if (s->mode != EXT_MODE) {
            s->mode = EXT_MODE;
            vbe_ioport_write_index(vga, 0, VBE_DISPI_INDEX_ENABLE);
            vbe_ioport_write_data(vga, 0, VBE_DISPI_DISABLED);
        }
    } else if (s->mode != VGA_MODE) {
        s->mode = VGA_MODE;
        vga->graphic_mode = -1;
    }
}

/* direct colour: each component (widened to 8 bits) through its own
 * palette channel, as the Rage 128 DAC does */
static inline uint32_t gw_r_lut(GWR128State *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;
    unsigned rr = pal[r * 3], gg = pal[g * 3 + 1], bb = pal[b * 3 + 2];

    if (!(gw_r_reg(s, R_DAC_CNTL) & DAC_8BIT_EN)) {
        rr = (rr << 2) | (rr >> 4);
        gg = (gg << 2) | (gg >> 4);
        bb = (bb << 2) | (bb >> 4);
    }
    return 0xff000000 | rr << 16 | gg << 8 | bb;
}

static void gw_r_render_line(GWR128State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_r_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_r_lut(s, ((p >> 10) & 31) << 3, ((p >> 5) & 31) << 3, (p & 31) << 3);
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_r_lut(s, ((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3);
        }
        break;
    case 24:
        for (x = 0; x < w; x++) {
            d[x] = gw_r_lut(s, src[x * 3 + 2], src[x * 3 + 1], src[x * 3]);
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_r_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

/*
 * Monochrome 64x64 cursor: 16 bytes per line, the line's 64-bit AND mask
 * then its 64-bit XOR mask, leftmost pixel in the most significant bit of
 * the first byte. AND 0: CUR_CLR0 (XOR 0) or CUR_CLR1 (XOR 1); AND 1:
 * transparent (XOR 0) or inverted (XOR 1). CUR_HORZ_VERT_OFF hides the
 * first columns and shortens the shown height (the driver moves
 * CUR_OFFSET down for rows above the screen).
 */
static void gw_r_cursor_line(GWR128State *s, uint32_t *d, int scr_y)
{
    uint32_t posn = gw_r_reg(s, R_CUR_HORZ_VERT_POSN), off = gw_r_reg(s, R_CUR_HORZ_VERT_OFF);
    int cx = (posn >> 16) & 0x7ff, cy = posn & 0x7ff;
    int xoff = (off >> 16) & 0x3f, yoff = off & 0x3f;
    uint32_t c0 = gw_r_reg(s, R_CUR_CLR0) & 0xffffff, c1 = gw_r_reg(s, R_CUR_CLR1) & 0xffffff;
    int row = scr_y - cy, i;
    uint32_t base;
    uint64_t am, xm;

    if (!(gw_r_reg(s, R_CRTC_GEN_CNTL) & CRTC_CUR_EN) || row < 0 || row >= 64 - yoff) {
        return;
    }
    base = (gw_r_reg(s, R_CUR_OFFSET) & 0x07ffffff) + row * 16;
    if (base + 16 > s->vga.vram_size) {
        return;
    }
    am = ldq_be_p(s->vga.vram_ptr + base);
    xm = ldq_be_p(s->vga.vram_ptr + base + 8);
    for (i = xoff; i < 64; i++) {
        int sx = cx - xoff + i;
        int a = (am >> (63 - i)) & 1, x = (xm >> (63 - i)) & 1;

        if (sx < 0 || sx >= s->ext_w) {
            continue;
        }
        if (!a) {
            d[sx] = 0xff000000 | (x ? c1 : c0);
        } else if (x) {
            d[sx] ^= 0x00ffffff;
        }
    }
}

static void gw_r_update_ext(GWR128State *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h;
    uint64_t need = (uint64_t)s->ext_offset + (uint64_t)s->ext_pitch * (h - 1) +
                    (uint64_t)w * DIV_ROUND_UP(s->ext_bpp, 8);

    if (w < 64 || h < 64 || need > s->vga.vram_size) {
        return;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));

        if (gw_r_reg(s, R_CRTC_EXT_CNTL) & CRTC_DISPLAY_DIS) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_r_render_line(s, line, s->vga.vram_ptr + s->ext_offset + (uint64_t)s->ext_pitch * y, w);
        gw_r_cursor_line(s, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_r_gfx_update(void *opaque)
{
    GWR128State *s = opaque;

    if (s->mode == EXT_MODE) {
        gw_r_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_r_invalidate(void *opaque)
{
    GWR128State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_r_text_update(void *opaque, uint32_t *chardata)
{
    GWR128State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_r_gfx_ops = {
    .invalidate = gw_r_invalidate,
    .gfx_update = gw_r_gfx_update,
    .text_update = gw_r_text_update,
};

/* ---- vertical timing -------------------------------------------------------- */

static int64_t gw_r_frame_ns(GWR128State *s)
{
    int htot = ((gw_r_reg(s, R_CRTC_H_TOTAL_DISP) & 0x1ff) + 1) * 8;
    int vtot = (gw_r_reg(s, R_CRTC_V_TOTAL_DISP) & 0x7ff) + 1;
    double clk = gw_r_pixclock_mhz(s);

    if (s->mode == EXT_MODE && clk > 1.0 && htot > 8 && vtot > 1) {
        int64_t ns = (int64_t)(htot * (double)vtot * 1000.0 / clk);

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_r_vline(GWR128State *s, bool *vblank)
{
    int vtot = (gw_r_reg(s, R_CRTC_V_TOTAL_DISP) & 0x7ff) + 1;
    int vdisp = ((gw_r_reg(s, R_CRTC_V_TOTAL_DISP) >> 16) & 0x7ff) + 1;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t frame = gw_r_frame_ns(s);
    int line;

    if (vtot < 2 || s->mode != EXT_MODE) {
        vtot = 525;
        vdisp = 480;
    }
    line = (int)(((now - s->frame_start) % frame) * vtot / frame);
    *vblank = line >= vdisp;
    return line;
}

static void gw_r_update_irq(GWR128State *s)
{
    pci_set_irq(&s->dev, !!(gw_r_reg(s, R_GEN_INT_STATUS) & gw_r_reg(s, R_GEN_INT_CNTL) & CRTC_VBLANK_STAT));
}

static void gw_r_vblank(void *opaque)
{
    GWR128State *s = opaque;

    s->regs[R_GEN_INT_STATUS >> 2] |= CRTC_VBLANK_STAT;
    s->regs[R_CRTC_STATUS >> 2] |= 2;           /* CRTC_VBLANK_SAVE */
    s->regs[R_CRTC_CRNT_FRAME >> 2]++;
    gw_r_update_irq(s);
    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_r_frame_ns(s));
}

/* ---- registers ---------------------------------------------------------------- */

static uint32_t gw_r_read32(GWR128State *s, hwaddr r)
{
    bool vbl;

    r &= 0x3ffc;
    switch (r) {
    case R_MM_INDEX:
        return s->mm_index;
    case R_MM_DATA:
        return s->mm_index >= 8 ? gw_r_read32(s, s->mm_index & 0x3ffc) : 0;
    case R_CLOCK_CNTL_DATA:
        return s->pll[gw_r_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f] &
               ((gw_r_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f) == P_PPLL_REF_DIV ? ~0x8000u : ~0u);
    case R_CRTC_STATUS: {
        uint32_t v = gw_r_reg(s, R_CRTC_STATUS) & 2;

        gw_r_vline(s, &vbl);
        return v | (vbl ? 1 : 0);
    }
    case R_CRTC_VLINE_CRNT_VLINE: {
        int line = gw_r_vline(s, &vbl);

        return (line & 0x7ff) << 16 | (gw_r_reg(s, r) & 0x7ff);
    }
    case R_PALETTE_DATA: {
        const uint8_t *p = &s->vga.palette[s->pal_rindex * 3];

        s->pal_rindex++;
        return p[0] << 16 | p[1] << 8 | p[2];
    }
    case R_PALETTE_INDEX:
        return s->pal_windex | (uint32_t)s->pal_rindex << 16;
    case R_CNFG_CNTL:
        return (gw_r_reg(s, r) & ~0x001f0000u) | (s->chip_rev & 0x1f) << 16;
    case R_CNFG_MEMSIZE:
        return s->vga.vram_size;
    case R_CONFIG_APER_0_BASE:
        return pci_get_bar_addr(&s->dev, 0);
    case R_CONFIG_APER_SIZE:
        return 64 * MiB;
    case R_PC_NGUI_CTLSTAT:
        return gw_r_reg(s, r) & ~0x80000000u;  /* pixel cache idle */
    case R_GUI_STAT:
        return 64;                              /* idle, 64 FIFO entries free */
    }
    return gw_r_reg(s, r);
}

static void gw_r_write32(GWR128State *s, hwaddr r, uint32_t val, uint32_t mask)
{
    uint32_t *p;
    bool mode = false;

    r &= 0x3ffc;
    p = &s->regs[r >> 2];
    if (r >= 0x1400 && gw_r_2d_write(s, r, (*p & ~mask) | (val & mask))) {
        return;
    }
    switch (r) {
    case R_MM_INDEX:
        s->mm_index = (s->mm_index & ~mask) | (val & mask);
        return;
    case R_MM_DATA:
        if (s->mm_index >= 8) {
            gw_r_write32(s, s->mm_index & 0x3ffc, val, mask);
        }
        return;
    case R_CLOCK_CNTL_DATA: {
        uint32_t idx = gw_r_reg(s, R_CLOCK_CNTL_INDEX);

        if (idx & PLL_WR_EN) {
            uint32_t *q = &s->pll[idx & 0x3f];

            *q = (*q & ~mask) | (val & mask);
            if ((idx & 0x3f) == P_PPLL_REF_DIV) {
                *q &= ~0x8000u;                 /* the atomic update completes at once */
            }
            gw_r_switch_mode(s);
        }
        return;
    }
    case R_GEN_INT_STATUS:
        *p &= ~(val & mask & CRTC_VBLANK_STAT);  /* write 1 to acknowledge */
        gw_r_update_irq(s);
        return;
    case R_GEN_INT_CNTL:
        *p = (*p & ~mask) | (val & mask);
        gw_r_update_irq(s);
        return;
    case R_CRTC_STATUS:
        if (val & mask & 2) {
            *p &= ~2u;
        }
        return;
    case R_PALETTE_INDEX:
        if (mask & 0xff) {
            s->pal_windex = val;
        }
        if (mask & 0xff0000) {
            s->pal_rindex = val >> 16;
        }
        *p = (*p & ~mask) | (val & mask);
        return;
    case R_PALETTE_DATA: {
        uint8_t *q = &s->vga.palette[s->pal_windex * 3];
        uint8_t lim = (gw_r_reg(s, R_DAC_CNTL) & DAC_8BIT_EN) ? 0xff : 0x3f;

        q[0] = (val >> 16) & lim;
        q[1] = (val >> 8) & lim;
        q[2] = val & lim;
        s->pal_windex++;
        s->vga.full_update_gfx = true;
        return;
    }
    case R_CNFG_MEMSIZE:
    case R_GUI_STAT:
        return;
    case R_CRTC_GEN_CNTL:
    case R_CRTC_EXT_CNTL:
    case R_CRTC_H_TOTAL_DISP:
    case R_CRTC_V_TOTAL_DISP:
    case R_CRTC_OFFSET:
    case R_CRTC_PITCH:
    case R_DAC_CNTL:
    case R_CLOCK_CNTL_INDEX:
        mode = true;
        break;
    }
    *p = (*p & ~mask) | (val & mask);
    if (mode) {
        gw_r_switch_mode(s);
    }
}

static uint64_t gw_r_read(GWR128State *s, hwaddr addr, unsigned size)
{
    uint32_t v = gw_r_read32(s, addr & ~3);

    return extract32(v, (addr & 3) * 8, MIN(size * 8, 32 - (addr & 3) * 8));
}

static void gw_r_write(GWR128State *s, hwaddr addr, uint64_t val, unsigned size)
{
    unsigned sh = (addr & 3) * 8;
    uint32_t mask = (size >= 4 ? 0xffffffffu : ((1u << (size * 8)) - 1)) << sh;

    gw_r_write32(s, addr & ~3, (uint32_t)(val << sh), mask);
}

static uint64_t gw_r_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_r_read(opaque, addr, size);
}

static void gw_r_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_r_write(opaque, addr, val, size);
}

static const MemoryRegionOps gw_r_mmio_ops = {
    .read = gw_r_mmio_read,
    .write = gw_r_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* the I/O BAR reaches the first 256 bytes of registers, the rest through
 * MM_INDEX/MM_DATA */
static uint64_t gw_r_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_r_read(opaque, addr & 0xff, size);
}

static void gw_r_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_r_write(opaque, addr & 0xff, val, size);
}

static const MemoryRegionOps gw_r_io_ops = {
    .read = gw_r_io_read,
    .write = gw_r_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- device life cycle ---------------------------------------------------------- */

static const struct {
    const char *name;
    uint16_t dev_id;
    uint32_t rev;
    const char *rom;
} gw_r_models[] = {
    { "rage128", 0x5245, 0x00, "vgabios-gwr128re.bin" },        /* Rage 128 GL PCI (RE) */
    { "rage128pro", 0x5046, 0x00, "vgabios-gwr128pf.bin" },     /* Rage 128 Pro AGP 4x (PF) */
    { "rage128ultra", 0x5446, 0x00, "vgabios-gwr128tf.bin" },   /* Rage 128 Pro Ultra (TF) */
};

static void gw_r_realize(PCIDevice *dev, Error **errp)
{
    GWR128State *s = GW_R128(dev);
    VGACommonState *vga = &s->vga;
    int i = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_r_models); i++) {
            if (!strcmp(s->model, gw_r_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_r_models)) {
            error_setg(errp, "gw-r128: unknown model '%s' (rage128, rage128pro, rage128ultra)", s->model);
            return;
        }
    }
    s->dev_id = gw_r_models[i].dev_id;
    s->chip_rev = gw_r_models[i].rev;
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    if (dev->romfile && !strcmp(dev->romfile, gw_r_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_r_models[i].rom);
    }
    if (vga->vram_size_mb != 8 && vga->vram_size_mb != 16 && vga->vram_size_mb != 32) {
        error_setg(errp, "gw-r128: vgamem_mb must be 8, 16 or 32");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_r_gfx_ops, s);

    /* BAR0: 64 MB frame buffer aperture, BAR1: 256 bytes of I/O, BAR2: 16 KB of registers */
    memory_region_init(&s->fb_bar, OBJECT(dev), "gw-r128.aperture", 64 * MiB);
    memory_region_add_subregion(&s->fb_bar, 0, &vga->vram);
    memory_region_init_io(&s->io, OBJECT(dev), &gw_r_io_ops, s, "gw-r128.io", 0x100);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_r_mmio_ops, s, "gw-r128.mmio", 0x4000);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fb_bar);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    pci_register_bar(dev, 2, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_r_vblank, s);
}

static void gw_r_reset(DeviceState *d)
{
    GWR128State *s = GW_R128(d);

    vga_common_reset(&s->vga);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->pll, 0, sizeof(s->pll));
    s->mode = VGA_MODE;
    s->mm_index = 0;
    s->pal_windex = s->pal_rindex = 0;
    s->host_active = false;
    s->regs[R_MEM_CNTL >> 2] = 1;               /* SDR SGRAM */
    s->regs[R_DAC_CNTL >> 2] = 0xff000000;      /* DAC_MASK */
    /* what the video BIOS leaves for a VGA mode: about 25 MHz on PPLL_DIV_0 */
    s->pll[P_PPLL_REF_DIV] = 0x3b;
    s->pll[P_PPLL_DIV_0] = 0x00010064;          /* feedback 100, post divider 2 */
    s->pll[P_PPLL_DIV_0 + 1] = 0x00010070;
    s->pll[P_PPLL_DIV_0 + 3] = 0x00010064;
    s->pll[0x0a] = 0x004c4c1e;                  /* X_MPLL_REF_FB_DIV */
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_r_frame_ns(s));
}

static void gw_r_exit(PCIDevice *dev)
{
    GWR128State *s = GW_R128(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
}

static const Property gw_r_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWR128State, vga.vram_size_mb, 16),
    DEFINE_PROP_STRING("model", GWR128State, model),
};

static void gw_r_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_r_reset);
    device_class_set_props(dc, gw_r_properties);
    dc->hotpluggable = false;
    dc->desc = "ATI Rage 128 (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x1002;
    k->device_id = 0x5245;
    k->romfile = "vgabios-gwr128re.bin";     /* test/qemu/MKVGA.PY */
    k->realize = gw_r_realize;
    k->exit = gw_r_exit;
}

static const TypeInfo gw_r_info = {
    .name = TYPE_GW_R128,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWR128State),
    .class_init = gw_r_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_r_register_types(void)
{
    type_register_static(&gw_r_info);
}

type_init(gw_r_register_types)
