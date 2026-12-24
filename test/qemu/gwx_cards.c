/*
 * QEMU models of the older makers' PCI graphics adapters for GPUWIN: the card
 * all families of gwx_c_*.c share (see gwx_cards.h).
 *
 *   -device gwx-card,card=savage4        (card=help lists them)
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

static const GwxKind *all_kinds[16];
static int all_n[16];

void gwx_kinds(const GwxKind *k, int n)
{
    int i = 0;

    while (all_kinds[i]) {
        i++;
    }
    all_kinds[i] = k;
    all_n[i] = n;
}

static const GwxKind *find_kind(const char *name, Error **errp)
{
    int i, j;

    for (i = 0; i < 16 && all_kinds[i]; i++) {
        for (j = 0; j < all_n[i]; j++) {
            if (name && !strcmp(name, all_kinds[i][j].name)) {
                return &all_kinds[i][j];
            }
        }
    }
    if (name && !strcmp(name, "help")) {
        for (i = 0; i < 16 && all_kinds[i]; i++) {
            for (j = 0; j < all_n[i]; j++) {
                const GwxKind *k = &all_kinds[i][j];

                printf("%-14s %04x:%04x  %d MB  %s\n", k->name, k->vendor, k->device, k->mb, k->text);
            }
        }
        exit(0);
    }
    error_setg(errp, "gwx-card: no card '%s' (card=help lists them)", name ? name : "");
    return NULL;
}

/* ---- VGA ports ------------------------------------------------------------ */

int gwx_vdisp(GwxCard *s)
{
    return CRX(0x12) | (CRX(7) & 2) << 7 | (CRX(7) & 0x40) << 3;
}

int gwx_vtotal(GwxCard *s)
{
    return CRX(6) | (CRX(7) & 1) << 8 | (CRX(7) & 0x20) << 4;
}

static int64_t frame_ns(GwxCard *s)
{
    int64_t ns = s->ext && s->m.khz ? (int64_t)s->m.htot * s->m.vtot * 1000000 / s->m.khz : 0;

    return ns ? MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000) : NANOSECONDS_PER_SECOND / 60;
}

int gwx_scanline(GwxCard *s)
{
    int64_t f = frame_ns(s), t = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->t0) % f;

    return t * (s->ext && s->m.vtot ? s->m.vtot : 525) / f;
}

bool gwx_vblank(GwxCard *s)
{
    return gwx_scanline(s) >= (s->ext ? s->m.h : 480);
}

static void redecode(GwxCard *s)
{
    GwxMode m = { 0 };
    bool e = s->k->fam->decode(s, &m);

    if (e && (m.w < 64 || m.h < 64 || m.w > 8192 || m.h > 8192)) {
        e = false;
    }
    if (e != s->ext) {
        s->vga.graphic_mode = -1;
        if (e) {
            vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
            vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
        }
    }
    s->ext = e;
    if (memcmp(&s->m, &m, sizeof(m)) && getenv("GWX_TRACE")) {
        GWXERR("ext %d %dx%d-%d start %x pitch %d htot %d vtot %d khz %d off %d lut %d dac8 %d dbl %d SR1 %02x CR17 %02x\n", e, m.w, m.h,
                m.bpp, m.start, m.pitch, m.htot, m.vtot, m.khz, m.off, m.lut, m.dac8, m.dbl, s->vga.sr[1], s->vga.cr[0x17]);
    }
    s->m = m;
}

uint8_t gwx_port_in(GwxCard *s, uint32_t port)
{
    uint8_t v;

    if (s->k->fam->in && s->k->fam->in(s, port, &v)) {
        return v;
    }
    switch (port) {
    case 0x3c3: return s->r3c3;
    case 0x3c4: return s->si;
    case 0x3c5: return SRX(s->si);
    case 0x3ce: return s->gi;
    case 0x3cf: return GRX(s->gi);
    case 0x3da:
        v = vga_ioport_read(&s->vga, port);
        if (s->ext) {
            v = (v & ~9) | (gwx_vblank(s) ? 9 : 0);
        }
        return v;
    }
    return vga_ioport_read(&s->vga, port);
}

