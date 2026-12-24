/*
 * gw-i830: the 3D engine of the third generation (915, 945, G33, Pineview).
 * Included by gw_i830.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Written from the names and encodings of Mesa's i915 driver (i915_reg.h) and
 * the layouts of its textures. The engine takes vertices in screen
 * coordinates (this generation has no vertex shaders: the driver calculates
 * them on the processor), rasterizes them, runs the pixel shader (arithmetic
 * and texture instructions of three dwords each) on groups of 2 x 2 pixels,
 * and does alpha test, stencil, depth, blending and logic operations.
 * Missing: anisotropic and 4 x 4 filters, line and polygon antialiasing,
 * dithering, FXT1, YUV and palette textures, colour keys.
 */

typedef struct {
    uint32_t op, a[3];
} GW3Ins;

typedef struct {
    uint32_t addr, ms3, ms4, ss2, ss3, ss4;
    int w, h, d, pitch, levels, bpt, type;      /* bpt: bytes a texel (a block when compressed) */
    bool bc;
    struct { int x, y; } off[12][6];            /* blocks: 2D [level][0], cubes [level][face] */
} GW3Map;

typedef struct GW3D {
    uint32_t s[8];
    uint32_t cbuf[2], zbuf[2];                  /* flags, address */
    uint32_t vars;                              /* DST_BUF_VARS */
    uint32_t rect[4];
    uint32_t sc_on, sc[2];
    uint32_t modes4, iab, bfo, bfm, blend;
    float zscale;
    uint32_t clear[6];
    uint32_t dflt[3];                           /* default diffuse, specular, z */
    float c[32][4];
    GW3Ins prog[128];
    int nprog;
    uint8_t stype[16];                          /* the declared kind of each sampler: 2D, cube, volume */
    GW3Map map[16];
    bool map_dirty;
    /* pages of graphics memory, looked up once a batch */
    struct { uint64_t page; uint8_t *p; bool ok; } tlb[256];
    uint64_t prims, pixels;
} GW3D;

static void gw3_flush_tlb(GW3D *g)
{
    int i;

    for (i = 0; i < 256; i++) {
        g->tlb[i].ok = false;
    }
}

/* the memory behind a graphics address (to the end of its page), NULL: none */
static uint8_t *gw3_ptr(GWI830State *s, uint32_t ga)
{
    GW3D *g = s->g3;
    uint32_t page = ga >> 12, i = page & 255;

    if (!g->tlb[i].ok || g->tlb[i].page != page) {
        hwaddr pa, x, l = 4096;
        MemoryRegion *mr;

        g->tlb[i].ok = true;
        g->tlb[i].page = page;
        g->tlb[i].p = NULL;
        if (page < s->gtt_entries && gw_g_pa(s, (uint64_t)page << 12, &pa)) {
            mr = address_space_translate(&address_space_memory, pa, &x, &l, true, MEMTXATTRS_UNSPECIFIED);
            if (memory_region_is_ram(mr)) {
                g->tlb[i].p = (uint8_t *)memory_region_get_ram_ptr(mr) + x;
                memory_region_set_dirty(mr, x, 4096);
            }
        }
    }
    return g->tlb[i].p ? g->tlb[i].p + (ga & 0xfff) : NULL;
}

/* the graphics address of a byte in a surface: tiles of 4 KB, X: 8 rows of
 * 512 bytes; Y: 8 columns of 16 bytes, 32 rows */
static inline uint32_t gw3_at(uint32_t base, uint32_t pitch, bool tiled, bool y_walk, uint32_t xb, uint32_t y)
{
    if (!tiled) {
        return base + y * pitch + xb;
    }
    if (y_walk) {
        return base + (y >> 5) * 32 * pitch + (xb >> 7) * 4096 + ((xb >> 4) & 7) * 512 + (y & 31) * 16 + (xb & 15);
    }
    return base + (y >> 3) * 8 * pitch + (xb >> 9) * 4096 + (y & 7) * 512 + (xb & 511);
}

static inline float gw3_f(uint32_t v)
{
    union { uint32_t u; float f; } x = { v };

    return x.f;
}

static inline float gw3_sat(float v)
{
    return v > 0 ? (v < 1 ? v : 1) : 0;
}

static void gw3_unpack(float *c, uint32_t argb)
{
    c[0] = ((argb >> 16) & 255) / 255.0f;
    c[1] = ((argb >> 8) & 255) / 255.0f;
    c[2] = (argb & 255) / 255.0f;
    c[3] = (argb >> 24) / 255.0f;
}

static inline uint32_t gw3_ub(float v)
{
    return (uint32_t)(gw3_sat(v) * 255.0f + 0.5f);
}

/* ---- textures ---------------------------------------------------------------------- */

static void gw3_map_setup(GWI830State *s, GW3Map *m, int kind)
{
    static const uint8_t first[6][2] = { { 0, 0 }, { 0, 2 }, { 1, 0 }, { 1, 2 }, { 1, 1 }, { 1, 3 } };
    static const int8_t step[6][2] = { { 0, 2 }, { 0, 2 }, { -1, 2 }, { -1, 2 }, { -1, 1 }, { -1, 1 } };
    int surf = (m->ms3 >> 7) & 7, fmt = (m->ms3 >> 3) & 15, bw = 1, ax = 4, ay = 2, l, x = 0, y = 0, f;
    int w, h;

    /* the surface kind has three bits, the format four: bit 6 belongs to both names
     * and only 16- and 32-bit formats reach it */
    fmt = (m->ms3 >> 3) & (surf == 2 || surf == 3 ? 15 : 7);
    m->type = surf << 4 | fmt;
    m->h = ((m->ms3 >> 21) & 0x7ff) + 1;
    m->w = ((m->ms3 >> 10) & 0x7ff) + 1;
    m->pitch = (((m->ms4 >> 21) & 0x7ff) + 1) * 4;
    m->d = (m->ms4 & 0xff) + 1;
    m->bc = surf == 6;
    m->bpt = surf == 1 ? 1 : surf == 2 ? 2 : surf == 3 ? 4 : m->bc ? (fmt == 0 || fmt == 4 ? 8 : 16) : 2;
    m->levels = 1;
    for (l = MAX(m->w, m->h); l > 1; l >>= 1) {
        m->levels++;
    }
    m->levels = MIN(m->levels, 12);
    if (m->bc) {
        bw = 4;
        ax = ay = 1;
    }
    if (kind == 1) {
        int n = DIV_ROUND_UP(m->w, bw);

        for (f = 0; f < 6; f++) {
            int d = n;

            x = first[f][0] * n;
            y = first[f][1] * n;
            for (l = 0; l < m->levels; l++) {
                m->off[l][f].x = x;
                m->off[l][f].y = y;
                d >>= 1;
                x += step[f][0] * d;
                y += step[f][1] * d;
            }
        }
        return;
    }
    w = m->w;
    h = m->h;
    for (l = 0; l < m->levels; l++) {
        int nx = ROUND_UP(DIV_ROUND_UP(w, bw), ax), ny = ROUND_UP(DIV_ROUND_UP(h, bw), ay);

        m->off[l][0].x = x;
        m->off[l][0].y = y;
        if (s->gma945 && l == 1) {
            x += nx;                            /* 945 and later: the third level beside the second */
        } else {
            y += ny;
        }
        w = MAX(w >> 1, 1);
        h = MAX(h >> 1, 1);
    }
}

