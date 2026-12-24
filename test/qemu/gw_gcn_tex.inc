/*
 * GPUWIN QEMU GCN model - the texture unit (included by gw_gcn.c)
 *
 * Image descriptors and samplers of GCN 3, mip levels where the hardware
 * looks for them (the padding and tile mode rules of the address library,
 * from the GB_TILE_MODE and GB_MACROTILE_MODE registers), wrap modes and
 * border colours, nearest, linear and mip filters, LOD from the quad's
 * derivatives or the instruction, depth comparison, gather, cube maps,
 * arrays and volumes, BC1 to BC5, image atomics, DCC and HTILE clear codes.
 *
 * Simplified: anisotropic filters are trilinear; a cube's edges are clamped;
 * of a multisampled image every sample is the first; BC6 and BC7 are black.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

#define mmGB_ADDR_CONFIG        0x263e
#define mmGB_TILE_MODE0         0x2644
#define mmGB_MACROTILE_MODE0    0x2664
#define mmTA_BC_BASE_ADDR       0xa020
#ifndef mmTA_CS_BC_BASE_ADDR            /* (GCN 1 has it elsewhere) */
#define mmTA_CS_BC_BASE_ADDR    0xc380
#endif

enum { IMG_1D = 8, IMG_2D, IMG_3D, IMG_CUBE, IMG_1D_ARRAY, IMG_2D_ARRAY, IMG_2D_MSAA, IMG_2D_MSAA_ARRAY };

struct sh_level {
    uint64_t base;
    uint32_t w, h, d;                   /* texels */
    uint32_t pitch, lines;              /* blocks, as padded */
};

struct sh_img {
    uint64_t base, meta;
    uint32_t dfmt, nfmt, width, height, depth, pitch, type, swz[4], tiling, layer0;
    uint32_t first, last;               /* mip levels of the view */
    uint32_t bpp, blk;                  /* bytes per texel or block, texels across a block */
    bool depthtile, isint;
    int n;
    uint32_t bits[4], shift[4];
    struct sh_level lv[16];
};

static uint32_t sh_img_bpp(uint32_t dfmt)
{
    static const uint8_t b[64] = {
        0, 1, 2, 2, 4, 4, 4, 4, 4, 4, 4, 8, 8, 12, 16, 0, 2, 2, 2, 2, 4, 4, 8,
        [32] = 4, 4, 4, 8, 16, 16, 8, 16, 16, 16, [57] = 1, 2,
    };

    return b[dfmt & 63];
}

/* one component of a texel, to its 32-bit register value (floats for the
 * normalized and float formats, integers for uint/sint) */
static uint32_t sh_unpack(uint32_t raw, uint32_t bits, uint32_t nfmt)
{
    uint32_t mask = bits == 32 ? ~0u : (1u << bits) - 1;

    raw &= mask;
    switch (nfmt) {
    case 9:                                             /* srgb, made linear */
        {
            float f = (float)raw / (float)mask;

            return sh_u(f <= 0.04045f ? f / 12.92f : powf((f + 0.055f) / 1.055f, 2.4f));
        }
    case 0:                                             /* unorm */
        return sh_u(bits == 32 ? (float)raw / 4294967295.0f : (float)raw / (float)mask);
    case 1: {                                           /* snorm */
        int32_t v = bits == 32 ? (int32_t)raw : (int32_t)(raw << (32 - bits)) >> (32 - bits);
        float f = (float)v / (float)(mask >> 1);

        return sh_u(f < -1.0f ? -1.0f : f);
    }
    case 2: return sh_u((float)raw);                    /* uscaled */
    case 3: return sh_u((float)((int32_t)(raw << (32 - bits)) >> (32 - bits)));
    case 5: return bits == 32 ? raw : (uint32_t)((int32_t)(raw << (32 - bits)) >> (32 - bits));
    case 7:                                             /* float */
        return bits == 16 ? sh_u(sh_h2f(raw)) : bits == 11 ? sh_u(gfx_small_float(raw, 6)) :
               bits == 10 ? sh_u(gfx_small_float(raw, 5)) : raw;
    default: return raw;                                /* uint */
    }
}

static uint32_t sh_pack(uint32_t v, uint32_t bits, uint32_t nfmt)
{
    uint32_t mask = bits == 32 ? ~0u : (1u << bits) - 1;
    float f = sh_f(v);

    switch (nfmt) {
    case 0: case 9:
        f = isnan(f) ? 0.0f : f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
        return bits == 32 ? (uint32_t)llrint((double)f * 4294967295.0) : (uint32_t)lrintf(f * (float)mask) & mask;
    case 1:
        f = isnan(f) ? 0.0f : f < -1.0f ? -1.0f : f > 1.0f ? 1.0f : f;
        return (uint32_t)llrint((double)f * (double)(mask >> 1)) & mask;
    case 7:
        return bits == 16 ? sh_f2h(f) : bits == 11 ? gfx_to_small(f, 6) : bits == 10 ? gfx_to_small(f, 5) : v;
    default:
        return v & mask;
    }
}

