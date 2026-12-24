/*
 * gwx-card: VIA UniChrome, UniChrome Pro and Chrome9, the graphics inside VIA's
 * chipsets, from Linux viafb: the first display's mode, clock and start, the
 * two-dimensional engine in both of its register layouts, the pointer, DDC on
 * SR26, and the chipset's memory controller ("function 3"), which holds the
 * size of the video memory. The second display is not here.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { CLE, KM, K8, CN, CX, H5, VX };

#define TYPE_VIA_F3 "gwx-via-f3"

/* the memory controller of the same chipset */
static void f3_realize(PCIDevice *d, Error **errp)
{
    pci_config_set_class(d->config, PCI_CLASS_BRIDGE_HOST);
}

static void f3_class(ObjectClass *c, const void *data)
{
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);

    k->realize = f3_realize;
    k->vendor_id = 0x1106;
    k->device_id = 0x3123;
    k->class_id = PCI_CLASS_BRIDGE_HOST;
    DEVICE_CLASS(c)->user_creatable = false;
}

static const TypeInfo f3_info = {
    .name = TYPE_VIA_F3, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PCIDevice), .class_init = f3_class,
    .interfaces = (const InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } },
};
static void f3_type(void) { type_register_static(&f3_info); }
type_init(f3_type)

/* which controller belongs to which adapter, and where it holds the size */
static const struct { uint16_t gpu, f3; uint8_t at; } chipset[] = {
    { 0x3122, 0x3123, 0xe0 }, { 0x7205, 0x3205, 0xe0 }, { 0x3108, 0x3204, 0xa0 }, { 0x3118, 0x3259, 0xa0 },
    { 0x3344, 0x3208, 0xa0 }, { 0x3157, 0x3324, 0xa0 }, { 0x3343, 0x3327, 0xa0 }, { 0x3230, 0x3336, 0xa0 },
    { 0x3371, 0x3364, 0xa0 }, { 0x1122, 0x3353, 0xa0 }, { 0x5122, 0x3409, 0xa0 },
};

static void via_init(GwxCard *s)
{
    int k = s->k->sub, mb = s->vga.vram_size_mb, code = ctz32(mb), i = 0;       /* 8 MB: 3 */
    PCIDevice *f = pci_new(-1, TYPE_VIA_F3);

    gwx_bar_ram(s, 0, (uint64_t)mb * MiB, true);
    gwx_bar_mmio(s, 1, 16 * MiB);
    s->regs = 1024;
    s->reg = g_new0(uint32_t, s->regs);
    pci_realize_and_unref(f, pci_get_bus(&s->dev), &error_fatal);
    while (chipset[i].gpu != s->k->device) {
        i++;
    }
    pci_config_set_device_id(f->config, chipset[i].f3);
    pci_set_long(f->config + chipset[i].at, (k == CX || k == VX || k == H5 || s->k->device == 0x3343 ? code - 2 : code) << 12);
}

static void via_reset(GwxCard *s)
{
    memset(s->reg, 0, s->regs * 4);
    memset(s->v, 0, sizeof(s->v));
    s->qn = 0;
    s->scl = s->sda = true;
}

static bool via_locked(GwxCard *s) { return !(s->sr[0x10] & 1); }

static bool via_out(GwxCard *s, uint32_t port, uint8_t v)
{
    if (port == 0x3c5 && s->si > 0x10 && via_locked(s)) {
        GWXERR("via: SR%02X written while locked\n", s->si);
        return true;
    }
    return false;
}

static bool via_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    if (port != 0x3c5) {
        return false;
    }
    switch (s->si) {
    case 0x26:
        *v = (s->sr[0x26] & ~0x0c) | (s->scl ? 8 : 0) | (s->sda ? 4 : 0);
        return true;
    case 0x25: case 0x2c: case 0x31: case 0x3d:     /* nothing on these lines: what the chip drives */
        *v = (s->sr[s->si] & ~0x0c) | (s->sr[s->si] & 0x20 ? 8 : 0) | (s->sr[s->si] & 0x10 ? 4 : 0);
        return true;
    }
    return false;
}

static void via_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set == 'S' && i == 0x26 && (s->sr[i] & 1)) {
        gwx_ddc(s, s->sr[i] & 0x20, s->sr[i] & 0x10);
    }
    if (set == 'C' && i == 0x4f && s->k->sub != CLE) {
        CRX(i) = old;
    }
}

/* both layouts of the engine's registers, as the older one has them */
typedef struct ViaCmd { uint32_t src, dst, dim, fg, bg, pat, sbase, dbase, pitch; } ViaCmd;

static ViaCmd via_regs(GwxCard *s)
{
    uint32_t *r = s->reg;

    if (s->k->sub == VX) {
        return (ViaCmd){ r[6], r[4], r[3], r[0x13], r[0x14], r[0x16], r[7], r[5], r[2] };
    }
    return (ViaCmd){ r[2], r[3], r[4], r[6], r[7], r[6], r[12], r[13], r[14] };
}

