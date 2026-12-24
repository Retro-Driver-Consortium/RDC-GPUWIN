/*
 * QEMU model of VMware's three SVGA adapters for GPUWIN: SVGA (PCI 15AD:0710),
 * SVGA II (0405) and SVGA III (0406).
 *
 * Written from VMware's published interface (svga_reg.h and "VMware SVGA
 * Device Interface and Programming Model") and from what Linux vmwgfx asks of
 * the device; the idea of the FIFO's loop is QEMU's vmware_vga.c's. Unlike
 * that model this one shows only what an update command names (as VMware
 * does), draws the pointer into the picture, and has:
 *   model=1  index and value registers at ports 4560h and 4564h, a FIFO, the
 *            host's own depth (host-bpp=8, 15, 16, 24, 32) and, with
 *            emul8=on, 8 bits a pixel beside it; ids SVGA_ID_1 and SVGA_ID_0
 *            (id0=on: only that, no FIFO). The base registers' order is not
 *            published: drivers read FB_START and MEM_START.
 *   model=2  registers behind BAR 0, the extended FIFO (fences, pitch lock,
 *            cursor bypass 3), interrupts, guest memory regions, screen
 *            objects; cmdbuf=on: command buffers as well
 *   model=3  registers in a memory BAR, command buffers instead of the FIFO,
 *            MSI, no VGA
 *   screens=1 to 4 (models 2 and 3)
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/core/qdev-properties.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "ui/console.h"
#include "vga_int.h"

#define TYPE_GWX_VMSVGA "gwx-vmsvga"
OBJECT_DECLARE_SIMPLE_TYPE(GwxSvga, GWX_VMSVGA)

#define ERR(...) qemu_log_mask(LOG_GUEST_ERROR, "gwx-vmsvga: " __VA_ARGS__)
#define ID(v) (0x90000000u | (v))
#define FIFO_SIZE (256 * KiB)
#define MAX_W 4096
#define MAX_H 2160
#define HEADS 4
#define GMRS 128
#define GMR_FB 0xfffffffeu

/* capabilities */
#define C_FILL 0x1
#define C_COPY 0x2
#define C_CURSOR 0x20
#define C_BYPASS 0x40
#define C_BYPASS2 0x80
#define C_EMUL8 0x100
#define C_ALPHA 0x200
#define C_EXTFIFO 0x8000
#define C_MULTIMON 0x10000
#define C_PITCHLOCK 0x20000
#define C_IRQMASK 0x40000
#define C_TOPOLOGY 0x80000
#define C_GMR2 0x400000
#define C_SCREEN2 0x800000
#define C_CMDBUF 0x1000000
#define C_CMDBUF2 0x4000000
#define C_CAP2 0x80000000u
#define C2_EXTRA 0x4000

#define I_FENCE 1
#define I_PROGRESS 2
#define I_GOAL 4
#define I_CMDBUF 8
#define I_ERROR 16
#define I_REGGOAL 32

typedef struct Head {
    struct GwxSvga *s;
    QemuConsole *con;
    bool on;
    uint32_t w, h;
    uint32_t *pix;                  /* what the user sees, without the pointer */
} Head;

typedef struct Gmr {
    uint32_t n;
    uint64_t *page;
} Gmr;

struct GwxSvga {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion io, fifo_mr;
    uint32_t model, screens, host_bpp;
    bool emul8, id0, cmdbuf;
    uint32_t *fifo;
    uint32_t index, id, enable, config, w, h, bpp, pitchlock, guest, irqmask, irqstat, fence, goal;
    uint32_t cb_high, gmr_id, caps, caps2, disp_id, topo[HEADS][5];
    uint8_t pal[768];
    uint32_t scratch[64];
    Head head[HEADS];
    Gmr gmr[GMRS];
    uint32_t fb_gmr, fb_ofs, fb_pitch, fb_bpp;      /* DEFINE_GMRFB */
    bool started;
    /* pointer */
    bool cur_on, cur_alpha;
    int cur_x, cur_y, hot_x, hot_y, cur_w, cur_h;
    uint32_t cur_and[64 * 64], cur_xor[64 * 64];
    int c4_x, c4_y;
    bool c4_on;
};

static bool has_vga(GwxSvga *s)
{
    return s->model != 3;
}

static uint32_t cpp(GwxSvga *s)
{
    return DIV_ROUND_UP(s->bpp, 8);
}

static uint32_t pitch(GwxSvga *s)
{
    uint32_t p = ROUND_UP(s->w * cpp(s), 4);

    if (s->model == 1) {
        return ROUND_UP(p, 64);     /* longer than the line: drivers have to read it */
    }
    if (s->model == 2 && s->fifo[8] > p) {
        return s->fifo[8];
    }
    return MAX(p, s->pitchlock);
}

