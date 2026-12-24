/*
 * QEMU ATI Mach64 (264CT, 264VT, 3D Rage II) emulation for GPUWIN.
 *
 * Register file, CRTC, PLL, DAC and hardware cursor follow the Mach64
 * programming interface as used by Linux atyfb (include/video/mach64.h).
 * The 2D drawing engine is taken from 86Box (gw_mach64_accel.inc) and runs
 * synchronously, so FIFO_STAT and GUI_STAT always report an idle engine.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 * Parts copyright 2008-2019 Sarah Walker, 2016-2019 Miran Grca (86Box).
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_MACH64 "gw-mach64"
OBJECT_DECLARE_SIMPLE_TYPE(GWMach64State, GW_MACH64)

#define PCI_VENDOR_ID_ATI_GW    0x1002
#define MACH64_CT_ID            0x4354
#define MACH64_VT_ID            0x5654
#define MACH64_GT_ID            0x4754

/* ---- state shared with the 86Box engine code ---------------------------- */

typedef struct {
    int mon_changeframecount;
} gw_monitor_t;

typedef struct {
    uint8_t *vram;
    uint8_t *changedvram;
    gw_monitor_t *monitor;
} svga_t;

enum { MACH64_GX = 0, MACH64_CT, MACH64_VT, MACH64_VT2, MACH64_VT3 };

typedef struct mach64_t {
    svga_t svga;
    int type;
    uint32_t vram_mask;

    uint32_t chain_mask;
    uint32_t clr_cmp_clr;
    uint32_t clr_cmp_cntl;
    uint32_t clr_cmp_mask;
    uint32_t context_load_cntl;
    uint32_t context_mask;
    uint32_t crtc_gen_cntl;
    uint32_t dp_bkgd_clr;
    uint32_t dp_frgd_clr;
    uint32_t dp_mix;
    uint32_t dp_pix_width;
    uint32_t dp_set_gui_engine;
    uint32_t dp_src;
    uint32_t dst_bres_dec;
    uint32_t dst_bres_err;
    uint32_t dst_bres_inc;
    uint32_t dst_bres_lnth;
    uint32_t dst_cntl;
    uint32_t dst_height_width;
    uint32_t dst_off_pitch;
    uint32_t dst_y_x;
    uint32_t gui_traj_cntl;
    uint32_t host_cntl;
    uint32_t pat_cntl;
    uint32_t pat_reg0;
    uint32_t pat_reg1;
    uint32_t sc_left_right;
    uint32_t sc_top_bottom;
    uint32_t src_cntl;
    uint32_t src_height1_width1;
    uint32_t src_height2_width2;
    uint32_t src_off_pitch;
    uint32_t src_y_x;
    uint32_t src_y_x_start;
    uint32_t write_mask;

    struct {
        int op;
        int dst_x, dst_y, dst_x_start, dst_y_start;
        int src_x, src_y, src_x_start, src_y_start;
        int xinc, yinc;
        int x_count, y_count, xx_count;
        int src_x_count, src_y_count;
        int src_width1, src_height1, src_width2, src_height2;
        uint32_t src_offset, src_pitch, dst_offset, dst_pitch;
        int mix_bg, mix_fg;
        int source_bg, source_fg, source_mix, source_host;
        int dst_width, dst_height;
        int busy;
        int pattern[8][8];
        uint8_t pattern_clr4x2[2][4];
        uint8_t pattern_clr8x1[8];
        uint8_t pattern_clr8x8[8][8];
        int sc_left, sc_right, sc_top, sc_bottom;
        int dst_pix_width, src_pix_width, host_pix_width;
        int dst_size, src_size, host_size;
        int temp_cnt;
        uint32_t dp_bkgd_clr, dp_frgd_clr, write_mask;
        uint32_t clr_cmp_clr, clr_cmp_mask;
        int clr_cmp_fn, clr_cmp_src;
        int err;
        int poly_draw;
    } accel;
} mach64_t;

#define mach64_log(...) do { } while (0)
#define pclog(...)      do { } while (0)
#ifndef fallthrough
#define fallthrough     __attribute__((fallthrough))
#endif

#include "gw_mach64_accel.inc"

/* ---- device ---------------------------------------------------------------- */

enum { VGA_MODE, EXT_MODE };

