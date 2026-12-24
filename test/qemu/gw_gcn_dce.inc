/*
 * gw-gcn: the display engine (DCE 11.2) as Linux's DC drives it: six
 * CRTCs whose counters run from the programmed timing and the pixel
 * clock, the graphics surfaces (DCP) scanned out to the console, the
 * hardware cursor, the 256-entry LUT, hot-plug sense on HPD1 and the DDC1
 * pins (software I2C) to the monitor's EDID.
 *
 * Included by gw_gcn.c.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#define DCE_PIPES               6
#define DCE_BLOCK               0x80            /* registers a CRTC or DCP block spans */

/* the blocks of the six pipes (dce_11_2_d.h): CRTC0_CRTC_H_TOTAL..,
 * DCP0_GRPH_ENABLE.. */
static const uint16_t gw_gcn_crtc_base[DCE_PIPES] = { 0x1b80, 0x1d80, 0x1f80, 0x4180, 0x4380, 0x4580 };
static const uint16_t gw_gcn_dcp_base[DCE_PIPES] = { 0x1a00, 0x1c00, 0x1e00, 0x4000, 0x4200, 0x4400 };

/* the pipe and offset of a register in a CRTC (or DCP) block; -1: none */
static int gw_gcn_dce_block(const uint16_t *base, uint32_t r, int *o)
{
    int c;

    for (c = 0; c < DCE_PIPES; c++) {
        if (r >= base[c] && r < base[c] + DCE_BLOCK) {
            *o = r - base[c];
            return c;
        }
    }
    return -1;
}

/* offsets in a CRTC block */
#define CRTC_H_TOTAL            0x00
#define CRTC_H_BLANK_START_END  0x01
#define CRTC_V_TOTAL            0x07
#define CRTC_V_BLANK_START_END  0x0d
#define CRTC_CONTROL            0x1c
#define CRTC_BLANK_CONTROL      0x1d
#define CRTC_STATUS             0x23
#define CRTC_STATUS_POSITION    0x24
#define CRTC_STATUS_FRAME_COUNT 0x26
#define CRTC_INTERRUPT_CONTROL  0x34
#define CRTC_V_UPDATE_INT_STATUS 0x44
#define CRTC_VERTICAL_INTERRUPT0_CONTROL 0x4f

/* offsets in a DCP block */
#define GRPH_ENABLE             0x00
#define GRPH_CONTROL            0x01
#define GRPH_SWAP_CNTL          0x03
#define GRPH_PRIMARY_SURFACE_ADDRESS 0x04
#define GRPH_PITCH              0x06
#define GRPH_PRIMARY_SURFACE_ADDRESS_HIGH 0x07
#define GRPH_X_START            0x0b
#define GRPH_Y_START            0x0c
#define GRPH_UPDATE             0x11
#define GRPH_INTERRUPT_STATUS   0x16
#define GRPH_INTERRUPT_CONTROL  0x17

#define SRC_D1_V_UPDATE         7               /* + 2 * pipe */
#define SRC_D1_GRPH_PFLIP       8               /* + 2 * pipe */
#define SRC_D1_VERTICAL_INT0    19              /* + pipe */
#define CUR_CONTROL             0x66
#define CUR_SURFACE_ADDRESS     0x67
#define CUR_SIZE                0x68
#define CUR_SURFACE_ADDRESS_HIGH 0x69
#define CUR_POSITION            0x6a
#define CUR_HOT_SPOT            0x6b
#define DC_LUT_RW_INDEX         0x79
#define DC_LUT_SEQ_COLOR        0x7a
#define DC_LUT_CONTROL          0x80

#define mmDC_GPIO_DDC1_MASK     0x4868
#define mmDC_GPIO_DDC1_A        0x4869
#define mmDC_GPIO_DDC1_EN       0x486a
#define mmDC_GPIO_DDC1_Y        0x486b
#define mmDC_GPIO_HPD_Y         0x488f
#define mmHPD0_DC_HPD_INT_STATUS 0x1898

#define CREG(s, c, o)           ((s)->regs[gw_gcn_crtc_base[c] + (o)])
#define DREG(s, c, o)           ((s)->regs[gw_gcn_dcp_base[c] + (o)])

static bool gw_gcn_crtc_on(GWGcnState *s, int c)
{
    return CREG(s, c, CRTC_CONTROL) & 1;
}