void gwx_port_out(GwxCard *s, uint32_t port, uint8_t v)
{
    const GwxFamily *f = s->k->fam;
    uint8_t old, i;

    if (f->out && f->out(s, port, v)) {
        return;
    }
    switch (port) {
    case 0x3c3: s->r3c3 = v; return;
    case 0x3c4: s->si = v; return;
    case 0x3ce: s->gi = v; return;
    case 0x3c5:
        i = s->si; old = SRX(i);
        if (i < 8) {
            s->vga.sr_index = i;
            vga_ioport_write(&s->vga, port, v);
        } else {
            s->sr[i] = v;
        }
        if (f->wrote) { f->wrote(s, 'S', i, old); }
        return;
    case 0x3cf:
        i = s->gi; old = GRX(i);
        if (i < 9) {
            s->vga.gr_index = i;
            vga_ioport_write(&s->vga, port, v);
        } else {
            s->gr[i] = v;
        }
        if (f->wrote) { f->wrote(s, 'G', i, old); }
        return;
    case 0x3d5:
        i = s->vga.cr_index; old = s->vga.cr[i];
        vga_ioport_write(&s->vga, port, v);
        if (f->wrote) { f->wrote(s, 'C', i, old); }
        return;
    }
    vga_ioport_write(&s->vga, port, v);
}

uint64_t gwx_ports_read(GwxCard *s, uint32_t a, unsigned size)
{
    uint64_t v = 0;
    unsigned i;

    for (i = 0; i < size; i++) {
        if (a + i >= 0x3b0 && a + i < 0x3e0) {
            v |= (uint64_t)gwx_port_in(s, a + i) << (i * 8);
        }
    }
    return v;
}

void gwx_ports_write(GwxCard *s, uint32_t a, uint64_t v, unsigned size)
{
    unsigned i;

    for (i = 0; i < size; i++) {
        if (a + i >= 0x3b0 && a + i < 0x3e0) {
            gwx_port_out(s, a + i, v >> (i * 8));
        }
    }
}

static uint64_t ports_read(void *o, hwaddr a, unsigned size) { return ((GwxCard *)o)->nolegacy ? 0xff : gwx_port_in(o, 0x3b0 + a); }
static void ports_write(void *o, hwaddr a, uint64_t v, unsigned size) { if (!((GwxCard *)o)->nolegacy) { gwx_port_out(o, 0x3b0 + a, v); } }

static const MemoryRegionOps ports_ops = {
    .read = ports_read, .write = ports_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};

/* ---- BARs ------------------------------------------------------------------ */

static uint64_t bar_read(void *o, hwaddr a, unsigned size)
{
    struct GwxBar *b = o;

    return b->s->k->fam->mread(b->s, b->n, a, size);
}

static void bar_write(void *o, hwaddr a, uint64_t v, unsigned size)
{
    struct GwxBar *b = o;

    b->s->k->fam->mwrite(b->s, b->n, a, v, size);
}