static void irq(GwxSvga *s, uint32_t bits)
{
    if (s->model == 1) {
        return;                     /* no interrupt pin */
    }
    s->irqstat |= bits;
    if (!(s->irqstat & s->irqmask)) {
        if (!msi_enabled(&s->dev)) {
            pci_set_irq(&s->dev, 0);
        }
        return;
    }
    if (msi_enabled(&s->dev)) {
        if (bits) {
            msi_notify(&s->dev, 0);
        }
    } else {
        pci_set_irq(&s->dev, 1);
    }
}

static uint32_t to32(GwxSvga *s, const uint8_t *p, uint32_t bpp)
{
    uint32_t v;

    switch (bpp) {
    case 8:
        return s->pal[*p * 3] << 16 | s->pal[*p * 3 + 1] << 8 | s->pal[*p * 3 + 2];
    case 15:
        v = lduw_le_p(p);
        return (v >> 10 & 31) * 255 / 31 << 16 | (v >> 5 & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
    case 16:
        v = lduw_le_p(p);
        return (v >> 11 & 31) * 255 / 31 << 16 | (v >> 5 & 63) * 255 / 63 << 8 | (v & 31) * 255 / 31;
    case 24:
        return p[0] | p[1] << 8 | p[2] << 16;
    }
    return ldl_le_p(p) & 0xffffff;
}

static void head_size(Head *h, uint32_t w, uint32_t hh)
{
    if (h->w != w || h->h != hh || !h->pix) {
        g_free(h->pix);
        h->pix = g_new0(uint32_t, (size_t)MAX(w, 1) * MAX(hh, 1));
        h->w = w;
        h->h = hh;
    }
}

/* a rectangle of the frame buffer goes to the user's screen */
static void update(GwxSvga *s, int x, int y, int w, int h)
{
    Head *d = &s->head[0];
    int i, j;

    if (!(s->enable & 1) || !s->w || !s->h) {
        return;
    }
    if ((uint64_t)pitch(s) * s->h > s->vga.vram_size) {
        ERR("%ux%u-%u does not fit the memory\n", s->w, s->h, s->bpp);
        return;
    }
    if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > s->w || y + h > s->h) {
        ERR("update %d,%d %dx%d in %ux%u\n", x, y, w, h, s->w, s->h);
        return;
    }
    head_size(d, s->w, s->h);
    d->on = true;
    for (j = y; j < y + h; j++) {
        const uint8_t *p = s->vga.vram_ptr + (size_t)j * pitch(s) + x * cpp(s);

        for (i = 0; i < w; i++, p += cpp(s)) {
            d->pix[(size_t)j * d->w + x + i] = to32(s, p, s->bpp);
        }
    }
}

/* guest memory of a region, or the frame buffer */
static bool gread(GwxSvga *s, uint32_t gmr, uint64_t ofs, void *buf, uint32_t n)
{
    uint8_t *d = buf;

    if (gmr == GMR_FB) {
        if (ofs + n > s->vga.vram_size) {
            return false;
        }
        memcpy(d, s->vga.vram_ptr + ofs, n);
        return true;
    }
    if (gmr >= GMRS || ofs + n > (uint64_t)s->gmr[gmr].n << 12) {
        return false;
    }
    while (n) {
        uint32_t k = MIN(n, 4096 - (ofs & 4095));

        address_space_read(&address_space_memory, s->gmr[gmr].page[ofs >> 12] << 12 | (ofs & 4095), MEMTXATTRS_UNSPECIFIED, d, k);
        d += k;
        ofs += k;
        n -= k;
    }
    return true;
}

static void blit_screen(GwxSvga *s, const uint32_t *c)
{
    int sx = c[1], sy = c[2], l = c[3], t = c[4], r = c[5], b = c[6], i, j;
    uint32_t bpp = s->fb_bpp, cp = DIV_ROUND_UP(bpp, 8);
    g_autofree uint8_t *row = NULL;
    Head *h;

    if (c[7] >= s->screens || !s->head[c[7]].on || !s->fb_pitch || !cp) {
        ERR("blit to screen %u\n", c[7]);
        return;
    }
    h = &s->head[c[7]];
    if (l < 0 || t < 0 || r > h->w || b > h->h || l > r || t > b || sx < 0 || sy < 0) {
        ERR("blit %d,%d-%d,%d\n", l, t, r, b);
        return;
    }
    row = g_malloc((size_t)(r - l) * cp + 4);
    for (j = t; j < b; j++) {
        if (!gread(s, s->fb_gmr, s->fb_ofs + (uint64_t)(sy + j - t) * s->fb_pitch + sx * cp, row, (r - l) * cp)) {
            ERR("blit outside of region %u\n", s->fb_gmr);
            return;
        }
        for (i = l; i < r; i++) {
            h->pix[(size_t)j * h->w + i] = to32(s, row + (i - l) * cp, bpp);
        }
    }
}

