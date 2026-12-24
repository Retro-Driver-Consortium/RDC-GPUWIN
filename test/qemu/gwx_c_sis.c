/*
 * gwx-card: SiS 300, 315H, 315, 315PRO, 330 (Xabre), 650 and XGI's Volari Z7
 * and V3XT, from Linux sisfb: the VGA with extended sequencer and CRTC
 * registers behind a password, in the relocated I/O space, the clock of 2Bh
 * and 2Ch, DDC, the 2D engine's fills and copies. No video bridge.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { S300, S315, S330, S650, X20, X40 };

static void sis_init(GwxCard *s)
{
    gwx_bar_ram(s, 0, 128 * MiB, true);
    gwx_bar_mmio(s, 1, 128 * KiB);
    gwx_bar_io(s, 2, 128);
    s->regs = 32;
    s->reg = g_new0(uint32_t, s->regs);
}

static void sis_reset(GwxCard *s)
{
    int mb = s->vga.vram_size_mb, l = ctz32(mb);

    s->sr[0x14] = s->k->sub == S300 ? mb - 1 : s->k->sub == S650 ? mb / 4 - 1 : l << 4;
    s->sr[0x11] = 3;
}

static bool open_(GwxCard *s) { return s->vga.sr[5] == 0xa1; }

static bool sis_out(GwxCard *s, uint32_t port, uint8_t v)
{
    if (port == 0x3c5 && s->si == 5) {
        s->vga.sr[5] = v == 0x86 ? 0xa1 : 0x21;
        return true;
    }
    if (port == 0x3c5 && s->si > 5 && !open_(s)) {
        GWXERR("sis: SR%02X written while locked\n", s->si);
        return true;
    }
    if (port == 0x3c5 && (s->si == 6 || s->si == 7)) {  /* the VGA has no such registers */
        s->sr[s->si] = v;
        return true;
    }
    return false;
}

static bool sis_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    if (port == 0x3c5 && s->si == 5) {
        *v = s->vga.sr[5];
        return true;
    }
    if (port == 0x3c5 && (s->si == 6 || s->si == 7)) {
        *v = s->sr[s->si];
        return true;
    }
    if (port == 0x3c5 && s->si == 0x11) {
        *v = (s->sr[0x11] & ~3) | (s->scl ? 1 : 0) | (s->sda ? 2 : 0);
        return true;
    }
    return false;
}

static void sis_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set == 'S' && i == 0x11) {
        gwx_ddc(s, s->sr[i] & 1, s->sr[i] & 2);
    } else if (set == 'S' && i == 0x14) {
        s->sr[i] = old;
    }
}

/* the command registers 8200h to 823Fh; 8240h starts */
static void sis_fire(GwxCard *s)
{
    uint32_t *r = s->reg, cmd = r[15];
    int depth = s->k->sub == S300 ? r[1] >> 30 : cmd >> 16 & 3;
    static const int by3[4] = { 1, 2, 2, 4 }, by315[4] = { 1, 2, 4, 4 };
    GwxBlt b = {
        .bypp = (s->k->sub == S300 ? by3 : by315)[depth], .dpitch = r[5] & 0xffff, .spitch = r[1] & 0xffff,
        .w = r[6] & 0xffff, .h = r[6] >> 16, .rop = cmd >> 8, .fg = r[7], .bg = r[8], .cx1 = -1, .src = -1,
    };
    int dx = r[3] >> 16, dy = r[3] & 0xffff, sx = r[2] >> 16, sy = r[2] & 0xffff;
    int64_t sa;

    if ((cmd & 0xf) != 0 || (cmd & 0x140000f0 & ~0x40)) {
        GWXERR("sis: command %08x is not in the model\n", cmd);
        return;
    }
    if (s->k->sub == S300) {
        b.left = !(cmd & 0x10000);
        b.up = !(cmd & 0x20000);
        if (b.left) { dx -= b.w - 1; sx -= b.w - 1; }
        if (b.up) { dy -= b.h - 1; sy -= b.h - 1; }
    }
    b.dst = (int64_t)r[4] + (int64_t)dy * b.dpitch + dx * b.bypp;
    sa = (int64_t)r[0] + (int64_t)sy * b.spitch + sx * b.bypp;
    if (((b.rop >> 2) ^ b.rop) & 0x33) {        /* the source is in it */
        b.src = sa;
        if (s->k->sub != S300 && sa < b.dst) {  /* the chip knows the direction itself */
            b.up = b.left = true;
        }
    }
    b.x = dx; b.y = dy;
    gwx_blt(s, &b);
}

