/*
 * gwx-card: NeoMagic MagicGraph 128 to 256XL+, from Linux neofb: the registers
 * behind GR9's lock, the NM2200 family's drawing engine (fills, copies, pixels
 * and single-colour pictures from the computer).
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { NM2070, NM2090, NM2097, NM2160, NM2200 };
enum { V_LEFT, V_ROW, V_ROWS };
enum { BLTSTAT, BLTCNTL, XPCOLOR, FGCOLOR, BGCOLOR, PITCH, CLIPLT, CLIPRB, SRCBIT, SRCSTART, RES0, DSTSTART, XYEXT };

static void neo_init(GwxCard *s)
{
    s->regs = 0x800;
    s->reg = g_new0(uint32_t, s->regs);
    if (s->k->sub == NM2070) {
        gwx_bar_both(s, 0, 16 * MiB, 1 * MiB, 2 * MiB);
    } else if (s->k->sub == NM2090) {
        gwx_bar_both(s, 0, 16 * MiB, 2 * MiB, 2 * MiB);
    } else {
        gwx_bar_ram(s, 0, 16 * MiB, true);
        gwx_bar_mmio(s, 1, 2 * MiB);
    }
}

static void neo_reset(GwxCard *s)
{
    s->gr[0x20] = (strstr(s->k->name, "lcd") ? 2 : 1) | 0x10;   /* the panel or the monitor; a panel of 1024x768 */
    s->gr[0x21] = 0x12;                                         /* TFT, colour */
}

static bool neo_out(GwxCard *s, uint32_t port, uint8_t v)
{
    if (port == 0x3cf && s->gi > 9 && s->gr[9] != 0x26) {
        GWXERR("neo: GR%02X written while locked\n", s->gi);
        return true;
    }
    return false;
}

static void neo_finish(GwxCard *s, GwxBlt *b)
{
    uint32_t c = s->reg[BLTCNTL], bpp = s->reg[BLTSTAT] >> 24 & 3;

    memset(b, 0, sizeof(*b));
    b->bypp = bpp;
    b->rop = (c >> 16 & 15) * 0x11;
    b->w = s->reg[XYEXT] & 0xffff;
    b->h = s->reg[XYEXT] >> 16;
    b->dpitch = s->reg[PITCH] >> 16;
    b->spitch = s->reg[PITCH] & 0xffff;
    b->dst = s->reg[DSTSTART];
    b->src = c & 8 ? -1 : (int64_t)s->reg[SRCSTART];
    b->fg = s->reg[FGCOLOR];
    b->bg = s->reg[BGCOLOR];
    b->cx1 = -1;
}

static void neo_blt(GwxCard *s)
{
    uint32_t c = s->reg[BLTCNTL];
    GwxBlt b;

    if (s->k->sub < NM2200) {
        return;
    }
    neo_finish(s, &b);
    if (!b.bypp || !b.dpitch) {
        GWXERR("neo: a drawing without a depth or a pitch\n");
        return;
    }
    if (c & 0x80) {                             /* from the computer */
        s->v[V_ROW] = 0;
        s->v[V_ROWS] = b.h;
        s->qn = 0;
        if (!s->priv) {
            s->priv = g_malloc0(16384);
        }
        return;
    }
    b.left = c & 2;
    b.up = c & 1;
    if (b.left) {
        b.dst -= (b.w - 1) * b.bypp; b.src -= b.src >= 0 ? (b.w - 1) * b.bypp : 0;
    }
    if (b.up) {
        b.dst -= (int64_t)(b.h - 1) * b.dpitch; b.src -= b.src >= 0 ? (int64_t)(b.h - 1) * b.spitch : 0;
    }
    gwx_blt(s, &b);
}

static void neo_data(GwxCard *s, uint8_t v)
{
    uint8_t *d = s->priv;
    GwxBlt b;
    unsigned row;
    int x;

    if (!s->v[V_ROWS]) {
        GWXERR("neo: data nobody asked for\n");
        return;
    }
    neo_finish(s, &b);
    row = s->reg[BLTCNTL] & 0x40 ? (b.w + 7) / 8 : b.w * b.bypp;
    d[s->qn++] = v;
    if (s->qn < row) {
        return;
    }
    if (s->reg[BLTCNTL] & 0x40) {
        gwx_mono_line(s, &b, s->v[V_ROW], d, s->reg[BLTCNTL] & 4);
    } else {
        for (x = 0; x < (int)row; x++) {
            uint64_t a = b.dst + (uint64_t)s->v[V_ROW] * b.dpitch + x;

            if (a < s->vga.vram_size) {
                s->vga.vram_ptr[a] = d[x];
            }
        }
    }
    s->qn = 0;
    s->v[V_ROW]++;
    s->v[V_ROWS]--;
}

