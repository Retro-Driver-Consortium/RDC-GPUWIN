/*
 * QEMU NVIDIA NV4 PGRAPH 2D objects for the GPUWIN gw-nv model (included
 * by gw_nv.c).
 *
 * Channel 0 in PIO mode: a write of a handle to method 0 of a subchannel
 * binds the object that RAMHT (PFIFO_RAMHT, in PRAMIN) names; the
 * object's instance gives its class, its operation (bits 15-17 of the
 * first word: 1 ROP3 with pattern, 0 and 3 source copy), user clipping
 * (bit 13), its colour format (bits 8-15 of the second word) and the bit
 * order of monochrome data (bits 0-1: 1 MSB first, 2 LSB first).
 * Drawing goes to the surfaces in PGRAPH: BOFFSET0/BPITCH0 the
 * destination, BOFFSET1/BPITCH1 the source of blits, their formats in the
 * nibbles of PGRAPH 0x724 (1 Y8, 2 X1R5G5B5, 5 R5G6B5, 7 X8R8G8B8).
 *
 * Classes: 0x43 ROP, 0x19 clip rectangle, 0x18/0x44 pattern, 0x4A/0x4B
 * GDI rectangle and text (A fills, C and D transparent and E opaque
 * monochrome expansion), 0x1F/0x5F image blit, 0x58-0x5B surfaces, 0x42 2D surfaces.
 * With colour format 0x0C (R5G6B5) the GDI object takes COLOR0_E as
 * A8R8G8B8, which is how rivafb hands it over.
 *
 * NV3 (Riva 128): the RAMHT context holds the class (bits 16-22, valid bit
 * 23, channel bits 24-30, instance bits 0-15) and the instance one word:
 * colour format (bits 0-1), monochrome bit order (bits 8-9: 2 LSB first,
 * 3 MSB first), source buffer (bits 16-19) and destination buffer mask
 * (bits 20-23). The four buffers are PGRAPH BOFFSET0-3 (0x630) and
 * BPITCH0-3 (0x650), their formats the nibbles of 0x6A8 (1 8 bpp,
 * 2 16 bpp, 3 32 bpp). NV3 classes are mapped onto the NV4 ones: 0x02 ROP,
 * 0x05 clip, 0x06 pattern, 0x0C GDI rectangle and text, 0x10 blit,
 * 0x1C surface (shown in RAMHT with bit 6 set: 0x42, 0x45, ...).
 *
 * GeForce (NV10 to NV40, as nvidiafb drives them): channel 0 in DMA mode
 * (PFIFO_CACHE1_PUSH1) reads its commands from the push buffer that the
 * DMA object in PFIFO_CACHE1_DMA_INSTANCE describes, from DMA_GET up to
 * the DMA_PUT the driver writes in the USER area: method headers (count
 * bits 18-28, subchannel 13-15, method 2-12, bit 30 non-increasing) and
 * jumps (0x20000000 | offset). RAMHT entries of NV40 hold the instance in
 * bits 0-19. Classes 0x62 (2D surfaces, with SURFACE_FORMAT), 0x9F (blit)
 * and 0x4A, the GDI object with its own method layout (clip, colours,
 * sizes and data of the C and E variants at 0x7EC and 0xBE4). The 2D
 * surfaces of these chips are kept in the model, not in PGRAPH registers,
 * which the drivers set up with other meanings.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* NV3 class (as RAMHT shows it) to the NV4 class with the same methods */
static uint32_t gw_nv3_class(uint32_t c)
{
    switch (c & 0x1f) {
    case 0x02: return 0x43;                     /* ROP */
    case 0x05: return 0x19;                     /* clip rectangle */
    case 0x06: return 0x44;                     /* pattern */
    case 0x0c: return 0x4b;                     /* GDI rectangle and text */
    case 0x10: return 0x5f;                     /* image blit */
    case 0x1c: return 0x1c3;                    /* surface (NV3 only) */
    }
    return 0x100 | (c & 0x7f);                  /* not modelled */
}

