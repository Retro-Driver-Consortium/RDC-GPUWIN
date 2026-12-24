/*
 * QEMU model of VirtualBox's graphics adapter (VBoxVGA with HGSMI) for GPUWIN.
 *
 * Written from the interface Linux vboxvideo uses (drivers/gpu/drm/vboxvideo:
 * vboxvideo.h, vboxvideo_vbe.h, hgsmi_*.h): a VGA with the VBE extensions'
 * ports, the identities HGSMI and ANYX behind them, and the host-guest
 * messages through ports 3B0h and 3D0h with buffers at the end of the video
 * memory. The checks VirtualBox makes (buffer place, checksum, sizes) are made
 * here too and logged as guest errors.
 *
 * Properties: vgamem_mb, screens (1 to 4), cursor (the host draws a pointer at
 * the guest's position: VBOX_VBVA_CURSOR_CAPABILITY_HARDWARE; on).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"

#define TYPE_GWX_VBOX "gwx-vbox"
OBJECT_DECLARE_SIMPLE_TYPE(GwxVBox, GWX_VBOX)

#define MAX_HEADS 4
#define BUF_SIZE 65536u
#define F_IRQ 0x02
#define F_HOTPLUG 0x20
#define ERR(...) qemu_log_mask(LOG_GUEST_ERROR, "gwx-vbox: " __VA_ARGS__)

typedef struct Head {
    struct GwxVBox *s;
    QemuConsole *con;
    uint32_t view, view_size;       /* INFO_VIEW */
    uint32_t start, pitch, w, h;    /* INFO_SCREEN */
    uint16_t bpp, flags;
    bool set, vbva;
    uint32_t vbva_ofs;
    uint32_t hint_w, hint_h;
    unsigned records;
} Head;

struct GwxVBox {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion vbe, host, guest;
    uint32_t screens;
    bool cursor;
    uint16_t index, id;
    uint32_t flags_loc;
    Head head[MAX_HEADS];
    /* pointer */
    bool cur_on, cur_pos, cur_alpha;
    int cur_x, cur_y;
    uint32_t cur_w, cur_h, hot_x, hot_y;
    uint8_t cur_and[64 / 8 * 64];
    uint32_t cur_xor[64 * 64];
    uint32_t caps;
};

static uint32_t rd(GwxVBox *s, uint32_t o)
{
    return ldl_le_p(s->vga.vram_ptr + o);
}

static void wr(GwxVBox *s, uint32_t o, uint32_t v)
{
    stl_le_p(s->vga.vram_ptr + o, v);
    memory_region_set_dirty(&s->vga.vram, o, 4);
}

static uint32_t hash(uint32_t h, const uint8_t *p, int n)
{
    while (n--) {
        h += *p++;
        h += h << 10;
        h ^= h >> 6;
    }
    return h;
}

static void set_flags(GwxVBox *s, uint32_t f)
{
    if (s->flags_loc) {
        wr(s, s->flags_loc, rd(s, s->flags_loc) | f | F_IRQ);
        pci_set_irq(&s->dev, 1);
    }
}

/* the records the guest has put into a screen's update buffer */
static void vbva_run(GwxVBox *s, Head *h)
{
    uint32_t b = h->vbva_ofs, first, fre, data, len;

    if (!h->vbva) {
        return;
    }
    first = rd(s, b + 16 + 64 * 4) % 64;
    fre = rd(s, b + 20 + 64 * 4) % 64;
    len = rd(s, b + 28 + 64 * 4);
    data = rd(s, b + 8);
    if (!len || len > BUF_SIZE) {
        ERR("VBVA data length %u\n", len);
        return;
    }
    while (first != fre) {
        uint32_t r = rd(s, b + 16 + first * 4), n = r & 0x7fffffff;

        if (r & 0x80000000u) {
            break;
        }
        if (n < 8) {
            ERR("VBVA record of %u bytes\n", n);
        }
        data = (data + n) % len;
        first = (first + 1) % 64;
        h->records++;
    }
    wr(s, b + 8, data);
    wr(s, b + 16 + 64 * 4, first);
}

