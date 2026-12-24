/*
 * QEMU Intel 740 (AGP 8086:7800, Real3D StarFighter PCI 8086:00D1)
 * emulation for GPUWIN.
 *
 * The VGA core with the i740 extension registers as Linux i740fb and the
 * XFree86 i740 driver program them (drivers/video/fbdev/i740_reg.h):
 * XR registers at 3D6h/3D7h and MR registers at 3D2h/3D3h, all VGA and
 * extension registers also in the MMIO BAR at their port offsets. The
 * hi-res display follows DISPLAY_CNTL (XR40), the pixel pipe (XR80-XR82:
 * 8-bit DAC, colour mode, gamma through the palette), the extended CRTC
 * registers (CR30-CR42) and VCLK2 (XRC8-XRCB, 66.67 MHz reference). The
 * memory size is strapped in DRAM_ROW_BNDRY_1 (XR56). DDC runs on XR62
 * (drive) and XR63 (state) to a monitor with QEMU's EDID. The 2D engine is
 * always idle; i740fb draws with the CPU.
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

#define TYPE_GW_I740 "gw-i740"
OBJECT_DECLARE_SIMPLE_TYPE(GWI740State, GW_I740)

#define XR_BITBLT_CNTL          0x20
#define XR_DISPLAY_CNTL         0x40
#define XR_DRAM_ROW_TYPE        0x50
#define XR_DRAM_ROW_CNTL_LO     0x51
#define XR_DRAM_ROW_BNDRY_0     0x55
#define XR_DRAM_ROW_BNDRY_1     0x56
#define XR_DPMS_SYNC_SELECT     0x61
#define XR_DDC_DRIVE            0x62
#define XR_DDC_STATE            0x63
#define XR_PIXPIPE_CONFIG_0     0x80
#define XR_PIXPIPE_CONFIG_1     0x81
#define XR_PIXPIPE_CONFIG_2     0x82
#define XR_VCLK2_VCO_M          0xc8
#define XR_VCLK2_VCO_N          0xc9
#define XR_VCLK2_VCO_MN_MSBS    0xca
#define XR_VCLK2_VCO_DIV_SEL    0xcb

#define DDC_SCL                 0x08
#define DDC_SDA                 0x04

enum { VGA_MODE, EXT_MODE };

struct GWI740State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion fb_bar;
    MemoryRegion mmio;
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;

    uint16_t dev_id;
    char *model;
    int mode;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_start, ext_pitch;
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint8_t xr[256], mr[256];
    uint8_t xr_index, mr_index;
    bool ddc_scl, ddc_sda;                      /* line levels */
};

static inline uint8_t gw_i_cr(GWI740State *s, int i)
{
    return s->vga.cr[i];
}

/* VCLK2: (M + 2) * 4 * 66.667 MHz / (N + 2), then the post divider */
static uint32_t gw_i_vclk_khz(GWI740State *s)
{
    uint32_t m = s->xr[XR_VCLK2_VCO_M] | (s->xr[XR_VCLK2_VCO_MN_MSBS] & 3) << 8;
    uint32_t n = s->xr[XR_VCLK2_VCO_N] | (s->xr[XR_VCLK2_VCO_MN_MSBS] & 0x30) << 4;
    uint32_t p = (s->xr[XR_VCLK2_VCO_DIV_SEL] >> 4) & 7;
    uint64_t ref = (s->xr[XR_VCLK2_VCO_DIV_SEL] & 1) ? 66667 : 66667 / 4;

    if (((s->vga.msr >> 2) & 3) != 3) {
        return ((s->vga.msr >> 2) & 3) ? 28322 : 25175;
    }
    return (uint32_t)(((m + 2) * 4 * ref / (n + 2)) >> p);
}