static uint32_t gw_nv_ramht_find(GWNVState *s, uint32_t handle, uint32_t *cls)
{
    uint32_t reg = s->pfifo[0x210 / 4];
    uint32_t base = ((reg >> 4) & 0x1f) << 12, size = 0x1000u << ((reg >> 16) & 3), off;

    for (off = base; off + 8 <= base + size && off + 8 <= PRAMIN_SIZE; off += 8) {
        uint32_t h = ldl_le_p(s->pramin + off), ctx = ldl_le_p(s->pramin + off + 4);

        if (h != handle) {
            continue;
        }
        if (s->nv3 && (ctx & 0x00800000) && !((ctx >> 24) & 0x7f)) {
            *cls = gw_nv3_class((ctx >> 16) & 0x7f);
            return (ctx & 0xffff) << 4;
        }
        if (s->arch >= 0x40 && !(ctx >> 23) && ((ctx >> 20) & 3) == 1) {
            uint32_t inst = (ctx & 0xfffff) << 4;

            *cls = inst + 4 <= PRAMIN_SIZE ? ldl_le_p(s->pramin + inst) & 0xff : 0;
            return inst;
        }
        if (!s->nv3 && s->arch < 0x40 && (ctx & 0x80000000) && !((ctx >> 24) & 0x7f)) {
            *cls = ldl_le_p(s->pramin + (((ctx & 0xffff) << 4) % PRAMIN_SIZE)) & 0xff;
            return (ctx & 0xffff) << 4;
        }
    }
    return 0;
}

static inline uint32_t gw_nv_inst(GWNVState *s, uint32_t inst, int word)
{
    return inst + word * 4 + 4 <= PRAMIN_SIZE ? ldl_le_p(s->pramin + inst + word * 4) : 0;
}

/* bytes per pixel of surface n */
static int gw_nv_surf_bypp(GWNVState *s, int n)
{
    if (s->arch >= 0x10) {
        return s->surf_bypp;
    }
    if (s->nv3) {
        switch ((s->pgraph[0x6a8 / 4] >> (n * 4)) & 0xf) {
        case 1: return 1;
        case 2: return 2;
        case 3: return 4;
        }
        return 0;
    }
    switch ((s->pgraph[0x724 / 4] >> (n * 4)) & 0xf) {
    case 0:
        return 0;
    case 1:
        return 1;
    case 2: case 3: case 4: case 5:
        return 2;
    }
    return 4;
}

static inline uint32_t gw_nv_px_get(const uint8_t *p, int bypp)
{
    return bypp == 1 ? p[0] : bypp == 2 ? lduw_le_p(p) : ldl_le_p(p);
}

static inline void gw_nv_px_put(uint8_t *p, int bypp, uint32_t v)
{
    if (bypp == 1) {
        p[0] = v;
    } else if (bypp == 2) {
        stw_le_p(p, v);
    } else {
        stl_le_p(p, v);
    }
}

static inline uint32_t gw_nv_rop3(uint8_t rop, uint32_t p, uint32_t sv, uint32_t d)
{
    uint32_t r = 0;
    int i;

    switch (rop) {
    case 0xcc: return sv;
    case 0xf0: return p;
    case 0x66: return sv ^ d;
    case 0x5a: return p ^ d;
    case 0x00: return 0;
    case 0xff: return ~0u;
    }
    for (i = 0; i < 8; i++) {
        if (rop & (1 << i)) {
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? sv : ~sv) & ((i & 1) ? d : ~d);
        }
    }
    return r;
}

typedef struct {
    int bypp;
    uint32_t pmask;
    uint32_t off, pitch;
    int op;                     /* object operation */
    bool uclip;
} GWNV2D;

/* monochrome data of an object: most significant bit first? */
static bool gw_nv_mono_msb(GWNVState *s, uint32_t inst)
{
    if (s->nv3) {
        return ((gw_nv_inst(s, inst, 0) >> 8) & 3) == 3;
    }
    return (gw_nv_inst(s, inst, 1) & 3) == 1;
}

/* NV3 destination buffer (lowest in the object's mask) and source buffer */
static int gw_nv3_dst(GWNVState *s, uint32_t inst)
{
    uint32_t mask = (gw_nv_inst(s, inst, 0) >> 20) & 0xf;

    return mask ? ctz32(mask) : 0;
}

static int gw_nv3_src(GWNVState *s, uint32_t inst)
{
    return (gw_nv_inst(s, inst, 0) >> 16) & 3;
}

