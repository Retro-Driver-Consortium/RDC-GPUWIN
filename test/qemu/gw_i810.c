/*
 * QEMU Intel 810 / 810-DC100 / 810E / 815 integrated graphics emulation
 * for GPUWIN.
 *
 * Graphics memory is system memory seen through the GTT: the aperture
 * (BAR0, 64 MB) and every address the engines use go through the page
 * table entries written at MMADR + 10000h (PGETBL_CTL enables it), as
 * Linux intel-gtt and i810fb use it. Addresses the driver hands over as
 * aperture bus addresses (ring start, display base, blits) are taken
 * modulo the aperture size, which is how the chip decodes them.
 *
 * Display: the VGA core with the i810 extension registers (CR30-CR42,
 * CR70, CR80 hi-res), PIXCONF (pixel format, 8-bit palette, cursor enable,
 * direct colour through the palette), the display base (DPLYBASE, or the
 * FRONT_BUFFER ring command), the dot clock in DCLK_2D/DCLK_0DS (24 MHz
 * reference), the 64x64 two-plane cursor in physical memory (CURBASE,
 * CURPOS in sign and magnitude) with its colours in extended palette
 * entries 4 and 5. Engine: the instruction ring (IRING) with the parser
 * commands NOP, FLUSH and FRONT_BUFFER and the blits COLOR_BLT,
 * SOURCE_COPY_BLIT and MONO_SOURCE_COPY_IMMEDIATE with any ROP3, both
 * directions and 8, 16, 24 bpp. DDC on GPIOA to a monitor with QEMU's
 * EDID.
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
#include "system/address-spaces.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_I810 "gw-i810"
OBJECT_DECLARE_SIMPLE_TYPE(GWI810State, GW_I810)

#define APER_SIZE       (64 * MiB)
#define GTT_ENTRIES     (APER_SIZE >> 12)

#define R_PGTBL_CTL     0x02020
#define R_IRING         0x02040         /* +0 tail, +4 head, +8 start, +C control */
#define R_INSTDONE      0x02090
#define R_GPIOA         0x05010
#define R_DCLK_2D       0x06008
#define R_DCLK_0DS      0x06010
#define R_GTT           0x10000
#define R_DISP_SL       0x70000
#define R_PIXCONF       0x70008
#define R_DPLYBASE      0x70020
#define R_CURCNTR       0x70080
#define R_CURBASE       0x70084
#define R_CURPOS        0x70088

#define PIX_CURSOR_EN   0x1000
#define PIX_8BIT_DAC    0x8000
#define PIX_EXT_PAL     0x0100          /* PIXCONF1 bit 0: extended palette access */
#define PIX_DIRECTCOLOR (1u << 27)

enum { VGA_MODE, EXT_MODE };

struct GWI810State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion aper;
    MemoryRegion mmio;
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;

    char *model;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_pitch;
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint32_t regs[0x80000 / 4];         /* everything as written, by dword */
    uint32_t gtt[GTT_ENTRIES];
    uint8_t ext_pal[8 * 3];             /* extended palette: cursor colours */
    uint8_t ext_windex, ext_sub;
    uint32_t gpio_lines;                /* GPIOA: SCL and SDA levels */
};

#define REG(s, r) ((s)->regs[(r) >> 2])

/* ---- graphics memory through the GTT -------------------------------------------- */

static bool gw_g_rw(GWI810State *s, uint32_t gaddr, void *buf, uint32_t len, bool write)
{
    uint8_t *b = buf;

    gaddr &= APER_SIZE - 1;
    while (len) {
        uint32_t pte = (REG(s, R_PGTBL_CTL) & 1) ? s->gtt[gaddr >> 12] : 0;
        uint32_t n = MIN(len, 0x1000 - (gaddr & 0xfff));

        if (pte & 1) {
            dma_addr_t pa = (pte & ~0xfffu) | (gaddr & 0xfff);

            /* the GMCH translates for the CPU and the engines alike, no
             * bus master cycle */
            if (write) {
                address_space_write(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, n);
            } else {
                address_space_read(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, n);
            }
        } else if (!write) {
            memset(b, 0, n);
        }
        b += n;
        len -= n;
        gaddr = (gaddr + n) & (APER_SIZE - 1);
    }
    return true;
}

