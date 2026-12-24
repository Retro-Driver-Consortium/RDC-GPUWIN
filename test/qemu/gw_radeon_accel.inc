/*
 * QEMU ATI Radeon (R100 to R420) 2D engine for the GPUWIN gw-radeon model
 * (included by gw_radeon.c).
 *
 * The register interface is the one Linux radeonfb, the XFree86/X.Org
 * radeon driver and QEMU's own ati-vga (hw/display/ati.c, ati_2d.c) use:
 * DP_GUI_MASTER_CNTL decoded into DP_DATATYPE and DP_MIX, DEFAULT_PITCH_OFFSET
 * and the default scissor loaded unless the GMC bits ask otherwise, the
 * blit started by a write to DST_HEIGHT_WIDTH (or one of its aliases),
 * host data through HOST_DATA0..7 and HOST_DATA_LAST. Unlike the Rage 128,
 * a pitch/offset register holds the pitch in 64-byte units (bits 22-29)
 * and the offset in 1 KB units (bits 0-21) in the memory controller's
 * address space, which MC_FB_LOCATION places the video memory in. Beyond
 * ati-vga this engine does every ROP3, the plane write mask, host colour
 * data and solid, transparent and opaque monochrome sources. Drawing is
 * synchronous; RBBM_STATUS never reports busy.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#define R_DST_OFFSET            0x1404
#define R_DST_PITCH             0x1408
#define R_DST_WIDTH             0x140c
#define R_DST_HEIGHT            0x1410
#define R_SRC_X                 0x1414
#define R_SRC_Y                 0x1418
#define R_DST_X                 0x141c
#define R_DST_Y                 0x1420
#define R_SRC_PITCH_OFFSET      0x1428
#define R_DST_PITCH_OFFSET      0x142c
#define R_SRC_Y_X               0x1434
#define R_DST_Y_X               0x1438
#define R_DST_HEIGHT_WIDTH      0x143c
#define R_DP_GUI_MASTER_CNTL    0x146c
#define R_DP_BRUSH_BKGD_CLR     0x1478
#define R_DP_BRUSH_FRGD_CLR     0x147c
#define R_BRUSH_DATA0           0x1480
#define R_DST_WIDTH_X           0x1588
#define R_DST_HEIGHT_WIDTH_8    0x158c
#define R_SRC_X_Y               0x1590
#define R_DST_X_Y               0x1594
#define R_DST_WIDTH_HEIGHT      0x1598
#define R_DST_HEIGHT_Y          0x15a0
#define R_SRC_OFFSET            0x15ac
#define R_SRC_PITCH             0x15b0
#define R_DST_HEIGHT_WIDTH_BW   0x15b4
#define R_DP_SRC_FRGD_CLR       0x15d8
#define R_DP_SRC_BKGD_CLR       0x15dc
#define R_SC_LEFT               0x1640
#define R_SC_RIGHT              0x1644
#define R_SC_TOP                0x1648
#define R_SC_BOTTOM             0x164c
#define R_SRC_SC_RIGHT          0x1654
#define R_SRC_SC_BOTTOM         0x165c
#define R_DP_CNTL               0x16c0
#define R_DP_DATATYPE           0x16c4
#define R_DP_MIX                0x16c8
#define R_DP_WRITE_MASK         0x16cc
#define R_DP_CNTL_XDIR_YDIR_YMAJOR 0x16d0
#define R_DEFAULT_PITCH_OFFSET  0x16e0
#define R_DEFAULT_SC_BOTTOM_RIGHT 0x16e8
#define R_SC_TOP_LEFT           0x16ec
#define R_SC_BOTTOM_RIGHT       0x16f0
#define R_SRC_SC_BOTTOM_RIGHT   0x16f4
#define R_DSTCACHE_CTLSTAT      0x1714
#define R_HOST_DATA0            0x17c0
#define R_HOST_DATA_LAST        0x17e0

#define GMC_SRC_PITCH_OFFSET_CNTL 0x00000001
#define GMC_DST_PITCH_OFFSET_CNTL 0x00000002
#define GMC_SRC_CLIPPING        0x00000004
#define GMC_DST_CLIPPING        0x00000008

#define DP_X_LEFT_TO_RIGHT      0x00000001
#define DP_Y_TOP_TO_BOTTOM      0x00000002
#define DP_SRC_DATATYPE_MASK    0x00030000      /* in DP_DATATYPE */
#define DP_SRC_MONO_FG_BG       0x00000000
#define DP_SRC_MONO_FG          0x00010000
#define DP_SRC_COLOR            0x00030000
#define DP_BYTE_PIX_ORDER_LSB   0x40000000
#define DP_SRC_SOURCE_MASK      0x00000700      /* in DP_MIX */
#define DP_SRC_MEMORY           0x00000200
#define DP_SRC_HOST             0x00000300
#define DP_SRC_HOST_BYTEALIGN   0x00000400

