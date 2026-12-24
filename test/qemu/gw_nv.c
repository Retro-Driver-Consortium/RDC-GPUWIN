/*
 * QEMU NVIDIA NV4 family (Riva TNT, TNT2, TNT2 Ultra, Vanta, TNT2 M64)
 * emulation for GPUWIN.
 *
 * Register blocks in BAR0 as Linux rivafb (drivers/video/fbdev/riva) and
 * nvidiafb use them: PMC, PFIFO with the channel 0 USER area, PTIMER, the
 * VGA register mirrors (PVIO, PCIO, PDIO), PFB, PEXTDEV, PGRAPH with the
 * 2D objects (gw_nv_accel.inc), PCRTC, PRAMDAC and PRAMIN. The display
 * follows the VGA CRTC with the NV extended registers (CR19, CR1A, CR25,
 * CR28, CR2D, CR41), the start address in PCRTC, the VPLL in PRAMDAC and
 * PRAMDAC_GENERAL_CONTROL (565, 8 bits per colour, palette for direct
 * colour). The 32x32 A1R5G5B5 hardware cursor comes from instance memory
 * or video memory as CR30/CR31/CR2F say. The VGA side is QEMU's VGA with
 * the Bochs VBE interface for SeaVGABIOS.
 *
 * Instance memory (PRAMIN, 1 MB) is kept apart from the frame buffer
 * here; on the chip it is the top of video memory.
 *
 * The Riva 128 (NV3, SGS-Thomson vendor ID 12D2) as rivafb drives it:
 * PRAMIN also at BAR1 + 0xC00000, strapped SGRAM size in PFB_BOOT_0
 * (0: 8 MB, 2: 4 MB), vertical blank in PGRAPH_INTR_0 bit 8 (rivafb's
 * PCRTC is PGRAPH on NV3), the start address in CR0D/CR0C/CR19/CR2D, the
 * cursor in instance memory at CR31 bits 3-7 (address bits 11-15), 15-bit
 * colour only, and the NV3 PGRAPH objects (gw_nv_accel.inc).
 *
 * GeForce 256 to GeForce 7 (NV10, NV20, NV30, NV40 families) as nvidiafb
 * drives them: memory size in PFB 0x20C, the DMA channel and the NV10/NV40
 * objects (gw_nv_accel.inc), the two-stage pixel PLL (PRAMDAC 0x578) of
 * NV31, NV36 and NV40 and later, and DDC on CR3E/CR3F with a CRT
 * monitor's EDID (analog input). The second head, flat panel and TV
 * outputs, overlay and 3D are not modelled.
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
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_NV "gw-nv"
OBJECT_DECLARE_SIMPLE_TYPE(GWNVState, GW_NV)

#define NV_PMC          0x000000
#define NV_PFIFO        0x002000
#define NV_PTIMER       0x009000
#define NV_PVIO         0x0c0000
#define NV_PFB          0x100000
#define NV_PEXTDEV      0x101000
#define NV_PGRAPH       0x400000
#define NV_PCRTC        0x600000
#define NV_PCIO         0x601000
#define NV_PRAMDAC      0x680000
#define NV_PDIO         0x681000
#define NV_PRAMIN       0x700000
#define NV_USER         0x800000

#define PRAMIN_SIZE     (1 * MiB)

enum { VGA_MODE, EXT_MODE };

struct GWNVState {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion mmio;
    MemoryRegion fb_bar;
    MemoryRegion pramin_win;            /* NV3: PRAMIN at BAR1 + 0xC00000 */
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;
    bool ddc_scl, ddc_sda;              /* DDC line levels (CR3E/CR3F) */

    char *model;
    uint16_t dev_id;
    bool nv3;
    int arch;                           /* 0x03, 0x04, 0x10, 0x20, 0x30, 0x40 */
    uint32_t boot0;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_start, ext_pitch;
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint32_t pmc[0x9000 / 4];           /* PMC, PBUS, the NV40 clock PLLs (0x4000) */
    uint32_t pfifo[0x2000 / 4];
    uint32_t pfb[0x1000 / 4];
    uint32_t pextdev[0x1000 / 4];
    uint32_t pgraph[0x2000 / 4];
    uint32_t pcrtc[0x1000 / 4];
    uint32_t pramdac[0x1000 / 4];
    uint8_t *pramin;

    /* PGRAPH object state (gw_nv_accel.inc) */
    uint32_t subch_inst[8];             /* instance byte offset, 0 if unbound */
    uint32_t subch_cls[8];              /* class (NV3: mapped to NV4's) */
    uint32_t dma_put, dma_get;          /* DMA channel, bytes into the push buffer */
    int surf_bypp;                      /* GeForce 2D surfaces: format, */
    uint32_t surf_off[2], surf_pitch[2];/* source and destination */
    uint32_t rop;
    uint32_t patt_shape, patt_color[2], patt_mono[2];
    uint32_t uclip_x, uclip_y, uclip_w, uclip_h;
    uint32_t blit_in, blit_out;
    uint32_t gdi_color1a;
    uint32_t gdi_clip[2], gdi_color0, gdi_color1, gdi_size_in, gdi_size_out, gdi_point;
    bool gdi_active;                    /* monochrome data expected */
    bool gdi_opaque;                    /* E: background drawn, C: transparent */
    int gdi_col, gdi_row;
    uint32_t gdi_inst;
};