static uint64_t neo_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint32_t v = a < 0x2000 ? s->reg[a >> 2] : 0;

    if ((a & ~3) == 0) {
        v = (v & ~0xffffu) | 2;                 /* idle, room in the queue */
    }
    v >>= (a & 3) * 8;
    return size == 4 ? v : v & ((1u << size * 8) - 1);
}

static void neo_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    unsigned i;

    if (a >= 0x100000) {
        for (i = 0; i < size; i++) {
            neo_data(s, v >> (i * 8));
        }
        return;
    }
    if (a >= 0x2000 || size != 4) {
        return;
    }
    s->reg[a >> 2] = v;
    if (a == XYEXT * 4) {
        neo_blt(s);
    }
}

static bool neo_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[8] = { 0, 8, 15, 16, 24, 32, 0, 0 };
    int n, d, f;

    m->bpp = fmt[s->gr[0x90] & 7];
    if (!m->bpp) {
        return false;
    }
    m->w = (CRX(1) + 1) * 8;
    m->htot = (CRX(0) + 5) * 8;
    m->h = gwx_vdisp(s) + 1;
    m->vtot = gwx_vtotal(s) + 2;
    if (s->k->sub == NM2200) {
        m->h += (CRX(0x70) & 2) << 9;
        m->vtot += (CRX(0x70) & 1) << 10;
    }
    m->pitch = (CRX(0x13) | s->gr[0x0f] << 8) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | (s->gr[0x0e] & 15) << 16) * 4;
    n = s->gr[0x9b] & 0x7f;
    f = (s->k->sub == NM2200 ? s->gr[0x8f] : s->gr[0x9b]) >> 7;
    d = s->gr[0x9f];
    m->khz = s->gr[0x20] & 2 ? 65000 : (14318 * (n + 1) / (d + 1)) >> f;
    m->off = s->vga.sr[1] & 0x20;
    m->lut = m->bpp > 8;
    m->dac8 = m->bpp > 8;                       /* neofb fills the palette with 0 to 255 there */
    if (m->bpp == 16) {
        m->lut = false;                         /* 64 entries of 5 and 6 bits: straight */
    }
    m->dbl = CRX(9) & 0x80;
    return true;
}

static const GwxFamily neo = {
    .init = neo_init, .reset = neo_reset, .decode = neo_decode, .out = neo_out, .mread = neo_mread, .mwrite = neo_mwrite,
};

static const GwxKind kinds[] = {
    { "nm2070", "NeoMagic MagicGraph128", 0x10c8, 0x0001, 0, NM2070, 1, &neo },
    { "nm2090", "NeoMagic MagicGraph128V", 0x10c8, 0x0002, 0, NM2090, 2, &neo },
    { "nm2093", "NeoMagic MagicGraph128ZV", 0x10c8, 0x0003, 0, NM2090, 2, &neo },
    { "nm2097", "NeoMagic MagicGraph128ZV+", 0x10c8, 0x0083, 0, NM2097, 2, &neo },
    { "nm2160", "NeoMagic MagicGraph128XD", 0x10c8, 0x0004, 0, NM2160, 2, &neo },
    { "nm2200", "NeoMagic MagicGraph256AV", 0x10c8, 0x0005, 0, NM2200, 4, &neo },
    { "nm2230", "NeoMagic MagicGraph256AV+", 0x10c8, 0x0025, 0, NM2200, 4, &neo },
    { "nm2360", "NeoMagic MagicMedia256ZX", 0x10c8, 0x0006, 0, NM2200, 4, &neo },
    { "nm2380", "NeoMagic MagicMedia256XL+", 0x10c8, 0x0016, 0, NM2200, 8, &neo },
    { "nm2200lcd", "NeoMagic MagicGraph256AV, the panel alone", 0x10c8, 0x0005, 0, NM2200, 4, &neo },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
