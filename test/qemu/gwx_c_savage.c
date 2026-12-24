/*
 * gwx-card: S3 Savage3D, Savage/MX and /IX, Savage4, ProSavage, Twister,
 * SuperSavage and Savage2000, from Linux savagefb: the registers of the mode,
 * the BCI command stream (fills, copies, single-colour pictures, clip), the
 * status registers, DDC and the pointer of the S3 chips.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

enum { S3D, SMX, S4, PRO, TWI, PDDR, SUPER, S2K };
enum { V_GBD1, V_GBD2, V_CL, V_CT, V_CR, V_CB, V_LINE, V_DATA };

#define REGS (512 * KiB / 4)

static void sav_init(GwxCard *s)
{
    s->regs = REGS;
    s->reg = g_new0(uint32_t, REGS);
    if (s->k->sub <= SMX) {
        gwx_bar_both(s, 0, 128 * MiB, 16 * MiB, 512 * KiB);
    } else {
        gwx_bar_mmio(s, 0, 512 * KiB);
        gwx_bar_ram(s, 1, 128 * MiB, true);
    }
}

static int code_of(const uint8_t *t, int n, int mb)
{
    int i;

    for (i = 0; i < n; i++) {
        if (t[i] == mb) {
            return i;
        }
    }
    return 0;
}

static void sav_reset(GwxCard *s)
{
    static const uint8_t r3d[] = { 8, 4, 4, 2 }, r4[] = { 2, 4, 8, 12, 16, 32, 64, 32 }, rmx[] = { 2, 8, 4, 16, 8, 16, 4, 16 };
    static const uint8_t rnb[] = { 0, 2, 4, 8, 16, 32, 2, 2 };
    int mb = s->vga.vram_size_mb;

    switch (s->k->sub) {
    case S3D: CRX(0x36) = code_of(r3d, 4, mb) << 6; break;
    case S4: case S2K: CRX(0x36) = code_of(r4, 8, mb) << 5; break;
    case SMX: case SUPER: CRX(0x36) = code_of(rmx, 8, mb) << 1; break;
    default: CRX(0x36) = code_of(rnb, 8, mb) << 5; break;
    }
    CRX(0x2d) = s->k->device >> 8;
    CRX(0x2e) = s->k->device;
    s->sr[0x10] = 0x42; s->sr[0x11] = 0x3b;     /* MCLK */
    s->v[V_CR] = s->v[V_CB] = 0xfff;
}

/* ---- the command stream ----------------------------------------------------- */

static int need(const uint32_t *q)
{
    uint32_t c = q[0];
    int n = 1;

    if ((c >> 24 & 0xfe) == 0x96) {
        return 1 + (c >> 16 & 0xff);
    }
    if ((c & 0x6000) == 0x6000) {
        n += 2;
    } else if (c & 0x4000) {
        n += 1;
    }
    if ((c & 0xf8000000) == 0x48000000) {
        if (c & 0x8000) {
            n += (c & 0xe0) == 0x60 ? 2 : 1;
        }
        n += (c & 0xe0) == 0x20 ? 3 : 2;        /* source, place, size */
    }
    return n;
}