/* 945's volumes: each level's slices in rows of 1, 2, 4, ... */
static void gw3_slice(GWI830State *s, GW3Map *m, int level, int z, int *ox, int *oy)
{
    int ny = m->bc ? DIV_ROUND_UP(m->h, 4) : m->h, px = m->pitch / m->bpt, py = MAX(ny, 2), nr = 1, d = m->d, y = 0, l;

    if (!s->gma945) {                           /* 915: every slice a whole mipmap tree */
        int h = m->h, tree = 0;

        for (l = 0; l < 9; l++) {
            tree += MAX(2, m->bc ? DIV_ROUND_UP(h, 4) : ROUND_UP(h, 2));
            h = MAX(h >> 1, 1);
        }
        *ox = 0;
        *oy = m->off[level][0].y + z * tree;
        return;
    }
    for (l = 0; l < level; l++) {
        y += DIV_ROUND_UP(d, nr) * (m->bc ? py : ROUND_UP(py, 2));
        if (px > 4) {
            px >>= 1;
            nr <<= 1;
        }
        if (py > 2) {
            py >>= 1;
        }
        d = MAX(d >> 1, 1);
    }
    *ox = (z % nr) * px;
    *oy = y + z / nr * (m->bc ? py : ROUND_UP(py, 2));
}

static void gw3_bc_colors(const uint8_t *b, bool three, float c[4][4])
{
    uint32_t c0 = lduw_le_p(b), c1 = lduw_le_p(b + 2);
    int i;

    c[0][0] = (c0 >> 11) / 31.0f; c[0][1] = ((c0 >> 5) & 63) / 63.0f; c[0][2] = (c0 & 31) / 31.0f; c[0][3] = 1;
    c[1][0] = (c1 >> 11) / 31.0f; c[1][1] = ((c1 >> 5) & 63) / 63.0f; c[1][2] = (c1 & 31) / 31.0f; c[1][3] = 1;
    for (i = 0; i < 3; i++) {
        if (!three || c0 > c1) {
            c[2][i] = (2 * c[0][i] + c[1][i]) / 3;
            c[3][i] = (c[0][i] + 2 * c[1][i]) / 3;
        } else {
            c[2][i] = (c[0][i] + c[1][i]) / 2;
            c[3][i] = 0;
        }
    }
    c[2][3] = 1;
    c[3][3] = !three || c0 > c1 ? 1 : 0;
}