static uint64_t gw_i_aper_read(void *opaque, hwaddr addr, unsigned size)
{
    uint8_t b[8] = { 0 };

    gw_g_rw(opaque, addr, b, size, false);
    return ldn_le_p(b, size);
}

static void gw_i_aper_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    uint8_t b[8];

    stn_le_p(b, size, val);
    gw_g_rw(opaque, addr, b, size, true);
}

static const MemoryRegionOps gw_i_aper_ops = {
    .read = gw_i_aper_read,
    .write = gw_i_aper_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- display ------------------------------------------------------------------ */

static inline uint8_t gw_i_cr(GWI810State *s, int i)
{
    return s->vga.cr[i];
}

/* dot clock: 24 MHz * 4 * (M + 2) / ((N + 2) * 2^P), DCLK_2D M and N,
 * DCLK_0DS P */
static uint32_t gw_i_dclk_khz(GWI810State *s)
{
    uint32_t m = (REG(s, R_DCLK_2D) & 0x3ff) + 2, n = ((REG(s, R_DCLK_2D) >> 16) & 0x3ff) + 2;
    uint32_t p = (REG(s, R_DCLK_0DS) >> 20) & 7;

    if (((s->vga.msr >> 2) & 3) != 2) {
        return ((s->vga.msr >> 2) & 3) ? 28322 : 25175;
    }
    return (uint32_t)((uint64_t)96000 * m / ((uint64_t)n << p));
}

static void gw_i_decode(GWI810State *s)
{
    static const int bpp[16] = { 0, 0, 8, 0, 15, 16, 24, 32 };
    int b = bpp[(REG(s, R_PIXCONF) >> 16) & 0xf];

    if (!(gw_i_cr(s, 0x80) & 1) || !b) {
        if (s->mode != VGA_MODE) {
            s->mode = VGA_MODE;
            s->vga.graphic_mode = -1;
        }
        return;
    }
    s->ext_bpp = b;
    s->ext_w = (gw_i_cr(s, 0x01) + 1) * 8;
    s->ext_h = (gw_i_cr(s, 0x12) | (gw_i_cr(s, 0x31) & 0x0f) << 8) + 1;
    s->ext_pitch = (gw_i_cr(s, 0x13) | (gw_i_cr(s, 0x41) & 0x0f) << 8) * 8;
    if (s->mode != EXT_MODE) {
        s->mode = EXT_MODE;
        vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
        vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
    }
}

static inline uint32_t gw_i_lut(GWI810State *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;

    if (s->ext_bpp == 8 || (REG(s, R_PIXCONF) & PIX_DIRECTCOLOR)) {
        r = pal[r * 3];
        g = pal[g * 3 + 1];
        b = pal[b * 3 + 2];
        if (!(REG(s, R_PIXCONF) & PIX_8BIT_DAC)) {
            r = (r << 2) | (r >> 4);
            g = (g << 2) | (g >> 4);
            b = (b << 2) | (b >> 4);
        }
    }
    return 0xff000000 | (r & 0xff) << 16 | (g & 0xff) << 8 | (b & 0xff);
}

static void gw_i_render_line(GWI810State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    for (x = 0; x < w; x++) {
        unsigned r, g, b;
        uint16_t p;

        switch (s->ext_bpp) {
        case 8:
            d[x] = gw_i_lut(s, src[x], src[x], src[x]);
            continue;
        case 15:
            p = lduw_le_p(src + x * 2);
            r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31;
            d[x] = gw_i_lut(s, r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2);
            continue;
        case 16:
            p = lduw_le_p(src + x * 2);
            r = (p >> 11) & 31; g = (p >> 5) & 63; b = p & 31;
            d[x] = gw_i_lut(s, r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2);
            continue;
        case 24:
            d[x] = gw_i_lut(s, src[x * 3 + 2], src[x * 3 + 1], src[x * 3]);
            continue;
        default:
            d[x] = gw_i_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
            continue;
        }
    }
}

static uint32_t gw_i_ext_color(GWI810State *s, int i)
{
    const uint8_t *p = &s->ext_pal[i * 3];
    unsigned r = p[0], g = p[1], b = p[2];

    if (!(REG(s, R_PIXCONF) & PIX_8BIT_DAC)) {
        r = (r << 2) | (r >> 4);
        g = (g << 2) | (g >> 4);
        b = (b << 2) | (b >> 4);
    }
    return 0xff000000 | (r & 0xff) << 16 | (g & 0xff) << 8 | (b & 0xff);
}

/* 64x64 cursor, 16 bytes a line: 8 of AND then 8 of XOR, leftmost pixel
 * in the top bit; AND 0: extended palette 4 (XOR 0) or 5 (XOR 1); AND 1:
 * transparent or inverted */
static void gw_i_cursor_line(GWI810State *s, uint32_t *d, int y)
{
    uint32_t pos = REG(s, R_CURPOS);
    int cx = pos & 0x7ff, cy = (pos >> 16) & 0x7ff, row, i;
    uint8_t line[16];
    uint64_t am, xm;

    if (!(REG(s, R_PIXCONF) & PIX_CURSOR_EN)) {
        return;
    }
    if (pos & 0x8000) {
        cx = -cx;
    }
    if (pos & 0x80000000) {
        cy = -cy;
    }
    row = y - cy;
    if (row < 0 || row >= 64) {
        return;
    }
    address_space_read(&address_space_memory, (REG(s, R_CURBASE) & ~0xfffu) + row * 16,
                       MEMTXATTRS_UNSPECIFIED, line, 16);
    am = ldq_be_p(line);
    xm = ldq_be_p(line + 8);
    for (i = 0; i < 64; i++) {
        int sx = cx + i, a = (am >> (63 - i)) & 1, x = (xm >> (63 - i)) & 1;

        if (sx < 0 || sx >= s->ext_w) {
            continue;
        }
        if (!a) {
            d[sx] = gw_i_ext_color(s, x ? 5 : 4);
        } else if (x) {
            d[sx] ^= 0x00ffffff;
        }
    }
}

static void gw_i_update_ext(GWI810State *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h, bypp = s->ext_bpp == 15 ? 2 : s->ext_bpp / 8;
    uint32_t base = REG(s, R_DPLYBASE) & (APER_SIZE - 1) & ~7u;
    bool off = s->vga.sr[1] & 0x20;
    uint8_t *buf;

    if (w < 64 || h < 64 || s->ext_pitch < (uint32_t)w * bypp) {
        return;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    buf = g_malloc(w * bypp);
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));

        if (off) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_g_rw(s, base + y * s->ext_pitch, buf, w * bypp, false);
        gw_i_render_line(s, line, buf, w);
        gw_i_cursor_line(s, line, y);
    }
    g_free(buf);
    qemu_console_update_full(con);
}

