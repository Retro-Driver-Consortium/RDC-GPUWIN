/*
 * GPUWIN QEMU GCN model - the 3D engine (included by gw_gcn.c)
 *
 * Runs PM4 draws of GCN 3 drivers the way the hardware's stages do: the
 * index fetch and primitive assembly (VGT), vertex shader waves with their
 * position and parameter exports, near and far clipping, the viewport, the
 * scissors and the pixel centre rule (PA, SC), pixel shader waves of 2x2
 * quads with barycentrics (SPI), the depth and stencil tests (DB), blending,
 * raster operations and the colour formats (CB).
 *
 * Simplified, and the same in every engine of the model (the 3D engine, the
 * texture units, the copy engines): surfaces with any tile mode are kept row
 * by row at their pitch. The driver never sees the difference, as it reaches
 * tiled memory only through the GPU. The compression data (CMASK, DCC,
 * HTILE) says "cleared" for the tile or 256-byte block with the same number.
 *
 * Not modelled, reported with the "trace" property on: tessellation and
 * geometry shaders, stream-out, more than one sample per pixel, mip levels
 * other than each view's first.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

/* registers (dword index; the same on GCN 1 and 2) */
#define mmSPI_SHADER_PGM_LO_PS          0x2c08
#define mmSPI_SHADER_PGM_RSRC2_PS       0x2c0b
#define mmSPI_SHADER_USER_DATA_PS_0     0x2c0c
#define mmSPI_SHADER_PGM_LO_VS          0x2c48
#define mmSPI_SHADER_PGM_RSRC1_VS       0x2c4a
#define mmSPI_SHADER_PGM_RSRC2_VS       0x2c4b
#define mmSPI_SHADER_USER_DATA_VS_0     0x2c4c
#define mmDB_RENDER_CONTROL             0xa000
#define mmDB_DEPTH_VIEW                 0xa002
#define mmDB_HTILE_DATA_BASE            0xa005
#define mmDB_STENCIL_CLEAR              0xa00a
#define mmDB_DEPTH_CLEAR                0xa00b
#define mmPA_SC_SCREEN_SCISSOR_TL       0xa00c
#define mmDB_Z_INFO                     0xa010
#define mmDB_STENCIL_INFO               0xa011
#define mmDB_Z_WRITE_BASE               0xa014
#define mmDB_STENCIL_WRITE_BASE         0xa015
#define mmDB_DEPTH_SIZE                 0xa016
#define mmDB_DEPTH_SLICE                0xa017
#define mmPA_SC_WINDOW_OFFSET           0xa080
#define mmPA_SC_WINDOW_SCISSOR_TL       0xa081
#define mmCB_TARGET_MASK                0xa08e
#define mmCB_SHADER_MASK                0xa08f
#define mmPA_SC_GENERIC_SCISSOR_TL      0xa090
#define mmPA_SC_VPORT_SCISSOR_0_TL      0xa094
#define mmPA_SC_VPORT_ZMIN_0            0xa0b4
#define mmVGT_INDX_OFFSET               0xa102
#define mmVGT_MULTI_PRIM_IB_RESET_INDX  0xa103
#define mmCB_BLEND_RED                  0xa105
#define mmDB_STENCIL_CONTROL            0xa10b
#define mmDB_STENCILREFMASK             0xa10c
#define mmPA_CL_VPORT_XSCALE            0xa10f
#define mmSPI_PS_INPUT_CNTL_0           0xa191
#define mmSPI_PS_INPUT_ENA              0xa1b3
#define mmSPI_PS_INPUT_ADDR             0xa1b4
#define mmSPI_INTERP_CONTROL_0          0xa1b5
#define mmSPI_SHADER_Z_FORMAT           0xa1c4
#define mmSPI_SHADER_COL_FORMAT         0xa1c5
#define mmCB_BLEND0_CONTROL             0xa1e0
#define mmDB_DEPTH_CONTROL              0xa200
#define mmCB_COLOR_CONTROL              0xa202
#define mmDB_SHADER_CONTROL             0xa203
#define mmPA_CL_CLIP_CNTL               0xa204
#define mmPA_SU_SC_MODE_CNTL            0xa205
#define mmPA_CL_VTE_CNTL                0xa206
#define mmPA_CL_VS_OUT_CNTL             0xa207
#define mmPA_SU_POINT_SIZE              0xa280
#define mmPA_SU_LINE_CNTL               0xa282
#define mmPA_SC_MODE_CNTL_0             0xa292
#define mmVGT_MULTI_PRIM_IB_RESET_EN    0xa2a5
#define mmVGT_SHADER_STAGES_EN          0xa2d5
#define mmPA_SU_POLY_OFFSET_CLAMP       0xa2df
#define mmPA_SU_POLY_OFFSET_FRONT_SCALE 0xa2e0
#define mmPA_SC_AA_CONFIG               0xa2f8
#define mmCB_COLOR0_BASE                0xa318
#define CB_STRIDE                       15
enum { CB_BASE, CB_PITCH, CB_SLICE, CB_VIEW, CB_INFO, CB_ATTRIB, CB_DCC_CONTROL, CB_CMASK, CB_CMASK_SLICE,
       CB_FMASK, CB_FMASK_SLICE, CB_CLEAR0, CB_CLEAR1, CB_DCC_BASE };
#define mmVGT_PRIMITIVE_TYPE            0xc242

#define GFX_MAX_INDICES                 (1u << 20)
#define GFX_PARAMS                      32

/* what a wave of the 3D engine exports into, and its primitive's parameters */
struct gw_exp {
    float pos[4][4][SH_WAVE];                   /* POS0..3 */
    float param[GFX_PARAMS][4][SH_WAVE];
    uint32_t mrt[9][4][SH_WAVE];                /* MRT0..7, MRTZ: register values as exported */
    uint8_t mrt_en[9];
    bool mrt_compr[9];
    uint64_t valid;                             /* the pixels alive at the last export with VM */
    bool vm;
    float attr[GFX_PARAMS][4][3];               /* per input: P0, P10, P20 */
};

struct gfx_vtx {
    float pos[4], misc[4], dist[8];
    float param[GFX_PARAMS][4];
};

struct gfx_target {
    bool on;
    uint64_t base, cmask, dcc;
    uint32_t pitch, slice, lines;               /* pixels */
    uint32_t fmt, ntype, swap, bpp, mask, blend, info;
    uint32_t bits[4], shift[4], order[4];
    int n;
    uint8_t clear[16];
};

struct gfx_draw {
    int vmid;
    uint32_t scis[4];                           /* x0, y0, x1, y1 (outside) */
    float xs, xo, ys, yo, zs, zo, zmin, zmax;
    struct gfx_target cb[8];
    uint32_t cbmode, rop;
    /* depth and stencil */
    uint64_t z, st, htile;
    uint32_t zfmt, zbpp, zpitch, zslice, zlayer, dctl, dshader, drender;
    uint32_t zstep, ststep;                     /* bytes from pixel to pixel; more than its own where both share */
    uint64_t passed, tried;                     /* occlusion; before the tests (trace) */
    struct gw_exp *x;
    struct gw_wave *w;
    uint32_t npix;                              /* pixels in the wave being filled */
    int px[SH_WAVE], py[SH_WAVE];
    float pz[SH_WAVE];
    uint64_t cover;
    struct { float i, j, il, jl, w; } bc[SH_WAVE];
    bool front;
};

#ifdef GW_AVIVO_GCN
static void r6_vertices(GWGcnState *s, struct gfx_draw *d, const uint32_t *idx, uint32_t m, uint32_t inst);
static uint64_t r6_pixels(GWGcnState *s, struct gfx_draw *d, uint64_t live);
#endif
static const uint8_t *gfx_imm;                  /* indices inside the draw's packet */

static void gfx_warn(GWGcnState *s, const char *what, uint32_t v)
{
    if (s->trace) {
        fprintf(stderr, "gw-gcn: draw: %s (%08x)\n", what, v);
    }
}

/* ---- surfaces ----------------------------------------------------------------- */

static float gfx_to_srgb(float f)
{
    return f <= 0.0031308f ? f * 12.92f : 1.055f * powf(f, 1.0f / 2.4f) - 0.055f;
}