/* one texel of a level; bx, by: where the level (face, slice) begins, in blocks */
static void gw3_texel(GWI830State *s, GW3Map *m, int bx, int by, int x, int y, float *c)
{
    uint8_t *p;
    uint32_t v;
    int cx = m->bc ? x >> 2 : x, cy = m->bc ? y >> 2 : y;

    p = gw3_ptr(s, gw3_at(m->addr & ~3u, m->pitch, m->ms3 & 2, m->ms3 & 1, (bx + cx) * m->bpt, by + cy));
    c[0] = c[1] = c[2] = c[3] = 0;
    if (!p) {
        return;
    }
    if (m->bc) {
        int f = m->type & 7, i = (y & 3) * 4 + (x & 3), k;
        const uint8_t *b = f == 0 || f == 4 ? p : p + 8;
        float col[4][4];

        gw3_bc_colors(b, f == 0 || f == 4, col);
        k = (ldl_le_p(b + 4) >> (i * 2)) & 3;
        memcpy(c, col[k], 16);
        if (f == 4) {
            c[3] = 1;
        } else if (f == 1) {
            c[3] = ((p[i / 2] >> ((i & 1) * 4)) & 15) / 15.0f;
        } else if (f == 2) {
            uint64_t bits = ldq_le_p(p) >> 16;
            int a0 = p[0], a1 = p[1], n = (bits >> (i * 3)) & 7;

            c[3] = (n == 0 ? a0 : n == 1 ? a1 : a0 > a1 ? ((8 - n) * a0 + (n - 1) * a1) / 7.0f :
                    n == 6 ? 0 : n == 7 ? 255 : ((6 - n) * a0 + (n - 1) * a1) / 5.0f) / 255.0f;
        }
        return;
    }
    switch (m->type) {
    case 0x10: c[0] = c[1] = c[2] = c[3] = p[0] / 255.0f; break;                        /* I8 */
    case 0x11: c[0] = c[1] = c[2] = p[0] / 255.0f; c[3] = 1; break;                     /* L8 */
    case 0x14: c[3] = p[0] / 255.0f; break;                                             /* A8 */
    case 0x20:
        v = lduw_le_p(p);
        c[0] = (v >> 11) / 31.0f; c[1] = ((v >> 5) & 63) / 63.0f; c[2] = (v & 31) / 31.0f; c[3] = 1;
        break;
    case 0x21:
        v = lduw_le_p(p);
        c[0] = ((v >> 10) & 31) / 31.0f; c[1] = ((v >> 5) & 31) / 31.0f; c[2] = (v & 31) / 31.0f; c[3] = v >> 15;
        break;
    case 0x22:
        v = lduw_le_p(p);
        c[0] = ((v >> 8) & 15) / 15.0f; c[1] = ((v >> 4) & 15) / 15.0f; c[2] = (v & 15) / 15.0f; c[3] = (v >> 12) / 15.0f;
        break;
    case 0x23: c[0] = c[1] = c[2] = p[0] / 255.0f; c[3] = p[1] / 255.0f; break;         /* AY88 */
    case 0x28: c[0] = c[1] = c[2] = lduw_le_p(p) / 65535.0f; c[3] = 1; break;           /* L16 */
    case 0x30: gw3_unpack(c, ldl_le_p(p)); break;
    case 0x32: gw3_unpack(c, ldl_le_p(p) | 0xff000000u); break;
    case 0x31:
    case 0x33:
        v = ldl_le_p(p);
        v = (v & 0xff00ff00u) | ((v >> 16) & 255) | (v & 255) << 16;
        gw3_unpack(c, m->type == 0x33 ? v | 0xff000000u : v);
        break;
    case 0x38:
        v = ldl_le_p(p);
        c[0] = ((v >> 20) & 1023) / 1023.0f; c[1] = ((v >> 10) & 1023) / 1023.0f; c[2] = (v & 1023) / 1023.0f;
        c[3] = (v >> 30) / 3.0f;
        break;
    case 0x3d: case 0x3e: case 0x3f: {                                                  /* the depth of xI824, xL824, xA824 */
        float z = (ldl_le_p(p) & 0xffffff) / 16777215.0f;

        if (m->type != 0x3f) {
            c[0] = c[1] = c[2] = z;
        }
        c[3] = m->type == 0x3e ? 1 : z;
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i830: texture format %02x\n", m->type);
        break;
    }
}

/* an address mode; -1: the border colour */
static int gw3_wrap(int mode, int i, int n)
{
    switch (mode) {
    case 0: i %= n; return i < 0 ? i + n : i;
    case 1: i %= 2 * n; i = i < 0 ? i + 2 * n : i; return i < n ? i : 2 * n - 1 - i;
    case 4: return i < 0 || i >= n ? -1 : i;
    case 5: i = i < 0 ? -1 - i : i; return i >= n ? n - 1 : i;
    default: return i < 0 ? 0 : i >= n ? n - 1 : i;
    }
}

static bool gw3_cmp(int f, float a, float b)
{
    switch (f) {
    case 1: return false;
    case 2: return a < b;
    case 3: return a == b;
    case 4: return a <= b;
    case 5: return a > b;
    case 6: return a != b;
    case 7: return a >= b;
    default: return true;
    }
}

static void gw3_level(GWI830State *s, GW3Map *m, int kind, int face, int l, bool lin, const float *tc, float *out)
{
    int w = MAX(m->w >> l, 1), h = MAX(m->h >> l, 1), d = MAX(m->d >> l, 1), i, k, n, xi, yi, zi = 0, bx, by;
    int mx = (m->ss3 >> 12) & 7, my = (m->ss3 >> 9) & 7, mz = (m->ss3 >> 6) & 7;
    bool norm = m->ss3 & 32;
    float u = norm ? tc[0] * w : tc[0], v = norm ? tc[1] * h : tc[1], fu = 0, fv = 0, fw = 0, border[4];

    out[0] = out[1] = out[2] = out[3] = 0;
    if (!(fabsf(u) < 1e8f) || !(fabsf(v) < 1e8f)) {
        return;
    }
    if (lin) {
        u -= 0.5f;
        v -= 0.5f;
    }
    xi = floorf(u);
    yi = floorf(v);
    fu = u - xi;
    fv = v - yi;
    if (kind == 2) {
        float z = norm ? tc[2] * d : tc[2];

        z = fabsf(z) < 1e8f ? z - (lin ? 0.5f : 0) : 0;
        zi = floorf(z);
        fw = z - zi;
    }
    gw3_unpack(border, m->ss4);
    n = lin ? (kind == 2 ? 8 : 4) : 1;
    for (i = 0; i < n; i++) {
        int x = gw3_wrap(kind == 1 ? 2 : mx, xi + (i & 1), w), y = gw3_wrap(kind == 1 ? 2 : my, yi + ((i >> 1) & 1), h);
        float t[4], wt = lin ? ((i & 1) ? fu : 1 - fu) * ((i & 2) ? fv : 1 - fv) : 1;

        bx = m->off[l][face].x;
        by = m->off[l][face].y;
        if (kind == 2) {
            int z = gw3_wrap(mz, zi + (i >> 2), d);

            wt *= lin ? ((i & 4) ? fw : 1 - fw) : 1;
            if (z < 0) {
                x = -1;
                z = 0;
            }
            gw3_slice(s, m, l, z, &bx, &by);
        }
        if (x < 0 || y < 0) {
            memcpy(t, border, 16);
        } else {
            gw3_texel(s, m, bx, by, x, y, t);
        }
        if (m->ss2 & 16) {                      /* shadow: 0 where the comparison holds */
            t[0] = t[1] = t[2] = gw3_cmp(m->ss2 & 7, t[0], gw3_sat(tc[2])) ? 0 : 1;
            if (m->type != 0x3e && m->type != 0x28) {
                t[3] = t[0];
            }
        }
        for (k = 0; k < 4; k++) {
            out[k] += wt * t[k];
        }
    }
}

/* four pixels at once: the level of detail comes from their coordinates */
static void gw3_sample(GWI830State *s, int unit, float (*tc)[4], const float *bias, float (*out)[4])
{
    GW3D *g = s->g3;
    int kind = g->stype[unit] == 1 ? 1 : g->stype[unit] == 2 ? 2 : 0, i, mip, mag, min;
    uint32_t mi = unit;
    GW3Map *m = &g->map[mi & 15];
    float t[4][4], lod, rho, mn, mx;
    int face[4] = { 0 };

    for (i = 0; i < 4; i++) {
        t[i][0] = tc[0][i];
        t[i][1] = tc[1][i];
        t[i][2] = tc[2][i];
        t[i][3] = tc[3][i];
        if (kind == 1) {
            float x = t[i][0], y = t[i][1], z = t[i][2], ax = fabsf(x), ay = fabsf(y), az = fabsf(z), sc, tcc, ma;

            if (ax >= ay && ax >= az) {
                face[i] = x >= 0 ? 0 : 1; ma = ax; sc = x >= 0 ? -z : z; tcc = -y;
            } else if (ay >= az) {
                face[i] = y >= 0 ? 2 : 3; ma = ay; sc = x; tcc = y >= 0 ? z : -z;
            } else {
                face[i] = z >= 0 ? 4 : 5; ma = az; sc = z >= 0 ? x : -x; tcc = -y;
            }
            ma = ma > 0 ? ma : 1;
            t[i][0] = (sc / ma + 1) / 2;
            t[i][1] = (tcc / ma + 1) / 2;
        }
    }
    {
        float sw = m->ss3 & 32 ? m->w : 1, sh = m->ss3 & 32 ? m->h : 1, sd = m->ss3 & 32 ? m->d : 1;
        float dx[3] = { (t[1][0] - t[0][0]) * sw, (t[1][1] - t[0][1]) * sh, kind == 2 ? (t[1][2] - t[0][2]) * sd : 0 };
        float dy[3] = { (t[2][0] - t[0][0]) * sw, (t[2][1] - t[0][1]) * sh, kind == 2 ? (t[2][2] - t[0][2]) * sd : 0 };
        float a = dx[0] * dx[0] + dx[1] * dx[1] + dx[2] * dx[2], b = dy[0] * dy[0] + dy[1] * dy[1] + dy[2] * dy[2];

        if (face[0] != face[1] || face[0] != face[2]) {
            a = b = 1;
        }
        rho = a > b ? a : b;
    }
    lod = rho > 0 && rho < 1e30f ? 0.5f * log2f(rho) : rho > 0 ? 12 : -12;
    lod += sextract32(m->ss2, 5, 9) / 16.0f;
    mip = (m->ss2 >> 20) & 3;
    mag = (m->ss2 >> 17) & 7;
    min = (m->ss2 >> 14) & 7;
    mn = ((m->ss3 >> 24) & 255) / 16.0f;
    mx = ((m->ms4 >> 9) & 63) / 4.0f;
    for (i = 0; i < 4; i++) {
        float ld = lod + (bias ? bias[i] : 0), r[4], q[4];
        bool lin = (ld <= 0 ? mag : min) != 0;
        int l, k;

        ld = ld < mn ? mn : ld;
        ld = ld > mx ? mx : ld;
        if (!mip) {
            l = MIN((int)mn, m->levels - 1);
            gw3_level(s, m, kind, face[i], l, lin, t[i], r);
        } else if (mip == 1) {
            l = MIN((int)(ld + 0.5f), m->levels - 1);
            gw3_level(s, m, kind, face[i], l, lin, t[i], r);
        } else {
            float f = ld - floorf(ld);

            l = MIN((int)ld, m->levels - 1);
            gw3_level(s, m, kind, face[i], l, lin, t[i], r);
            if (f > 0 && l + 1 < m->levels) {
                gw3_level(s, m, kind, face[i], l + 1, lin, t[i], q);
                for (k = 0; k < 4; k++) {
                    r[k] += (q[k] - r[k]) * f;
                }
            }
        }
        for (k = 0; k < 4; k++) {
            out[k][i] = r[k];
        }
    }
}

/* ---- the pixel shader ---------------------------------------------------------------- */

typedef struct {
    float r[8][16][4][4];                       /* type, number, channel, pixel */
    uint32_t live;                              /* pixels not killed */
    bool od;
} GW3Regs;

static void gw3_src(GW3D *g, GW3Regs *x, uint32_t type, uint32_t nr, uint32_t sw, float (*o)[4])
{
    int c, i;

    for (c = 0; c < 4; c++) {
        uint32_t f = (sw >> (12 - c * 4)) & 15;

        for (i = 0; i < 4; i++) {
            float v = (f & 7) == 4 ? 0 : (f & 7) == 5 ? 1 : type == 2 ? g->c[nr & 31][f & 3] : x->r[type & 7][nr & 15][f & 3][i];

            o[c][i] = f & 8 ? -v : v;
        }
    }
}

static void gw3_shade(GWI830State *s, GW3Regs *x)
{
    GW3D *g = s->g3;
    int n, c, i;

    for (n = 0; n < g->nprog; n++) {
        uint32_t a0 = g->prog[n].a[0], a1 = g->prog[n].a[1], a2 = g->prog[n].a[2], op = (a0 >> 24) & 31;
        uint32_t dt = (a0 >> 19) & 7, dn = (a0 >> 14) & 15, mask = (a0 >> 10) & 15;
        float a[4][4], b[4][4], d[4][4], o[4][4];

        if (op == 0x19 || op == 0) {
            continue;
        }
        if (op >= 0x15 && op <= 0x18) {
            uint32_t at = (a1 >> 24) & 7, an = (a1 >> 17) & 15;
            float bias[4];

            memcpy(a, x->r[at][an], sizeof(a));
            if (op == 0x18) {                   /* TEXKILL */
                for (i = 0; i < 4; i++) {
                    if (a[0][i] < 0 || a[1][i] < 0 || a[2][i] < 0 || a[3][i] < 0) {
                        x->live &= ~(1u << i);
                    }
                }
                continue;
            }
            if (op == 0x16) {
                for (i = 0; i < 4; i++) {
                    for (c = 0; c < 3; c++) {
                        a[c][i] /= a[3][i];
                    }
                }
            }
            memcpy(bias, a[3], sizeof(bias));
            gw3_sample(s, a0 & 15, a, op == 0x17 ? bias : NULL, o);
            memcpy(x->r[dt][dn], o, sizeof(o));
            continue;
        }
        gw3_src(g, x, (a0 >> 7) & 7, (a0 >> 2) & 31, a1 >> 16, a);
        gw3_src(g, x, (a1 >> 13) & 7, (a1 >> 8) & 31, (a1 & 255) << 8 | a2 >> 24, b);
        gw3_src(g, x, (a2 >> 21) & 7, (a2 >> 16) & 31, a2 & 0xffff, d);
        for (i = 0; i < 4; i++) {
            float t;

            switch (op) {
            case 0x05: t = a[0][i] * b[0][i] + a[1][i] * b[1][i] + d[0][i]; break;
            case 0x06: t = a[0][i] * b[0][i] + a[1][i] * b[1][i] + a[2][i] * b[2][i]; break;
            case 0x07: t = a[0][i] * b[0][i] + a[1][i] * b[1][i] + a[2][i] * b[2][i] + a[3][i] * b[3][i]; break;
            case 0x09: t = 1 / a[0][i]; break;
            case 0x0a: t = 1 / sqrtf(fabsf(a[0][i])); break;
            case 0x0b: t = exp2f(a[0][i]); break;
            case 0x0c: t = log2f(fabsf(a[0][i])); break;
            default: t = 0; break;
            }
            for (c = 0; c < 4; c++) {
                float p = a[c][i], q = b[c][i], r = d[c][i];

                switch (op) {
                case 0x01: p = p + q; break;
                case 0x02: break;
                case 0x03: p = p * q; break;
                case 0x04: p = p * q + r; break;
                case 0x08: p = p - floorf(p); break;
                case 0x0d: p = p >= 0 ? q : r; break;
                case 0x0e: p = p < q ? p : q; break;
                case 0x0f: p = p >= q ? p : q; break;
                case 0x10: p = floorf(p); break;
                case 0x11: p = fmodf(p, 1); break;
                case 0x12: p = truncf(p); break;
                case 0x13: p = p >= q; break;
                case 0x14: p = p < q; break;
                default: p = t; break;
                }
                o[c][i] = a0 & (1 << 22) ? gw3_sat(p) : p;
            }
        }
        for (c = 0; c < 4; c++) {
            if (mask & (1 << c)) {
                memcpy(x->r[dt][dn][c], o[c], sizeof(o[c]));
            }
        }
        if (dt == 5) {
            x->od = true;
        }
    }
}

/* ---- pixels -------------------------------------------------------------------------- */

static int gw3_cbytes(GW3D *g)
{
    int f = (g->vars >> 8) & 15;

    return f == 0 ? 1 : f == 3 || f == 10 ? 4 : 2;
}

static uint8_t *gw3_cptr(GWI830State *s, int x, int y)
{
    GW3D *g = s->g3;

    return gw3_ptr(s, gw3_at(g->cbuf[1] & ~3u, g->cbuf[0] & 0x3ffc, g->cbuf[0] & (1 << 22), g->cbuf[0] & (1 << 21),
                             x * gw3_cbytes(g), y));
}

static uint8_t *gw3_zptr(GWI830State *s, int x, int y)
{
    GW3D *g = s->g3;

    return gw3_ptr(s, gw3_at(g->zbuf[1] & ~3u, g->zbuf[0] & 0x3ffc, g->zbuf[0] & (1 << 22), g->zbuf[0] & (1 << 21),
                             x * ((g->vars >> 2 & 3) == 2 ? 4 : 2), y));
}

/* a pixel of the colour buffer as 8888 (565 and the others widened) */
static uint32_t gw3_cget(GW3D *g, const uint8_t *p)
{
    uint32_t v;

    switch ((g->vars >> 8) & 15) {
    case 3: return ldl_le_p(p);
    case 0: return p[0] * 0x01010101u;
    case 2: v = lduw_le_p(p); return 0xff000000u | (v >> 11) * 255 / 31 << 16 | (v >> 5 & 63) * 255 / 63 << 8 | (v & 31) * 255 / 31;
    case 1: case 9:
        v = lduw_le_p(p);
        return (((g->vars >> 8) & 15) == 1 || v >> 15 ? 0xff000000u : 0) | (v >> 10 & 31) * 255 / 31 << 16 |
               (v >> 5 & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
    case 8: v = lduw_le_p(p); return (v >> 12) * 17 << 24 | (v >> 8 & 15) * 17 << 16 | (v >> 4 & 15) * 17 << 8 | (v & 15) * 17;
    case 10: v = ldl_le_p(p); return (v >> 30) * 85 << 24 | (v >> 22 & 255) << 16 | (v >> 12 & 255) << 8 | (v >> 2 & 255);
    }
    return 0;
}

static void gw3_cput(GW3D *g, uint8_t *p, uint32_t v)
{
    uint32_t a = v >> 24, r = v >> 16 & 255, gr = v >> 8 & 255, b = v & 255;

    switch ((g->vars >> 8) & 15) {
    case 3: stl_le_p(p, v); break;
    case 0: p[0] = gr; break;
    case 2: stw_le_p(p, (r * 31 + 127) / 255 << 11 | (gr * 63 + 127) / 255 << 5 | (b * 31 + 127) / 255); break;
    case 1: case 9: stw_le_p(p, (a >> 7) << 15 | (r * 31 + 127) / 255 << 10 | (gr * 31 + 127) / 255 << 5 | (b * 31 + 127) / 255); break;
    case 8: stw_le_p(p, (a * 15 + 127) / 255 << 12 | (r * 15 + 127) / 255 << 8 | (gr * 15 + 127) / 255 << 4 | (b * 15 + 127) / 255); break;
    case 10: stl_le_p(p, (a >> 6) << 30 | (r << 2 | r >> 6) << 20 | (gr << 2 | gr >> 6) << 10 | (b << 2 | b >> 6)); break;
    }
}

static float gw3_factor(int f, int ch, const float *src, const float *dst, const float *k)
{
    float t;

    switch (f) {
    case 2: return 1;
    case 3: return src[ch];
    case 4: return 1 - src[ch];
    case 5: return src[3];
    case 6: return 1 - src[3];
    case 7: return dst[3];
    case 8: return 1 - dst[3];
    case 9: return dst[ch];
    case 10: return 1 - dst[ch];
    case 11: t = 1 - dst[3]; return ch == 3 ? 1 : src[3] < t ? src[3] : t;
    case 12: return k[ch];
    case 13: return 1 - k[ch];
    case 14: return k[3];
    case 15: return 1 - k[3];
    default: return 0;
    }
}

static float gw3_func(int f, float s, float d, float fs, float fd)
{
    switch (f) {
    case 1: return s * fs - d * fd;
    case 2: return d * fd - s * fs;
    case 3: return s < d ? s : d;
    case 4: return s > d ? s : d;
    default: return s * fs + d * fd;
    }
}

static uint32_t gw3_stencil_op(int op, uint32_t v, uint32_t ref)
{
    switch (op) {
    case 1: return 0;
    case 2: return ref;
    case 3: return v < 255 ? v + 1 : 255;
    case 4: return v ? v - 1 : 0;
    case 5: return (v + 1) & 255;
    case 6: return (v - 1) & 255;
    case 7: return ~v & 255;
    default: return v;
    }
}

/* what comes after the shader; false: the pixel is not drawn */
static void gw3_pixel(GWI830State *s, int x, int y, const float *col, float z, bool back)
{
    GW3D *g = s->g3;
    uint32_t s5 = g->s[5], s6 = g->s[6];
    int zf = (g->vars >> 2) & 3, i;
    uint8_t *zp = NULL, *cp;
    uint32_t zw = 0;
    float zd;

    if ((s6 & (1u << 31)) && !gw3_cmp((s6 >> 28) & 7, (float)gw3_ub(col[3]), (float)((s6 >> 20) & 255))) {
        return;
    }
    if (g->zbuf[1] && ((s6 & (1 << 19)) || (s5 & 4) || (s6 & 8))) {
        zp = gw3_zptr(s, x, y);
    }
    if (zp) {
        uint32_t st = 0, ref = (s5 >> 16) & 255, tm = 255, wm = 255, ops = (s5 >> 4) & 0x1ff, fn = (s5 >> 13) & 7;
        bool spass = true, zpass = true, sten = (s5 & 4) && zf == 2;
        float zq;

        if (zf == 2) {
            zw = ldl_le_p(zp);
            zd = (zw & 0xffffff);
            zq = floorf(gw3_sat(z) * 16777215.0f + 0.5f);
            zq = zq > 16777215.0f ? 16777215.0f : zq;
            st = zw >> 24;
        } else {
            zd = lduw_le_p(zp);
            zq = floorf(gw3_sat(z) * 65535.0f + 0.5f);
        }
        if (g->modes4 & (1 << 17)) {
            tm = (g->modes4 >> 8) & 255;
        }
        if (g->modes4 & (1 << 16)) {
            wm = g->modes4 & 255;
        }
        if (back && (g->bfo & 3) == 3) {
            ref = (g->bfo >> 15) & 255;
            fn = (g->bfo >> 11) & 7;
            ops = ((g->bfo >> 8) & 7) << 6 | ((g->bfo >> 5) & 7) << 3 | ((g->bfo >> 2) & 7);
            tm = (g->bfm >> 8) & 255;
            wm = g->bfm & 255;
        }
        if (sten) {
            spass = gw3_cmp(fn, ref & tm, st & tm);
        }
        if (spass && (s6 & (1 << 19))) {
            zpass = gw3_cmp((s6 >> 16) & 7, zq, zd);
        }
        if (sten && (s5 & 8)) {
            uint32_t n = gw3_stencil_op(!spass ? ops >> 6 : !zpass ? (ops >> 3) & 7 : ops & 7, st, ref);

            zw = (zw & 0xffffff) | ((st & ~wm) | (n & wm)) << 24;
        }
        if (spass && zpass && (s6 & 8)) {
            zw = (zw & 0xff000000u) | (uint32_t)zq;
        }
        if (zf == 2) {
            stl_le_p(zp, zw);
        } else if (spass && zpass && (s6 & 8)) {
            stw_le_p(zp, (uint32_t)zq);
        }
        if (!spass || !zpass) {
            return;
        }
    }
    g->pixels++;
    if (!(s6 & 4) || !(cp = gw3_cptr(s, x, y))) {
        return;
    }
    {
        uint32_t old = gw3_cget(g, cp), v = 0, keep = 0;
        float src[4], dst[4], k[4], o[4];

        for (i = 0; i < 4; i++) {
            src[i] = o[i] = gw3_sat(col[i]);
        }
        if (s6 & (1 << 15)) {
            int sf = (s6 >> 8) & 15, df = (s6 >> 4) & 15, fn = (s6 >> 12) & 7;
            int asf = sf, adf = df, afn = fn;

            if (g->iab & (1 << 22)) {
                asf = (g->iab >> 6) & 15;
                adf = g->iab & 15;
                afn = (g->iab >> 16) & 7;
            }
            gw3_unpack(dst, old);
            gw3_unpack(k, g->blend);
            for (i = 0; i < 4; i++) {
                int a = i == 3 ? asf : sf, b = i == 3 ? adf : df;

                o[i] = gw3_func(i == 3 ? afn : fn, src[i], dst[i], gw3_factor(a, i, src, dst, k), gw3_factor(b, i, src, dst, k));
            }
        }
        v = gw3_ub(o[3]) << 24 | gw3_ub(o[0]) << 16 | gw3_ub(o[1]) << 8 | gw3_ub(o[2]);
        if (s5 & 1) {                           /* a logic operation: the sixteen in the order of LOGICOP_* */
            static const uint8_t rop[16] = { 0x0, 0x1, 0x2, 0x3, 0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf };
            uint32_t op = rop[(g->modes4 >> 18) & 15], r = 0;

            r |= op & 1 ? ~v & ~old : 0;
            r |= op & 2 ? ~v & old : 0;
            r |= op & 4 ? v & ~old : 0;
            r |= op & 8 ? v & old : 0;
            v = r;
        }
        keep |= s5 & (1u << 31) ? 0xff000000u : 0;
        keep |= s5 & (1u << 30) ? 0x00ff0000u : 0;
        keep |= s5 & (1u << 29) ? 0x0000ff00u : 0;
        keep |= s5 & (1u << 28) ? 0x000000ffu : 0;
        gw3_cput(g, cp, (v & ~keep) | (old & keep));
    }
}

/* ---- triangles ----------------------------------------------------------------------- */

typedef struct {
    float x, y, z, w;                           /* w: 1 / w of the clip coordinates */
    float t[11][4];                             /* T0-T7, diffuse, specular, fog */
    float psize;
} GW3Vtx;

/* the rectangle that may be drawn */
static void gw3_clip(GW3D *g, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = g->rect[1] & 0xffff;
    *y0 = g->rect[1] >> 16;
    *x1 = g->rect[2] & 0xffff;
    *y1 = g->rect[2] >> 16;
    if (g->sc_on) {
        *x0 = MAX(*x0, (int)(g->sc[0] & 0xffff));
        *y0 = MAX(*y0, (int)(g->sc[0] >> 16));
        *x1 = MIN(*x1, (int)(g->sc[1] & 0xffff));
        *y1 = MIN(*y1, (int)(g->sc[1] >> 16));
    }
}

static void gw3_tri(GWI830State *s, const GW3Vtx *v0, const GW3Vtx *v1, const GW3Vtx *v2, const GW3Vtx *pv, bool cull)
{
    GW3D *g = s->g3;
    const GW3Vtx *v[3] = { v0, v1, v2 };
    int ox = (int16_t)(g->rect[3] & 0xffff), oy = (int16_t)(g->rect[3] >> 16), x0, y0, x1, y1, i, k, n, x, y, c;
    int64_t X[3], Y[3], area, A[3], B[3], C[3];
    uint32_t flat = (g->s[4] >> 15) & 15;
    double inv, dzx, dzy;
    bool back;
    GW3Regs r;
    int mode = (g->s[4] >> 13) & 3;
    float zoff = 0;

    for (i = 0; i < 3; i++) {
        if (!(fabsf(v[i]->x) < 32768) || !(fabsf(v[i]->y) < 32768)) {
            return;
        }
        X[i] = llrintf(v[i]->x * 256) + (int64_t)ox * 256;
        Y[i] = llrintf(v[i]->y * 256) + (int64_t)oy * 256;
    }
    area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
    if (!area) {
        return;
    }
    back = area > 0;                            /* clockwise on the screen (y down) */
    if (cull && (mode == 0 || (mode == 2 && area > 0) || (mode == 3 && area < 0))) {
        return;
    }
    if (area < 0) {
        const GW3Vtx *t = v[1];
        int64_t q;

        v[1] = v[2]; v[2] = t;
        q = X[1]; X[1] = X[2]; X[2] = q;
        q = Y[1]; Y[1] = Y[2]; Y[2] = q;
        area = -area;
    }
    gw3_clip(g, &x0, &y0, &x1, &y1);
    x0 = MAX(x0, (int)((MIN(MIN(X[0], X[1]), X[2])) >> 8));
    y0 = MAX(y0, (int)((MIN(MIN(Y[0], Y[1]), Y[2])) >> 8));
    x1 = MIN(x1, (int)((MAX(MAX(X[0], X[1]), X[2])) >> 8));
    y1 = MIN(y1, (int)((MAX(MAX(Y[0], Y[1]), Y[2])) >> 8));
    if (x0 > x1 || y0 > y1) {
        return;
    }
    /* edge i is opposite of corner i: inside where E >= 0, top and left edges included */
    for (i = 0; i < 3; i++) {
        int a = (i + 1) % 3, b = (i + 2) % 3;

        A[i] = -(Y[b] - Y[a]);
        B[i] = X[b] - X[a];
        C[i] = -(A[i] * X[a] + B[i] * Y[a]);
        if (!(A[i] > 0 || (A[i] == 0 && B[i] > 0))) {
            C[i] -= 1;
        }
    }
    inv = 1.0 / (double)area;
    dzx = (A[0] * (double)v[0]->z + A[1] * (double)v[1]->z + A[2] * (double)v[2]->z) * inv * 256;
    dzy = (B[0] * (double)v[0]->z + B[1] * (double)v[1]->z + B[2] * (double)v[2]->z) * inv * 256;
    if (g->s[5] & (1 << 25)) {
        zoff = gw3_f(g->s[7]) + g->zscale * MAX(fabs(dzx), fabs(dzy));
    }
    n = 0;
    for (y = y0 & ~1; y <= y1; y += 2) {
        for (x = x0 & ~1; x <= x1; x += 2) {
            uint32_t cov = 0;
            float z[4];

            for (i = 0; i < 4; i++) {
                int px = x + (i & 1), py = y + (i >> 1);
                int64_t sx = (int64_t)px * 256 + 128, sy = (int64_t)py * 256 + 128;
                int64_t e[3];
                double l[3], w = 0, zz = 0;

                for (k = 0; k < 3; k++) {
                    e[k] = A[k] * sx + B[k] * sy + C[k];
                    l[k] = e[k] * inv;
                    zz += l[k] * v[k]->z;
                    w += l[k] * v[k]->w;
                }
                z[i] = zz + zoff;
                if (e[0] >= 0 && e[1] >= 0 && e[2] >= 0 && px >= x0 && px <= x1 && py >= y0 && py <= y1) {
                    cov |= 1u << i;
                }
                w = w != 0 ? 1 / w : 1;
                for (k = 0; k < 11; k++) {
                    bool fl = (k == 8 && (flat & 1)) || (k == 9 && (flat & 2)) || (k == 10 && (flat & 4));

                    for (c = 0; c < 4; c++) {
                        r.r[1][k][c][i] = fl || (k == 8 && c == 3 && (flat & 8)) ? pv->t[k][c] :
                            (l[0] * v[0]->w * v[0]->t[k][c] + l[1] * v[1]->w * v[1]->t[k][c] + l[2] * v[2]->w * v[2]->t[k][c]) * w;
                    }
                }
            }
            if (!cov) {
                continue;
            }
            r.live = cov;
            r.od = false;
            memset(r.r[4][0], 0, sizeof(r.r[4][0]));
            gw3_shade(s, &r);
            for (i = 0; i < 4; i++) {
                if (r.live & (1u << i)) {
                    float col[4] = { r.r[4][0][0][i], r.r[4][0][1][i], r.r[4][0][2][i], r.r[4][0][3][i] };

                    gw3_pixel(s, x + (i & 1), y + (i >> 1), col, r.od ? r.r[5][0][3][i] : z[i], back);
                }
            }
            n++;
        }
    }
}

static void gw3_quad(GWI830State *s, const GW3Vtx *a, const GW3Vtx *b, float dx, float dy)
{
    GW3Vtx q[4] = { *a, *a, *b, *b };

    q[0].x -= dx; q[0].y -= dy;
    q[1].x += dx; q[1].y += dy;
    q[2].x += dx; q[2].y += dy;
    q[3].x -= dx; q[3].y -= dy;
    gw3_tri(s, &q[0], &q[1], &q[2], b, false);
    gw3_tri(s, &q[0], &q[2], &q[3], b, false);
}

static void gw3_line(GWI830State *s, const GW3Vtx *a, const GW3Vtx *b)
{
    float w = MAX(((s->g3->s[4] >> 19) & 15) / 2.0f, 1) / 2;

    if (fabsf(a->x - b->x) >= fabsf(a->y - b->y)) {
        gw3_quad(s, a, b, 0, w);
    } else {
        gw3_quad(s, a, b, w, 0);
    }
}

static void gw3_point(GWI830State *s, const GW3Vtx *a)
{
    float w = (s->g3->s[4] & (1 << 12)) ? a->psize : (s->g3->s[4] >> 23) & 511;
    GW3Vtx p = *a, q = *a;

    w = (w < 1 ? 1 : w) / 2;
    p.x -= w;
    q.x += w;
    gw3_quad(s, &p, &q, 0, w);
}

/* a vertex as S2 and S4 describe it; returns its dwords */
static int gw3_vertex(GW3D *g, const uint32_t *d, GW3Vtx *v)
{
    uint32_t s4 = g->s[4], s2 = g->s[2];
    int n = 0, k, f = (s4 >> 6) & 7;

    memset(v, 0, sizeof(*v));
    v->w = 1;
    v->x = gw3_f(d[n++]);
    v->y = gw3_f(d[n++]);
    if (f == 1 || f == 2) {
        v->z = gw3_f(d[n++]);
    }
    if (f == 2 || f == 4) {
        v->w = gw3_f(d[n++]);
    }
    if (s4 & (1 << 12)) {
        v->psize = gw3_f(d[n++]);
    }
    if (s4 & (1 << 10)) {
        gw3_unpack(v->t[8], d[n++]);
    } else {
        gw3_unpack(v->t[8], g->dflt[0]);
    }
    if (s4 & (1 << 11)) {
        gw3_unpack(v->t[9], d[n++]);
    } else {
        gw3_unpack(v->t[9], g->dflt[1]);
    }
    if (s4 & (1 << 2)) {
        v->t[10][3] = gw3_f(d[n++]);
    }
    for (k = 0; k < 8; k++) {
        int c, nc = 0;

        v->t[k][3] = 1;
        switch ((s2 >> (k * 4)) & 15) {
        case 0: nc = 2; break;
        case 1: nc = 3; break;
        case 2: nc = 4; break;
        case 3: nc = 1; break;
        }
        for (c = 0; c < nc; c++) {
            v->t[k][c] = gw3_f(d[n++]);
        }
    }
    return n;
}

/* a clear (or a rectangle): the corners right-bottom, left-bottom, left-top */
static void gw3_clear(GWI830State *s, const float *f)
{
    GW3D *g = s->g3;
    int x0, y0, x1, y1, cx0, cy0, cx1, cy1, x, y, ox = (int16_t)(g->rect[3] & 0xffff), oy = (int16_t)(g->rect[3] >> 16);
    uint32_t fl = g->clear[0], zf = (g->vars >> 2) & 3;
    float zq = gw3_sat(gw3_f(g->clear[4]));

    x1 = (int)f[0] + ox; y1 = (int)f[1] + oy; x0 = (int)f[4] + ox; y0 = (int)f[5] + oy;
    gw3_clip(g, &cx0, &cy0, &cx1, &cy1);
    x0 = MAX(x0, cx0); y0 = MAX(y0, cy0);
    x1 = MIN(x1, cx1 + 1); y1 = MIN(y1, cy1 + 1);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            uint8_t *p;

            if ((fl & 4) && (p = gw3_cptr(s, x, y))) {
                gw3_cput(g, p, g->clear[3]);
            }
            if ((fl & 3) && g->zbuf[1] && (p = gw3_zptr(s, x, y))) {
                if (zf == 2) {
                    uint32_t v = ldl_le_p(p);

                    if (fl & 2) {
                        v = (v & 0xff000000u) | (uint32_t)(zq * 16777215.0 + 0.5);
                    }
                    if (fl & 1) {
                        v = (v & 0xffffff) | (g->clear[5] & 255) << 24;
                    }
                    stl_le_p(p, v);
                } else if (fl & 2) {
                    stw_le_p(p, (uint32_t)(zq * 65535.0 + 0.5));
                }
            }
        }
    }
}