/* the components of a data format, x first: widths and offsets. The names
 * count from the highest bit: 2_10_10_10 has x in the low ten */
static int sh_fmt_layout(uint32_t dfmt, uint32_t *bits, uint32_t *shift)
{
    static const struct { uint8_t f, n, b[4]; } t[] = {
        { 1, 1, { 8 } }, { 2, 1, { 16 } }, { 3, 2, { 8, 8 } }, { 4, 1, { 32 } }, { 5, 2, { 16, 16 } },
        { 6, 3, { 11, 11, 10 } }, { 7, 3, { 10, 11, 11 } }, { 8, 4, { 2, 10, 10, 10 } },
        { 9, 4, { 10, 10, 10, 2 } }, { 10, 4, { 8, 8, 8, 8 } }, { 11, 2, { 32, 32 } },
        { 12, 4, { 16, 16, 16, 16 } }, { 13, 3, { 32, 32, 32 } }, { 14, 4, { 32, 32, 32, 32 } },
        { 16, 3, { 5, 6, 5 } }, { 17, 4, { 5, 5, 5, 1 } }, { 18, 4, { 1, 5, 5, 5 } }, { 19, 4, { 4, 4, 4, 4 } },
        { 20, 2, { 24, 8 } }, { 21, 2, { 8, 24 } }, { 22, 2, { 32, 8 } }, { 57, 2, { 4, 4 } }, { 58, 3, { 5, 5, 6 } },
    };
    size_t i;
    uint32_t at = 0;
    int k;

    for (i = 0; i < ARRAY_SIZE(t); i++) {
        if (t[i].f == dfmt) {
            for (k = 0; k < t[i].n; k++) {
                bits[k] = t[i].b[k];
                shift[k] = at;
                at += bits[k];
            }
            return t[i].n;
        }
    }
    return 0;
}

/* ---- where the mip levels are ---------------------------------------------------- */

struct sh_tile {
    int kind;                           /* 0 rows, 1 micro tiles, 2 macro tiles */
    uint32_t thick, bw, bh, banks, aspect, pipes, split, salign, halign, base;
};

static void sh_tiling(GWGcnState *s, uint32_t index, uint32_t bytes, struct sh_tile *t)
{
    static const uint8_t kind[16] = { 0, 0, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2 };
    static const uint8_t thick[16] = { 1, 1, 1, 4, 1, 1, 1, 4, 8, 4, 4, 1, 1, 4, 8, 4 };
    static const uint8_t pipes[32] = { 2, 2, 2, 2, 4, 4, 4, 4, 8, 8, 8, 8, 8, 8, 8, 8, 16, 16 };
    uint32_t m = s->regs[mmGB_TILE_MODE0 + (index & 31)], mode = (m >> 2) & 15, tile, mm, i, n, row;

    t->kind = kind[mode];
    t->thick = thick[mode];
    t->pipes = pipes[(m >> 6) & 31] ? pipes[(m >> 6) & 31] : 2;
    if (t->kind == 0) {
        t->salign = MAX(8u, 64 / MAX(bytes, 1u));
        t->halign = 1;
        t->base = 256;
        return;
    }
    t->salign = t->halign = 8;
    t->base = 256;
    if (t->kind == 1) {
        return;
    }
    row = 1024u << ((s->regs[mmGB_ADDR_CONFIG] >> 28) & 3);
    n = 64 * bytes * t->thick;
    t->split = ((m >> 22) & 7) == 2 || GCN_LEVEL(s) == 6 ? 64u << ((m >> 11) & 7) :
               MAX(256u, (1u << ((m >> 25) & 3)) * n);
    t->split = MIN(t->split, row);
    tile = MIN(t->split, n);
    for (i = 0; (64u << (i + 1)) <= tile; i++) {
    }
    mm = GCN_LEVEL(s) == 6 ? m >> 14 :                  /* GCN 1: the banks in the tile mode itself */
         s->regs[mmGB_MACROTILE_MODE0 + i + ((mode >= 5 && mode <= 6) || (mode >= 9 && mode <= 11) || mode == 15 ? 8 : 0)];
    t->bw = 1u << (mm & 3);
    t->bh = 1u << ((mm >> 2) & 3);
    t->aspect = 1u << ((mm >> 4) & 3);
    t->banks = 2u << ((mm >> 6) & 3);
    t->bh = ROUND_UP(t->bh, MAX(1u, 256 / (tile * t->bw)));
    t->aspect = ROUND_UP(t->aspect, MAX(1u, 256 / (tile * t->pipes * t->bw)));
    while (tile * t->bw * t->bh > row && t->bw > 1) {
        t->bw >>= 1;
    }
    while (tile * t->bw * t->bh > row && t->bh > MAX(1u, 256 / (tile * t->bw))) {
        t->bh >>= 1;
    }
    t->salign = 8 * t->bw * t->pipes * t->aspect;
    t->halign = 8 * t->bh * t->banks / t->aspect;
    t->base = t->pipes * t->bw * t->banks * t->bh * tile;
    /* a level too small for a macro tile, or a bank's part too small for the interleave */
    t->split = tile;
}

