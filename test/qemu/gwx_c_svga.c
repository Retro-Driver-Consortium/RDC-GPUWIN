/*
 * gwx-card: chips whose Linux drivers only set modes: ARK Logic 2000PV with
 * its ICS5342 RAMDAC (arkfb) and VIA's VT8623, the CLE266's graphics
 * (vt8623fb), Chips & Technologies 65550 as chipsfb knows it: one size.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

/* ---- ARK 2000PV ----------------------------------------------------------- */

enum { V_DAC, V_PI, V_M, V_N };

static void ark_init(GwxCard *s) { gwx_bar_ram(s, 0, 8 * MiB, true); }

static void ark_reset(GwxCard *s)
{
    s->sr[0x10] = s->vga.vram_size_mb == 4 ? 0x80 : s->vga.vram_size_mb == 2 ? 0x40 : 0;
    s->v[V_M] = 0x5b; s->v[V_N] = 0x29;
}

/* SR1C bit 7 is the RAMDAC's third address line */
static bool ark_out(GwxCard *s, uint32_t port, uint8_t v)
{
    if (!(s->sr[0x1c] & 0x80)) {
        return false;
    }
    switch (port) {
    case 0x3c8: s->v[V_PI] = v * 2; return true;
    case 0x3c9:
        if (s->v[V_PI] / 2 == 3) {
            s->v[V_M + (s->v[V_PI] & 1)] = v;
        }
        s->v[V_PI]++;
        return true;
    case 0x3c6: s->v[V_DAC] = v; return true;
    case 0x3c7: return true;
    }
    return false;
}

static void ark_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set == 'S' && i == 0x10) {
        s->sr[i] = (s->sr[i] & 0x3f) | (old & 0xc0);
    }
}

static bool ark_decode(GwxCard *s, GwxMode *m)
{
    int mul = 1, div = 1;

    if ((s->sr[0x11] & 0x0f) < 6) {
        return false;
    }
    switch (s->v[V_DAC] & 0xf0) {
    case 0x00: m->bpp = 8; break;
    case 0x10: m->bpp = 8; div = 2; break;
    case 0x30: m->bpp = 15; break;
    case 0x50: m->bpp = 16; break;
    case 0x90: m->bpp = 24; mul = 3; div = 2; break;
    case 0x70: m->bpp = 32; mul = 2; break;
    default: return false;
    }
    m->w = ((CRX(1) | (CRX(0x41) & 0x40) << 2) + 1) * 8 * div / mul;
    m->htot = ((CRX(0) | (CRX(0x41) & 0x80) << 1) + 5) * 8 * div / mul;
    m->h = (gwx_vdisp(s) | (CRX(0x40) & 0x40) << 4) + 1;
    m->vtot = (gwx_vtotal(s) | (CRX(0x40) & 0x80) << 3) + 2;
    m->pitch = (CRX(0x13) | (CRX(0x41) & 8) << 5) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | (CRX(0x40) & 7) << 16) * 8;
    m->khz = ((uint64_t)14318 * (s->v[V_M] + 2) / ((s->v[V_N] & 31) + 2) >> (s->v[V_N] >> 5 & 3)) * div / mul;
    m->off = (s->vga.sr[1] & 0x20) || !(CRX(0x17) & 0x80);
    m->dbl = CRX(9) & 0x80;
    return true;
}

static const GwxFamily ark = { .init = ark_init, .reset = ark_reset, .decode = ark_decode, .out = ark_out, .wrote = ark_wrote };

/* ---- VIA VT8623 ------------------------------------------------------------- */

static void vt_init(GwxCard *s)
{
    gwx_bar_ram(s, 0, 64 * MiB, true);
    gwx_bar_mmio(s, 1, 16 * MiB);
}

static void vt_reset(GwxCard *s)
{
    s->sr[0x34] = s->vga.vram_size_mb * 2 - 1;
    s->sr[0x39] = s->vga.vram_size_mb / 4;
}

static bool vt_out(GwxCard *s, uint32_t port, uint8_t v)
{
    if (port == 0x3c5 && s->si > 0x10 && !(s->sr[0x10] & 1)) {
        GWXERR("vt8623: SR%02X written while locked\n", s->si);
        return true;
    }
    return false;
}