static const MemoryRegionOps bar_ops = {
    .read = bar_read, .write = bar_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

void gwx_bar_ram(GwxCard *s, int n, uint64_t size, bool prefetch)
{
    memory_region_init(&s->bar[n], OBJECT(s), "gwx-card.fb", size);
    memory_region_add_subregion(&s->bar[n], 0, &s->vga.vram);
    pci_register_bar(&s->dev, n, prefetch ? PCI_BASE_ADDRESS_MEM_PREFETCH : 0, &s->bar[n]);
}

void gwx_bar_mmio(GwxCard *s, int n, uint64_t size)
{
    s->barp[n] = (struct GwxBar){ s, n };
    memory_region_init_io(&s->bar[n], OBJECT(s), &bar_ops, &s->barp[n], "gwx-card.mmio", size);
    pci_register_bar(&s->dev, n, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->bar[n]);
}

void gwx_bar_io(GwxCard *s, int n, uint32_t size)
{
    s->barp[n] = (struct GwxBar){ s, n };
    memory_region_init_io(&s->bar[n], OBJECT(s), &bar_ops, &s->barp[n], "gwx-card.io", size);
    pci_register_bar(&s->dev, n, PCI_BASE_ADDRESS_SPACE_IO, &s->bar[n]);
}

void gwx_bar_both(GwxCard *s, int n, uint64_t size, uint64_t at, uint64_t mmio)
{
    gwx_bar_layout(s, n, size, 0, at, mmio);
}

void gwx_bar_layout(GwxCard *s, int n, uint64_t size, uint64_t ram, uint64_t at, uint64_t mmio)
{
    MemoryRegion *r = g_new0(MemoryRegion, 1);

    s->barp[n] = (struct GwxBar){ s, n };
    memory_region_init(&s->bar[n], OBJECT(s), "gwx-card.both", size);
    memory_region_add_subregion(&s->bar[n], ram, &s->vga.vram);
    memory_region_init_io(r, OBJECT(s), &bar_ops, &s->barp[n], "gwx-card.mmio", mmio);
    memory_region_add_subregion_overlap(&s->bar[n], at, r, 1);
    pci_register_bar(&s->dev, n, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->bar[n]);
}

void gwx_ddc(GwxCard *s, bool scl, bool sda)
{
    if (scl && !s->scl) {       /* a data line that changes in the same write does so before the clock rises */
        bitbang_i2c_set(&s->i2c, BITBANG_I2C_SDA, sda);
    }
    bitbang_i2c_set(&s->i2c, BITBANG_I2C_SCL, scl);
    s->sda = bitbang_i2c_set(&s->i2c, BITBANG_I2C_SDA, sda) && sda;
    s->scl = scl;
}

/* ---- the picture ------------------------------------------------------------- */

static uint32_t lut(GwxCard *s, unsigned r, unsigned g, unsigned b)
{
    const uint8_t *p = s->vga.palette;

    if (s->m.bpp == 8 || s->m.lut) {
        r = p[r * 3]; g = p[g * 3 + 1]; b = p[b * 3 + 2];
        if (!s->m.dac8) {
            r = (r & 63) << 2 | (r & 63) >> 4; g = (g & 63) << 2 | (g & 63) >> 4; b = (b & 63) << 2 | (b & 63) >> 4;
        }
    }
    return 0xff000000 | r << 16 | g << 8 | b;
}

static uint32_t pixel(GwxCard *s, const uint8_t *p, int x)
{
    unsigned v;

    switch (s->m.bpp) {
    case 8:
        return lut(s, p[x], p[x], p[x]);
    case 15:
        v = lduw_le_p(p + x * 2);
        return lut(s, (v >> 7 & 0xf8) | (v >> 12 & 7), (v >> 2 & 0xf8) | (v >> 7 & 7), (v << 3 & 0xf8) | (v >> 2 & 7));
    case 16:
        v = lduw_le_p(p + x * 2);
        return lut(s, (v >> 8 & 0xf8) | (v >> 13 & 7), (v >> 3 & 0xfc) | (v >> 9 & 3), (v << 3 & 0xf8) | (v >> 2 & 7));
    case 24:
        return lut(s, p[x * 3 + 2], p[x * 3 + 1], p[x * 3]);
    }
    return lut(s, p[x * 4 + 2], p[x * 4 + 1], p[x * 4]);
}

static bool card_update(void *o)
{
    GwxCard *s = o;
    DisplaySurface *ds;
    GwxMode *m = &s->m;
    int x, y, bypp;

    redecode(s);
    if (!s->ext) {
        return s->vga.hw_ops->gfx_update(&s->vga);
    }
    bypp = (m->bpp + 7) / 8;
    ds = qemu_console_surface(s->vga.con);
    if (!ds || surface_width(ds) != m->w || surface_height(ds) != m->h) {
        qemu_console_resize(s->vga.con, m->w, m->h);
        ds = qemu_console_surface(s->vga.con);
    }
    for (y = 0; y < m->h; y++) {
        uint32_t *d = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));
        uint64_t a = m->start + (uint64_t)m->pitch * (m->dbl ? y / 2 : y);

        if (m->off || a + m->w * bypp > s->vga.vram_size) {
            memset(d, 0, m->w * 4);
            continue;
        }
        for (x = 0; x < m->w; x++) {
            d[x] = pixel(s, s->vga.vram_ptr + a, x);
        }
        if (s->k->fam->cursor) {
            s->k->fam->cursor(s, m, d, y);
        }
    }
    qemu_console_update_full(s->vga.con);
    return true;
}