#define R(s, r) ((s)->regs[(r) >> 2])

/* destination bytes per pixel from DP_DATATYPE */
static int gw_rd_dst_bypp(GWRadeonState *s)
{
    switch (R(s, R_DP_DATATYPE) & 0xf) {
    case 2: return 1;
    case 3: case 4: return 2;
    case 5: return 3;
    case 6: return 4;
    }
    return 0;
}

static inline uint32_t gw_rd_px_get(const uint8_t *p, int bypp)
{
    switch (bypp) {
    case 1: return p[0];
    case 2: return lduw_le_p(p);
    case 3: return p[0] | p[1] << 8 | p[2] << 16;
    }
    return ldl_le_p(p);
}

static inline void gw_rd_px_put(uint8_t *p, int bypp, uint32_t v)
{
    switch (bypp) {
    case 1: p[0] = v; break;
    case 2: stw_le_p(p, v); break;
    case 3: p[0] = v; p[1] = v >> 8; p[2] = v >> 16; break;
    default: stl_le_p(p, v); break;
    }
}

/* Windows/X ROP3 index: pattern 0xf0, source 0xcc, destination 0xaa */
static inline uint32_t gw_rd_rop3(uint8_t rop, uint32_t p, uint32_t sv, uint32_t d)
{
    uint32_t r = 0;
    int i;

    switch (rop) {
    case 0x00: return 0;
    case 0xff: return ~0u;
    case 0xcc: return sv;
    case 0xf0: return p;
    case 0xaa: return d;
    case 0x66: return sv ^ d;
    case 0x5a: return p ^ d;
    case 0x55: return ~d;
    case 0x88: return sv & d;
    case 0xee: return sv | d;
    case 0x33: return ~sv;
    }
    for (i = 0; i < 8; i++) {
        if (rop & (1 << i)) {
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? sv : ~sv) & ((i & 1) ? d : ~d);
        }
    }
    return r;
}

/* pitch/offset register: offset (memory controller address) and pitch
 * (bytes) into the internal DST/SRC_OFFSET and DST/SRC_PITCH fields */
static void gw_rd_pitch_offset(GWRadeonState *s, hwaddr off_reg, hwaddr pitch_reg, uint32_t v)
{
    R(s, off_reg) = (v & 0x3fffff) << 10;
    R(s, pitch_reg) = ((v >> 22) & 0xff) * 64;
}

typedef struct {
    int bypp;
    uint32_t pmask;                     /* bits of a pixel */
    uint8_t rop;
    uint32_t pat, wmask;
    int sc_l, sc_t, sc_r, sc_b;         /* right and bottom exclusive */
    uint32_t dst_off, dst_pitch;        /* bytes */
    uint32_t src_off, src_pitch;
} GWRD2D;

static bool gw_rd_ctx(GWRadeonState *s, GWRD2D *c)
{
    uint32_t gmc = R(s, R_DP_GUI_MASTER_CNTL);

    c->bypp = gw_rd_dst_bypp(s);
    if (!c->bypp) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-radeon: blit with unknown destination type\n");
        return false;
    }
    c->pmask = c->bypp == 4 ? ~0u : (1u << (c->bypp * 8)) - 1;
    c->rop = (R(s, R_DP_MIX) >> 16) & 0xff;
    switch ((gmc >> 4) & 0xf) {
    case 0xd:                                   /* solid colour */
    case 0xe:                                   /* solid colour (alias) */
        c->pat = R(s, R_DP_BRUSH_FRGD_CLR);
        break;
    case 0xf:                                   /* none */
        c->pat = 0;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "gw-radeon: pattern brush %d drawn solid\n", (gmc >> 4) & 0xf);
        c->pat = R(s, R_DP_BRUSH_FRGD_CLR);
        break;
    }
    c->wmask = (gmc & 0x40000000) ? ~0u : R(s, R_DP_WRITE_MASK);  /* GMC_WR_MSK_DIS */
    c->sc_l = R(s, R_SC_LEFT) & 0x3fff;
    c->sc_t = R(s, R_SC_TOP) & 0x3fff;
    c->sc_r = R(s, R_SC_RIGHT) & 0x3fff;
    c->sc_b = R(s, R_SC_BOTTOM) & 0x3fff;
    c->dst_off = gw_rd_mc_to_vram(s, R(s, R_DST_OFFSET));
    c->dst_pitch = R(s, R_DST_PITCH);
    c->src_off = gw_rd_mc_to_vram(s, R(s, R_SRC_OFFSET));
    c->src_pitch = R(s, R_SRC_PITCH);
    return true;
}