static int gw_gcn_htotal(GWGcnState *s, int c)
{
    return (CREG(s, c, CRTC_H_TOTAL) & 0x3fff) + 1;
}

static int gw_gcn_vtotal(GWGcnState *s, int c)
{
    return (CREG(s, c, CRTC_V_TOTAL) & 0x3fff) + 1;
}

static int64_t gw_gcn_frame_ns(GWGcnState *s, int c)
{
    int ht = gw_gcn_htotal(s, c), vt = gw_gcn_vtotal(s, c);
    uint32_t pclk = s->pclk[c];                 /* 10 kHz */

    if (gw_gcn_crtc_on(s, c) && pclk && ht > 8 && vt > 1) {
        int64_t ns = (int64_t)ht * vt * 100000 / pclk;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

/* where the CRTC's counters are now: line, pixel, frames since start */
static int gw_gcn_crtc_pos(GWGcnState *s, int c, int *h, uint32_t *frames)
{
    int vt = gw_gcn_vtotal(s, c), ht = gw_gcn_htotal(s, c);
    int64_t fr = gw_gcn_frame_ns(s, c), t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->crtc_start[c], into;

    if (vt < 2 || ht < 2) {
        vt = 525;
        ht = 800;
    }
    if (t < 0) {
        t = 0;
    }
    into = t % fr;
    if (frames) {
        *frames = (uint32_t)(t / fr);
    }
    if (h) {
        *h = (int)((into * vt % fr) * ht / fr);
    }
    return (int)(into * vt / fr);
}

/* a read in the CRTC blocks; true if it is one with live state */
static bool gw_gcn_dce_read(GWGcnState *s, uint32_t r, uint32_t *v)
{
    int c, o, line, hpos;
    uint32_t fr, vb;

    if (r == mmDC_GPIO_DDC1_Y) {                /* the lines as the monitor and we drive them */
        *v = (s->ddc_scl ? 1 : 0) | (s->ddc_sda_in ? 0x100 : 0);
        return true;
    }
    if (r == 0x1601) {                          /* DMCU_STATUS: no DMCU firmware, held in reset */
        *v = s->regs[r] | 1;
        return true;
    }
    if (r >= 0x321 && r <= 0x326) {             /* PIPEn_DMIF_BUFFER_CONTROL: allocation done */
        *v = s->regs[r] | 0x10;
        return true;
    }
    if (r == mmDC_GPIO_HPD_Y) {
        *v = s->regs[r] | 1;                    /* HPD1: a monitor is connected */
        return true;
    }
    if (r == mmHPD0_DC_HPD_INT_STATUS) {
        *v = s->regs[r] | 0x12;                 /* DC_HPD_SENSE, DC_HPD_SENSE_DELAYED */
        return true;
    }
    c = gw_gcn_dce_block(gw_gcn_crtc_base, r, &o);
    if (c < 0) {
        return false;
    }
    switch (o) {
    case CRTC_CONTROL:                          /* CURRENT_MASTER_EN_STATE follows MASTER_EN */
        *v = (s->regs[r] & ~0x10000u) | ((s->regs[r] & 1) << 16);
        return true;
    case CRTC_BLANK_CONTROL:                    /* CURRENT_BLANK_STATE follows BLANK_DATA_EN */
        *v = (s->regs[r] & ~1u) | ((s->regs[r] >> 8) & 1);
        return true;
    case CRTC_STATUS:
        line = gw_gcn_crtc_pos(s, c, &hpos, NULL);
        vb = CREG(s, c, CRTC_V_BLANK_START_END);
        *v = (line >= (int)(vb & 0x3fff) || line < (int)((vb >> 16) & 0x3fff)) ? 1 : 2;
        return true;
    case CRTC_STATUS_POSITION:
        line = gw_gcn_crtc_pos(s, c, &hpos, NULL);
        *v = (line & 0x3fff) | (uint32_t)(hpos & 0x3fff) << 16;
        return true;
    case CRTC_STATUS_FRAME_COUNT:
        gw_gcn_crtc_pos(s, c, NULL, &fr);
        *v = fr & 0xffffff;
        return true;
    }
    return false;
}

/* a write in the display blocks; true if taken */
static bool gw_gcn_dce_write(GWGcnState *s, uint32_t r, uint32_t v)
{
    int c, o;

    if (r == mmDC_GPIO_DDC1_EN || r == mmDC_GPIO_DDC1_MASK || r == mmDC_GPIO_DDC1_A) {
        s->regs[r] = v;
        /* open drain: a pin is low while its EN bit is set (A is ground) */
        s->ddc_scl = !(s->regs[mmDC_GPIO_DDC1_EN] & 1);
        bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, s->ddc_scl);
        s->ddc_sda_in = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, !(s->regs[mmDC_GPIO_DDC1_EN] & 0x100));
        return true;
    }
    c = gw_gcn_dce_block(gw_gcn_crtc_base, r, &o);
    if (c >= 0 && o == CRTC_V_UPDATE_INT_STATUS) {
        s->regs[r] = (v & 0x100) ? (s->regs[r] & ~1u) : s->regs[r];   /* V_UPDATE_INT_CLEAR */
        return true;
    }
    if (c >= 0 && o == CRTC_VERTICAL_INTERRUPT0_CONTROL) {
        /* bit 16 clears the status (bit 12), the rest is kept */
        s->regs[r] = (v & ~0x11000u) | ((v & 0x10000) ? 0 : (s->regs[r] & 0x1000));
        return true;
    }
    if (c >= 0 && o == CRTC_CONTROL) {
        if ((v & 1) && !(s->regs[r] & 1)) {
            s->crtc_start[c] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);   /* the counters start */
        }
        s->regs[r] = v;
        return true;
    }
    c = gw_gcn_dce_block(gw_gcn_dcp_base, r, &o);
    if (c >= 0) {
        if (o == GRPH_PRIMARY_SURFACE_ADDRESS) {        /* a flip: done at the next vertical update */
            s->regs[r] = v;
            s->flip_pending |= 1u << c;
            return true;
        }
        if (o == GRPH_INTERRUPT_STATUS) {       /* PFLIP_INT_CLEAR (bit 8) */
            s->regs[r] = (v & 0x100) ? (s->regs[r] & ~1u) : s->regs[r];
            return true;
        }
        if (o == GRPH_UPDATE) {                 /* updates are taken at once */
            s->regs[r] = v & ~0x5u;
            return true;
        }
        if (o == DC_LUT_RW_INDEX) {
            s->regs[r] = v;
            s->lut_pos[c] = (v & 0xff) * 3;
            return true;
        }
        if (o == DC_LUT_SEQ_COLOR) {            /* R, G, B in turn, to 8 bits */
            uint32_t p = s->lut_pos[c] % (256 * 3);
            /* DC_LUT_CONTROL data format 3 (DC's LUT-256): 16 bits,
             * the top 12 used; the others as the BIOS leaves them */
            uint32_t fmt = (DREG(s, c, DC_LUT_CONTROL) >> 22) & 3;

            s->lut[c][p] = fmt == 3 ? (v & 0xffff) >> 8 :
                           (v & 0xffff) > 0xfff ? (v & 0xffff) >> 8 : (v & 0xfff) >> 4;
            s->lut_pos[c] = p + 1;
            s->regs[r] = v;
            return true;
        }
    }
    return false;
}

