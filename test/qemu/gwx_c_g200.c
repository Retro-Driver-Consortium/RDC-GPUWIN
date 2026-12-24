/*
 * gwx-card: Matrox G200 (PCI, AGP) and the servers' G200e: SE A, SE B, EV, WB,
 * EH, ER, EW3, EH3, EH5, from Linux mgag200: the CRTC with its extension, the
 * RAMDAC, every variant's own pixel clock, DDC.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { G200, SEA, SEB, EV, WB, EH, ER, EW3, EH3, EH5 };
enum { V_DAC, V_PW, V_PR };
#define DAC(i) (s->xr[i])
#define EXT(i) (s->fr[i])

static void mga_init(GwxCard *s)
{
    gwx_bar_ram(s, 0, 16 * MiB, true);
    gwx_bar_mmio(s, 1, 16 * KiB);
}

static void mga_reset(GwxCard *s) { }

static bool mga_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    switch (port) {
    case 0x3de: *v = s->fi; return true;
    case 0x3df: *v = EXT(s->fi & 15); return true;
    }
    return false;
}

static bool mga_out(GwxCard *s, uint32_t port, uint8_t v)
{
    switch (port) {
    case 0x3de: s->fi = v; return true;
    case 0x3df: EXT(s->fi & 15) = v; return true;
    }
    return false;
}

static void ddc_bits(GwxCard *s, int *scl, int *sda)
{
    switch (s->k->sub) {                /* the bits of mgag200's table */
    case G200: *sda = 1 << 1; *scl = 1 << 3; break;
    case EH: case EH3: case EH5: case ER: *sda = 1 << 1; *scl = 1 << 0; break;
    default: *sda = 1 << 0; *scl = 1 << 1;
    }
}

static uint8_t dac_read(GwxCard *s, uint8_t i)
{
    int scl, sda;

    if (i == 0x2b) {
        ddc_bits(s, &scl, &sda);
        return (s->scl ? scl : 0) | (s->sda ? sda : 0);
    }
    return DAC(i);
}

static void dac_write(GwxCard *s, uint8_t i, uint8_t v)
{
    int scl, sda;

    DAC(i) = v;
    if (i == 0x2a || i == 0x2b) {
        ddc_bits(s, &scl, &sda);
        gwx_ddc(s, !(DAC(0x2a) & scl) || (DAC(0x2b) & scl), !(DAC(0x2a) & sda) || (DAC(0x2b) & sda));
    }
}

static uint64_t mga_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint64_t v = 0;
    unsigned i;

    switch (a & ~3) {
    case 0x1e14: v = gwx_vblank(s) ? 8 : 0; return v >> (a & 3) * 8;    /* the engine is idle */
    case 0x1e20: return gwx_scanline(s) >> (a & 3) * 8;
    case 0x1e24: return s->k->sub == SEA ? 1 : s->k->sub == SEB ? 4 : 0;
    }
    if (a >= 0x1fb0 && a < 0x1fe0) {
        return gwx_ports_read(s, a - 0x1c00, size);
    }
    for (i = 0; i < size; i++) {
        uint8_t b = 0;

        switch (a + i) {
        case 0x3c00: b = s->v[V_PW] / 3; break;
        case 0x3c01: b = s->vga.palette[s->v[V_PR]++ % 768]; break;
        case 0x3c02: b = 0xff; break;
        case 0x3c0a: b = dac_read(s, s->v[V_DAC]); break;
        }
        v |= (uint64_t)b << i * 8;
    }
    return v;
}

static void mga_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    unsigned i;

    if (a >= 0x1fb0 && a < 0x1fe0) {
        gwx_ports_write(s, a - 0x1c00, v, size);
        return;
    }
    for (i = 0; i < size; i++) {
        uint8_t b = v >> i * 8;

        switch (a + i) {
        case 0x3c00: s->v[V_DAC] = b; s->v[V_PW] = b * 3; break;
        case 0x3c01: s->vga.palette[s->v[V_PW]++ % 768] = b; break;
        case 0x3c03: s->v[V_PR] = b * 3; break;
        case 0x3c0a: dac_write(s, s->v[V_DAC], b); break;
        }
    }
}