static void fence_done(GwxSvga *s, uint32_t v)
{
    uint32_t bits = I_FENCE;

    s->fence = v;
    if (s->model == 2) {
        s->fifo[6] = v;
        if (s->fifo[289] == v) {
            bits |= I_GOAL;
        }
    }
    if (s->model != 1 && s->goal == v) {
        bits |= I_REGGOAL;
    }
    irq(s, bits);
}

static void cursor_mono(GwxSvga *s, const uint32_t *c)
{
    int w = c[4], h = c[5], x, y, ab = c[6], xb = c[7];
    int al = DIV_ROUND_UP(w * ab, 32), xl = DIV_ROUND_UP(w * xb, 32);
    const uint8_t *a = (const uint8_t *)(c + 8), *m = (const uint8_t *)(c + 8 + al * h);

    s->hot_x = c[2];
    s->hot_y = c[3];
    s->cur_w = w;
    s->cur_h = h;
    s->cur_alpha = false;
    for (y = 0; y < h; y++) {
        const uint8_t *ar = a + y * al * 4, *xr = m + y * xl * 4;

        for (x = 0; x < w; x++) {
            s->cur_and[y * 64 + x] = ab == 1 ? ((ar[x / 8] & (0x80 >> (x & 7))) ? 0xffffff : 0)
                                             : to32(s, ar + x * (ab / 8), ab);
            s->cur_xor[y * 64 + x] = xb == 1 ? ((xr[x / 8] & (0x80 >> (x & 7))) ? 0xffffff : 0)
                                             : to32(s, xr + x * (xb / 8), xb);
        }
    }
}

