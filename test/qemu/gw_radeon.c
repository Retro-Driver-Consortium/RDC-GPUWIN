/*
 * QEMU ATI Radeon emulation for GPUWIN: R100 (Radeon, Radeon 7200), RV100
 * (Radeon 7000/VE), RV200 (Radeon 7500), R200 (Radeon 8500), RV250
 * (Radeon 9000), RV280 (Radeon 9200), R300 (Radeon 9700), RV350
 * (Radeon 9600), R350 (Radeon 9800), RV380 (Radeon X600) and R420
 * (Radeon X800), the display side these chips share.
 *
 * Register file, memory controller window (MC_FB_LOCATION,
 * DISPLAY_BASE_ADDR), primary CRTC, pixel PLL (PPLL_DIV_0..3 selected by
 * CLOCK_CNTL_INDEX, the reference divider, the atomic update), DAC with
 * the palette applied to direct-colour modes (as the Radeon DAC does in
 * 15, 16 and 32 bpp) and a second palette for CRTC2, the monochrome
 * 64x64 hardware cursor, vertical blank status and interrupt, the four DDC
 * GPIO ports (a CRT monitor's EDID on the VGA port), DAC load detection
 * and the 2D engine (gw_radeon_accel.inc), following the Radeon
 * programming interface as Linux radeonfb, the X.Org radeon driver and
 * QEMU's ati-vga use it (include/video/radeon.h). Registers without a
 * modelled function keep what is written. CRTC2, the flat panel and TV
 * outputs, overlay, 3D and the command processor are not displayed.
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

#define TYPE_GW_RADEON "gw-radeon"
OBJECT_DECLARE_SIMPLE_TYPE(GWRadeonState, GW_RADEON)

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
#define R_GPIO_VGA_DDC          0x0060
#define R_GPIO_DVI_DDC          0x0064
#define R_GPIO_MONID            0x0068
#define R_GPIO_CRT2_DDC         0x006c
#define R_DAC_CNTL2             0x007c
#define R_PALETTE_INDEX         0x00b0
#define R_PALETTE_DATA          0x00b4
#define R_PALETTE_30_DATA       0x00b8
#define R_CNFG_CNTL             0x00e0
#define R_RBBM_SOFT_RESET       0x00f0
#define R_CNFG_MEMSIZE          0x00f8
#define R_CONFIG_APER_0_BASE    0x0100
#define R_CONFIG_APER_1_BASE    0x0104
#define R_CONFIG_APER_SIZE      0x0108
#define R_MEM_CNTL              0x0140
#define R_MC_FB_LOCATION        0x0148
#define R_MC_STATUS             0x0150
#define R_MEM_SDRAM_MODE_REG    0x0158
#define R_CRTC_H_TOTAL_DISP     0x0200
#define R_CRTC_V_TOTAL_DISP     0x0208
#define R_CRTC_VLINE_CRNT_VLINE 0x0210
#define R_CRTC_CRNT_FRAME       0x0214
#define R_CRTC_OFFSET           0x0224
#define R_CRTC_PITCH            0x022c
#define R_DISPLAY_BASE_ADDR     0x023c
#define R_CUR_OFFSET            0x0260
#define R_CUR_HORZ_VERT_POSN    0x0264
#define R_CUR_HORZ_VERT_OFF     0x0268
#define R_CUR_CLR0              0x026c
#define R_CUR_CLR1              0x0270
#define R_RBBM_STATUS           0x0e40
#define R_RBBM_STATUS_ALT       0x1740

#define CRTC_CUR_EN             0x00010000
#define CRTC_CUR_MODE_MASK      0x00700000
#define CRTC_EXT_DISP_EN        0x01000000
#define CRTC_EN                 0x02000000
#define CRTC_DISPLAY_DIS        0x00000400      /* CRTC_EXT_CNTL */
#define DAC_CMP_EN              0x00000008
#define DAC_CMP_OUTPUT          0x00000080
#define DAC_8BIT_EN             0x00000100
#define DAC2_PALETTE_ACCESS     0x00000020
#define CRTC_VBLANK_STAT        0x00000001
#define PLL_WR_EN               0x00000080
#define MM_APER                 0x80000000
#define GPIO_A_0                0x00000001      /* data output */
#define GPIO_A_1                0x00000002      /* clock output */
#define GPIO_Y_0                0x00000100      /* data input */
#define GPIO_Y_1                0x00000200      /* clock input */
#define GPIO_EN_0               0x00010000      /* drive data */
#define GPIO_EN_1               0x00020000      /* drive clock */