/* the pipe scanned out to the console: the first running CRTC with a
 * surface; -1 for none (the VGA core then) */
static int gw_gcn_scanout_pipe(GWGcnState *s)
{
    int c;

    for (c = 0; c < DCE_PIPES; c++) {
        if (gw_gcn_crtc_on(s, c) && (DREG(s, c, GRPH_ENABLE) & 1)) {
            return c;
        }
    }
    return -1;
}

static uint64_t gw_gcn_vram_off(GWGcnState *s, uint64_t mc)
{
    return mc - ((uint64_t)(s->regs[mmMC_VM_FB_LOCATION] & 0xffff) << 24);
}

static void gw_gcn_cursor_line(GWGcnState *s, int c, uint32_t *line, int y, int w)
{
    uint32_t ctl = DREG(s, c, CUR_CONTROL), sz = DREG(s, c, CUR_SIZE);
    uint32_t pos = DREG(s, c, CUR_POSITION), hs = DREG(s, c, CUR_HOT_SPOT);
    int cw = ((sz >> 16) & 0x7f) + 1, chh = (sz & 0x7f) + 1;
    int cx = (int)((pos >> 16) & 0x3fff) - (int)((hs >> 16) & 0x7f);
    int cy = (int)(pos & 0x3fff) - (int)(hs & 0x7f);
    int mode = (ctl >> 8) & 3, x, row = y - cy;
    uint64_t addr;

    if (s->trace && row == 7) {
        static uint64_t lastk;
        uint64_t a7 = gw_gcn_vram_off(s, ((uint64_t)DREG(s, c, CUR_SURFACE_ADDRESS_HIGH) << 32) |
                                      DREG(s, c, CUR_SURFACE_ADDRESS)) + 7 * 256 + 28;
        uint32_t p7 = a7 + 4 <= s->vga.vram_size ? ldl_le_p(s->vga.vram_ptr + a7) : 0xdead;
        uint64_t k = ((uint64_t)ctl << 32) ^ pos ^ ((uint64_t)DREG(s, c, CUR_SURFACE_ADDRESS) << 8) ^
                     ((uint64_t)p7 << 20);

        if (k != lastk) {
            lastk = k;
            fprintf(stderr, "gw-gcn: cursor ctl %x pos %x size %x hot %x px7 %08x addr %x:%08x\n", ctl, pos, sz, hs, p7,
                    DREG(s, c, CUR_SURFACE_ADDRESS_HIGH), DREG(s, c, CUR_SURFACE_ADDRESS));
        }
    }
    if (!(ctl & 1) || row < 0 || row >= chh || mode < 2) {
        return;
    }
    addr = gw_gcn_vram_off(s, ((uint64_t)DREG(s, c, CUR_SURFACE_ADDRESS_HIGH) << 32) |
                              DREG(s, c, CUR_SURFACE_ADDRESS)) + (uint64_t)row * 64 * 4;   /* pitch 64 */
    if (addr + cw * 4 > s->vga.vram_size) {
        return;
    }
    for (x = 0; x < cw; x++) {
        int px = cx + x;
        uint32_t p = ldl_le_p(s->vga.vram_ptr + addr + x * 4), a = p >> 24, d, r, g, b;

        if (px < 0 || px >= w || !a) {
            continue;
        }
        d = line[px];
        if (mode == 2) {                        /* premultiplied */
            r = ((p >> 16) & 0xff) + (((d >> 16) & 0xff) * (255 - a)) / 255;
            g = ((p >> 8) & 0xff) + (((d >> 8) & 0xff) * (255 - a)) / 255;
            b = (p & 0xff) + ((d & 0xff) * (255 - a)) / 255;
        } else {
            r = (((p >> 16) & 0xff) * a + ((d >> 16) & 0xff) * (255 - a)) / 255;
            g = (((p >> 8) & 0xff) * a + ((d >> 8) & 0xff) * (255 - a)) / 255;
            b = ((p & 0xff) * a + (d & 0xff) * (255 - a)) / 255;
        }
        line[px] = MIN(r, 255u) << 16 | MIN(g, 255u) << 8 | MIN(b, 255u);
    }
}

