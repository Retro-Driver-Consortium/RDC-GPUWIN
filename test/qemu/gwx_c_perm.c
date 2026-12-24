/*
 * gwx-card: 3Dlabs Permedia2 (and TI's TVP4020), Permedia2V and Permedia3,
 * from Linux pm2fb and pm3fb: timings and scan-out, both RAMDACs with their
 * pointers, and what the drivers draw with: rectangles filled, copied or
 * taken from single-bit pictures.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { PM2, PM2V, PM3 };
enum { V_IDX, V_PSUB, V_CC, V_CSUB, V_SYNC, V_LINE, V_LINES, V_RIDX };
#define R(a) (s->reg[(a) >> 3])

typedef struct Perm {
    uint8_t dac[2048];                  /* the RAMDAC's indexed registers */
    uint8_t cur[1024];                  /* Permedia2: the pointer, two planes */
    uint8_t col[4][3];                  /* its colours */
    GwxBlt b;
} Perm;
#define P ((Perm *)s->priv)

static void perm_init(GwxCard *s)
{
    s->regs = 0x2000;                   /* 64 KB, a register every 8 bytes */
    s->reg = g_new0(uint32_t, s->regs);
    s->priv = g_new0(Perm, 1);
    gwx_bar_mmio(s, 0, 128 * KiB);
    gwx_bar_ram(s, 1, s->k->sub == PM3 ? 64 * MiB : 8 * MiB, true);
}

static void perm_reset(GwxCard *s)
{
    memset(P, 0, sizeof(Perm));
    R(0x0070) = 2;                      /* VGA */
    if (s->k->sub != PM3) {
        R(0x1040) = 0; R(0x1080) = 0x20;
        R(0x10c0) = 0x06002021 | (s->vga.vram_size_mb / 2 - 1) << 29;
    }
}

/* ---- drawing ---------------------------------------------------------------- */

static int product(uint32_t pp)
{
    int i, w = 0;

    for (i = 0; i < 3; i++, pp >>= 3) {
        w += pp & 7 ? 16 << (pp & 7) : 0;
    }
    return w;
}

static void perm_start(GwxCard *s, GwxBlt *b, bool bits)
{
    if (!b->bypp || !b->dpitch) {
        GWXERR("permedia: a drawing without a pixel size or a width\n");
        return;
    }
    if (bits) {
        P->b = *b;
        s->v[V_LINE] = 0;
        s->v[V_LINES] = b->h;
        s->qn = 0;
        if ((R(0x80a0) & 0x181) != 0x181) {
            GWXERR("permedia: bits in an order that is not modelled, %x\n", R(0x80a0));
        }
        return;
    }
    gwx_blt(s, b);
}

static void pm2_render(GwxCard *s, uint32_t v)
{
    static const int size[8] = { 1, 2, 4, 0, 3, 0, 0, 0 };
    GwxBlt b = { .src = -1, .rop = 0xcc, .cx1 = -1 };

    if ((v & 0xc0) != 0xc0) {
        GWXERR("permedia2: primitive %x\n", v);
        return;
    }
    if (!(R(0x8d90) & 8)) {
        return;                         /* nothing is written */
    }
    b.bypp = size[R(0x8ad0) & 7];
    b.dpitch = b.spitch = product(R(0x8a80) & 0x1ff) * b.bypp;
    b.x = R(0x80d0) & 0xfff; b.y = R(0x80d0) >> 16 & 0xfff;
    b.w = R(0x80d8) & 0xfff; b.h = R(0x80d8) >> 16 & 0xfff;
    b.dst = (int64_t)b.y * b.dpitch + b.x * b.bypp;
    b.left = !(v & 1 << 21); b.up = !(v & 1 << 22);
    b.fg = v & 8 ? R(0x8ac8) : R(0x87e8);
    if (!(v & 8) && !(R(0x87e0) & 1) && !(R(0x8d90) & 1)) {
        GWXERR("permedia2: a rectangle without a colour\n");
    }
    if ((R(0x8d90) & 1) && !(v & 8) && !(R(0x87e0) & 1)) {     /* a block fill and a constant colour read nothing */
        int dx = (int)(R(0x8d88) << 20) >> 20, dy = (int)(R(0x8d88) << 4) >> 20;

        b.src = b.dst + (int64_t)dy * b.spitch + dx * b.bypp;
    }
    if (R(0x8180) & 1) {
        b.cx0 = R(0x8188) & 0xfff; b.cy0 = R(0x8188) >> 16 & 0xfff;
        b.cx1 = (int)(R(0x8190) & 0xfff) - 1; b.cy1 = (int)(R(0x8190) >> 16 & 0xfff) - 1;
    }
    perm_start(s, &b, v & 1 << 11);
}

static uint8_t gx(uint32_t r)           /* X's numbering of the operations */
{
    return ((r & 1) << 3 | (r & 2) << 1 | (r & 4) >> 1 | (r & 8) >> 3) * 0x11;
}