static void sh_levels(GWGcnState *s, struct sh_img *t)
{
    uint32_t bytes = t->bpp, l, slices = t->type == IMG_CUBE ? t->depth * 6 : t->type == IMG_3D || t->type >= IMG_1D_ARRAY ?
                                                                              t->depth : 1;
    uint64_t at = 0;
    struct sh_tile tl = { 0 };

    sh_tiling(s, t->tiling, bytes, &tl);
    for (l = 0; l <= t->last && l < 16; l++) {
        struct sh_level *v = &t->lv[l];
        uint32_t align = tl.base, sa = tl.salign, ha = tl.halign, n;
        uint64_t size;

        v->w = MAX(t->width >> l, 1u);
        v->h = MAX(t->height >> l, 1u);
        v->d = t->type == IMG_3D ? MAX(t->depth >> l, 1u) : slices;
        if (!l) {
            v->pitch = t->pitch / t->blk;
            v->lines = DIV_ROUND_UP(v->h, t->blk);
            n = v->d;
        } else {
            v->pitch = pow2ceil(DIV_ROUND_UP(MAX(t->pitch >> l, 1u), t->blk));
            v->lines = pow2ceil(DIV_ROUND_UP(v->h, t->blk));
            n = t->type == IMG_CUBE ? v->d : pow2ceil(v->d);
            if (tl.kind == 2 && (v->pitch < tl.salign || v->lines < tl.halign ||
                                 (tl.thick == 1 && (256 > tl.split * tl.pipes * tl.bw * tl.aspect ||
                                                    256 > tl.split * tl.bw * tl.bh)))) {
                sa = ha = 8;                            /* micro tiles from here */
                align = 256;
            }
            v->pitch = ROUND_UP(v->pitch, sa);
        }
        v->lines = ROUND_UP(v->lines, ha);
        if (tl.kind == 0 || sa == 8) {                  /* a slice ends at the interleave */
            uint32_t k = tl.kind == 0 ? MAX(256 / bytes, 64u) : 256;

            while (l && (tl.kind == 0 ? (uint64_t)v->pitch * v->lines % k :
                         (uint64_t)v->pitch * v->lines * bytes * tl.thick % k)) {
                v->pitch += sa;
            }
        }
        size = (uint64_t)v->pitch * v->lines * bytes;
        at = ROUND_UP(at, align);
        v->base = at;
        at += size * (tl.thick > 1 ? ROUND_UP(n, tl.thick) : n);
    }
    for (l = 0; l < 16; l++) {
        t->lv[l].base += t->base;
    }
}

static void sh_img(GWGcnState *s, struct gw_wave *w, uint32_t sreg, struct sh_img *t)
{
    uint32_t *d = &w->s[sreg];

    memset(t, 0, sizeof(*t));
    t->base = ((uint64_t)d[0] << 8) | ((uint64_t)(d[1] & 0xff) << 40);
    t->dfmt = (d[1] >> 20) & 0x3f;
    t->nfmt = (d[1] >> 26) & 0xf;
    t->width = (d[2] & 0x3fff) + 1;
    t->height = ((d[2] >> 14) & 0x3fff) + 1;
    t->swz[0] = d[3] & 7;
    t->swz[1] = (d[3] >> 3) & 7;
    t->swz[2] = (d[3] >> 6) & 7;
    t->swz[3] = (d[3] >> 9) & 7;
    t->first = (d[3] >> 12) & 15;
    t->last = (d[3] >> 16) & 15;
    t->tiling = (d[3] >> 20) & 0x1f;
    t->type = (d[3] >> 28) & 0xf;
    t->depth = (d[4] & 0x1fff) + 1;
    t->pitch = ((d[4] >> 13) & 0x3fff) + 1;
    t->layer0 = t->type == IMG_3D ? 0 : d[5] & 0x1fff;
    if (t->type >= IMG_2D_MSAA) {                       /* LAST_LEVEL: samples there */
        t->first = t->last = 0;
    }
    t->bpp = sh_img_bpp(t->dfmt);
    t->blk = t->dfmt >= 35 && t->dfmt <= 41 ? 4 : 1;
    t->depthtile = GCN_LEVEL(s) == 6 ? (s->regs[mmGB_TILE_MODE0 + t->tiling] & 3) == 2 :
                   ((s->regs[mmGB_TILE_MODE0 + t->tiling] >> 22) & 7) == 2;
    t->meta = GCN_LEVEL(s) > 6 && (d[6] & (1u << 21)) ? (uint64_t)d[7] << 8 : 0;
    t->isint = t->nfmt == 4 || t->nfmt == 5;
    t->n = sh_fmt_layout(t->dfmt, t->bits, t->shift);
    if (t->bpp) {
        sh_levels(s, t);
    }
    if (t->first > t->last) {
        t->first = t->last;
    }
}

/* ---- texels ------------------------------------------------------------------------ */