static bool gw_i_gfx_update(void *opaque)
{
    GWI810State *s = opaque;

    gw_i_decode(s);
    if (s->mode == EXT_MODE) {
        gw_i_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_i_invalidate(void *opaque)
{
    GWI810State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_i_text_update(void *opaque, uint32_t *chardata)
{
    GWI810State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_i_gfx_ops = {
    .invalidate = gw_i_invalidate,
    .gfx_update = gw_i_gfx_update,
    .text_update = gw_i_text_update,
};

static int64_t gw_i_frame_ns(GWI810State *s)
{
    int htot = ((gw_i_cr(s, 0x00) | (gw_i_cr(s, 0x35) & 1) << 8) + 5) * 8;
    int vtot = (gw_i_cr(s, 0x06) | (gw_i_cr(s, 0x30) & 0x0f) << 8) + 2;
    uint32_t clk = gw_i_dclk_khz(s);

    if (s->mode == EXT_MODE && clk > 1000 && htot > 64 && vtot > 64) {
        int64_t ns = (int64_t)htot * vtot * 1000000 / clk;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static void gw_i_vblank(void *opaque)
{
    GWI810State *s = opaque;

    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_i_frame_ns(s));
}

#include "gw_i810_blit.inc"

/* ---- registers ---------------------------------------------------------------- */

/* GPIO: the DIR_MASK and VAL_MASK bits say which fields a write changes */
static void gw_i_gpio_write(GWI810State *s, hwaddr r, uint32_t v)
{
    uint32_t old = REG(s, r), nv = old;
    bool c, d;

    if (v & 0x0001) nv = (nv & ~0x0002u) | (v & 0x0002);
    if (v & 0x0004) nv = (nv & ~0x0008u) | (v & 0x0008);
    if (v & 0x0100) nv = (nv & ~0x0200u) | (v & 0x0200);
    if (v & 0x0400) nv = (nv & ~0x0800u) | (v & 0x0800);
    REG(s, r) = nv;
    if (r != R_GPIOA) {
        return;
    }
    c = (nv & 0x0002) ? !!(nv & 0x0008) : true;
    d = (nv & 0x0200) ? !!(nv & 0x0800) : true;
    bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, c);
    d = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, d);
    s->gpio_lines = (c ? 0x0010 : 0) | (d ? 0x1000 : 0);
}

static uint32_t gw_i_reg_read(GWI810State *s, hwaddr r)
{
    switch (r) {
    case R_IRING + 4:
        return REG(s, r);                       /* head: the ring runs at once */
    case R_INSTDONE:
        return 0x0000ffff;                      /* all units idle */
    case R_DISP_SL:
        return 0;
    case R_GPIOA:
        return (REG(s, r) & ~0x1010u) | s->gpio_lines;
    case R_GPIOA + 4:
    case R_GPIOA + 0xc:
        return REG(s, r) | 0x1010;              /* nothing on the other buses */
    }
    if (r >= R_GTT && r < R_GTT + GTT_ENTRIES * 4) {
        return s->gtt[(r - R_GTT) >> 2];
    }
    return r < sizeof(s->regs) ? REG(s, r) : 0;
}

static void gw_i_reg_write(GWI810State *s, hwaddr r, uint32_t v)
{
    if (r >= R_GTT && r < R_GTT + GTT_ENTRIES * 4) {
        s->gtt[(r - R_GTT) >> 2] = v;
        return;
    }
    if (r == R_GPIOA || r == R_GPIOA + 4 || r == R_GPIOA + 0xc) {
        gw_i_gpio_write(s, r, v);
        return;
    }
    if (r >= sizeof(s->regs)) {
        return;
    }
    REG(s, r) = v;
    if (r == R_IRING) {
        gw_i_ring_run(s);
    }
}

static uint32_t gw_i_vga_read(GWI810State *s, uint32_t port)
{
    if (port == 0x3c9 && (REG(s, R_PIXCONF) & PIX_EXT_PAL)) {
        return 0;
    }
    return vga_ioport_read(&s->vga, port);
}

static void gw_i_vga_write(GWI810State *s, uint32_t port, uint32_t v)
{
    if (REG(s, R_PIXCONF) & PIX_EXT_PAL) {
        /* extended palette: the cursor colours */
        if (port == 0x3c8) {
            s->ext_windex = v & 7;
            s->ext_sub = 0;
            return;
        }
        if (port == 0x3c9) {
            s->ext_pal[s->ext_windex * 3 + s->ext_sub] = v;
            if (++s->ext_sub == 3) {
                s->ext_sub = 0;
                s->ext_windex = (s->ext_windex + 1) & 7;
            }
            return;
        }
    }
    vga_ioport_write(&s->vga, port, v);
}

static uint64_t gw_i_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWI810State *s = opaque;
    uint64_t v = 0;
    unsigned i;

    if (addr >= 0x3b0 && addr < 0x3e0) {
        for (i = 0; i < size; i++) {
            v |= (uint64_t)gw_i_vga_read(s, addr + i) << (i * 8);
        }
        return v;
    }
    v = gw_i_reg_read(s, addr & ~3);
    return extract64(v, (addr & 3) * 8, size * 8);
}

static void gw_i_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWI810State *s = opaque;
    unsigned i;

    if (addr >= 0x3b0 && addr < 0x3e0) {
        for (i = 0; i < size; i++) {
            gw_i_vga_write(s, addr + i, (val >> (i * 8)) & 0xff);
        }
        return;
    }
    if (size == 4) {
        gw_i_reg_write(s, addr, val);
    } else {
        unsigned sh = (addr & 3) * 8;
        uint32_t mask = ((1u << (size * 8)) - 1) << sh;
        uint32_t old = addr >= R_GTT && addr < R_GTT + GTT_ENTRIES * 4 ? s->gtt[(addr - R_GTT) >> 2] :
                       (addr & ~3) < sizeof(s->regs) ? REG(s, addr & ~3) : 0;

        gw_i_reg_write(s, addr & ~3, (old & ~mask) | ((uint32_t)(val << sh) & mask));
    }
}

static const MemoryRegionOps gw_i_mmio_ops = {
    .read = gw_i_mmio_read,
    .write = gw_i_mmio_write,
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
    const char *rom;
} gw_i_models[] = {
    { "i810", 0x7121, "vgabios-gwi8107121.bin" },
    { "i810dc100", 0x7123, "vgabios-gwi8107123.bin" },
    { "i810e", 0x7125, "vgabios-gwi8107125.bin" },
    { "i815", 0x1132, "vgabios-gwi8101132.bin" },
};

static void gw_i_realize(PCIDevice *dev, Error **errp)
{
    GWI810State *s = GW_I810(dev);
    VGACommonState *vga = &s->vga;
    I2CBus *bus;
    int i = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_i_models); i++) {
            if (!strcmp(s->model, gw_i_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_i_models)) {
            error_setg(errp, "gw-i810: unknown model '%s' (i810, i810dc100, i810e, i815)", s->model);
            return;
        }
    }
    pci_set_word(dev->config + PCI_DEVICE_ID, gw_i_models[i].dev_id);
    if (!dev->romfile || !strcmp(dev->romfile, gw_i_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_i_models[i].rom);
    }
    /* the VGA core's own memory (text and planar modes): 256 KB as on the chip */
    vga->vram_size_mb = 1;
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_i_gfx_ops, s);

    bus = i2c_init_bus(DEVICE(s), "gw-i810.ddc");
    bitbang_i2c_init(&s->bbi2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);

    /* BAR0: 64 MB graphics aperture, BAR1: 512 KB of registers */
    memory_region_init_io(&s->aper, OBJECT(dev), &gw_i_aper_ops, s, "gw-i810.aperture", APER_SIZE);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_i_mmio_ops, s, "gw-i810.mmio", 512 * KiB);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->aper);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;
    dev->config[0x50] = 0x00;                   /* 100 MHz system memory */

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_i_vblank, s);
}