static void sav_run(GwxCard *s)
{
    uint32_t *q = s->q, c = q[0];
    int n = 1, bpp;
    GwxBlt b = { .src = -1 };

    if ((c >> 24 & 0xfe) == 0x96) {
        unsigned i, r = c & 0xff;

        for (i = 0; i < (c >> 16 & 0xff); i++, r++) {
            if (r == 0xe0 || r == 0xe1) {
                s->v[r - 0xe0] = q[1 + i];
            }
        }
        return;
    }
    if ((c & 0x6000) == 0x6000) {
        s->v[V_CL] = q[n] & 0xfff; s->v[V_CT] = q[n] >> 16 & 0xfff;
        s->v[V_CR] = q[n + 1] & 0xfff; s->v[V_CB] = q[n + 1] >> 16 & 0xfff;
        n += 2;
    } else if (c & 0x4000) {
        s->v[V_CL] = q[n] & 0xfff; s->v[V_CR] = q[n] >> 16 & 0xfff;
        n++;
    }
    if ((c & 0xf8000000) != 0x48000000) {
        if ((c & 0xf8000000) != 0x40000000) {
            GWXERR("savage: command %08x\n", c);
        }
        return;
    }
    if (!(CRX(0x40) & 1) || !(s->reg[0x48c18 / 4] & (s->k->sub == S2K ? 0x80000 : 8))) {
        GWXERR("savage: a drawing with the engine off (CR40 %02x, 48C18 %08x)\n", CRX(0x40), s->reg[0x48c18 / 4]);
    }
    if (c & 0x8000) {
        b.fg = q[n++];
        if ((c & 0xe0) == 0x60) {
            b.bg = q[n++];
        }
    }
    bpp = s->v[V_GBD2] >> 16 & 0xff;
    b.bypp = bpp / 8;
    b.dpitch = b.spitch = (s->v[V_GBD2] & 0xfff0) * b.bypp;       /* bits 0 to 3 are flags */
    b.rop = c >> 16;
    b.left = !(c & 0x01000000);
    b.up = !(c & 0x02000000);
    if ((c & 0xe0) == 0x20) {
        int sx = q[n] & 0xfff, sy = q[n] >> 16 & 0xfff;

        n++;
        b.src = s->v[V_GBD1] + (int64_t)sy * b.spitch + sx * b.bypp;
    }
    b.x = q[n] & 0xfff; b.y = q[n] >> 16 & 0xfff;
    b.w = q[n + 1] & 0xfff; b.h = q[n + 1] >> 16 & 0xfff;
    b.dst = s->v[V_GBD1] + (int64_t)b.y * b.dpitch + b.x * b.bypp;
    if (b.left) {
        b.x -= b.w - 1; b.dst -= (b.w - 1) * b.bypp; b.src -= b.src >= 0 ? (b.w - 1) * b.bypp : 0;
    }
    if (b.up) {
        b.y -= b.h - 1; b.dst -= (int64_t)(b.h - 1) * b.dpitch; b.src -= b.src >= 0 ? (int64_t)(b.h - 1) * b.spitch : 0;
    }
    b.cx0 = s->v[V_CL]; b.cx1 = s->v[V_CR]; b.cy0 = s->v[V_CT]; b.cy1 = s->v[V_CB];
    if (!b.bypp || !b.dpitch) {
        GWXERR("savage: a drawing without a frame buffer description\n");
        return;
    }
    if ((c & 0xe0) == 0x60) {
        if (!s->priv) {
            s->priv = g_new0(GwxBlt, 1);
        }
        *(GwxBlt *)s->priv = b;
        s->v[V_LINE] = 0;
        s->v[V_DATA] = b.h * ((b.w + 31) / 32);
        return;
    }
    gwx_blt(s, &b);
}

static void sav_bci(GwxCard *s, uint32_t v)
{
    if (s->v[V_DATA]) {                         /* a picture's bits */
        GwxBlt *b = s->priv;

        s->q[s->qn++] = cpu_to_le32(v);
        if (s->qn * 32 >= b->w || s->qn == ARRAY_SIZE(s->q)) {
            gwx_mono_line(s, b, s->v[V_LINE]++, (uint8_t *)s->q, false);
            s->qn = 0;
        }
        s->v[V_DATA]--;
        return;
    }
    if (s->qn == ARRAY_SIZE(s->q)) {
        s->qn = 0;
    }
    s->q[s->qn++] = v;
    if (s->qn >= need(s->q)) {
        s->qn = 0;
        sav_run(s);
    }
}

/* ---- registers ------------------------------------------------------------------ */

static void ddc_reg(GwxCard *s, uint8_t v, bool on)
{
    gwx_ddc(s, !on || (v & 1), !on || (v & 2));
}

static void sav_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set == 'C') {
        if (i == 0x36 || i == 0x2d || i == 0x2e) {
            CRX(i) = old;
        } else if (i == 0xa0 || i == 0xb1) {
            ddc_reg(s, CRX(i), CRX(i) & 0x10);
        }
    }
}

static bool sav_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    uint8_t i = s->vga.cr_index;

    if (port == 0x3d5 && (i == 0xa0 || i == 0xb1)) {
        *v = (CRX(i) & ~0x0c) | (s->scl ? 4 : 0) | (s->sda ? 8 : 0);
        return true;
    }
    return false;
}

static uint64_t sav_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    uint32_t v;

    if (a >= 0x83b0 && a < 0x83e0) {
        return gwx_ports_read(s, a - 0x8000, size);
    }
    switch (a & ~3) {
    case 0x48c00: v = 0x00080000; break;
    case 0x48c60: v = s->k->sub == S2K ? 0 : 0x00a00000; break;
    case 0xff20: v = (s->reg[a >> 2] & ~0x18) | (s->scl ? 8 : 0) | (s->sda ? 0x10 : 0); break;
    default: v = s->reg[(a >> 2) & (REGS - 1)];
    }
    v >>= (a & 3) * 8;
    return size == 4 ? v : v & ((1u << size * 8) - 1);
}

static void sav_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t val, unsigned size)
{
    uint32_t *r = &s->reg[(a >> 2) & (REGS - 1)], mask = size == 4 ? ~0u : (1u << size * 8) - 1;

    if (a >= 0x83b0 && a < 0x83e0) {
        gwx_ports_write(s, a - 0x8000, val, size);
        return;
    }
    if (a >= 0x10000 && a < 0x30000) {
        if (size != 4) {
            GWXERR("savage: %d bytes to the command stream\n", size);
            return;
        }
        sav_bci(s, val);
        return;
    }
    *r = (*r & ~(mask << (a & 3) * 8)) | ((uint32_t)val & mask) << (a & 3) * 8;
    if ((a & ~3) == 0xff20) {
        ddc_reg(s, *r, *r & 0x20);
    } else if ((a & ~3) == 0x48c18) {
        s->qn = 0; s->v[V_DATA] = 0;
    }
}