/* the components of a CB format in memory: widths and offsets from bit 0 */
static int gfx_cb_layout(uint32_t fmt, uint32_t *b, uint32_t *o, uint32_t *bpp)
{
    static const struct { uint8_t fmt, bpp, n, b[4]; } t[] = {
        { 1, 1, 1, { 8 } }, { 2, 2, 1, { 16 } }, { 3, 2, 2, { 8, 8 } }, { 4, 4, 1, { 32 } },
        { 5, 4, 2, { 16, 16 } }, { 6, 4, 3, { 11, 11, 10 } }, { 7, 4, 3, { 10, 11, 11 } },
        { 8, 4, 4, { 2, 10, 10, 10 } }, { 9, 4, 4, { 10, 10, 10, 2 } }, { 10, 4, 4, { 8, 8, 8, 8 } },
        { 11, 8, 2, { 32, 32 } }, { 12, 8, 4, { 16, 16, 16, 16 } }, { 14, 16, 4, { 32, 32, 32, 32 } },
        { 16, 2, 3, { 5, 6, 5 } }, { 17, 2, 4, { 5, 5, 5, 1 } }, { 18, 2, 4, { 1, 5, 5, 5 } },
        { 19, 2, 4, { 4, 4, 4, 4 } },
    };
    size_t i;
    int k;

    for (i = 0; i < ARRAY_SIZE(t); i++) {
        if (t[i].fmt == fmt) {
            uint32_t at = 0;

            for (k = 0; k < t[i].n; k++) {
                b[k] = t[i].b[k];
                o[k] = at;
                at += b[k];
            }
            *bpp = t[i].bpp;
            return t[i].n;
        }
    }
    return 0;
}

static uint32_t gfx_get_bits(const uint8_t *p, uint32_t at, uint32_t bits)
{
    uint64_t v = ldl_le_p(p + at / 32 * 4) >> (at % 32);

    return bits == 32 ? (uint32_t)v : (uint32_t)v & ((1u << bits) - 1);
}

/* a pixel's bytes to R, G, B, A: floats, or integers for UINT and SINT */
static void gfx_cb_unpack(const struct gfx_target *t, const uint8_t *raw, uint32_t c[4])
{
    uint8_t p[16] = { 0 };
    int k;

    memcpy(p, raw, t->bpp);
    c[0] = c[1] = c[2] = 0;
    c[3] = t->ntype == 4 || t->ntype == 5 ? 1 : sh_u(1.0f);
    for (k = 0; k < t->n; k++) {
        uint32_t v = gfx_get_bits(p, t->shift[k], t->bits[k]), o = t->order[k];

        if (t->bits[k] == 11 || (t->bits[k] == 10 && t->n == 3)) {
            c[o] = sh_u(gfx_small_float(v, t->bits[k] == 11 ? 6 : 5));
        } else if (t->ntype == 6 && o < 3) {
            c[o] = sh_unpack(v, t->bits[k], 9);
        } else {
            c[o] = sh_unpack(v, t->bits[k], t->ntype == 6 ? 0 : t->ntype);
        }
    }
}

static void gfx_cb_pack(const struct gfx_target *t, const uint32_t c[4], uint8_t *raw)
{
    uint8_t p[16] = { 0 };
    int k;

    for (k = 0; k < t->n; k++) {
        uint32_t o = t->order[k], v = c[o], at = t->shift[k];

        if (t->bits[k] == 11 || (t->bits[k] == 10 && t->n == 3)) {
            v = gfx_to_small(sh_f(v), t->bits[k] == 11 ? 6 : 5);
        } else if (t->ntype == 6) {
            float f = sh_f(v);

            f = f > 0.0f ? MIN(f, 1.0f) : 0.0f;
            v = sh_pack(sh_u(o < 3 ? gfx_to_srgb(f) : f), t->bits[k], 0);
        } else if (t->ntype == 4 && t->bits[k] < 32) {
            v = MIN(v, (1u << t->bits[k]) - 1);
        } else if (t->ntype == 5 && t->bits[k] < 32) {
            int32_t m = (1 << (t->bits[k] - 1)) - 1;

            v = (uint32_t)MAX(MIN((int32_t)v, m), -m - 1) & ((1u << t->bits[k]) - 1);
        } else {
            v = sh_pack(v, t->bits[k], t->ntype);
        }
        stl_le_p(p + at / 32 * 4, ldl_le_p(p + at / 32 * 4) | v << (at % 32));
    }
    memcpy(raw, p, t->bpp);
}

/* colour buffer n as the registers say */
static void gfx_target(GWGcnState *s, struct gfx_draw *d, int n)
{
    static const uint8_t ord[4][4][4] = {               /* [components - 1][swap] */
        { { 0 }, { 1 }, { 2 }, { 3 } },
        { { 0, 1 }, { 0, 3 }, { 1, 0 }, { 3, 0 } },
        { { 0, 1, 2 }, { 0, 1, 3 }, { 2, 1, 0 }, { 3, 1, 0 } },
        { { 0, 1, 2, 3 }, { 2, 1, 0, 3 }, { 3, 2, 1, 0 }, { 3, 0, 1, 2 } },
    };
    const uint32_t *r = &s->regs[mmCB_COLOR0_BASE + n * CB_STRIDE];
    struct gfx_target *t = &d->cb[n];
    uint32_t info = r[CB_INFO];
    int k;

    memset(t, 0, sizeof(*t));
    t->mask = (s->regs[mmCB_TARGET_MASK] >> (n * 4)) & 15;
    if (!r[CB_BASE] || !((info >> 2) & 0x1f)) {
        return;
    }
    t->info = info;
    t->fmt = (info >> 2) & 0x1f;
    t->ntype = (info >> 8) & 7;
    t->swap = (info >> 11) & 3;
    t->n = gfx_cb_layout(t->fmt, t->bits, t->shift, &t->bpp);
    if (!t->n) {
        gfx_warn(s, "colour format", info);
        return;
    }
    for (k = 0; k < t->n; k++) {
        t->order[k] = ord[t->n - 1][t->swap][k];
    }
    t->pitch = ((r[CB_PITCH] & 0x7ff) + 1) * 8;
    t->slice = ((r[CB_SLICE] & 0x3fffff) + 1) * 64;
    t->lines = t->slice / t->pitch;
    t->base = ((uint64_t)r[CB_BASE] << 8) + (uint64_t)(r[CB_VIEW] & 0x7ff) * t->slice * t->bpp;
    t->cmask = (info & (1u << 13)) && !(info & (1u << 28)) ? (uint64_t)r[CB_CMASK] << 8 : 0;
    t->dcc = info & (1u << 28) ? (uint64_t)r[CB_DCC_BASE] << 8 : 0;
    t->blend = s->regs[mmCB_BLEND0_CONTROL + n];
    stl_le_p(t->clear, r[CB_CLEAR0]);
    stl_le_p(t->clear + 4, r[CB_CLEAR1]);
    memcpy(t->clear + 8, t->clear, 8);
    if ((r[CB_ATTRIB] >> 12) & 7) {
        gfx_warn(s, "samples: the first alone", r[CB_ATTRIB]);
    }
    t->on = true;
}

/* before a pixel is touched: a tile or block the compression data calls
 * cleared gets its colour in memory */
static void gfx_cb_expand(GWGcnState *s, struct gfx_draw *d, struct gfx_target *t, int x, int y)
{
    uint8_t line[256];
    uint32_t i, k;

    if (t->cmask) {
        uint64_t tile = (uint64_t)(y / 8) * (t->pitch / 8) + x / 8, at = t->cmask + tile / 2;
        uint8_t v;

        gw_gcn_vm_rw(s, d->vmid, at, &v, 1, false);
        if ((v >> (tile % 2 * 4)) & 15) {
            return;
        }
        for (i = 0; i < 8; i++) {
            memcpy(line + i * t->bpp, t->clear, t->bpp);
        }
        for (i = 0; i < 8; i++) {
            gw_gcn_vm_rw(s, d->vmid, t->base + ((uint64_t)((y & ~7) + i) * t->pitch + (x & ~7)) * t->bpp, line,
                         8 * t->bpp, true);
        }
        v |= 15 << (tile % 2 * 4);
        gw_gcn_vm_rw(s, d->vmid, at, &v, 1, true);
    } else if (t->dcc) {
        uint64_t off = ((uint64_t)y * t->pitch + x) * t->bpp, at = t->dcc + (off >> 8);
        uint32_t c[4];
        uint8_t v, p[16];

        gw_gcn_vm_rw(s, d->vmid, at, &v, 1, false);
        if (v == 0xff) {
            return;
        }
        if (gfx_dcc_colour(v, t->ntype, c)) {
            gfx_cb_pack(t, c, p);
        } else if (v == 0x20) {                         /* CLEAR_WORD0, 1 */
            memcpy(p, t->clear, 16);
        } else {
            gfx_warn(s, "DCC code", v);
            return;
        }
        for (k = 0; k < 256; k += t->bpp) {
            memcpy(line + k, p, t->bpp);
        }
        gw_gcn_vm_rw(s, d->vmid, t->base + (off & ~255ull), line, 256, true);
        v = 0xff;
        gw_gcn_vm_rw(s, d->vmid, at, &v, 1, true);
    }
}

/* the whole buffer: "eliminate fast clear", "decompress" and the like */
static void gfx_cb_decompress(GWGcnState *s, struct gfx_draw *d, struct gfx_target *t)
{
    uint32_t x, y;

    for (y = d->scis[1]; y < MIN(d->scis[3], t->lines); y++) {
        for (x = d->scis[0]; x < MIN(d->scis[2], t->pitch); x++) {
            gfx_cb_expand(s, d, t, x, y);
        }
    }
}