static void gw3_prim(GWI830State *s, int type, GW3Vtx *v, int n)
{
    int i;

    switch (type) {
    case 0:
        for (i = 0; i + 2 < n; i += 3) {
            gw3_tri(s, &v[i], &v[i + 1], &v[i + 2], &v[i + (s->g3->s[6] & 3) % 3], true);
        }
        break;
    case 1:
    case 2:
        for (i = 0; i + 2 < n; i++) {
            bool odd = (i & 1) ^ (type == 2);

            gw3_tri(s, &v[i + odd], &v[i + !odd], &v[i + 2], &v[i + (s->g3->s[6] & 3) % 3], true);
        }
        break;
    case 3:
    case 4:
        for (i = 1; i + 1 < n; i++) {
            gw3_tri(s, &v[0], &v[i], &v[i + 1], type == 4 ? &v[0] : &v[i + 1], true);
        }
        break;
    case 5:
        for (i = 0; i + 1 < n; i += 2) {
            gw3_line(s, &v[i], &v[i + 1]);
        }
        break;
    case 6:
        for (i = 0; i + 1 < n; i++) {
            gw3_line(s, &v[i], &v[i + 1]);
        }
        break;
    case 7:
        for (i = 0; i + 2 < n; i += 3) {
            GW3Vtx q = v[i];
            int c, k;

            q.x = v[i].x; q.y = v[i + 2].y;
            for (k = 0; k < 11; k++) {
                for (c = 0; c < 4; c++) {
                    q.t[k][c] = v[i].t[k][c] + v[i + 2].t[k][c] - v[i + 1].t[k][c];
                }
            }
            gw3_tri(s, &v[i], &v[i + 1], &v[i + 2], &v[i + 2], false);
            gw3_tri(s, &v[i], &v[i + 2], &q, &v[i + 2], false);
        }
        break;
    case 8:
        for (i = 0; i < n; i++) {
            gw3_point(s, &v[i]);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i830: primitive %d\n", type);
        break;
    }
}

/* 3DPRIMITIVE; returns the dwords */
static uint32_t gw3_primitive(GWI830State *s, GWCs *c)
{
    GW3D *g = s->g3;
    uint32_t cmd = gw_cs_dw(s, c, 0), type = (cmd >> 18) & 31, len, i, n = 0, nv;
    GW3Vtx *v;
    uint32_t d[64];

    g->prims++;
    if (g->map_dirty) {
        for (i = 0; i < 16; i++) {
            gw3_map_setup(s, &g->map[i], g->stype[i] & 3);
        }
        g->map_dirty = false;
    }
    if (!(cmd & (1 << 23))) {                   /* the vertices follow */
        len = (cmd & 0x1ffff) + 2;
        if (type == 10) {
            float f[6];

            for (i = 0; i < 6; i++) {
                f[i] = gw3_f(gw_cs_dw(s, c, 1 + i));
            }
            gw3_clear(s, f);
            return len;
        }
        v = g_new(GW3Vtx, len);
        for (i = 1; i + 2 < len + 1 && i < len;) {
            int k, used;

            for (k = 0; k < 48; k++) {
                d[k] = i + k < len ? gw_cs_dw(s, c, i + k) : 0;
            }
            used = gw3_vertex(g, d, &v[n++]);
            i += used;
        }
        gw3_prim(s, type, v, n);
        g_free(v);
        return len;
    }
    /* from the vertex buffer: S0 its address, S1 the size of a vertex in dwords */
    nv = cmd & 0xffff;
    len = cmd & (1 << 17) ? 1 + (nv + 1) / 2 : 2;
    v = g_new(GW3Vtx, nv + 1);
    {
        uint32_t pitch = (g->s[1] >> 16) & 63, width = (g->s[1] >> 24) & 63, base = g->s[0] & 0xffffffc, first = gw_cs_dw(s, c, 1);

        for (n = 0; n < nv; n++) {
            uint32_t ix = first + n, k;

            if (cmd & (1 << 17)) {
                ix = (gw_cs_dw(s, c, 1 + n / 2) >> ((n & 1) * 16)) & 0xffff;
            }
            memset(d, 0, sizeof(d));
            for (k = 0; k < width && k < 48; k++) {
                uint8_t *p = gw3_ptr(s, base + (ix * pitch + k) * 4);

                d[k] = p ? ldl_le_p(p) : 0;
            }
            gw3_vertex(g, d, &v[n]);
        }
    }
    gw3_prim(s, type, v, nv);
    g_free(v);
    return len;
}

/* a command of the 3D pipe; n: its length as the parser has it */
static uint32_t gw3_cmd(GWI830State *s, GWCs *c, uint32_t n)
{
    GW3D *g = s->g3;
    uint32_t cmd = gw_cs_dw(s, c, 0), op = (cmd >> 24) & 31, sub = (cmd >> 16) & 255, i, k, m;

    if (!g) {
        g = s->g3 = g_new0(GW3D, 1);
        g->rect[2] = 0x07ff07ff;
    }
    switch (op) {
    case 0x1f:
        return gw3_primitive(s, c);
    case 0x06: case 0x07: case 0x15: case 0x16: case 0x0c:
        return 1;
    case 0x08: g->bfo = (g->bfo & ~3u) | cmd; g->bfo = cmd; return 1;
    case 0x09: g->bfm = cmd; return 1;
    case 0x0b: g->iab = cmd; return 1;
    case 0x0d:                                  /* MODES_4: each part has its enable */
        if (cmd & (1 << 23)) {
            g->modes4 = (g->modes4 & ~(0x1fu << 18)) | (cmd & (0xfu << 18));
        }
        if (cmd & (1 << 17)) {
            g->modes4 = (g->modes4 & ~0x2ff00u) | (cmd & 0x2ff00);
        }
        if (cmd & (1 << 16)) {
            g->modes4 = (g->modes4 & ~0x100ffu) | (cmd & 0x100ff);
        }
        return 1;
    case 0x1c:
        if (((cmd >> 19) & 31) == 0x10 && (cmd & 2)) {
            g->sc_on = cmd & 1;
        }
        return 1;
    case 0x1d:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i830: 3D command %08x\n", cmd);
        return n;
    }
    switch (sub) {
    case 0x00:                                  /* MAP_STATE */
        m = gw_cs_dw(s, c, 1);
        for (i = 0, k = 2; i < 16 && k + 2 < n; i++) {
            if (m & (1u << i)) {
                g->map[i].addr = gw_cs_dw(s, c, k);
                g->map[i].ms3 = gw_cs_dw(s, c, k + 1);
                g->map[i].ms4 = gw_cs_dw(s, c, k + 2);
                k += 3;
            }
        }
        g->map_dirty = true;
        break;
    case 0x01:                                  /* SAMPLER_STATE */
        m = gw_cs_dw(s, c, 1);
        for (i = 0, k = 2; i < 16 && k + 2 < n; i++) {
            if (m & (1u << i)) {
                g->map[i].ss2 = gw_cs_dw(s, c, k);
                g->map[i].ss3 = gw_cs_dw(s, c, k + 1);
                g->map[i].ss4 = gw_cs_dw(s, c, k + 2);
                k += 3;
            }
        }
        g->map_dirty = true;
        break;
    case 0x04:                                  /* LOAD_STATE_IMMEDIATE_1 */
        for (i = 0, k = 1; i < 8; i++) {
            if (cmd & (1u << (4 + i))) {
                g->s[i] = gw_cs_dw(s, c, k++);
            }
        }
        return k;
    case 0x05:                                  /* PIXEL_SHADER_PROGRAM */
        g->nprog = MIN((int)(n - 1) / 3, 128);
        memset(g->stype, 0, sizeof(g->stype));
        for (i = 0; i < g->nprog; i++) {
            for (k = 0; k < 3; k++) {
                g->prog[i].a[k] = gw_cs_dw(s, c, 1 + i * 3 + k);
            }
            m = g->prog[i].a[0];
            if (((m >> 24) & 31) == 0x19 && ((m >> 19) & 7) == 3) {
                g->stype[(m >> 14) & 15] = (m >> 22) & 3;
            }
        }
        g->map_dirty = true;
        break;
    case 0x06:                                  /* PIXEL_SHADER_CONSTANTS */
        m = gw_cs_dw(s, c, 1);
        for (i = 0, k = 2; i < 32 && k + 3 < n; i++) {
            if (m & (1u << i)) {
                int q;

                for (q = 0; q < 4; q++) {
                    g->c[i][q] = gw3_f(gw_cs_dw(s, c, k++));
                }
            }
        }
        break;
    case 0x07:                                  /* LOAD_INDIRECT: nothing indirect is used */
        break;
    case 0x80:                                  /* DRAW_RECT */
        for (i = 0; i < 4; i++) {
            g->rect[i] = gw_cs_dw(s, c, 1 + i);
        }
        break;
    case 0x81: g->sc[0] = gw_cs_dw(s, c, 1); g->sc[1] = gw_cs_dw(s, c, 2); break;
    case 0x83: break;                           /* stipple */
    case 0x85: g->vars = gw_cs_dw(s, c, 1); return 2;
    case 0x88: g->blend = gw_cs_dw(s, c, 1); return 2;
    case 0x8e:                                  /* BUF_INFO */
        m = gw_cs_dw(s, c, 1);
        if (((m >> 24) & 15) == 3) {
            g->cbuf[0] = m;
            g->cbuf[1] = gw_cs_dw(s, c, 2);
        } else if (((m >> 24) & 15) == 7) {
            g->zbuf[0] = m;
            g->zbuf[1] = gw_cs_dw(s, c, 2);
        }
        break;
    case 0x97: g->zscale = gw3_f(gw_cs_dw(s, c, 1)); return 2;
    case 0x98: g->dflt[2] = gw_cs_dw(s, c, 1); return 2;
    case 0x99: g->dflt[0] = gw_cs_dw(s, c, 1); return 2;
    case 0x9a: g->dflt[1] = gw_cs_dw(s, c, 1); return 2;
    case 0x9c:
        for (i = 0; i < 6; i++) {
            g->clear[i] = gw_cs_dw(s, c, 1 + i);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i830: 3D state %08x\n", cmd);
        break;
    }
    return n;
}