static void gw_i_decode(GWI740State *s)
{
    static const int bpp[16] = { 0, 0, 8, 0, 15, 16, 24, 32 };
    int b = bpp[s->xr[XR_PIXPIPE_CONFIG_1] & 0x0f];

    if (!(s->xr[XR_DISPLAY_CNTL] & 1) || !b) {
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
    s->ext_start = (gw_i_cr(s, 0x0d) | gw_i_cr(s, 0x0c) << 8) * 4;
    if (gw_i_cr(s, 0x40) & 0x80) {
        s->ext_start += ((gw_i_cr(s, 0x40) & 0x3f) << 16 | (uint32_t)gw_i_cr(s, 0x42) << 22) * 4;
    }
    if (s->mode != EXT_MODE) {
        s->mode = EXT_MODE;
        vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
        vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
    }
}

/* ---- display ------------------------------------------------------------------ */

static inline uint32_t gw_i_lut(GWI740State *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *pal = s->vga.palette;

    if (s->ext_bpp == 8 || (s->xr[XR_PIXPIPE_CONFIG_2] & 0x08)) {
        r = pal[r * 3];
        g = pal[g * 3 + 1];
        b = pal[b * 3 + 2];
        if (!(s->xr[XR_PIXPIPE_CONFIG_0] & 0x80)) {
            r = (r << 2) | (r >> 4);
            g = (g << 2) | (g >> 4);
            b = (b << 2) | (b >> 4);
        }
    }
    return 0xff000000 | (r & 0xff) << 16 | (g & 0xff) << 8 | (b & 0xff);
}

static void gw_i_render_line(GWI740State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_i_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            unsigned r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
            d[x] = gw_i_lut(s, r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2);
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            unsigned r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
            d[x] = gw_i_lut(s, r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2);
        }
        break;
    case 24:
        for (x = 0; x < w; x++) {
            d[x] = gw_i_lut(s, src[x * 3 + 2], src[x * 3 + 1], src[x * 3]);
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_i_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

static void gw_i_update_ext(GWI740State *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h, bypp = s->ext_bpp == 15 ? 2 : s->ext_bpp / 8;
    uint64_t need = (uint64_t)s->ext_start + (uint64_t)s->ext_pitch * (h - 1) + (uint64_t)w * bypp;
    bool off = (s->vga.sr[1] & 0x20) || (s->xr[XR_DPMS_SYNC_SELECT] & 0x0a);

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
        } else {
            gw_i_render_line(s, line, s->vga.vram_ptr + s->ext_start + (uint64_t)s->ext_pitch * y, w);
        }
    }
    qemu_console_update_full(con);
}