/* ---- blending ------------------------------------------------------------------ */

static float gfx_factor(uint32_t f, int c, const float *src, const float *dst, const float *src1, const float *k)
{
    switch (f) {
    case 0: return 0.0f;
    case 1: return 1.0f;
    case 2: return src[c];
    case 3: return 1.0f - src[c];
    case 4: return src[3];
    case 5: return 1.0f - src[3];
    case 6: return dst[3];
    case 7: return 1.0f - dst[3];
    case 8: return dst[c];
    case 9: return 1.0f - dst[c];
    case 10: return c == 3 ? 1.0f : MIN(src[3], 1.0f - dst[3]);
    case 13: return k[c];
    case 14: return 1.0f - k[c];
    case 15: return src1[c];
    case 16: return 1.0f - src1[c];
    case 17: return src1[3];
    case 18: return 1.0f - src1[3];
    case 19: return k[3];
    case 20: return 1.0f - k[3];
    }
    return 1.0f;
}

static float gfx_combine(uint32_t fn, float s, float d, float fs, float fd)
{
    switch (fn) {
    case 1: return s * fs - d * fd;
    case 2: return MIN(s, d);
    case 3: return MAX(s, d);
    case 4: return d * fd - s * fs;
    }
    return s * fs + d * fd;
}

static void gfx_cb_write(GWGcnState *s, struct gfx_draw *d, struct gfx_target *t, int x, int y,
                         const uint32_t col[4], const uint32_t col1[4])
{
    uint64_t at = t->base + ((uint64_t)y * t->pitch + x) * t->bpp;
    bool isint = t->ntype == 4 || t->ntype == 5, blend = (t->blend & (1u << 30)) && !isint;
    uint32_t have = 0, out[4], old[4];
    uint8_t raw[16], was[16];
    int k;

    if ((uint32_t)x >= t->pitch || (uint32_t)y >= t->lines) {
        return;
    }
    gfx_cb_expand(s, d, t, x, y);
    memcpy(out, col, sizeof(out));
    for (k = 0; k < t->n; k++) {
        have |= 1u << t->order[k];
    }
    if (blend || (t->mask & have) != have || d->rop != 0xcc) {
        gw_gcn_vm_rw(s, d->vmid, at, was, t->bpp, false);
        gfx_cb_unpack(t, was, old);
    }
    if (blend) {
        bool sep = t->blend & (1u << 29), clamp = t->ntype == 0 || t->ntype == 6;
        float fs[4], fd[4], f1[4], kc[4];

        for (k = 0; k < 4; k++) {
            fs[k] = sh_f(col[k]);
            f1[k] = sh_f(col1[k]);
            fd[k] = sh_f(old[k]);
            kc[k] = sh_f(s->regs[mmCB_BLEND_RED + k]);
            if (clamp) {
                fs[k] = fs[k] > 0.0f ? MIN(fs[k], 1.0f) : 0.0f;
                f1[k] = f1[k] > 0.0f ? MIN(f1[k], 1.0f) : 0.0f;
                kc[k] = kc[k] > 0.0f ? MIN(kc[k], 1.0f) : 0.0f;
            }
        }
        for (k = 0; k < 4; k++) {
            uint32_t b = k == 3 && sep ? t->blend >> 16 : t->blend;

            out[k] = sh_u(gfx_combine((b >> 5) & 7, fs[k], fd[k], gfx_factor(b & 0x1f, k, fs, fd, f1, kc),
                                      gfx_factor((b >> 8) & 0x1f, k, fs, fd, f1, kc)));
        }
    }
    for (k = 0; k < 4; k++) {
        if (!(t->mask & (1u << k)) && (have & (1u << k))) {
            out[k] = old[k];
        }
    }
    gfx_cb_pack(t, out, raw);
    if (d->rop != 0xcc) {                               /* bits 0-3 and 4-7 alike: source and destination */
        for (k = 0; k < (int)t->bpp; k++) {
            uint8_t a = raw[k], b = was[k], v = 0;

            v |= d->rop & 1 ? ~a & ~b : 0;
            v |= d->rop & 2 ? ~a & b : 0;
            v |= d->rop & 4 ? a & ~b : 0;
            v |= d->rop & 8 ? a & b : 0;
            raw[k] = v;
        }
    }
    gw_gcn_vm_rw(s, d->vmid, at, raw, t->bpp, true);
}

/* an export's four values: 32-bit registers, or halves (COMPR) as the
 * target's export format says; missing ones 0 */
static void gfx_mrt(const struct gw_exp *x, int n, uint32_t fmt, int l, uint32_t c[4])
{
    int k;

    c[0] = c[1] = c[2] = c[3] = 0;
    if (!x->mrt_compr[n]) {
        switch (fmt) {
        case 3:                                         /* 32_AR: red in x, alpha in y */
            c[0] = x->mrt[n][0][l];
            c[3] = x->mrt[n][1][l];
            return;
        }
        for (k = 0; k < 4; k++) {
            c[k] = x->mrt_en[n] & (1u << k) ? x->mrt[n][k][l] : 0;
        }
        return;
    }
    for (k = 0; k < 4; k++) {
        uint32_t v = (x->mrt[n][k / 2][l] >> (k % 2 * 16)) & 0xffff;

        switch (fmt) {
        case 5: c[k] = sh_u((float)v / 65535.0f); break;
        case 6: c[k] = sh_u(MAX((float)(int16_t)v / 32767.0f, -1.0f)); break;
        case 7: c[k] = v; break;
        case 8: c[k] = (uint32_t)(int16_t)v; break;
        default: c[k] = sh_u(sh_h2f(v)); break;
        }
    }
}

/* ---- depth and stencil ------------------------------------------------------------ */

static void gfx_depth_setup(GWGcnState *s, struct gfx_draw *d)
{
    uint32_t *r = s->regs, zi = r[mmDB_Z_INFO], size = r[mmDB_DEPTH_SIZE];

    d->dctl = r[mmDB_DEPTH_CONTROL];
    d->dshader = r[mmDB_SHADER_CONTROL];
    d->drender = r[mmDB_RENDER_CONTROL];
    d->zfmt = zi & 3;
    d->zbpp = d->zfmt == 1 ? 2 : 4;
    d->zstep = d->zbpp;
    d->ststep = 1;
    d->zpitch = ((size & 0x7ff) + 1) * 8;
    d->zslice = ((r[mmDB_DEPTH_SLICE] & 0x3fffff) + 1) * 64;
    d->zlayer = r[mmDB_DEPTH_VIEW] & 0x7ff;
    d->z = d->zfmt ? ((uint64_t)r[mmDB_Z_WRITE_BASE] << 8) + (uint64_t)d->zlayer * d->zslice * d->zbpp : 0;
    d->st = r[mmDB_STENCIL_INFO] & 1 ?
            ((uint64_t)r[mmDB_STENCIL_WRITE_BASE] << 8) + (uint64_t)d->zlayer * d->zslice : 0;
    d->htile = (zi & (1u << 29)) && (d->z || d->st) ? (uint64_t)r[mmDB_HTILE_DATA_BASE] << 8 : 0;
#ifdef GW_AVIVO_GCN
    if (s->zs_shared && d->z) {                         /* R600: 8_24 in four bytes, or a float and the stencil in eight */
        d->zstep = d->ststep = s->zs_shared;
        d->z = ((uint64_t)r[mmDB_Z_WRITE_BASE] << 8) + (uint64_t)d->zlayer * d->zslice * d->zstep;
        d->st = d->z + (s->zs_shared == 4 ? 3 : 4);
        d->zbpp = s->zs_shared == 4 ? 3 : 4;
    }
#endif
    if (!d->z) {
        d->dctl &= ~6u;
    }
    if (!d->st) {
        d->dctl &= ~1u;
    }
}

static uint32_t gfx_z_pack(struct gfx_draw *d, float z)
{
    if (d->zfmt == 3) {
        return sh_u(z);
    }
    z = z > 0.0f ? MIN(z, 1.0f) : 0.0f;
    return d->zfmt == 1 ? (uint32_t)lrintf(z * 65535.0f) : (uint32_t)lrint((double)z * 16777215.0);
}

static uint64_t gfx_z_at(struct gfx_draw *d, int x, int y)
{
    return d->z + ((uint64_t)y * d->zpitch + x) * d->zstep;
}

static uint64_t gfx_st_at(struct gfx_draw *d, int x, int y)
{
    return d->st + ((uint64_t)y * d->zpitch + x) * d->ststep;
}

/* a tile HTILE calls cleared (ZMASK 0; SMEM 0 for the stencil) gets its
 * values in memory */
