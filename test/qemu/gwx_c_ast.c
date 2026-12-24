/*
 * gwx-card: ASPEED AST2000 to AST2600, the graphics of servers' BMCs, from
 * Linux ast: the VGA with its extended CRTC registers behind a password, in
 * I/O and in memory, the pointer of 64 x 64 ARGB4444, DDC. The bridge to the
 * BMC's own bus is closed, as a BMC may leave it: ast then uses its defaults.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "gwx_cards.h"

static void ast_init(GwxCard *s)
{
    gwx_bar_ram(s, 0, 64 * MiB, false);
    gwx_bar_mmio(s, 1, 128 * KiB);
    gwx_bar_io(s, 2, 128);
}

static void ast_reset(GwxCard *s)
{
    CRX(0xaa) = s->vga.vram_size_mb == 64 ? 3 : s->vga.vram_size_mb == 32 ? 2 : s->vga.vram_size_mb == 16 ? 1 : 0;
    CRX(0xd0) = 0x80;
    CRX(0xd1) = 0x11;                   /* bridge closed, no transmitter, 1920x1200 allowed */
}

static bool ast_out(GwxCard *s, uint32_t port, uint8_t v)
{
    uint8_t i = s->vga.cr_index;

    if (port == 0x3d5 && i > 0x80 && CRX(0x80) != 0xa8) {
        GWXERR("ast: CR%02X written while locked\n", i);
        return true;
    }
    return false;
}

static void ast_wrote(GwxCard *s, char set, uint8_t i, uint8_t old)
{
    if (set != 'C') {
        return;
    }
    switch (i) {
    case 0xa1: s->nolegacy = CRX(i) & 2; break;
    case 0xaa: case 0xd0: case 0xd1: CRX(i) = old; break;
    case 0xb7: gwx_ddc(s, !(CRX(i) & 1), !(CRX(i) & 4)); break;
    }
}

static bool ast_in(GwxCard *s, uint32_t port, uint8_t *v)
{
    if (port == 0x3d5 && s->vga.cr_index == 0xb7) {
        *v = (CRX(0xb7) & ~0x30) | (s->scl ? 0x10 : 0) | (s->sda ? 0x20 : 0);
        return true;
    }
    return false;
}

static uint64_t ast_mread(GwxCard *s, int bar, hwaddr a, unsigned size)
{
    if (bar == 2) {
        a += 0x380;
    }
    return a >= 0x3b0 && a < 0x3e0 ? gwx_ports_read(s, a, size) : 0;
}

static void ast_mwrite(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size)
{
    if (bar == 2) {
        a += 0x380;
    }
    if (a >= 0x3b0 && a < 0x3e0) {
        gwx_ports_write(s, a, v, size);
    }
}

/* 24 MHz and dividers; the clocks of the wide modes are known by name alone */
static uint32_t ast_clock(GwxCard *s)
{
    static const uint8_t od[4] = { 2, 4, 4, 8 };
    static const struct { uint32_t p, khz; } wide[] = {
        { 0x4d4c80, 154000 }, { 0x686f80, 83500 }, { 0x284980, 106500 }, { 0x374980, 146250 }, { 0x1f4580, 148500 },
        { 0x476c80, 71000 }, { 0x256580, 88750 }, { 0x775880, 119000 }, { 0x580142, 119000 }, { 0x326780, 85500 },
        { 0x6a6d80, 97750 }, { 0x3b2c81, 118250 }, { 0x442043, 118250 },
    };
    int a = CRX(0xc0), b = CRX(0xc1), c = (CRX(0xbb) & 0xc0) | (CRX(0xbb) >> 4 & 3), i;

    if (c & 0xc0) {
        for (i = 0; i < (int)ARRAY_SIZE(wide); i++) {
            if (wide[i].p == (uint32_t)(a << 16 | b << 8 | c)) {
                return wide[i].khz;
            }
        }
        GWXERR("ast: clock %02x %02x %02x is not known\n", a, b, c);
        return 0;
    }
    return 24000ull * ((a | (b & 0x80) << 1) + 2) / ((b & 31) + 2) / od[b >> 5 & 3] / ((c & 3) + 1);
}