static bool gw_nv_ctx(GWNVState *s, uint32_t inst, GWNV2D *c)
{
    uint32_t w0 = gw_nv_inst(s, inst, 0);

    if (s->nv3) {
        int n = gw_nv3_dst(s, inst);

        c->bypp = gw_nv_surf_bypp(s, n);
        if (!c->bypp) {
            qemu_log_mask(LOG_GUEST_ERROR, "gw-nv: drawing without a buffer format\n");
            return false;
        }
        c->pmask = c->bypp == 4 ? ~0u : (1u << (c->bypp * 8)) - 1;
        c->off = s->pgraph[(0x630 + n * 4) / 4] & 0x7ffff0;
        c->pitch = s->pgraph[(0x650 + n * 4) / 4] & 0x1ff0;
        c->op = 1;                              /* NV3: always ROP3 with the pattern */
        c->uclip = true;
        return true;
    }

    c->bypp = gw_nv_surf_bypp(s, 0);
    if (!c->bypp) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-nv: drawing without a surface format\n");
        return false;
    }
    c->pmask = c->bypp == 4 ? ~0u : (1u << (c->bypp * 8)) - 1;
    c->off = s->pgraph[0x640 / 4] & 0x1fffff0;
    c->pitch = s->pgraph[0x670 / 4] & 0xffff;
    if (s->arch >= 0x10) {
        c->off = s->surf_off[1];
        c->pitch = s->surf_pitch[1];
    }
    c->op = (w0 >> 15) & 7;
    c->uclip = w0 & 0x2000;
    return true;
}

static uint32_t gw_nv_pattern(GWNVState *s, int x, int y)
{
    int bit;
    uint32_t inst = 0, w1;
    int i;

    for (i = 0; i < 8 && !inst; i++) {
        uint32_t cls = s->subch_cls[i];

        if (s->subch_inst[i] && (cls == 0x18 || cls == 0x44)) {
            inst = s->subch_inst[i];
        }
    }
    w1 = inst && gw_nv_mono_msb(s, inst) ? 1 : 2;
    switch (s->patt_shape) {
    case 1: bit = x & 63; break;                /* 64x1 */
    case 2: bit = y & 63; break;                /* 1x64 */
    default: bit = (y & 7) * 8 + (x & 7); break;
    }
    if ((w1 & 3) == 1) {
        bit = (bit & ~7) | (7 - (bit & 7));     /* MSB first within each byte */
    }
    return s->patt_color[(s->patt_mono[bit >> 5] >> (bit & 31)) & 1];
}

static void gw_nv_put(GWNVState *s, GWNV2D *c, int x, int y, uint32_t src)
{
    uint64_t off;
    uint8_t *p;
    uint32_t d, v;

    if (x < 0 || y < 0) {
        return;
    }
    if (c->uclip && (x < (int)s->uclip_x || y < (int)s->uclip_y || x >= (int)(s->uclip_x + s->uclip_w) ||
                     y >= (int)(s->uclip_y + s->uclip_h))) {
        return;
    }
    off = c->off + (uint64_t)y * c->pitch + (uint64_t)x * c->bypp;
    if (off + c->bypp > s->vga.vram_size) {
        return;
    }
    p = s->vga.vram_ptr + off;
    d = gw_nv_px_get(p, c->bypp);
    if (c->op == 1) {
        v = gw_nv_rop3(s->rop, gw_nv_pattern(s, x, y), src, d);
    } else {
        v = src;
    }
    gw_nv_px_put(p, c->bypp, v & c->pmask);
}

static void gw_nv_dirty(GWNVState *s, GWNV2D *c, int y, int h)
{
    uint64_t start = c->off + (uint64_t)MAX(y, 0) * c->pitch, len = (uint64_t)h * c->pitch;

    if (start < s->vga.vram_size) {
        memory_region_set_dirty(&s->vga.vram, start, MIN(len, s->vga.vram_size - start));
    }
}

/* ---- GDI rectangle and text --------------------------------------------------- */

static void gw_nv_gdi_fill(GWNVState *s, uint32_t inst, uint32_t tl, uint32_t wh)
{
    GWNV2D c;
    int x0 = tl >> 16, y0 = tl & 0xffff, w = wh >> 16, h = wh & 0xffff, x, y;

    if (!gw_nv_ctx(s, inst, &c)) {
        return;
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            gw_nv_put(s, &c, x0 + x, y0 + y, s->gdi_color1a);
        }
    }
    gw_nv_dirty(s, &c, y0, h);
}

static uint32_t gw_nv_gdi_color0(GWNVState *s, uint32_t inst)
{
    uint32_t v = s->gdi_color0;

    if (!s->nv3 && ((gw_nv_inst(s, inst, 1) >> 8) & 0xff) == 0x0c) {
        v = ((v >> 8) & 0xf800) | ((v >> 5) & 0x07e0) | ((v >> 3) & 0x001f);
    }
    return v;
}