static inline bool gw_rd_in_vram(GWRadeonState *s, uint64_t off, int bypp)
{
    return off + bypp <= s->vga.vram_size;
}

/* one destination pixel through ROP3 and the write mask */
static inline void gw_rd_put(GWRadeonState *s, GWRD2D *c, int x, int y, uint32_t src)
{
    uint64_t off;
    uint8_t *p;
    uint32_t d, v;

    /* the Radeon scissor's right and bottom edges are exclusive (X.Org
     * radeon RADEONSetClippingRectangle adds one) */
    if (x < c->sc_l || x >= c->sc_r || y < c->sc_t || y >= c->sc_b) {
        return;
    }
    off = c->dst_off + (uint64_t)y * c->dst_pitch + (uint64_t)x * c->bypp;
    if (!gw_rd_in_vram(s, off, c->bypp)) {
        return;
    }
    p = s->vga.vram_ptr + off;
    d = gw_rd_px_get(p, c->bypp);
    v = gw_rd_rop3(c->rop, c->pat, src, d);
    v = (v & c->wmask) | (d & ~c->wmask);
    gw_rd_px_put(p, c->bypp, v & c->pmask);
}

static void gw_rd_dirty(GWRadeonState *s, GWRD2D *c, int y, int h)
{
    uint64_t start = c->dst_off + (uint64_t)MAX(y, 0) * c->dst_pitch;
    uint64_t len = (uint64_t)h * c->dst_pitch;

    if (start < s->vga.vram_size) {
        memory_region_set_dirty(&s->vga.vram, start, MIN(len, s->vga.vram_size - start));
    }
}

/* rectangle with a memory source or no source */
static void gw_rd_blit_rect(GWRadeonState *s)
{
    GWRD2D c;
    uint32_t cntl = R(s, R_DP_CNTL), src_src = R(s, R_DP_MIX) & DP_SRC_SOURCE_MASK;
    int w = R(s, R_DST_WIDTH) & 0x3fff, h = R(s, R_DST_HEIGHT) & 0x3fff;
    int dx = R(s, R_DST_X) & 0x3fff, dy = R(s, R_DST_Y) & 0x3fff;
    int sx = R(s, R_SRC_X) & 0x3fff, sy = R(s, R_SRC_Y) & 0x3fff;
    bool ltr = cntl & DP_X_LEFT_TO_RIGHT, ttb = cntl & DP_Y_TOP_TO_BOTTOM;
    uint8_t rop = (R(s, R_DP_MIX) >> 16) & 0xff;
    bool use_src = ((rop >> 2) ^ rop) & 0x33;     /* the ROP reads the source */
    int i, j;
    uint32_t *line = NULL;

    if (!w || !h || !gw_rd_ctx(s, &c)) {
        return;
    }
    /* right to left / bottom to top: the coordinates name the far edge */
    if (!ltr) {
        dx -= w - 1;
        sx -= w - 1;
    }
    if (!ttb) {
        dy -= h - 1;
        sy -= h - 1;
    }
    if (use_src && src_src != DP_SRC_MEMORY) {
        qemu_log_mask(LOG_UNIMP, "gw-radeon: source %x for a rectangle\n", src_src);
        return;
    }
    if (use_src) {
        line = g_new(uint32_t, w);
    }
    for (j = 0; j < h; j++) {
        int row = ttb ? j : h - 1 - j;

        if (use_src) {
            /* a whole source row first: overlapping copies in any direction */
            for (i = 0; i < w; i++) {
                uint64_t off = c.src_off + (uint64_t)(sy + row) * c.src_pitch +
                               (uint64_t)(sx + i) * c.bypp;

                line[i] = gw_rd_in_vram(s, off, c.bypp) ?
                          gw_rd_px_get(s->vga.vram_ptr + off, c.bypp) : 0;
            }
        }
        for (i = 0; i < w; i++) {
            int col = ltr ? i : w - 1 - i;

            gw_rd_put(s, &c, dx + col, dy + row, use_src ? line[col] : 0);
        }
    }
    g_free(line);
    gw_rd_dirty(s, &c, dy, h);
}

/* ---- host data ------------------------------------------------------------------ */