static void msg_vbva(GwxVBox *s, uint16_t info, uint32_t o, uint32_t n)
{
    uint8_t *p = s->vga.vram_ptr + o;
    uint32_t i, v;
    Head *h;

    switch (info) {
    case 1:                                                 /* QUERY_CONF32 */
        v = rd(s, o);
        switch (v) {
        case 0: v = s->screens; break;
        case 1: v = 0; break;
        case 2: case 3: v = 0; break;                       /* VINF_SUCCESS: there */
        case 4: v = s->cursor ? 2 : 0; break;
        case 5: v = 0x0d; break;                            /* ACTIVE, BLANK, BLANK2 */
        case 6: v = BUF_SIZE; break;
        case 0xffffffff: v = 0xffffffff; break;
        default: ERR("configuration value %u\n", v); return;
        }
        wr(s, o + 4, v);
        break;
    case 3:                                                 /* INFO_VIEW */
        for (; n >= 16; n -= 16, o += 16) {
            if (rd(s, o) >= s->screens) {
                ERR("view %u\n", rd(s, o));
                return;
            }
            h = &s->head[rd(s, o)];
            h->view = rd(s, o + 4);
            h->view_size = rd(s, o + 8);
            if ((uint64_t)h->view + h->view_size > s->vga.vram_size) {
                ERR("view %x+%x\n", h->view, h->view_size);
                h->view_size = 0;
            }
        }
        break;
    case 5:                                                 /* FLUSH */
        for (i = 0; i < s->screens; i++) {
            vbva_run(s, &s->head[i]);
        }
        break;
    case 6:                                                 /* INFO_SCREEN */
        if (rd(s, o) >= s->screens) {
            ERR("screen %u\n", rd(s, o));
            return;
        }
        h = &s->head[rd(s, o)];
        h->start = rd(s, o + 12);
        h->pitch = rd(s, o + 16);
        h->w = rd(s, o + 20);
        h->h = rd(s, o + 24);
        h->bpp = lduw_le_p(p + 28);
        h->flags = lduw_le_p(p + 30);
        if (h->w > 16384 || h->h > 16384 ||
            (!(h->flags & 6) && (uint64_t)h->start + (uint64_t)h->pitch * h->h > h->view_size)) {
            ERR("screen %ux%u pitch %u at %x does not fit its view\n", h->w, h->h, h->pitch, h->start);
            h->set = false;
            return;
        }
        qemu_log("gwx-vbox: screen %u %ux%u-%u pitch %u at %x+%x flags %x\n", rd(s, o), h->w, h->h, h->bpp,
                 h->pitch, h->view, h->start, h->flags);
        h->set = true;
        break;
    case 7:                                                 /* ENABLE */
        v = rd(s, o);
        i = (v & 4) ? rd(s, o + 12) : 0;
        if (i >= s->screens) {
            ERR("update buffer of screen %u\n", i);
            return;
        }
        h = &s->head[i];
        if (v & 1) {
            h->vbva_ofs = rd(s, o + 4) + ((v & 8) ? 0 : h->view);
            if ((uint64_t)h->vbva_ofs + BUF_SIZE > s->vga.vram_size) {
                ERR("update buffer at %x\n", h->vbva_ofs);
                wr(s, o + 8, -2);
                return;
            }
            h->vbva = true;
            wr(s, h->vbva_ofs, 1);                          /* VBVA_F_MODE_ENABLED */
        } else if (h->vbva) {
            wr(s, h->vbva_ofs, 0);
            h->vbva = false;
        }
        wr(s, o + 8, 0);
        break;
    case 8:                                                 /* MOUSE_POINTER_SHAPE */
        v = rd(s, o + 4);
        if (v & 4) {
            uint32_t w = rd(s, o + 16), hh = rd(s, o + 20), al = ((w + 7) / 8 * hh + 3) & ~3u, y;

            if (!w || !hh || w > 64 || hh > 64 || 24 + al + w * hh * 4 > n) {
                ERR("pointer %ux%u in %u bytes\n", w, hh, n);
                wr(s, o, -2);
                return;
            }
            s->hot_x = rd(s, o + 8);
            s->hot_y = rd(s, o + 12);
            s->cur_w = w;
            s->cur_h = hh;
            s->cur_alpha = v & 2;
            memset(s->cur_and, 0xff, sizeof(s->cur_and));
            for (y = 0; y < hh; y++) {
                memcpy(s->cur_and + y * 8, p + 24 + y * ((w + 7) / 8), (w + 7) / 8);
                for (i = 0; i < w; i++) {
                    s->cur_xor[y * 64 + i] = ldl_le_p(p + 24 + al + (y * w + i) * 4);
                }
            }
        }
        s->cur_on = v & 1;
        wr(s, o, 0);
        break;
    case 12:                                                /* INFO_CAPS */
        s->caps = rd(s, o + 4);
        wr(s, o, 0);
        break;
    case 19:                                                /* QUERY_MODE_HINTS */
        if (lduw_le_p(p + 2) != 32 || 8 + lduw_le_p(p) * 32 > n) {
            ERR("mode hints\n");
            return;
        }
        for (i = 0; i < lduw_le_p(p); i++) {
            uint32_t q = o + 8 + i * 32;

            h = i < s->screens ? &s->head[i] : NULL;
            wr(s, q, 0x0801add9);
            wr(s, q + 4, h && h->hint_w ? h->hint_w : 0xffffffff);
            wr(s, q + 8, h && h->hint_w ? h->hint_h : 0xffffffff);
            wr(s, q + 12, 32);
            wr(s, q + 16, i);
            wr(s, q + 20, 0xffffffff);
            wr(s, q + 24, 0xffffffff);
            wr(s, q + 28, h != NULL);
            if (h && !h->hint_w) {              /* (the size of VirtualBox's window) */
                wr(s, q + 4, 1024);
                wr(s, q + 8, 768);
            }
        }
        wr(s, o + 4, 0);
        break;
    case 20:                                                /* REPORT_INPUT_MAPPING */
        break;
    case 21:                                                /* CURSOR_POSITION */
        s->cur_pos = rd(s, o);
        s->cur_x = (int32_t)rd(s, o + 4);
        s->cur_y = (int32_t)rd(s, o + 8);
        wr(s, o + 4, 0);
        wr(s, o + 8, 0);
        break;
    default:
        ERR("message %u\n", info);
    }
}