/* one command at c, n words there: the words it takes, 0 not whole yet, -1 unknown */
static int command(GwxSvga *s, const uint32_t *c, int n)
{
    int k, x, y;

    switch (c[0]) {
    case 1:                                                     /* UPDATE */
        if (n < 5) {
            return 0;
        }
        update(s, c[1], c[2], c[3], c[4]);
        return 5;
    case 25:                                                    /* UPDATE_VERBOSE */
        if (n < 6) {
            return 0;
        }
        update(s, c[1], c[2], c[3], c[4]);
        return 6;
    case 2:                                                     /* RECT_FILL colour x y w h */
        if (!(s->caps & C_FILL)) {
            return -1;
        }
        if (n < 6) {
            return 0;
        }
        if ((uint64_t)c[2] + c[4] <= s->w && (uint64_t)c[3] + c[5] <= s->h) {
            for (y = c[3]; y < c[3] + c[5]; y++) {
                for (x = c[2]; x < c[2] + c[4]; x++) {
                    memcpy(s->vga.vram_ptr + (size_t)y * pitch(s) + x * cpp(s), &c[1], cpp(s));
                }
            }
            update(s, c[2], c[3], c[4], c[5]);
        }
        return 6;
    case 3:                                                     /* RECT_COPY sx sy dx dy w h */
        if (!(s->caps & C_COPY)) {
            return -1;
        }
        if (n < 7) {
            return 0;
        }
        if ((uint64_t)c[1] + c[5] <= s->w && (uint64_t)c[2] + c[6] <= s->h && (uint64_t)c[3] + c[5] <= s->w &&
            (uint64_t)c[4] + c[6] <= s->h) {
            for (k = 0; k < c[6]; k++) {
                y = c[4] > c[2] ? c[6] - 1 - k : k;
                memmove(s->vga.vram_ptr + (size_t)(c[4] + y) * pitch(s) + c[3] * cpp(s),
                        s->vga.vram_ptr + (size_t)(c[2] + y) * pitch(s) + c[1] * cpp(s), c[5] * cpp(s));
            }
            update(s, c[3], c[4], c[5], c[6]);
        }
        return 7;
    case 19:                                                    /* DEFINE_CURSOR */
        if (n < 8) {
            return 0;
        }
        if (!c[4] || !c[5] || c[4] > 64 || c[5] > 64 || (c[6] != 1 && c[6] != 8 && c[6] != 16 && c[6] != 24 && c[6] != 32) ||
            (c[7] != 1 && c[7] != 8 && c[7] != 16 && c[7] != 24 && c[7] != 32)) {
            ERR("pointer %ux%u, %u and %u bits\n", c[4], c[5], c[6], c[7]);
            return -1;
        }
        k = 8 + DIV_ROUND_UP(c[4] * c[6], 32) * c[5] + DIV_ROUND_UP(c[4] * c[7], 32) * c[5];
        if (n < k) {
            return 0;
        }
        cursor_mono(s, c);
        return k;
    case 20:                                                    /* DISPLAY_CURSOR id state */
        if (n < 3) {
            return 0;
        }
        s->cur_on = c[2];
        return 3;
    case 21:                                                    /* MOVE_CURSOR */
        if (n < 3) {
            return 0;
        }
        s->cur_x = c[1];
        s->cur_y = c[2];
        return 3;
    case 22:                                                    /* DEFINE_ALPHA_CURSOR */
        if (!(s->caps & C_ALPHA)) {
            return -1;
        }
        if (n < 6) {
            return 0;
        }
        if (!c[4] || !c[5] || c[4] > 64 || c[5] > 64) {
            ERR("pointer %ux%u\n", c[4], c[5]);
            return -1;
        }
        if (n < 6 + c[4] * c[5]) {
            return 0;
        }
        s->hot_x = c[2];
        s->hot_y = c[3];
        s->cur_w = c[4];
        s->cur_h = c[5];
        s->cur_alpha = true;
        for (y = 0; y < c[5]; y++) {
            memcpy(s->cur_xor + y * 64, c + 6 + y * c[4], c[4] * 4);
        }
        return 6 + c[4] * c[5];
    case 30:                                                    /* FENCE */
        if (s->model == 1) {
            return -1;
        }
        if (n < 2) {
            return 0;
        }
        fence_done(s, c[1]);
        return 2;
    case 33:                                                    /* ESCAPE nsid size */
        if (n < 3) {
            return 0;
        }
        return n < 3 + DIV_ROUND_UP(c[2], 4) ? 0 : 3 + DIV_ROUND_UP(c[2], 4);
    }
    if (!(s->caps & C_SCREEN2)) {
        return -1;
    }
    switch (c[0]) {
    case 34:                                                    /* DEFINE_SCREEN */
        if (n < 2 || n < 1 + DIV_ROUND_UP(c[1], 4)) {
            return 0;
        }
        if (c[1] < 32 || c[2] >= s->screens || c[4] > MAX_W || c[5] > MAX_H) {
            ERR("screen %u of %u bytes, %ux%u\n", c[2], c[1], c[4], c[5]);
        } else {
            head_size(&s->head[c[2]], c[4], c[5]);
            s->head[c[2]].on = true;
            qemu_log("gwx-vmsvga: screen %u %ux%u at %d,%d\n", c[2], c[4], c[5], (int)c[6], (int)c[7]);
        }
        return 1 + DIV_ROUND_UP(c[1], 4);
    case 35:                                                    /* DESTROY_SCREEN */
        if (n < 2) {
            return 0;
        }
        if (c[1] < s->screens) {
            s->head[c[1]].on = false;
        }
        return 2;
    case 36:                                                    /* DEFINE_GMRFB */
        if (n < 5) {
            return 0;
        }
        s->fb_gmr = c[1];
        s->fb_ofs = c[2];
        s->fb_pitch = c[3];
        s->fb_bpp = c[4] & 0xff;
        return 5;
    case 37:                                                    /* BLIT_GMRFB_TO_SCREEN */
        if (n < 8) {
            return 0;
        }
        blit_screen(s, c);
        return 8;
    case 41:                                                    /* DEFINE_GMR2 id pages */
        if (n < 3) {
            return 0;
        }
        if (c[1] >= GMRS || c[2] > 0x40000) {
            ERR("region %u of %u pages\n", c[1], c[2]);
            return -1;
        }
        g_free(s->gmr[c[1]].page);
        s->gmr[c[1]].page = c[2] ? g_new0(uint64_t, c[2]) : NULL;
        s->gmr[c[1]].n = c[2];
        return 3;
    case 42:                                                    /* REMAP_GMR2 id flags offset pages */
        if (n < 5) {
            return 0;
        }
        if (c[2] & ~2u) {
            ERR("region map flags %x\n", c[2]);
            return -1;
        }
        k = c[2] & 2 ? 2 : 1;                                   /* PPN64 */
        if (c[4] > 0x40000) {
            return -1;
        }
        if (n < 5 + c[4] * k) {
            return 0;
        }
        if (c[1] >= GMRS || (uint64_t)c[3] + c[4] > s->gmr[c[1]].n) {
            ERR("region %u map %u+%u\n", c[1], c[3], c[4]);
        } else {
            for (x = 0; x < c[4]; x++) {
                s->gmr[c[1]].page[c[3] + x] = k == 2 ? c[5 + x * 2] | (uint64_t)c[6 + x * 2] << 32 : c[5 + x];
            }
        }
        return 5 + c[4] * k;
    case 45:                                                    /* NOP */
        return 1;
    }
    return -1;
}

static void fifo_run(GwxSvga *s)
{
    uint32_t mn, mx, nx, st, n, i, at = 0;
    g_autofree uint32_t *b = NULL;

    if (s->model == 3 || !s->config || !(s->enable & 1)) {
        return;
    }
    mn = s->fifo[0];
    mx = s->fifo[1];
    nx = s->fifo[2];
    st = s->fifo[3];
    if (((mn | mx | nx | st) & 3) || mn < 16 || mx > FIFO_SIZE || mx < mn + 10 * KiB || st < mn || st >= mx ||
        nx < mn || nx >= mx) {
        ERR("FIFO %x-%x, next %x, stop %x\n", mn, mx, nx, st);
        s->config = 0;
        return;
    }
    n = (nx >= st ? nx - st : mx - st + nx - mn) / 4;
    if (n) {
        b = g_new(uint32_t, n);
        for (i = 0; i < n; i++) {
            b[i] = s->fifo[(st + i * 4 >= mx ? st + i * 4 - mx + mn : st + i * 4) / 4];
        }
        while (at < n) {
            int k = command(s, b + at, n - at);

            if (k == 0) {
                break;
            }
            if (k < 0) {
                ERR("command %u\n", b[at]);
                k = 1;
            }
            at += k;
        }
        st += at * 4;
        s->fifo[3] = st >= mx ? st - mx + mn : st;
        if (s->caps & C_IRQMASK) {
            irq(s, I_PROGRESS);
        }
    }
    if (s->model == 2) {
        s->fifo[290] = 0;                                       /* SVGA_FIFO_BUSY */
    }
}