static void gw_nv_gdi_data(GWNVState *s, uint32_t v)
{
    GWNV2D c;
    int win = s->gdi_size_in & 0xffff, hin = s->gdi_size_in >> 16;
    int wout = s->gdi_size_out & 0xffff, hout = s->gdi_size_out >> 16;
    int px = s->gdi_point & 0xffff, py = s->gdi_point >> 16;
    int cx0 = s->gdi_clip[0] & 0xffff, cy0 = s->gdi_clip[0] >> 16;
    int cx1 = s->gdi_clip[1] & 0xffff, cy1 = s->gdi_clip[1] >> 16;
    bool msb = gw_nv_mono_msb(s, s->gdi_inst);
    uint32_t bg = gw_nv_gdi_color0(s, s->gdi_inst);
    int i;

    if (!s->gdi_active || !gw_nv_ctx(s, s->gdi_inst, &c)) {
        return;
    }
    for (i = 0; i < 32 && s->gdi_active; i++) {
        int bit = msb ? (i & ~7) | (7 - (i & 7)) : i;
        bool on = (v >> bit) & 1;
        int x = px + s->gdi_col, y = py + s->gdi_row;

        if (s->gdi_col < wout && s->gdi_row < hout && x >= cx0 && x < cx1 && y >= cy0 && y < cy1 &&
            (on || s->gdi_opaque)) {
            gw_nv_put(s, &c, x, y, on ? s->gdi_color1 : bg);
        }
        if (++s->gdi_col >= win) {
            gw_nv_dirty(s, &c, y, 1);
            s->gdi_col = 0;
            if (++s->gdi_row >= hin) {
                s->gdi_active = false;
            }
            break;                              /* each line starts in a new word */
        }
    }
}

static void gw_nv_gdi(GWNVState *s, uint32_t inst, uint32_t m, uint32_t v)
{
    if (m == 0x3fc) {
        s->gdi_color1a = v;
    } else if (m >= 0x400 && m < 0x600) {
        if (!(m & 4)) {
            s->blit_in = v;                     /* the corner, until its size comes */
        } else {
            gw_nv_gdi_fill(s, inst, s->blit_in, v);
        }
    } else if (m == 0xbec || m == 0x13e4) {
        s->gdi_clip[0] = v;
    } else if (m == 0xbf0 || m == 0x13e8) {
        s->gdi_clip[1] = v;
    } else if (m == 0xbf4 || m == 0x13f0) {
        s->gdi_color1 = v;
    } else if (m == 0x13ec) {
        s->gdi_color0 = v;
    } else if (m == 0xfe8) {                    /* D: clipped, one colour */
        s->gdi_clip[0] = v;
    } else if (m == 0xfec) {
        s->gdi_clip[1] = v;
    } else if (m == 0xff0) {
        s->gdi_color1 = v;
    } else if (m == 0xff4) {
        s->gdi_size_in = v;
    } else if (m == 0xff8) {
        s->gdi_size_out = v;
    } else if (m == 0xffc) {
        s->gdi_point = v;
        s->gdi_opaque = false;
        s->gdi_inst = inst;
        s->gdi_col = s->gdi_row = 0;
        s->gdi_active = (s->gdi_size_in & 0xffff) && (s->gdi_size_in >> 16);
    } else if (m == 0xbf8) {
        s->gdi_size_in = s->gdi_size_out = v;
    } else if (m == 0x13f4) {
        s->gdi_size_in = v;
    } else if (m == 0x13f8) {
        s->gdi_size_out = v;
    } else if (m == 0xbfc || m == 0x13fc) {
        s->gdi_point = v;
        s->gdi_opaque = m == 0x13fc;
        s->gdi_inst = inst;
        s->gdi_col = s->gdi_row = 0;
        s->gdi_active = (s->gdi_size_in & 0xffff) && (s->gdi_size_in >> 16);
    } else if ((m >= 0xc00 && m < 0xe00) || (m >= 0x1000 && m < 0x1200) || (m >= 0x1400 && m < 0x1600)) {
        gw_nv_gdi_data(s, v);
    } else {
        qemu_log_mask(LOG_UNIMP, "gw-nv: GDI method %x\n", m);
    }
}

/* ---- image blit --------------------------------------------------------------- */