static void guest_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    GwxVBox *s = opaque;
    uint32_t o = v, n, c;
    uint8_t *p, le[4];

    if (o >= s->vga.vram_size - 24) {
        ERR("buffer at %x\n", o);
        return;
    }
    p = s->vga.vram_ptr + o;
    n = ldl_le_p(p);
    if (n > s->vga.vram_size - 24 - o) {
        ERR("buffer of %u bytes at %x\n", n, o);
        return;
    }
    stl_le_p(le, o);
    c = hash(hash(hash(0, le, 4), p, 16), p + 16 + n, 4);
    c += c << 3;
    c ^= c >> 11;
    c += c << 15;
    if (c != ldl_le_p(p + 16 + n + 4)) {
        ERR("checksum %08x, buffer has %08x\n", c, ldl_le_p(p + 16 + n + 4));
        return;
    }
    if (p[5] == 2) {
        msg_vbva(s, lduw_le_p(p + 6), o + 16, n);
    } else if (p[5] == 1 && lduw_le_p(p + 6) == 0) {        /* HOST_FLAGS_LOCATION */
        s->flags_loc = rd(s, o + 16) < s->vga.vram_size - 16 ? rd(s, o + 16) : 0;
    } else {
        ERR("channel %u, message %u\n", p[5], lduw_le_p(p + 6));
    }
}

static uint64_t guest_read(void *opaque, hwaddr a, unsigned size)
{
    return 0;
}