/* a command buffer: its header at a guest address */
static void cb_run(GwxSvga *s, uint32_t low)
{
    uint64_t a = (uint64_t)s->cb_high << 32 | (low & ~0x3fu), pa;
    uint32_t h[16], ctx = low & 0x3f, status = 1, err = 0, n, at = 0;
    g_autofree uint32_t *b = NULL;

    address_space_read(&address_space_memory, a, MEMTXATTRS_UNSPECIFIED, h, 64);
    n = h[5] / 4;
    pa = h[6] | (uint64_t)h[7] << 32;
    if (h[4] & 4) {
        ERR("command buffer in a memory object\n");
        status = 4;
        n = 0;
    } else if (h[5] > 4 * MiB || (h[5] & 3)) {
        status = 4;
        n = 0;
    }
    b = g_new(uint32_t, n + 1);
    address_space_read(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, n * 4);
    if (ctx == 0x3f) {                                          /* the device's own context */
        if (n >= 3 && b[0] == 1) {                              /* START_STOP_CONTEXT */
            s->started = b[1];
        } else if (n >= 1 && b[0] > 5) {
            status = 3;
        }
    } else if (ctx > 1 || !s->started) {
        ERR("command buffer for context %u\n", ctx);
        status = 4;
    } else {
        while (at < n) {
            int k = command(s, b + at, n - at);

            if (k <= 0) {
                ERR("command %u at %u of %u words\n", b[at], at, n);
                status = 3;
                err = at * 4;
                break;
            }
            at += k;
        }
    }
    h[0] = status;
    h[1] = err;
    address_space_write(&address_space_memory, a, MEMTXATTRS_UNSPECIFIED, h, 8);
    if (!(h[4] & 1) && ctx != 0x3f) {
        irq(s, status == 1 ? I_CMDBUF : I_CMDBUF | I_ERROR);
    }
}

static uint32_t reg_read(GwxSvga *s, uint32_t r)
{
    uint32_t m = s->bpp;

    if (r >= 17 && s->id == ID(0) && r < 1024) {
        return 0;                                               /* not there in version 0 */
    }
    switch (r) {
    case 0: return s->id;
    case 1: return s->enable;
    case 2: return s->w ? s->w : 640;
    case 3: return s->h ? s->h : 480;
    case 4: return MAX_W;
    case 5: return MAX_H;
    case 6: return m == 32 ? 24 : m;
    case 7: return ROUND_UP(m, 8);
    case 8: return m == 8;
    case 9: return m == 8 ? 0 : m == 15 ? 0x7c00 : m == 16 ? 0xf800 : 0xff0000;
    case 10: return m == 8 ? 0 : m == 15 ? 0x3e0 : m == 16 ? 0x7e0 : 0xff00;
    case 11: return m == 8 ? 0 : m <= 16 ? 0x1f : 0xff;
    case 12: return pitch(s);
    case 13: return pci_get_bar_addr(&s->dev, s->model == 1 ? 0 : s->model == 2 ? 1 : 2);
    case 14: return 0;
    case 15: return s->vga.vram_size;
    case 16: return s->model == 1 ? pitch(s) * s->h : s->vga.vram_size;
    case 17: return s->caps;
    case 18: return s->model == 3 ? 0 : pci_get_bar_addr(&s->dev, s->model == 1 ? 1 : 2);
    case 19: return s->model == 3 ? 0 : FIFO_SIZE;
    case 20: return s->config;
    case 21: case 22: return 0;                                 /* everything ran at once */
    case 23: return s->guest;
    case 25: return s->cur_x;
    case 26: return s->cur_y;
    case 27: return s->cur_on;
    case 28: return ROUND_UP(s->host_bpp, 8);
    case 29: return 64;
    case 30: return s->model == 1 ? 4 : 291;
    case 31: return s->screens;
    case 32: return s->pitchlock;
    case 33: return s->irqmask;
    case 34: return 1;
    case 35: return s->disp_id;
    case 36 ... 40: return s->disp_id < HEADS ? s->topo[s->disp_id][r - 36] : 0;
    case 43: return GMRS;
    case 44: return 4096;
    case 46: return 0x40000;
    case 47: return 512 * MiB;
    case 50: return s->vga.vram_size;
    case 59: return s->caps2;
    case 67: return 64;
    case 68: return 0;
    case 69: return s->fence;
    case 82: return s->irqstat;
    case 84: return s->goal;
    }
    if (r >= 1024 && r < 1024 + 768) {
        return s->pal[r - 1024];
    }
    if (r >= 1792 && r < 1792 + 64) {
        return s->scratch[r - 1792];
    }
    return 0;
}