static void gw_nv_blit(GWNVState *s, uint32_t inst, uint32_t size)
{
    GWNV2D c;
    int sx = s->blit_in & 0xffff, sy = s->blit_in >> 16, dx = s->blit_out & 0xffff, dy = s->blit_out >> 16;
    int w = size & 0xffff, h = size >> 16, x, y, sbypp = gw_nv_surf_bypp(s, 1);
    uint32_t soff = s->pgraph[0x644 / 4] & 0x1fffff0, spitch = s->pgraph[0x674 / 4] & 0xffff;
    uint32_t *buf;

    if (s->arch >= 0x10) {
        soff = s->surf_off[0];
        spitch = s->surf_pitch[0];
    }
    if (s->nv3) {
        int n = gw_nv3_src(s, inst);

        sbypp = gw_nv_surf_bypp(s, n);
        soff = s->pgraph[(0x630 + n * 4) / 4] & 0x7ffff0;
        spitch = s->pgraph[(0x650 + n * 4) / 4] & 0x1ff0;
    }
    if (!w || !h || !gw_nv_ctx(s, inst, &c)) {
        return;
    }
    if (!sbypp) {
        sbypp = c.bypp;
    }
    buf = g_new(uint32_t, (size_t)w * h);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint64_t o = soff + (uint64_t)(sy + y) * spitch + (uint64_t)(sx + x) * sbypp;

            buf[y * w + x] = o + sbypp <= s->vga.vram_size ? gw_nv_px_get(s->vga.vram_ptr + o, sbypp) : 0;
        }
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            gw_nv_put(s, &c, dx + x, dy + y, buf[y * w + x]);
        }
    }
    g_free(buf);
    gw_nv_dirty(s, &c, dy, h);
}

/* ---- GeForce 2D surfaces and the NV4 GDI object -------------------------------- */

/* SURFACE_FORMAT: 1 Y8, 2/3 X1R5G5B5, 4 R5G6B5, 5/6 X8R8G8B8, 0xA A8R8G8B8 */
static void gw_nv_surf2d(GWNVState *s, uint32_t m, uint32_t v)
{
    switch (m) {
    case 0x300:
        s->surf_bypp = v == 1 ? 1 : (v >= 2 && v <= 4) ? 2 : (v == 5 || v == 6 || v == 0xa) ? 4 : 0;
        break;
    case 0x304:
        s->surf_pitch[0] = v & 0xffff;          /* source */
        s->surf_pitch[1] = v >> 16;             /* destination */
        break;
    case 0x308:
        s->surf_off[0] = v;
        break;
    case 0x30c:
        s->surf_off[1] = v;
        break;
    }
}

/* class 0x4A methods to the 0x4B layout gw_nv_gdi decodes: C at 0x7EC
 * (0x4B: 0xBEC), E at 0xBE4 (0x4B: 0x13E4); clip B and clipped
 * rectangles are not modelled */
static uint32_t gw_nv_4a_method(uint32_t m)
{
    if (m >= 0x7ec && m < 0xa00) {
        return m + 0x400;
    }
    if (m >= 0xbe4 && m < 0xe00) {
        return m + 0x800;
    }
    if (m >= 0x500 && m < 0x7ec) {
        qemu_log_mask(LOG_UNIMP, "gw-nv: GDI 4A method %x\n", m);
        return 0;
    }
    return m;
}

/* ---- DMA channel ---------------------------------------------------------------- */

static void gw_nv_method(GWNVState *s, int sub, uint32_t m, uint32_t v);

/* the push buffer: the DMA object named by PFIFO_CACHE1_DMA_INSTANCE */
static uint64_t gw_nv_pb_base(GWNVState *s)
{
    uint32_t inst = (s->pfifo[0x122c / 4] & 0xffff) << 4;
    uint32_t w0 = gw_nv_inst(s, inst, 0), w2 = gw_nv_inst(s, inst, 2);

    return (w2 & 0xfffff000u) | ((w0 >> 20) & 0xfff);
}

static void gw_nv_dma_run(GWNVState *s)
{
    uint64_t base = gw_nv_pb_base(s);
    int guard = 0;

    while (s->dma_get != s->dma_put && guard++ < 0x100000) {
        uint32_t cmd, count, sub, m, i;
        bool noninc;

        if (base + s->dma_get + 4 > s->vga.vram_size) {
            qemu_log_mask(LOG_GUEST_ERROR, "gw-nv: push buffer outside video memory\n");
            s->dma_get = s->dma_put;
            return;
        }
        cmd = ldl_le_p(s->vga.vram_ptr + base + s->dma_get);
        s->dma_get += 4;
        if ((cmd & 0xe0000003) == 0x20000000) {
            s->dma_get = cmd & 0x1ffffffc;      /* jump */
            continue;
        }
        if (cmd & 0xa0000003) {
            qemu_log_mask(LOG_UNIMP, "gw-nv: push buffer command %08x\n", cmd);
            continue;
        }
        count = (cmd >> 18) & 0x7ff;
        sub = (cmd >> 13) & 7;
        m = cmd & 0x1ffc;
        noninc = cmd & 0x40000000;
        for (i = 0; i < count && s->dma_get != s->dma_put; i++) {
            uint32_t v;

            if (base + s->dma_get + 4 > s->vga.vram_size) {
                break;
            }
            v = ldl_le_p(s->vga.vram_ptr + base + s->dma_get);
            s->dma_get += 4;
            gw_nv_method(s, sub, m, v);
            if (!noninc) {
                m += 4;
            }
        }
    }
}