/* register byte offsets (block 0) */
#define R_CRTC_H_TOTAL_DISP     0x00
#define R_CRTC_H_SYNC_STRT_WID  0x04
#define R_CRTC_V_TOTAL_DISP     0x08
#define R_CRTC_V_SYNC_STRT_WID  0x0c
#define R_CRTC_VLINE_CRNT_VLINE 0x10
#define R_CRTC_OFF_PITCH        0x14
#define R_CRTC_INT_CNTL         0x18
#define R_CRTC_GEN_CNTL         0x1c
#define R_DSP_CONFIG            0x20
#define R_DSP_ON_OFF            0x24
#define R_OVR_CLR               0x40
#define R_OVR_WID_LEFT_RIGHT    0x44
#define R_OVR_WID_TOP_BOTTOM    0x48
#define R_VGA_DSP_CONFIG        0x4c
#define R_VGA_DSP_ON_OFF        0x50
#define R_CUR_CLR0              0x60
#define R_CUR_CLR1              0x64
#define R_CUR_OFFSET            0x68
#define R_CUR_HORZ_VERT_POSN    0x6c
#define R_CUR_HORZ_VERT_OFF     0x70
#define R_GP_IO                 0x78
#define R_HW_DEBUG              0x7c
#define R_SCRATCH_REG0          0x80
#define R_CLOCK_CNTL            0x90
#define R_CNFG_STAT1            0x94
#define R_CNFG_STAT2            0x98
#define R_BUS_CNTL              0xa0
#define R_EXT_MEM_CNTL          0xac
#define R_MEM_CNTL              0xb0
#define R_MEM_VGA_WP_SEL        0xb4
#define R_MEM_VGA_RP_SEL        0xb8
#define R_DAC_REGS              0xc0
#define R_DAC_CNTL              0xc4
#define R_GEN_TEST_CNTL         0xd0
#define R_CNFG_CNTL             0xdc
#define R_CNFG_CHIP_ID          0xe0
#define R_CNFG_STAT0            0xe4
#define R_CRC_SIG               0xe8
#define R_FIFO_STAT             0x310
#define R_GUI_STAT              0x338

#define CRTC_EXT_DISP_EN        0x01000000
#define CRTC_EN                 0x02000000
#define CRTC_DISPLAY_DIS        0x00000040
#define CRTC_PIX_WIDTH_MASK     0x00000700
#define DAC_8BIT_EN             0x00000100
#define GEN_CUR_EN              0x00000080
#define GUI_ENGINE_ENABLE       0x00000100

#define CRTC_VBLANK             0x00000001
#define CRTC_VBLANK_INT_EN      0x00000002
#define CRTC_VBLANK_INT         0x00000004
#define CRTC_INT_ACK_MASK       0x00aa0024

struct GWMach64State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion aper;
    MemoryRegion vram_be;
    MemoryRegion regs;
    MemoryRegion io;

    char *model;
    uint16_t dev_id;
    uint32_t chip_rev;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_offset, ext_pitch;     /* bytes */
    QEMUTimer vblank_timer;
    int64_t frame_start;

    mach64_t m;
    gw_monitor_t monitor;
    uint8_t *changedvram;

    uint32_t crtc_h_total_disp;
    uint32_t crtc_h_sync_strt_wid;
    uint32_t crtc_v_total_disp;
    uint32_t crtc_v_sync_strt_wid;
    uint32_t crtc_off_pitch;
    uint32_t crtc_int_cntl;
    uint32_t dsp_config, dsp_on_off, vga_dsp_config, vga_dsp_on_off;
    uint32_t ovr_clr, ovr_wid_lr, ovr_wid_tb;
    uint32_t cur_clr0, cur_clr1, cur_offset, cur_hv_posn, cur_hv_off;
    uint32_t gp_io, hw_debug, scratch[4];
    uint32_t clock_cntl;
    uint32_t cnfg_stat1, cnfg_stat2;
    uint32_t bus_cntl, ext_mem_cntl, mem_cntl;
    uint32_t mem_vga_wp_sel, mem_vga_rp_sel;
    uint32_t dac_cntl, gen_test_cntl, cnfg_cntl, crc_sig;

    uint8_t pll[32];
    int pll_addr;
    bool pll_wr_en;

    uint8_t dac_windex, dac_rindex, dac_wcomp, dac_rcomp, dac_mask;
};

/* ---- display ------------------------------------------------------------------ */

static int gw_m64_bpp(GWMach64State *s)
{
    switch ((s->m.crtc_gen_cntl & CRTC_PIX_WIDTH_MASK) >> 8) {
    case 1: return 4;
    case 2: return 8;
    case 3: return 15;
    case 4: return 16;
    case 5: return 24;
    case 6: return 32;
    }
    return 0;
}

static double gw_m64_pixclock_mhz(GWMach64State *s)
{
    static const int post[8] = { 1, 2, 4, 8, 3, 0, 6, 12 };
    int clk = s->clock_cntl & 3;
    int ref = s->pll[2];
    int fb = s->pll[7 + clk];
    int pd = (s->pll[6] >> (clk * 2)) & 3;

    if (s->pll[0x0b] & (0x10 << clk)) {
        pd |= 4;
    }
    if (!ref || !post[pd]) {
        return 0;
    }
    return 2.0 * 14.31818 * fb / (ref * post[pd]);
}