/* host commands: none; writing ends the interrupt */
static uint64_t host_read(void *opaque, hwaddr a, unsigned size)
{
    return 0xffffffff;
}

static void host_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    GwxVBox *s = opaque;

    if (s->flags_loc) {
        wr(s, s->flags_loc, rd(s, s->flags_loc) & ~(F_IRQ | F_HOTPLUG));
    }
    pci_set_irq(&s->dev, 0);
}

static const MemoryRegionOps guest_ops = {
    .read = guest_read, .write = guest_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 }, .impl = { .min_access_size = 4, .max_access_size = 4 },
};
static const MemoryRegionOps host_ops = {
    .read = host_read, .write = host_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 }, .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* 1CEh index, 1CFh data; a dword read of the data port is the memory's size */
static uint64_t vbe_read(void *opaque, hwaddr a, unsigned size)
{
    GwxVBox *s = opaque;

    if (a == 0) {
        return s->index;
    }
    if (a == 1 && size == 4) {
        return s->vga.vram_size;
    }
    if (s->index == 0) {
        return s->id;
    }
    return vbe_ioport_read_data(&s->vga, 0);
}

static void vbe_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    GwxVBox *s = opaque;

    if (a == 0) {
        s->index = v;
        vbe_ioport_write_index(&s->vga, 0, v);
        return;
    }
    if (s->index == 0) {
        if ((v >= 0xb0c0 && v <= 0xb0c4) || (v >= 0xbe00 && v <= 0xbe02)) {
            s->id = v;
        }
        if (v < 0xbe00) {
            vbe_ioport_write_data(&s->vga, 0, v);
        }
        return;
    }
    if (s->index == 4 && !(v & 1)) {
        s->head[0].set = false;                             /* VGA again */
    }
    vbe_ioport_write_data(&s->vga, 0, v);
}