static GwxBlt via_blt(GwxCard *s, const ViaCmd *c, uint32_t cmd)
{
    static const int by[4] = { 1, 2, 4, 4 };
    GwxBlt b = {
        .bypp = by[s->reg[1] >> 8 & 3], .dpitch = (c->pitch >> 16 & 0x7ff) * 8, .spitch = (c->pitch & 0x7ff) * 8,
        .w = (c->dim & 0xfff) + 1, .h = (c->dim >> 16 & 0xfff) + 1, .rop = cmd >> 24,
        .fg = cmd & 0x2000 ? c->pat : c->fg, .bg = c->bg, .cx1 = -1, .src = -1,
        .left = cmd & 0x8000, .up = cmd & 0x4000,
    };
    int dx = c->dst & 0xfff, dy = c->dst >> 16 & 0xfff;

    if (b.left) { dx -= b.w - 1; }
    if (b.up) { dy -= b.h - 1; }
    b.x = dx; b.y = dy;
    b.dst = (int64_t)(c->dbase & 0x3ffffff) * 8 + (int64_t)dy * b.dpitch + dx * b.bypp;
    return b;
}

static void via_fire(GwxCard *s, uint32_t cmd)
{
    ViaCmd c = via_regs(s);
    GwxBlt b = via_blt(s, &c, cmd);

    if (!(cmd & 15) && !(cmd & 0x100)) {
        return;                                 /* no operation */
    }
    if ((cmd & 0x000c16b8) || ((cmd & 15) > 1 && !(cmd & 0x100))) {
        GWXERR("via: command %08x is not in the model\n", cmd);
        return;
    }
    if (cmd & 0x40) {                           /* from the processor */
        s->v[0] = cmd;
        s->v[1] = 0;                            /* bits or bytes taken */
        return;
    }
    if (((b.rop >> 2) ^ b.rop) & 0x33) {
        int sx = c.src & 0x7fff, sy = c.src >> 16 & 0xfff;

        if (b.left) { sx -= b.w - 1; }
        if (b.up) { sy -= b.h - 1; }
        b.src = (int64_t)(c.sbase & 0x3ffffff) * 8 + (int64_t)sy * b.spitch + sx * b.bypp;
    }
    gwx_blt(s, &b);
}

/* a word of the picture that the processor sends */
static void via_data(GwxCard *s, uint32_t v)
{
    uint32_t cmd = s->v[0];
    ViaCmd c = via_regs(s);
    GwxBlt b;
    int i;

    if (!(cmd & 0x40)) {
        return;                                 /* what is too much goes nowhere */
    }
    b = via_blt(s, &c, cmd);
    for (i = 0; i < 32 && (s->v[0] & 0x40); ) {
        int x, y;

        if (cmd & 0x100) {                      /* packed bits, the first in bit 7 of the first byte */
            x = s->v[1] % b.w; y = s->v[1] / b.w;
            if (y < b.h) {
                uint32_t p = v >> ((i & ~7) + 7 - (i & 7)) & 1 ? b.fg : b.bg;
                int64_t at = b.dst + (int64_t)y * b.dpitch + x * b.bypp;

                if (at >= 0 && at + b.bypp <= s->vga.vram_size) {
                    stn_le_p(s->vga.vram_ptr + at, b.bypp, p);
                    memory_region_set_dirty(&s->vga.vram, at, b.bypp);
                }
            }
            i++;
            if (++s->v[1] >= (uint32_t)b.w * b.h) { s->v[0] = 0; }
        } else {
            uint32_t line = b.w * b.bypp;
            int64_t at = b.dst + (int64_t)(s->v[1] / line) * b.dpitch + s->v[1] % line;

            if (at >= 0 && at < s->vga.vram_size) {
                s->vga.vram_ptr[at] = v >> i;
                memory_region_set_dirty(&s->vga.vram, at, 1);
            }
            i += 8;
            if (++s->v[1] >= line * b.h) { s->v[0] = 0; }
        }
    }
}

static uint64_t via_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    if (a >= 0x83b0 && a < 0x83e0) {
        return gwx_ports_read(s, a - 0x8000, size);
    }
    if ((a & ~3) == 0x400) {                    /* idle, the virtual queue empty */
        return (s->k->sub >= H5 ? 0 : 0x00020000) >> (a & 3) * 8;
    }
    return a < 0x1000 ? s->reg[a / 4] >> (a & 3) * 8 : 0;
}

static void via_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    if (a >= 0x83b0 && a < 0x83e0) {
        gwx_ports_write(s, a - 0x8000, v, size);
    } else if (a >= 0x200000 && a < 0x210000) {
        via_data(s, v);
    } else if (a < 0x1000) {
        int sh = (a & 3) * 8;
        uint32_t mask = size == 4 ? 0xffffffff : ((1u << size * 8) - 1) << sh;

        s->reg[a / 4] = (s->reg[a / 4] & ~mask) | ((uint32_t)v << sh & mask);
        if (a == 0) {
            via_fire(s, s->reg[0]);
        }
    }
}