static void card_invalidate(void *o)
{
    GwxCard *s = o;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void card_text(void *o, uint32_t *c)
{
    GwxCard *s = o;

    if (!s->ext && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, c);
    }
}

static const GraphicHwOps card_gfx = {
    .invalidate = card_invalidate, .gfx_update = card_update, .text_update = card_text,
};

/* ---- the blitter ---------------------------------------------------------------- */

static uint8_t rop3(uint8_t rop, uint8_t p, uint8_t c, uint8_t d)
{
    uint8_t r = 0;
    int i;

    switch (rop) {
    case 0xcc: return c;
    case 0xf0: return p;
    case 0x5a: return p ^ d;
    case 0x66: return c ^ d;
    case 0x55: return ~d;
    case 0x00: return 0;
    case 0xff: return 0xff;
    }
    for (i = 0; i < 8; i++) {
        r |= (rop >> ((p >> i & 1) << 2 | (c >> i & 1) << 1 | (d >> i & 1)) & 1) << i;
    }
    return r;
}

static bool clipped(const GwxBlt *b, int x, int y)
{
    return b->cx1 >= b->cx0 && (b->x + x < b->cx0 || b->x + x > b->cx1 || b->y + y < b->cy0 || b->y + y > b->cy1);
}

void gwx_blt(GwxCard *s, const GwxBlt *b)
{
    uint8_t *v = s->vga.vram_ptr;
    int64_t size = s->vga.vram_size;
    int i, j, k;
    bool warned = false;

    for (j = 0; j < b->h; j++) {
        int y = b->up ? b->h - 1 - j : j;

        for (i = 0; i < b->w; i++) {
            int x = b->left ? b->w - 1 - i : i;
            int64_t d = b->dst + (int64_t)y * b->dpitch + x * b->bypp, c = b->src + (int64_t)y * b->spitch + x * b->bypp;

            if (clipped(b, x, y)) {
                continue;
            }
            if (d < 0 || d + b->bypp > size || (b->src >= 0 && (c < 0 || c + b->bypp > size))) {
                if (!warned) {
                    GWXERR("blit out of the video memory: dst %llx src %llx %dx%d\n", (long long)b->dst, (long long)b->src,
                           b->w, b->h);
                    warned = true;
                }
                continue;
            }
            for (k = 0; k < b->bypp; k++) {
                uint8_t f = b->fg >> (k * 8);

                v[d + k] = rop3(b->rop, f, b->src >= 0 ? v[c + k] : f, v[d + k]);
            }
        }
    }
    memory_region_set_dirty(&s->vga.vram, 0, size);
}

void gwx_mono_line(GwxCard *s, const GwxBlt *b, int line, const uint8_t *bits, bool transparent)
{
    uint8_t *v = s->vga.vram_ptr;
    int x, k;

    for (x = 0; x < b->w; x++) {
        bool on = bits[x >> 3] & (0x80 >> (x & 7));
        int64_t d = b->dst + (int64_t)line * b->dpitch + x * b->bypp;

        if ((!on && transparent) || clipped(b, x, line)) {
            continue;
        }
        if (d < 0 || d + b->bypp > s->vga.vram_size) {
            GWXERR("text out of the video memory: %llx\n", (long long)d);
            return;
        }
        for (k = 0; k < b->bypp; k++) {
            uint8_t f = (on ? b->fg : b->bg) >> (k * 8);

            v[d + k] = rop3(b->rop, f, f, v[d + k]);
        }
    }
}