static void gfx_z_expand(GWGcnState *s, struct gfx_draw *d, int x, int y)
{
    uint64_t at = d->htile + ((uint64_t)(y / 8) * (d->zpitch / 8) + x / 8) * 4;
    bool sten = !(s->regs[mmDB_STENCIL_INFO] & (1u << 29)) && d->st;
    uint32_t h, was, i, zclear;
    uint8_t line[32];

    if (!d->htile) {
        return;
    }
    h = was = gw_gcn_rd32(s, d->vmid, at);
    if (d->z && !(h & 0xf)) {
        zclear = gfx_z_pack(d, sh_f(s->regs[mmDB_DEPTH_CLEAR]));
#ifdef GW_AVIVO_GCN
        if (d->ststep > 1) {
            uint32_t v = cpu_to_le32(zclear);

            for (i = 0; i < 64; i++) {
                gw_gcn_vm_rw(s, d->vmid, gfx_z_at(d, (x & ~7) + i % 8, (y & ~7) + i / 8), &v, d->zbpp, true);
            }
            goto done;
        }
#endif
        for (i = 0; i < 8; i++) {
            if (d->zbpp == 2) {
                stw_le_p(line + i * 2, zclear);
            } else {
                stl_le_p(line + i * 4, zclear);
            }
        }
        for (i = 0; i < 8; i++) {
            gw_gcn_vm_rw(s, d->vmid, d->z + ((uint64_t)((y & ~7) + i) * d->zpitch + (x & ~7)) * d->zbpp, line,
                         8 * d->zbpp, true);
        }
#ifdef GW_AVIVO_GCN
done:
#endif
        h |= 0xf;
    }
    if (sten && !((h >> 8) & 3)) {
        memset(line, s->regs[mmDB_STENCIL_CLEAR] & 0xff, 8);
        for (i = 0; i < 64; i += d->ststep > 1 ? 1 : 8) {
            gw_gcn_vm_rw(s, d->vmid, gfx_st_at(d, (x & ~7) + i % 8, (y & ~7) + i / 8), line, d->ststep > 1 ? 1 : 8, true);
        }
        h |= 3u << 8;
    }
    if (h != was) {
        gw_gcn_wr32(s, d->vmid, at, h);
    }
}

static bool gfx_cmp(uint32_t fn, double a, double b)
{
    return (fn & 1 && a < b) || (fn & 2 && a == b) || (fn & 4 && a > b);
}

static uint8_t gfx_stencil_op(uint32_t op, uint8_t v, uint8_t ref, uint8_t opval)
{
    switch (op) {
    case 1: return 0;
    case 2: return 0xff;
    case 3: return ref;                                 /* REPLACE_TEST */
    case 4: return opval;                               /* REPLACE_OP */
    case 5: return v + opval > 255 ? 255 : v + opval;
    case 6: return v < opval ? 0 : v - opval;
    case 7: return ~v;
    case 8: return v + opval;
    case 9: return v - opval;
    case 10: return v & opval;
    case 11: return v | opval;
    case 12: return v ^ opval;
    }
    return v;
}

/* the depth and stencil tests and writes of one pixel; true: it passes */
static bool gfx_depth_test(GWGcnState *s, struct gfx_draw *d, int x, int y, float z)
{
    uint32_t *r = s->regs;
    uint64_t at = gfx_z_at(d, x, y), sat = gfx_st_at(d, x, y);
    bool zok = true, sok = true, back = !d->front && (d->dctl & 0x80);
    bool zclear = (d->drender & 1) && d->z, sclear = (d->drender & 2) && d->st;
    uint32_t zv, zo = 0;
    uint8_t sv = 0;

    if ((d->drender & 0x60) && (uint32_t)x < d->zpitch && (uint64_t)y * d->zpitch < d->zslice) {
        gfx_z_expand(s, d, x, y);                       /* "decompress" in place */
    }
    if (!(d->dctl & 0xf) && !zclear && !sclear) {
        return true;
    }
    if ((uint32_t)x >= d->zpitch || (uint64_t)y * d->zpitch >= d->zslice) {
        return true;
    }
    gfx_z_expand(s, d, x, y);
    zv = gfx_z_pack(d, zclear ? sh_f(r[mmDB_DEPTH_CLEAR]) : z);
    if ((d->dctl & 2) && !zclear) {
        gw_gcn_vm_rw(s, d->vmid, at, &zo, d->zbpp, false);
        zo = le32_to_cpu(zo);
        if (d->zfmt == 2) {
            zo &= 0xffffff;
        }
        zok = d->zfmt == 3 ? gfx_cmp((d->dctl >> 4) & 7, sh_f(zv), sh_f(zo)) :
                             gfx_cmp((d->dctl >> 4) & 7, zv, zo);
    }
    if (sclear) {
        sv = r[mmDB_STENCIL_CLEAR];
        gw_gcn_vm_rw(s, d->vmid, sat, &sv, 1, true);
    } else if (d->dctl & 1) {
        uint32_t ref = r[mmDB_STENCILREFMASK + back], ops = r[mmDB_STENCIL_CONTROL] >> (back ? 12 : 0);
        uint32_t fn = (d->dctl >> (back ? 20 : 8)) & 7, mask = (ref >> 8) & 0xff, wm = (ref >> 16) & 0xff, op;
        uint8_t nv;

        gw_gcn_vm_rw(s, d->vmid, sat, &sv, 1, false);
        sok = gfx_cmp(fn, ref & mask & 0xff, sv & mask);
        op = !sok ? ops & 15 : !zok ? (ops >> 8) & 15 : (ops >> 4) & 15;
        nv = gfx_stencil_op(op, sv, ref & 0xff, ref >> 24);
        nv = (nv & wm) | (sv & ~wm);
        if (nv != sv) {
            gw_gcn_vm_rw(s, d->vmid, sat, &nv, 1, true);
        }
    }
    if (zok && sok && (((d->dctl & 6) == 6) || zclear)) {
        zv = cpu_to_le32(zv);
        gw_gcn_vm_rw(s, d->vmid, at, &zv, d->zbpp, true);
    }
    return zok && sok;
}

/* ---- pixel waves -------------------------------------------------------------------- */