static void pm3_render(GwxCard *s, uint32_t v)
{
    static const int size[4] = { 4, 2, 1, 0 };
    uint32_t c = R(0xb618);
    GwxBlt b = { .src = -1, .cx1 = -1 };

    if (!(c & 1 << 17)) {
        return;
    }
    b.bypp = size[R(0x80c0) & 3];
    b.dpitch = (R(0xb040) & 0xfff) * b.bypp;
    b.spitch = (R(0xaf18) & 0xfff) * b.bypp;
    b.x = (int16_t)R(0xb600); b.y = (int16_t)(R(0xb600) >> 16);
    b.w = v & 0xfff; b.h = v >> 16 & 0xfff;
    b.dst = (int64_t)b.y * b.dpitch + b.x * b.bypp;
    b.left = !(v & 1 << 28); b.up = !(v & 1 << 29);
    b.rop = c & 1 << 6 ? gx(c >> 7 & 15) : 0xcc;
    b.fg = R(0xb0c0); b.bg = R(0xb0c8);
    if (v & 1 << 14) {
        b.src = (int64_t)(b.y + (int16_t)(R(0xaf10) >> 16)) * b.spitch + (b.x + (int16_t)R(0xaf10)) * b.bypp;
    }
    if (c & 4) {
        b.cx0 = R(0x8188) & 0xfff; b.cy0 = R(0x8188) >> 16 & 0xfff;
        b.cx1 = (int)(R(0x8190) & 0xfff) - 1; b.cy1 = (int)(R(0x8190) >> 16 & 0xfff) - 1;
    }
    perm_start(s, &b, (v >> 12 & 3) == 2);
}

static void perm_bits(GwxCard *s, uint32_t v)
{
    if (!s->v[V_LINES]) {
        GWXERR("permedia: bits nobody asked for\n");
        return;
    }
    s->q[s->qn++] = cpu_to_le32(v);
    if (s->qn * 32 >= P->b.w || s->qn == ARRAY_SIZE(s->q)) {
        gwx_mono_line(s, &P->b, s->v[V_LINE]++, (uint8_t *)s->q, s->k->sub == PM3 ? !(R(0xb618) & 1) : true);
        s->v[V_LINES]--;
        s->qn = 0;
    }
}

/* ---- registers ----------------------------------------------------------------- */

static uint32_t dac_index(GwxCard *s)
{
    return s->k->sub == PM2 ? s->v[V_IDX] & 0xff : (R(0x4020) & 0xff) | (R(0x4028) & 7) << 8;
}

static uint64_t perm_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint32_t i = dac_index(s), v;

    a &= 0xffff;
    switch (a & ~7) {
    case 0x0000: return 0;                      /* not in reset */
    case 0x0018: return 256;                    /* room */
    case 0x0020: return s->v[V_SYNC];
    case 0x2000: s->v[V_SYNC] = 0; return (0x8c40 - 0x8000) >> 3;
    case 0x3070: return gwx_scanline(s);
    case 0x4008:
        v = s->vga.palette[(s->v[V_RIDX] & 0x3ff) % 768];
        s->v[V_RIDX]++;
        return v;
    case 0x4050: case 0x4030:
        if (s->k->sub == PM2) {
            return i == 0x29 || i == 0x33 ? 0x10 : P->dac[i];   /* the clocks are locked */
        }
        return i == 0x20d ? P->dac[i] | 2 : P->dac[i];
    }
    return a & 4 ? 0 : R(a);
}

static void perm_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    a &= 0xffff;
    if (size != 4 || (a & 7)) {
        GWXERR("permedia: %d bytes at %x\n", size, (int)a);
        return;
    }
    R(a) = v;
    switch (a) {
    case 0x4000: s->v[V_IDX] = v & 0xff; s->v[V_PSUB] = (v & 0xff) * 3; s->v[V_CC] = (v & 0xff) | (P->dac[6] >> 2 & 3) << 8; break;
    case 0x4018: s->v[V_RIDX] = (v & 0xff) * 3; break;
    case 0x4008: s->vga.palette[s->v[V_PSUB]++ % 768] = v; break;
    case 0x4020:
        if (s->k->sub == PM2) { s->v[V_CSUB] = (v & 3) * 3; }
        break;
    case 0x4028:
        if (s->k->sub == PM2) { P->col[s->v[V_CSUB] / 3 % 4][s->v[V_CSUB] % 3] = v; s->v[V_CSUB]++; }
        break;
    case 0x4058: P->cur[s->v[V_CC]++ & 1023] = v; break;
    case 0x4050: if (s->k->sub == PM2) { P->dac[dac_index(s)] = v; } break;
    case 0x4030: if (s->k->sub != PM2) { P->dac[dac_index(s)] = v; } break;
    case 0x8038: if (s->k->sub != PM3) { pm2_render(s, v); } break;
    case 0xb640: if (s->k->sub == PM3) { pm3_render(s, v); } break;
    case 0x8068: perm_bits(s, v); break;
    case 0x8c40: s->v[V_SYNC] = R(0x8c00) & 0x400 ? 1 : 0; break;
    }
}

/* ---- mode and pointer -------------------------------------------------------------- */