/* PLL registers */
#define P_PPLL_CNTL             0x02
#define P_PPLL_REF_DIV          0x03
#define P_P2PLL_REF_DIV         0x2b            /* the second CRTC's PLL */
#define P_PPLL_DIV_0            0x04
#define P_VCLK_ECP_CNTL         0x08
#define P_M_SPLL_REF_FB_DIV     0x0a
#define P_MCLK_CNTL             0x12
#define PPLL_ATOMIC_UPDATE      0x00008000

#define REF_CLK_MHZ             27.0

enum { VGA_MODE, EXT_MODE };
enum { FAM_R100, FAM_RV100, FAM_RV200, FAM_R200, FAM_RV250, FAM_RV280, FAM_R300, FAM_RV350,
       FAM_R350, FAM_RV380, FAM_R420 };

struct GWRadeonState {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion fb_bar;
    MemoryRegion fb_alias;
    MemoryRegion mmio;
    MemoryRegion io;
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;

    char *model;
    uint16_t dev_id;
    int family;
    uint32_t chip_rev;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_offset, ext_pitch;     /* bytes */
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint32_t regs[0x10000 / 4];         /* everything as written */
    uint32_t pll[64];
    uint32_t mm_index;
    uint8_t pal_windex, pal_rindex;
    uint8_t pal2[256 * 3];              /* the CRTC2 palette */
    bool ddc_scl, ddc_sda;              /* VGA DDC line levels */

    /* host data blit in progress */
    bool host_active;
    int host_row, host_col;
    uint64_t host_acc;
    int host_bits;
};

static inline uint32_t gw_rd_reg(GWRadeonState *s, hwaddr r)
{
    return s->regs[(r & 0xfffc) >> 2];
}

/* memory controller address to video memory offset; out of range: ~0 */
static uint32_t gw_rd_mc_to_vram(GWRadeonState *s, uint32_t addr)
{
    uint32_t loc = gw_rd_reg(s, R_MC_FB_LOCATION);
    uint32_t start = (loc & 0xffff) << 16, top = (loc & 0xffff0000) | 0xffff;

    if (addr < start || addr > top || addr - start >= s->vga.vram_size) {
        return ~0u;
    }
    return addr - start;
}

#include "gw_radeon_accel.inc"

/* ---- display ------------------------------------------------------------------ */

static int gw_rd_bpp(GWRadeonState *s)
{
    switch ((gw_rd_reg(s, R_CRTC_GEN_CNTL) >> 8) & 7) {
    case 2: return 8;
    case 3: return 15;
    case 4: return 16;
    case 5: return 24;
    case 6: return 32;
    }
    return 0;
}

/* post dividers of PPLL_DIV_n bits 16-18 (radeonfb post_divs) */
static double gw_rd_pixclock_mhz(GWRadeonState *s)
{
    static const int post[8] = { 1, 2, 4, 8, 3, 16, 6, 12 };
    int sel = (gw_rd_reg(s, R_CLOCK_CNTL_INDEX) >> 8) & 3;
    uint32_t div = s->pll[P_PPLL_DIV_0 + sel];
    int ref = s->pll[P_PPLL_REF_DIV] & 0x3ff;
    int fb = div & 0x7ff;
    int pd = post[(div >> 16) & 7];

    if (!ref || !fb) {
        return 0;
    }
    return REF_CLK_MHZ * fb / (ref * pd);
}