/* the pixel clock in kHz from the variant's three registers */
static uint32_t mga_clock(GwxCard *s)
{
    int at[3] = { 0x4c, 0x4d, 0x4e }, M, N, P;

    switch (s->k->sub) {
    case EV: case EH: case EH3: case EH5: at[0] = 0xb6; at[1] = 0xb7; at[2] = 0xb8; break;
    case WB: case EW3: case ER: at[0] = 0xb7; at[1] = 0xb6; at[2] = 0xb8; break;
    }
    M = DAC(at[0]); N = DAC(at[1]); P = DAC(at[2]);
    switch (s->k->sub) {
    case G200: return 27050ull * (N + 1) / (M + 1) / ((P & 7) + 1);
    case SEA: return 25000ull * ((N | (M & 0x80) << 1) + 1) / ((M & 0x1f) + 1) / ((P & 15) + 1);
    case SEB: return 25000ull * (N + 1) / ((M & 0x1f) + 1) / ((P & 15) + 1) / 2;
    case EV: return 50000ull * (N + 1) / (M + 1) / ((P & 15) + 1);
    case WB: return 48000ull * ((N | (M & 0x80) << 1 | (P & 0xc0) << 3) + 1) / ((M & 0x7f) + 1) / ((P & 15) + 1);
    case EH: return 33333ull * ((N | (M & 0x80) << 1) + 1) / ((M & 0x7f) + 1) / ((P & 15) + 1);
    case ER: return 48000ull * (N + 1) / ((P & 7) + 1) / (1 << (M & 7)) / ((M >> 3) + 1);
    case EW3:
        if (!(M & 0x7f) || !(P & 7) || !(P >> 3 & 7)) {
            return 0;
        }
        return 25000ull * (N | (M & 0x80) << 1 | (P & 0xc0) << 3) / (M & 0x7f) / (P & 7) / (P >> 3 & 7);
    case EH3: return M & 0x7f ? 25000ull * (N | (M & 0x80) << 1) / (M & 0x7f) : 0;
    case EH5: return 25000ull * (M | (P & 1) << 8) / 4 / ((N & 7) + 1) / ((N >> 4 & 7) + 1);
    }
    return 0;
}

static bool mga_decode(GwxCard *s, GwxMode *m)
{
    static const int bpp[8] = { 8, 15, 16, 24, 0, 0, 0, 32 }, size[4] = { 8, 16, 24, 32 };

    if (!(EXT(3) & 0x80) || !(s->vga.gr[6] & 1)) {
        return false;
    }
    m->bpp = bpp[DAC(0x19) & 7];
    if (!m->bpp || size[EXT(3) & 3] != (m->bpp + 1) / 8 * 8) {
        GWXERR("g200: CRTC scale %d does not fit the RAMDAC's mode %d\n", EXT(3) & 3, DAC(0x19) & 7);
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = ((CRX(0) | (EXT(1) & 1) << 8) + 5) * 8;
    m->h = (gwx_vdisp(s) | (EXT(2) & 4) << 8) + 1;
    m->vtot = (gwx_vtotal(s) | (EXT(2) & 3) << 10) + 2;
    m->pitch = (CRX(0x13) | (EXT(0) & 0x30) << 4) * 16;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | (EXT(0) & 15) << 16 | (EXT(0) & 0x40) << 14) * 8;
    m->khz = mga_clock(s);
    m->off = (s->vga.sr[1] & 0x20) || (EXT(1) & 0x30);
    m->lut = m->bpp != 15 && m->bpp != 16;
    m->dac8 = DAC(0x1e) & 8;
    return true;
}

static const GwxFamily mga = {
    .init = mga_init, .reset = mga_reset, .decode = mga_decode, .in = mga_in, .out = mga_out,
    .mread = mga_mread, .mwrite = mga_mwrite,
};

static const GwxKind kinds[] = {
    { "g200", "Matrox G200 (PCI)", 0x102b, 0x0520, 1, G200, 8, &mga },
    { "g200agp", "Matrox G200 (AGP)", 0x102b, 0x0521, 1, G200, 8, &mga },
    { "g200se_a", "Matrox G200e SE A", 0x102b, 0x0522, 0, SEA, 8, &mga },
    { "g200se_b", "Matrox G200e SE B", 0x102b, 0x0524, 0, SEB, 8, &mga },
    { "g200ev", "Matrox G200eV", 0x102b, 0x0530, 0, EV, 8, &mga },
    { "g200wb", "Matrox G200eW (Winbond)", 0x102b, 0x0532, 0, WB, 8, &mga },
    { "g200eh", "Matrox G200eH (HP iLO)", 0x102b, 0x0533, 0, EH, 16, &mga },
    { "g200er", "Matrox G200eR (Renesas)", 0x102b, 0x0534, 0, ER, 16, &mga },
    { "g200ew3", "Matrox G200eW3", 0x102b, 0x0536, 0, EW3, 16, &mga },
    { "g200eh3", "Matrox G200eH3", 0x102b, 0x0538, 0, EH3, 16, &mga },
    { "g200eh5", "Matrox G200eH5", 0x102b, 0x053a, 0, EH5, 16, &mga },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