static void sh_bc_colours(const uint8_t *b, bool four, float c[4][4])
{
    uint32_t v[2] = { lduw_le_p(b), lduw_le_p(b + 2) };
    int i, k;

    for (i = 0; i < 2; i++) {
        c[i][0] = (v[i] >> 11) / 31.0f;
        c[i][1] = ((v[i] >> 5) & 63) / 63.0f;
        c[i][2] = (v[i] & 31) / 31.0f;
        c[i][3] = 1.0f;
    }
    four |= v[0] > v[1];
    for (k = 0; k < 3; k++) {
        c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2;
        c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0;
    }
    c[2][3] = 1.0f;
    c[3][3] = four ? 1.0f : 0.0f;
}

/* BC4's eight values; the index of a texel is three bits */
static float sh_bc_ramp(const uint8_t *b, int i, bool sign)
{
    float a = sign ? MAX((int8_t)b[0], -127) / 127.0f : b[0] / 255.0f;
    float z = sign ? MAX((int8_t)b[1], -127) / 127.0f : b[1] / 255.0f;
    uint64_t v = ldq_le_p(b) >> 16;
    int k = (v >> (i * 3)) & 7;
    bool eight = sign ? (int8_t)b[0] > (int8_t)b[1] : b[0] > b[1];

    if (k < 2) {
        return k ? z : a;
    }
    if (eight) {
        return ((8 - k) * a + (k - 1) * z) / 7;
    }
    return k == 6 ? (sign ? -1.0f : 0.0f) : k == 7 ? 1.0f : ((6 - k) * a + (k - 1) * z) / 5;
}

static void sh_bc_texel(const struct sh_img *t, const uint8_t *b, int x, int y, uint32_t comp[4])
{
    int i = (y & 3) * 4 + (x & 3), k;
    float c[4][4], v[4] = { 0, 0, 0, 1 };

    switch (t->dfmt) {
    case 35: case 36: case 37:
        sh_bc_colours(t->dfmt == 35 ? b : b + 8, t->dfmt != 35, c);
        k = (ldl_le_p(b + (t->dfmt == 35 ? 4 : 12)) >> (i * 2)) & 3;
        memcpy(v, c[k], sizeof(v));
        if (t->dfmt == 36) {
            v[3] = ((ldq_le_p(b) >> (i * 4)) & 15) / 15.0f;
        } else if (t->dfmt == 37) {
            v[3] = sh_bc_ramp(b, i, false);
        }
        if (t->nfmt == 9) {
            for (k = 0; k < 3; k++) {
                v[k] = v[k] <= 0.04045f ? v[k] / 12.92f : powf((v[k] + 0.055f) / 1.055f, 2.4f);
            }
        }
        break;
    case 39:
        v[1] = sh_bc_ramp(b + 8, i, t->nfmt == 1);
        /* fall through */
    case 38:
        v[0] = sh_bc_ramp(b, i, t->nfmt == 1);
        break;
    }
    for (k = 0; k < 4; k++) {
        comp[k] = sh_u(v[k]);
    }
}

/* DCC's own clear codes: colour and alpha 0 or 1 */
static bool gfx_dcc_colour(uint8_t code, uint32_t ntype, uint32_t c[4])
{
    uint32_t one = ntype == 4 || ntype == 5 ? ~0u : sh_u(1.0f);
    int k;

    if ((code & 0x3f) || !(code == 0 || code == 0x40 || code == 0x80 || code == 0xc0)) {
        return false;
    }
    for (k = 0; k < 4; k++) {
        c[k] = (code & (k == 3 ? 0x40 : 0x80)) ? one : 0;
    }
    return true;
}

/* a texel as its 4 components in memory's order (missing ones: 0, alpha 1) */
static void sh_texel_raw(GWGcnState *s, struct gw_group *g, const struct sh_img *t, uint32_t l, uint32_t x, uint32_t y,
                         uint32_t z, uint32_t comp[4])
{
    const struct sh_level *v = &t->lv[l];
    uint32_t c;
    uint64_t a;
    union { uint32_t w[4]; uint8_t b[16]; } raw = { { 0 } };

    comp[0] = comp[1] = comp[2] = 0;
    comp[3] = t->isint ? 1 : 0x3f800000u;
    a = v->base + (((uint64_t)z * v->lines + y / t->blk) * v->pitch + x / t->blk) * t->bpp;
    if (t->meta && t->depthtile) {                      /* HTILE: a cleared tile has its depth there, 0 or 1 */
        uint32_t h = gw_gcn_rd32(s, g->vmid, t->meta + ((uint64_t)(y / 8) * (v->pitch / 8) + x / 8) * 4);

        if (!(h & 15) && t->bpp >= 2 && !l) {
            comp[0] = sh_u(h >> 18 & 0x3fff ? 1.0f : 0.0f);
            return;
        }
    } else if (t->meta) {
        uint8_t code = 0xff;

        gw_gcn_vm_rw(s, g->vmid, t->meta + ((a - t->base) >> 8), &code, 1, false);
        if (code != 0xff && gfx_dcc_colour(code, t->nfmt, comp)) {
            return;
        }
    }
    gw_gcn_vm_rw(s, g->vmid, a, raw.b, t->bpp, false);
    if (t->blk == 4) {
        sh_bc_texel(t, raw.b, x, y, comp);
        return;
    }
    if (t->dfmt == 34) {                                /* 5_9_9_9: one exponent */
        uint32_t w = le32_to_cpu(raw.w[0]);
        float e = ldexpf(1.0f, (int)(w >> 27) - 24);

        for (c = 0; c < 3; c++) {
            comp[c] = sh_u(((w >> (c * 9)) & 511) * e);
        }
        return;
    }
    for (c = 0; c < (uint32_t)t->n; c++) {
        uint32_t w = le32_to_cpu(raw.w[t->shift[c] / 32]) >> (t->shift[c] % 32), nf = t->nfmt == 9 && c == 3 ? 0 : t->nfmt;

        if (t->dfmt >= 20 && t->dfmt <= 22) {           /* depth and stencil: the stencil is an integer */
            nf = t->bits[c] == 8 ? 4 : t->bits[c] == 24 ? 0 : 7;
        }
        comp[c] = sh_unpack(w, t->bits[c], nf);
    }
}