/* ---- methods ------------------------------------------------------------------ */

static void gw_nv_method(GWNVState *s, int sub, uint32_t m, uint32_t v)
{
    uint32_t inst, cls;

    if (m == 0) {
        s->subch_inst[sub] = gw_nv_ramht_find(s, v, &s->subch_cls[sub]);
        if (!s->subch_inst[sub]) {
            qemu_log_mask(LOG_GUEST_ERROR, "gw-nv: no object %08x in RAMHT\n", v);
        }
        return;
    }
    if (m < 0x100) {
        return;                                 /* NOP, notify and the like */
    }
    inst = s->subch_inst[sub];
    if (!inst) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-nv: method %x on an empty subchannel %d\n", m, sub);
        return;
    }
    cls = s->subch_cls[sub];
    switch (cls) {
    case 0x43:                                  /* ROP */
        if (m == 0x300) {
            s->rop = v & 0xff;
        }
        break;
    case 0x19:                                  /* clip rectangle */
        if (m == 0x300) {
            s->uclip_x = v & 0xffff;
            s->uclip_y = v >> 16;
        } else if (m == 0x304) {
            s->uclip_w = v & 0xffff;
            s->uclip_h = v >> 16;
        }
        break;
    case 0x18:
    case 0x44:                                  /* pattern */
        if (m == 0x308) {
            s->patt_shape = v & 3;
        } else if (m == 0x310 || m == 0x314) {
            s->patt_color[(m - 0x310) / 4] = v;
        } else if (m == 0x318 || m == 0x31c) {
            s->patt_mono[(m - 0x318) / 4] = v;
        }
        break;
    case 0x4a:                                  /* NV4 GDI rectangle and text */
        if (m == 0x300 || m == 0x304 || m == 0x308) {
            break;                              /* operation, colour and mono formats */
        }
        gw_nv_gdi(s, inst, gw_nv_4a_method(m), v);
        break;
    case 0x4b:                                  /* GDI rectangle and text (NV3 layout) */
        gw_nv_gdi(s, inst, m, v);
        break;
    case 0x1f:
    case 0x5f:
    case 0x9f:                                  /* image blit */
        if (m == 0x300) {
            s->blit_in = v;
        } else if (m == 0x304) {
            s->blit_out = v;
        } else if (m == 0x308) {
            gw_nv_blit(s, inst, v);
        }
        break;
    case 0x58: case 0x59: case 0x5a: case 0x5b: /* surfaces: destination, source, colour, zeta */
        if (m == 0x30c) {
            s->pgraph[(0x640 + (cls - 0x58) * 4) / 4] = v;
        } else if (m == 0x308) {
            s->pgraph[(0x670 + (cls - 0x58) * 4) / 4] = v & 0xffff;
        }
        break;
    case 0x5c:                                  /* lines: only the format is taken */
        if (m != 0x300 && m != 0x304) {
            qemu_log_mask(LOG_UNIMP, "gw-nv: line method %x\n", m);
        }
        break;
    case 0x1c3:                                 /* NV3 surface: its buffer's offset */
        if (m == 0x30c) {
            s->pgraph[(0x630 + ((gw_nv_inst(s, inst, 0) >> 16) & 3) * 4) / 4] = v;
        }
        break;
    case 0x42:
    case 0x62:                                  /* 2D surfaces */
        if (s->arch >= 0x10) {
            gw_nv_surf2d(s, m, v);
            break;
        }
        if (m == 0x304) {
            s->pgraph[0x674 / 4] = v & 0xffff;
            s->pgraph[0x670 / 4] = v >> 16;
        } else if (m == 0x308) {
            s->pgraph[0x644 / 4] = v;
        } else if (m == 0x30c) {
            s->pgraph[0x640 / 4] = v;
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "gw-nv: class %02x method %x\n", cls, m);
        break;
    }
}