static bool gw_i_gfx_update(void *opaque)
{
    GWI740State *s = opaque;

    gw_i_decode(s);
    if (s->mode == EXT_MODE) {
        gw_i_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_i_invalidate(void *opaque)
{
    GWI740State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_i_text_update(void *opaque, uint32_t *chardata)
{
    GWI740State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_i_gfx_ops = {
    .invalidate = gw_i_invalidate,
    .gfx_update = gw_i_gfx_update,
    .text_update = gw_i_text_update,
};

/* ---- vertical blank ------------------------------------------------------------- */

static int64_t gw_i_frame_ns(GWI740State *s)
{
    int htot = ((gw_i_cr(s, 0x00) | (gw_i_cr(s, 0x35) & 1) << 8) + 5) * 8;
    int vtot = (gw_i_cr(s, 0x06) | (gw_i_cr(s, 0x30) & 0x0f) << 8) + 2;
    uint32_t clk = gw_i_vclk_khz(s);

    if (s->mode == EXT_MODE && clk > 1000 && htot > 64 && vtot > 64) {
        int64_t ns = (int64_t)htot * vtot * 1000000 / clk;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static void gw_i_vblank(void *opaque)
{
    GWI740State *s = opaque;

    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_i_frame_ns(s));
}

/* ---- DDC -------------------------------------------------------------------------- */

static void gw_i_ddc(GWI740State *s)
{
    bool c = (s->xr[XR_DDC_DRIVE] & DDC_SCL) ? !!(s->xr[XR_DDC_STATE] & DDC_SCL) : true;
    bool d = (s->xr[XR_DDC_DRIVE] & DDC_SDA) ? !!(s->xr[XR_DDC_STATE] & DDC_SDA) : true;

    bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, c);
    s->ddc_sda = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, d);
    s->ddc_scl = c;
}

/* ---- registers ---------------------------------------------------------------- */

static uint8_t gw_i_xr_read(GWI740State *s, uint8_t i)
{
    switch (i) {
    case XR_BITBLT_CNTL:
        return s->xr[i] & ~1;                   /* BITBLT_STATUS: idle */
    case XR_DDC_STATE:
        return (s->xr[i] & ~(DDC_SCL | DDC_SDA)) | (s->ddc_scl ? DDC_SCL : 0) | (s->ddc_sda ? DDC_SDA : 0);
    }
    return s->xr[i];
}

static void gw_i_xr_write(GWI740State *s, uint8_t i, uint8_t v)
{
    switch (i) {
    case XR_DRAM_ROW_TYPE:
    case XR_DRAM_ROW_BNDRY_0:
    case XR_DRAM_ROW_BNDRY_1:
        return;                                 /* strapped by the board */
    }
    s->xr[i] = v;
    if (i == XR_DDC_DRIVE || i == XR_DDC_STATE) {
        gw_i_ddc(s);
    }
}

static uint32_t gw_i_port_read(GWI740State *s, uint32_t port)
{
    switch (port) {
    case 0x3d2: return s->mr_index;
    case 0x3d3: return s->mr[s->mr_index];
    case 0x3d6: return s->xr_index;
    case 0x3d7: return gw_i_xr_read(s, s->xr_index);
    }
    return vga_ioport_read(&s->vga, port);
}

static void gw_i_port_write(GWI740State *s, uint32_t port, uint32_t v)
{
    switch (port) {
    case 0x3d2: s->mr_index = v; return;
    case 0x3d3: s->mr[s->mr_index] = v; return;
    case 0x3d6: s->xr_index = v; return;
    case 0x3d7: gw_i_xr_write(s, s->xr_index, v); return;
    }
    vga_ioport_write(&s->vga, port, v);
}

static uint64_t gw_i_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWI740State *s = opaque;
    uint64_t v = 0;
    unsigned i;

    for (i = 0; i < size; i++) {
        hwaddr a = addr + i;

        if (a >= 0x3b0 && a < 0x3e0) {
            v |= (uint64_t)gw_i_port_read(s, a) << (i * 8);
        }
    }
    return v;
}

static void gw_i_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWI740State *s = opaque;
    unsigned i;

    for (i = 0; i < size; i++) {
        hwaddr a = addr + i;

        if (a >= 0x3b0 && a < 0x3e0) {
            gw_i_port_write(s, a, (val >> (i * 8)) & 0xff);
        }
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

/* the extension index/data ports in I/O space too: MR at 3D2h, XR at 3D6h */
static uint64_t gw_i_mr_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_i_port_read(opaque, 0x3d2 + addr);
}

static void gw_i_mr_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_i_port_write(opaque, 0x3d2 + addr, val);
}

static uint64_t gw_i_xr_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_i_port_read(opaque, 0x3d6 + addr);
}

static void gw_i_xr_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_i_port_write(opaque, 0x3d6 + addr, val);
}