static bool perm_decode(GwxCard *s, GwxMode *m)
{
    int unit, htot = R(0x3010) + 1, hbend = R(0x3020), M, N;

    if (R(0x0070) & 2) {
        return false;
    }
    if (s->k->sub == PM2) {
        switch (P->dac[0x18] & 0x8f) {
        case 0x86: m->bpp = 16; break;
        case 0x88: m->bpp = 32; break;
        case 0x89: m->bpp = 24; break;
        default: m->bpp = 8;
        }
        unit = R(0x3058) & 0x10000 ? 64 : 32;
        M = P->dac[0x20]; N = P->dac[0x21];
        m->khz = N ? (14318 * M / N) >> (P->dac[0x22] & 7) : 0;
        m->dac8 = P->dac[0x1e] & 2;
    } else {
        static const int bpp[8] = { 8, 16, 32, 0, 24, 0, 0, 0 };

        m->bpp = bpp[P->dac[3] & 7];
        if (s->k->sub == PM2V && !(R(0x3058) & 0x10000)) {
            return false;
        }
        unit = s->k->sub == PM2V ? 64 : 128;
        M = P->dac[0x201]; N = P->dac[0x202];
        m->khz = M ? (14318 * N / M * (s->k->sub == PM3 ? 2 : 1)) >> (P->dac[0x203] & 7) : 0;
        m->dac8 = P->dac[0] & 1;
    }
    if (!m->bpp || htot <= hbend) {
        return false;
    }
    m->w = (htot - hbend) * unit / m->bpp;
    m->htot = htot * unit / m->bpp;
    m->vtot = R(0x3038) + 1;
    m->h = m->vtot - R(0x3040);
    m->pitch = (R(0x3008) & 0x7ff) * (s->k->sub == PM3 ? 16 : 8);
    m->start = R(0x3000) * (s->k->sub == PM3 ? 16 : 8);
    m->off = !(R(0x3058) & 1);
    m->dbl = R(0x3058) & 4;
    return true;
}

static uint32_t rgb(const uint8_t *c) { return c[0] << 16 | c[1] << 8 | c[2]; }

/* a pixel of two bits: X's meaning (0, 1 nothing; 2, 3 the colours) or
 * Windows' (0, 1 the colours; 2 nothing; 3 inverted) */
static void curbits(uint32_t *line, const GwxMode *m, int x, int v, bool xmode, uint32_t c0, uint32_t c1)
{
    if (xmode) {
        if (v & 2) {
            gwx_curpix(line, m, x, false, v & 1, c0, c1);
        }
    } else {
        gwx_curpix(line, m, x, v & 2, v & 1, c0, c1);
    }
}

static void perm_cursor(GwxCard *s, const GwxMode *m, uint32_t *line, int y)
{
    int x, row, px, py;

    if (s->k->sub == PM2) {
        int mode = P->dac[6] & 3;

        px = ((R(0x4060) & 0xff) | (R(0x4068) & 15) << 8) - 63;
        py = ((R(0x4070) & 0xff) | (R(0x4078) & 15) << 8) - 63;
        row = y - py;
        if (mode < 2 || row < 0 || row > 63) {
            return;
        }
        for (x = 0; x < 64; x++) {
            int b = 0x80 >> (x & 7), i = row * 8 + x / 8;

            curbits(line, m, px + x, (P->cur[512 + i] & b ? 2 : 0) | (P->cur[i] & b ? 1 : 0), mode == 3,
                    rgb(P->col[1]), rgb(P->col[2]));
        }
        return;
    }
    px = (int)((P->dac[7] | (P->dac[8] & 15) << 8) << 20) >> 20;
    py = (int)((P->dac[9] | (P->dac[10] & 15) << 8) << 20) >> 20;
    px -= P->dac[11] & 63;
    row = y - py + (P->dac[12] & 63);
    if (!(P->dac[5] & 1) || row < 0 || row > 63) {
        return;
    }
    for (x = 0; x < 64; x++) {
        int v = P->dac[0x400 + row * 16 + x / 4] >> (x & 3) * 2 & 3;
        int c0 = s->k->sub == PM3 ? 42 : 0, c1 = s->k->sub == PM3 ? 39 : 3;

        curbits(line, m, px + x, v, P->dac[5] & 0x10, rgb(&P->dac[0x303 + c0]), rgb(&P->dac[0x303 + c1]));
    }
}

static const GwxFamily perm = {
    .init = perm_init, .reset = perm_reset, .decode = perm_decode, .cursor = perm_cursor,
    .mread = perm_mread, .mwrite = perm_mwrite,
};

static const GwxKind kinds[] = {
    { "permedia2", "3Dlabs Permedia2", 0x3d3d, 0x0007, 1, PM2, 8, &perm },
    { "tvp4020", "Texas Instruments TVP4020 (Permedia2)", 0x104c, 0x3d07, 1, PM2, 8, &perm },
    { "permedia2v", "3Dlabs Permedia2V", 0x3d3d, 0x0009, 1, PM2V, 8, &perm },
    { "permedia3", "3Dlabs Permedia3", 0x3d3d, 0x000a, 1, PM3, 32, &perm },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
