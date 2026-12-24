/*
 * QEMU device gwx-86box: a video adapter of 86Box (S3 Vision, Trio, ViRGE;
 * Matrox Millennium to G100; 3dfx Banshee, Voodoo3; Trident TGUI; Chips &
 * Technologies 69000; Cirrus GD54xx) as a PCI card of QEMU, for GPUWIN.
 *
 *   -device gwx-86box,card=s3_trio64v2dx_pci[,opts=memory=2;render_threads=1]
 *   id=0x8814,rev=0x40: the card with the PCI ID and revision of a relative
 *   card=help lists them
 *
 * The adapter is 86Box's code, unchanged; box86/GWXB.C is 86Box's machine
 * around it. The card answers PCI registers itself except the ROM's and the
 * interrupt line's; its BIOS is GPUWIN's (SeaVGABIOS for a plain VGA).
 * Every new mode is written to QEMU's log with the refresh rate measured from
 * the pictures, so that a driver's clock programming can be checked.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "ui/console.h"
#include "box86/GWXB.H"

#define TYPE_GWX_86BOX "gwx-86box"
OBJECT_DECLARE_SIMPLE_TYPE(Gwx86Box, GWX_86BOX)

#define NMAP 64
#define NIO 512

typedef struct Win {
    MemoryRegion mr;
    int id;
    bool made, on;
    uint32_t base, size;
} Win;

struct Gwx86Box {
    PCIDevice dev;
    char *card, *opts;
    uint32_t id, rev;           /* another chip of the family by its PCI ID and revision */
    QemuConsole *con;
    QEMUTimer *timer;
    Win map[NMAP], io[NIO];
    unsigned seen;
    int w, h, hz, same;
    uint64_t ns_sum;
};

static Gwx86Box *box;           /* 86Box's code has one machine */

static void run(Gwx86Box *s)
{
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), n;
    struct gwxb_frame f;

    n = gwxb_run(now);
    timer_mod(s->timer, now + MIN(n, 100000000ull));
    gwxb_get_frame(&f);
    if (f.count != s->seen && f.ns > 1000000) {
        int hz = (int)(100000000000ull / f.ns);

        s->seen = f.count;
        if (f.w != s->w || f.h != s->h || ABS(hz - s->hz) > 30) {
            s->w = f.w;
            s->h = f.h;
            s->hz = hz;
            s->same = 0;
        } else if (++s->same == 4) {
            qemu_log("gwx-86box: %dx%d at %d.%02d Hz\n", f.w, f.h, hz / 100, hz % 100);
        }
    }
}

static void on_timer(void *opaque)
{
    run(opaque);
}

static uint64_t mem_read(void *opaque, hwaddr a, unsigned size)
{
    Win *w = opaque;

    run(box);
    return gwxb_mem_read(w->id, a, size);
}

static void mem_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    Win *w = opaque;

    gwxb_mem_write(w->id, a, v, size);
}

static const MemoryRegionOps mem_ops = {
    .read = mem_read, .write = mem_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

static uint64_t io_read(void *opaque, hwaddr a, unsigned size)
{
    Win *w = opaque;

    run(box);
    return gwxb_io_read(w->base + a, size);
}

static void io_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    Win *w = opaque;

    run(box);
    gwxb_io_write(w->base + a, v, size);
    run(box);
}