static void gw_rd_host_pixel(GWRadeonState *s, uint32_t src, bool skip)
{
    GWRD2D c;
    int w = R(s, R_DST_WIDTH) & 0x3fff, h = R(s, R_DST_HEIGHT) & 0x3fff;

    if (s->host_row >= h || !gw_rd_ctx(s, &c)) {
        s->host_active = false;
        return;
    }
    if (!skip) {
        gw_rd_put(s, &c, (R(s, R_DST_X) & 0x3fff) + s->host_col,
                 (R(s, R_DST_Y) & 0x3fff) + s->host_row, src);
    }
    if (++s->host_col >= w) {
        s->host_col = 0;
        gw_rd_dirty(s, &c, (R(s, R_DST_Y) & 0x3fff) + s->host_row, 1);
        if (++s->host_row >= h) {
            s->host_active = false;
        }
    }
}

static void gw_rd_host_data(GWRadeonState *s, uint32_t data)
{
    uint32_t type = R(s, R_DP_DATATYPE) & DP_SRC_DATATYPE_MASK;
    int bypp = gw_rd_dst_bypp(s), i, b;

    if (!s->host_active) {
        return;
    }
    if (type == DP_SRC_COLOR) {
        /* colour host data: packed destination pixels */
        if (!bypp) {
            s->host_active = false;
            return;
        }
        for (i = 0; i < 4 && s->host_active; i++) {
            s->host_acc |= (uint64_t)((data >> (i * 8)) & 0xff) << (s->host_bits);
            s->host_bits += 8;
            if (s->host_bits >= bypp * 8) {
                gw_rd_host_pixel(s, (uint32_t)s->host_acc, false);
                s->host_acc = 0;
                s->host_bits = 0;
            }
        }
        return;
    }
    /* monochrome: bytes in address order, bits MSB first unless LSB order */
    for (i = 0; i < 4 && s->host_active; i++) {
        uint8_t byte = data >> (i * 8);

        for (b = 0; b < 8 && s->host_active; b++) {
            bool on = byte & (R(s, R_DP_DATATYPE) & DP_BYTE_PIX_ORDER_LSB ? 1 << b : 0x80 >> b);

            if (on) {
                gw_rd_host_pixel(s, R(s, R_DP_SRC_FRGD_CLR), false);
            } else {
                gw_rd_host_pixel(s, R(s, R_DP_SRC_BKGD_CLR), type == DP_SRC_MONO_FG);
            }
        }
    }
}

static void gw_rd_blit(GWRadeonState *s)
{
    uint32_t src_src = R(s, R_DP_MIX) & DP_SRC_SOURCE_MASK;
    uint8_t rop = (R(s, R_DP_MIX) >> 16) & 0xff;
    bool use_src = ((rop >> 2) ^ rop) & 0x33;

    if (s->host_active) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-radeon: host data blit ended early\n");
        s->host_active = false;
    }
    if (use_src && (src_src == DP_SRC_HOST || src_src == DP_SRC_HOST_BYTEALIGN)) {
        s->host_active = true;
        s->host_row = s->host_col = 0;
        s->host_acc = 0;
        s->host_bits = 0;
        return;
    }
    gw_rd_blit_rect(s);
}

