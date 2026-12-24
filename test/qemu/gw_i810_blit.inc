/*
 * QEMU Intel 810 instruction ring and blitter for the GPUWIN gw-i810
 * model (included by gw_i810.c).
 *
 * The ring (IRING: tail, head, start, control with the size in pages - 1
 * and the enable bit) is run when the tail is written. Instruction types
 * (bits 31:29): 0 parser, 2 blitter, 3 render. Parser: NOP, FLUSH,
 * FRONT_BUFFER (next dword: the display base). Blitter (opcode in bits
 * 28:22, dword count - 2 in bits 4:0, for MONO_SOURCE_COPY_IMMEDIATE in
 * bits 15:0: Intel 815 PRM 12.2.12): BR13 = solid pattern (31), x
 * decrement (30), bpp from the command (26) in bits 25:24 (8, 16, 24,
 * 32), ROP3 in 23:16, signed pitch in 15:0; BR14 = height in 31:16, width
 * in bytes in 15:0. With x decrement and a negative pitch the addresses
 * name the last byte of the first line drawn.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

static inline uint32_t gw_i_rop3(uint8_t rop, uint32_t p, uint32_t sv, uint32_t d)
{
    uint32_t r = 0;
    int i;

    switch (rop) {
    case 0xcc: return sv;
    case 0xf0: return p;
    case 0x5a: return p ^ d;
    case 0x66: return sv ^ d;
    }
    for (i = 0; i < 8; i++) {
        if (rop & (1 << i)) {
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? sv : ~sv) & ((i & 1) ? d : ~d);
        }
    }
    return r;
}

static int gw_i_bypp(GWI810State *s, uint32_t br13)
{
    uint32_t code = (br13 & (1u << 26)) ? (br13 >> 24) & 3 : (REG(s, 0x7000c) >> 4) & 3;

    return code + 1;
}

static inline uint32_t gw_i_px(const uint8_t *p, int bypp)
{
    return bypp == 1 ? p[0] : bypp == 2 ? lduw_le_p(p) : bypp == 3 ? (p[0] | p[1] << 8 | p[2] << 16) : ldl_le_p(p);
}

static inline void gw_i_px_put(uint8_t *p, int bypp, uint32_t v)
{
    switch (bypp) {
    case 1: p[0] = v; break;
    case 2: stw_le_p(p, v); break;
    case 3: p[0] = v; p[1] = v >> 8; p[2] = v >> 16; break;
    default: stl_le_p(p, v); break;
    }
}

/* one line: dst = ROP3(pattern colour, source pixels or colour, dst) */
static void gw_i_line(GWI810State *s, uint32_t daddr, uint32_t width, int bypp, uint8_t rop,
                      uint32_t pat, const uint8_t *src, uint32_t scol, bool use_src)
{
    uint8_t *d = g_malloc(width);
    uint32_t x;

    gw_g_rw(s, daddr, d, width, false);
    for (x = 0; x + bypp <= width; x += bypp) {
        uint32_t sv = use_src ? gw_i_px(src + x, bypp) : scol;

        gw_i_px_put(d + x, bypp, gw_i_rop3(rop, pat, sv, gw_i_px(d + x, bypp)));
    }
    gw_g_rw(s, daddr, d, width, true);
    g_free(d);
}

typedef struct {
    uint32_t start, size, head;
} GWIRing;

static uint32_t gw_i_ring_dw(GWI810State *s, GWIRing *r)
{
    uint8_t b[4];

    gw_g_rw(s, r->start + r->head, b, 4, false);
    r->head = (r->head + 4) % r->size;
    return ldl_le_p(b);
}