static const MemoryRegionOps io_ops = {
    .read = io_read, .write = io_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

static void place(Win *w, int id, MemoryRegion *space, const MemoryRegionOps *ops, uint32_t base, uint64_t size,
                  bool on, const char *what)
{
    if (w->on && (!on || w->base != base || w->size != size)) {
        memory_region_del_subregion(space, &w->mr);
        w->on = false;
    }
    if (!on || w->on) {
        return;
    }
    if (!w->made) {
        w->id = id;
        memory_region_init_io(&w->mr, OBJECT(box), ops, w, what, size);
        w->made = true;
    } else {
        memory_region_set_size(&w->mr, size);
    }
    w->base = base;
    w->size = size;
    memory_region_add_subregion_overlap(space, base, &w->mr, 2);
    w->on = true;
}

static void host_map(int id, uint32_t base, uint32_t size, int on)
{
    assert(id < NMAP);
    place(&box->map[id], id, pci_address_space(&box->dev), &mem_ops, base, size, on, "gwx-86box.mem");
}

static void host_io(int id, uint16_t base, uint32_t size, int on)
{
    assert(id < NIO);
    place(&box->io[id], id, pci_address_space_io(&box->dev), &io_ops, base, size, on, "gwx-86box.io");
}

static void host_irq(int level)
{
    pci_set_irq(&box->dev, level);
}

static void host_dma(uint32_t a, void *buf, uint32_t len, int write)
{
    address_space_rw(&address_space_memory, a, MEMTXATTRS_UNSPECIFIED, buf, len, write);
}

static void host_log(const char *t)
{
    qemu_log("gwx-86box: %s", t);
}

static const struct gwxb_host host = {
    .map = host_map, .io = host_io, .irq = host_irq, .dma = host_dma, .log = host_log,
};

/* the ROM, the interrupt line and the bus master bit are QEMU's */
static uint32_t cfg_read(PCIDevice *d, uint32_t a, int len)
{
    uint32_t v = 0, q = pci_default_read_config(d, a, len);
    int i;

    for (i = 0; i < len; i++) {
        uint32_t r = a + i;

        v |= (uint32_t)(((r & 0xfc) == PCI_ROM_ADDRESS || r == PCI_INTERRUPT_LINE) ? (q >> (i * 8)) & 0xff :
                        (r & ~1u) == PCI_DEVICE_ID && box->id ? (box->id >> (r & 1) * 8) & 0xff :
                        r == PCI_REVISION_ID && box->rev < 256 ? box->rev :
                        r == PCI_CLASS_DEVICE ? 0 :     /* a VGA, also Trident's "XGA": SeaBIOS starts its BIOS */
                        r < 256 ? gwxb_pci_read(r) : 0) << (i * 8);
    }
    return v;
}

static void cfg_write(PCIDevice *d, uint32_t a, uint32_t v, int len)
{
    int i;

    if ((a & 0xfc) == PCI_ROM_ADDRESS || (a & 0xfc) == PCI_COMMAND || a >= PCI_INTERRUPT_LINE) {
        pci_default_write_config(d, a, v, len);
    }
    for (i = 0; i < len; i++) {
        if (((a + i) & 0xfc) != PCI_ROM_ADDRESS && a + i < 256) {
            gwxb_pci_write(a + i, v >> (i * 8));
        }
    }
    run(box);
}

static bool gfx_update(void *opaque)
{
    Gwx86Box *s = opaque;
    DisplaySurface *ds;
    struct gwxb_frame f;
    int y;

    gwxb_get_frame(&f);
    if (!f.count || f.w > 2048 || f.h > 2048) {
        return true;
    }
    ds = qemu_console_surface(s->con);
    if (!ds || surface_width(ds) != f.w || surface_height(ds) != f.h) {
        qemu_console_resize(s->con, f.w, f.h);
        ds = qemu_console_surface(s->con);
    }
    for (y = 0; y < f.h; y++) {
        memcpy((uint8_t *)surface_data(ds) + y * surface_stride(ds), f.line0 + (size_t)y * f.stride, f.w * 4);
    }
    qemu_console_update_full(s->con);
    return true;
}

static void invalidate(void *opaque)
{
    gwxb_redraw();
}

static const GraphicHwOps gfx_ops = { .gfx_update = gfx_update, .invalidate = invalidate };

static void list_one(const char *n, const char *d)
{
    error_printf("%-28s %s\n", n, d);
}

static void gwx_86box_realize(PCIDevice *dev, Error **errp)
{
    Gwx86Box *s = GWX_86BOX(dev);
    int r, i;

    if (box) {
        error_setg(errp, "gwx-86box: one card only");
        return;
    }
    if (!s->card || !strcmp(s->card, "help")) {
        gwxb_list(list_one);
        error_setg(errp, "gwx-86box: card=<name>");
        return;
    }
    box = s;
    s->con = qemu_graphic_console_create(DEVICE(dev), 0, &gfx_ops, s);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, on_timer, s);
    r = gwxb_open(s->card, s->opts, &host);
    if (r) {
        error_setg(errp, r == -1 ? "gwx-86box: no card '%s' (card=help lists them)" : "gwx-86box: %s failed", s->card);
        return;
    }
    for (i = 0; i < 64; i++) {
        if (i < PCI_ROM_ADDRESS || i > PCI_ROM_ADDRESS + 3) {
            dev->config[i] = gwxb_pci_read(i);
        }
    }
    if (s->id) {
        pci_set_word(dev->config + PCI_DEVICE_ID, s->id);
    }
    dev->config[PCI_INTERRUPT_PIN] = 1;
    pci_set_word(dev->config + PCI_COMMAND, 0);
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
}

static void gwx_86box_reset(DeviceState *d)
{
    gwxb_reset();
    pci_set_irq(PCI_DEVICE(d), 0);
}

static const Property props[] = {
    DEFINE_PROP_STRING("card", Gwx86Box, card),
    DEFINE_PROP_STRING("opts", Gwx86Box, opts),
    DEFINE_PROP_UINT32("id", Gwx86Box, id, 0),
    DEFINE_PROP_UINT32("rev", Gwx86Box, rev, 256),
};

static void gwx_86box_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gwx_86box_reset);
    device_class_set_props(dc, props);
    dc->hotpluggable = false;
    dc->desc = "a video adapter of 86Box (GPUWIN)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x5333;
    k->device_id = 0x8811;
    k->romfile = "vgabios-gwstd.bin";
    k->realize = gwx_86box_realize;
    k->config_read = cfg_read;
    k->config_write = cfg_write;
}

static const TypeInfo info = {
    .name = TYPE_GWX_86BOX,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(Gwx86Box),
    .class_init = gwx_86box_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void reg(void)
{
    type_register_static(&info);
}

type_init(reg)