static void gw_i_reset(DeviceState *d)
{
    GWI810State *s = GW_I810(d);

    vga_common_reset(&s->vga);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->gtt, 0, sizeof(s->gtt));
    memset(s->ext_pal, 0, sizeof(s->ext_pal));
    s->mode = VGA_MODE;
    s->gpio_lines = 0x1010;
    REG(s, R_GPIOA) = REG(s, R_GPIOA + 4) = REG(s, R_GPIOA + 0xc) = 0;
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_i_frame_ns(s));
}

static void gw_i_exit(PCIDevice *dev)
{
    GWI810State *s = GW_I810(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
}

static void gw_i_init(Object *o)
{
    GWI810State *s = GW_I810(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
}

static const Property gw_i_properties[] = {
    DEFINE_PROP_STRING("model", GWI810State, model),
};

static void gw_i_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_i_reset);
    device_class_set_props(dc, gw_i_properties);
    dc->hotpluggable = false;
    dc->desc = "Intel 810/815 graphics (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x8086;
    k->device_id = 0x7121;
    k->romfile = "vgabios-gwi8107121.bin";   /* test/qemu/MKVGA.PY */
    k->realize = gw_i_realize;
    k->exit = gw_i_exit;
}

static const TypeInfo gw_i_info = {
    .name = TYPE_GW_I810,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWI810State),
    .instance_init = gw_i_init,
    .class_init = gw_i_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_i_register_types(void)
{
    type_register_static(&gw_i_info);
}

type_init(gw_i_register_types)