static void gw_m64_switch_mode(GWMach64State *s)
{
    VGACommonState *vga = &s->vga;
    uint32_t want = CRTC_EXT_DISP_EN | CRTC_EN;

    if ((s->m.crtc_gen_cntl & want) == want) {
        int bpp = gw_m64_bpp(s);

        if (!bpp || bpp == 4) {
            qemu_log_mask(LOG_UNIMP, "gw-mach64: unsupported pixel width\n");
            return;
        }
        s->ext_w = (((s->crtc_h_total_disp >> 16) & 0x1ff) + 1) * 8;
        s->ext_h = ((s->crtc_v_total_disp >> 16) & 0x7ff) + 1;
        s->ext_bpp = bpp;
        s->ext_offset = (s->crtc_off_pitch & 0xfffff) * 8;
        s->ext_pitch = ((s->crtc_off_pitch >> 22) & 0x3ff) * 8 * DIV_ROUND_UP(bpp, 8);
        if (s->mode != EXT_MODE) {
            s->mode = EXT_MODE;
            vbe_ioport_write_index(vga, 0, VBE_DISPI_INDEX_ENABLE);
            vbe_ioport_write_data(vga, 0, VBE_DISPI_DISABLED);
        }
    } else if (s->mode != VGA_MODE) {
        s->mode = VGA_MODE;
        vga->graphic_mode = -1;     /* force a VGA mode recalculation */
    }
}

/*
 * Direct colour modes go through the DAC palette per component, as on the
 * integrated Mach64 DAC: each component is widened to 8 bits (15/16 bpp:
 * shifted left) and used as the index of its own palette channel.
 */
static inline uint32_t gw_m64_lut(GWMach64State *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;
    unsigned rr = pal[r * 3], gg = pal[g * 3 + 1], bb = pal[b * 3 + 2];

    if (!(s->dac_cntl & DAC_8BIT_EN)) {
        rr = (rr << 2) | (rr >> 4);
        gg = (gg << 2) | (gg >> 4);
        bb = (bb << 2) | (bb >> 4);
    }
    return 0xff000000 | rr << 16 | gg << 8 | bb;
}