static bool ast_decode(GwxCard *s, GwxMode *m)
{
    static const int fmt[9] = { 0, 8, 15, 0, 16, 0, 0, 0, 32 };
    int f = CRX(0xa3) & 15;

    m->bpp = f < 9 ? fmt[f] : 0;
    if (!m->bpp || !(CRX(0xa0) & 0x10)) {
        return false;
    }
    m->w = ((CRX(1) | (CRX(0xac) & 4) << 6) + 1) * 8;
    m->htot = ((CRX(0) | (CRX(0xac) & 1) << 8) + 5) * 8;
    m->h = (gwx_vdisp(s) | (CRX(0xae) & 2) << 9) + 1;
    m->vtot = (gwx_vtotal(s) | (CRX(0xae) & 1) << 10) + 2;
    m->pitch = (CRX(0x13) | (CRX(0xb0) & 0x3f) << 8) * 8;
    m->start = (CRX(0x0d) | CRX(0x0c) << 8 | CRX(0xaf) << 16) * 4;
    m->khz = ast_clock(s);
    m->off = (s->vga.sr[1] & 0x20) || !(CRX(0x17) & 0x80) || (CRX(0xb6) & 3);
    m->lut = CRX(0xa8) & 2;
    m->dac8 = true;
    return true;
}

static void ast_cursor(GwxCard *s, const GwxMode *m, uint32_t *line, int y)
{
    uint32_t a = (CRX(0xc8) | CRX(0xc9) << 8 | CRX(0xca) << 16) * 8;
    int px = CRX(0xc4) | (CRX(0xc5) & 15) << 8, py = CRX(0xc6) | (CRX(0xc7) & 7) << 8;
    int row = y - py + CRX(0xc3), x, k;

    if ((CRX(0xcb) & 3) != 3 || y < py || row > 63 || a + 8192 > s->vga.vram_size) {
        return;
    }
    for (x = CRX(0xc2); x < 64; x++) {
        uint32_t p = lduw_le_p(s->vga.vram_ptr + a + row * 128 + x * 2), al = (p >> 12) * 17, c = 0;
        int at = px + x - CRX(0xc2);

        if (at < 0 || at >= m->w) {
            continue;
        }
        for (k = 0; k < 3; k++) {
            uint32_t src = (p >> k * 4 & 15) * 17, d = line[at] >> k * 8 & 0xff;

            c |= ((src * al + d * (255 - al)) / 255) << k * 8;
        }
        line[at] = 0xff000000 | c;
    }
}

static const GwxFamily ast = {
    .init = ast_init, .reset = ast_reset, .decode = ast_decode, .cursor = ast_cursor, .in = ast_in, .out = ast_out,
    .wrote = ast_wrote, .mread = ast_mread, .mwrite = ast_mwrite,
};

static const GwxKind kinds[] = {
    { "ast2000", "ASPEED AST2000", 0x1a03, 0x2000, 0x00, 0, 8, &ast },
    { "ast2100", "ASPEED AST2100", 0x1a03, 0x2000, 0x10, 0, 8, &ast },
    { "ast2300", "ASPEED AST2300", 0x1a03, 0x2000, 0x21, 0, 16, &ast },
    { "ast2400", "ASPEED AST2400", 0x1a03, 0x2000, 0x30, 0, 16, &ast },
    { "ast2500", "ASPEED AST2500", 0x1a03, 0x2000, 0x41, 0, 16, &ast },
    { "ast2600", "ASPEED AST2600", 0x1a03, 0x2000, 0x52, 0, 32, &ast },
};

static void __attribute__((constructor)) reg(void) { gwx_kinds(kinds, ARRAY_SIZE(kinds)); }