static void gw_gcn_update_dce(GWGcnState *s, int c)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    uint32_t hb = CREG(s, c, CRTC_H_BLANK_START_END), vb = CREG(s, c, CRTC_V_BLANK_START_END);
    int w = (int)(hb & 0x3fff) - (int)((hb >> 16) & 0x3fff);
    int h = (int)(vb & 0x3fff) - (int)((vb >> 16) & 0x3fff);
    uint32_t ctl = DREG(s, c, GRPH_CONTROL), depth = ctl & 3, fmt = (ctl >> 8) & 7;
    int bpp = depth == 0 ? 1 : depth == 1 ? 2 : depth == 2 ? 4 : 8;
    uint32_t pitch = (DREG(s, c, GRPH_PITCH) & 0x7fff) * bpp;
    uint64_t off = gw_gcn_vram_off(s, ((uint64_t)DREG(s, c, GRPH_PRIMARY_SURFACE_ADDRESS_HIGH) << 32) |
                                      (DREG(s, c, GRPH_PRIMARY_SURFACE_ADDRESS) & ~0xffu));
    bool dark = CREG(s, c, CRTC_BLANK_CONTROL) & 0x100;
    int x, y;

    if (s->trace) {
        static uint64_t last;
        uint64_t key = ((uint64_t)c << 60) ^ ((uint64_t)w << 40) ^ ((uint64_t)h << 24) ^ off ^ ((uint64_t)pitch << 32) ^ dark;

        if (key != last) {
            last = key;
            fprintf(stderr, "gw-gcn: scanout pipe %d %dx%d bpp %d pitch %u off %" PRIx64 " dark %d\n",
                    c, w, h, bpp * 8, pitch, off, dark);
        }
    }
    if (w < 64 || h < 64 || w > 8192 || h > 8192) {
        return;
    }
    off += (uint64_t)(DREG(s, c, GRPH_Y_START) & 0x3fff) * pitch + (DREG(s, c, GRPH_X_START) & 0x3fff) * bpp;
    if (off + (uint64_t)pitch * (h - 1) + (uint64_t)w * bpp > s->vga.vram_size) {
        dark = true;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));
        const uint8_t *src = s->vga.vram_ptr + off + (uint64_t)pitch * y;

        if (dark) {
            memset(line, 0, w * 4);
            continue;
        }
        for (x = 0; x < w; x++) {
            uint32_t p, r, g, b;

            switch (bpp) {
            case 1:
                r = s->lut[c][src[x] * 3];
                g = s->lut[c][src[x] * 3 + 1];
                b = s->lut[c][src[x] * 3 + 2];
                break;
            case 2:
                p = lduw_le_p(src + x * 2);
                if (fmt == 0) {                 /* ARGB1555 */
                    r = (p >> 10) & 31;
                    g = (p >> 5) & 31;
                    b = p & 31;
                    r = r << 3 | r >> 2;
                    g = g << 3 | g >> 2;
                } else {                        /* RGB565 */
                    r = (p >> 11) & 31;
                    g = (p >> 5) & 63;
                    b = p & 31;
                    r = r << 3 | r >> 2;
                    g = g << 2 | g >> 4;
                }
                b = b << 3 | b >> 2;
                break;
            case 4:
                p = ldl_le_p(src + x * 4);
                if (fmt == 1) {                 /* ARGB2101010 */
                    r = (p >> 22) & 0xff;
                    g = (p >> 12) & 0xff;
                    b = (p >> 2) & 0xff;
                } else {
                    r = (p >> 16) & 0xff;
                    g = (p >> 8) & 0xff;
                    b = p & 0xff;
                }
                break;
            default:                            /* 64 bpp: 16-bit channels */
                r = src[x * 8 + 5];
                g = src[x * 8 + 3];
                b = src[x * 8 + 1];
                break;
            }
            line[x] = r << 16 | g << 8 | b;
        }
        gw_gcn_cursor_line(s, c, line, y, w);
    }
    qemu_console_update_full(con);
}