static void gw_m64_render_line(GWMach64State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_m64_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_m64_lut(s, ((p >> 10) & 31) << 3, ((p >> 5) & 31) << 3, (p & 31) << 3);
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_m64_lut(s, ((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3);
        }
        break;
    case 24:
        for (x = 0; x < w; x++) {
            d[x] = gw_m64_lut(s, src[x * 3 + 2], src[x * 3 + 1], src[x * 3]);
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_m64_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

static void gw_m64_cursor_draw_line(VGACommonState *vga, uint8_t *d, int scr_y);

static void gw_m64_update_ext(GWMach64State *s)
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
        uint8_t *line = (uint8_t *)surface_data(ds) + y * surface_stride(ds);

        gw_m64_render_line(s, (uint32_t *)line,
                           s->vga.vram_ptr + s->ext_offset + (uint64_t)s->ext_pitch * y, w);
        gw_m64_cursor_draw_line(&s->vga, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_m64_gfx_update(void *opaque)
{
    GWMach64State *s = opaque;

    if (s->mode == EXT_MODE) {
        gw_m64_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_m64_invalidate(void *opaque)
{
    GWMach64State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_m64_text_update(void *opaque, uint32_t *chardata)
{
    GWMach64State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_m64_gfx_ops = {
    .invalidate = gw_m64_invalidate,
    .gfx_update = gw_m64_gfx_update,
    .text_update = gw_m64_text_update,
};

static void gw_m64_cursor_invalidate(VGACommonState *vga)
{
    (void)vga;      /* extended modes are redrawn in full on every update */
}

/*
 * 64x64 cursor, 16 bytes per row, 2 bits per pixel, leftmost pixel in the
 * low bits of each little-endian 16-bit word: 0 = CUR_CLR0, 1 = CUR_CLR1,
 * 2 = transparent, 3 = inverted. The horizontal offset hides the first
 * pixels of each row; the vertical offset shortens the displayed height.
 */
static void gw_m64_cursor_draw_line(VGACommonState *vga, uint8_t *d, int scr_y)
{
    GWMach64State *s = container_of(vga, GWMach64State, vga);
    uint32_t *dp = (uint32_t *)d;
    int cx = s->cur_hv_posn & 0x7ff;
    int cy = (s->cur_hv_posn >> 16) & 0x7ff;
    int xoff = s->cur_hv_off & 0x3f;
    int yoff = (s->cur_hv_off >> 16) & 0x3f;
    int width = s->ext_w;
    uint32_t c0 = s->cur_clr0 >> 8, c1 = s->cur_clr1 >> 8;
    uint32_t base;
    int row;

    if (s->mode != EXT_MODE || !(s->gen_test_cntl & GEN_CUR_EN)) {
        return;
    }
    row = scr_y - cy;
    if (row < 0 || row >= 64 - yoff) {
        return;
    }
    base = (s->cur_offset & 0xfffff) * 8 + row * 16;
    if (base + 16 > vga->vram_size) {
        return;
    }
    for (int i = xoff; i < 64; i++) {
        int sx = cx - xoff + i;
        uint16_t w = lduw_le_p(&vga->vram_ptr[base + (i / 8) * 2]);
        int code = (w >> ((i & 7) * 2)) & 3;

        if (sx < 0 || sx >= width) {
            continue;
        }
        switch (code) {
        case 0:
            dp[sx] = 0xff000000 | c0;
            break;
        case 1:
            dp[sx] = 0xff000000 | c1;
            break;
        case 3:
            dp[sx] ^= 0x00ffffff;
            break;
        }
    }
}

/* ---- vertical timing -------------------------------------------------------- */

static int64_t gw_m64_frame_ns(GWMach64State *s)
{
    int htot = ((s->crtc_h_total_disp & 0x1ff) + 1) * 8;
    int vtot = (s->crtc_v_total_disp & 0x7ff) + 1;
    double clk = gw_m64_pixclock_mhz(s);

    if (s->mode == EXT_MODE && clk > 1.0 && htot > 8 && vtot > 1) {
        int64_t ns = (int64_t)(htot * (double)vtot * 1000.0 / clk);

        /* a frame lasts between 1 ms and 50 ms on any real monitor */
        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_m64_vline(GWMach64State *s, bool *vblank)
{
    int vtot = (s->crtc_v_total_disp & 0x7ff) + 1;
    int vdisp = ((s->crtc_v_total_disp >> 16) & 0x7ff) + 1;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t frame = gw_m64_frame_ns(s);
    int line;

    if (vtot < 2) {
        vtot = 525;
        vdisp = 480;
    }
    line = (int)(((now - s->frame_start) % frame) * vtot / frame);
    *vblank = line >= vdisp;
    return line;
}

static void gw_m64_update_irq(GWMach64State *s)
{
    bool on = (s->crtc_int_cntl & CRTC_INT_ACK_MASK) &
              ((s->crtc_int_cntl << 1) & CRTC_INT_ACK_MASK);

    pci_set_irq(&s->dev, on);
}

static void gw_m64_vblank(void *opaque)
{
    GWMach64State *s = opaque;

    s->crtc_int_cntl |= CRTC_VBLANK_INT;
    gw_m64_update_irq(s);
    timer_mod(&s->vblank_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_m64_frame_ns(s));
}

/* ---- registers ---------------------------------------------------------------- */

static void gw_m64_dirty_all(GWMach64State *s)
{
    memory_region_set_dirty(&s->vga.vram, 0, s->vga.vram_size);
}

static uint32_t gw_m64_mem_cntl_size(GWMach64State *s)
{
    uint32_t mb = s->vga.vram_size_mb;

    if (s->m.type >= MACH64_VT2) {
        /* GTB style: 0-7 in 512 KB steps below 4 MB, then 1 MB / 2 MB steps */
        if (mb <= 4) {
            return mb * 2 - 1;
        }
        if (mb <= 8) {
            return 7 + (mb - 4);
        }
        return 11 + (mb - 8) / 2;
    }
    switch (mb) {
    case 1: return 1;
    case 2: return 2;
    case 4: return 3;
    case 6: return 4;
    case 8: return 5;
    }
    return 0;
}

static uint32_t gw_m64_reg32(GWMach64State *s, hwaddr r)
{
    mach64_t *m = &s->m;
    bool vbl;

    switch (r & ~3) {
    case R_CRTC_H_TOTAL_DISP:     return s->crtc_h_total_disp;
    case R_CRTC_H_SYNC_STRT_WID:  return s->crtc_h_sync_strt_wid;
    case R_CRTC_V_TOTAL_DISP:     return s->crtc_v_total_disp;
    case R_CRTC_V_SYNC_STRT_WID:  return s->crtc_v_sync_strt_wid;
    case R_CRTC_VLINE_CRNT_VLINE: {
        int line = gw_m64_vline(s, &vbl);
        return (line & 0x7ff) << 16 | (s->crtc_int_cntl & 0x7ff);
    }
    case R_CRTC_OFF_PITCH:        return s->crtc_off_pitch;
    case R_CRTC_INT_CNTL:
        gw_m64_vline(s, &vbl);
        return (s->crtc_int_cntl & ~CRTC_VBLANK) | (vbl ? CRTC_VBLANK : 0);
    case R_CRTC_GEN_CNTL:         return m->crtc_gen_cntl;
    case R_DSP_CONFIG:            return s->dsp_config;
    case R_DSP_ON_OFF:            return s->dsp_on_off;
    case R_OVR_CLR:               return s->ovr_clr;
    case R_OVR_WID_LEFT_RIGHT:    return s->ovr_wid_lr;
    case R_OVR_WID_TOP_BOTTOM:    return s->ovr_wid_tb;
    case R_VGA_DSP_CONFIG:        return s->vga_dsp_config;
    case R_VGA_DSP_ON_OFF:        return s->vga_dsp_on_off;
    case R_CUR_CLR0:              return s->cur_clr0;
    case R_CUR_CLR1:              return s->cur_clr1;
    case R_CUR_OFFSET:            return s->cur_offset;
    case R_CUR_HORZ_VERT_POSN:    return s->cur_hv_posn;
    case R_CUR_HORZ_VERT_OFF:     return s->cur_hv_off;
    case R_GP_IO:                 return s->gp_io;
    case R_HW_DEBUG:              return s->hw_debug;
    case R_SCRATCH_REG0:
    case R_SCRATCH_REG0 + 4:
    case R_SCRATCH_REG0 + 8:
    case R_SCRATCH_REG0 + 12:     return s->scratch[((r & ~3) - R_SCRATCH_REG0) / 4];
    case R_CLOCK_CNTL:
        return (s->clock_cntl & 0xffff) | ((uint32_t)s->pll[s->pll_addr] << 16);
    case R_CNFG_STAT1:            return s->cnfg_stat1;
    case R_CNFG_STAT2:            return s->cnfg_stat2;
    case R_BUS_CNTL:              return s->bus_cntl;
    case R_EXT_MEM_CNTL:          return s->ext_mem_cntl;
    case R_MEM_CNTL:              return s->mem_cntl;
    case R_MEM_VGA_WP_SEL:        return s->mem_vga_wp_sel;
    case R_MEM_VGA_RP_SEL:        return s->mem_vga_rp_sel;
    case R_DAC_REGS:
        return s->dac_windex | (uint32_t)s->dac_mask << 16 |
               (uint32_t)s->dac_rindex << 24;
    case R_DAC_CNTL:              return s->dac_cntl;
    case R_GEN_TEST_CNTL:         return s->gen_test_cntl;
    case R_CNFG_CNTL:             return s->cnfg_cntl;
    case R_CNFG_CHIP_ID:          return (s->chip_rev << 24) | s->dev_id;
    case R_CNFG_STAT0:            return 0x00000002;  /* EDO DRAM */
    case R_CRC_SIG:               return s->crc_sig;

    /* engine (block 0 GUI registers) */
    case 0x100: return m->dst_off_pitch;
    case 0x104: return m->dst_y_x >> 16;
    case 0x108: return m->dst_y_x & 0xffff;
    case 0x10c: return m->dst_y_x;
    case 0x110: return m->dst_height_width >> 16;
    case 0x114: return m->dst_height_width & 0xffff;
    case 0x118: return m->dst_height_width;
    case 0x120: return m->dst_bres_lnth;
    case 0x124: return m->dst_bres_err;
    case 0x128: return m->dst_bres_inc;
    case 0x12c: return m->dst_bres_dec;
    case 0x130: return m->dst_cntl;
    case 0x180: return m->src_off_pitch;
    case 0x18c: return m->src_y_x;
    case 0x198: return m->src_height1_width1;
    case 0x1a4: return m->src_y_x_start;
    case 0x1b0: return m->src_height2_width2;
    case 0x1b4: return m->src_cntl;
    case 0x240: return m->host_cntl;
    case 0x280: return m->pat_reg0;
    case 0x284: return m->pat_reg1;
    case 0x288: return m->pat_cntl;
    case 0x2a0: return m->sc_left_right & 0x1fff;
    case 0x2a4: return (m->sc_left_right >> 16) & 0x1fff;
    case 0x2a8: return m->sc_left_right;
    case 0x2ac: return m->sc_top_bottom & 0x7fff;
    case 0x2b0: return (m->sc_top_bottom >> 16) & 0x7fff;
    case 0x2b4: return m->sc_top_bottom;
    case 0x2c0: return m->dp_bkgd_clr;
    case 0x2c4: return m->dp_frgd_clr;
    case 0x2c8: return m->write_mask;
    case 0x2cc: return m->chain_mask;
    case 0x2d0: return m->dp_pix_width;
    case 0x2d4: return m->dp_mix;
    case 0x2d8: return m->dp_src;
    case 0x300: return m->clr_cmp_clr;
    case 0x304: return m->clr_cmp_mask;
    case 0x308: return m->clr_cmp_cntl;
    case R_FIFO_STAT: return 0;
    case 0x320: return m->context_mask;
    case 0x330: return m->gui_traj_cntl;
    case R_GUI_STAT:
        /* idle, all 16 FIFO slots free */
        return 16 << 16;
    }
    return 0;
}

static uint8_t gw_m64_dac_read(GWMach64State *s)
{
    uint8_t v = s->vga.palette[s->dac_rindex * 3 + s->dac_rcomp];

    if (++s->dac_rcomp == 3) {
        s->dac_rcomp = 0;
        s->dac_rindex++;
    }
    return v;
}

static void gw_m64_dac_write(GWMach64State *s, uint8_t v)
{
    s->vga.palette[s->dac_windex * 3 + s->dac_wcomp] =
        (s->dac_cntl & DAC_8BIT_EN) ? v : (v & 0x3f);
    if (++s->dac_wcomp == 3) {
        s->dac_wcomp = 0;
        s->dac_windex++;
    }
    s->vga.full_update_gfx = true;
}

static uint64_t gw_m64_read(GWMach64State *s, hwaddr r, unsigned size)
{
    uint32_t v;

    if ((r & ~3) == R_DAC_REGS) {
        /* byte access to the DAC ports */
        switch (r & 3) {
        case 0: return s->dac_windex;
        case 1: return gw_m64_dac_read(s);
        case 2: return s->dac_mask;
        case 3: return s->dac_rindex;
        }
    }
    if ((r & ~3) == R_CLOCK_CNTL && (r & 3) == 2 && size == 1) {
        return s->pll[s->pll_addr];
    }
    v = gw_m64_reg32(s, r);
    return extract32(v, (r & 3) * 8, MIN(size * 8, 32 - (r & 3) * 8));
}

static void gw_m64_write32(GWMach64State *s, hwaddr r, uint32_t val, uint32_t mask)
{
    mach64_t *m = &s->m;
    uint32_t *p = NULL;
    bool mode = false, cursor = false;

#define UPD(field) do { p = &(field); } while (0)
    switch (r) {
    case R_CRTC_H_TOTAL_DISP:     UPD(s->crtc_h_total_disp); mode = true; break;
    case R_CRTC_H_SYNC_STRT_WID:  UPD(s->crtc_h_sync_strt_wid); break;
    case R_CRTC_V_TOTAL_DISP:     UPD(s->crtc_v_total_disp); mode = true; break;
    case R_CRTC_V_SYNC_STRT_WID:  UPD(s->crtc_v_sync_strt_wid); break;
    case R_CRTC_VLINE_CRNT_VLINE: break;
    case R_CRTC_OFF_PITCH:        UPD(s->crtc_off_pitch); mode = true; break;
    case R_CRTC_INT_CNTL: {
        uint32_t ack = val & mask & CRTC_INT_ACK_MASK;
        uint32_t keep = s->crtc_int_cntl & CRTC_INT_ACK_MASK & ~ack;

        s->crtc_int_cntl = ((s->crtc_int_cntl & ~mask) | (val & mask)) &
                           ~CRTC_INT_ACK_MASK;
        s->crtc_int_cntl |= keep;
        gw_m64_update_irq(s);
        return;
    }
    case R_CRTC_GEN_CNTL:         UPD(m->crtc_gen_cntl); mode = true; break;
    case R_DSP_CONFIG:            UPD(s->dsp_config); break;
    case R_DSP_ON_OFF:            UPD(s->dsp_on_off); break;
    case R_OVR_CLR:               UPD(s->ovr_clr); break;
    case R_OVR_WID_LEFT_RIGHT:    UPD(s->ovr_wid_lr); break;
    case R_OVR_WID_TOP_BOTTOM:    UPD(s->ovr_wid_tb); break;
    case R_VGA_DSP_CONFIG:        UPD(s->vga_dsp_config); break;
    case R_VGA_DSP_ON_OFF:        UPD(s->vga_dsp_on_off); break;
    case R_CUR_CLR0:              UPD(s->cur_clr0); cursor = true; break;
    case R_CUR_CLR1:              UPD(s->cur_clr1); cursor = true; break;
    case R_CUR_OFFSET:            UPD(s->cur_offset); cursor = true; break;
    case R_CUR_HORZ_VERT_POSN:    UPD(s->cur_hv_posn); cursor = true; break;
    case R_CUR_HORZ_VERT_OFF:     UPD(s->cur_hv_off); cursor = true; break;
    case R_GP_IO:                 UPD(s->gp_io); break;
    case R_HW_DEBUG:              UPD(s->hw_debug); break;
    case R_SCRATCH_REG0:
    case R_SCRATCH_REG0 + 4:
    case R_SCRATCH_REG0 + 8:
    case R_SCRATCH_REG0 + 12:     UPD(s->scratch[(r - R_SCRATCH_REG0) / 4]); break;
    case R_CLOCK_CNTL:
        if (mask & 0x0000ff00) {
            s->pll_addr = (val >> 10) & 0x1f;
            s->pll_wr_en = val & 0x0200;
        }
        if ((mask & 0x00ff0000) && s->pll_wr_en) {
            s->pll[s->pll_addr] = val >> 16;
            mode = true;
        }
        s->clock_cntl = (s->clock_cntl & ~(mask & 0xffff)) | (val & mask & 0xffff);
        if (mode) {
            gw_m64_switch_mode(s);
        }
        return;
    case R_CNFG_STAT1:            UPD(s->cnfg_stat1); break;
    case R_CNFG_STAT2:            UPD(s->cnfg_stat2); break;
    case R_BUS_CNTL:              UPD(s->bus_cntl); break;
    case R_EXT_MEM_CNTL:          UPD(s->ext_mem_cntl); break;
    case R_MEM_CNTL:              UPD(s->mem_cntl); break;
    case R_MEM_VGA_WP_SEL:        UPD(s->mem_vga_wp_sel); break;
    case R_MEM_VGA_RP_SEL:        UPD(s->mem_vga_rp_sel); break;
    case R_DAC_REGS:
        if (mask & 0x000000ff) {
            s->dac_windex = val;
            s->dac_wcomp = 0;
        }
        if (mask & 0x0000ff00) {
            gw_m64_dac_write(s, val >> 8);
        }
        if (mask & 0x00ff0000) {
            s->dac_mask = val >> 16;
        }
        if (mask & 0xff000000) {
            s->dac_rindex = val >> 24;
            s->dac_rcomp = 0;
        }
        return;
    case R_DAC_CNTL:              UPD(s->dac_cntl); mode = true; break;
    case R_GEN_TEST_CNTL: {
        uint32_t old = s->gen_test_cntl;

        s->gen_test_cntl = (old & ~mask) | (val & mask);
        if ((old & GUI_ENGINE_ENABLE) && !(s->gen_test_cntl & GUI_ENGINE_ENABLE)) {
            m->accel.busy = 0;
        }
        gw_m64_cursor_invalidate(&s->vga);
        return;
    }
    case R_CNFG_CNTL:             UPD(s->cnfg_cntl); break;
    case R_CNFG_CHIP_ID:
    case R_CNFG_STAT0:
        return;
    case R_CRC_SIG:               UPD(s->crc_sig); break;
    default:
        return;
    }
#undef UPD
    if (p) {
        *p = (*p & ~mask) | (val & mask);
    }
    if (cursor) {
        gw_m64_cursor_invalidate(&s->vga);
    }
    if (mode) {
        gw_m64_switch_mode(s);
    }
}

static void gw_m64_write(GWMach64State *s, hwaddr r, uint64_t val, unsigned size)
{
    if (r >= 0x100 && r < 0x400) {
        /* drawing engine: the 86Box decoder handles every access width */
        if (size == 4 && !(r & 3)) {
            mach64_accel_write_fifo_l(&s->m, r, val);
        } else if (size == 2 && !(r & 1)) {
            mach64_accel_write_fifo_w(&s->m, r, val);
        } else {
            for (unsigned i = 0; i < size; i++) {
                mach64_accel_write_fifo(&s->m, r + i, (val >> (i * 8)) & 0xff);
            }
        }
        gw_m64_dirty_all(s);
        return;
    }
    if (r < 0x100) {
        unsigned sh = (r & 3) * 8;
        uint32_t mask = (size >= 4 ? 0xffffffffu : ((1u << (size * 8)) - 1)) << sh;

        gw_m64_write32(s, r & ~3, (uint32_t)(val << sh), mask);
    }
}

static uint64_t gw_m64_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWMach64State *s = opaque;

    /* 0x000-0x3ff: block 1 (registers 0x400-0x7ff), 0x800-0xbff: block 0 */
    if (addr >= 0x800) {
        return gw_m64_read(s, addr - 0x800, size);
    }
    return 0;
}

static void gw_m64_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWMach64State *s = opaque;

    if (addr >= 0x800) {
        gw_m64_write(s, addr - 0x800, val, size);
    }
}

static const MemoryRegionOps gw_m64_mmio_ops = {
    .read = gw_m64_mmio_read,
    .write = gw_m64_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static uint64_t gw_m64_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_m64_read(opaque, addr, size);
}

static void gw_m64_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_m64_write(opaque, addr, val, size);
}

static const MemoryRegionOps gw_m64_io_ops = {
    .read = gw_m64_io_read,
    .write = gw_m64_io_write,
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
    int type;
    uint32_t rev;
    const char *rom;
} gw_m64_models[] = {
    { "ct", MACH64_CT_ID, MACH64_CT, 0x00, "vgabios-gwmach64ct.bin" },
    { "vt", MACH64_VT_ID, MACH64_VT, 0x00, "vgabios-gwmach64vt.bin" },
    { "gt", MACH64_GT_ID, MACH64_VT2, 0x9a, "vgabios-gwmach64gt.bin" },
};

static void gw_m64_realize(PCIDevice *dev, Error **errp)
{
    GWMach64State *s = GW_MACH64(dev);
    VGACommonState *vga = &s->vga;
    int i = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_m64_models); i++) {
            if (!strcmp(s->model, gw_m64_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_m64_models)) {
            error_setg(errp, "gw-mach64: unknown model '%s' (ct, vt, gt)", s->model);
            return;
        }
    }
    s->dev_id = gw_m64_models[i].dev_id;
    s->m.type = gw_m64_models[i].type;
    s->chip_rev = gw_m64_models[i].rev;
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    if (dev->romfile && !strcmp(dev->romfile, "vgabios-gwmach64ct.bin")) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_m64_models[i].rom);
    }

    if (vga->vram_size_mb != 1 && vga->vram_size_mb != 2 && vga->vram_size_mb != 4 &&
        vga->vram_size_mb != 6 && vga->vram_size_mb != 8) {
        error_setg(errp, "gw-mach64: vgamem_mb must be 1, 2, 4, 6 or 8");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_m64_gfx_ops, s);

    s->m.svga.vram = vga->vram_ptr;
    s->m.vram_mask = vga->vram_size - 1;
    s->changedvram = g_malloc0((vga->vram_size >> 12) + 1);
    s->m.svga.changedvram = s->changedvram;
    s->m.svga.monitor = &s->monitor;
    s->mem_cntl = gw_m64_mem_cntl_size(s);

    /* BAR0: 16 MB, little-endian half then big-endian half; registers at the top of each */
    memory_region_init(&s->aper, OBJECT(dev), "gw-mach64.aperture", 16 * MiB);
    memory_region_add_subregion(&s->aper, 0, &vga->vram);
    memory_region_init_alias(&s->vram_be, OBJECT(dev), "gw-mach64.vram-be",
                             &vga->vram, 0, vga->vram_size);
    memory_region_add_subregion(&s->aper, 8 * MiB, &s->vram_be);
    memory_region_init_io(&s->regs, OBJECT(dev), &gw_m64_mmio_ops, s,
                          "gw-mach64.regs", 0xc00);
    memory_region_add_subregion_overlap(&s->aper, 0x7ff400, &s->regs, 1);
    memory_region_init_io(&s->io, OBJECT(dev), &gw_m64_io_ops, s, "gw-mach64.io", 0x100);

    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->aper);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    dev->config[PCI_INTERRUPT_PIN] = 1;

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_m64_vblank, s);
}

static void gw_m64_reset(DeviceState *d)
{
    GWMach64State *s = GW_MACH64(d);
    uint8_t *cv = s->changedvram;
    VGACommonState *vga = &s->vga;
    mach64_t saved = s->m;

    vga_common_reset(vga);
    memset(&s->m, 0, sizeof(s->m));
    s->m.svga = saved.svga;
    s->m.type = saved.type;
    s->m.vram_mask = saved.vram_mask;
    s->m.write_mask = 0xffffffff;
    s->m.sc_left_right = 0x1fff0000;
    s->m.sc_top_bottom = 0x7fff0000;
    s->changedvram = cv;
    s->mode = VGA_MODE;

    s->crtc_h_total_disp = s->crtc_h_sync_strt_wid = 0;
    s->crtc_v_total_disp = s->crtc_v_sync_strt_wid = 0;
    s->crtc_off_pitch = s->crtc_int_cntl = 0;
    s->cur_clr0 = s->cur_clr1 = s->cur_offset = 0;
    s->cur_hv_posn = s->cur_hv_off = 0;
    s->gen_test_cntl = GUI_ENGINE_ENABLE;
    /* the information tables are in the video BIOS at C000:0 */
    s->scratch[1] = 0;
    s->dac_cntl = 0;
    s->dac_mask = 0xff;
    s->bus_cntl = 0;
    s->cnfg_cntl = 0x2;          /* 8 MB aperture */
    s->mem_cntl = gw_m64_mem_cntl_size(s);
    s->clock_cntl = 0;
    memset(s->pll, 0, sizeof(s->pll));
    s->pll[2] = 0x21;            /* PLL_REF_DIV */
    s->pll[3] = 0x04;            /* PLL_GEN_CNTL: OSC_EN */
    s->pll[4] = 0x9c;            /* MCLK_FB_DIV */
    s->pll[6] = 0x00;            /* VCLK_POST_DIV */
    s->pll[7] = 0x6c;            /* VCLK0_FB_DIV, about 25 MHz with post divider 2 */
    s->pll[0x0b] = 0x00;         /* PLL_EXT_CNTL */
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_m64_frame_ns(s));
}

static void gw_m64_exit(PCIDevice *dev)
{
    GWMach64State *s = GW_MACH64(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
    g_free(s->changedvram);
}

static const Property gw_m64_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWMach64State, vga.vram_size_mb, 4),
    DEFINE_PROP_STRING("model", GWMach64State, model),
};

static void gw_m64_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_m64_reset);
    device_class_set_props(dc, gw_m64_properties);
    dc->hotpluggable = false;
    dc->desc = "ATI Mach64 (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = PCI_VENDOR_ID_ATI_GW;
    k->device_id = MACH64_CT_ID;
    k->romfile = "vgabios-gwmach64ct.bin";   /* test/qemu/MKVGA.PY */
    k->realize = gw_m64_realize;
    k->exit = gw_m64_exit;
}

static const TypeInfo gw_m64_info = {
    .name = TYPE_GW_MACH64,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWMach64State),
    .class_init = gw_m64_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_m64_register_types(void)
{
    type_register_static(&gw_m64_info);
}

type_init(gw_m64_register_types)