/* ---- helpers ---------------------------------------------------------------- */

static inline uint8_t gw_nv_cr(GWNVState *s, int i)
{
    return s->vga.cr[i];
}

static uint32_t gw_nv_crystal_khz(GWNVState *s)
{
    return (s->pextdev[0] & 0x40) ? 14318 : 13500;
}

/* VPLL: (crystal * N / M) >> P, as rivafb's CalcVClock */
static uint32_t gw_nv_vclk_khz(GWNVState *s)
{
    uint32_t v = s->pramdac[0x508 / 4];
    uint32_t m = v & 0xff, n = (v >> 8) & 0xff, p = (v >> 16) & 7;

    uint64_t f;

    if (!m) {
        return 0;
    }
    f = (uint64_t)gw_nv_crystal_khz(s) * n / m;
    if (s->arch >= 0x30 && (s->pramdac[0x578 / 4] & 0x80000000)) {
        /* the second stage (vpllB): NB / MB */
        uint32_t b = s->pramdac[0x578 / 4], mb = b & 0xff, nb = (b >> 8) & 0xff;

        if (mb) {
            f = (uint64_t)gw_nv_crystal_khz(s) * nb * n / (mb * m);
        }
    }
    return (uint32_t)(f >> p);
}

static void gw_nv_decode(GWNVState *s)
{
    int depth = gw_nv_cr(s, 0x28) & 3;
    uint32_t gen = s->pramdac[0x600 / 4];

    if (!depth) {
        if (s->mode != VGA_MODE) {
            s->mode = VGA_MODE;
            s->vga.graphic_mode = -1;
        }
        return;
    }
    s->ext_w = ((gw_nv_cr(s, 0x01) | (gw_nv_cr(s, 0x2d) & 2) << 7) + 1) * 8;
    s->ext_h = (gw_nv_cr(s, 0x12) | (gw_nv_cr(s, 0x07) & 2) << 7 | (gw_nv_cr(s, 0x07) & 0x40) << 3 |
                (gw_nv_cr(s, 0x25) & 2) << 9 | (gw_nv_cr(s, 0x41) & 4) << 9) + 1;
    s->ext_bpp = depth == 1 ? 8 : depth == 3 ? 32 : (gen & 0x1000) ? 16 : 15;
    s->ext_pitch = (gw_nv_cr(s, 0x13) | ((gw_nv_cr(s, 0x19) >> 5) & 7) << 8) * 8;
    if (s->nv3) {
        s->ext_start = (gw_nv_cr(s, 0x0d) | gw_nv_cr(s, 0x0c) << 8 | (gw_nv_cr(s, 0x19) & 0x1f) << 16 |
                        (gw_nv_cr(s, 0x2d) & 0x60) << 16) << 2;
    } else {
        s->ext_start = s->pcrtc[0x800 / 4] & 0x1fffffc;
    }
    if (s->mode != EXT_MODE) {
        s->mode = EXT_MODE;
        vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
        vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
    }
}

/* ---- display ------------------------------------------------------------------ */

static inline uint32_t gw_nv_lut(GWNVState *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;
    uint32_t gen = s->pramdac[0x600 / 4];
    unsigned rr = r, gg = g, bb = b;

    if (s->ext_bpp == 8 || (gen & 0x30)) {      /* PIXMIX: through the palette */
        rr = pal[r * 3];
        gg = pal[g * 3 + 1];
        bb = pal[b * 3 + 2];
        if (!(gen & 0x00100000)) {              /* 6 bits per colour */
            rr = (rr << 2) | (rr >> 4);
            gg = (gg << 2) | (gg >> 4);
            bb = (bb << 2) | (bb >> 4);
        }
    }
    return 0xff000000 | (rr & 0xff) << 16 | (gg & 0xff) << 8 | (bb & 0xff);
}