/* ---- mode and pointer --------------------------------------------------------------- */

static bool sav_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[16] = { 8, 8, 15, 15, 16, 16, 0, 24, 0, 0, 0, 0, 0, 32, 0, 0 };
    int M, N, R, hd;

    if (!(CRX(0x3a) & 0x10) || !(CRX(0x31) & 8) || !(CRX(0x66) & 1)) {
        return false;
    }
    m->bpp = fmt[CRX(0x67) >> 4];
    if (!m->bpp) {
        return false;
    }
    hd = (CRX(1) | (CRX(0x5d) & 2) << 7) + 1;
    m->htot = ((CRX(0) | (CRX(0x5d) & 1) << 8) + 5) * 8;
    m->w = hd * 8;
    if (s->k->sub == S3D && m->bpp == 16) {     /* counted twice there, as savagefb has it */
        m->w /= 2;
        m->htot /= 2;
    }
    m->h = (gwx_vdisp(s) | (CRX(0x5e) & 2) << 9) + 1;
    m->vtot = (gwx_vtotal(s) | (CRX(0x5e) & 1) << 10) + 2;
    m->pitch = CRX(0x90) & 0x80 ? (CRX(0x91) | (CRX(0x90) & 7) << 8) * 8 : (CRX(0x13) | (CRX(0x51) & 0x30) << 4) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | (CRX(0x69) & 0x7f) << 16) * 4;
    M = s->sr[0x13] | (s->sr[0x29] & 8) << 5;
    N = (s->sr[0x12] & 0x3f) | (s->sr[0x29] & 0x10) << 2;
    R = s->sr[0x12] >> 6 | (s->sr[0x29] & 4);
    m->khz = (uint64_t)14318 * (M + 2) / (N + 2) >> R;
    m->off = (s->vga.sr[1] & 0x20) || (s->sr[0x0d] & 0x50);
    m->dac8 = s->sr[0x1b] & 0x10;
    return true;
}

/* 64 x 64: every line four times 16 bits of AND, 16 of XOR */
static void sav_cursor(GwxCard *s, const GwxMode *m, uint32_t *line, int y)
{
    int px = (int16_t)((CRX(0x46) & 7) << 8 | CRX(0x47)), py = (CRX(0x48) & 7) << 8 | CRX(0x49);
    int ox = CRX(0x4e) & 63, oy = CRX(0x4f) & 63, row = y - py + oy, x;
    uint32_t a = ((CRX(0x4c) << 8 | CRX(0x4d)) & 0xffff) * 1024;
    const uint8_t *p;

    if (!(CRX(0x45) & 1) || row < oy || row >= 64 || a + 1024 > s->vga.vram_size) {
        return;
    }
    p = s->vga.vram_ptr + a + row * 16;
    for (x = ox; x < 64; x++) {
        const uint8_t *g = p + (x >> 4) * 4 + (x >> 3 & 1);

        gwx_curpix(line, m, px + x - ox, g[0] & (0x80 >> (x & 7)), g[2] & (0x80 >> (x & 7)), 0, 0xffffff);
    }
}

static const GwxFamily savage = {
    .init = sav_init, .reset = sav_reset, .decode = sav_decode, .cursor = sav_cursor, .in = sav_in, .wrote = sav_wrote,
    .mread = sav_mread, .mwrite = sav_mwrite,
};

static const GwxKind kinds[] = {
    { "savage3d", "S3 Savage3D", 0x5333, 0x8a20, 0, S3D, 8, &savage },
    { "savage3dmv", "S3 Savage3D/MV", 0x5333, 0x8a21, 0, S3D, 8, &savage },
    { "savage4", "S3 Savage4", 0x5333, 0x8a22, 2, S4, 16, &savage },
    { "savagemx", "S3 Savage/MX", 0x5333, 0x8c11, 0, SMX, 8, &savage },
    { "savageix", "S3 Savage/IX", 0x5333, 0x8c13, 0, SMX, 8, &savage },
    { "savage2000", "S3 Savage2000", 0x5333, 0x9102, 0, S2K, 32, &savage },
    { "prosavage", "S3 ProSavage PM133", 0x5333, 0x8a25, 0, PRO, 16, &savage },
    { "twister", "S3 Twister K", 0x5333, 0x8d02, 0, TWI, 16, &savage },
    { "prosavageddr", "S3 ProSavage DDR", 0x5333, 0x8d03, 0, PDDR, 16, &savage },
    { "supersavage", "S3 SuperSavage IX/C SDR", 0x5333, 0x8c2e, 0, SUPER, 16, &savage },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