/* ---- device ------------------------------------------------------------------------ */

static void card_reset(DeviceState *d)
{
    GwxCard *s = GWX_CARD(d);

    vga_common_reset(&s->vga);
    memset(s->sr, 0, sizeof(s->sr));
    memset(s->gr, 0, sizeof(s->gr));
    memset(s->xr, 0, sizeof(s->xr));
    memset(s->fr, 0, sizeof(s->fr));
    memset(s->v, 0, sizeof(s->v));
    memset(&s->m, 0, sizeof(s->m));
    if (s->reg) {
        memset(s->reg, 0, s->regs * 4);
    }
    s->ext = s->nolegacy = false;
    s->qn = 0;
    s->si = s->gi = s->xi = s->fi = 0;
    s->r3c3 = 1;
    gwx_ddc(s, true, true);
    s->k->fam->reset(s);
}

static void card_realize(PCIDevice *dev, Error **errp)
{
    GwxCard *s = GWX_CARD(dev);
    I2CBus *bus;

    s->k = find_kind(s->card, errp);
    if (!s->k) {
        return;
    }
    pci_set_word(dev->config + PCI_VENDOR_ID, s->k->vendor);
    pci_set_word(dev->config + PCI_DEVICE_ID, s->k->device);
    pci_set_word(dev->config + PCI_SUBSYSTEM_VENDOR_ID, s->k->vendor);
    pci_set_word(dev->config + PCI_SUBSYSTEM_ID, s->k->device);
    dev->config[PCI_REVISION_ID] = s->k->rev;
    dev->config[PCI_INTERRUPT_PIN] = 1;
    if (!s->vga.vram_size_mb) {
        s->vga.vram_size_mb = s->k->mb;
    }
    if (!vga_common_init(&s->vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(&s->vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    memory_region_init_io(&s->ports, OBJECT(s), &ports_ops, s, "gwx-card.ports", 0x30);
    memory_region_add_subregion_overlap(pci_address_space_io(dev), 0x3b0, &s->ports, 2);
    s->vga.con = qemu_graphic_console_create(DEVICE(s), 0, &card_gfx, s);
    bus = i2c_init_bus(DEVICE(s), "gwx-card.ddc");
    bitbang_i2c_init(&s->i2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->ddc), 0x50);
    qdev_realize(DEVICE(&s->ddc), BUS(bus), &error_abort);
    {                                   /* a monitor on the VGA plug: analogue, separate syncs (sisfb looks) */
        uint8_t *e = s->ddc.edid_blob, sum = 0;
        int n;

        e[0x14] = 0x0e;
        for (n = 0; n < 127; n++) {
            sum += e[n];
        }
        e[127] = -sum;
    }
    s->t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->k->fam->init(s);
}

static void card_exit(PCIDevice *dev)
{
    qemu_graphic_console_close(GWX_CARD(dev)->vga.con);
}

static void card_instance_init(Object *o)
{
    object_initialize_child(o, "edid", &GWX_CARD(o)->ddc, TYPE_I2CDDC);
}

static const Property card_props[] = {
    DEFINE_PROP_STRING("card", GwxCard, card),
    DEFINE_PROP_UINT32("vgamem_mb", GwxCard, vga.vram_size_mb, 0),
};

static void card_class_init(ObjectClass *c, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(c);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);

    device_class_set_legacy_reset(dc, card_reset);
    device_class_set_props(dc, card_props);
    dc->hotpluggable = false;
    dc->desc = "Older makers' graphics adapters (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x5333;
    k->device_id = 0x8a22;
    k->romfile = "vgabios-stdvga.bin";
    k->realize = card_realize;
    k->exit = card_exit;
}

static const TypeInfo card_info = {
    .name = TYPE_GWX_CARD, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(GwxCard),
    .instance_init = card_instance_init, .class_init = card_class_init,
    .interfaces = (const InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } },
};

static void card_register(void) { type_register_static(&card_info); }
type_init(card_register)