static const MemoryRegionOps vbe_ops = {
    .read = vbe_read, .write = vbe_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

static bool head_update(void *opaque)
{
    Head *h = opaque;
    GwxVBox *s = h->s;
    DisplaySurface *ds;
    uint32_t x, y;

    vbva_run(s, h);
    if (!h->set || !h->vbva) {
        if (h == s->head) {
            return s->vga.hw_ops->gfx_update(&s->vga);
        }
        return true;
    }
    ds = qemu_console_surface(h->con);
    if (!ds || surface_width(ds) != h->w || surface_height(ds) != h->h) {
        qemu_console_resize(h->con, h->w, h->h);
        ds = qemu_console_surface(h->con);
    }
    for (y = 0; y < h->h; y++) {
        uint8_t *d = (uint8_t *)surface_data(ds) + y * surface_stride(ds);

        if ((h->flags & 6) || h->bpp != 32) {
            memset(d, 0, h->w * 4);
        } else {
            memcpy(d, s->vga.vram_ptr + h->view + h->start + y * h->pitch, h->w * 4);
        }
    }
    if (h == s->head && s->cur_on && s->cur_pos && s->cursor) {
        for (y = 0; y < s->cur_h; y++) {
            for (x = 0; x < s->cur_w; x++) {
                int px = s->cur_x + x, py = s->cur_y + y;
                uint32_t *d, c = s->cur_xor[y * 64 + x];

                if (px < 0 || py < 0 || px >= h->w || py >= h->h) {
                    continue;
                }
                d = (uint32_t *)((uint8_t *)surface_data(ds) + py * surface_stride(ds)) + px;
                if (s->cur_alpha) {
                    if (c >> 31) {
                        *d = c & 0xffffff;
                    }
                } else {
                    *d = (((s->cur_and[y * 8 + x / 8] & (0x80 >> (x & 7))) ? *d : 0) ^ c) & 0xffffff;
                }
            }
        }
    }
    qemu_console_update_full(h->con);
    return true;
}

static void head_invalidate(void *opaque)
{
    Head *h = opaque;

    if (h == h->s->head && h->s->vga.hw_ops->invalidate) {
        h->s->vga.hw_ops->invalidate(&h->s->vga);
    }
}

/* VirtualBox's window resized: a new size for the guest to take */
static void head_ui_info(void *opaque, uint32_t idx, QemuUIInfo *info)
{
    Head *h = opaque;

    if (info->width && info->height && (info->width != h->hint_w || info->height != h->hint_h)) {
        h->hint_w = info->width & ~7;
        h->hint_h = info->height;
        if (h->s->caps & 4) {                               /* VBVACAPS_VIDEO_MODE_HINTS */
            set_flags(h->s, F_HOTPLUG);
        }
    }
}

static const GraphicHwOps head_ops = {
    .gfx_update = head_update,
    .invalidate = head_invalidate,
    .ui_info = head_ui_info,
};

static void gwx_vbox_reset(DeviceState *d)
{
    GwxVBox *s = GWX_VBOX(d);
    int i;

    vga_common_reset(&s->vga);
    for (i = 0; i < MAX_HEADS; i++) {
        s->head[i].set = s->head[i].vbva = false;
    }
    s->flags_loc = 0;
    s->cur_on = s->cur_pos = false;
    s->id = 0xbe00;
    s->caps = 0;
    pci_set_irq(&s->dev, 0);
}

static void gwx_vbox_realize(PCIDevice *dev, Error **errp)
{
    GwxVBox *s = GWX_VBOX(dev);
    MemoryRegion *io = pci_address_space_io(dev);
    int i;

    if (s->screens < 1 || s->screens > MAX_HEADS) {
        error_setg(errp, "gwx-vbox: screens is 1 to %d", MAX_HEADS);
        return;
    }
    if (!vga_common_init(&s->vga, OBJECT(dev), errp)) {
        return;
    }
    vga_init(&s->vga, OBJECT(dev), pci_address_space(dev), io, true);
    for (i = 0; i < s->screens; i++) {
        s->head[i].s = s;
        s->head[i].con = qemu_graphic_console_create(DEVICE(dev), i, &head_ops, &s->head[i]);
    }
    s->vga.con = s->head[0].con;
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->vga.vram);
    memory_region_init_io(&s->vbe, OBJECT(dev), &vbe_ops, s, "gwx-vbox.vbe", 5);
    memory_region_add_subregion_overlap(io, 0x1ce, &s->vbe, 2);
    memory_region_init_io(&s->host, OBJECT(dev), &host_ops, s, "gwx-vbox.host", 4);
    memory_region_add_subregion_overlap(io, 0x3b0, &s->host, 2);
    memory_region_init_io(&s->guest, OBJECT(dev), &guest_ops, s, "gwx-vbox.guest", 4);
    memory_region_add_subregion_overlap(io, 0x3d0, &s->guest, 2);
    dev->config[PCI_INTERRUPT_PIN] = 1;
}

static void gwx_vbox_exit(PCIDevice *dev)
{
    GwxVBox *s = GWX_VBOX(dev);
    int i;

    for (i = 0; i < s->screens; i++) {
        qemu_graphic_console_close(s->head[i].con);
    }
}

static const Property gwx_vbox_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GwxVBox, vga.vram_size_mb, 32),
    DEFINE_PROP_UINT32("screens", GwxVBox, screens, 1),
    DEFINE_PROP_BOOL("cursor", GwxVBox, cursor, true),
};

static void gwx_vbox_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gwx_vbox_reset);
    device_class_set_props(dc, gwx_vbox_properties);
    dc->hotpluggable = false;
    dc->desc = "VirtualBox Graphics Adapter (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x80ee;
    k->device_id = 0xbeef;
    k->romfile = "vgabios-stdvga.bin";
    k->realize = gwx_vbox_realize;
    k->exit = gwx_vbox_exit;
}

static const TypeInfo gwx_vbox_info = {
    .name = TYPE_GWX_VBOX,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GwxVBox),
    .class_init = gwx_vbox_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gwx_vbox_register(void)
{
    type_register_static(&gwx_vbox_info);
}

type_init(gwx_vbox_register)
