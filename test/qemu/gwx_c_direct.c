/*
 * gwx-card: chips whose Linux drivers set modes through memory-mapped
 * registers of their own and draw with the processor: ST/PowerVR Kyro
 * (kyrofb) and Silicon Motion SM710, SM712, SM720 (sm712fb).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

#define R(a) (s->reg[(a) >> 2])

static uint64_t reg_read(GwxCard *s, hwaddr a, unsigned size)
{
    uint32_t v = a < s->regs * 4 ? R(a) : 0;

    v >>= (a & 3) * 8;
    return size == 4 ? v : v & ((1u << size * 8) - 1);
}

static void reg_write(GwxCard *s, hwaddr a, uint64_t v, unsigned size)
{
    uint32_t m = size == 4 ? ~0u : ((1u << size * 8) - 1) << (a & 3) * 8;

    if (a < s->regs * 4) {
        R(a) = (R(a) & ~m) | ((uint32_t)v << (a & 3) * 8 & m);
    }
}

/* ---- Kyro -------------------------------------------------------------------- */

static void kyro_init(GwxCard *s)
{
    s->regs = 0x800;
    s->reg = g_new0(uint32_t, s->regs);
    gwx_bar_ram(s, 0, s->vga.vram_size, true);
    gwx_bar_mmio(s, 1, 512 * KiB);
    pci_set_word(s->dev.config + PCI_SUBSYSTEM_ID, 0x0010);     /* SDRAM type 1, 115 MHz */
}

static void kyro_reset(GwxCard *s) { R(0x80) = 0x7fff; }

static uint64_t kyro_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    if ((a & ~3) == 0x14a0) {
        return gwx_scanline(s);
    }
    return reg_read(s, a, size);
}

static void kyro_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size) { reg_write(s, a, v, size); }

static bool kyro_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[8] = { 8, 15, 16, 24, 32, 0, 0, 0 };
    uint32_t p = R(0x1404), pll = R(0x184);
    int n;

    if (!(R(0x147c) & 0x80000000) || !(R(0x80) & 1)) {
        return false;
    }
    m->bpp = fmt[R(0x144c) & 7];
    if (!m->bpp) {
        return false;
    }
    n = 128 / m->bpp;                   /* pixels in a unit of 128 bits */
    m->w = ((p >> 23) + 1) * n;
    m->h = (p >> 12 & 0x7ff) + 1;
    m->pitch = (p & 0x7ff) * 16;
    m->start = (R(0x1400) & 0x1fffff) * 16;
    m->htot = R(0x1460) & 0xfff;
    m->vtot = R(0x146c) & 0xfff;
    n = pll & 3;
    m->khz = 14318 * ((pll >> 2 & 0x1ff) + 2) / ((pll >> 11 & 31) + 2) >> (n == 3 ? 2 : n);
    m->off = !(R(0x1480) & 1);
    m->dac8 = true;
    if ((R(0x1468) >> 16 & 0xfff) - (R(0x1464) >> 16 & 0xfff) < (uint32_t)m->w ||
        (R(0x1474) >> 16 & 0xfff) - (R(0x1470) >> 16 & 0xfff) < (uint32_t)m->h) {
        GWXERR("kyro: the timing's window is smaller than the picture\n");
    }
    return true;
}

static const GwxFamily kyro = {
    .init = kyro_init, .reset = kyro_reset, .decode = kyro_decode, .mread = kyro_mread, .mwrite = kyro_mwrite,
};

/* ---- Silicon Motion --------------------------------------------------------------- */

enum { SM712, SM720 };

static void sm_init(GwxCard *s)
{
    s->regs = 0x4000;                   /* the first 64 KB: drawing at 0 or 8000h, video at 800h or C000h */
    s->reg = g_new0(uint32_t, s->regs);
    if (s->k->sub == SM720) {
        gwx_bar_layout(s, 0, 64 * MiB, 2 * MiB, 0, 2 * MiB);
    } else {
        gwx_bar_layout(s, 0, 16 * MiB, 0, 4 * MiB, 4 * MiB);
    }
}

static void sm_reset(GwxCard *s)
{
    s->sr[0x76] = s->vga.vram_size_mb == 16 ? 0x40 : s->vga.vram_size_mb == 8 ? 0 : 0xc0;
}

#define SMP(a) ((a) - (s->k->sub == SM720 ? 0xc0000 : 0x300000))
#define VPR(i) R((s->k->sub == SM720 ? 0x800 : 0xc000) + (i))

static uint64_t sm_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint64_t p = SMP(a);

    return p >= 0x3b0 && p < 0x3e0 ? gwx_ports_read(s, p, size) : reg_read(s, a, size);
}

static void sm_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    uint64_t p = SMP(a);

    if (p >= 0x3b0 && p < 0x3e0) {
        gwx_ports_write(s, p, v, size);
    } else {
        reg_write(s, a, v, size);
    }
}

static void sm_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set == 'S' && i == 0x76) {
        s->sr[i] = (s->sr[i] & 0x3f) | (old & 0xc0);
    }
}

static bool sm_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[8] = { 8, 0, 16, 32, 24, 0, 0, 0 };
    int d = s->sr[0x6d] & 0x3f;

    if (!(VPR(0x10) & 0x3ff) || !d) {
        return false;
    }
    m->bpp = fmt[VPR(0) >> 16 & 7];
    if (!m->bpp) {
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = (CRX(0) + 5) * 8;
    m->h = gwx_vdisp(s) + 1;
    m->vtot = gwx_vtotal(s) + 2;
    m->pitch = (VPR(0x10) & 0x3ff) * 8;
    m->start = (VPR(0x0c) & 0x1fffff) * 8;
    m->khz = 14318 * s->sr[0x6c] / d >> (s->sr[0x6d] >> 7);
    m->off = (s->vga.sr[1] & 0x20) || !(s->sr[0x31] & 3);
    return true;
}

static const GwxFamily sm = {
    .init = sm_init, .reset = sm_reset, .decode = sm_decode, .mread = sm_mread, .mwrite = sm_mwrite, .wrote = sm_wrote,
};

static const GwxKind kinds[] = {
    { "kyro", "ST/PowerVR Kyro (STG4000)", 0x104a, 0x0010, 5, 0, 32, &kyro },
    { "sm710", "Silicon Motion SM710 LynxEM", 0x126f, 0x0710, 0, SM712, 4, &sm },
    { "sm712", "Silicon Motion SM712 LynxEM+", 0x126f, 0x0712, 0, SM712, 4, &sm },
    { "sm720", "Silicon Motion SM720 Lynx3DM", 0x126f, 0x0720, 0, SM720, 16, &sm },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