/* one wave: exports, quads' neighbours included */
static void gfx_ps_flush(GWGcnState *s, struct gfx_draw *d)
{
    uint32_t *r = s->regs;
    uint64_t pgm = ((uint64_t)r[mmSPI_SHADER_PGM_LO_PS] << 8) |
                   ((uint64_t)(r[mmSPI_SHADER_PGM_LO_PS + 1] & 0xff) << 40);
    uint32_t rsrc2 = r[mmSPI_SHADER_PGM_RSRC2_PS], nuser = (rsrc2 >> 1) & 0x1f, addr = r[mmSPI_PS_INPUT_ADDR];
    uint32_t zf = r[mmSPI_SHADER_Z_FORMAT] & 15, cf = r[mmSPI_SHADER_COL_FORMAT], v = 0, i;
    bool late = (d->dshader & ((1u << 0) | (1u << 6))) && !(d->dshader & (1u << 12));
    struct gw_wave *w = d->w;
    struct gw_exp *x = d->x;
    struct gw_group g = { .w = w, .nwaves = 1, .vmid = d->vmid };
    uint64_t live = d->cover;
    int l, n;

    if (!d->npix) {
        return;
    }
    d->tried += ctpop64(live);
    if (!late) {
        for (l = 0; l < SH_WAVE; l++) {
            if ((live >> l & 1) && !gfx_depth_test(s, d, d->px[l], d->py[l], d->pz[l])) {
                live &= ~(1ull << l);
            }
        }
    }
#ifdef GW_AVIVO_GCN
    if (live && pgm && !(d->drender & 0xc) && s->r6) {
        memset(x->mrt_en, 0, sizeof(x->mrt_en));
        live = r6_pixels(s, d, live);
    } else
#endif
    if (live && pgm && !(d->drender & 0xc)) {
        memset(w, 0, sizeof(*w));
        memset(x->mrt_en, 0, sizeof(x->mrt_en));
        x->vm = false;
        w->gfx = x;
        w->pc = pgm;
        w->exec = live;
        for (i = 0; i < nuser; i++) {
            w->s[i] = r[mmSPI_SHADER_USER_DATA_PS_0 + i];
        }
        w->s[nuser] = 0;                                /* the primitive mask: M0 for the parameters */
#define VG(val) do { for (l = 0; l < SH_WAVE; l++) { w->v[v][l] = (val); } v++; } while (0)
        for (i = 0; i < 3; i++) {                       /* perspective: sample, centre, centroid */
            if (addr & (1u << i)) {
                VG(sh_u(d->bc[l].i));
                VG(sh_u(d->bc[l].j));
            }
        }
        if (addr & 8) {                                 /* pull model: I/W, J/W, 1/W */
            VG(sh_u(d->bc[l].i / d->bc[l].w));
            VG(sh_u(d->bc[l].j / d->bc[l].w));
            VG(sh_u(1.0f / d->bc[l].w));
        }
        for (i = 4; i < 7; i++) {
            if (addr & (1u << i)) {
                VG(sh_u(d->bc[l].il));
                VG(sh_u(d->bc[l].jl));
            }
        }
        if (addr & 0x80) {
            VG(0);
        }
        if (addr & 0x100) {
            VG(sh_u(d->px[l] + 0.5f));
        }
        if (addr & 0x200) {
            VG(sh_u(d->py[l] + 0.5f));
        }
        if (addr & 0x400) {
            VG(sh_u(d->pz[l]));
        }
        if (addr & 0x800) {
            VG(sh_u(d->bc[l].w));
        }
        if (addr & 0x1000) {
            VG(d->front ? ~0u : 0);
        }
        if (addr & 0x2000) {
            VG(0);
        }
        if (addr & 0x4000) {
            VG(1);
        }
        if (addr & 0x8000) {
            VG((d->px[l] & 0xffff) | (uint32_t)d->py[l] << 16);
        }
#undef VG
        while (!w->done) {
            sh_run(s, &g, w);
        }
        live &= x->vm ? x->valid : w->exec;
    } else if (live && (d->drender & 0xc)) {            /* DB to CB copy: depth or stencil as red */
        memset(x->mrt_en, 0, sizeof(x->mrt_en));
        x->mrt_en[0] = 15;
        x->mrt_compr[0] = false;
        cf = 9;
        for (l = 0; l < SH_WAVE; l++) {
            uint32_t zv = 0;
            uint8_t sv = 0;

            x->mrt[0][1][l] = x->mrt[0][2][l] = x->mrt[0][3][l] = 0;
            if (!(live >> l & 1)) {
                continue;
            }
            gfx_z_expand(s, d, d->px[l], d->py[l]);
            if (d->drender & 4) {
                gw_gcn_vm_rw(s, d->vmid, gfx_z_at(d, d->px[l], d->py[l]), &zv, d->zbpp, false);
                zv = le32_to_cpu(zv);
                x->mrt[0][0][l] = d->zfmt == 3 ? zv : sh_u(d->zfmt == 1 ? zv / 65535.0f :
                                                           (zv & 0xffffff) / 16777215.0f);
            }
            if (d->drender & 8) {
                gw_gcn_vm_rw(s, d->vmid, gfx_st_at(d, d->px[l], d->py[l]), &sv, 1, false);
                x->mrt[0][d->drender & 4 ? 1 : 0][l] = sv;
            }
        }
    }
    if (late) {
        for (l = 0; l < SH_WAVE; l++) {
            float z = d->pz[l];

            if ((d->dshader & 1) && x->mrt_en[8] && zf) {
                z = sh_f(x->mrt[8][0][l]);
            }
            if ((live >> l & 1) && !gfx_depth_test(s, d, d->px[l], d->py[l], z)) {
                live &= ~(1ull << l);
            }
        }
    }
    if (s->trace && live && !d->passed) {
        l = ctz64(live);
        fprintf(stderr, "gw-gcn:   first pixel %d %d depth %g: export on %x half %d: %08x %08x %08x %08x, mask %x format %x\n",
                d->px[l], d->py[l], d->pz[l], x->mrt_en[0], x->mrt_compr[0], x->mrt[0][0][l], x->mrt[0][1][l],
                x->mrt[0][2][l], x->mrt[0][3][l], d->cb[0].mask, cf);
    }
    d->passed += ctpop64(live);
    for (n = 0; n < 8 && d->cbmode == 1; n++) {
        struct gfx_target *t = &d->cb[n];
        bool dual = n == 0 && x->mrt_en[1] && ((t->blend & 0x1f) >= 15 || ((t->blend >> 8) & 0x1f) >= 15);

        if (!t->on || !t->mask || !x->mrt_en[n] || !((cf >> (n * 4)) & 15)) {
            continue;
        }
        for (l = 0; l < SH_WAVE; l++) {
            uint32_t c[4], c1[4] = { 0 };

            if (live >> l & 1) {
                gfx_mrt(x, n, (cf >> (n * 4)) & 15, l, c);
                if (dual) {
                    gfx_mrt(x, 1, (cf >> 4) & 15 ? (cf >> 4) & 15 : cf & 15, l, c1);
                }
                gfx_cb_write(s, d, t, d->px[l], d->py[l], c, c1);
            }
        }
        if (dual) {
            break;
        }
    }
    d->npix = 0;
    d->cover = 0;
}

/* ---- the rasterizer -------------------------------------------------------------------- */

/* a corner after clipping: clip space, and where it lies in its triangle */
struct gfx_clip {
    double p[4], b[3];
};

struct gfx_scr {
    double x, y, z, iw, b[3];
};

static void gfx_raster(GWGcnState *s, struct gfx_draw *d, const struct gfx_scr *t0, const struct gfx_scr *t1,
                       const struct gfx_scr *t2, double zbias)
{
    const struct gfx_scr *v[3] = { t0, t1, t2 };
    int64_t X[3], Y[3], area, A[3], B[3], C[3];
    int64_t minx, miny, maxx, maxy, x, y;
    int k, q;

    for (k = 0; k < 3; k++) {
        if (!(fabs(v[k]->x) < 1e6 && fabs(v[k]->y) < 1e6)) {
            /* far outside: no subpixel grid there, but the picture's part is right */
            if (!(fabs(v[k]->x) < 1e9 && fabs(v[k]->y) < 1e9)) {
                return;
            }
        }
        X[k] = llrint(v[k]->x * 256.0);                 /* 1/256 of a pixel */
        Y[k] = llrint(v[k]->y * 256.0);
    }
    area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (!area) {
        return;
    }
    if (area < 0) {                                     /* one direction for the edges */
        const struct gfx_scr *tv = v[1];
        int64_t t = X[1];

        X[1] = X[2]; X[2] = t;
        t = Y[1]; Y[1] = Y[2]; Y[2] = t;
        v[1] = v[2]; v[2] = tv;
        area = -area;
    }
    minx = MAX(MIN(MIN(X[0], X[1]), X[2]) >> 8, (int64_t)d->scis[0]);
    miny = MAX(MIN(MIN(Y[0], Y[1]), Y[2]) >> 8, (int64_t)d->scis[1]);
    maxx = MIN((MAX(MAX(X[0], X[1]), X[2]) >> 8) + 1, (int64_t)d->scis[2]);
    maxy = MIN((MAX(MAX(Y[0], Y[1]), Y[2]) >> 8) + 1, (int64_t)d->scis[3]);
    for (k = 0; k < 3; k++) {                           /* edge k: opposite corner k */
        int a = (k + 1) % 3, b = (k + 2) % 3;
        int64_t dx = X[b] - X[a], dy = Y[b] - Y[a];

        A[k] = -dy;
        B[k] = dx;
        C[k] = dy * X[a] - dx * Y[a];
        /* pixels on an edge belong to the triangle left of or above it */
        if (!(dy < 0 || (dy == 0 && dx > 0))) {
            C[k]--;
        }
    }
    for (y = miny & ~1ll; y < maxy; y += 2) {
        for (x = minx & ~1ll; x < maxx; x += 2) {
            uint32_t cov = 0;

            for (q = 0; q < 4; q++) {
                int64_t px = x + (q & 1), py = y + (q >> 1), sx = px * 256 + 128, sy = py * 256 + 128;

                if (px < minx || py < miny || px >= maxx || py >= maxy) {
                    continue;
                }
                if (A[0] * sx + B[0] * sy + C[0] >= 0 && A[1] * sx + B[1] * sy + C[1] >= 0 &&
                    A[2] * sx + B[2] * sy + C[2] >= 0) {
                    cov |= 1u << q;
                }
            }
            if (!cov) {
                continue;
            }
            for (q = 0; q < 4; q++) {                   /* the whole quad: the derivatives need it */
                int l = d->npix++;
                double sx = (x + (q & 1)) * 256.0 + 128.0, sy = (y + (q >> 1)) * 256.0 + 128.0, e[3], iw, z, bp[3];

                for (k = 0; k < 3; k++) {
                    int a = (k + 1) % 3, b = (k + 2) % 3;

                    e[k] = ((double)(X[b] - X[a]) * (sy - Y[a]) - (double)(Y[b] - Y[a]) * (sx - X[a])) / area;
                }
                iw = e[0] * v[0]->iw + e[1] * v[1]->iw + e[2] * v[2]->iw;
                z = e[0] * v[0]->z + e[1] * v[1]->z + e[2] * v[2]->z + zbias;
                for (k = 0; k < 3; k++) {
                    bp[k] = (e[0] * v[0]->iw * v[0]->b[k] + e[1] * v[1]->iw * v[1]->b[k] +
                             e[2] * v[2]->iw * v[2]->b[k]) / iw;
                }
                d->px[l] = (int)x + (q & 1);
                d->py[l] = (int)y + (q >> 1);
                z = z < d->zmin ? d->zmin : z > d->zmax ? d->zmax : z;
                d->pz[l] = (float)z;
                d->bc[l].i = (float)bp[1];
                d->bc[l].j = (float)bp[2];
                d->bc[l].il = (float)(e[0] * v[0]->b[1] + e[1] * v[1]->b[1] + e[2] * v[2]->b[1]);
                d->bc[l].jl = (float)(e[0] * v[0]->b[2] + e[1] * v[1]->b[2] + e[2] * v[2]->b[2]);
                d->bc[l].w = (float)(1.0 / iw);
                if (cov & (1u << q)) {
                    d->cover |= 1ull << l;
                }
            }
            if (d->npix == SH_WAVE) {
                gfx_ps_flush(s, d);
            }
        }
    }
}