static bool via_decode(GwxCard *s, GwxMode *m)
{
    int c = s->sr[0x15] & 0x1c, o = CRX(0x35), a = s->sr[0x44], b = s->sr[0x45], d = s->sr[0x46], mul, div, sh;

    if (!(s->sr[0x15] & 2)) {
        return false;
    }
    m->bpp = c == 0 ? 8 : c == 4 ? 15 : c == 0x14 ? 16 : c == 0x0c ? 32 : 0;
    if (!m->bpp) {
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = ((CRX(0) | (CRX(0x36) & 8) << 5) + 5) * 8;
    m->h = (gwx_vdisp(s) | (o & 4) << 8) + 1;
    m->vtot = (gwx_vtotal(s) | (o & 1) << 10) + 2;
    m->pitch = (CRX(0x13) | (o & 0xe0) << 3) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | CRX(0x34) << 16 | (CRX(0x48) & 0x1f) << 24) * 2;
    if (s->k->sub <= KM) {
        mul = s->sr[0x47]; div = d & 0x3f; sh = d >> 6;
    } else if (s->k->device == 0x5122) {
        mul = a | (b & 3) << 8; div = d; sh = b >> 2 & 7;
    } else {
        mul = (a | (b & 3) << 8) + 2; div = d + 2; sh = b >> 2 & 7;
    }
    m->khz = div ? (uint64_t)14318 * mul / div >> sh : 0;
    m->off = (s->vga.sr[1] & 0x20) || !(CRX(0x17) & 0x80) || (CRX(0x36) & 0x30);
    m->dac8 = s->sr[0x15] & 0x80;
    return true;
}

static void via_cursor(GwxCard *s, const GwxMode *m, uint32_t *line, int y)
{
    uint32_t mode = s->reg[0x2d0 / 4], pos = s->reg[0x2d4 / 4], org = s->reg[0x2d8 / 4];
    uint32_t bg = s->reg[0x2dc / 4], fg = s->reg[0x2e0 / 4], a = mode & 0x1fffff00;
    int size = mode & 2 ? 32 : 64, n = size / 8, x;
    int row = y - (int16_t)pos + (org & 0x3f), px = (int16_t)(pos >> 16) - (int)(org >> 16 & 0x3f);
    const uint8_t *p;

    if (!(mode & 1) || (mode & 0x80000000) || row < 0 || row >= size || a + 2 * n * size > s->vga.vram_size) {
        return;
    }
    if (s->k->sub == CX || s->k->sub == VX) {   /* 10 bits a colour */
        fg = (fg >> 22 & 0xff) << 16 | (fg >> 12 & 0xff) << 8 | (fg >> 2 & 0xff);
        bg = (bg >> 22 & 0xff) << 16 | (bg >> 12 & 0xff) << 8 | (bg >> 2 & 0xff);
    }
    p = s->vga.vram_ptr + a + row * 2 * n;
    for (x = 0; x < size; x++) {
        gwx_curpix(line, m, px + x, p[n + x / 8] >> (7 - x % 8) & 1, p[x / 8] >> (7 - x % 8) & 1, bg, fg);
    }
}

static const GwxFamily via = {
    .init = via_init, .reset = via_reset, .decode = via_decode, .cursor = via_cursor, .in = via_in, .out = via_out,
    .wrote = via_wrote, .mread = via_mread, .mwrite = via_mwrite,
};

static const GwxKind kinds[] = {
    { "cle266", "VIA CLE266 UniChrome", 0x1106, 0x3122, 0, CLE, 32, &via },
    { "km400", "VIA KM400 UniChrome", 0x1106, 0x7205, 0, KM, 32, &via },
    { "k8m800", "VIA K8M800 UniChrome Pro", 0x1106, 0x3108, 0, K8, 64, &via },
    { "pm800", "VIA PM800 UniChrome Pro", 0x1106, 0x3118, 0, K8, 64, &via },
    { "cn700", "VIA CN700 UniChrome Pro", 0x1106, 0x3344, 0, CN, 64, &via },
    { "cx700", "VIA CX700 UniChrome Pro II", 0x1106, 0x3157, 0, CX, 64, &via },
    { "p4m890", "VIA P4M890 UniChrome Pro", 0x1106, 0x3343, 0, CN, 64, &via },
    { "k8m890", "VIA K8M890 Chrome9", 0x1106, 0x3230, 0, H5, 64, &via },
    { "p4m900", "VIA P4M900 Chrome9 HC", 0x1106, 0x3371, 0, H5, 64, &via },
    { "vx800", "VIA VX800 Chrome9 HC3", 0x1106, 0x1122, 0, VX, 64, &via },
    { "vx855", "VIA VX855 Chrome9 HCM", 0x1106, 0x5122, 0, VX, 64, &via },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