/* GUI register writes; true if handled */
static bool gw_rd_2d_write(GWRadeonState *s, hwaddr r, uint32_t v)
{
    uint32_t *regs = s->regs;

    switch (r) {
    case R_DP_GUI_MASTER_CNTL:
        regs[r >> 2] = v;
        R(s, R_DP_DATATYPE) = (R(s, R_DP_DATATYPE) & ~0x40030f0fu) |
                              (v & 0x0f00) >> 8 | (v & 0x30f0) << 4 | (v & 0x4000) << 16;
        R(s, R_DP_MIX) = (v & 0x00ff0000) | (v & 0x07000000) >> 16;
        if (!(v & GMC_SRC_PITCH_OFFSET_CNTL)) {
            gw_rd_pitch_offset(s, R_SRC_OFFSET, R_SRC_PITCH, R(s, R_DEFAULT_PITCH_OFFSET));
        }
        if (!(v & GMC_DST_PITCH_OFFSET_CNTL)) {
            gw_rd_pitch_offset(s, R_DST_OFFSET, R_DST_PITCH, R(s, R_DEFAULT_PITCH_OFFSET));
        }
        if (!(v & GMC_SRC_CLIPPING)) {
            R(s, R_SRC_SC_RIGHT) = R(s, R_DEFAULT_SC_BOTTOM_RIGHT) & 0x3fff;
            R(s, R_SRC_SC_BOTTOM) = (R(s, R_DEFAULT_SC_BOTTOM_RIGHT) >> 16) & 0x3fff;
        }
        if (!(v & GMC_DST_CLIPPING)) {
            R(s, R_SC_LEFT) = 0;
            R(s, R_SC_TOP) = 0;
            R(s, R_SC_RIGHT) = R(s, R_DEFAULT_SC_BOTTOM_RIGHT) & 0x3fff;
            R(s, R_SC_BOTTOM) = (R(s, R_DEFAULT_SC_BOTTOM_RIGHT) >> 16) & 0x3fff;
        }
        return true;
    case R_SRC_PITCH_OFFSET:
        regs[r >> 2] = v;
        gw_rd_pitch_offset(s, R_SRC_OFFSET, R_SRC_PITCH, v);
        return true;
    case R_DST_PITCH_OFFSET:
        regs[r >> 2] = v;
        gw_rd_pitch_offset(s, R_DST_OFFSET, R_DST_PITCH, v);
        return true;
    case R_DSTCACHE_CTLSTAT:
        regs[r >> 2] = v & ~0x80000000u;        /* flushes at once: never busy */
        return true;
    case R_SRC_Y_X:
        R(s, R_SRC_X) = v & 0x3fff;
        R(s, R_SRC_Y) = (v >> 16) & 0x3fff;
        return true;
    case R_DST_Y_X:
        R(s, R_DST_X) = v & 0x3fff;
        R(s, R_DST_Y) = (v >> 16) & 0x3fff;
        return true;
    case R_SRC_X_Y:
        R(s, R_SRC_Y) = v & 0x3fff;
        R(s, R_SRC_X) = (v >> 16) & 0x3fff;
        return true;
    case R_DST_X_Y:
        R(s, R_DST_Y) = v & 0x3fff;
        R(s, R_DST_X) = (v >> 16) & 0x3fff;
        return true;
    case R_DST_HEIGHT_Y:
        R(s, R_DST_Y) = v & 0x3fff;
        R(s, R_DST_HEIGHT) = (v >> 16) & 0x3fff;
        return true;
    case R_DST_HEIGHT_WIDTH:
    case R_DST_HEIGHT_WIDTH_8:
    case R_DST_HEIGHT_WIDTH_BW:
        R(s, R_DST_WIDTH) = v & 0x3fff;
        R(s, R_DST_HEIGHT) = (v >> 16) & 0x3fff;
        gw_rd_blit(s);
        return true;
    case R_DST_WIDTH_HEIGHT:
        R(s, R_DST_HEIGHT) = v & 0x3fff;
        R(s, R_DST_WIDTH) = (v >> 16) & 0x3fff;
        gw_rd_blit(s);
        return true;
    case R_DST_WIDTH_X:
        R(s, R_DST_X) = v & 0x3fff;
        R(s, R_DST_WIDTH) = (v >> 16) & 0x3fff;
        gw_rd_blit(s);
        return true;
    case R_DP_CNTL_XDIR_YDIR_YMAJOR:
        regs[r >> 2] = v;
        R(s, R_DP_CNTL) = (R(s, R_DP_CNTL) & ~7u) | (v >> 31 ? 1 : 0) | ((v >> 15) & 1 ? 2 : 0) |
                          ((v >> 2) & 1 ? 4 : 0);
        return true;
    case R_DEFAULT_SC_BOTTOM_RIGHT:
    case R_SC_TOP_LEFT:
    case R_SC_BOTTOM_RIGHT:
    case R_SRC_SC_BOTTOM_RIGHT:
        regs[r >> 2] = v;
        if (r == R_SC_TOP_LEFT) {
            R(s, R_SC_LEFT) = v & 0x3fff;
            R(s, R_SC_TOP) = (v >> 16) & 0x3fff;
        } else if (r == R_SC_BOTTOM_RIGHT) {
            R(s, R_SC_RIGHT) = v & 0x3fff;
            R(s, R_SC_BOTTOM) = (v >> 16) & 0x3fff;
        } else if (r == R_SRC_SC_BOTTOM_RIGHT) {
            R(s, R_SRC_SC_RIGHT) = v & 0x3fff;
            R(s, R_SRC_SC_BOTTOM) = (v >> 16) & 0x3fff;
        }
        return true;
    }
    if (r >= R_HOST_DATA0 && r <= R_HOST_DATA_LAST) {
        gw_rd_host_data(s, v);
        if (r == R_HOST_DATA_LAST && s->host_active) {
            qemu_log_mask(LOG_GUEST_ERROR, "gw-radeon: HOST_DATA_LAST before the end of the blit\n");
            s->host_active = false;
        }
        return true;
    }
    return false;
}

#undef R