/* the pixel shader's inputs of a primitive: P0, P10, P20 of each attribute */
static void gfx_attrs(GWGcnState *s, struct gfx_draw *d, const struct gfx_vtx *a, const struct gfx_vtx *b,
                      const struct gfx_vtx *c)
{
    static const float def[4][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1, 0 }, { 1, 1, 1, 1 } };
    bool flat_on = s->regs[mmSPI_INTERP_CONTROL_0] & 1;
    int i, k;

    for (i = 0; i < GFX_PARAMS; i++) {
        uint32_t ctl = s->regs[mmSPI_PS_INPUT_CNTL_0 + i], off = ctl & 0x3f;

        for (k = 0; k < 4; k++) {
            float *q = d->x->attr[i][k];

            if (off & 0x20) {
                q[0] = def[(ctl >> 8) & 3][k];
                q[1] = q[2] = 0.0f;
            } else {
                /* copied as bits: integers go through as well */
                memcpy(&q[0], &a->param[off & 31][k], 4);
                q[1] = q[2] = 0.0f;
                if (!((ctl & (1u << 10)) && flat_on)) {
                    q[1] = b->param[off & 31][k] - a->param[off & 31][k];
                    q[2] = c->param[off & 31][k] - a->param[off & 31][k];
                }
            }
        }
    }
}

static void gfx_viewport(struct gfx_draw *d, const struct gfx_clip *c, struct gfx_scr *o)
{
    double iw = 1.0 / c->p[3];

    o->iw = iw;
    o->x = c->p[0] * iw * d->xs + d->xo;
    o->y = c->p[1] * iw * d->ys + d->yo;
    o->z = c->p[2] * iw * d->zs + d->zo;
    memcpy(o->b, c->b, sizeof(o->b));
}

static int gfx_clip_plane(struct gfx_clip *in, int n, struct gfx_clip *out, int plane, bool dx)
{
    int i, k, m = 0;

    for (i = 0; i < n; i++) {
        struct gfx_clip *a = &in[i], *b = &in[(i + 1) % n];
        double da, db;

        switch (plane) {
        case 0: da = a->p[3] - 1e-6; db = b->p[3] - 1e-6; break;
        case 1: da = dx ? a->p[2] : a->p[2] + a->p[3]; db = dx ? b->p[2] : b->p[2] + b->p[3]; break;
        default: da = a->p[3] - a->p[2]; db = b->p[3] - b->p[2]; break;
        }
        if (da >= 0) {
            out[m++] = *a;
        }
        if ((da >= 0) != (db >= 0)) {
            double t = da / (da - db);

            for (k = 0; k < 4; k++) {
                out[m].p[k] = a->p[k] + (b->p[k] - a->p[k]) * t;
            }
            for (k = 0; k < 3; k++) {
                out[m].b[k] = a->b[k] + (b->b[k] - a->b[k]) * t;
            }
            m++;
        }
    }
    return m;
}

static void gfx_triangle(GWGcnState *s, struct gfx_draw *d, const struct gfx_vtx *a, const struct gfx_vtx *b,
                         const struct gfx_vtx *c, bool cull)
{
    uint32_t *r = s->regs, clip = r[mmPA_CL_CLIP_CNTL], su = r[mmPA_SU_SC_MODE_CNTL], vte = r[mmPA_CL_VTE_CNTL];
    const struct gfx_vtx *v[3] = { a, b, c };
    struct gfx_clip p[12], q[12];
    struct gfx_scr sc[12];
    double area = 0, bias = 0;
    int n = 3, i, k;

    memset(p, 0, sizeof(p));
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            p[i].p[k] = v[i]->pos[k];
            if (isnan(p[i].p[k])) {
                return;
            }
        }
        p[i].b[i] = 1.0;
        if (vte & (1u << 8)) {                          /* positions already divided */
            p[i].p[3] = 1.0;
        }
    }
    if (!(clip & (1u << 16))) {
        n = gfx_clip_plane(p, n, q, 0, false);
        if (!(clip & (1u << 26))) {
            n = gfx_clip_plane(q, n, p, 1, clip & (1u << 19));
        } else {
            memcpy(p, q, sizeof(p));
        }
        if (!(clip & (1u << 27))) {
            n = gfx_clip_plane(p, n, q, 2, false);
            memcpy(p, q, sizeof(p));
        }
    }
    if (n < 3) {
        return;
    }
    for (i = 0; i < n; i++) {
        gfx_viewport(d, &p[i], &sc[i]);
    }
    for (i = 1; i < n - 1; i++) {
        area += (sc[i].x - sc[0].x) * (sc[i + 1].y - sc[0].y) - (sc[i + 1].x - sc[0].x) * (sc[i].y - sc[0].y);
    }
    /* y grows downwards: a positive area turns clockwise on the screen */
    d->front = (area < 0) == !(su & 4);
    if (cull && ((d->front && (su & 1)) || (!d->front && (su & 2)))) {
        return;
    }
    if (cull && (su & (d->front ? 1u << 11 : 1u << 12))) {      /* polygon offset */
        const float *po = (const float *)&r[mmPA_SU_POLY_OFFSET_FRONT_SCALE + (d->front ? 0 : 2)];
        double dx1 = sc[1].x - sc[0].x, dy1 = sc[1].y - sc[0].y, dz1 = sc[1].z - sc[0].z;
        double dx2 = sc[2].x - sc[0].x, dy2 = sc[2].y - sc[0].y, dz2 = sc[2].z - sc[0].z;
        double det = dx1 * dy2 - dx2 * dy1, mx = 0, unit;

        if (det != 0) {
            mx = MAX(fabs((dz1 * dy2 - dz2 * dy1) / det), fabs((dx1 * dz2 - dx2 * dz1) / det));
        }
        unit = d->zfmt == 1 ? 1.0 / 65536 : 1.0 / 16777216;
        bias = mx * po[0] / 16.0 + po[1] * unit;
    }
    gfx_attrs(s, d, a, b, c);
    for (i = 1; i < n - 1; i++) {
        gfx_raster(s, d, &sc[0], &sc[i], &sc[i + 1], bias);
    }
    gfx_ps_flush(s, d);                                 /* a wave has one primitive's parameters */
}

/* a line or point as a rectangle on the screen: corners from the centre */
static void gfx_wide(GWGcnState *s, struct gfx_draw *d, const struct gfx_vtx *a, const struct gfx_vtx *b)
{
    uint32_t *r = s->regs;
    struct gfx_scr sa, sb, q[4];
    struct gfx_clip ca = { { 0 } }, cb = { { 0 } };
    double ox, oy;
    int k;

    for (k = 0; k < 4; k++) {
        ca.p[k] = a->pos[k];
        cb.p[k] = b->pos[k];
    }
    ca.b[0] = 1.0;
    cb.b[1] = 1.0;
    if (ca.p[3] <= 0 || cb.p[3] <= 0) {
        return;
    }
    gfx_viewport(d, &ca, &sa);
    gfx_viewport(d, &cb, &sb);
    d->front = true;
    gfx_attrs(s, d, a, b, b);
    if (a == b) {                                       /* a point: half sizes in 1/16 */
        ox = (r[mmPA_SU_POINT_SIZE] >> 16) / 16.0;
        oy = (r[mmPA_SU_POINT_SIZE] & 0xffff) / 16.0;
        if ((r[mmPA_CL_VS_OUT_CNTL] & (1u << 16)) && a->misc[0] > 0) {
            ox = oy = a->misc[0] / 2.0;
        }
        for (k = 0; k < 4; k++) {
            q[k] = sa;
            q[k].x += (k == 1 || k == 2) ? ox : -ox;
            q[k].y += k >= 2 ? oy : -oy;
        }
    } else {                                            /* a line, wide across its lesser direction */
        double hw = MAX((r[mmPA_SU_LINE_CNTL] & 0xffff) / 16.0, 0.5);
        bool xmajor = fabs(sb.x - sa.x) >= fabs(sb.y - sa.y);

        ox = xmajor ? 0 : hw;
        oy = xmajor ? hw : 0;
        q[0] = q[3] = sa;
        q[1] = q[2] = sb;
        q[0].x -= ox; q[1].x -= ox; q[2].x += ox; q[3].x += ox;
        q[0].y -= oy; q[1].y -= oy; q[2].y += oy; q[3].y += oy;
    }
    gfx_raster(s, d, &q[0], &q[1], &q[2], 0);
    gfx_raster(s, d, &q[0], &q[2], &q[3], 0);
    gfx_ps_flush(s, d);
}