static void mode_set(GwxSvga *s)
{
    if (s->w && s->h && (s->enable & 1)) {
        qemu_log("gwx-vmsvga: mode %ux%u-%u pitch %u\n", s->w, s->h, s->bpp, pitch(s));
    }
}

static void reg_write(GwxSvga *s, uint32_t r, uint32_t v)
{
    if (r >= 17 && s->id == ID(0) && r < 1024) {
        ERR("register %u in version 0\n", r);
        return;
    }
    switch (r) {
    case 0:
        if (v == ID(3) ? s->model == 3 : v == ID(2) ? s->model == 2 : v == ID(1) ? s->model == 1 && !s->id0
            : v == ID(0) && s->model == 1) {
            s->id = v;
        }
        break;
    case 1:
        s->enable = v & 3;
        if (s->enable & 1) {
            s->head[0].on = s->head[0].on || (s->w && !(v & 2));
        } else {
            for (r = 0; r < HEADS; r++) {
                s->head[r].on = false;
            }
        }
        if (has_vga(s)) {
            s->vga.last_width = s->vga.last_height = s->vga.last_cw = s->vga.last_scr_width = 0;    /* (the console had our size) */
            s->vga.hw_ops->invalidate(&s->vga);
        }
        mode_set(s);
        break;
    case 2:
        if (v <= MAX_W) {
            s->w = v;
        }
        break;
    case 3:
        if (v <= MAX_H) {
            s->h = v;
            mode_set(s);
        }
        break;
    case 7:
        if ((s->caps & C_EMUL8) && (v == 8 || v == ROUND_UP(s->host_bpp, 8))) {
            s->bpp = v == 8 ? 8 : s->host_bpp;
            mode_set(s);
        } else if (v != ROUND_UP(s->bpp, 8)) {
            ERR("%u bits a pixel refused\n", v);
        }
        break;
    case 20:
        s->config = v & 1;
        break;
    case 21:
        fifo_run(s);
        break;
    case 23: s->guest = v; break;
    case 25: s->cur_x = v; break;
    case 26: s->cur_y = v; break;
    case 27:
        if (v < 2) {
            s->cur_on = v;
        }
        break;
    case 32: s->pitchlock = v; break;
    case 33: s->irqmask = v; irq(s, 0); break;
    case 35: s->disp_id = v; break;
    case 36 ... 40:
        if (s->disp_id < HEADS) {
            s->topo[s->disp_id][r - 36] = v;
        }
        break;
    case 48:
        if (s->caps & C_CMDBUF) {
            cb_run(s, v);
        }
        break;
    case 49: s->cb_high = v; break;
    case 70: s->c4_on = v == 1; break;
    case 71: s->c4_x = v; break;
    case 72: s->c4_y = v; break;
    case 74:
        s->cur_on = s->c4_on;
        s->cur_x = s->c4_x;
        s->cur_y = s->c4_y;
        break;
    case 82: s->irqstat &= ~v; irq(s, 0); break;
    case 84: s->goal = v; break;
    default:
        if (r >= 1024 && r < 1024 + 768) {
            s->pal[r - 1024] = v;
        } else if (r >= 1792 && r < 1792 + 64) {
            s->scratch[r - 1792] = v;
        }
    }
}

/* models 1 and 2: index and value ports; ports are dwords, 4 or 1 apart */
static uint64_t io_read(void *opaque, hwaddr a, unsigned size)
{
    GwxSvga *s = opaque;
    int mul = s->model == 1 ? 4 : 1;

    if (a == 0) {
        return s->index;
    }
    if (a == mul) {
        return reg_read(s, s->index);
    }
    return a == 8 && s->model == 2 ? s->irqstat : 0;
}

static void io_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    GwxSvga *s = opaque;
    int mul = s->model == 1 ? 4 : 1;

    if (size != 4) {
        ERR("port %x written with %u bytes\n", (unsigned)a, size);
    }
    if (a == 0) {
        s->index = v;
    } else if (a == mul) {
        reg_write(s, s->index, v);
    } else if (a == 8 && s->model == 2) {
        s->irqstat &= ~v;
        irq(s, 0);
    }
}