/* the vertical events of every running CRTC, once a frame: the flip taken,
 * V_UPDATE, vertical interrupt 0, each through the interrupt ring when
 * enabled */
static void gw_gcn_vblank(void *opaque)
{
    GWGcnState *s = opaque;
    int64_t next = NANOSECONDS_PER_SECOND / 60;
    int c;

    for (c = 0; c < DCE_PIPES; c++) {
        if (!gw_gcn_crtc_on(s, c)) {
            continue;
        }
        next = MIN(next, gw_gcn_frame_ns(s, c));
        if (s->flip_pending & (1u << c)) {
            s->flip_pending &= ~(1u << c);
            DREG(s, c, GRPH_INTERRUPT_STATUS) |= 1;
            if (DREG(s, c, GRPH_INTERRUPT_CONTROL) & 1) {
                gw_gcn_ih_push(s, SRC_D1_GRPH_PFLIP + 2 * c, 0, 0, 0);
            }
        }
        CREG(s, c, CRTC_V_UPDATE_INT_STATUS) |= 1;
        if (CREG(s, c, CRTC_INTERRUPT_CONTROL) & 0x10) {
            gw_gcn_ih_push(s, SRC_D1_V_UPDATE + 2 * c, 0, 0, 0);
        }
        CREG(s, c, CRTC_VERTICAL_INTERRUPT0_CONTROL) |= 0x1000;
        if (CREG(s, c, CRTC_VERTICAL_INTERRUPT0_CONTROL) & 0x100) {
            gw_gcn_ih_push(s, SRC_D1_VERTICAL_INT0 + c, 7, 0, 0);
        }
    }
    timer_mod(s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + next);
}