/* a rectangle list's rectangle: the fourth corner from the other three */
static void gfx_rect(GWGcnState *s, struct gfx_draw *d, const struct gfx_vtx *v0, const struct gfx_vtx *v1,
                     const struct gfx_vtx *v2)
{
    const struct gfx_vtx *v[3] = { v0, v1, v2 };
    struct gfx_vtx e;
    int c, i, k;

    /* the corner with the right angle: on a line with both others */
    for (c = 0; c < 2; c++) {
        const float *p = v[c]->pos, *a = v[(c + 1) % 3]->pos, *b = v[(c + 2) % 3]->pos;

        if ((p[0] == a[0] && p[1] == b[1]) || (p[1] == a[1] && p[0] == b[0])) {
            break;
        }
    }
    e = *v[c];
    for (k = 0; k < 4; k++) {
        e.pos[k] = v[(c + 1) % 3]->pos[k] + v[(c + 2) % 3]->pos[k] - v[c]->pos[k];
        for (i = 0; i < GFX_PARAMS; i++) {
            e.param[i][k] = v[(c + 1) % 3]->param[i][k] + v[(c + 2) % 3]->param[i][k] - v[c]->param[i][k];
        }
    }
    gfx_triangle(s, d, v[c], v[(c + 1) % 3], v[(c + 2) % 3], false);
    gfx_triangle(s, d, v[(c + 2) % 3], v[(c + 1) % 3], &e, false);
}

/* ---- vertices ---------------------------------------------------------------------------- */

static void gfx_vertices(GWGcnState *s, struct gfx_draw *d, const uint32_t *idx, uint32_t n, uint32_t inst,
                         struct gfx_vtx *out)
{
    uint32_t *r = s->regs, rsrc2 = r[mmSPI_SHADER_PGM_RSRC2_VS], nuser = (rsrc2 >> 1) & 0x1f, i, l, k, p;
    uint64_t pgm = ((uint64_t)r[mmSPI_SHADER_PGM_LO_VS] << 8) |
                   ((uint64_t)(r[mmSPI_SHADER_PGM_LO_VS + 1] & 0xff) << 40);
    struct gw_wave *w = d->w;
    struct gw_exp *x = d->x;
    struct gw_group g = { .w = w, .nwaves = 1, .vmid = d->vmid };

    for (i = 0; i < n; i += SH_WAVE) {
        uint32_t m = MIN(n - i, SH_WAVE);

        memset(w, 0, sizeof(*w));
        memset(x->pos, 0, sizeof(x->pos));
        memset(x->param, 0, sizeof(x->param));
#ifdef GW_AVIVO_GCN
        if (s->r6) {
            r6_vertices(s, d, idx + i, m, inst);
            goto done;
        }
#endif
        w->gfx = x;
        w->pc = pgm;
        w->exec = m == 64 ? ~0ull : (1ull << m) - 1;
        for (k = 0; k < nuser; k++) {
            w->s[k] = r[mmSPI_SHADER_USER_DATA_VS_0 + k];
        }
        for (l = 0; l < m; l++) {
            w->v[0][l] = idx[i + l];
            w->v[1][l] = inst;
        }
        while (!w->done) {
            sh_run(s, &g, w);
        }
#ifdef GW_AVIVO_GCN
done:
#endif
        for (l = 0; l < m; l++) {
            struct gfx_vtx *o = &out[i + l];
            uint32_t vc = r[mmPA_CL_VS_OUT_CNTL], at = 1;

            for (k = 0; k < 4; k++) {
                o->pos[k] = x->pos[0][k][l];
                /* POS1..: the misc vector, then the clip distances, those that are on */
                o->misc[k] = vc & (1u << 21) ? x->pos[1][k][l] : 0.0f;
            }
            at += (vc >> 21) & 1;
            for (p = 0; p < 2; p++) {
                bool on = vc & (1u << (22 + p));

                for (k = 0; k < 4; k++) {
                    o->dist[p * 4 + k] = on && at < 4 ? x->pos[at][k][l] : 0.0f;
                }
                at += on;
            }
            for (p = 0; p < GFX_PARAMS; p++) {
                for (k = 0; k < 4; k++) {
                    memcpy(&o->param[p][k], &x->param[p][k][l], 4);
                }
            }
        }
    }
}

/* scissors: the smallest of all that count */
static void gfx_scissor(GWGcnState *s, struct gfx_draw *d)
{
    uint32_t *r = s->regs;
    static const uint16_t reg[] = { mmPA_SC_SCREEN_SCISSOR_TL, mmPA_SC_WINDOW_SCISSOR_TL,
                                    mmPA_SC_GENERIC_SCISSOR_TL, mmPA_SC_VPORT_SCISSOR_0_TL };
    size_t i;

    d->scis[0] = d->scis[1] = 0;
    d->scis[2] = d->scis[3] = 16384;
    for (i = 0; i < ARRAY_SIZE(reg); i++) {
        uint32_t tl = r[reg[i]], br = r[reg[i] + 1], m = i ? 0x7fff : 0xffff;

        if (i == 3 && !(r[mmPA_SC_MODE_CNTL_0] & 2)) {
            continue;
        }
        d->scis[0] = MAX(d->scis[0], tl & m);
        d->scis[1] = MAX(d->scis[1], (tl >> 16) & m);
        d->scis[2] = MIN(d->scis[2], br & m);
        d->scis[3] = MIN(d->scis[3], (br >> 16) & m);
    }
}

/* all corners outside the same clip plane, or a cull distance */
static bool gfx_culled(GWGcnState *s, const struct gfx_vtx *a, const struct gfx_vtx *b, const struct gfx_vtx *c)
{
    uint32_t vc = s->regs[mmPA_CL_VS_OUT_CNTL];
    int k;

    for (k = 0; k < 8; k++) {
        if ((vc & (0x101u << k)) && a->dist[k] < 0 && b->dist[k] < 0 && c->dist[k] < 0) {
            return true;
        }
    }
    return false;
}

static void gfx_prim(GWGcnState *s, struct gfx_draw *d, const struct gfx_vtx *a, const struct gfx_vtx *b,
                     const struct gfx_vtx *c)
{
    if (gfx_culled(s, a, b, c)) {
        return;
    }
    /* the provoking corner first: flat inputs take P0 */
    if (s->regs[mmPA_SU_SC_MODE_CNTL] & (1u << 19)) {
        gfx_triangle(s, d, c, a, b, true);
    } else {
        gfx_triangle(s, d, a, b, c, true);
    }
}

/* idx[0..n) between two restarts */
static void gfx_assemble(GWGcnState *s, struct gfx_draw *d, uint32_t type, const struct gfx_vtx *v, uint32_t n)
{
    uint32_t i;

    switch (type) {
    case 1:
        for (i = 0; i < n; i++) {
            gfx_wide(s, d, &v[i], &v[i]);
        }
        break;
    case 2:
        for (i = 0; i + 1 < n; i += 2) {
            gfx_wide(s, d, &v[i], &v[i + 1]);
        }
        break;
    case 3: case 0x12:
        for (i = 0; i + 1 < n; i++) {
            gfx_wide(s, d, &v[i], &v[i + 1]);
        }
        if (type == 0x12 && n > 2) {
            gfx_wide(s, d, &v[n - 1], &v[0]);
        }
        break;
    case 4:
        for (i = 0; i + 2 < n; i += 3) {
            gfx_prim(s, d, &v[i], &v[i + 1], &v[i + 2]);
        }
        break;
    case 5: case 0x15:
        for (i = 1; i + 1 < n; i++) {
            gfx_prim(s, d, &v[0], &v[i], &v[i + 1]);
        }
        break;
    case 6:
        for (i = 0; i + 2 < n; i++) {
            gfx_prim(s, d, &v[i], &v[i + 1 + (i & 1)], &v[i + 2 - (i & 1)]);
        }
        break;
    case 0x11:
        for (i = 0; i + 2 < n; i += 3) {
            gfx_rect(s, d, &v[i], &v[i + 1], &v[i + 2]);
        }
        break;
    case 0x13:
        for (i = 0; i + 3 < n; i += 4) {
            gfx_prim(s, d, &v[i], &v[i + 1], &v[i + 3]);
            gfx_prim(s, d, &v[i + 1], &v[i + 2], &v[i + 3]);
        }
        break;
    case 0x14:
        for (i = 0; i + 3 < n; i += 2) {
            gfx_prim(s, d, &v[i], &v[i + 1], &v[i + 3]);
            gfx_prim(s, d, &v[i + 2], &v[i], &v[i + 3]);
        }
        break;
    default:
        gfx_warn(s, "primitive type", type);
    }
}