static const MemoryRegionOps io_ops = {
    .read = io_read, .write = io_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

static uint64_t mmio_read(void *opaque, hwaddr a, unsigned size)
{
    return reg_read(opaque, a / 4);
}

static void mmio_write(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    reg_write(opaque, a / 4, v);
}

static const MemoryRegionOps mmio_ops = {
    .read = mmio_read, .write = mmio_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 }, .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static bool head_update(void *opaque)
{
    Head *h = opaque;
    GwxSvga *s = h->s;
    DisplaySurface *ds;
    int x, y, cx, cy;
    bool on;

    fifo_run(s);
    if (s->id == ID(0) && (s->enable & 1)) {
        update(s, 0, 0, s->w, s->h);        /* version 0 has no commands: the host looks itself */
    }
    if (h == s->head && has_vga(s) && (!(s->enable & 1) || (s->enable & 2))) {
        return s->vga.hw_ops->gfx_update(&s->vga);
    }
    if (!h->on || !h->pix) {
        ds = qemu_console_surface(h->con);
        if (ds && !surface_is_placeholder(ds)) {
            for (y = 0; y < surface_height(ds); y++) {
                memset((uint8_t *)surface_data(ds) + y * surface_stride(ds), 0, surface_width(ds) * 4);
            }
            qemu_console_update_full(h->con);
        }
        return true;
    }
    ds = qemu_console_surface(h->con);
    if (!ds || surface_width(ds) != h->w || surface_height(ds) != h->h || surface_is_placeholder(ds) ||
        surface_bits_per_pixel(ds) != 32) {
        qemu_console_resize(h->con, h->w, h->h);
        ds = qemu_console_surface(h->con);
    }
    for (y = 0; y < h->h; y++) {
        memcpy((uint8_t *)surface_data(ds) + y * surface_stride(ds), h->pix + (size_t)y * h->w, h->w * 4);
    }
    on = s->cur_on;
    cx = s->cur_x;
    cy = s->cur_y;
    if (s->model == 2 && s->fifo[0] > 12 * 4 && s->fifo[12]) {  /* cursor bypass 3 */
        on = s->fifo[9] == 1;
        cx = s->fifo[10];
        cy = s->fifo[11];
    }
    if (h == s->head && on) {
        for (y = 0; y < s->cur_h; y++) {
            for (x = 0; x < s->cur_w; x++) {
                int px = cx - s->hot_x + x, py = cy - s->hot_y + y;
                uint32_t *d, c = s->cur_xor[y * 64 + x];

                if (px < 0 || py < 0 || px >= h->w || py >= h->h) {
                    continue;
                }
                d = (uint32_t *)((uint8_t *)surface_data(ds) + py * surface_stride(ds)) + px;
                if (s->cur_alpha) {                             /* premultiplied */
                    uint32_t al = 255 - (c >> 24), i, v = 0;

                    for (i = 0; i < 24; i += 8) {
                        v |= MIN(255, (c >> i & 255) + (*d >> i & 255) * al / 255) << i;
                    }
                    *d = v;
                } else {
                    *d = ((*d & s->cur_and[y * 64 + x]) ^ c) & 0xffffff;
                }
            }
        }
    }
    qemu_console_update_full(h->con);
    return true;
}

static void head_invalidate(void *opaque)
{
    Head *h = opaque;

    if (h == h->s->head && has_vga(h->s)) {
        h->s->vga.hw_ops->invalidate(&h->s->vga);
    }
}

static const GraphicHwOps head_ops = { .gfx_update = head_update, .invalidate = head_invalidate };

static void svga_reset(DeviceState *d)
{
    GwxSvga *s = GWX_VMSVGA(d);
    int i;

    if (has_vga(s)) {
        vga_common_reset(&s->vga);
    }
    /* the oldest version until the driver asks for more */
    s->id = s->model == 1 ? ID(0) : ID(s->model);
    s->enable = s->config = s->w = s->h = s->pitchlock = s->irqmask = s->irqstat = s->fence = s->goal = 0;
    s->bpp = s->host_bpp;
    s->cur_on = s->started = false;
    s->fb_pitch = 0;
    memset(s->fifo, 0, FIFO_SIZE);
    if (s->model == 2) {
        s->fifo[4] = 1 | 4 | 0x10;      /* capabilities: fence, pitch lock, cursor bypass 3 */
    }
    for (i = 0; i < HEADS; i++) {
        s->head[i].on = false;
    }
    for (i = 0; i < GMRS; i++) {
        g_free(s->gmr[i].page);
        s->gmr[i].page = NULL;
        s->gmr[i].n = 0;
    }
    if (s->model != 1) {
        pci_set_irq(&s->dev, 0);
    }
}

static void svga_realize(PCIDevice *dev, Error **errp)
{
    GwxSvga *s = GWX_VMSVGA(dev);
    int i;

    if (s->model < 1 || s->model > 3 || s->screens < 1 || s->screens > HEADS || (s->model == 1 && s->screens > 1)) {
        error_setg(errp, "gwx-vmsvga: model is 1, 2 or 3; screens 1 to %d (model 1: 1)", HEADS);
        return;
    }
    if (s->host_bpp != 8 && s->host_bpp != 15 && s->host_bpp != 16 && s->host_bpp != 24 && s->host_bpp != 32) {
        error_setg(errp, "gwx-vmsvga: host-bpp is 8, 15, 16, 24 or 32");
        return;
    }
    if (!vga_common_init(&s->vga, OBJECT(dev), errp)) {
        return;
    }
    if (has_vga(s)) {
        vga_init(&s->vga, OBJECT(dev), pci_address_space(dev), pci_address_space_io(dev), true);
    }
    for (i = 0; i < s->screens; i++) {
        s->head[i].s = s;
        s->head[i].con = qemu_graphic_console_create(DEVICE(dev), i, &head_ops, &s->head[i]);
    }
    s->vga.con = s->head[0].con;
    memory_region_init_ram(&s->fifo_mr, OBJECT(dev), "gwx-vmsvga.fifo", FIFO_SIZE, &error_fatal);
    s->fifo = memory_region_get_ram_ptr(&s->fifo_mr);
    dev->config[PCI_INTERRUPT_PIN] = s->model == 1 ? 0 : 1;
    switch (s->model) {
    case 1:
        pci_set_word(dev->config + PCI_DEVICE_ID, 0x0710);
        s->caps = C_FILL | C_COPY | C_CURSOR | C_BYPASS | C_BYPASS2 | (s->emul8 ? C_EMUL8 : 0);
        memory_region_init_io(&s->io, OBJECT(dev), &io_ops, s, "gwx-vmsvga.io", 16);
        memory_region_add_subregion(pci_address_space_io(dev), 0x4560, &s->io);
        pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->vga.vram);
        pci_register_bar(dev, 1, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fifo_mr);
        break;
    case 2:
        pci_set_word(dev->config + PCI_DEVICE_ID, 0x0405);
        s->caps = C_COPY | C_CURSOR | C_BYPASS | C_BYPASS2 | C_ALPHA | C_EXTFIFO | C_MULTIMON | C_PITCHLOCK |
                  C_IRQMASK | C_TOPOLOGY | C_GMR2 | C_SCREEN2 | (s->cmdbuf ? C_CMDBUF : 0) | (s->emul8 ? C_EMUL8 : 0);
        memory_region_init_io(&s->io, OBJECT(dev), &io_ops, s, "gwx-vmsvga.io", 16);
        pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
        pci_register_bar(dev, 1, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->vga.vram);
        pci_register_bar(dev, 2, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fifo_mr);
        break;
    case 3:
        pci_set_word(dev->config + PCI_DEVICE_ID, 0x0406);
        s->caps = C_COPY | C_CURSOR | C_BYPASS | C_BYPASS2 | C_ALPHA | C_MULTIMON | C_PITCHLOCK | C_IRQMASK |
                  C_TOPOLOGY | C_GMR2 | C_SCREEN2 | C_CMDBUF | C_CAP2;
        s->caps2 = C2_EXTRA;
        memory_region_init_io(&s->io, OBJECT(dev), &mmio_ops, s, "gwx-vmsvga.regs", 16 * KiB);
        pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->io);
        pci_register_bar(dev, 2, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->vga.vram);
        if (msi_init(dev, 0, 1, true, false, errp)) {
            return;
        }
        break;
    }
    if (!dev->romfile && s->model != 1) {   /* (model 1: the class's, with this card's ids) */
        dev->romfile = g_strdup(s->model == 2 ? "vgabios-vmware.bin" : "");
    }
}

