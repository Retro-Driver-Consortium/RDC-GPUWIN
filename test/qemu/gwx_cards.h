/*
 * QEMU models of the older makers' PCI graphics adapters for GPUWIN: what the
 * models share. gwx_cards.c is the card (VGA core, extended index registers,
 * BARs, DDC, picture, pointer, vertical blank, a raster-operation blitter);
 * every gwx_c_*.c is one family, written from the registers Linux's driver of
 * it uses.
 *
 * By ages2001, part of GPUWIN (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GWX_CARDS_H
#define GWX_CARDS_H

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bswap.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GWX_CARD "gwx-card"
typedef struct GwxCard GwxCard;
DECLARE_INSTANCE_CHECKER(GwxCard, GWX_CARD, TYPE_GWX_CARD)

#define GWXERR(...) qemu_log_mask(LOG_GUEST_ERROR, "gwx-card: " __VA_ARGS__)

/* what the CRTC shows; bpp 8, 15, 16, 24, 32 */
typedef struct GwxMode {
    int w, h, bpp;
    uint32_t start, pitch;
    uint32_t htot, vtot, khz;       /* pixels, lines, pixel clock: the frame's length */
    bool off;                       /* blanked */
    bool lut;                       /* the palette also in true colour (gamma) */
    bool dac8;                      /* 8 bits a palette entry, not 6 */
    bool dbl;                       /* lines shown twice */
} GwxMode;

typedef struct GwxFamily GwxFamily;

typedef struct GwxKind {
    const char *name, *text;
    uint16_t vendor, device;
    uint8_t rev;
    int sub;                        /* the family's own number of the chip */
    int mb;                         /* video memory */
    const GwxFamily *fam;
} GwxKind;

struct GwxFamily {
    void (*init)(GwxCard *s);       /* BARs */
    void (*reset)(GwxCard *s);
    bool (*decode)(GwxCard *s, GwxMode *m);     /* false: the VGA's own mode */
    void (*cursor)(GwxCard *s, const GwxMode *m, uint32_t *line, int y);
    /* a byte at VGA port 3B0h to 3DFh; false: the card's usual way */
    bool (*in)(GwxCard *s, uint32_t port, uint8_t *v);
    bool (*out)(GwxCard *s, uint32_t port, uint8_t v);
    /* after an indexed register was written: 'S', 'G' or 'C' */
    void (*wrote)(GwxCard *s, char set, uint8_t i, uint8_t old);
    uint64_t (*mread)(GwxCard *s, int bar, hwaddr a, unsigned size);
    void (*mwrite)(GwxCard *s, int bar, hwaddr a, uint64_t v, unsigned size);
};

struct GwxCard {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion ports, bar[6];
    struct GwxBar { GwxCard *s; int n; } barp[6];
    bitbang_i2c_interface i2c;
    I2CDDCState ddc;
    char *card;
    const GwxKind *k;
    GwxMode m;
    bool ext;                       /* m is shown */
    bool nolegacy;                  /* the VGA ports answer in the registers' BARs alone */
    int64_t t0;

    uint8_t si, gi, ai;             /* index registers, all bits */
    uint8_t sr[256], gr[256], xr[256], fr[256];
    uint8_t xi, fi, r3c3;
    bool sda, scl;                  /* DDC lines as they are */
    uint32_t *reg;                  /* a family's memory-mapped registers */
    unsigned regs;                  /* their number, a power of two */
    uint32_t v[64];                 /* a family's own state */
    uint32_t q[64];                 /* a command being collected */
    unsigned qn;
    void *priv;
};

#define CRX(i) (s->vga.cr[i])
#define SRX(i) (*gwx_srp(s, i))
#define GRX(i) (*gwx_grp(s, i))
#define PORT_CR 0x3d4

static inline uint8_t *gwx_srp(GwxCard *s, uint8_t i) { return i < 8 ? &s->vga.sr[i] : &s->sr[i]; }
static inline uint8_t *gwx_grp(GwxCard *s, uint8_t i) { return i < 9 ? &s->vga.gr[i] : &s->gr[i]; }

/* VGA timing registers: with the usual overflow bits of CR7 and CR9 */
int gwx_vdisp(GwxCard *s);              /* lines - 1, 10 bits */
int gwx_vtotal(GwxCard *s);             /* lines - 2, 10 bits */

void gwx_kinds(const GwxKind *k, int n);        /* a family's cards; before main() */
void gwx_bar_ram(GwxCard *s, int n, uint64_t size, bool prefetch);     /* the video memory, repeated never */
void gwx_bar_mmio(GwxCard *s, int n, uint64_t size);                   /* mread/mwrite */
void gwx_bar_both(GwxCard *s, int n, uint64_t size, uint64_t at, uint64_t mmio);  /* memory, registers at 'at' */
void gwx_bar_layout(GwxCard *s, int n, uint64_t size, uint64_t ram, uint64_t at, uint64_t mmio);
void gwx_bar_io(GwxCard *s, int n, uint32_t size);                     /* mread/mwrite in I/O space */
uint8_t gwx_port_in(GwxCard *s, uint32_t port);
void gwx_port_out(GwxCard *s, uint32_t port, uint8_t v);
/* the VGA ports inside memory-mapped registers: a is the port's number */
uint64_t gwx_ports_read(GwxCard *s, uint32_t a, unsigned size);
void gwx_ports_write(GwxCard *s, uint32_t a, uint64_t v, unsigned size);
void gwx_ddc(GwxCard *s, bool scl, bool sda);   /* true: released */
bool gwx_vblank(GwxCard *s);
int gwx_scanline(GwxCard *s);

/* the pointer: AND and XOR bits; colours 24 bits */
static inline void gwx_curpix(uint32_t *line, const GwxMode *m, int x, bool a, bool xr, uint32_t c0, uint32_t c1)
{
    if (x < 0 || x >= m->w) {
        return;
    }
    if (!a) {
        line[x] = 0xff000000 | (xr ? c1 : c0);
    } else if (xr) {
        line[x] ^= 0xffffff;
    }
}

/*
 * A raster operation on w x h pixels of bypp bytes. Every byte is
 * rop(pattern, source, destination). src: an address in video memory, or -1
 * and the solid colour 'fg' stands for source and pattern.
 */
typedef struct GwxBlt {
    int64_t dst, src;
    int dpitch, spitch, bypp;
    int w, h;
    bool left, up;                  /* from the right, from the bottom */
    uint8_t rop;
    uint32_t fg, bg;
    int cx0, cy0, cx1, cy1;         /* clip, inclusive, against x, y; cx1 < cx0: none */
    int x, y;                       /* the rectangle's place, for the clip */
} GwxBlt;
void gwx_blt(GwxCard *s, const GwxBlt *b);
/* one line of single-bit pixels, the leftmost in bit 7 of the first byte */
void gwx_mono_line(GwxCard *s, const GwxBlt *b, int line, const uint8_t *bits, bool transparent);

#endif