static uint64_t vt_mread(GwxCard *s, int bar, hwaddr a, unsigned size) { return 0; }
static void vt_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size) { }

static bool vt_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[4] = { 8, 16, 0, 32 };
    int n = s->sr[0x46] & 0x3f, r = s->sr[0x46] >> 6;

    if ((s->sr[0x15] & 0x22) != 0x22) {
        return false;
    }
    m->bpp = fmt[s->sr[0x15] >> 2 & 3];
    if (!m->bpp || !n) {
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = ((CRX(0) | (CRX(0x36) & 8) << 5) + 5) * 8;
    m->h = (gwx_vdisp(s) | (CRX(0x35) & 4) << 8) + 1;
    m->vtot = (gwx_vtotal(s) | (CRX(0x35) & 1) << 10) + 2;
    m->pitch = (CRX(0x13) | (CRX(0x35) & 0xe0) << 3) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | CRX(0x34) << 16 | (CRX(0x48) & 3) << 24) * 2;
    m->khz = (uint64_t)14318 * s->sr[0x47] / n >> r;
    m->off = (s->vga.sr[1] & 0x20) || (CRX(0x36) & 0x30) || !(CRX(0x17) & 0x80);
    m->dbl = CRX(9) & 0x80;
    return true;
}

static const GwxFamily vt = {
    .init = vt_init, .reset = vt_reset, .decode = vt_decode, .out = vt_out, .mread = vt_mread, .mwrite = vt_mwrite,
};

/* ---- Chips & Technologies 65550 --------------------------------------------- */

static void ct_init(GwxCard *s) { gwx_bar_ram(s, 0, 16 * MiB, false); }
static void ct_reset(GwxCard *s) { }

static bool ct_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    switch (port) {
    case 0x3d6: *v = s->xi; return true;
    case 0x3d7: *v = s->xr[s->xi]; return true;
    case 0x3d0: *v = s->fi; return true;
    case 0x3d1: *v = s->fr[s->fi]; return true;
    }
    return false;
}

static bool ct_out(GwxCard *s, uint32_t port, uint8_t v)
{
    switch (port) {
    case 0x3d6: s->xi = v; return true;
    case 0x3d7: s->xr[s->xi] = v; return true;
    case 0x3d0: s->fi = v; return true;
    case 0x3d1: s->fr[s->fi] = v; return true;
    }
    return false;
}

static bool ct_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[16] = { [2] = 8, [4] = 15, [5] = 16, [6] = 24, [7] = 32 };

    if (!(s->xr[0x0a] & 2) || !(s->xr[0x81] & 0x10)) {
        return false;
    }
    m->bpp = fmt[s->xr[0x81] & 15];
    if (!m->bpp) {
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = (CRX(0) + 5) * 8;
    m->h = ((CRX(0x12) | (CRX(0x31) & 15) << 8)) + 1;
    m->vtot = ((CRX(6) | (CRX(0x30) & 15) << 8)) + 2;
    m->pitch = (CRX(0x13) | (CRX(0x41) & 15) << 8) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8) * 4;
    m->khz = (uint64_t)14318 * (s->xr[0xc8] + 2) / (s->xr[0xc9] + 2) >> (s->xr[0xcb] >> 4 & 7);
    m->off = (s->vga.sr[1] & 0x20) || !(CRX(0x17) & 0x80);
    m->dac8 = s->xr[0x80] & 0x80;
    return true;
}

static const GwxFamily ct = { .init = ct_init, .reset = ct_reset, .decode = ct_decode, .in = ct_in, .out = ct_out };

static const GwxKind kinds[] = {
    { "ark2000pv", "ARK Logic 2000PV", 0xedd8, 0xa099, 0, 0, 4, &ark },
    { "vt8623", "VIA VT8623 (CLE266)", 0x1106, 0x3122, 0, 0, 16, &vt },
    { "ct65550", "Chips & Technologies 65550", 0x102c, 0x00e0, 0, 0, 2, &ct },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