static void svga_exit(PCIDevice *dev)
{
    GwxSvga *s = GWX_VMSVGA(dev);
    int i;

    for (i = 0; i < s->screens; i++) {
        qemu_graphic_console_close(s->head[i].con);
        g_free(s->head[i].pix);
    }
    msi_uninit(dev);
}

static const Property svga_props[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GwxSvga, vga.vram_size_mb, 32),
    DEFINE_PROP_UINT32("model", GwxSvga, model, 2),
    DEFINE_PROP_UINT32("screens", GwxSvga, screens, 1),
    DEFINE_PROP_UINT32("host-bpp", GwxSvga, host_bpp, 32),
    DEFINE_PROP_BOOL("emul8", GwxSvga, emul8, false),
    DEFINE_PROP_BOOL("id0", GwxSvga, id0, false),
    DEFINE_PROP_BOOL("cmdbuf", GwxSvga, cmdbuf, false),
};

static void svga_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, svga_reset);
    device_class_set_props(dc, svga_props);
    dc->hotpluggable = false;
    dc->desc = "VMware SVGA, SVGA II, SVGA III (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x15ad;
    k->device_id = 0x0405;
    k->subsystem_vendor_id = 0x15ad;
    k->subsystem_id = 0x0405;
    k->romfile = "vgabios-gwstd.bin";
    k->realize = svga_realize;
    k->exit = svga_exit;
}

static const TypeInfo svga_info = {
    .name = TYPE_GWX_VMSVGA,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GwxSvga),
    .class_init = svga_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void svga_register(void)
{
    type_register_static(&svga_info);
}

type_init(svga_register)