/* a texel through the descriptor's swizzle: 0 zero, 1 one, 4-7 the components */
static void sh_swizzle(const struct sh_img *t, const uint32_t comp[4], uint32_t out[4])
{
    uint32_t c;

    for (c = 0; c < 4; c++) {
        out[c] = t->swz[c] >= 4 ? comp[t->swz[c] - 4] : t->swz[c] == 1 ? (t->isint ? 1 : 0x3f800000u) : 0;
    }
}

static void sh_texel_store(GWGcnState *s, struct gw_group *g, const struct sh_img *t, uint32_t l, uint32_t x,
                           uint32_t y, uint32_t z, const uint32_t in[4])
{
    const struct sh_level *v = &t->lv[l];
    uint32_t raw[4] = { 0 }, mem[4] = { 0 }, c;

    /* stores go through the descriptor's swizzle the other way (a BGRA
     * image's x is memory component 2) */
    for (c = 0; c < 4; c++) {
        if (t->swz[c] >= 4) {
            mem[t->swz[c] - 4] = in[c];
        }
    }
    for (c = 0; c < (uint32_t)t->n; c++) {
        raw[t->shift[c] / 32] |= sh_pack(mem[c], t->bits[c], t->nfmt) << (t->shift[c] % 32);
    }
    for (c = 0; c < 4; c++) {
        raw[c] = cpu_to_le32(raw[c]);
    }
    gw_gcn_vm_rw(s, g->vmid, v->base + (((uint64_t)z * v->lines + y) * v->pitch + x) * t->bpp, raw, t->bpp, true);
}

/* ---- sampling ----------------------------------------------------------------------- */

struct sh_samp {
    uint32_t clamp[3], mag, min, zf, mip, cmp, btype;
    float lo, hi, bias;
    bool unnorm;
    uint32_t border[4];
};

static void sh_samp(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t r, const struct sh_img *t,
                    struct sh_samp *p)
{
    uint32_t *d = &w->s[r], i;

    for (i = 0; i < 3; i++) {
        p->clamp[i] = (d[0] >> (i * 3)) & 7;
    }
    p->cmp = (d[0] >> 12) & 7;
    p->unnorm = d[0] & (1u << 15);
    p->lo = (d[1] & 0xfff) / 256.0f;
    p->hi = ((d[1] >> 12) & 0xfff) / 256.0f;
    p->bias = (float)((int32_t)(d[2] << 18) >> 18) / 256.0f;
    p->mag = (d[2] >> 20) & 1;
    p->min = (d[2] >> 22) & 1;
    p->zf = (d[2] >> 24) & 3;
    p->mip = (d[2] >> 26) & 3;
    p->btype = d[3] >> 30;
    memset(p->border, 0, sizeof(p->border));
    if (p->btype == 1 || p->btype == 2) {
        for (i = p->btype == 1 ? 3 : 0; i < 4; i++) {
            p->border[i] = t->isint ? 1 : 0x3f800000u;
        }
    } else if (p->btype == 3) {
        uint32_t q = w->gfx ? mmTA_BC_BASE_ADDR : mmTA_CS_BC_BASE_ADDR;
        uint64_t a = ((uint64_t)s->regs[q] << 8) + ((uint64_t)(s->regs[q + 1] & 0xff) << 40) + (d[3] & 0xfff) * 16;

        for (i = 0; i < 4; i++) {
            p->border[i] = gw_gcn_rd32(s, g->vmid, a + i * 4);
        }
    }
}