/* a draw: count indices at ib (0: 0, 1, 2 ...) of size bytes */
static void gw_gcn_draw(GWGcnState *s, int vmid, uint64_t ib, uint32_t size, uint32_t count, uint32_t limit)
{
    uint32_t *r = s->regs, type = r[mmVGT_PRIMITIVE_TYPE] & 0x3f, i, from, inst;
    uint32_t vte = r[mmPA_CL_VTE_CNTL], reset = r[mmVGT_MULTI_PRIM_IB_RESET_INDX], *idx;
    const float *vp = (const float *)&r[mmPA_CL_VPORT_XSCALE], *zr = (const float *)&r[mmPA_SC_VPORT_ZMIN_0];
    bool restart = ib && (r[mmVGT_MULTI_PRIM_IB_RESET_EN] & 1);
    struct gfx_vtx *v;
    struct gfx_draw *d;

    if (s->trace) {
        fprintf(stderr, "gw-gcn: draw type %u, %u indices at %" PRIx64 " (%u bytes each), %u instances, "
                "vmid %d, colour %08x info %08x mode %08x, z info %08x control %08x render %08x\n", type, count, ib,
                size, s->num_instances, vmid, r[mmCB_COLOR0_BASE], r[mmCB_COLOR0_BASE + CB_INFO],
                r[mmCB_COLOR_CONTROL], r[mmDB_Z_INFO], r[mmDB_DEPTH_CONTROL], r[mmDB_RENDER_CONTROL]);
    }
    if (!count) {
        return;
    }
    if (count > GFX_MAX_INDICES) {
        gfx_warn(s, "too many indices", count);
        return;
    }
    if (r[mmVGT_SHADER_STAGES_EN] & 0xff) {
        gfx_warn(s, "geometry or tessellation stages", r[mmVGT_SHADER_STAGES_EN]);
        return;
    }
    if (!r[mmSPI_SHADER_PGM_LO_VS]) {
        return;
    }
    gw_gcn_tlb_start();
    d = g_new0(struct gfx_draw, 1);
    d->x = g_new0(struct gw_exp, 1);
    d->w = g_new0(struct gw_wave, 1);
    d->vmid = vmid;
    d->xs = vte & 1 ? vp[0] : 1.0f;
    d->xo = vte & 2 ? vp[1] : 0.0f;
    d->ys = vte & 4 ? vp[2] : 1.0f;
    d->yo = vte & 8 ? vp[3] : 0.0f;
    d->zs = vte & 16 ? vp[4] : 1.0f;
    d->zo = vte & 32 ? vp[5] : 0.0f;
    d->zmin = MIN(zr[0], zr[1]);
    d->zmax = MAX(zr[0], zr[1]);
    gfx_scissor(s, d);
    d->cbmode = (r[mmCB_COLOR_CONTROL] >> 4) & 7;
    d->rop = (r[mmCB_COLOR_CONTROL] >> 16) & 0xff;
    for (i = 0; i < 8; i++) {
        gfx_target(s, d, i);
    }
    gfx_depth_setup(s, d);
    if (d->cbmode == 2 || d->cbmode >= 5) {             /* eliminate fast clear, FMASK, DCC decompress */
        for (i = 0; i < 8; i++) {
            if (d->cb[i].on) {
                gfx_cb_decompress(s, d, &d->cb[i]);
            }
        }
        goto out;
    }
    if (d->cbmode == 3) {                               /* resolve: one sample is a copy */
        gfx_warn(s, "resolve", d->cbmode);
    }
    idx = g_new(uint32_t, count);
    for (i = 0; i < count; i++) {
        uint32_t x = 0;

        if (!ib) {
            x = i;
        } else if (i < limit) {
            if (gfx_imm) {
                memcpy(&x, gfx_imm + (uint64_t)i * size, size);
            } else {
                gw_gcn_vm_rw(s, vmid, ib + (uint64_t)i * size, &x, size, false);
            }
            x = le32_to_cpu(x);
        }
        idx[i] = x;
    }
    if (restart && size < 4) {
        reset &= (1u << (size * 8)) - 1;
    }
    v = g_new(struct gfx_vtx, count);
    for (inst = 0; inst < MAX(s->num_instances, 1); inst++) {
        for (i = from = 0; i <= count; i++) {
            if (i == count || (restart && idx[i] == reset)) {
                if (i > from) {
                    gfx_vertices(s, d, idx + from, i - from, inst, v);
                    if (s->trace) {
                        uint32_t k;

                        for (k = 0; k < MIN(i - from, 4u); k++) {
                            fprintf(stderr, "gw-gcn:   vertex %u: %g %g %g %g, parameter 0: %g %g %g %g\n",
                                    idx[from + k], v[k].pos[0], v[k].pos[1], v[k].pos[2], v[k].pos[3],
                                    v[k].param[0][0], v[k].param[0][1], v[k].param[0][2], v[k].param[0][3]);
                        }
                        fprintf(stderr, "gw-gcn:   viewport %g %g %g %g %g %g, vte %x, scissor %u %u %u %u, clip %x, "
                                "su %x, inputs %x %x, cntl0 %x\n", d->xs, d->xo, d->ys, d->yo, d->zs, d->zo, vte,
                                d->scis[0], d->scis[1], d->scis[2], d->scis[3], r[mmPA_CL_CLIP_CNTL],
                                r[mmPA_SU_SC_MODE_CNTL], r[mmSPI_PS_INPUT_ENA], r[mmSPI_PS_INPUT_ADDR],
                                r[mmSPI_PS_INPUT_CNTL_0]);
                    }
                    gfx_assemble(s, d, type, v, i - from);
                }
                from = i + 1;
            }
        }
    }
    if (s->trace) {
        fprintf(stderr, "gw-gcn:   %" PRIu64 " pixels tried, %" PRIu64 " passed; depth %" PRIx64 " pitch %u slice %u "
                "htile %" PRIx64 " clear %g, shader ctl %x\n", d->tried, d->passed, d->z, d->zpitch, d->zslice, d->htile,
                sh_f(r[mmDB_DEPTH_CLEAR]), d->dshader);
    }
    s->zpass += d->passed;
    g_free(v);
    g_free(idx);
out:
    gw_gcn_tlb_on = false;
    g_free(d->w);
    g_free(d->x);
    g_free(d);
}

/* ---- the instructions of the 3D stages ---------------------------------------------------- */

static bool sh_exp(struct gw_wave *w, uint32_t w0, uint32_t w1)
{
    uint32_t en = w0 & 15, tgt = (w0 >> 4) & 0x3f, k, l;
    bool compr = w0 & (1u << 10);
    struct gw_exp *x = w->gfx;

    if (!x) {
        return false;
    }
    if (w0 & (1u << 12)) {                              /* VM: the pixels still alive */
        x->valid = w->exec;
        x->vm = true;
    }
    if (tgt <= 8) {
        x->mrt_en[tgt] = en;
        x->mrt_compr[tgt] = compr;
    }
    for (k = 0; k < 4; k++) {
        const uint32_t *v = w->v[(w1 >> (k * 8)) & 0xff];

        if (!(en & (1u << k)) && !(compr && k < 2)) {
            continue;
        }
        for (l = 0; l < SH_WAVE; l++) {
            if (!(w->exec >> l & 1)) {
                continue;
            }
            if (tgt <= 8) {
                x->mrt[tgt][k][l] = v[l];
            } else if (tgt >= 12 && tgt <= 15) {
                memcpy(&x->pos[tgt - 12][k][l], &v[l], 4);
            } else if (tgt >= 32) {
                memcpy(&x->param[tgt - 32][k][l], &v[l], 4);
            }
        }
    }
    return true;
}

/* VINTRP: attribute a, channel c of the wave's primitive */
static bool sh_vintrp(struct gw_wave *w, uint32_t op, uint32_t dst, uint32_t src, uint32_t a, uint32_t c)
{
    const float *q;
    int l;

    if (!w->gfx || a >= GFX_PARAMS) {
        return false;
    }
    q = w->gfx->attr[a][c];
    for (l = 0; l < SH_WAVE; l++) {
        if (!(w->exec >> l & 1)) {
            continue;
        }
        switch (op) {
        case GCN_GFX8_VINTRP_v_interp_p1_f32:           /* P0 + I * P10 */
            w->v[dst][l] = sh_u(q[0] + sh_f(w->v[src][l]) * q[1]);
            break;
        case GCN_GFX8_VINTRP_v_interp_p2_f32:           /* + J * P20 */
            w->v[dst][l] = sh_u(sh_f(w->v[dst][l]) + sh_f(w->v[src][l]) * q[2]);
            break;
        case GCN_GFX8_VINTRP_v_interp_mov_f32: {        /* P10, P20 or P0 itself */
            static const uint8_t sel[4] = { 1, 2, 0, 0 };

            memcpy(&w->v[dst][l], &q[sel[src & 3]], 4);
            break;
        }
        default:
            return false;
        }
    }
    return true;
}