static uint64_t sis_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint32_t v = 0;

    if (bar == 2) {
        a += 0x380;
        return a >= 0x3b0 && a < 0x3e0 ? gwx_ports_read(s, a, size) : 0;
    }
    switch (a & ~3) {
    case 0x8240: v = 0xe0000000 | 4096; break;
    case 0x85cc: v = 0xff000000; break;
    default:
        if (a >= 0x8200 && a < 0x8240) {
            v = s->reg[(a - 0x8200) / 4];
        }
    }
    return v >> (a & 3) * 8;
}

static void sis_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    if (bar == 2) {
        a += 0x380;
        if (a >= 0x3b0 && a < 0x3e0) {
            gwx_ports_write(s, a, v, size);
        }
        return;
    }
    if (a >= 0x8200 && a < 0x8240) {
        int sh = (a & 3) * 8;
        uint32_t mask = size == 4 ? 0xffffffff : ((1u << size * 8) - 1) << sh;

        s->reg[(a - 0x8200) / 4] = (s->reg[(a - 0x8200) / 4] & ~mask) | ((uint32_t)v << sh & mask);
    } else if (a == 0x8240) {
        sis_fire(s);
    }
}

static bool sis_decode(GwxCard *s, GwxMode *m)
{
    static const int bpp[8] = { 8, 15, 16, 24, 32 };
    int r6 = s->sr[0x06], a = s->sr[0x0a], b = s->sr[0x0b], c1 = s->sr[0x2b], c2 = s->sr[0x2c];

    if (!(r6 & 2)) {
        return false;
    }
    m->bpp = bpp[r6 >> 2 & 7];
    if (!m->bpp) {
        return false;
    }
    m->w = ((CRX(1) | (b & 0x0c) << 6) + 1) * 8;
    m->htot = ((CRX(0) | (b & 3) << 8) + 5) * 8;
    m->h = (gwx_vdisp(s) | (a & 2) << 9) + 1;
    m->vtot = (gwx_vtotal(s) | (a & 1) << 10) + 2;
    m->pitch = (CRX(0x13) | (s->sr[0x0e] & 15) << 8) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | s->sr[0x0d] << 16 | (s->sr[0x37] & 1) << 24) * 4;
    m->khz = (uint64_t)14318 * ((c1 & 0x7f) + 1) * (c1 & 0x80 ? 2 : 1) / ((c2 & 31) + 1) /
             (((c2 >> 5 & 3) + 1) * (c2 & 0x80 ? 2 : 1));
    m->off = (s->vga.sr[1] & 0x20) || (s->sr[0x1f] & 0xc0) || !(CRX(0x17) & 0x80);
    m->dbl = CRX(9) & 0x80;
    return true;
}

static const GwxFamily sis = {
    .init = sis_init, .reset = sis_reset, .decode = sis_decode, .in = sis_in, .out = sis_out, .wrote = sis_wrote,
    .mread = sis_mread, .mwrite = sis_mwrite,
};

static const GwxKind kinds[] = {
    { "sis300", "SiS 300/305", 0x1039, 0x0300, 0, S300, 32, &sis },
    { "sis315h", "SiS 315H", 0x1039, 0x0310, 0, S315, 32, &sis },
    { "sis315", "SiS 315", 0x1039, 0x0315, 0, S315, 32, &sis },
    { "sis315pro", "SiS 315PRO", 0x1039, 0x0325, 0, S315, 32, &sis },
    { "sis330", "SiS 330 (Xabre)", 0x1039, 0x0330, 0, S330, 64, &sis },
    { "sis650", "SiS 650", 0x1039, 0x6325, 0, S650, 32, &sis },
    { "xgi_z7", "XGI Volari Z7", 0x18ca, 0x0020, 0, X20, 16, &sis },
    { "xgi_v3xt", "XGI Volari V3XT", 0x18ca, 0x0040, 0, X40, 64, &sis },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