static void gw_i_blit(GWI810State *s, GWIRing *r, uint32_t dw0)
{
    uint32_t op = (dw0 >> 22) & 0x7f, n = (dw0 & (op == 0x61 ? 0xffff : 0x1f)) + 1, br13, br14, w, h, dst, y;
    int pitch, bypp;
    uint8_t rop;

    if (n < 3) {
        while (n--) {
            gw_i_ring_dw(s, r);
        }
        return;
    }
    br13 = gw_i_ring_dw(s, r);
    br14 = gw_i_ring_dw(s, r);
    dst = gw_i_ring_dw(s, r);
    n -= 3;
    pitch = (int16_t)(br13 & 0xffff);
    rop = (br13 >> 16) & 0xff;
    bypp = gw_i_bypp(s, br13);
    w = br14 & 0xffff;
    h = br14 >> 16;

    switch (op) {
    case 0x40: {                                /* COLOR_BLT: BR16 colour */
        uint32_t color = n ? gw_i_ring_dw(s, r) : 0;

        n = n ? n - 1 : 0;
        if (br13 & (1u << 30)) {
            dst -= w - 1;
        }
        for (y = 0; y < h; y++) {
            gw_i_line(s, dst + y * pitch, w, bypp, rop, color, NULL, color, false);
        }
        break;
    }
    case 0x43: {                                /* SOURCE_COPY_BLIT: BR11 pitch, BR12 source */
        int spitch = n ? (int16_t)(gw_i_ring_dw(s, r) & 0xffff) : pitch;
        uint32_t src = n > 1 ? gw_i_ring_dw(s, r) : 0;
        uint8_t *line = g_malloc(MAX(w, 1));

        n = n > 2 ? n - 2 : 0;
        if (br13 & (1u << 30)) {
            dst -= w - 1;
            src -= w - 1;
        }
        for (y = 0; y < h; y++) {
            gw_g_rw(s, src + y * spitch, line, w, false);
            gw_i_line(s, dst + y * pitch, w, bypp, rop, 0, line, 0, true);
        }
        g_free(line);
        break;
    }
    case 0x61: {                                /* MONO_SOURCE_COPY_IMMEDIATE */
        uint32_t bg = n ? gw_i_ring_dw(s, r) : 0, fg = n > 1 ? gw_i_ring_dw(s, r) : 0;
        uint32_t px = w / bypp, stride = (px + 15) / 16 * 2, total, i;
        uint8_t *bits, *line;

        n = n > 2 ? n - 2 : 0;
        total = n * 4;
        bits = g_malloc0(MAX(total, stride * h) + 4);
        for (i = 0; i < n; i++) {
            stl_le_p(bits + i * 4, gw_i_ring_dw(s, r));
        }
        n = 0;
        line = g_malloc(MAX(w, 1));
        for (y = 0; y < h; y++) {
            for (i = 0; i < px; i++) {
                bool on = bits[y * stride + i / 8] & (0x80 >> (i % 8));

                gw_i_px_put(line + i * bypp, bypp, on ? fg : bg);
            }
            gw_i_line(s, dst + y * pitch, px * bypp, bypp, rop, 0, line, 0, true);
        }
        g_free(line);
        g_free(bits);
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i810: blitter opcode %02x\n", op);
        break;
    }
    while (n--) {
        gw_i_ring_dw(s, r);
    }
}

static void gw_i_ring_run(GWI810State *s)
{
    GWIRing r;
    uint32_t ctl = REG(s, R_IRING + 12), tail = REG(s, R_IRING) & 0x001ffff8;
    int guard = 1 << 20;

    if (!(ctl & 1)) {
        return;
    }
    r.start = REG(s, R_IRING + 8) & (APER_SIZE - 1) & ~0xfffu;
    r.size = (ctl & 0x001ff000) + 0x1000;
    r.head = REG(s, R_IRING + 4) & 0x001ffffc;
    tail %= r.size;
    while (r.head != tail && guard--) {
        uint32_t dw0 = gw_i_ring_dw(&*s, &r);

        switch (dw0 >> 29) {
        case 0: {                               /* parser */
            uint32_t opc = (dw0 >> 23) & 0x3f;

            if (opc == 0x14) {                  /* FRONT_BUFFER */
                REG(s, R_DPLYBASE) = gw_i_ring_dw(s, &r);
            } else if (opc >= 0x20 && opc < 0x30) {
                uint32_t k = (dw0 & 0x3f) + 1;  /* STORE_DWORD: skip the payload */

                while (k--) {
                    gw_i_ring_dw(s, &r);
                }
            } else if (opc && opc != 0x04) {
                qemu_log_mask(LOG_UNIMP, "gw-i810: parser instruction %02x\n", opc);
            }
            break;
        }
        case 2:
            gw_i_blit(s, &r, dw0);
            break;
        default: {                              /* render: not drawn here */
            uint32_t k = (dw0 & 0xff) + 1;

            qemu_log_mask(LOG_UNIMP, "gw-i810: render instruction %08x\n", dw0);
            while (k--) {
                gw_i_ring_dw(s, &r);
            }
            break;
        }
        }
    }
    REG(s, R_IRING + 4) = (REG(s, R_IRING + 4) & ~0x001ffffcu) | r.head;
}