static void gw_rd_switch_mode(GWRadeonState *s)
{
    VGACommonState *vga = &s->vga;
    uint32_t want = CRTC_EXT_DISP_EN | CRTC_EN;

    if ((gw_rd_reg(s, R_CRTC_GEN_CNTL) & want) == want) {
        int bpp = gw_rd_bpp(s);
        uint32_t base;

        if (!bpp) {
            qemu_log_mask(LOG_UNIMP, "gw-radeon: unsupported pixel width\n");
            return;
        }
        s->ext_w = (((gw_rd_reg(s, R_CRTC_H_TOTAL_DISP) >> 16) & 0x1ff) + 1) * 8;
        s->ext_h = ((gw_rd_reg(s, R_CRTC_V_TOTAL_DISP) >> 16) & 0xfff) + 1;
        s->ext_bpp = bpp;
        base = gw_rd_mc_to_vram(s, gw_rd_reg(s, R_DISPLAY_BASE_ADDR) +
                                   (gw_rd_reg(s, R_CRTC_OFFSET) & 0x07ffffff));
        s->ext_offset = base == ~0u ? 0 : base;
        s->ext_pitch = (gw_rd_reg(s, R_CRTC_PITCH) & 0x7ff) * 8 * DIV_ROUND_UP(bpp, 8);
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
 * palette channel, as the Radeon DAC does */
static inline uint32_t gw_rd_lut(GWRadeonState *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;
    unsigned rr = pal[r * 3], gg = pal[g * 3 + 1], bb = pal[b * 3 + 2];

    if (!(gw_rd_reg(s, R_DAC_CNTL) & DAC_8BIT_EN)) {
        rr = (rr << 2) | (rr >> 4);
        gg = (gg << 2) | (gg >> 4);
        bb = (bb << 2) | (bb >> 4);
    }
    return 0xff000000 | rr << 16 | gg << 8 | bb;
}

static void gw_rd_render_line(GWRadeonState *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_rd_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_rd_lut(s, ((p >> 10) & 31) << 3, ((p >> 5) & 31) << 3, (p & 31) << 3);
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_rd_lut(s, ((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3);
        }
        break;
    case 24:
        for (x = 0; x < w; x++) {
            d[x] = gw_rd_lut(s, src[x * 3 + 2], src[x * 3 + 1], src[x * 3]);
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_rd_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

/*
 * Monochrome 64x64 cursor (CRTC_CUR_MODE 0): 16 bytes per line, the
 * line's 64-bit AND mask then its 64-bit XOR mask, leftmost pixel in the
 * most significant bit of the first byte. AND 0: CUR_CLR0 (XOR 0) or
 * CUR_CLR1 (XOR 1); AND 1: transparent (XOR 0) or inverted (XOR 1).
 * CUR_HORZ_VERT_OFF hides the first columns and shortens the shown height
 * (the driver moves CUR_OFFSET down for rows above the screen).
 * CUR_OFFSET is an offset into the video memory.
 */
static void gw_rd_cursor_line(GWRadeonState *s, uint32_t *d, int scr_y)
{
    uint32_t posn = gw_rd_reg(s, R_CUR_HORZ_VERT_POSN), off = gw_rd_reg(s, R_CUR_HORZ_VERT_OFF);
    int cx = (posn >> 16) & 0x3fff, cy = posn & 0xfff;
    int xoff = (off >> 16) & 0x3f, yoff = off & 0x3f;
    uint32_t c0 = gw_rd_reg(s, R_CUR_CLR0) & 0xffffff, c1 = gw_rd_reg(s, R_CUR_CLR1) & 0xffffff;
    int row = scr_y - cy, i;
    uint32_t base;
    uint64_t am, xm;

    if (!(gw_rd_reg(s, R_CRTC_GEN_CNTL) & CRTC_CUR_EN) || row < 0 || row >= 64 - yoff) {
        return;
    }
    if (gw_rd_reg(s, R_CRTC_GEN_CNTL) & CRTC_CUR_MODE_MASK) {
        qemu_log_mask(LOG_UNIMP, "gw-radeon: colour cursor modes are not drawn\n");
        return;
    }
    base = (gw_rd_reg(s, R_CUR_OFFSET) & 0x07ffffff) + row * 16;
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

static void gw_rd_update_ext(GWRadeonState *s)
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

        if (gw_rd_reg(s, R_CRTC_EXT_CNTL) & CRTC_DISPLAY_DIS) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_rd_render_line(s, line, s->vga.vram_ptr + s->ext_offset + (uint64_t)s->ext_pitch * y, w);
        gw_rd_cursor_line(s, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_rd_gfx_update(void *opaque)
{
    GWRadeonState *s = opaque;

    if (s->mode == EXT_MODE) {
        gw_rd_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_rd_invalidate(void *opaque)
{
    GWRadeonState *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_rd_text_update(void *opaque, uint32_t *chardata)
{
    GWRadeonState *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_rd_gfx_ops = {
    .invalidate = gw_rd_invalidate,
    .gfx_update = gw_rd_gfx_update,
    .text_update = gw_rd_text_update,
};

/* ---- vertical timing -------------------------------------------------------- */

static int64_t gw_rd_frame_ns(GWRadeonState *s)
{
    int htot = ((gw_rd_reg(s, R_CRTC_H_TOTAL_DISP) & 0x3ff) + 1) * 8;
    int vtot = (gw_rd_reg(s, R_CRTC_V_TOTAL_DISP) & 0xfff) + 1;
    double clk = gw_rd_pixclock_mhz(s);

    if (s->mode == EXT_MODE && clk > 1.0 && htot > 8 && vtot > 1) {
        int64_t ns = (int64_t)(htot * (double)vtot * 1000.0 / clk);

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_rd_vline(GWRadeonState *s, bool *vblank)
{
    int vtot = (gw_rd_reg(s, R_CRTC_V_TOTAL_DISP) & 0xfff) + 1;
    int vdisp = ((gw_rd_reg(s, R_CRTC_V_TOTAL_DISP) >> 16) & 0xfff) + 1;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t frame = gw_rd_frame_ns(s);
    int line;

    if (vtot < 2 || s->mode != EXT_MODE) {
        vtot = 525;
        vdisp = 480;
    }
    line = (int)(((now - s->frame_start) % frame) * vtot / frame);
    *vblank = line >= vdisp;
    return line;
}

static void gw_rd_update_irq(GWRadeonState *s)
{
    pci_set_irq(&s->dev, !!(gw_rd_reg(s, R_GEN_INT_STATUS) & gw_rd_reg(s, R_GEN_INT_CNTL) &
                            CRTC_VBLANK_STAT));
}

static void gw_rd_vblank(void *opaque)
{
    GWRadeonState *s = opaque;

    s->regs[R_GEN_INT_STATUS >> 2] |= CRTC_VBLANK_STAT;
    s->regs[R_CRTC_STATUS >> 2] |= 2;           /* CRTC_VBLANK_SAVE */
    s->regs[R_CRTC_CRNT_FRAME >> 2]++;
    gw_rd_update_irq(s);
    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_rd_frame_ns(s));
}

/* ---- DDC ------------------------------------------------------------------------ */

/* open drain: a line is low only while its output is enabled and driven
 * low; the monitor's EDID answers on the VGA port alone */
static void gw_rd_ddc(GWRadeonState *s)
{
    uint32_t v = gw_rd_reg(s, R_GPIO_VGA_DDC);
    bool c = (v & GPIO_EN_1) ? !!(v & GPIO_A_1) : true;
    bool d = (v & GPIO_EN_0) ? !!(v & GPIO_A_0) : true;

    bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, c);
    s->ddc_sda = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, d);
    s->ddc_scl = c;
}

static uint32_t gw_rd_gpio_read(GWRadeonState *s, hwaddr r)
{
    uint32_t v = gw_rd_reg(s, r) & ~(GPIO_Y_0 | GPIO_Y_1);

    if (r == R_GPIO_VGA_DDC) {
        return v | (s->ddc_sda ? GPIO_Y_0 : 0) | (s->ddc_scl ? GPIO_Y_1 : 0);
    }
    /* nothing on the other ports: the lines follow their own drivers */
    v |= ((v & GPIO_EN_0) && !(v & GPIO_A_0)) ? 0 : GPIO_Y_0;
    v |= ((v & GPIO_EN_1) && !(v & GPIO_A_1)) ? 0 : GPIO_Y_1;
    return v;
}

/* ---- registers ---------------------------------------------------------------- */

static uint8_t *gw_rd_pal(GWRadeonState *s)
{
    return (gw_rd_reg(s, R_DAC_CNTL2) & DAC2_PALETTE_ACCESS) ? s->pal2 : s->vga.palette;
}

static uint32_t gw_rd_read32(GWRadeonState *s, hwaddr r)
{
    bool vbl;

    r &= 0xfffc;
    switch (r) {
    case R_MM_INDEX:
        return s->mm_index;
    case R_MM_DATA:
        if (s->mm_index & MM_APER) {
            uint32_t a = s->mm_index & 0x7ffffffc;

            return a + 4 <= s->vga.vram_size ? ldl_le_p(s->vga.vram_ptr + a) : ~0u;
        }
        return s->mm_index >= 8 ? gw_rd_read32(s, s->mm_index & 0xfffc) : 0;
    case R_CLOCK_CNTL_DATA:
        return s->pll[gw_rd_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f] &
               ((gw_rd_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f) == P_PPLL_REF_DIV ||
                (gw_rd_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f) == P_P2PLL_REF_DIV ? ~PPLL_ATOMIC_UPDATE : ~0u);
    case R_CRTC_STATUS: {
        uint32_t v = gw_rd_reg(s, R_CRTC_STATUS) & 2;

        gw_rd_vline(s, &vbl);
        return v | (vbl ? 1 : 0);
    }
    case R_CRTC_VLINE_CRNT_VLINE: {
        int line = gw_rd_vline(s, &vbl);

        return (line & 0xfff) << 16 | (gw_rd_reg(s, r) & 0xfff);
    }
    case R_DAC_CNTL:
        /* load detection: a monitor is on the DAC */
        return (gw_rd_reg(s, r) & ~DAC_CMP_OUTPUT) |
               ((gw_rd_reg(s, r) & DAC_CMP_EN) ? DAC_CMP_OUTPUT : 0);
    case R_GPIO_VGA_DDC:
    case R_GPIO_DVI_DDC:
    case R_GPIO_MONID:
    case R_GPIO_CRT2_DDC:
        return gw_rd_gpio_read(s, r);
    case R_PALETTE_DATA: {
        const uint8_t *p = &gw_rd_pal(s)[s->pal_rindex * 3];

        s->pal_rindex++;
        return p[0] << 16 | p[1] << 8 | p[2];
    }
    case R_PALETTE_30_DATA: {
        const uint8_t *p = &gw_rd_pal(s)[s->pal_rindex * 3];

        s->pal_rindex++;
        return (uint32_t)p[0] << 22 | (uint32_t)p[1] << 12 | (uint32_t)p[2] << 2;
    }
    case R_PALETTE_INDEX:
        return s->pal_windex | (uint32_t)s->pal_rindex << 16;
    case R_CNFG_CNTL:
        return (gw_rd_reg(s, r) & ~0x000f0000u) | (s->chip_rev & 0xf) << 16;
    case R_CNFG_MEMSIZE:
        return s->vga.vram_size;
    case R_CONFIG_APER_0_BASE:
        return pci_get_bar_addr(&s->dev, 0);
    case R_CONFIG_APER_1_BASE:
        return pci_get_bar_addr(&s->dev, 0) + memory_region_size(&s->fb_bar) / 2;
    case R_CONFIG_APER_SIZE:
        return memory_region_size(&s->fb_bar) / 2;
    case R_MC_STATUS:
        return gw_rd_reg(s, r) | 0x00000004;    /* MEM_PWRUP_COMPL */
    case R_RBBM_STATUS:
    case R_RBBM_STATUS_ALT:
        return 64;                              /* idle, 64 FIFO entries free */
    }
    return gw_rd_reg(s, r);
}

static void gw_rd_write32(GWRadeonState *s, hwaddr r, uint32_t val, uint32_t mask)
{
    uint32_t *p;
    bool mode = false;

    r &= 0xfffc;
    p = &s->regs[r >> 2];
    if (r >= 0x1400 && r < 0x1800 && gw_rd_2d_write(s, r, (*p & ~mask) | (val & mask))) {
        return;
    }
    switch (r) {
    case R_MM_INDEX:
        s->mm_index = (s->mm_index & ~mask) | (val & mask);
        return;
    case R_MM_DATA:
        if (s->mm_index & MM_APER) {
            uint32_t a = s->mm_index & 0x7ffffffc;

            if (a + 4 <= s->vga.vram_size) {
                uint32_t o = ldl_le_p(s->vga.vram_ptr + a);

                stl_le_p(s->vga.vram_ptr + a, (o & ~mask) | (val & mask));
                memory_region_set_dirty(&s->vga.vram, a, 4);
            }
        } else if (s->mm_index >= 8) {
            gw_rd_write32(s, s->mm_index & 0xfffc, val, mask);
        }
        return;
    case R_CLOCK_CNTL_DATA: {
        uint32_t idx = gw_rd_reg(s, R_CLOCK_CNTL_INDEX);

        if (idx & PLL_WR_EN) {
            uint32_t *q = &s->pll[idx & 0x3f];

            *q = (*q & ~mask) | (val & mask);
            if ((idx & 0x3f) == P_PPLL_REF_DIV || (idx & 0x3f) == P_P2PLL_REF_DIV) {
                *q &= ~PPLL_ATOMIC_UPDATE;      /* the atomic update completes at once (PPLL, P2PLL) */
            }
            gw_rd_switch_mode(s);
        }
        return;
    }
    case R_GEN_INT_STATUS:
        *p &= ~(val & mask & CRTC_VBLANK_STAT);  /* write 1 to acknowledge */
        gw_rd_update_irq(s);
        return;
    case R_GEN_INT_CNTL:
        *p = (*p & ~mask) | (val & mask);
        gw_rd_update_irq(s);
        return;
    case R_CRTC_STATUS:
        if (val & mask & 2) {
            *p &= ~2u;
        }
        return;
    case R_GPIO_VGA_DDC:
        *p = (*p & ~mask) | (val & mask);
        gw_rd_ddc(s);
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
    case R_PALETTE_DATA:
    case R_PALETTE_30_DATA: {
        uint8_t *q = &gw_rd_pal(s)[s->pal_windex * 3];
        uint8_t lim = (gw_rd_reg(s, R_DAC_CNTL) & DAC_8BIT_EN) ? 0xff : 0x3f;

        if (r == R_PALETTE_30_DATA) {
            /* 10 bits a component: the top 8 (8-bit DAC) or 6 */
            int sh = lim == 0xff ? 2 : 4;

            q[0] = (val >> (20 + sh)) & lim;
            q[1] = (val >> (10 + sh)) & lim;
            q[2] = (val >> sh) & lim;
        } else {
            q[0] = (val >> 16) & lim;
            q[1] = (val >> 8) & lim;
            q[2] = val & lim;
        }
        s->pal_windex++;
        s->vga.full_update_gfx = true;
        return;
    }
    case R_CNFG_MEMSIZE:
    case R_RBBM_STATUS:
    case R_RBBM_STATUS_ALT:
        return;
    case R_CRTC_GEN_CNTL:
    case R_CRTC_EXT_CNTL:
    case R_CRTC_H_TOTAL_DISP:
    case R_CRTC_V_TOTAL_DISP:
    case R_CRTC_OFFSET:
    case R_CRTC_PITCH:
    case R_DISPLAY_BASE_ADDR:
    case R_MC_FB_LOCATION:
    case R_DAC_CNTL:
    case R_CLOCK_CNTL_INDEX:
        mode = true;
        break;
    }
    *p = (*p & ~mask) | (val & mask);
    if (mode) {
        gw_rd_switch_mode(s);
    }
}

static uint64_t gw_rd_read(GWRadeonState *s, hwaddr addr, unsigned size)
{
    uint32_t v = gw_rd_read32(s, addr & ~3);

    return extract32(v, (addr & 3) * 8, MIN(size * 8, 32 - (addr & 3) * 8));
}

static void gw_rd_write(GWRadeonState *s, hwaddr addr, uint64_t val, unsigned size)
{
    unsigned sh = (addr & 3) * 8;
    uint32_t mask = (size >= 4 ? 0xffffffffu : ((1u << (size * 8)) - 1)) << sh;

    gw_rd_write32(s, addr & ~3, (uint32_t)(val << sh), mask);
}

static uint64_t gw_rd_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_rd_read(opaque, addr, size);
}

static void gw_rd_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_rd_write(opaque, addr, val, size);
}

static const MemoryRegionOps gw_rd_mmio_ops = {
    .read = gw_rd_mmio_read,
    .write = gw_rd_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* the I/O BAR reaches the first 256 bytes of registers, the rest through
 * MM_INDEX/MM_DATA */
static uint64_t gw_rd_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_rd_read(opaque, addr & 0xff, size);
}

static void gw_rd_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_rd_write(opaque, addr & 0xff, val, size);
}

static const MemoryRegionOps gw_rd_io_ops = {
    .read = gw_rd_io_read,
    .write = gw_rd_io_write,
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
    int family;
    uint32_t rev;       /* CNFG_CNTL ATI revision */
    uint32_t mem_cntl;  /* memory channels (radeonfb radeon_identify_vram) */
    const char *rom;
} gw_rd_models[] = {
    { "radeon", 0x5144, FAM_R100, 0, 0x1, "vgabios-gwradeon5144.bin" },       /* Radeon 7200 DDR (QD) */
    { "radeon7000", 0x5159, FAM_RV100, 0, 0x0, "vgabios-gwradeon5159.bin" },  /* Radeon 7000/VE (QY) */
    { "radeon7500", 0x5157, FAM_RV200, 0, 0x1, "vgabios-gwradeon5157.bin" },  /* Radeon 7500 (QW) */
    { "radeon8500", 0x514c, FAM_R200, 0, 0x1, "vgabios-gwradeon514c.bin" },   /* Radeon 8500 (QL) */
    { "radeon9000", 0x4966, FAM_RV250, 0, 0x1, "vgabios-gwradeon4966.bin" },  /* Radeon 9000 (If) */
    { "radeon9200", 0x5961, FAM_RV280, 0, 0x1, "vgabios-gwradeon5961.bin" },  /* Radeon 9200 */
    { "radeon9700", 0x4e44, FAM_R300, 2, 0x2, "vgabios-gwradeon4e44.bin" },   /* Radeon 9700 Pro (ND) */
    { "radeon9600", 0x4150, FAM_RV350, 2, 0x1, "vgabios-gwradeon4150.bin" },  /* Radeon 9600 (AP) */
    { "radeon9800", 0x4e48, FAM_R350, 2, 0x2, "vgabios-gwradeon4e48.bin" },   /* Radeon 9800 Pro (NH) */
    { "radeonx600", 0x5b62, FAM_RV380, 2, 0x1, "vgabios-gwradeon5b62.bin" },  /* Radeon X600 (RV380) */
    { "radeonx800", 0x4a49, FAM_R420, 2, 0x2, "vgabios-gwradeon4a49.bin" },   /* Radeon X800 Pro (JI) */
};

static void gw_rd_realize(PCIDevice *dev, Error **errp)
{
    GWRadeonState *s = GW_RADEON(dev);
    VGACommonState *vga = &s->vga;
    uint8_t *edid = s->i2cddc.edid_blob;
    uint64_t bar;
    I2CBus *bus;
    int i = 0, sum = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_rd_models); i++) {
            if (!strcmp(s->model, gw_rd_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_rd_models)) {
            error_setg(errp, "gw-radeon: unknown model '%s' (radeon, radeon7000, radeon7500, "
                       "radeon8500, radeon9000, radeon9200, radeon9700, radeon9600, radeon9800, "
                       "radeonx600, radeonx800)", s->model);
            return;
        }
    }
    s->dev_id = gw_rd_models[i].dev_id;
    s->family = gw_rd_models[i].family;
    s->chip_rev = gw_rd_models[i].rev;
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    if (dev->romfile && !strcmp(dev->romfile, gw_rd_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_rd_models[i].rom);
    }
    if (vga->vram_size_mb != 16 && vga->vram_size_mb != 32 && vga->vram_size_mb != 64 &&
        vga->vram_size_mb != 128) {
        error_setg(errp, "gw-radeon: vgamem_mb must be 16, 32, 64 or 128");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_rd_gfx_ops, s);

    /* a CRT on the VGA port: QEMU's EDID with an analog input */
    bus = i2c_init_bus(DEVICE(s), "gw-radeon.ddc");
    bitbang_i2c_init(&s->bbi2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);
    edid[20] = 0x08;                    /* analog, 0.7 V, separate syncs */
    edid[24] = (edid[24] & ~0x18) | 0x08; /* RGB colour display */
    for (i = 0; i < 127; i++) {
        sum += edid[i];
    }
    edid[127] = (uint8_t)(256 - (sum & 0xff));

    /*
     * BAR0: the frame buffer aperture, two halves (aperture 0 and 1) each
     * showing the video memory; BAR1: 256 bytes of I/O; BAR2: 64 KB of
     * registers
     */
    bar = MAX(128 * MiB, (uint64_t)vga->vram_size);
    memory_region_init(&s->fb_bar, OBJECT(dev), "gw-radeon.aperture", bar);
    memory_region_add_subregion(&s->fb_bar, 0, &vga->vram);
    if (vga->vram_size <= bar / 2) {
        memory_region_init_alias(&s->fb_alias, OBJECT(dev), "gw-radeon.aperture1", &vga->vram, 0,
                                 vga->vram_size);
        memory_region_add_subregion(&s->fb_bar, bar / 2, &s->fb_alias);
    }
    memory_region_init_io(&s->io, OBJECT(dev), &gw_rd_io_ops, s, "gw-radeon.io", 0x100);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_rd_mmio_ops, s, "gw-radeon.mmio", 0x10000);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fb_bar);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    pci_register_bar(dev, 2, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_rd_vblank, s);
}

static void gw_rd_reset(DeviceState *d)
{
    GWRadeonState *s = GW_RADEON(d);
    int i;

    vga_common_reset(&s->vga);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->pll, 0, sizeof(s->pll));
    memset(s->pal2, 0, sizeof(s->pal2));
    s->mode = VGA_MODE;
    s->mm_index = 0;
    s->pal_windex = s->pal_rindex = 0;
    s->host_active = false;
    for (i = 0; i < ARRAY_SIZE(gw_rd_models); i++) {
        if (gw_rd_models[i].dev_id == s->dev_id) {
            s->regs[R_MEM_CNTL >> 2] = gw_rd_models[i].mem_cntl;
        }
    }
    s->regs[R_MEM_SDRAM_MODE_REG >> 2] = 0x40000000;        /* DDR */
    /* what the video BIOS programs: the memory at 0 in the chip's space */
    s->regs[R_MC_FB_LOCATION >> 2] = ((s->vga.vram_size - 1) >> 16) << 16;
    s->regs[R_DAC_CNTL >> 2] = 0xff002000;      /* DAC_MASK, DAC_VGA_ADR_EN, 6-bit */
    s->regs[R_CRTC_EXT_CNTL >> 2] = 0x00008000; /* CRTC_CRT_ON */
    s->regs[R_GPIO_VGA_DDC >> 2] = GPIO_Y_0 | GPIO_Y_1;
    s->ddc_scl = s->ddc_sda = true;
    /* the VGA clocks: 25.3 and 28.3 MHz from 27 MHz / 12, post divider 8 */
    s->pll[P_PPLL_REF_DIV] = 12;
    s->pll[P_PPLL_DIV_0] = 0x0003005a;
    s->pll[P_PPLL_DIV_0 + 1] = 0x00030065;
    s->pll[P_PPLL_DIV_0 + 2] = 0x0003005a;
    s->pll[P_PPLL_DIV_0 + 3] = 0x0003005a;
    s->pll[P_VCLK_ECP_CNTL] = 0x00000003;       /* pixel clock from the PPLL */
    s->pll[P_M_SPLL_REF_FB_DIV] = 0x004a4a0c;   /* 166.5 MHz engine and memory clocks */
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_rd_frame_ns(s));
}

static void gw_rd_exit(PCIDevice *dev)
{
    GWRadeonState *s = GW_RADEON(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
}

static void gw_rd_init(Object *o)
{
    GWRadeonState *s = GW_RADEON(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
}

static const Property gw_rd_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWRadeonState, vga.vram_size_mb, 32),
    DEFINE_PROP_STRING("model", GWRadeonState, model),
};

static void gw_rd_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_rd_reset);
    device_class_set_props(dc, gw_rd_properties);
    dc->hotpluggable = false;
    dc->desc = "ATI Radeon R100-R420 (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x1002;
    k->device_id = 0x5144;
    k->romfile = "vgabios-gwradeon5144.bin";   /* test/qemu/MKVGA.PY */
    k->realize = gw_rd_realize;
    k->exit = gw_rd_exit;
}

static const TypeInfo gw_rd_info = {
    .name = TYPE_GW_RADEON,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWRadeonState),
    .instance_init = gw_rd_init,
    .class_init = gw_rd_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_rd_register_types(void)
{
    type_register_static(&gw_rd_info);
}

type_init(gw_rd_register_types)