/* a texel number through the wrap mode; -1: the border */
static int sh_wrap(int i, int n, uint32_t mode)
{
    switch (mode) {
    case 0:
        i %= n;
        return i < 0 ? i + n : i;
    case 1:
        i %= 2 * n;
        i = i < 0 ? i + 2 * n : i;
        return i >= n ? 2 * n - 1 - i : i;
    case 3:
        i = i < 0 ? -1 - i : i;
        return MIN(i, n - 1);
    case 6: case 4:
        return i < 0 || i >= n ? -1 : i;
    case 7: case 5:
        i = i < 0 ? -1 - i : i;
        return i >= n ? -1 : i;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;
}

static void sh_sample_texel(GWGcnState *s, struct gw_group *g, const struct sh_img *t, const struct sh_samp *p,
                            uint32_t l, int x, int y, int z, uint32_t out[4])
{
    const struct sh_level *v = &t->lv[l];
    uint32_t comp[4];

    x = sh_wrap(x, v->w, t->type == IMG_CUBE ? 2 : p->clamp[0]);
    y = sh_wrap(y, v->h, t->type == IMG_CUBE ? 2 : p->clamp[1]);
    if (t->type == IMG_3D) {
        z = sh_wrap(z, v->d, p->clamp[2]);
    }
    if (x < 0 || y < 0 || z < 0 || (uint32_t)z >= v->d) {
        memcpy(comp, p->border, sizeof(comp));
    } else {
        sh_texel_raw(s, g, t, l, x, y, z, comp);
    }
    sh_swizzle(t, comp, out);
}

static bool sh_compare(uint32_t fn, float ref, float v)
{
    return (fn & 1 && ref < v) || (fn & 2 && ref == v) || (fn & 4 && ref > v);
}

/* one level: coordinates in texels, the filter over 1, 2, 4 or 8 of them */
static void sh_filter(GWGcnState *s, struct gw_group *g, const struct sh_img *t, const struct sh_samp *p, uint32_t l,
                      const float at[3], int layer, bool lin, const float *ref, const int off[3], float acc[4])
{
    bool vol = t->type == IMG_3D, linz = vol && (p->zf == 2 || (p->zf == 0 && lin)), oned = t->type == IMG_1D ||
                                                                                     t->type == IMG_1D_ARRAY;
    float f[3], a[3];
    int b[3], i, k, dx, dy, dz;

    for (i = 0; i < 3; i++) {
        bool ln = i == 2 ? linz : lin && !(i == 1 && oned);

        f[i] = ln ? at[i] - 0.5f : at[i];
        if (!(fabsf(f[i]) < 1e8f)) {
            f[i] = 0.0f;
        }
        b[i] = (int)floorf(f[i]);
        a[i] = ln ? rintf((f[i] - b[i]) * 256.0f) / 256.0f : 0.0f;
        b[i] += off[i];
    }
    acc[0] = acc[1] = acc[2] = acc[3] = 0;
    for (dz = 0; dz < 2; dz++) {
        for (dy = 0; dy < 2; dy++) {
            for (dx = 0; dx < 2; dx++) {
                float wt = (dx ? a[0] : 1 - a[0]) * (dy ? a[1] : 1 - a[1]) * (dz ? a[2] : 1 - a[2]);
                uint32_t c[4];

                if (wt == 0.0f) {
                    continue;
                }
                sh_sample_texel(s, g, t, p, l, b[0] + dx, b[1] + dy, vol ? b[2] + dz : layer, c);
                if (ref) {
                    acc[0] += sh_compare(p->cmp, *ref, sh_f(c[0])) ? wt : 0.0f;
                    continue;
                }
                if (t->isint) {
                    memcpy(acc, c, sizeof(c));
                    return;
                }
                for (k = 0; k < 4; k++) {
                    acc[k] += wt * sh_f(c[k]);
                }
            }
        }
    }
    if (ref) {
        acc[1] = acc[2] = acc[3] = acc[0];
    }
}

/* set: the image and the sampler are these (gw_avivo_r600.inc), not registers of the wave */
static const struct sh_img *sh_given_img;
static const struct sh_samp *sh_given_samp;

static bool sh_mimg(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t w0, uint32_t w1)
{
    uint32_t op = (w0 >> 18) & 0x7f, dmask = (w0 >> 8) & 0xf, unorm = (w0 >> 12) & 1, glc = (w0 >> 13) & 1;
    uint32_t vaddr = w1 & 0xff, vdata = (w1 >> 8) & 0xff, srsrc = ((w1 >> 16) & 0x1f) * 4;
    uint32_t ssamp = ((w1 >> 21) & 0x1f) * 4, nc, i, k;
    bool layered, sample = op >= 0x20 && op != 0x60;
    static struct sh_img t;
    struct sh_samp p;
    int l;

    if (sh_given_img) {
        t = *sh_given_img;
    } else {
        sh_img(s, w, srsrc, &t);
    }
    if (!t.bpp || t.type < 8) {                         /* no image there: zeros */
        for (l = 0; l < SH_WAVE; l++) {
            for (i = 0, k = 0; i < 4 && (w->exec >> l & 1); i++) {
                if ((dmask & (1u << i)) && !(op >= 8 && op < 14)) {
                    w->v[vdata + k++][l] = 0;
                }
            }
        }
        return true;
    }
    layered = t.type == IMG_CUBE || t.type == IMG_1D_ARRAY || t.type == IMG_2D_ARRAY || t.type == IMG_2D_MSAA_ARRAY;
    nc = (t.type == IMG_1D || t.type == IMG_1D_ARRAY ? 1 : 2) + (layered || t.type == IMG_3D);
    if (sample || op == 0x60) {
        if (sh_given_samp) {
            p = *sh_given_samp;
        } else {
            sh_samp(s, g, w, ssamp, &t, &p);
        }
        unorm |= p.unnorm;
    }
#define A(n) (w->v[(vaddr + (n)) & 255][l])
#define AF(n) sh_f(A(n))
    if (!sample && op != 0x60) {
        for (l = 0; l < SH_WAVE; l++) {
            uint32_t c[4], out[4] = { 0 }, x, y = 0, z = 0, lv;

            if (!(w->exec >> l & 1)) {
                continue;
            }
            if (op == GCN_GFX8_MIMG_image_get_resinfo) {
                lv = MIN(A(0), 15u);
                out[0] = MAX(t.width >> lv, 1u);
                out[1] = nc - (layered || t.type == IMG_3D) > 1 ? MAX(t.height >> lv, 1u) : 1;
                out[2] = t.type == IMG_3D ? MAX(t.depth >> lv, 1u) : t.type == IMG_CUBE ? t.depth * 6 : t.depth;
                if (t.type == IMG_1D_ARRAY) {
                    out[1] = t.depth;
                }
                out[3] = t.last - t.first + 1;
                goto put;
            }
            x = A(0);
            if (nc - (layered || t.type == IMG_3D) > 1) {
                y = A(1);
            }
            if (layered || t.type == IMG_3D) {
                z = A(nc - 1);
            }
            z += t.layer0;
            lv = t.first + (op == GCN_GFX8_MIMG_image_load_mip || op == GCN_GFX8_MIMG_image_store_mip ? A(nc) : 0);
            if (lv > t.last || x >= t.lv[lv].w || y >= t.lv[lv].h || z >= t.lv[lv].d) {
                goto put;                               /* outside: zeros, no store */
            }
            if (op <= 1) {
                sh_texel_raw(s, g, &t, lv, x, y, z, c);
                sh_swizzle(&t, c, out);
            } else if (op == GCN_GFX8_MIMG_image_store || op == GCN_GFX8_MIMG_image_store_mip) {
                for (i = 0, k = 0; i < 4; i++) {
                    if (dmask & (1u << i)) {
                        out[i] = w->v[(vdata + k++) & 255][l];
                    }
                }
                sh_texel_store(s, g, &t, lv, x, y, z, out);
                continue;
            } else if (op >= 0x10 && op <= 0x1c && t.bpp == 4) {
                uint64_t at = t.lv[lv].base + (((uint64_t)z * t.lv[lv].lines + y) * t.lv[lv].pitch + x) * 4;
                uint32_t old = gw_gcn_rd32(s, g->vmid, at), v = w->v[vdata][l], nv = old;

                switch (op) {
                case 0x10: nv = v; break;
                case 0x11: nv = old == w->v[(vdata + 1) & 255][l] ? v : old; break;
                case 0x12: nv = old + v; break;
                case 0x13: nv = old - v; break;
                case 0x14: nv = (uint32_t)MIN((int32_t)old, (int32_t)v); break;
                case 0x15: nv = MIN(old, v); break;
                case 0x16: nv = (uint32_t)MAX((int32_t)old, (int32_t)v); break;
                case 0x17: nv = MAX(old, v); break;
                case 0x18: nv = old & v; break;
                case 0x19: nv = old | v; break;
                case 0x1a: nv = old ^ v; break;
                case 0x1b: nv = old >= v ? 0 : old + 1; break;
                case 0x1c: nv = !old || old > v ? v : old - 1; break;
                }
                gw_gcn_wr32(s, g->vmid, at, nv);
                if (glc) {
                    w->v[vdata][l] = old;
                }
                continue;
            } else {
                return false;
            }
put:
            for (i = 0, k = 0; i < 4 && op != 8 && op != 9 && !(op >= 0x10 && !glc); i++) {
                if (dmask & (1u << i)) {
                    w->v[(vdata + k++) & 255][l] = out[i];
                }
            }
        }
        return true;
    }
    /* the sample family: the address is offset, bias, reference, derivatives,
     * coordinates, LOD or clamp, those that the instruction has */
    {
        bool gather = op >= 0x40 && op < 0x60, cmp = op != 0x60 && (op & 8), hasoff = op != 0x60 && (op & 0x10);
        uint32_t kind = op == 0x60 ? 0 : op & 7, noff = 0, nbias, nref, nder, ncrd, nlod, ng, spat;
        uint32_t copy[16][SH_WAVE];

        /* gather4 has the same kinds but no derivatives */
        spat = nc - layered;
        ng = kind == 2 || kind == 3 ? spat * 2 : 0;
        nbias = noff + hasoff;
        nref = nbias + (kind == 5 || kind == 6);
        nder = nref + cmp;
        ncrd = nder + ng;
        nlod = ncrd + nc;
        for (i = 0; i < 16; i++) {                      /* the result may go over the address */
            memcpy(copy[i], w->v[(vaddr + i) & 255], sizeof(copy[i]));
        }
#undef A
#define A(n) (copy[(n) & 15][l])
        for (l = 0; l < SH_WAVE; l++) {
            float at[3] = { 0, 0, 0 }, size[3] = { t.width, t.height, t.depth }, lod = 0, ref, acc[4], q[3];
            int off[3] = { 0, 0, 0 }, layer = 0, l0, q0 = l & ~3;
            uint32_t out[4] = { 0 };
            bool lin;

            if (!(w->exec >> l & 1)) {
                continue;
            }
            if (hasoff) {
                for (i = 0; i < 3; i++) {
                    off[i] = (int32_t)(A(0) << (26 - i * 8)) >> 26;
                }
            }
            for (i = 0; i < spat && i < 3; i++) {
                at[i] = AF(ncrd + i);
                if (t.type == IMG_CUBE) {
                    at[i] -= 1.0f;                      /* the face's 1..2 */
                }
            }
            if (layered) {
                layer = (int)rintf(AF(ncrd + spat));
                layer = MAX(layer, 0);
                if (t.type == IMG_CUBE) {
                    layer = layer / 8 * 6 + MIN(layer % 8, 5);
                    layer = MIN(layer, (int)t.depth * 6 - 1);
                } else {
                    layer = MIN(layer, (int)(t.depth - t.layer0) - 1);
                }
                layer += t.layer0;
            }
            /* the level: given, 0, or from how far the texels of a quad lie apart */
            if (kind == 4) {
                lod = AF(nlod);
            } else if (kind != 7 && !unorm) {
                float r2 = 0;
                int dir;

                for (dir = 0; dir < 2; dir++) {
                    float sum = 0;

                    for (i = 0; i < spat && i < 3; i++) {
                        float d = ng ? AF(nder + dir * spat + i) :
                                  sh_f(copy[(ncrd + i) & 15][q0 + 1 + dir]) - sh_f(copy[(ncrd + i) & 15][q0]);

                        d *= size[i] / (1 << t.first);
                        sum += d * d;
                    }
                    r2 = MAX(r2, sum);
                }
                lod = r2 > 0 ? 0.5f * log2f(r2) : -16.0f;
                lod += p.bias;
                if (kind == 5 || kind == 6) {
                    lod += AF(nbias);
                }
                if (kind == 1 || kind == 3 || kind == 6) {
                    lod = MAX(lod, AF(nlod));
                }
            }
            if (op == 0x60) {
                out[1] = sh_u(lod);
                out[0] = sh_u(MIN(MAX(lod, 0.0f), (float)(t.last - t.first)));
                goto store;
            }
            lod = isnan(lod) ? 0 : MIN(MAX(lod, p.lo), p.hi);
            lin = lod > 0 ? p.min : p.mag;
            lod = MIN(MAX(lod, 0.0f), (float)(t.last - t.first));
            ref = cmp ? AF(nref) : 0;
            if (cmp && !t.isint && t.nfmt == 0) {
                ref = MIN(MAX(ref, 0.0f), 1.0f);
            }
            l0 = p.mip == 2 ? (int)floorf(lod) : p.mip == 1 ? (int)floorf(lod + 0.5f) : 0;
            l0 = MIN(l0 + (int)t.first, (int)t.last);
            for (i = 0; i < 3; i++) {
                float n = i == 0 ? t.lv[l0].w : i == 1 ? t.lv[l0].h : t.lv[l0].d;

                q[i] = unorm ? at[i] : at[i] * n;
            }
            if (gather) {
                static const int8_t gx[4] = { 0, 1, 1, 0 }, gy[4] = { 1, 1, 0, 0 };
                int bx = (int)floorf(q[0] - 0.5f), by = (int)floorf(q[1] - 0.5f), c = dmask & 1 ? 0 : dmask & 2 ? 1 :
                                                                                     dmask & 4 ? 2 : 3;

                for (i = 0; i < 4; i++) {
                    uint32_t tx[4];

                    sh_sample_texel(s, g, &t, &p, l0, bx + gx[i] + off[0], by + gy[i] + off[1], layer, tx);
                    w->v[(vdata + i) & 255][l] = cmp ? sh_u(sh_compare(p.cmp, ref, sh_f(tx[0])) ? 1.0f : 0.0f) : tx[c];
                }
                continue;
            }
            sh_filter(s, g, &t, &p, l0, q, layer, lin, cmp ? &ref : NULL, off, acc);
            if (p.mip == 2 && lod > floorf(lod) && l0 < (int)t.last) {
                float b2[4], f = lod - floorf(lod);

                for (i = 0; i < 3; i++) {
                    q[i] = unorm ? at[i] : at[i] * (i == 0 ? t.lv[l0 + 1].w : i == 1 ? t.lv[l0 + 1].h : t.lv[l0 + 1].d);
                }
                sh_filter(s, g, &t, &p, l0 + 1, q, layer, lin, cmp ? &ref : NULL, off, b2);
                for (i = 0; i < 4 && !t.isint; i++) {
                    acc[i] += (b2[i] - acc[i]) * f;
                }
            }
            memcpy(out, acc, sizeof(out));
store:
            for (i = 0, k = 0; i < 4; i++) {
                if (dmask & (1u << i)) {
                    w->v[(vdata + k++) & 255][l] = out[i];
                }
            }
        }
#undef A
#undef AF
    }
    return true;
}