static void gw_nv_render_line(GWNVState *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_nv_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_nv_lut(s, ((p >> 10) & 31) << 3 | ((p >> 12) & 7), ((p >> 5) & 31) << 3 | ((p >> 7) & 7),
                             (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_nv_lut(s, ((p >> 11) & 31) << 3 | ((p >> 13) & 7), ((p >> 5) & 63) << 2 | ((p >> 9) & 3),
                             (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_nv_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

/*
 * 32x32 cursor, A1R5G5B5, 64 bytes a line. Alpha set: the colour; alpha
 * clear: XORed onto the screen, so 0 is transparent.
 */
static void gw_nv_cursor_line(GWNVState *s, uint32_t *d, int y)
{
    uint32_t pos = s->pramdac[0x300 / 4];
    int cx = (int16_t)(pos & 0xffff), cy = (int16_t)(pos >> 16);
    int row = y - cy, i;
    uint32_t addr;
    const uint8_t *img;
    uint64_t lim;

    if (!(gw_nv_cr(s, 0x31) & 1) || row < 0 || row >= 32) {
        return;
    }
    if (s->nv3) {
        addr = (gw_nv_cr(s, 0x30) & 0x7f) << 16 | (gw_nv_cr(s, 0x31) >> 3) << 11;
    } else {
        addr = (gw_nv_cr(s, 0x30) & 0x7f) << 17 | (gw_nv_cr(s, 0x31) >> 2) << 11 |
               (uint32_t)gw_nv_cr(s, 0x2f) << 24;
    }
    if (gw_nv_cr(s, 0x30) & 0x80) {
        img = s->vga.vram_ptr;
        lim = s->vga.vram_size;
    } else {
        img = s->pramin;
        lim = PRAMIN_SIZE;
    }
    if ((uint64_t)addr + (row + 1) * 64 > lim) {
        return;
    }
    img += addr + row * 64;
    for (i = 0; i < 32; i++) {
        int sx = cx + i;
        uint16_t p = lduw_le_p(img + i * 2);
        uint32_t c = ((p >> 10) & 31) << 19 | ((p >> 5) & 31) << 11 | (p & 31) << 3;

        if (sx < 0 || sx >= s->ext_w) {
            continue;
        }
        c |= (c >> 5) & 0x070707;
        if (p & 0x8000) {
            d[sx] = 0xff000000 | c;
        } else if (p & 0x7fff) {
            d[sx] ^= c;
        }
    }
}

static void gw_nv_update_ext(GWNVState *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h, bypp = s->ext_bpp == 15 ? 2 : s->ext_bpp / 8;
    uint64_t need = (uint64_t)s->ext_start + (uint64_t)s->ext_pitch * (h - 1) + (uint64_t)w * bypp;
    bool off = (s->vga.sr[1] & 0x20) || (gw_nv_cr(s, 0x1a) & 0xc0);

    if (w < 64 || h < 64 || need > s->vga.vram_size) {
        return;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));

        if (off) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_nv_render_line(s, line, s->vga.vram_ptr + s->ext_start + (uint64_t)s->ext_pitch * y, w);
        gw_nv_cursor_line(s, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_nv_gfx_update(void *opaque)
{
    GWNVState *s = opaque;

    gw_nv_decode(s);
    if (s->mode == EXT_MODE) {
        gw_nv_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_nv_invalidate(void *opaque)
{
    GWNVState *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_nv_text_update(void *opaque, uint32_t *chardata)
{
    GWNVState *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_nv_gfx_ops = {
    .invalidate = gw_nv_invalidate,
    .gfx_update = gw_nv_gfx_update,
    .text_update = gw_nv_text_update,
};

/* ---- vertical timing ---------------------------------------------------------- */

static int gw_nv_htotal(GWNVState *s)
{
    return ((gw_nv_cr(s, 0x00) | (gw_nv_cr(s, 0x2d) & 1) << 8) + 5) * 8;
}

static int gw_nv_vtotal(GWNVState *s)
{
    return (gw_nv_cr(s, 0x06) | (gw_nv_cr(s, 0x07) & 1) << 8 | (gw_nv_cr(s, 0x07) & 0x20) << 4 |
            (gw_nv_cr(s, 0x25) & 1) << 10 | (gw_nv_cr(s, 0x41) & 1) << 11) + 2;
}

static int64_t gw_nv_frame_ns(GWNVState *s)
{
    uint32_t clk = gw_nv_vclk_khz(s);
    int htot = gw_nv_htotal(s), vtot = gw_nv_vtotal(s);

    if (s->mode == EXT_MODE && clk > 1000 && htot > 64 && vtot > 64) {
        int64_t ns = (int64_t)htot * vtot * 1000000 / clk;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static void gw_nv_update_irq(GWNVState *s)
{
    bool crtc = s->pcrtc[0x100 / 4] & s->pcrtc[0x140 / 4] & 1;

    if (s->nv3) {
        /* NV3: vertical blank is PGRAPH_INTR_0 bit 8, PMC bit 12 */
        bool gr = s->pgraph[0x100 / 4] & s->pgraph[0x140 / 4] & 0x100;

        s->pmc[0x100 / 4] = (s->pmc[0x100 / 4] & ~(1u << 12)) | (gr ? 1u << 12 : 0);
        pci_set_irq(&s->dev, (s->pmc[0x140 / 4] & 1) && s->pmc[0x100 / 4]);
        return;
    }
    s->pmc[0x100 / 4] = (s->pmc[0x100 / 4] & ~(1u << 24)) | (crtc ? 1u << 24 : 0);
    pci_set_irq(&s->dev, (s->pmc[0x140 / 4] & 1) && s->pmc[0x100 / 4]);
}

static void gw_nv_vblank(void *opaque)
{
    GWNVState *s = opaque;

    if (s->nv3) {
        s->pgraph[0x100 / 4] |= 0x100;
    } else {
        s->pcrtc[0x100 / 4] |= 1;
    }
    gw_nv_update_irq(s);
    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_nv_frame_ns(s));
}

#include "gw_nv_accel.inc"

/* channel 0 in DMA mode (PFIFO_CACHE1_PUSH1: bit 8, NV40 bit 16) */
static bool gw_nv_dma_mode(GWNVState *s)
{
    return s->arch >= 0x10 && (s->pfifo[0x1204 / 4] & 0x00010100);
}

/* ---- DDC ------------------------------------------------------------------------ */

/* CR3F bit 5 SCL, bit 4 SDA (1: released); CR3E bit 2 SCL, bit 3 SDA in.
 * The monitor is on this pair; CR36/CR37 and CR50/CR51 have nothing. */
static void gw_nv_ddc(GWNVState *s)
{
    uint8_t v = s->vga.cr[0x3f];
    bool c = v & 0x20, d = v & 0x10;

    bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, c);
    s->ddc_sda = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, d);
    s->ddc_scl = c;
}

static uint8_t gw_nv_ddc_in(GWNVState *s, int idx)
{
    uint8_t v = s->vga.cr[idx] & ~0x0c, out = s->vga.cr[idx + 1];

    if (idx == 0x3e) {
        return v | (s->ddc_scl ? 4 : 0) | (s->ddc_sda ? 8 : 0);
    }
    return v | ((out & 0x20) ? 4 : 0) | ((out & 0x10) ? 8 : 0);
}

/* ---- registers ---------------------------------------------------------------- */

static uint32_t gw_nv_reg_read(GWNVState *s, hwaddr a)
{
    if (a >= NV_PFIFO && a < NV_PFIFO + 0x2000) {
        return s->pfifo[(a - NV_PFIFO) >> 2];
    }
    if (a < NV_PMC + 0x9000) {
        return a == 0 ? s->boot0 : s->pmc[a >> 2];
    }
    if (a >= NV_PTIMER && a < NV_PTIMER + 0x1000) {
        uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        switch (a - NV_PTIMER) {
        case 0x400: return (uint32_t)ns & ~0x1fu;
        case 0x410: return ns >> 32;
        }
        return 0;
    }
    if (a >= NV_PFB && a < NV_PFB + 0x1000) {
        return s->pfb[(a - NV_PFB) >> 2];
    }
    if (a >= NV_PEXTDEV && a < NV_PEXTDEV + 0x1000) {
        return s->pextdev[(a - NV_PEXTDEV) >> 2];
    }
    if (a >= NV_PGRAPH && a < NV_PGRAPH + 0x2000) {
        if (a - NV_PGRAPH == (s->nv3 ? 0x6b0 : 0x700)) {
            return 0;                           /* PGRAPH_STATUS: idle */
        }
        return s->pgraph[(a - NV_PGRAPH) >> 2];
    }
    if (a >= NV_PCRTC && a < NV_PCRTC + 0x1000) {
        if (a - NV_PCRTC == 0x808) {            /* RASTER: current line, vblank bit 16 */
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), f = gw_nv_frame_ns(s);
            int vt = gw_nv_vtotal(s), line = (int)(((now - s->frame_start) % f) * vt / f);

            gw_nv_decode(s);
            return line | (s->mode == EXT_MODE && line >= s->ext_h ? 1u << 16 : 0);
        }
        return s->pcrtc[(a - NV_PCRTC) >> 2];
    }
    if (a >= NV_PRAMDAC && a < NV_PRAMDAC + 0x1000) {
        uint32_t v = s->pramdac[(a - NV_PRAMDAC) >> 2];

        if (a - NV_PRAMDAC == 0x608 && (v & 0x1000)) {
            v |= 1u << 28;                      /* load detection: a monitor is there */
        }
        return v;
    }
    return 0;
}

static void gw_nv_reg_write(GWNVState *s, hwaddr a, uint32_t v)
{
    if (a < NV_PMC + 0x9000 && !(a >= NV_PFIFO && a < NV_PFIFO + 0x2000)) {
        if (a == 0x100) {
            return;                             /* PMC_INTR_0 is read only */
        }
        s->pmc[a >> 2] = v;
        gw_nv_update_irq(s);
    } else if (a >= NV_PFIFO && a < NV_PFIFO + 0x2000) {
        s->pfifo[(a - NV_PFIFO) >> 2] = v;
        if (a - NV_PFIFO == 0x1240) {
            s->dma_put = v & 0x1ffffffc;        /* CACHE1_DMA_PUT */
        } else if (a - NV_PFIFO == 0x1244) {
            s->dma_get = v & 0x1ffffffc;        /* CACHE1_DMA_GET */
        }
    } else if (a >= NV_PFB && a < NV_PFB + 0x1000) {
        if (a - NV_PFB != 0) {                  /* PFB_BOOT_0 is strapped */
            s->pfb[(a - NV_PFB) >> 2] = v;
        }
    } else if (a >= NV_PEXTDEV && a < NV_PEXTDEV + 0x1000) {
        s->pextdev[(a - NV_PEXTDEV) >> 2] = v;
    } else if (a >= NV_PGRAPH && a < NV_PGRAPH + 0x2000) {
        if (s->nv3 && a - NV_PGRAPH == 0x100) {
            s->pgraph[0x100 / 4] &= ~v;         /* NV3 PGRAPH_INTR_0: write 1 to clear */
            gw_nv_update_irq(s);
            return;
        }
        s->pgraph[(a - NV_PGRAPH) >> 2] = v;
        if (s->nv3 && a - NV_PGRAPH == 0x140) {
            gw_nv_update_irq(s);
        }
    } else if (a >= NV_PCRTC && a < NV_PCRTC + 0x1000) {
        if (a - NV_PCRTC == 0x100) {
            s->pcrtc[0x100 / 4] &= ~v;          /* write 1 to clear */
        } else {
            s->pcrtc[(a - NV_PCRTC) >> 2] = v;
        }
        gw_nv_update_irq(s);
    } else if (a >= NV_PRAMDAC && a < NV_PRAMDAC + 0x1000) {
        s->pramdac[(a - NV_PRAMDAC) >> 2] = v;
    }
}

static bool gw_nv_is_vga(hwaddr a)
{
    return (a >= NV_PVIO && a < NV_PVIO + 0x400) || (a >= NV_PCIO && a < NV_PCIO + 0x400) ||
           (a >= NV_PDIO && a < NV_PDIO + 0x400);
}

static uint64_t gw_nv_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWNVState *s = opaque;
    uint32_t v = 0;
    unsigned i;

    if (gw_nv_is_vga(addr)) {
        for (i = 0; i < size; i++) {
            unsigned port = (addr + i) & 0x3ff;
            int idx = s->vga.cr_index;

            if (port == 0x3d5 && (idx == 0x3e || idx == 0x36 || idx == 0x50) && s->arch >= 0x04) {
                v |= gw_nv_ddc_in(s, idx) << (i * 8);
            } else {
                v |= vga_ioport_read(&s->vga, port) << (i * 8);
            }
        }
        return v;
    }
    if (addr >= NV_PRAMIN && addr < NV_PRAMIN + PRAMIN_SIZE) {
        return ldn_le_p(s->pramin + (addr - NV_PRAMIN), size);
    }
    if (addr >= NV_USER && addr < NV_USER + 0x10000) {
        if (gw_nv_dma_mode(s) && (addr & 0xfffc) == 0x40) {
            return s->dma_put;
        }
        if (gw_nv_dma_mode(s) && (addr & 0xfffc) == 0x44) {
            return s->dma_get;
        }
        return (addr & 0x1ffc) == 0x10 ? (size == 4 ? 0x7c << 2 : (0x7c << 2) & 0xffff) : 0;
    }
    v = gw_nv_reg_read(s, addr & ~3);
    return extract32(v, (addr & 3) * 8, MIN(size * 8, 32 - (addr & 3) * 8));
}

static void gw_nv_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWNVState *s = opaque;
    unsigned i;

    if (gw_nv_is_vga(addr)) {
        for (i = 0; i < size; i++) {
            unsigned port = (addr + i) & 0x3ff;

            vga_ioport_write(&s->vga, port, (val >> (i * 8)) & 0xff);
            if (port == 0x3d5 && s->vga.cr_index == 0x3f) {
                gw_nv_ddc(s);
            }
        }
        return;
    }
    if (addr >= NV_PRAMIN && addr < NV_PRAMIN + PRAMIN_SIZE) {
        stn_le_p(s->pramin + (addr - NV_PRAMIN), size, val);
        return;
    }
    if (addr >= NV_USER && addr < NV_USER + 0x10000) {
        if (gw_nv_dma_mode(s) && (addr & 0xfffc) == 0x40) {
            s->dma_put = val & 0x1ffffffc;
            gw_nv_dma_run(s);
            return;
        }
        if (size == 4 && !(addr & 3)) {
            gw_nv_method(s, (addr >> 13) & 7, addr & 0x1ffc, val);
        }
        return;
    }
    if (size == 4) {
        gw_nv_reg_write(s, addr & ~3, val);
    } else {
        unsigned sh = (addr & 3) * 8;
        uint32_t mask = ((1u << (size * 8)) - 1) << sh;
        uint32_t old = gw_nv_reg_read(s, addr & ~3);

        gw_nv_reg_write(s, addr & ~3, (old & ~mask) | ((uint32_t)(val << sh) & mask));
    }
}

/* NV3: instance memory through the frame buffer BAR */
static uint64_t gw_nv_pramin_read(void *opaque, hwaddr addr, unsigned size)
{
    GWNVState *s = opaque;

    return addr + size <= PRAMIN_SIZE ? ldn_le_p(s->pramin + addr, size) : 0;
}

static void gw_nv_pramin_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWNVState *s = opaque;

    if (addr + size <= PRAMIN_SIZE) {
        stn_le_p(s->pramin + addr, size, val);
    }
}

static const MemoryRegionOps gw_nv_pramin_ops = {
    .read = gw_nv_pramin_read,
    .write = gw_nv_pramin_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps gw_nv_mmio_ops = {
    .read = gw_nv_mmio_read,
    .write = gw_nv_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- device life cycle ---------------------------------------------------------- */

static const struct {
    const char *name;
    uint16_t vendor_id, dev_id;
    uint32_t boot0;
    uint32_t vram_mb;
    const char *rom;
    int arch;
} gw_nv_models[] = {
    { "tnt", 0x10de, 0x0020, 0x20004000, 16, "vgabios-gwnv0020.bin", 0x04 },
    { "tnt2", 0x10de, 0x0028, 0x20104000, 32, "vgabios-gwnv0028.bin", 0x04 },
    { "tnt2ultra", 0x10de, 0x0029, 0x20104000, 32, "vgabios-gwnv0029.bin", 0x04 },
    { "vanta", 0x10de, 0x002c, 0x20104000, 16, "vgabios-gwnv002c.bin", 0x04 },
    { "tnt2m64", 0x10de, 0x002d, 0x20104000, 32, "vgabios-gwnv002d.bin", 0x04 },
    { "riva128", 0x12d2, 0x0018, 0x00030100, 4, "vgabios-gwnv0018.bin", 0x03 },     /* NV3, SGRAM */
    { "geforce256", 0x10de, 0x0100, 0x010000a5, 32, "vgabios-gwnv0100.bin", 0x10 },
    { "geforce2mx", 0x10de, 0x0110, 0x011000a3, 32, "vgabios-gwnv0110.bin", 0x10 },
    { "geforce2gts", 0x10de, 0x0150, 0x015000a4, 32, "vgabios-gwnv0150.bin", 0x10 },
    { "geforce4mx", 0x10de, 0x0171, 0x017000a3, 64, "vgabios-gwnv0171.bin", 0x10 },
    { "geforce3", 0x10de, 0x0200, 0x020000a3, 64, "vgabios-gwnv0200.bin", 0x20 },
    { "geforce4ti", 0x10de, 0x0250, 0x025000a3, 128, "vgabios-gwnv0250.bin", 0x20 },
    { "fx5600", 0x10de, 0x0312, 0x031100a2, 128, "vgabios-gwnv0312.bin", 0x30 },
    { "fx5200", 0x10de, 0x0322, 0x034000a1, 128, "vgabios-gwnv0322.bin", 0x30 },
    { "fx5900", 0x10de, 0x0331, 0x035000a1, 128, "vgabios-gwnv0331.bin", 0x30 },
    { "geforce6800", 0x10de, 0x0040, 0x040000a1, 256, "vgabios-gwnv0040.bin", 0x40 },
    { "geforce6600", 0x10de, 0x0141, 0x043000a1, 128, "vgabios-gwnv0141.bin", 0x40 },
    { "geforce6200", 0x10de, 0x0161, 0x044000a1, 128, "vgabios-gwnv0161.bin", 0x40 },
    { "geforce7800", 0x10de, 0x0091, 0x047000a1, 256, "vgabios-gwnv0091.bin", 0x40 },
    { "geforce7600", 0x10de, 0x0391, 0x04b000a1, 256, "vgabios-gwnv0391.bin", 0x40 },
    { "geforce7300", 0x10de, 0x01d1, 0x046000a1, 128, "vgabios-gwnv01d1.bin", 0x40 },
};

static void gw_nv_realize(PCIDevice *dev, Error **errp)
{
    GWNVState *s = GW_NV(dev);
    VGACommonState *vga = &s->vga;
    int i = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_nv_models); i++) {
            if (!strcmp(s->model, gw_nv_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_nv_models)) {
            error_setg(errp, "gw-nv: unknown model '%s' (riva128, tnt, tnt2, tnt2ultra, vanta, tnt2m64, "
                       "geforce256, geforce2mx, geforce2gts, geforce4mx, geforce3, geforce4ti, fx5600, "
                       "fx5200, fx5900, geforce6800, geforce6600, geforce6200, geforce7800, geforce7600, "
                       "geforce7300)", s->model);
            return;
        }
    }
    s->dev_id = gw_nv_models[i].dev_id;
    s->boot0 = gw_nv_models[i].boot0;
    s->nv3 = (s->dev_id & 0xfff0) == 0x0010;
    s->arch = gw_nv_models[i].arch;
    pci_set_word(dev->config + PCI_VENDOR_ID, gw_nv_models[i].vendor_id);
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    /* the class default comes in after realize: the model's own ROM */
    if (!dev->romfile || !strcmp(dev->romfile, gw_nv_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_nv_models[i].rom);
    }
    if (!vga->vram_size_mb) {
        vga->vram_size_mb = gw_nv_models[i].vram_mb;
    }
    if (vga->vram_size_mb != 4 && vga->vram_size_mb != 8 && vga->vram_size_mb != 16 &&
        vga->vram_size_mb != 32 && vga->vram_size_mb != 64 && vga->vram_size_mb != 128 &&
        vga->vram_size_mb != 256) {
        error_setg(errp, "gw-nv: vgamem_mb must be 4 to 256 (a power of two)");
        return;
    }
    if (s->arch < 0x10 && vga->vram_size_mb > 32) {
        error_setg(errp, "gw-nv: the Riva TNT family has up to 32 MB");
        return;
    }
    if (s->nv3 && vga->vram_size_mb > 8) {
        error_setg(errp, "gw-nv: the Riva 128 has 4 or 8 MB");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_nv_gfx_ops, s);
    s->pramin = g_malloc0(PRAMIN_SIZE);

    /* BAR0: 16 MB of registers, BAR1: the frame buffer (32 MB aperture;
     * NV3: 16 MB with instance memory at 12 MB) */
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_nv_mmio_ops, s, "gw-nv.mmio", 16 * MiB);
    memory_region_init(&s->fb_bar, OBJECT(dev), "gw-nv.fb",
                       s->nv3 ? 16 * MiB : MAX(32 * MiB, (uint64_t)vga->vram_size));
    memory_region_add_subregion(&s->fb_bar, 0, &vga->vram);
    if (s->nv3) {
        memory_region_init_io(&s->pramin_win, OBJECT(dev), &gw_nv_pramin_ops, s, "gw-nv.pramin",
                              PRAMIN_SIZE);
        memory_region_add_subregion(&s->fb_bar, 0xc00000, &s->pramin_win);
    }
    /* a CRT on the DDC pair of CR3E/CR3F: QEMU's EDID with an analog input */
    {
        I2CBus *bus = i2c_init_bus(DEVICE(s), "gw-nv.ddc");
        uint8_t *edid = s->i2cddc.edid_blob;
        int k, sum = 0;

        bitbang_i2c_init(&s->bbi2c, bus);
        i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
        qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);
        edid[20] = 0x08;                        /* analog, 0.7 V, separate syncs */
        edid[24] = (edid[24] & ~0x18) | 0x08;   /* RGB colour display */
        for (k = 0; k < 127; k++) {
            sum += edid[k];
        }
        edid[127] = (uint8_t)(256 - (sum & 0xff));
    }
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fb_bar);
    dev->config[PCI_INTERRUPT_PIN] = 1;

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_nv_vblank, s);
}

static void gw_nv_reset(DeviceState *d)
{
    GWNVState *s = GW_NV(d);
    uint32_t mb = s->vga.vram_size_mb;

    vga_common_reset(&s->vga);
    memset(s->pmc, 0, sizeof(s->pmc));
    memset(s->pfifo, 0, sizeof(s->pfifo));
    memset(s->pfb, 0, sizeof(s->pfb));
    memset(s->pextdev, 0, sizeof(s->pextdev));
    memset(s->pgraph, 0, sizeof(s->pgraph));
    memset(s->pcrtc, 0, sizeof(s->pcrtc));
    memset(s->pramdac, 0, sizeof(s->pramdac));
    memset(s->pramin, 0, PRAMIN_SIZE);
    memset(s->subch_inst, 0, sizeof(s->subch_inst));
    memset(s->subch_cls, 0, sizeof(s->subch_cls));
    s->dma_put = s->dma_get = 0;
    s->surf_bypp = 0;
    memset(s->surf_off, 0, sizeof(s->surf_off));
    memset(s->surf_pitch, 0, sizeof(s->surf_pitch));
    s->ddc_scl = s->ddc_sda = true;
    s->gdi_active = false;
    s->mode = VGA_MODE;
    s->pmc[0x200 / 4] = 0x00011111;
    /* NV40 and later: core and memory PLLs in PMC space (nvidiafb
     * nvGetClocks), 400 and 544 MHz from 14.318 MHz */
    s->pmc[0x4000 / 4] = 0x00000000;
    s->pmc[0x4004 / 4] = 0x01011c01;            /* M 1, N 28, MB 1, NB 1 */
    s->pmc[0x4020 / 4] = 0x00000000;
    s->pmc[0x4024 / 4] = 0x01012601;            /* M 1, N 38, MB 1, NB 1 */
    s->pmc[0x1540 / 4] = 0x00000003;            /* NV40 PBUS: memory partitions */
    /* PFB_BOOT_0: memory size (1: 4 MB, 2: 8 MB, 3: 16 MB, 0: 32 MB), 128-bit SDRAM;
     * NV3 SGRAM: 2: 4 MB, 0: 8 MB */
    if (s->nv3) {
        s->pfb[0] = mb == 4 ? 2 : 0;
    } else {
        s->pfb[0] = mb == 4 ? 1 : mb == 8 ? 2 : mb == 16 ? 3 : 0;
    }
    s->pextdev[0] = 0x40;                       /* 14.318 MHz crystal */
    s->pfb[0x20c / 4] = mb << 20;               /* GeForce: memory size */
    /* the clocks the video BIOS leaves: core and memory near 90 and 100 MHz,
     * pixel clock 25.06 MHz for the VGA modes */
    s->pramdac[0x500 / 4] = 0x00002c07;
    s->pramdac[0x504 / 4] = 0x00003107;
    s->pramdac[0x508 / 4] = 0x00023107;
    s->pramdac[0x600 / 4] = 0x00000100;         /* VGA state, 6 bits per colour */
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_nv_frame_ns(s));
}

static void gw_nv_exit(PCIDevice *dev)
{
    GWNVState *s = GW_NV(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
    g_free(s->pramin);
}

static void gw_nv_init(Object *o)
{
    GWNVState *s = GW_NV(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
}

static const Property gw_nv_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWNVState, vga.vram_size_mb, 0),
    DEFINE_PROP_STRING("model", GWNVState, model),
};

static void gw_nv_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_nv_reset);
    device_class_set_props(dc, gw_nv_properties);
    dc->hotpluggable = false;
    dc->desc = "NVIDIA Riva 128 to GeForce 7 (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x10de;
    k->device_id = 0x0020;
    k->romfile = "vgabios-gwnv0020.bin";     /* test/qemu/MKVGA.PY */
    k->realize = gw_nv_realize;
    k->exit = gw_nv_exit;
}

static const TypeInfo gw_nv_info = {
    .name = TYPE_GW_NV,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWNVState),
    .instance_init = gw_nv_init,
    .class_init = gw_nv_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_nv_register_types(void)
{
    type_register_static(&gw_nv_info);
}

type_init(gw_nv_register_types)