static const MemoryRegionOps gw_i_mr_ops = {
    .read = gw_i_mr_read,
    .write = gw_i_mr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

static const MemoryRegionOps gw_i_xr_ops = {
    .read = gw_i_xr_io_read,
    .write = gw_i_xr_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
};

/* ---- device life cycle ---------------------------------------------------------- */

static void gw_i_realize(PCIDevice *dev, Error **errp)
{
    GWI740State *s = GW_I740(dev);
    VGACommonState *vga = &s->vga;
    I2CBus *bus;
    MemoryRegion *mr = g_new(MemoryRegion, 1), *xr = g_new(MemoryRegion, 1);

    if (s->model && strcmp(s->model, "agp") && strcmp(s->model, "pci")) {
        error_setg(errp, "gw-i740: unknown model '%s' (agp, pci)", s->model);
        return;
    }
    s->dev_id = s->model && !strcmp(s->model, "pci") ? 0x00d1 : 0x7800;
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    if (s->dev_id == 0x00d1 && dev->romfile && !strcmp(dev->romfile, "vgabios-gwi7407800.bin")) {
        g_free(dev->romfile);
        dev->romfile = g_strdup("vgabios-gwi74000d1.bin");
    }
    if (vga->vram_size_mb != 2 && vga->vram_size_mb != 4 && vga->vram_size_mb != 8 &&
        vga->vram_size_mb != 16) {
        error_setg(errp, "gw-i740: vgamem_mb must be 2, 4, 8 or 16");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_i_gfx_ops, s);

    memory_region_init_io(mr, OBJECT(dev), &gw_i_mr_ops, s, "gw-i740.mr", 2);
    memory_region_add_subregion(pci_address_space_io(dev), 0x3d2, mr);
    memory_region_init_io(xr, OBJECT(dev), &gw_i_xr_ops, s, "gw-i740.xr", 2);
    memory_region_add_subregion(pci_address_space_io(dev), 0x3d6, xr);

    bus = i2c_init_bus(DEVICE(s), "gw-i740.ddc");
    bitbang_i2c_init(&s->bbi2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);

    /* BAR0: 32 MB frame buffer aperture, BAR1: 512 KB of registers */
    memory_region_init(&s->fb_bar, OBJECT(dev), "gw-i740.fb", 32 * MiB);
    memory_region_add_subregion(&s->fb_bar, 0, &vga->vram);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_i_mmio_ops, s, "gw-i740.mmio", 512 * KiB);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fb_bar);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_i_vblank, s);
}

static void gw_i_reset(DeviceState *d)
{
    GWI740State *s = GW_I740(d);

    vga_common_reset(&s->vga);
    memset(s->xr, 0, sizeof(s->xr));
    memset(s->mr, 0, sizeof(s->mr));
    s->xr_index = s->mr_index = 0;
    s->mode = VGA_MODE;
    /* SDRAM in both rows, the whole memory below the second boundary */
    s->xr[XR_DRAM_ROW_TYPE] = 0x00;
    s->xr[XR_DRAM_ROW_CNTL_LO] = 0x00;
    s->xr[XR_DRAM_ROW_BNDRY_0] = s->vga.vram_size_mb / 2;
    s->xr[XR_DRAM_ROW_BNDRY_1] = s->vga.vram_size_mb;
    s->xr[XR_PIXPIPE_CONFIG_0] = 0x00;          /* 6-bit DAC */
    s->xr[XR_VCLK2_VCO_DIV_SEL] = 0x01;
    s->ddc_scl = s->ddc_sda = true;
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_i_frame_ns(s));
}

static void gw_i_exit(PCIDevice *dev)
{
    GWI740State *s = GW_I740(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
}

static void gw_i_init(Object *o)
{
    GWI740State *s = GW_I740(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
}

static const Property gw_i_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWI740State, vga.vram_size_mb, 8),
    DEFINE_PROP_STRING("model", GWI740State, model),
};

static void gw_i_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_i_reset);
    device_class_set_props(dc, gw_i_properties);
    dc->hotpluggable = false;
    dc->desc = "Intel 740 (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x8086;
    k->device_id = 0x7800;
    k->romfile = "vgabios-gwi7407800.bin";   /* test/qemu/MKVGA.PY */
    k->realize = gw_i_realize;
    k->exit = gw_i_exit;
}

static const TypeInfo gw_i_info = {
    .name = TYPE_GW_I740,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWI740State),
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
