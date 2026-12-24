/*
 * QEMU NVIDIA NV50 family (GeForce 8, G84) emulation for GPUWIN.
 *
 * The chip as Linux nouveau (drivers/gpu/drm/nouveau) drives it:
 *
 *  - BAR0 registers: PMC (boot, interrupts, engine enables), PBUS (the
 *    PRAMIN window at 1700h, the BAR set-up at 1704h-170Ch, unit masks),
 *    PFIFO and PGRAPH as register files that never report busy, the clock
 *    PLLs, PTIMER (nanoseconds, the alarm interrupt), the I2C bit-bang pads
 *    (DDC of the CRT on port 0, E138h), the PCI configuration mirror at
 *    88000h, PFB (memory size and type, the VM flush), the PROM window at
 *    300000h (the video BIOS), the VGA ports at 601000h, PDISP and the
 *    PRAMIN window at 700000h;
 *  - BAR1 (frame buffer) and BAR3 (instance memory) through the GPU's page
 *    tables: the BAR instance block at 1704h, the two DMA objects at 1708h
 *    and 170Ch, the page directory at 200h of the block (G84), 4 KB and
 *    64 KB pages, video and system memory;
 *  - PDISP, the EVO display: the core channel (507D), the two base
 *    channels (507C) and the cursor channels (507A), with their push
 *    buffers, the RAMHT and DMA objects in the display's instance memory,
 *    the method state nouveau reads back (the assembly and armed copies),
 *    the three supervisor interrupts of a mode set, the core notifier and
 *    the base channels' notifiers and semaphores, vertical blank, the
 *    scanout position, DAC 0 with load detection and the two video PLLs.
 *
 * The picture: the head that owns DAC 0, its base channel's surface (else
 * the core surface) in pitch layout (8, 15, 16, 30 and 32 bits a pixel,
 * the 256-entry LUT for 8 bits), the ARGB cursor. Block-linear surfaces
 * and the overlay are not modelled yet.
 *
 * PFIFO (G84 to GT218, the G82 GPFIFO channel): GP_PUT in a channel's user
 * area (C00000h + channel * 2000h, 8Ch) runs its GPFIFO (the RAMFC that
 * 2600h + channel * 4 points to: the ring's address and size, the instance
 * block with the page directory, the RAMHT) through the channel's address
 * space: the push buffer segments, their increasing and non-increasing
 * methods; the channel methods (SET_OBJECT through the RAMHT, the
 * semaphores - a release writes, an acquire goes on -, the non-stall
 * interrupt), and of PGRAPH's classes the 2D engine (502D: solid
 * rectangles, memory to memory blits in pitch layout, 8/16/32 bpp) and
 * M2MF (5039: linear copies); GP_GET and the top level GET written back.
 * The 3D and compute classes take their methods and draw nothing.
 *
 * Fermi (GF100 to GF116, the same display engine): the GF100 page tables
 * (a large and a small page table per PDE, 128 or 64 KB large pages), the
 * BARs' own instance blocks (1704h, 1714h), the frame buffer partitions,
 * the VM flush slots and the GPC/TPC counts; PGRAPH's FECS and GPCCS
 * falcons do not run, so nouveau leaves acceleration off.
 *
 * GF119, Kepler (GK104 to GK208) and the first Maxwell (GM107): the
 * 907D-style display (the channel controls at 610490h, seventeen channels,
 * the core's armed methods at 640000h and assembly at 660000h, the
 * interrupt summary at 610088h, the supervisors at 6100ACh and 6101D0h,
 * the GF119 DMA objects, the 907x LUTs and the cursor's DMA object).
 *
 * PFIFO of Kepler to Volta: the channel table at 800000h (instance block,
 * enable), the runlists taken at once (2270h, 2274h), a channel's USERD
 * page wherever its RAMFC says: GP_PUT written there through BAR1 (Volta:
 * the doorbell at 810090h) runs the channel - the GF100 push buffer format,
 * the host's semaphores and the non-stall interrupt, and of the engines'
 * classes the copy engine (A0B5 and later: pitch layout, one or many lines,
 * the component remapping with a constant - a fill -, its semaphores) and
 * the 2D engine (902D, as 502D above). 2700h lists the engines: GR and
 * three copy engines.
 *
 * GM20x and Pascal (GM200 to GP108): the memory partitions and LTC counts of
 * those chips, Pascal's five-level page tables, SORs with the crossbar
 * between SOR and macro (612308h, a plain register here). Pascal's boards
 * have no DAC: a DVI monitor on SOR 0, its EDID on the pad at D014h.
 *
 * The VGA side is QEMU's VGA with the Bochs VBE interface for SeaVGABIOS;
 * the video BIOS carries nouveau's tables (test/qemu/MKNVBIOS.PY).
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pcie.h"
#include "hw/pci/msi.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_NV50 "gw-nv50"
OBJECT_DECLARE_SIMPLE_TYPE(GWNV50State, GW_NV50)

#define MMIO_SIZE       (16 * MiB)
#define BAR1_SIZE       (256 * MiB)
#define BAR3_SIZE       (32 * MiB)

/* display channels (the control index nouveau uses): the core channel is 0;
 * the base, overlay, overlay-immediate and cursor channels per head follow
 * (NV50: 1, 3, 5, 7; GF119: 1, 5, 9, 13 for four heads) */
#define CH_CORE         0
#define CH_MAX          81              /* C37D: the core, 32 + 32 window channels (+ 8), 8 cursors */
#define CH_MTHD         0x4000          /* bytes of methods: C37D's core has heads at 2000h + 400h n */

enum { VGA_MODE, EXT_MODE };

/* core method -> the register its assembly copy is read from (nvkm's
 * nv50_disp_core_mthd_*), the armed copy at +4 */
static const struct { uint16_t mthd; uint32_t reg; } gw_core_base_map[] = {
    { 0x0084, 0x610bb8 }, { 0x0088, 0x610b9c },
};
static const struct { uint16_t mthd; uint32_t reg; } gw_core_dac_map[] = {   /* + 0x80 * n, + 8 * n */
    { 0x0400, 0x610b58 }, { 0x0404, 0x610bdc }, { 0x0420, 0x610828 },
};
static const struct { uint16_t mthd; uint32_t reg; } gw_core_sor_map[] = {   /* + 0x40 * n, + 8 * n */
    { 0x0600, 0x610b70 },
};
static const struct { uint16_t mthd; uint32_t reg; } gw_core_pior_map[] = {  /* + 0x40 * n, + 8 * n */
    { 0x0700, 0x610b80 },
};
static const struct { uint16_t mthd; uint32_t reg; } gw_core_head_map[] = {  /* + 0x400 * h, + 0x540 * h */
    { 0x0800, 0x610ad8 }, { 0x0804, 0x610ad0 }, { 0x0808, 0x610a48 }, { 0x080c, 0x610a78 },
    { 0x0810, 0x610ac0 }, { 0x0814, 0x610af8 }, { 0x0818, 0x610b00 }, { 0x081c, 0x610ae8 },
    { 0x0820, 0x610af0 }, { 0x0824, 0x610b08 }, { 0x0828, 0x610b10 }, { 0x082c, 0x610a68 },
    { 0x0830, 0x610a60 }, { 0x0838, 0x610a40 }, { 0x0840, 0x610a24 }, { 0x0844, 0x610a2c },
    { 0x0848, 0x610aa8 }, { 0x084c, 0x610ab0 }, { 0x0860, 0x610a84 }, { 0x0864, 0x610a90 },
    { 0x0868, 0x610b18 }, { 0x086c, 0x610b20 }, { 0x0870, 0x610ac8 }, { 0x0874, 0x610a38 },
    { 0x0880, 0x610a58 }, { 0x0884, 0x610a9c }, { 0x08a0, 0x610a70 }, { 0x08a4, 0x610a50 },
    { 0x08a8, 0x610ae0 }, { 0x08c0, 0x610b28 }, { 0x08c4, 0x610b30 }, { 0x08c8, 0x610b40 },
    { 0x08d4, 0x610b38 }, { 0x08d8, 0x610b48 }, { 0x08dc, 0x610b50 }, { 0x0900, 0x610a18 },
    { 0x0904, 0x610ab8 },
};

struct GWNV50Chan {
    uint32_t put, get;                  /* bytes into the push buffer */
    uint32_t asy[CH_MTHD / 4];          /* methods as sent */
    uint32_t arm[CH_MTHD / 4];          /* methods since the last UPDATE */
    uint32_t left, mthd;                /* the header being read: data words left, method */
    bool noninc;
    bool active;
};

struct GWNV50State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion mmio, bar1, bar3, io;
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;
    bool ddc_scl, ddc_sda;

    char *model;
    uint32_t boot0;
    uint32_t pd_offset;                 /* the page directory in an instance block */
    int chip;                           /* boot0 bits 20-28 */
    bool pascal;                        /* GP100 and later: five-level page tables */
    bool digital;                       /* no DAC: the monitor is on SOR 0 (DVI) */
    bool fermi;                         /* GF100 family: Fermi page tables and BARs */
    int mode;
    int ext_head, ext_wndw, ext_w, ext_h, ext_bpp, ext_fmt;
    uint64_t ext_offset;
    uint32_t ext_pitch;
    QEMUTimer vblank_timer;
    int64_t frame_start;

    uint32_t *regs;                     /* BAR0 as written (16 MB) */
    struct GWNV50Chan chan[CH_MAX];
    bool nvd;                           /* Volta and later: NVDisplay (C37D and its successors) */
    bool evo9;                          /* the GF119 display (907D and later classes) */
    int nchan, ch_base0, ch_ovly0, ch_oimm0, ch_curs0;
    bool irq_on;                        /* the interrupt as last told */
    bool no_msi;                        /* property "msi" off */
    uint32_t vfn_pend[8], vfn_en[8], vfn_top;   /* Ampere's interrupt tree */
    uint32_t chan_table;                /* PFIFO's channel table: 800000h, Fermi 3000h */
    uint32_t push_base;                 /* ... their push buffers: ctrl_base + 4, GP102 611494h */
    int pio_shift;                      /* GP102: the PIO channels' user pages are 4 further on */
    uint32_t ctrl_base;                 /* channel control: 610200h, GF119 610490h */
    int super;                          /* supervisor stage waiting for its ack (1-3), 0: none */
    bool core_stalled;                  /* UPDATE waits for the supervisors */
    uint32_t super_heads;               /* 610030h bits of the mode set */
    uint32_t dac_load;                  /* 61A00Ch as last written */
    bool debug;                         /* log the display methods (property "debug") */
    bool in_run;                        /* a push buffer is being read */
    /* PFIFO: per channel, the subchannels' classes and a method file per
     * engine class (2D, M2MF), the semaphore ctxdma */
    struct gw_fifo_chan {
        uint32_t gp_get;
        uint16_t sub_class[8];
        uint32_t m2d[0x900 / 4];
        uint32_t m2mf[0x340 / 4];
        uint32_t sem[8];                /* 10h-1Ch */
        bool busy;
        uint64_t inst, userd;           /* Kepler and later: instance block and USERD (VRAM) */
        bool userd_sys;                 /* USERD in system memory */
        uint32_t ce[0x740 / 4];         /* the copy engine's methods */
        uint32_t csem[4];               /* the C36F semaphore: address, payload */
    } *fifo;
    /* the falcons that take firmware: what it does is done here, no falcon
     * code runs */
    struct gw_falcon {
        uint32_t *dmem, *emem;          /* 64 KB and 8 KB */
        bool ls;                        /* the ACR has put its light-secure code in place */
        bool run;                       /* ... and it runs (SEC2) */
    } flcn[5];
    struct gw_fifo_chan **kchan;        /* Kepler and later: channels by number, made when bound */
    uint64_t wpr_start, wpr_end;        /* the write-protected region the ACR has set */
    int kmax;                           /* past the highest channel in use */
};

#define GW_KCHANS       4096

#define GW_FIFO_CHANS   128

/* Ampere: each runlist has its registers, 512 channels of its own and their
 * control registers; where they are is told by the engine table (22800h) */
#define GW_RUNLISTS     3
#define GW_RL_BASE      0xc00000        /* + 10000h n */
#define GW_RL_CHAN      0xc80000        /* + 1000h n */
#define GW_RL_CHANS     512
/* interrupt vectors of the virtual function's tree: the display's is fixed */
enum { VEC_SEC2 = 0x50, VEC_RL = 0x51, VEC_CE_NS = 0x60, VEC_CE = 0x64, VEC_GR = 0x68, VEC_GR_NS = 0x69,
       VEC_DISP = 4 * 32 + 26 };

/* ---- memory --------------------------------------------------------------- */

static inline uint32_t gw_reg(GWNV50State *s, uint32_t a)
{
    return s->regs[(a & (MMIO_SIZE - 1)) >> 2];
}

static inline void gw_reg_set(GWNV50State *s, uint32_t a, uint32_t v)
{
    s->regs[(a & (MMIO_SIZE - 1)) >> 2] = v;
}

static uint32_t gw_vram_rd32(GWNV50State *s, uint64_t a)
{
    if (a + 4 > s->vga.vram_size) {
        return 0;
    }
    return ldl_le_p(s->vga.vram_ptr + a);
}

static void gw_vram_wr32(GWNV50State *s, uint64_t a, uint32_t v)
{
    if (a + 4 > s->vga.vram_size) {
        return;
    }
    stl_le_p(s->vga.vram_ptr + a, v);
    memory_region_set_dirty(&s->vga.vram, a, 4);
}

static uint64_t gw_vram_rd64(GWNV50State *s, uint64_t a)
{
    return gw_vram_rd32(s, a) | (uint64_t)gw_vram_rd32(s, a + 4) << 32;
}

/* a GPU virtual address through the page tables of an instance block: the
 * physical address and its target (0 VRAM, 2 or 3 system memory); -1 if
 * nothing is mapped */
/* Fermi: the page directory at 200h of the block (its address and target
 * in one quadword), 8-byte PDEs holding the large (low half) and the
 * small page table (high half); the large pages are 128 KB, or 64 KB with
 * 100C80h bit 0; PTEs hold the address >> 8, the target in bits 32-33 */
/* Pascal and later: 49-bit addresses, page directories of 4, 512, 512 and
 * 256 entries (the last of 16 bytes: the large and the small page table, or
 * a 2 MB page), then 64 KB (32 entries) and 4 KB pages (512); an entry holds
 * the address >> 4 and the target in bits 1-2 (a directory's: 1 video
 * memory, 2 and 3 system memory; a page's: 0 video memory), a page's valid
 * bit is bit 0 */
static int gw_vm_translate_gp100(GWNV50State *s, uint64_t inst, uint64_t va, uint64_t *pa)
{
    static const struct { uint8_t shift, bits; } lev[3] = { { 47, 2 }, { 38, 9 }, { 29, 9 } };
    uint64_t t = gw_vram_rd64(s, inst + 0x200) & 0xfffffffff000ull, e, e1;
    int i;

    for (i = 0; i < 3; i++) {
        e = gw_vram_rd64(s, t + ((va >> lev[i].shift) & ((1u << lev[i].bits) - 1)) * 8);
        if (((e >> 1) & 3) != 1) {
            if ((e >> 1) & 3) {
                qemu_log_mask(LOG_UNIMP, "gw-nv50: page directory in system memory\n");
            }
            return -1;
        }
        t = (e & 0x3fffffffffff00ull) << 4;
    }
    t += ((va >> 21) & 0xff) * 16;
    e = gw_vram_rd64(s, t);
    e1 = gw_vram_rd64(s, t + 8);
    if (e & 1) {                                /* a 2 MB page */
        *pa = ((e & 0x3fffffffffff00ull) << 4) + (va & 0x1fffff);
        return (e >> 1) & 3;
    }
    if (((e1 >> 1) & 3) == 1) {
        t = gw_vram_rd64(s, ((e1 & 0x3fffffffffff00ull) << 4) + ((va >> 12) & 0x1ff) * 8);
        if (t & 1) {
            *pa = ((t & 0x3fffffffffff00ull) << 4) + (va & 0xfff);
            return (t >> 1) & 3;
        }
    }
    if (((e >> 1) & 3) == 1) {
        t = gw_vram_rd64(s, ((e & 0x3ffffffffffff0ull) << 4) + ((va >> 16) & 0x1f) * 8);
        if (t & 1) {
            *pa = ((t & 0x3fffffffffff00ull) << 4) + (va & 0xffff);
            return (t >> 1) & 3;
        }
    }
    return -1;
}

static int gw_vm_translate_gf100(GWNV50State *s, uint64_t inst, uint64_t va, uint64_t *pa)
{
    uint64_t pd = gw_vram_rd64(s, inst + 0x200), pde, pte, pt;
    bool big64 = s->chip >= 0x120 ? (pd >> 11) & 1 : gw_reg(s, 0x100c80) & 1;    /* GM20x: per instance */
    int pde_shift = big64 ? 26 : 27, lshift = big64 ? 16 : 17;

    if (pd & 3) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: page directory in system memory\n");
        return -1;
    }
    pde = gw_vram_rd64(s, (pd & 0xfffffff000ull) + (va >> pde_shift) * 8);
    if ((pde >> 32) & 3) {                      /* small pages */
        if (((pde >> 32) & 3) != 1) {
            qemu_log_mask(LOG_UNIMP, "gw-nv50: page table in system memory\n");
            return -1;
        }
        pt = (pde >> 36) << 12;
        pte = gw_vram_rd64(s, pt + ((va >> 12) & ((1u << (pde_shift - 12)) - 1)) * 8);
        if (pte & 1) {
            *pa = ((pte & 0xfffffff0ull) << 8) + (va & 0xfff);
            return (pte >> 32) & 3;
        }
    }
    if (pde & 3) {                              /* large pages */
        if ((pde & 3) != 1) {
            qemu_log_mask(LOG_UNIMP, "gw-nv50: page table in system memory\n");
            return -1;
        }
        pt = ((pde & 0xfffffff0ull) >> 4) << 12;
        pte = gw_vram_rd64(s, pt + ((va >> lshift) & ((1u << (pde_shift - lshift)) - 1)) * 8);
        if (pte & 1) {
            *pa = ((pte & 0xfffffff0ull) << 8) + (va & ((1u << lshift) - 1));
            return (pte >> 32) & 3;
        }
    }
    return -1;
}

static int gw_vm_translate(GWNV50State *s, uint64_t inst, uint64_t va, uint64_t *pa)
{
    if (s->pascal) {
        return gw_vm_translate_gp100(s, inst, va, pa);
    }
    if (s->fermi) {
        return gw_vm_translate_gf100(s, inst, va, pa);
    }
    {
    uint64_t pde = gw_vram_rd64(s, inst + s->pd_offset + (va >> 29) * 8);
    uint64_t pt, pte;
    bool small;

    if (!(pde & 1)) {
        return -1;
    }
    small = pde & 2;
    pt = pde & 0xfffffff000ull;
    if ((pde & 0xc) != 0) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: page table in system memory\n");
        return -1;
    }
    if (small) {
        pte = gw_vram_rd64(s, pt + ((va >> 12) & 0x1ffff) * 8);
        if (!(pte & 1)) {
            return -1;
        }
        /* a block of 2^n pages holds the block's address in every entry */
        *pa = (pte & 0xfffffff000ull) + (((va >> 12) & ((1u << ((pte >> 7) & 7)) - 1)) << 12) + (va & 0xfff);
    } else {
        pte = gw_vram_rd64(s, pt + ((va >> 16) & 0x1fff) * 8);
        if (!(pte & 1)) {
            return -1;
        }
        *pa = (pte & 0xffffff0000ull) + (((va >> 16) & ((1u << ((pte >> 7) & 7)) - 1)) << 16) + (va & 0xffff);
    }
    return (pte >> 4) & 3;
    }
}

/* the BAR's DMA object (1708h: BAR1, 170Ch: BAR3): virtual base and limit */
static bool gw_bar_dma(GWNV50State *s, uint32_t reg, uint64_t *base, uint64_t *limit)
{
    uint32_t v = gw_reg(s, reg), inst = gw_reg(s, 0x1704);
    uint64_t obj;

    if (!(v & 0x80000000) || !(inst & 0x40000000)) {
        return false;
    }
    obj = ((uint64_t)(inst & 0x3fffffff) << 12) + ((uint64_t)(v & 0x7fffffff) << 4);
    *limit = gw_vram_rd32(s, obj + 4) | (uint64_t)(gw_vram_rd32(s, obj + 12) >> 24) << 32;
    *base = gw_vram_rd32(s, obj + 8) | (uint64_t)(gw_vram_rd32(s, obj + 12) & 0xff) << 32;
    return true;
}

/* Fermi: an instance block per BAR (1704h: BAR1, 1714h: BAR3), virtual
 * addresses from 0 to the limit at 208h of the block */
static bool gw_bar_inst_gf100(GWNV50State *s, uint32_t reg, uint64_t *inst, uint64_t *limit)
{
    /* Turing: in the virtual function's registers */
    uint32_t v = gw_reg(s, s->chip >= 0x160 ? (reg == 0x1708 ? 0xb80f40 : 0xb80f48) : reg == 0x1708 ? 0x1704 : 0x1714);

    if (!(v & 0x80000000)) {
        return false;
    }
    *inst = (uint64_t)(v & 0x0fffffff) << 12;
    *limit = gw_vram_rd64(s, *inst + 0x208);
    return true;
}

static void gw_kf_poke(GWNV50State *s, uint64_t pa);

static uint32_t gw_bar_access(GWNV50State *s, uint32_t reg, hwaddr off, uint64_t *val, unsigned size, bool write)
{
    uint64_t base, limit, pa, inst = (uint64_t)(gw_reg(s, 0x1704) & 0x3fffffff) << 12;
    int t;
    bool ok;

    base = limit = 0;
    ok = s->fermi ? gw_bar_inst_gf100(s, reg, &inst, &limit) : gw_bar_dma(s, reg, &base, &limit);
    if (!ok || base + off > limit) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-nv50: BAR%d %08" PRIx64 ": no DMA object or past its limit (%08x %08x: %"
                      PRIx64 "-%" PRIx64 ")\n",
                      reg == 0x1708 ? 1 : 3, (uint64_t)off, gw_reg(s, 0x1704), gw_reg(s, reg), base, limit);
        if (!write) {
            *val = ~0ull;
        }
        return 0;
    }
    t = gw_vm_translate(s, inst, base + off, &pa);
    if (t < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-nv50: BAR%d %08" PRIx64 ": not mapped (VA %010" PRIx64 ", PDE %016" PRIx64 ")\n",
                      reg == 0x1708 ? 1 : 3, (uint64_t)off, base + off,
                      gw_vram_rd64(s, inst + s->pd_offset + ((base + off) >> 29) * 8));
        if (!write) {
            *val = 0;
        }
        return 0;
    }
    if (t == 0) {
        if (pa + size > s->vga.vram_size) {
            return 0;
        }
        if (write) {
            stn_le_p(s->vga.vram_ptr + pa, size, *val);
            memory_region_set_dirty(&s->vga.vram, pa, size);
            if (s->kmax && reg == 0x1708) {
                gw_kf_poke(s, pa);
            }
        } else {
            *val = ldn_le_p(s->vga.vram_ptr + pa, size);
        }
    } else {
        uint8_t b[8];

        if (write) {
            stn_le_p(b, size, *val);
            pci_dma_write(&s->dev, pa, b, size);
        } else {
            pci_dma_read(&s->dev, pa, b, size);
            *val = ldn_le_p(b, size);
        }
    }
    return 0;
}

static uint64_t gw_bar1_read(void *opaque, hwaddr addr, unsigned size)
{
    uint64_t v = 0;

    gw_bar_access(opaque, 0x1708, addr, &v, size, false);
    return v;
}

static void gw_bar1_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_bar_access(opaque, 0x1708, addr, &val, size, true);
}

static uint64_t gw_bar3_read(void *opaque, hwaddr addr, unsigned size)
{
    uint64_t v = 0;

    gw_bar_access(opaque, 0x170c, addr, &v, size, false);
    return v;
}

static void gw_bar3_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_bar_access(opaque, 0x170c, addr, &val, size, true);
}

static const MemoryRegionOps gw_bar1_ops = {
    .read = gw_bar1_read,
    .write = gw_bar1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .valid.unaligned = true,            /* split by QEMU into aligned accesses */
};

static const MemoryRegionOps gw_bar3_ops = {
    .read = gw_bar3_read,
    .write = gw_bar3_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .valid.unaligned = true,            /* split by QEMU into aligned accesses */
};

/* ---- display objects ----------------------------------------------------- */

/* the display's instance memory (610010h) */
static uint64_t gw_disp_inst(GWNV50State *s)
{
    if (s->nvd) {
        return (uint64_t)gw_reg(s, 0x610014) << 16;
    }
    return (uint64_t)(gw_reg(s, 0x610010) & ~0xfu) << 8;
}

/* a DMA object by handle in the RAMHT at the start of the display's
 * instance memory: target (0 VM, 1 VRAM, 2 and 3 system memory), base and
 * limit; false if not found */
static bool gw_ctxdma(GWNV50State *s, int chid, uint32_t handle, int *target, uint64_t *base, uint64_t *limit)
{
    uint64_t inst = gw_disp_inst(s), obj;
    int i;

    if (!handle) {
        return false;
    }
    for (i = 0; i < (s->nvd ? 0x2000 : 0x1000) / 8; i++) {
        uint32_t h = gw_vram_rd32(s, inst + i * 8), ctx = gw_vram_rd32(s, inst + i * 8 + 4);

        if (h != handle || (int)(ctx >> (s->nvd ? 25 : s->evo9 ? 27 : 28)) != chid) {
            continue;
        }
        if (s->nvd) {
            /* Volta: flags (bits 0-1: 1 video memory, 2 and 3 system
             * memory), start and limit >> 8 in 64 bits */
            obj = inst + ((ctx & 0x01fffe00) >> 9);
            *target = gw_vram_rd32(s, obj) & 3;
            *base = gw_vram_rd64(s, obj + 4) << 8;
            *limit = gw_vram_rd64(s, obj + 12) << 8 | 0xff;
            return true;
        }
        if (s->evo9) {
            /* GF119: the object's offset << 9; flags (9: video memory),
             * start >> 8, limit >> 8 */
            obj = inst + ((ctx & 0x07fffe00) >> 9);
            *target = (gw_vram_rd32(s, obj) & 0xf) == 9 ? 1 : 0;
            *base = (uint64_t)gw_vram_rd32(s, obj + 4) << 8;
            *limit = (uint64_t)gw_vram_rd32(s, obj + 8) << 8 | 0xff;
            return true;
        }
        obj = inst + ((ctx & 0x0fffc000) >> 10);
        *target = (gw_vram_rd32(s, obj) >> 16) & 3;
        *limit = gw_vram_rd32(s, obj + 4) | (uint64_t)(gw_vram_rd32(s, obj + 12) >> 24) << 32;
        *base = gw_vram_rd32(s, obj + 8) | (uint64_t)(gw_vram_rd32(s, obj + 12) & 0xff) << 32;
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "gw-nv50: channel %d: no DMA object %08x\n", chid, handle);
    return false;
}

/* a 32-bit write through a DMA object (notifiers, semaphores) */
static void gw_ctxdma_wr32(GWNV50State *s, int chid, uint32_t handle, uint32_t off, uint32_t v)
{
    uint64_t base, limit;
    int target;

    if (!gw_ctxdma(s, chid, handle, &target, &base, &limit) || base + off + 3 > limit) {
        return;
    }
    if (s->debug) {
        qemu_log("gw-nv50: ch%d DMA %08x (%d, %010" PRIx64 "-%010" PRIx64 ") +%x = %08x\n",
                 chid, handle, target, base, limit, off, v);
    }
    if (target == 1) {
        gw_vram_wr32(s, base + off, v);
    } else if (target >= 2) {
        uint8_t b[4];

        stl_le_p(b, v);
        pci_dma_write(&s->dev, base + off, b, 4);
    }
}

/* ---- display state --------------------------------------------------------- */

/* the core channel's head methods the picture needs, in the 507D and the
 * 907D/917D classes (a head's methods 400h or 300h apart) */
enum { HM_PCLK, HM_RASTER, HM_BEND, HM_BSTART, HM_OFFSET, HM_SIZE, HM_STORAGE, HM_PARAMS, HM_ISO,
       HM_CURS_CTL, HM_CURS_OFF, HM_CURS_DMA, HM_LUT_LO, HM_LUT_HI, HM_LUT_DMA, HM_NR };
static const uint16_t gw_hm507[HM_NR] = {
    0x0804, 0x0814, 0x081c, 0x0820, 0x0860, 0x0868, 0x086c, 0x0870, 0x0874,
    0x0880, 0x0884, 0, 0x0840, 0x0844, 0,
};
static const uint16_t gw_hm907[HM_NR] = {
    0x0450, 0x0414, 0x041c, 0x0420, 0x0460, 0x0468, 0x046c, 0x0470, 0x0474,
    0x0480, 0x0484, 0x048c, 0x0448, 0x044c, 0x045c,
};

/* C37D: the picture is the windows' (C37E); the head has the timings, the
 * cursor and the output LUT */
static const uint16_t gw_hmc37[HM_NR] = {
    0x200c, 0x2064, 0x206c, 0x2070, 0, 0, 0, 0, 0,
    0x209c, 0x2090, 0x2088, 0, 0, 0,
};

static uint32_t gw_head_m(GWNV50State *s, int h, int f)
{
    if (s->nvd) {
        return gw_hmc37[f] ? s->chan[CH_CORE].arm[(gw_hmc37[f] + h * 0x400) >> 2] : 0;
    }
    if (s->evo9) {
        return s->chan[CH_CORE].arm[(gw_hm907[f] + h * 0x300) >> 2];
    }
    return gw_hm507[f] ? s->chan[CH_CORE].arm[(gw_hm507[f] + h * 0x400) >> 2] : 0;
}

/* the pixel clock in kHz (507D: kHz, 907D: Hz) */
static uint32_t gw_head_khz(GWNV50State *s, int h)
{
    uint32_t v = gw_head_m(s, h, HM_PCLK);

    return s->evo9 || s->nvd ? v / 1000 : v & 0x3fffff;
}

/* the head that drives the monitor's output - DAC 0, or without DACs the
 * first SOR with an owner -, from the owner mask; -1 if none */
static int gw_out_head(GWNV50State *s)
{
    uint32_t own = 0;
    int i;

    if (s->digital) {
        for (i = 0; i < 4 && !own; i++) {
            own = s->chan[CH_CORE].arm[((s->nvd ? 0x0300 : 0x0200) + i * 0x20) >> 2] & 0xf;
        }
    } else {
        own = s->chan[CH_CORE].arm[(s->evo9 ? 0x0180 : 0x0400) >> 2] & 0xf;
    }
    return own ? ctz32(own) : -1;
}

static int gw_fmt_bpp(uint32_t fmt)
{
    switch (fmt) {
    case 0x1e: return 8;                        /* I8 */
    case 0xe9: return 15;                       /* A1R5G5B5 */
    case 0xe8: return 16;                       /* R5G6B5 */
    case 0xcf: case 0xd5: case 0xd1: return 32; /* A8R8G8B8, A8B8G8R8, A2B10G10R10 */
    case 0xe6: return 32;                       /* X8R8G8B8 */
    default: return 0;
    }
}

static void gw_switch_mode(GWNV50State *s)
{
    VGACommonState *vga = &s->vga;
    int h = gw_out_head(s), target, chid;
    uint32_t bstart, bend, handle, storage, params, size, off, pitch;
    struct GWNV50Chan *b;
    uint64_t base, limit;
    bool on = false, linear;

    if (s->nvd && h >= 0 && gw_head_khz(s, h)) {
        int w;

        /* the head's first window with a surface */
        bstart = gw_head_m(s, h, HM_BSTART);
        bend = gw_head_m(s, h, HM_BEND);
        for (w = 0; w < 8 && !on; w++) {
            b = &s->chan[1 + w];
            if (!b->active || !b->arm[0x0240 >> 2] ||
                (s->chan[CH_CORE].arm[(0x1000 + w * 0x80) >> 2] & 0xf) != h) {
                continue;
            }
            size = b->arm[0x0298 >> 2];
            storage = b->arm[0x0228 >> 2];
            params = b->arm[0x022c >> 2] & 0xff;
            s->ext_bpp = gw_fmt_bpp(params);
            if (!s->ext_bpp || !gw_ctxdma(s, 1 + w, b->arm[0x0240 >> 2], &target, &base, &limit) || target != 1) {
                continue;
            }
            /* (C67E has no layout bit: the pages' kind tells) */
            if (!((storage >> 4) & 1) && s->chip < 0x170) {
                qemu_log_mask(LOG_UNIMP, "gw-nv50: block-linear surfaces are not shown\n");
            }
            s->ext_head = h;
            s->ext_wndw = w;
            s->ext_fmt = params;
            s->ext_w = MIN(size & 0x7fff, (bstart & 0x7fff) - (bend & 0x7fff));
            s->ext_h = MIN((size >> 16) & 0x7fff, ((bstart >> 16) & 0x7fff) - ((bend >> 16) & 0x7fff));
            s->ext_pitch = (b->arm[0x0230 >> 2] & 0x1fff) << 6;
            s->ext_offset = base + ((uint64_t)b->arm[0x0260 >> 2] << 8) +
                            (uint64_t)(b->arm[0x0290 >> 2] >> 16) * s->ext_pitch +
                            (b->arm[0x0290 >> 2] & 0xffff) * DIV_ROUND_UP(s->ext_bpp, 8);
            if (s->debug) {
                qemu_log("gw-nv50: scanout head %d, window %d, %dx%d, fmt %02x, pitch %u, at %010" PRIx64 "\n", h, w,
                         s->ext_w, s->ext_h, s->ext_fmt, s->ext_pitch, s->ext_offset);
            }
            on = s->ext_w > 0 && s->ext_h > 0;
        }
    } else if (!s->nvd && h >= 0 && gw_head_khz(s, h)) {
        bstart = gw_head_m(s, h, HM_BSTART);
        bend = gw_head_m(s, h, HM_BEND);
        b = &s->chan[s->ch_base0 + h];
        chid = CH_CORE;
        if (b->active && b->arm[0x00c0 >> 2]) {
            /* the base channel's surface (507C at 800h, 907C at 400h) */
            uint32_t sm = s->evo9 ? 0x0400 : 0x0800;

            chid = s->ch_base0 + h;
            handle = b->arm[0x00c0 >> 2];
            off = b->arm[sm >> 2];
            size = b->arm[(sm + 0x08) >> 2];
            storage = b->arm[(sm + 0x0c) >> 2];
            params = b->arm[(sm + 0x10) >> 2];
        } else {
            handle = gw_head_m(s, h, HM_ISO);
            off = gw_head_m(s, h, HM_OFFSET);
            size = gw_head_m(s, h, HM_SIZE);
            storage = gw_head_m(s, h, HM_STORAGE);
            params = gw_head_m(s, h, HM_PARAMS);
        }
        /* pitch in 256-byte units: 507x bits 17:8, layout bit 20; 907x
         * bits 20:8, layout bit 24 */
        pitch = s->evo9 ? (storage >> 8) & 0x1fff : (storage >> 8) & 0x3ff;
        linear = s->evo9 ? (storage >> 24) & 1 : (storage >> 20) & 1;
        s->ext_bpp = gw_fmt_bpp((params >> 8) & 0xff);
        if (s->ext_bpp && gw_ctxdma(s, chid, handle, &target, &base, &limit) && target == 1) {
            if (!linear) {
                qemu_log_mask(LOG_UNIMP, "gw-nv50: block-linear surfaces are not shown\n");
            }
            s->ext_head = h;
            s->ext_fmt = (params >> 8) & 0xff;
            s->ext_w = MIN(size & 0x7fff, (bstart & 0x7fff) - (bend & 0x7fff));
            s->ext_h = MIN((size >> 16) & 0x7fff, ((bstart >> 16) & 0x7fff) - ((bend >> 16) & 0x7fff));
            s->ext_pitch = pitch << 8;
            s->ext_offset = base + ((uint64_t)off << 8);
            if (s->debug) {
                qemu_log("gw-nv50: scanout head %d, %dx%d, fmt %02x, pitch %u, at %010" PRIx64 "\n", h,
                         s->ext_w, s->ext_h, s->ext_fmt, s->ext_pitch, s->ext_offset);
            }
            on = s->ext_w > 0 && s->ext_h > 0;
        }
    }
    if (on) {
        if (s->mode != EXT_MODE) {
            s->mode = EXT_MODE;
            vbe_ioport_write_index(vga, 0, VBE_DISPI_INDEX_ENABLE);
            vbe_ioport_write_data(vga, 0, VBE_DISPI_DISABLED);
        }
    } else if (s->mode != VGA_MODE) {
        s->mode = VGA_MODE;
        vga->graphic_mode = -1;
    }
}

/* ---- scanout ----------------------------------------------------------------- */

/* a 907x LUT entry (16 bits a component, 14 used, biased by 6000h) */
static uint32_t gw_lut907(GWNV50State *s, int chid, uint32_t lo, uint32_t hi, uint32_t handle, unsigned i)
{
    unsigned mode = (lo >> 24) & 0xf, idx = mode >= 3 && mode <= 6 ? i * 4 : i;
    uint64_t base, limit, a;
    int target, c;
    uint32_t v = 0;

    if (!gw_ctxdma(s, chid, handle, &target, &base, &limit) || target != 1) {
        return i << 16 | i << 8 | i;
    }
    a = base + ((uint64_t)hi << 8) + idx * 8;
    if (a + 8 > s->vga.vram_size) {
        return 0;
    }
    for (c = 0; c < 3; c++) {
        int x = (int)lduw_le_p(s->vga.vram_ptr + a + c * 2) - 0x6000;

        v = v << 8 | (uint32_t)MIN(MAX(x, 0) >> 6, 255);
    }
    return v;
}

/* a half-precision number from 0 to 1 as 8 bits */
static uint32_t gw_half(uint16_t v)
{
    int e = (v >> 10) & 31;
    uint32_t m = (v & 0x3ff) | (e ? 0x400 : 0);

    return MIN(255, (uint32_t)(((uint64_t)m * 256) >> (25 - MAX(e, 1))));
}

/* a window's input LUT. C37E: 257 or 1025 entries as 907x's; C57E: 32 bytes of
 * header, 256 (DIRECT8) or 1024 entries of half-precision numbers */
static uint32_t gw_lut_nvd(GWNV50State *s, unsigned i)
{
    struct GWNV50Chan *b = &s->chan[1 + s->ext_wndw];
    uint64_t base, limit, a;
    int target;

    if (s->chip < 0x160) {
        if (!b->arm[0x02b8 >> 2]) {
            return i << 16 | i << 8 | i;
        }
        return gw_lut907(s, 1 + s->ext_wndw, (b->arm[0x02b0 >> 2] & 3) == 2 ? 3u << 24 : 0, b->arm[0x02b4 >> 2],
                         b->arm[0x02b8 >> 2], i);
    }
    if (!b->arm[0x0444 >> 2] ||
        !gw_ctxdma(s, 1 + s->ext_wndw, b->arm[0x0444 >> 2], &target, &base, &limit) || target != 1) {
        return i << 16 | i << 8 | i;
    }
    a = base + ((uint64_t)b->arm[0x0448 >> 2] << 8) + 0x20 + (((b->arm[0x0440 >> 2] >> 2) & 3) == 1 ? i : i * 4) * 8;
    if (a + 8 > s->vga.vram_size) {
        return 0;
    }
    return gw_half(lduw_le_p(s->vga.vram_ptr + a)) << 16 | gw_half(lduw_le_p(s->vga.vram_ptr + a + 2)) << 8 |
           gw_half(lduw_le_p(s->vga.vram_ptr + a + 4));
}

static uint32_t gw_lut(GWNV50State *s, int h, unsigned i)
{
    uint32_t lo = gw_head_m(s, h, HM_LUT_LO), hi = gw_head_m(s, h, HM_LUT_HI);
    uint64_t a;

    if (s->nvd) {
        return gw_lut_nvd(s, i);
    }
    if (s->evo9) {
        struct GWNV50Chan *b = &s->chan[s->ch_base0 + h];

        /* the base channel's input LUT (ENABLE = 2), else the head's output LUT */
        if (b->active && ((b->arm[0x00e0 >> 2] >> 30) & 3) == 2) {
            return gw_lut907(s, s->ch_base0 + h, b->arm[0x00e0 >> 2], b->arm[0x00e4 >> 2], b->arm[0x00fc >> 2], i);
        }
        if (lo & 0x80000000) {
            return gw_lut907(s, CH_CORE, lo, hi, gw_head_m(s, h, HM_LUT_DMA), i);
        }
        return i << 16 | i << 8 | i;
    }
    if (!(lo & 0x80000000)) {
        return i << 16 | i << 8 | i;
    }
    /* LORES: 256 entries of R, G, B, - (16 bits each, 14 used) */
    a = ((uint64_t)hi << 8) + i * 8;
    if (a + 8 > s->vga.vram_size) {
        return 0;
    }
    return (lduw_le_p(s->vga.vram_ptr + a) >> 6 & 0xff) << 16 |
           (lduw_le_p(s->vga.vram_ptr + a + 2) >> 6 & 0xff) << 8 |
           (lduw_le_p(s->vga.vram_ptr + a + 4) >> 6 & 0xff);
}

static void gw_render_line(GWNV50State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_fmt) {
    case 0x1e:
        for (x = 0; x < w; x++) {
            d[x] = 0xff000000 | gw_lut(s, s->ext_head, src[x]);
        }
        break;
    case 0xe9:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = 0xff000000 | ((p >> 10) & 31) << 19 | ((p >> 5) & 31) << 11 | (p & 31) << 3;
        }
        break;
    case 0xe8:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = 0xff000000 | (p >> 11) << 19 | ((p >> 5) & 63) << 10 | (p & 31) << 3;
        }
        break;
    case 0xd5:
        for (x = 0; x < w; x++) {
            uint32_t p = ldl_le_p(src + x * 4);
            d[x] = 0xff000000 | (p & 0xff) << 16 | (p & 0xff00) | ((p >> 16) & 0xff);
        }
        break;
    case 0xd1:
        for (x = 0; x < w; x++) {
            uint32_t p = ldl_le_p(src + x * 4);
            d[x] = 0xff000000 | ((p >> 2) & 0xff) << 16 | ((p >> 12) & 0xff) << 8 | ((p >> 22) & 0xff);
        }
        break;
    default:
        for (x = 0; x < w; x++) {
            d[x] = 0xff000000 | ldl_le_p(src + x * 4);
        }
        break;
    }
}

static void gw_cursor_line(GWNV50State *s, uint32_t *d, int y)
{
    int h = s->ext_head, cx, cy, size, x;
    uint32_t ctl = gw_head_m(s, h, HM_CURS_CTL), pos = s->chan[s->ch_curs0 + h].arm[(s->nvd ? 0x0208 : 0x0084) >> 2];
    uint64_t base = (uint64_t)gw_head_m(s, h, HM_CURS_OFF) << 8, cb, cl;
    int ct;

    if (s->evo9 || s->nvd) {
        /* 907D: the offset is into the cursor's DMA object */
        if (!gw_ctxdma(s, CH_CORE, gw_head_m(s, h, HM_CURS_DMA), &ct, &cb, &cl) || ct != 1) {
            return;
        }
        base += cb;
    }

    if (!(ctl & 0x80000000) || (!s->nvd && !((ctl >> 24) & 1)) || (s->nvd && (ctl & 0xff) != 0xcf)) {
        return;                                 /* off, or A1R5G5B5 (not used by nouveau) */
    }
    size = s->nvd ? 32 << ((ctl >> 8) & 3) : (ctl >> 26) & 1 ? 64 : 32;
    cx = (int16_t)(pos & 0xffff);
    cy = (int16_t)(pos >> 16);
    if (y < cy || y >= cy + size) {
        return;
    }
    for (x = MAX(cx, 0); x < MIN(cx + size, s->ext_w); x++) {
        uint64_t a = base + ((uint64_t)(y - cy) * size + (x - cx)) * 4;
        uint32_t p, q;
        unsigned al;

        if (a + 4 > s->vga.vram_size) {
            return;
        }
        p = ldl_le_p(s->vga.vram_ptr + a);
        al = p >> 24;
        if (!al) {
            continue;
        }
        q = d[x];
        /* premultiplied ARGB, as nouveau's cursor images are */
        d[x] = 0xff000000 |
               MIN(255, ((p >> 16) & 0xff) + ((q >> 16) & 0xff) * (255 - al) / 255) << 16 |
               MIN(255, ((p >> 8) & 0xff) + ((q >> 8) & 0xff) * (255 - al) / 255) << 8 |
               MIN(255, (p & 0xff) + (q & 0xff) * (255 - al) / 255);
    }
}

static void gw_update_ext(GWNV50State *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h, bypp = DIV_ROUND_UP(s->ext_bpp, 8);
    uint64_t need = s->ext_offset + (uint64_t)s->ext_pitch * (h - 1) + (uint64_t)w * bypp;
    bool dark = !s->digital && (s->regs[0x61a004 >> 2] & 0x40) != 0;

    if (w < 64 || h < 64 || w > 8192 || h > 8192 || need > s->vga.vram_size) {
        return;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));

        if (dark) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_render_line(s, line, s->vga.vram_ptr + s->ext_offset + (uint64_t)s->ext_pitch * y, w);
        gw_cursor_line(s, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_gfx_update(void *opaque)
{
    GWNV50State *s = opaque;

    if (s->mode == EXT_MODE) {
        gw_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_invalidate(void *opaque)
{
    GWNV50State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_text_update(void *opaque, uint32_t *chardata)
{
    GWNV50State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_gfx_ops = {
    .invalidate = gw_invalidate,
    .gfx_update = gw_gfx_update,
    .text_update = gw_text_update,
};

/* ---- timing and interrupts ------------------------------------------------------ */

static int gw_htotal(GWNV50State *s, int h) { return gw_head_m(s, h, HM_RASTER) & 0x7fff; }
static int gw_vtotal(GWNV50State *s, int h) { return (gw_head_m(s, h, HM_RASTER) >> 16) & 0x7fff; }

static int64_t gw_frame_ns(GWNV50State *s, int h)
{
    int ht = gw_htotal(s, h), vt = gw_vtotal(s, h);
    uint32_t khz = gw_head_khz(s, h);

    if (khz && ht > 8 && vt > 1) {
        int64_t ns = (int64_t)ht * vt * 1000000 / khz;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_vline(GWNV50State *s, int h, int *hpos)
{
    int vt = gw_vtotal(s, h), ht = gw_htotal(s, h);
    int64_t frame = gw_frame_ns(s, h), into;

    if (vt < 2 || ht < 2) {
        vt = 525;
        ht = 800;
    }
    into = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->frame_start) % frame;
    if (hpos) {
        *hpos = (int)((into * vt % frame) * ht / frame);
    }
    return (int)(into * vt / frame);
}

/* the line, or with MSI on a message for each time it rises (and again when the
 * driver re-arms it with something still pending) */
static void gw_irq_line(GWNV50State *s, bool on)
{
    if (msi_enabled(&s->dev)) {
        if (on && !s->irq_on) {
            msi_notify(&s->dev, 0);
        }
        s->irq_on = on;
        return;
    }
    s->irq_on = on;
    pci_set_irq(&s->dev, on);
}

static void gw_msi_rearm(GWNV50State *s)
{
    if (msi_enabled(&s->dev) && s->irq_on) {
        msi_notify(&s->dev, 0);
    }
}

static void gw_update_irq(GWNV50State *s)
{
    uint32_t pmc = 0;

    if (s->nvd) {
        /* Volta: 611EC0h: a bit a head (its events 611800h + 4 h), bit 12 the
         * supervisors and channel events (611860h; what is enabled 611C30h) */
        uint32_t top = 0;
        int h;

        for (h = 0; h < 4; h++) {
            if (gw_reg(s, 0x611800 + h * 4) & gw_reg(s, 0x611d80 + h * 4) & 7) {
                top |= 1u << h;
            }
        }
        gw_reg_set(s, 0x611c30, gw_reg(s, 0x611860) & gw_reg(s, 0x611db0));
        if (gw_reg(s, 0x611c30)) {
            top |= 0x1000;
        }
        gw_reg_set(s, 0x611ec0, top);
        if (top) {
            pmc |= 0x04000000;
        }
    } else if (s->evo9) {
        /* GF119: the summary at 610088h: channel events, errors, the
         * supervisors (bit 20), the heads' vertical blank (bit 24 + head) */
        uint32_t top = 0;
        int h;

        if (gw_reg(s, 0x61008c) & gw_reg(s, 0x610090)) {
            top |= 1;
        }
        if (gw_reg(s, 0x61009c) & gw_reg(s, 0x6100a0)) {
            top |= 2;
        }
        if (gw_reg(s, 0x6100ac) & gw_reg(s, 0x6100b0) & 7) {
            top |= 0x00100000;
        }
        for (h = 0; h < 4; h++) {
            if (gw_reg(s, 0x6100bc + h * 0x800) & gw_reg(s, 0x6100c0 + h * 0x800) & 1) {
                top |= 0x01000000u << h;
            }
        }
        gw_reg_set(s, 0x610088, top);
        if (top) {
            pmc |= 0x04000000;
        }
    } else if ((gw_reg(s, 0x610020) & gw_reg(s, 0x610028)) || (gw_reg(s, 0x610024) & gw_reg(s, 0x61002c))) {
        pmc |= 0x04000000;
    }
    if (gw_reg(s, 0x9100) & gw_reg(s, 0x9140)) {
        pmc |= 0x00100000;
    }
    if (gw_reg(s, 0x2100) & gw_reg(s, 0x2140)) {   /* PFIFO */
        pmc |= 0x00000100;
    }
    if (s->chip >= 0x132) {
        uint32_t b = s->chip >= 0x160 ? 0x840000 : 0x087000, d = gw_reg(s, b + 0x01c);

        if (gw_reg(s, b + 0x008) & gw_reg(s, b + 0x018) & d & ~(d >> 16)) {     /* SEC2 */
            pmc |= 1u << 15;
        }
    }
    if (s->chip >= 0x170) {                     /* Ampere: the tree at B81000h */
        uint32_t top = 0;
        int i;

        if (pmc & 0x04000000) {
            s->vfn_pend[VEC_DISP / 32] |= 1u << (VEC_DISP % 32);
        }
        if (pmc & (1u << 15)) {
            s->vfn_pend[VEC_SEC2 / 32] |= 1u << (VEC_SEC2 % 32);
        }
        for (i = 0; i < 8; i++) {
            gw_reg_set(s, 0xb81000 + i * 4, s->vfn_pend[i]);
            if (s->vfn_pend[i] & s->vfn_en[i]) {
                top |= 1u << (i / 2);
            }
        }
        gw_reg_set(s, 0xb81600, top);
        gw_irq_line(s, (top & s->vfn_top) != 0);
        return;
    }
    gw_reg_set(s, 0x100, pmc);
    gw_irq_line(s, pmc && (gw_reg(s, 0x140) & 1));
}

static void gw_vblank(void *opaque)
{
    GWNV50State *s = opaque;
    int h = s->mode == EXT_MODE ? s->ext_head : 0;
    uint64_t alarm;

    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (s->nvd) {
        for (int i = 0; i < 4; i++) {
            gw_reg_set(s, 0x611800 + i * 4, gw_reg(s, 0x611800 + i * 4) | 7);
        }
    } else if (s->evo9) {
        gw_reg_set(s, 0x6100bc, gw_reg(s, 0x6100bc) | 1);
        gw_reg_set(s, 0x6108bc, gw_reg(s, 0x6108bc) | 1);
    } else {
        gw_reg_set(s, 0x610024, gw_reg(s, 0x610024) | 0x4 | 0x8);
    }
    /* PTIMER alarm */
    alarm = gw_reg(s, 0x9420);
    if ((uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - alarm) < 0x80000000u) {
        gw_reg_set(s, 0x9100, gw_reg(s, 0x9100) | 1);
    }
    gw_update_irq(s);
    timer_mod(&s->vblank_timer, s->frame_start + gw_frame_ns(s, h));
}

/* ---- display channels ------------------------------------------------------- */

static void gw_chan_run(GWNV50State *s, int c);

/* the core UPDATE: supervisors if the heads' timings or the outputs
 * changed, then the armed copies and the notifier */
static void gw_core_complete(GWNV50State *s)
{
    struct GWNV50Chan *ch = &s->chan[CH_CORE];
    unsigned i, n, h;

    memcpy(ch->arm, ch->asy, sizeof(ch->arm));
    if (s->nvd) {
        /* C37D: the armed methods at 688000h (the assembly at 680000h) */
        for (i = 0x200; i < CH_MTHD; i += 4) {
            gw_reg_set(s, 0x688000 + i, ch->arm[i >> 2]);
        }
        if (ch->asy[0x020c >> 2] & 0x1000) {    /* the notifier: FINISHED */
            gw_ctxdma_wr32(s, CH_CORE, ch->asy[0x0208 >> 2], ch->asy[0x020c >> 2] & 0xff0, 2u << 30);
        }
        goto done;
    }
    if (s->evo9) {
        /* 907D: the armed methods at 640000h (the assembly at 660000h) */
        for (i = 8; i < 0x1000; i += 4) {
            gw_reg_set(s, 0x640000 + i, ch->arm[i >> 2]);
        }
        goto notify;
    }
    for (i = 0; i < ARRAY_SIZE(gw_core_base_map); i++) {
        gw_reg_set(s, gw_core_base_map[i].reg + 4, gw_reg(s, gw_core_base_map[i].reg));
    }
    for (n = 0; n < 3; n++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_dac_map); i++) {
            gw_reg_set(s, gw_core_dac_map[i].reg + n * 8 + 4, gw_reg(s, gw_core_dac_map[i].reg + n * 8));
        }
    }
    for (n = 0; n < 2; n++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_sor_map); i++) {
            gw_reg_set(s, gw_core_sor_map[i].reg + n * 8 + 4, gw_reg(s, gw_core_sor_map[i].reg + n * 8));
        }
    }
    for (n = 0; n < 3; n++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_pior_map); i++) {
            gw_reg_set(s, gw_core_pior_map[i].reg + n * 8 + 4, gw_reg(s, gw_core_pior_map[i].reg + n * 8));
        }
    }
    for (h = 0; h < 2; h++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_head_map); i++) {
            gw_reg_set(s, gw_core_head_map[i].reg + h * 0x540 + 4, gw_reg(s, gw_core_head_map[i].reg + h * 0x540));
        }
    }
notify:
    /* the notifier: COMPLETION_0 DONE */
    if (ch->asy[0x0084 >> 2] & 0x80000000) {
        gw_ctxdma_wr32(s, CH_CORE, ch->asy[0x0088 >> 2], ((ch->asy[0x0084 >> 2] >> 2) & 0x3ff) * 4, 1);
    }
done:
    s->core_stalled = false;
    gw_switch_mode(s);
    if (!s->in_run) {
        gw_chan_run(s, CH_CORE);                /* the methods after UPDATE */
    }
}

static void gw_super_raise(GWNV50State *s, int stage)
{
    if (s->debug) {
        qemu_log("gw-nv50: supervisor %d, heads %03x\n", stage, s->super_heads);
    }
    s->super = stage;
    if (s->nvd) {
        int h;

        for (h = 0; h < 4; h++) {               /* as the 907D's */
            gw_reg_set(s, 0x6107ac + h * 4, (s->super_heads >> h) & 1 ? 0x00011000 : 0);
        }
        gw_reg_set(s, 0x6107a8, s->super_heads);
        gw_reg_set(s, 0x611860, gw_reg(s, 0x611860) | (1u << (stage - 1)));
    } else if (s->evo9) {
        int h;

        /* per head: 1000h modeset, 10000h clock change */
        for (h = 0; h < 4; h++) {
            gw_reg_set(s, 0x6101d4 + h * 0x800, (s->super_heads >> h) & 0x80 ? 0x00011000 : 0);
        }
        gw_reg_set(s, 0x6100ac, gw_reg(s, 0x6100ac) | (1u << (stage - 1)));
    } else {
        gw_reg_set(s, 0x610030, s->super_heads);
        gw_reg_set(s, 0x610024, gw_reg(s, 0x610024) | (0x10u << (stage - 1)));
    }
    gw_update_irq(s);
}

static void gw_core_update(GWNV50State *s)
{
    struct GWNV50Chan *ch = &s->chan[CH_CORE];
    uint32_t heads = 0;
    int h;

    for (h = 0; h < 4 && s->nvd; h++) {
        static const uint16_t t[] = { 0x2004, 0x2008, 0x200c, 0x2064, 0x2068, 0x206c, 0x2070, 0x2074 };
        bool change = false;
        unsigned m;

        for (m = 0; m < ARRAY_SIZE(t); m++) {
            change |= ch->asy[(t[m] + h * 0x400) >> 2] != ch->arm[(t[m] + h * 0x400) >> 2];
        }
        for (m = 0; m < 8; m++) {
            uint32_t a = ch->asy[(0x0300 + m * 0x20) >> 2], r = ch->arm[(0x0300 + m * 0x20) >> 2];

            change |= ((a ^ r) & 0xff) && (((a | r) >> h) & 1);
        }
        if (change) {
            heads |= 1u << h;
        }
    }
    for (h = 0; h < 2 && s->evo9; h++) {
        bool change = false;
        unsigned m;

        /* 907D: the head's control, raster and pixel clock; the owners of
         * the DACs and SORs */
        for (m = 0x0404; m < 0x0428; m += 4) {
            change |= ch->asy[(m + h * 0x300) >> 2] != ch->arm[(m + h * 0x300) >> 2];
        }
        change |= ch->asy[(0x0450 + h * 0x300) >> 2] != ch->arm[(0x0450 + h * 0x300) >> 2];
        for (m = 0; m < 4; m++) {
            uint32_t a = ch->asy[(0x0180 + m * 0x20) >> 2], r = ch->arm[(0x0180 + m * 0x20) >> 2];

            change |= ((a ^ r) & 0xf) && (((a | r) >> h) & 1);
        }
        for (m = 0; m < 8; m++) {
            uint32_t a = ch->asy[(0x0200 + m * 0x20) >> 2], r = ch->arm[(0x0200 + m * 0x20) >> 2];

            change |= ((a ^ r) & 0xf) && (((a | r) >> h) & 1);
        }
        if (change) {
            heads |= (0x20u | 0x80u | 0x200u) << h;
        }
    }
    for (h = 0; h < 2 && !s->evo9 && !s->nvd; h++) {
        bool change = false;
        unsigned m;

        for (m = 0x0800; m < 0x0830; m += 4) {
            change |= ch->asy[(m + h * 0x400) >> 2] != ch->arm[(m + h * 0x400) >> 2];
        }
        /* an output's owner changes with the head */
        for (m = 0; m < 3; m++) {
            uint32_t a = ch->asy[(0x0400 + m * 0x80) >> 2], r = ch->arm[(0x0400 + m * 0x80) >> 2];

            change |= ((a ^ r) & 0xf) && (((a | r) >> h) & 1);
        }
        for (m = 0; m < 2; m++) {
            uint32_t a = ch->asy[(0x0600 + m * 0x40) >> 2], r = ch->arm[(0x0600 + m * 0x40) >> 2];

            change |= ((a ^ r) & 0xf) && (((a | r) >> h) & 1);
        }
        if (change) {
            heads |= (0x20u | 0x80u | 0x200u) << h;
        }
    }
    if (!heads) {
        gw_core_complete(s);
        return;
    }
    s->super_heads = heads;
    s->core_stalled = true;
    gw_super_raise(s, 1);
}

/* the supervisor's acknowledgement (610030h = 80000000h) */
static void gw_super_ack(GWNV50State *s)
{
    if (!s->super) {
        return;
    }
    if (s->super == 2) {
        /* the new timings are in effect from the second stage on */
        s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    if (s->super < 3) {
        gw_super_raise(s, s->super + 1);
        return;
    }
    s->super = 0;
    gw_reg_set(s, s->nvd ? 0x6107a8 : s->evo9 ? 0x6101d0 : 0x610030, 0);
    gw_core_complete(s);
}

static void gw_core_mthd(GWNV50State *s, uint32_t mthd, uint32_t data)
{
    struct GWNV50Chan *ch = &s->chan[CH_CORE];
    unsigned i, n;

    if (mthd >= (s->nvd ? CH_MTHD : 0x1000)) {
        return;
    }
    ch->asy[mthd >> 2] = data;
    if (s->nvd) {
        gw_reg_set(s, 0x680000 + mthd, data);
        if (mthd == 0x0200) {                   /* UPDATE */
            gw_core_update(s);
        }
        return;
    }
    if (s->evo9) {
        gw_reg_set(s, 0x660000 + mthd, data);
        goto special;
    }
    for (i = 0; i < ARRAY_SIZE(gw_core_base_map); i++) {
        if (mthd == gw_core_base_map[i].mthd) {
            gw_reg_set(s, gw_core_base_map[i].reg, data);
        }
    }
    for (n = 0; n < 3; n++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_dac_map); i++) {
            if (mthd == gw_core_dac_map[i].mthd + n * 0x80) {
                gw_reg_set(s, gw_core_dac_map[i].reg + n * 8, data);
            }
        }
        for (i = 0; i < ARRAY_SIZE(gw_core_pior_map); i++) {
            if (mthd == gw_core_pior_map[i].mthd + n * 0x40) {
                gw_reg_set(s, gw_core_pior_map[i].reg + n * 8, data);
            }
        }
    }
    for (n = 0; n < 2; n++) {
        for (i = 0; i < ARRAY_SIZE(gw_core_sor_map); i++) {
            if (mthd == gw_core_sor_map[i].mthd + n * 0x40) {
                gw_reg_set(s, gw_core_sor_map[i].reg + n * 8, data);
            }
        }
        for (i = 0; i < ARRAY_SIZE(gw_core_head_map); i++) {
            if (mthd == gw_core_head_map[i].mthd + n * 0x400) {
                gw_reg_set(s, gw_core_head_map[i].reg + n * 0x540, data);
            }
        }
    }
special:
    switch (mthd) {
    case 0x0080:                                /* UPDATE */
        gw_core_update(s);
        break;
    case 0x008c:                                /* GET_CAPABILITIES: 507D CAPABILITIES_1, 907D _4 DONE */
        if (ch->asy[0x0084 >> 2] & 0x80000000) {
            gw_ctxdma_wr32(s, CH_CORE, ch->asy[0x0088 >> 2],
                           ((ch->asy[0x0084 >> 2] >> 2) & 0x3ff) * 4 + (s->evo9 ? 16 : 4), 1);
        }
        break;
    }
}

static void gw_base_mthd(GWNV50State *s, int c, uint32_t mthd, uint32_t data)
{
    struct GWNV50Chan *ch = &s->chan[c];

    if (mthd >= 0x1000) {
        return;
    }
    ch->asy[mthd >> 2] = data;
    if (s->nvd) {
        if (mthd != 0x0200) {
            return;
        }
        memcpy(ch->arm, ch->asy, 0x1000);       /* C37E: semaphore, notifier (BEGUN) */
        if (ch->asy[0x0218 >> 2]) {
            gw_ctxdma_wr32(s, c, ch->asy[0x0218 >> 2], ch->asy[0x020c >> 2] & 0xff0, ch->asy[0x0214 >> 2]);
        }
        if (ch->asy[0x021c >> 2]) {
            gw_ctxdma_wr32(s, c, ch->asy[0x021c >> 2], ch->asy[0x0220 >> 2] & 0xff0, 1u << 30);
        }
        gw_switch_mode(s);
        return;
    }
    if (mthd != 0x0080) {
        return;
    }
    /* UPDATE: the new surface from the next frame; the semaphore release
     * and the notifier (BEGUN) at once */
    memcpy(ch->arm, ch->asy, sizeof(ch->arm));
    if (ch->asy[0x0094 >> 2]) {
        gw_ctxdma_wr32(s, c, ch->asy[0x0094 >> 2], (ch->asy[0x0088 >> 2] & 0xfff) & ~3u, ch->asy[0x0090 >> 2]);
    }
    if (ch->asy[0x00a4 >> 2]) {
        gw_ctxdma_wr32(s, c, ch->asy[0x00a4 >> 2], ((ch->asy[0x00a0 >> 2] >> 2) & 0x3ff) * 4, 1u << 30);
    }
    gw_switch_mode(s);
}

/* a push buffer word */
static uint32_t gw_pb_rd(GWNV50State *s, int target, uint64_t a)
{
    uint8_t b[4];

    if (target == 1) {
        return gw_vram_rd32(s, a);
    }
    pci_dma_read(&s->dev, a, b, 4);
    return ldl_le_p(b);
}

/* ---- PFIFO -------------------------------------------------------------- */

/* bytes in a channel's address space (the instance block's page tables) */
static bool gw_vm_rw(GWNV50State *s, uint64_t inst, uint64_t va, void *buf, uint32_t n, bool write)
{
    uint8_t *b = buf;

    while (n) {
        uint32_t k = MIN(n, 0x1000 - (uint32_t)(va & 0xfff));
        uint64_t pa;
        int t = gw_vm_translate(s, inst, va, &pa);

        if (t < 0) {
            qemu_log_mask(LOG_GUEST_ERROR, "gw-nv50: channel address %" PRIx64 " not mapped\n", va);
            if (!write) {
                memset(b, 0, k);
            }
        } else if (t == 0) {
            if (pa + k <= s->vga.vram_size) {
                if (write) {
                    memcpy(s->vga.vram_ptr + pa, b, k);
                    memory_region_set_dirty(&s->vga.vram, pa, k);
                } else {
                    memcpy(b, s->vga.vram_ptr + pa, k);
                }
            }
        } else if (write) {
            pci_dma_write(&s->dev, pa, b, k);
        } else {
            pci_dma_read(&s->dev, pa, b, k);
        }
        va += k;
        b += k;
        n -= k;
    }
    return true;
}

static uint32_t gw_vm_rd32(GWNV50State *s, uint64_t inst, uint64_t va)
{
    uint8_t b[4];

    gw_vm_rw(s, inst, va, b, 4, false);
    return ldl_le_p(b);
}

static void gw_vm_wr32(GWNV50State *s, uint64_t inst, uint64_t va, uint32_t v)
{
    uint8_t b[4];

    stl_le_p(b, v);
    gw_vm_rw(s, inst, va, b, 4, true);
}

static int gw_2d_cpp(uint32_t fmt)
{
    switch (fmt) {
    case 0xf3: case 0x1c: case 0x1d:            /* Y8 */
        return 1;
    case 0xe8: case 0xe9: case 0xf8: case 0xfb: case 0xfc: case 0xee:   /* 16 bits */
        return 2;
    }
    return 4;
}

/* 2D: the destination (or source, src true) surface: address, pitch */
static bool gw_2d_surf(struct gw_fifo_chan *c, bool src, uint64_t *addr, uint32_t *pitch, int *cpp)
{
    const uint32_t *m = c->m2d;
    uint32_t b = src ? 0x230 : 0x200;

    if (!(m[(b + 4) >> 2] & 1)) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: 2D block-linear surface\n");
        return false;
    }
    *cpp = gw_2d_cpp(m[b >> 2]);
    *pitch = m[(b + 0x14) >> 2];
    *addr = ((uint64_t)(m[(b + 0x20) >> 2] & 0xff) << 32) | m[(b + 0x24) >> 2];
    return true;
}

static void gw_2d_rect(GWNV50State *s, uint64_t inst, struct gw_fifo_chan *c)
{
    const uint32_t *m = c->m2d;
    int32_t x0 = m[0x600 >> 2], y0 = m[0x604 >> 2], x1 = m[0x608 >> 2], y1 = m[0x60c >> 2], y;
    uint32_t pitch, color = m[0x588 >> 2], w = m[0x218 >> 2], h = m[0x21c >> 2];
    uint64_t addr;
    uint8_t *row;
    int cpp, i;

    if ((m[0x580 >> 2] & 7) != 4 || !gw_2d_surf(c, false, &addr, &pitch, &cpp)) {
        return;
    }
    x0 = MAX(x0, 0);
    y0 = MAX(y0, 0);
    x1 = MIN(x1, (int32_t)w);
    y1 = MIN(y1, (int32_t)h);
    if (x1 <= x0 || y1 <= y0 || x1 - x0 > 16384) {
        return;
    }
    row = g_malloc((x1 - x0) * cpp);
    for (i = 0; i < x1 - x0; i++) {
        if (cpp == 4) {
            stl_le_p(row + i * 4, color);
        } else if (cpp == 2) {
            stw_le_p(row + i * 2, color);
        } else {
            row[i] = color;
        }
    }
    for (y = y0; y < y1; y++) {
        gw_vm_rw(s, inst, addr + (uint64_t)y * pitch + x0 * cpp, row, (x1 - x0) * cpp, true);
    }
    g_free(row);
}

/* PIXELS_FROM_MEMORY at 1:1 (the source read whole first: overlaps copy right) */
static void gw_2d_blit(GWNV50State *s, uint64_t inst, struct gw_fifo_chan *c)
{
    const uint32_t *m = c->m2d;
    int32_t dx = m[0x8b0 >> 2], dy = m[0x8b4 >> 2], w = m[0x8b8 >> 2], h = m[0x8bc >> 2];
    int32_t sx = m[0x8d4 >> 2], sy = m[0x8dc >> 2], y;
    uint32_t dpitch, spitch;
    uint64_t daddr, saddr;
    int cpp, scpp;
    uint8_t *buf;

    if (!gw_2d_surf(c, false, &daddr, &dpitch, &cpp) || !gw_2d_surf(c, true, &saddr, &spitch, &scpp) ||
        w <= 0 || h <= 0 || w > 16384 || h > 16384 || dx < 0 || dy < 0 || sx < 0 || sy < 0 ||
        cpp != scpp) {
        return;
    }
    if (m[0x8c4 >> 2] != 1 || m[0x8cc >> 2] != 1) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: scaled 2D blit\n");
    }
    buf = g_malloc((size_t)w * h * cpp);
    for (y = 0; y < h; y++) {
        gw_vm_rw(s, inst, saddr + (uint64_t)(sy + y) * spitch + sx * cpp, buf + (size_t)y * w * cpp, w * cpp,
                 false);
    }
    for (y = 0; y < h; y++) {
        gw_vm_rw(s, inst, daddr + (uint64_t)(dy + y) * dpitch + dx * cpp, buf + (size_t)y * w * cpp, w * cpp,
                 true);
    }
    g_free(buf);
}

/* M2MF: LINE_COUNT lines of LINE_LENGTH_IN bytes, pitch layouts */
static void gw_m2mf_copy(GWNV50State *s, uint64_t inst, struct gw_fifo_chan *c)
{
    const uint32_t *m = c->m2mf;
    uint64_t in = ((uint64_t)(m[0x238 >> 2] & 0xff) << 32) | m[0x30c >> 2];
    uint64_t out = ((uint64_t)(m[0x23c >> 2] & 0xff) << 32) | m[0x310 >> 2];
    uint32_t len = m[0x31c >> 2], n = m[0x320 >> 2], i;
    uint8_t *buf;

    if (!(m[0x200 >> 2] & 1) || !(m[0x21c >> 2] & 1)) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: M2MF block-linear copy\n");
        return;
    }
    if (!len || len > 16 * MiB) {
        return;
    }
    buf = g_malloc(len);
    for (i = 0; i < n; i++) {
        gw_vm_rw(s, inst, in + (uint64_t)i * m[0x314 >> 2], buf, len, false);
        gw_vm_rw(s, inst, out + (uint64_t)i * m[0x318 >> 2], buf, len, true);
    }
    g_free(buf);
}

/* the class an object handle stands for in the channel's RAMHT (0: none) */
static uint32_t gw_ramht_class(GWNV50State *s, uint64_t inst, uint32_t ramht, uint32_t handle)
{
    uint64_t base = inst + ((uint64_t)(ramht & 0x00ffffff) << 4);
    uint32_t n = 1u << (((ramht >> 27) & 0x1f) + 9), i;

    for (i = 0; i < n; i++) {
        uint32_t ctx = gw_vram_rd32(s, base + i * 8 + 4);

        if (ctx && gw_vram_rd32(s, base + i * 8) == handle) {
            return gw_vram_rd32(s, inst + ((uint64_t)(ctx & 0xfffff) << 4)) & 0xffff;
        }
    }
    return 0;
}

static void gw_fifo_mthd(GWNV50State *s, int chid, uint64_t inst, uint32_t ramht, int subc, uint32_t mthd,
                         uint32_t data)
{
    struct gw_fifo_chan *c = &s->fifo[chid];

    if (mthd == 0) {                            /* SET_OBJECT */
        c->sub_class[subc] = gw_ramht_class(s, inst, ramht, data);
        return;
    }
    if (mthd < 0x100) {                         /* the channel's own methods */
        if (mthd >= 0x10 && mthd <= 0x1c) {
            c->sem[(mthd - 0x10) >> 2] = data;
            if (mthd == 0x1c && (data & 7) == 2) {     /* SEMAPHORED RELEASE: the payload */
                gw_vm_wr32(s, inst, ((uint64_t)(c->sem[0] & 0xff) << 32) | c->sem[1], c->sem[2]);
            }
        } else if (mthd == 0x20) {              /* NON_STALLED_INTERRUPT */
            gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) | 0x40000000);
            gw_update_irq(s);
        }
        return;
    }
    switch (c->sub_class[subc]) {
    case 0x502d:
        if (mthd < 0x900) {
            c->m2d[mthd >> 2] = data;
        }
        if (mthd == 0x60c) {
            gw_2d_rect(s, inst, c);
        } else if (mthd == 0x8dc) {
            gw_2d_blit(s, inst, c);
        }
        break;
    case 0x5039:
        if (mthd < 0x340) {
            c->m2mf[mthd >> 2] = data;
        }
        if (mthd == 0x328) {
            gw_m2mf_copy(s, inst, c);
        }
        break;
    default:                                    /* 3D, compute, ...: taken, not drawn */
        break;
    }
}

/* ---- the channels of Kepler and later ---- */

/* CE: LAUNCH_DMA. Pitch layout; with REMAP_ENABLE a line holds elements of
 * NUM_DST components, each from a source component or a constant */
static void gw_ce_launch(GWNV50State *s, uint64_t inst, struct gw_fifo_chan *c, uint32_t launch)
{
    const uint32_t *m = c->ce;
    uint64_t in = ((uint64_t)(m[0x400 >> 2] & 0x1ffff) << 32) | m[0x404 >> 2];
    uint64_t out = ((uint64_t)(m[0x408 >> 2] & 0x1ffff) << 32) | m[0x40c >> 2];
    uint32_t len = m[0x418 >> 2], n = (launch >> 9) & 1 ? m[0x41c >> 2] : 1, i, j, k;
    int64_t pin = (int32_t)m[0x410 >> 2], pout = (int32_t)m[0x414 >> 2];
    uint32_t remap = m[0x708 >> 2], sem = (launch >> 3) & 3;

    if ((launch & 3) && len && n) {
        if (!((launch >> 7) & 1) || !((launch >> 8) & 1)) {
            qemu_log_mask(LOG_UNIMP, "gw-nv50: CE block-linear copy\n");
        } else if (!((launch >> 10) & 1)) {
            uint8_t *buf = g_malloc(MIN(len, 16 * MiB));

            for (i = 0; i < n && len <= 16 * MiB; i++) {
                gw_vm_rw(s, inst, in + i * pin, buf, len, false);
                gw_vm_rw(s, inst, out + i * pout, buf, len, true);
            }
            g_free(buf);
        } else {
            uint32_t cs = ((remap >> 16) & 3) + 1, ns = ((remap >> 20) & 3) + 1, nd = ((remap >> 24) & 3) + 1;
            uint32_t sb = cs * ns, db = cs * nd;
            bool src = false;
            uint8_t *a, *b, cst[2][4];

            if (len > 4 * MiB) {
                return;
            }
            stl_le_p(cst[0], m[0x700 >> 2]);
            stl_le_p(cst[1], m[0x704 >> 2]);
            for (k = 0; k < nd; k++) {
                src |= ((remap >> (k * 4)) & 7) < 4;
            }
            a = g_malloc0((size_t)len * sb);
            b = g_malloc0((size_t)len * db);
            for (i = 0; i < n; i++) {
                if (src) {
                    gw_vm_rw(s, inst, in + i * pin, a, len * sb, false);
                }
                gw_vm_rw(s, inst, out + i * pout, b, len * db, false);          /* NO_WRITE keeps */
                for (j = 0; j < len; j++) {
                    for (k = 0; k < nd; k++) {
                        uint32_t f = (remap >> (k * 4)) & 7;

                        if (f < 4) {
                            memcpy(b + j * db + k * cs, a + j * sb + MIN(f, ns - 1) * cs, cs);
                        } else if (f < 6) {
                            memcpy(b + j * db + k * cs, cst[f - 4], cs);
                        }
                    }
                }
                gw_vm_rw(s, inst, out + i * pout, b, len * db, true);
            }
            g_free(a);
            g_free(b);
        }
    }
    if (sem) {                                  /* one word, or four with the time */
        uint64_t a = ((uint64_t)(m[0x240 >> 2] & 0x1ffff) << 32) | m[0x244 >> 2];

        gw_vm_wr32(s, inst, a, m[0x248 >> 2]);
        if (sem == 2) {
            uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            gw_vm_wr32(s, inst, a + 4, 0);
            gw_vm_wr32(s, inst, a + 8, (uint32_t)ns);
            gw_vm_wr32(s, inst, a + 12, (uint32_t)(ns >> 32));
        }
    }
    if ((launch >> 5) & 3) {
        gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) | 0x80000000);
        gw_update_irq(s);
    }
}

/* the host's semaphore (906F: SEMAPHOREA-D, C36F: SEM_*) */
static void gw_host_sem(GWNV50State *s, uint64_t inst, uint64_t a, uint32_t payload, int op, bool time)
{
    uint32_t v;

    if (op == 2) {
        gw_vm_wr32(s, inst, a, payload);
        if (time) {
            uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            gw_vm_wr32(s, inst, a + 4, 0);
            gw_vm_wr32(s, inst, a + 8, (uint32_t)ns);
            gw_vm_wr32(s, inst, a + 12, (uint32_t)(ns >> 32));
        }
        return;
    }
    v = gw_vm_rd32(s, inst, a);
    if (op == 1 ? v != payload : (int32_t)(v - payload) < 0) {
        qemu_log_mask(LOG_UNIMP, "gw-nv50: host semaphore %010" PRIx64 " %08x waits for %08x: not waited\n",
                      a, v, payload);
    }
}

static void gw_kf_mthd(GWNV50State *s, struct gw_fifo_chan *c, int subc, uint32_t mthd, uint32_t data)
{
    uint64_t inst = c->inst;

    if (mthd == 0) {                            /* SET_OBJECT: the class itself */
        c->sub_class[subc] = data & 0xffff;
        return;
    }
    if (mthd < 0x100) {
        switch (mthd) {
        case 0x10: case 0x14: case 0x18:
            c->sem[(mthd - 0x10) >> 2] = data;
            break;
        case 0x1c:
            gw_host_sem(s, inst, ((uint64_t)(c->sem[0] & 0x1ffff) << 32) | c->sem[1], c->sem[2],
                        (data & 0x1f) == 1 ? 1 : (data & 0x1f) == 2 ? 2 : 4, !((data >> 24) & 1));
            break;
        case 0x20:                              /* NON_STALL_INTERRUPT */
            if (s->chip >= 0x170) {
                int v = gw_vram_rd32(s, inst + 0xf8) & 0xfff;

                s->vfn_pend[(v / 32) & 7] |= 1u << (v % 32);
                gw_update_irq(s);
                break;
            }
            gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) | 0x80000000);
            gw_update_irq(s);
            break;
        case 0x5c: case 0x60: case 0x64: case 0x68:
            c->csem[(mthd - 0x5c) >> 2] = data;
            break;
        case 0x6c:                              /* SEM_EXECUTE: 0 acquire, 1 release, 2.. the others */
            gw_host_sem(s, inst, ((uint64_t)(c->csem[1] & 0x1ffffff) << 32) | c->csem[0], c->csem[2],
                        (data & 7) == 0 ? 1 : (data & 7) == 1 ? 2 : 4, (data >> 25) & 1);
            break;
        }
        return;
    }
    if (c->sub_class[subc] == 0x9039 || c->sub_class[subc] == 0x90b5) {     /* Fermi's copy classes */
        static const uint16_t m[2][8] = {       /* source, destination, pitches, line, lines */
            { 0x30c, 0x310, 0x238, 0x23c, 0x314, 0x318, 0x31c, 0x320 },
            { 0x30c, 0x310, 0x314, 0x318, 0x31c, 0x320, 0x324, 0x328 } };
        const uint16_t *o = m[c->sub_class[subc] == 0x90b5];

        if (mthd < 0x340) {
            c->m2mf[mthd >> 2] = data;
        }
        if (mthd == 0x300) {
            uint64_t sa = (uint64_t)(c->m2mf[o[0] >> 2] & 0xff) << 32 | c->m2mf[o[1] >> 2];
            uint64_t da = (uint64_t)(c->m2mf[o[2] >> 2] & 0xff) << 32 | c->m2mf[o[3] >> 2];
            uint32_t w = c->m2mf[o[6] >> 2], h = c->m2mf[o[7] >> 2], y;
            uint8_t *b = g_malloc(w + 1);

            if ((data & 0x110) != 0x110) {
                qemu_log_mask(LOG_UNIMP, "gw-nv50: %04x: block-linear copy\n", c->sub_class[subc]);
            }
            for (y = 0; y < h && w; y++) {
                gw_vm_rw(s, inst, sa + (int64_t)(int32_t)c->m2mf[o[4] >> 2] * y, b, w, false);
                gw_vm_rw(s, inst, da + (int64_t)(int32_t)c->m2mf[o[5] >> 2] * y, b, w, true);
            }
            g_free(b);
        }
        return;
    }
    switch (c->sub_class[subc] & 0xff) {
    case 0xb5:
        if (mthd < 0x740) {
            c->ce[mthd >> 2] = data;
        }
        if (mthd == 0x300) {
            gw_ce_launch(s, inst, c, data);
        }
        break;
    case 0x2d:
        if (mthd < 0x900) {
            c->m2d[mthd >> 2] = data;
        }
        if (mthd == 0x60c) {
            gw_2d_rect(s, inst, c);
        } else if (mthd == 0x8dc) {
            gw_2d_blit(s, inst, c);
        }
        break;
    default:                                    /* 3D, compute, inline upload: taken, not drawn */
        break;
    }
}

static uint32_t gw_userd_rd(GWNV50State *s, struct gw_fifo_chan *c, uint32_t o)
{
    uint8_t b[4];

    if (!c->userd_sys) {
        return gw_vram_rd32(s, c->userd + o);
    }
    pci_dma_read(&s->dev, c->userd + o, b, 4);
    return ldl_le_p(b);
}

static void gw_userd_wr(GWNV50State *s, struct gw_fifo_chan *c, uint32_t o, uint32_t v)
{
    uint8_t b[4];

    if (!c->userd_sys) {
        gw_vram_wr32(s, c->userd + o, v);
        return;
    }
    stl_le_p(b, v);
    pci_dma_write(&s->dev, c->userd + o, b, 4);
}

static void gw_kf_run(GWNV50State *s, int chid)
{
    struct gw_fifo_chan *c = chid < GW_KCHANS ? s->kchan[chid] : NULL;
    uint64_t gp, last = 0;
    uint32_t put, n;

    if (!c || !c->inst || c->busy ||
        !(s->chip >= 0x170 ? gw_reg(s, GW_RL_CHAN + chid / GW_RL_CHANS * 0x1000 + chid % GW_RL_CHANS * 4) & 2 :
                             gw_reg(s, s->chan_table + 4 + chid * 8) & 1)) {
        return;
    }
    c->busy = true;
    gp = gw_vram_rd32(s, c->inst + 0x48) | ((uint64_t)(gw_vram_rd32(s, c->inst + 0x4c) & 0xffff) << 32);
    n = 1u << ((gw_vram_rd32(s, c->inst + 0x4c) >> 16) & 0x1f);
    put = gw_userd_rd(s, c, 0x8c) & (n - 1);
    while (c->gp_get != put) {
        uint32_t lo = gw_vm_rd32(s, c->inst, gp + c->gp_get * 8);
        uint32_t hi = gw_vm_rd32(s, c->inst, gp + c->gp_get * 8 + 4);
        uint64_t a = (lo & ~3u) | ((uint64_t)(hi & 0xff) << 32);
        uint32_t len = (hi >> 10) & 0x1fffff, i = 0;

        while (i < len) {
            uint32_t h = gw_vm_rd32(s, c->inst, a + i * 4), cnt = (h >> 16) & 0x1fff;
            uint32_t mthd = (h & 0xfff) << 2, k;
            int op = h >> 29, subc = (h >> 13) & 7;

            i++;
            if (op == 4) {                      /* immediate data */
                gw_kf_mthd(s, c, subc, mthd, cnt);
                continue;
            }
            if (op != 1 && op != 3 && op != 5) {
                if (h) {
                    qemu_log_mask(LOG_UNIMP, "gw-nv50: push buffer header %08x\n", h);
                }
                continue;
            }
            for (k = 0; k < cnt && i < len; k++, i++) {
                gw_kf_mthd(s, c, subc, mthd, gw_vm_rd32(s, c->inst, a + i * 4));
                if (op == 1 || (op == 5 && !k)) {
                    mthd += 4;
                }
            }
        }
        last = a + (uint64_t)len * 4;
        c->gp_get = (c->gp_get + 1) & (n - 1);
    }
    gw_userd_wr(s, c, 0x88, c->gp_get);         /* GP_GET, GET, TOP_LEVEL_GET */
    if (last) {
        gw_userd_wr(s, c, 0x44, (uint32_t)last);
        gw_userd_wr(s, c, 0x60, (uint32_t)(last >> 32));
        gw_userd_wr(s, c, 0x58, (uint32_t)last);
        gw_userd_wr(s, c, 0x5c, (uint32_t)(last >> 32) | 0x80000000u);
    }
    c->busy = false;
}

/* the channel table: 800000h (Fermi 3000h) + 8 n the instance block, + 4 the control */
static void gw_kf_table(GWNV50State *s, uint32_t a, uint32_t v)
{
    int chid = (a - s->chan_table) >> 3;
    struct gw_fifo_chan *c = s->kchan[chid];
    uint32_t old = gw_reg(s, a);

    if (!(a & 4)) {
        gw_reg_set(s, a, v);
        if (v & 0x80000000) {
            if (!c) {
                c = s->kchan[chid] = g_new0(struct gw_fifo_chan, 1);
            } else {
                memset(c, 0, sizeof(*c));
            }
            c->inst = (uint64_t)(v & 0x0fffffff) << 12;
            s->kmax = MAX(s->kmax, chid + 1);
        } else if (c) {
            c->inst = 0;
        }
        return;
    }
    if (s->chip >= 0xe0)                        /* Fermi: bit 0 itself */
    v = (v & 0x400) ? v | 1 : (v & 0x800) ? v & ~1u : (v & ~1u) | (old & 1);
    gw_reg_set(s, a, v & ~0xc00u);
    if (c && c->inst && (v & 1) && !(old & 1)) {
        uint32_t lo = gw_vram_rd32(s, c->inst + 0x08);

        c->userd = (lo & ~0x1ffu) | (uint64_t)(gw_vram_rd32(s, c->inst + 0x0c) & 0xff) << 32;
        c->userd_sys = (lo & 3) >= 2;
        c->gp_get = gw_userd_rd(s, c, 0x88);
        gw_kf_run(s, chid);
    }
}

/* Ampere: a runlist: 16 bytes a channel (USERD, instance block and number) or a group */
static void gw_rl_commit(GWNV50State *s, int rl, uint32_t count)
{
    uint32_t b = GW_RL_BASE + rl * 0x10000, i;
    uint64_t a = gw_reg(s, b + 0x80) | (uint64_t)(gw_reg(s, b + 0x84) & 0xff) << 32;

    for (i = 0; i < count && i < 2 * GW_RL_CHANS; i++, a += 16) {
        uint32_t lo = gw_vram_rd32(s, a), in = gw_vram_rd32(s, a + 8);
        int k = rl * GW_RL_CHANS + (in & (GW_RL_CHANS - 1));
        uint64_t inst = (in & ~0xfffu) | (uint64_t)(gw_vram_rd32(s, a + 12) & 0xff) << 32;
        struct gw_fifo_chan *c;

        if (lo & 1) {                           /* a group */
            continue;
        }
        c = s->kchan[k];
        if (!c) {
            c = s->kchan[k] = g_new0(struct gw_fifo_chan, 1);
        }
        if (c->inst != inst) {
            memset(c, 0, sizeof(*c));
            c->inst = inst;
            c->userd = (lo & ~0x1ffu) | (uint64_t)(gw_vram_rd32(s, a + 4) & 0xff) << 32;
            c->gp_get = gw_userd_rd(s, c, 0x88);
            s->kmax = MAX(s->kmax, k + 1);
        }
    }
}

/* Ampere: the runlists' registers and the channels' control */
static bool gw_rl_wr(GWNV50State *s, uint32_t a, uint32_t v)
{
    int rl;

    if (a >= GW_RL_CHAN && a < GW_RL_CHAN + GW_RUNLISTS * 0x1000) {
        int k = (a - GW_RL_CHAN) / 0x1000 * GW_RL_CHANS + ((a & 0xfff) >> 2) % GW_RL_CHANS;

        gw_reg_set(s, a, v == 2 ? 2 : 0);       /* 2 enable, 3 disable, ~0 clear */
        if (v == 0xffffffff && s->kchan[k]) {
            s->kchan[k]->inst = 0;
        }
        return true;
    }
    if (a < GW_RL_BASE || a >= GW_RL_BASE + GW_RUNLISTS * 0x10000) {
        return false;
    }
    rl = (a - GW_RL_BASE) >> 16;
    switch (a & 0xffff) {
    case 0x088:
        gw_reg_set(s, a, v);
        gw_rl_commit(s, rl, v);
        return true;
    case 0x090:                                 /* the internal doorbell */
        gw_kf_run(s, rl * GW_RL_CHANS + (v & (GW_RL_CHANS - 1)));
        return true;
    case 0x098:                                 /* preemption: done at once */
        return true;
    case 0x100:                                 /* events: W1C */
        gw_reg_set(s, a, gw_reg(s, a) & ~v);
        return true;
    }
    gw_reg_set(s, a, v);
    return true;
}

/* a CPU write to video memory through BAR1: a channel's GP_PUT? */
static void gw_kf_poke(GWNV50State *s, uint64_t pa)
{
    int i;

    if (s->chip >= 0x140 || (pa & 0x1ff) != 0x8c) {     /* Volta and later wait for the doorbell */
        return;
    }
    for (i = 0; i < s->kmax; i++) {
        if (s->kchan[i] && s->kchan[i]->inst && s->kchan[i]->userd + 0x8c == pa) {
            gw_kf_run(s, i);
            return;
        }
    }
}

/* ---- falcons and their firmware (GM20x and later) ----------------------------------------
 *
 * The driver loads NVIDIA's signed code; the falcons do not run it here. What
 * it does for the driver is done instead: the ACR (heavy-secure, on the PMU,
 * SEC2 or GSP falcon) locks the write-protected region, copies its shadow
 * there and puts the light-secure code of SEC2, FECS and GPCCS in place; SEC2
 * then answers its command queue; FECS keeps the current channel and names
 * the sizes of the context images. nouveau's own FECS code (Fermi to GM107)
 * is stood in for the same way. */

enum { FL_PMU, FL_SEC2, FL_FECS, FL_GPCCS, FL_GSP };

#define GW_GR_CTX_SIZE  0x40000         /* the context image: any size does */

static uint32_t gw_flcn_base(GWNV50State *s, int f)
{
    static const uint32_t base[] = { 0x10a000, 0x087000, 0x409000, 0x41a000, 0x110000 };

    return f == FL_SEC2 && s->chip >= 0x160 ? 0x840000 : base[f];
}

static int gw_flcn_of(GWNV50State *s, uint32_t a)
{
    int f;

    if (s->chip < 0xc0) {
        return -1;
    }
    for (f = 0; f < ARRAY_SIZE(s->flcn); f++) {
        if ((a & ~0xfffu) == gw_flcn_base(s, f)) {
            return f == FL_PMU && s->chip < 0x120 ? -1 : f;
        }
    }
    return -1;
}

static uint32_t gw_flcn_dmem(GWNV50State *s, int f, uint32_t o)
{
    if (o >= 0x01000000) {
        return s->flcn[f].emem[(o & 0x1fff) >> 2];
    }
    return s->flcn[f].dmem[(o & 0xffff) >> 2];
}

/* SEC2: a message for the driver */
static void gw_sec2_msg(GWNV50State *s, const uint32_t *m, int n)
{
    uint32_t b = gw_flcn_base(s, FL_SEC2), q = b + (s->chip >= 0x160 ? 0xc80 : 0xa30), h = gw_reg(s, q);
    int i;

    if (h + n * 4 > 0x1000) {                   /* the queue: 0800h-0fffh */
        h = 0x800;
    }
    for (i = 0; i < n; i++, h += 4) {
        s->flcn[FL_SEC2].dmem[h >> 2] = m[i];
    }
    gw_reg_set(s, q, h);
    gw_reg_set(s, b + 0x008, gw_reg(s, b + 0x008) | 0x40);
    gw_update_irq(s);
}

/* SEC2: the commands put so far */
static void gw_sec2_cmds(GWNV50State *s)
{
    struct gw_falcon *f = &s->flcn[FL_SEC2];
    uint32_t b = gw_flcn_base(s, FL_SEC2), q = b + (s->chip >= 0x160 ? 0xc00 : 0xa00);
    uint32_t t = gw_reg(s, q + 4), h = gw_reg(s, q);

    while (f->run && t != h) {
        const uint32_t *c = &f->dmem[(t & 0xffff) >> 2];
        uint32_t unit = c[0] & 0xff, size = (c[0] >> 8) & 0xff, m[6] = { c[0] };

        if (!unit || !size || t >= 0x800) {     /* rewind */
            t = 0x400;
            continue;
        }
        if (unit == (s->chip >= 0x160 ? 0x07 : 0x08)) {         /* ACR: BOOTSTRAP_FALCON */
            m[0] = (c[0] & 0xffff00ff) | (size > 16 ? 20 : 16) << 8;
            m[3] = c[3];
            if (c[3] == 2) {
                s->flcn[FL_FECS].ls = true;
            } else if (c[3] == 3) {
                s->flcn[FL_GPCCS].ls = true;
            } else {
                m[2] = 1;
            }
            gw_sec2_msg(s, m, size > 16 ? 5 : 4);
        } else {
            m[0] = (c[0] & 0xffff00ff) | 4 << 8;
            gw_sec2_msg(s, m, 1);
            if (unit == (s->chip >= 0x160 ? 0x05 : 0x06)) {     /* UNLOAD: it halts */
                f->run = f->ls = false;
                gw_reg_set(s, b + 0x100, 0x10);
            }
        }
        t += (size + 3) & ~3u;
    }
    gw_reg_set(s, q + 4, t);
}

/* the heavy-secure code: the ACR's load and unload applications */
static void gw_acr_run(GWNV50State *s, int f)
{
    uint32_t b = gw_flcn_base(s, f), d[0x240 / 4], no, st, en, sh = 0;
    uint64_t inst = (uint64_t)(gw_reg(s, b + 0x054) & 0x0fffffff) << 12;
    uint64_t data = gw_flcn_dmem(s, f, 0x40) | (uint64_t)gw_flcn_dmem(s, f, 0x44) << 32;
    bool v1 = s->chip >= 0x132;
    uint32_t mbox = 0;
    int i;

    if (s->chip >= 0x170) {                     /* Ampere: loaded whole by the driver */
        memcpy(d, s->flcn[f].dmem, sizeof(d));
    } else {
        gw_vm_rw(s, inst, data, d, sizeof(d), false);
        for (i = 0; i < ARRAY_SIZE(d); i++) {
            d[i] = le32_to_cpu(d[i]);
        }
    }
    i = v1 ? 0x210 / 4 : 0x200 / 4;             /* wpr_region_id, wpr_offset, mmu range, regions */
    no = d[i + 3];
    st = d[i + 4];
    en = d[i + 5];
    sh = v1 ? d[i + 10] : 0;
    if (no == 2 && en > st) {                   /* load */
        uint64_t n = (uint64_t)(en - st) << 8;

        if (sh && ((uint64_t)en << 8) <= s->vga.vram_size && ((uint64_t)sh << 8) + n <= s->vga.vram_size) {
            memmove(s->vga.vram_ptr + ((uint64_t)st << 8), s->vga.vram_ptr + ((uint64_t)sh << 8), n);
        }
        s->wpr_start = (uint64_t)st << 8;
        s->wpr_end = (uint64_t)en << 8;
        if (v1) {
            s->flcn[FL_SEC2].ls = true;
        } else {
            s->flcn[FL_FECS].ls = s->flcn[FL_GPCCS].ls = true;
        }
    } else if (f == (s->chip >= 0x170 ? FL_SEC2 : FL_PMU)) {    /* unload */
        s->wpr_start = s->wpr_end = 0;
        s->flcn[FL_FECS].ls = s->flcn[FL_GPCCS].ls = false;
        mbox = v1 && s->chip < 0x160 ? 0x1d : 0;
    }
    gw_reg_set(s, b + 0x040, mbox);
    gw_reg_set(s, b + 0x100, 0x10);             /* halted */
    if (s->chip < 0x160) {                      /* (Turing's driver does not clear it) */
        gw_reg_set(s, b + 0x008, gw_reg(s, b + 0x008) | 0x10);
    }
    gw_update_irq(s);
}

static void gw_flcn_start(GWNV50State *s, int f)
{
    uint32_t b = gw_flcn_base(s, f);

    gw_reg_set(s, b + 0x100, 0);
    switch (f) {
    case FL_FECS:
        if (s->flcn[f].ls) {                    /* NVIDIA's code: ready */
            gw_reg_set(s, 0x409800, 1);
        } else if (s->chip < 0x120) {           /* nouveau's: ready, and the size of the image */
            gw_reg_set(s, 0x409800, 0x80000000);
            gw_reg_set(s, 0x409804, GW_GR_CTX_SIZE);
        }
        break;
    case FL_GPCCS:
        break;
    case FL_PMU:
        if (!(gw_reg(s, b + 0x054) & 0x40000000)) {
            /* what the video BIOS's DEVINIT application and nouveau's own
             * PMU code report once they run */
            gw_reg_set(s, 0x10a4d0, 0x01000400);
            gw_reg_set(s, 0x10a4dc, 0x01000600);
            gw_reg_set(s, 0x10a040, gw_reg(s, 0x10a040) | 0x2000);
            break;
        }
        gw_acr_run(s, f);
        break;
    case FL_SEC2:
        if (s->flcn[f].ls) {                    /* the RTOS: its queues, 0400h and 0800h of the data memory */
            uint32_t q = s->chip >= 0x160 ? 0xc00 : 0xa00, m = s->chip >= 0x160 ? 0xc80 : 0xa30;
            /* (Ampere's is 32 bytes longer) */
            int n = s->chip >= 0x170 ? 16 : 8;
            uint32_t msg[16] = { 0x01 | n * 4 << 8, 0x0200, 0x400, 0x400 | 0 << 16 | 0 << 24,
                                0x800, 0x800 | 0 << 16 | 1u << 24, 0x1000, 0x400 };

            gw_reg_set(s, b + q, 0x400);
            gw_reg_set(s, b + q + 4, 0x400);
            gw_reg_set(s, b + m, 0x800);
            gw_reg_set(s, b + m + 4, 0x800);
            gw_reg_set(s, b + 0x018, 0x50);
            gw_reg_set(s, b + 0x01c, 0x50);
            s->flcn[f].run = true;
            gw_sec2_msg(s, msg, n);
            break;
        }
        /* fall through */
    case FL_GSP:
        gw_acr_run(s, f);
        break;
    }
}

/* FECS: a method (409500h data, 409504h number) */
static void gw_fecs_mthd(GWNV50State *s, uint32_t m)
{
    uint32_t d = gw_reg(s, 0x409500), st = gw_reg(s, 0x409800);

    if (!s->flcn[FL_FECS].ls) {                 /* nouveau's code: 1 the channel is current */
        if (m == 1) {
            gw_reg_set(s, 0x409b00, d);
            gw_reg_set(s, 0x409b04, d);
            gw_reg_set(s, 0x409800, st | 0x80000000);
        }
        return;
    }
    switch (m) {
    case 0x03:                                  /* bind pointer */
        gw_reg_set(s, 0x409b00, d);
        st |= 0x10;
        break;
    case 0x09:                                  /* golden image saved */
        st |= 0x01;
        break;
    case 0x10:
        st = GW_GR_CTX_SIZE;
        break;
    case 0x16:                                  /* the images of ZCULL and the performance monitors */
        st = 0x4000;
        break;
    case 0x25:
        st = 0x8000;
        break;
    case 0x30:
        st = 0x1000;
        break;
    case 0x31: case 0x32:
        st = 1;
        break;
    case 0x04: case 0x38: case 0x39:            /* halt the pipeline, stop and start switching */
        gw_reg_set(s, 0x409804, 1);
        break;
    }
    gw_reg_set(s, 0x409800, st);
}

static bool gw_flcn_wr(GWNV50State *s, uint32_t a, uint32_t v)
{
    int f = gw_flcn_of(s, a);
    uint32_t b = a & ~0xfffu, o = a & 0xfff, c;

    if (f < 0) {
        return false;
    }
    switch (o) {
    case 0x000:                                 /* interrupts: set, clear, mask set, mask clear */
        if (f == FL_FECS && (v & 0x100) && !(gw_reg(s, 0x409b04) & 0x80000000)) {
            gw_reg_set(s, 0x409b00, gw_reg(s, 0x409b00) & 0x7fffffff);      /* the context is out */
        }
        return true;
    case 0x004:
        gw_reg_set(s, b + 0x008, gw_reg(s, b + 0x008) & ~v);
        gw_update_irq(s);
        return true;
    case 0x008: case 0x018:
        return true;
    case 0x010:
        gw_reg_set(s, b + 0x018, gw_reg(s, b + 0x018) | v);
        gw_update_irq(s);
        return true;
    case 0x014:
        gw_reg_set(s, b + 0x018, gw_reg(s, b + 0x018) & ~v);
        gw_update_irq(s);
        return true;
    case 0x480:                                 /* the instance block (the PMU's at 480h): bound */
        if (f != FL_PMU) {
            break;
        }
        /* fall through */
    case 0x054:
        gw_reg_set(s, a, v);
        gw_reg_set(s, b + 0x054, v);
        if (v & 0x40000000) {
            gw_reg_set(s, b + 0x0dc, 5 << 12);
            gw_reg_set(s, b + 0x008, gw_reg(s, b + 0x008) | 8);
        }
        return true;
    case 0x058:
        gw_reg_set(s, a, v & ~2u);
        if (v & 2) {
            gw_reg_set(s, b + 0x0dc, 0);
        }
        return true;
    case 0x100: case 0x130:
        if (v & 2) {
            gw_flcn_start(s, f);
        }
        return true;
    case 0x118:                                 /* Ampere: memory loaded by DMA */
        gw_reg_set(s, a, v | 2);
        if (s->chip >= 0x170 && !(v & 0x10)) {
            uint64_t src = (((uint64_t)gw_reg(s, b + 0x128) << 32 | gw_reg(s, b + 0x110)) << 8) +
                           gw_reg(s, b + 0x11c);
            uint32_t n = 4u << ((v >> 8) & 7), i, dst = gw_reg(s, b + 0x114) & 0xfffc;
            uint8_t t[512];

            pci_dma_read(&s->dev, src, t, n);
            for (i = 0; i < n; i += 4) {
                s->flcn[f].dmem[((dst + i) & 0xffff) >> 2] = ldl_le_p(t + i);
            }
        }
        return true;
    case 0x3c0:                                 /* the falcon's reset */
        gw_reg_set(s, a, v);
        if (v & 1) {
            s->flcn[f].ls = s->flcn[f].run = false;
            gw_reg_set(s, b + 0x054, 0);
            gw_reg_set(s, b + 0x100, 0x10);
            gw_reg_set(s, b + 0x008, 0);
            gw_reg_set(s, b + 0x018, 0);
        }
        return true;
    case 0x1c4: case 0x1cc: case 0x1d4: case 0x1dc:     /* data memory, through a port */
        c = gw_reg(s, a - 4);
        s->flcn[f].dmem[(c & 0xffff) >> 2] = v;
        if (c & 0x01000000) {
            gw_reg_set(s, a - 4, c + 4);
        }
        return true;
    case 0xac4:                                 /* external data memory */
        c = gw_reg(s, a - 4);
        s->flcn[f].emem[(c & 0x1fff) >> 2] = v;
        if (c & 0x01000000) {
            gw_reg_set(s, a - 4, c + 4);
        }
        return true;
    }
    if (f == FL_FECS && o == 0x504) {
        gw_fecs_mthd(s, v);
        return true;
    }
    if (f == FL_FECS && (o & 0xfc0) == 0x840) { /* scratch registers: clear, set */
        gw_reg_set(s, a - 0x40, gw_reg(s, a - 0x40) & ~v);
        return true;
    }
    gw_reg_set(s, a, v);
    if (f == FL_SEC2 && o == (s->chip >= 0x160 ? 0xc00 : 0xa00)) {
        gw_sec2_cmds(s);
    }
    return true;
}

static bool gw_flcn_rd(GWNV50State *s, uint32_t a, uint32_t *v)
{
    int f = gw_flcn_of(s, a);
    uint32_t c;

    if (f < 0) {
        return false;
    }
    switch (a & 0xfff) {
    case 0x108:                                 /* 64 KB of code, 64 KB of data */
        *v = 0x100 | 0x100 << 9;
        return true;
    case 0x12c:                                 /* version 6, secure, one port of each kind */
        *v = 0x1106 | (s->chip >= 0x120 ? 0x30 : 0);
        return true;
    case 0x10c:
        *v = gw_reg(s, a) & ~6u;
        return true;
    case 0x0f4:                                 /* Ampere: ready, memory scrubbed */
        *v = 0x80000000;
        return true;
    case 0x20c:                                 /* (the debugger's view of the binding) */
        if (f != FL_PMU) {
            break;
        }
        *v = gw_reg(s, (a & ~0xfffu) + 0x0dc);
        return true;
    case 0x1c4: case 0x1cc: case 0x1d4: case 0x1dc:
        c = gw_reg(s, a - 4);
        *v = s->flcn[f].dmem[(c & 0xffff) >> 2];
        if (c & 0x02000000) {
            gw_reg_set(s, a - 4, c + 4);
        }
        return true;
    case 0xac4:
        c = gw_reg(s, a - 4);
        *v = s->flcn[f].emem[(c & 0x1fff) >> 2];
        if (c & 0x02000000) {
            gw_reg_set(s, a - 4, c + 4);
        }
        return true;
    }
    return false;
}

/* a channel's GPFIFO from GP_GET to GP_PUT */
static void gw_fifo_run(GWNV50State *s, int chid)
{
    struct gw_fifo_chan *c = &s->fifo[chid];
    uint32_t e = gw_reg(s, 0x2600 + chid * 4), user = 0xc00000 + chid * 0x2000;
    uint64_t ramfc = (uint64_t)(e & 0x7fffffff) << 8, inst, gp, last = 0;
    uint32_t put, n, ramht;

    if (!(e & 0x80000000u) || c->busy || s->fermi) {
        return;
    }
    c->busy = true;
    inst = (uint64_t)gw_vram_rd32(s, ramfc + 0x98) << 12;
    ramht = gw_vram_rd32(s, ramfc + 0x80);
    gp = gw_vram_rd32(s, ramfc + 0x50) | ((uint64_t)(gw_vram_rd32(s, ramfc + 0x54) & 0xff) << 32);
    n = 1u << ((gw_vram_rd32(s, ramfc + 0x54) >> 16) & 0x1f);
    put = gw_reg(s, user + 0x8c) & (n - 1);
    while (c->gp_get != put) {
        uint32_t lo = gw_vm_rd32(s, inst, gp + c->gp_get * 8);
        uint32_t hi = gw_vm_rd32(s, inst, gp + c->gp_get * 8 + 4);
        uint64_t a = lo | ((uint64_t)(hi & 0xff) << 32);
        uint32_t len = (hi >> 10) & 0x1fffff, i = 0;

        while (i < len) {
            uint32_t h = gw_vm_rd32(s, inst, a + i * 4), cnt, mthd, subc, k;

            i++;
            if ((h & 0xe0030003) == 0 || (h & 0xe0030003) == 0x40000000) {   /* (non-)increasing */
                bool inc = !(h & 0x40000000);

                cnt = (h >> 18) & 0x7ff;
                mthd = h & 0x1ffc;
                subc = (h >> 13) & 7;
                for (k = 0; k < cnt && i < len; k++, i++) {
                    gw_fifo_mthd(s, chid, inst, ramht, subc, mthd, gw_vm_rd32(s, inst, a + i * 4));
                    if (inc) {
                        mthd += 4;
                    }
                }
            } else if (h) {
                qemu_log_mask(LOG_UNIMP, "gw-nv50: push buffer header %08x\n", h);
            }
        }
        last = a + (uint64_t)len * 4;
        c->gp_get = (c->gp_get + 1) & (n - 1);
    }
    gw_reg_set(s, user + 0x88, c->gp_get);      /* GP_GET */
    if (last) {
        gw_reg_set(s, user + 0x58, (uint32_t)last);             /* TOP_LEVEL_GET, valid */
        gw_reg_set(s, user + 0x5c, (uint32_t)(last >> 32) | 0x80000000u);
        gw_reg_set(s, user + 0x44, (uint32_t)last);
    }
    c->busy = false;
}

/* the push buffer of a DMA channel, from GET to PUT; the core channel stops
 * after an UPDATE that waits for the supervisors and goes on from there */
/* a channel's user page: PUT, GET + 4 */
static uint32_t gw_chan_user(GWNV50State *s, int c)
{
    if (s->nvd) {
        return c ? 0x690000 + (c - 1) * 0x1000 : 0x680000;
    }
    return 0x640000 + c * 0x1000;
}

static void gw_chan_run(GWNV50State *s, int c)
{
    struct GWNV50Chan *ch = &s->chan[c];
    uint32_t push = gw_reg(s, s->push_base + c * 0x10);
    uint64_t base = (uint64_t)(push & ~0xfu) << 8;
    int target = push & 3, guard = 0x10000;

    if (!ch->active || s->in_run) {
        return;
    }
    s->in_run = true;
    while (ch->get != ch->put && guard-- > 0 && !(c == CH_CORE && s->core_stalled)) {
        uint32_t w = gw_pb_rd(s, target, base + ch->get);

        ch->get = (ch->get + 4) & 0xfff;
        if (!ch->left) {
            switch (w >> 29) {
            case 1:                             /* JUMP */
                ch->get = w & 0xffc;
                break;
            case 0:                             /* METHOD */
            case 2:                             /* NONINC_METHOD */
                ch->left = (w >> 18) & 0x7ff;
                ch->mthd = w & (s->nvd ? 0x3ffc : 0x1ffc);
                ch->noninc = (w >> 29) == 2;
                break;
            default:                            /* SET_SUBDEVICE_MASK */
                break;
            }
            continue;
        }
        ch->left--;
        if (s->debug) {
            qemu_log("gw-nv50: ch%d %04x %08x\n", c, ch->mthd, w);
        }
        if (c == CH_CORE) {
            gw_core_mthd(s, ch->mthd, w);
        } else if (c >= s->ch_base0 && c < s->ch_ovly0) {
            gw_base_mthd(s, c, ch->mthd, w);
        } else if (ch->mthd < 0x1000) {
            ch->asy[ch->mthd >> 2] = w;         /* overlay: kept, not shown */
        }
        if (!ch->noninc) {
            ch->mthd += 4;
        }
    }
    s->in_run = false;
    gw_reg_set(s, gw_chan_user(s, c) + 4, ch->get);
}

static void gw_chan_ctrl_write(GWNV50State *s, int c, uint32_t v)
{
    struct GWNV50Chan *ch = &s->chan[c];
    bool dma = c < s->ch_oimm0;

    if (s->debug) {
        qemu_log("gw-nv50: ch%d control %08x\n", c, v);
    }
    if (v & 1) {
        if (!ch->active) {
            ch->active = true;
            ch->left = 0;
            if (dma) {
                ch->put = ch->get = gw_reg(s, gw_chan_user(s, c)) & 0xffc;
                gw_reg_set(s, gw_chan_user(s, c) + 4, ch->get);
            }
        }
        v = (v & 0x0000ffff) | 0x00010000;      /* idle and active */
    } else {
        ch->active = false;
        if (c == CH_CORE) {
            s->core_stalled = false;
            s->super = 0;
        }
        v &= 0x0000ffff & ~0x3u;
    }
    if (s->nvd) {
        gw_reg_set(s, s->ctrl_base + c * 4, v & 0xffff);
        return;
    }
    gw_reg_set(s, s->ctrl_base + c * 0x10, v);
}

static void gw_user_write(GWNV50State *s, uint32_t a, uint32_t v)
{
    int c = (a >> 12) & 0x1f;
    uint32_t o = a & 0xfff;
    struct GWNV50Chan *ch;

    if (s->nvd) {                               /* the core 680000h, the others from 690000h */
        c = a < 0x690000 ? 0 : 1 + ((a - 0x690000) >> 12);
        o = a < 0x690000 ? a - 0x680000 : o;
        if (c >= s->nchan) {
            return;
        }
        ch = &s->chan[c];
        if (c >= s->ch_curs0) {                 /* C37A: the method is the offset */
            ch->asy[o >> 2] = v;
            if (o == 0x0200) {
                memcpy(ch->arm, ch->asy, 0x1000);
            }
        } else if (o == 0) {
            gw_reg_set(s, a, v);
            ch->put = v & 0xffc;
            gw_chan_run(s, c);
        }
        return;
    }
    if (c >= s->ch_oimm0) {
        c = MAX(c - s->pio_shift, s->ch_oimm0);
    }
    if (c >= s->nchan) {
        return;
    }
    ch = &s->chan[c];
    if (c < s->ch_oimm0) {
        if (o == 0) {                           /* PUT */
            gw_reg_set(s, a, v);
            ch->put = v & 0xffc;
            gw_chan_run(s, c);
        }
        return;
    }
    /* PIO channels: the method is the offset */
    ch->asy[o >> 2] = v;
    if (o == 0x0080) {                          /* UPDATE */
        memcpy(ch->arm, ch->asy, sizeof(ch->arm));
    }
}

/* ---- PDISP registers ------------------------------------------------------------ */

static uint32_t gw_disp_read(GWNV50State *s, uint32_t a)
{
    int vl, hp, h;

    if (s->nvd) {
        if (a == 0x610630) {                    /* the channels: idle */
            return 0x000b0000;
        }
        if (a >= 0x610664 && a < 0x610664 + CH_MAX * 4) {
            return 0x00040000;
        }
        if ((a & ~0x1804u) == 0x616330) {
            vl = gw_vline(s, (a >> 11) & 3, &hp);
            return (a & 4) ? (uint32_t)hp : (uint32_t)vl;
        }
        return gw_reg(s, a);
    }
    if (a >= s->ctrl_base && a < s->ctrl_base + s->nchan * 0x10 && !(a & 0xc)) {
        return gw_reg(s, a);
    }
    if ((a & ~0x800u) == 0x616340 || (a & ~0x800u) == 0x616344) {
        h = (a >> 11) & 1;
        vl = gw_vline(s, h, &hp);
        return (a & 4) ? (uint32_t)hp : (uint32_t)vl;
    }
    if (a >= 0x61a000 && a < 0x61a000 + 3 * 0x800 && (a & 0x7ff) == 0x00c) {
        return s->dac_load;
    }
    return gw_reg(s, a);
}

static void gw_disp_write(GWNV50State *s, uint32_t a, uint32_t v)
{
    if (s->nvd) {
        if (a >= s->ctrl_base && a < s->ctrl_base + s->nchan * 4) {
            gw_chan_ctrl_write(s, (a - s->ctrl_base) >> 2, v);
        } else if (a >= 0x611800 && a < 0x611864) {     /* events: W1C */
            gw_reg_set(s, a, gw_reg(s, a) & ~v);
            gw_update_irq(s);
        } else if (a == 0x6107a8) {
            if (v & 0x80000000) {
                gw_super_ack(s);
            }
        } else if (a >= 0x61c000 && a < 0x61c000 + 8 * 0x800 && (a & 0x7ff) == 0x004) {
            gw_reg_set(s, a, v & ~0x80000000u); /* SOR power: done at once */
        } else {
            gw_reg_set(s, a, v);
            if (a >= 0x611cc0 && a < 0x611e00) {
                gw_update_irq(s);
            }
        }
        return;
    }
    if (s->evo9) {
        /* GF119: channel events, errors, supervisors, vertical blank: W1C */
        if (a == 0x61008c || a == 0x61009c || a == 0x6100ac || (a & ~0x1800u) == 0x6100bc) {
            gw_reg_set(s, a, gw_reg(s, a) & ~v);
            gw_update_irq(s);
            return;
        }
        if (a == 0x6101d0) {
            if (v & 0x80000000) {
                gw_super_ack(s);
            }
            return;
        }
        if (a == 0x610090 || a == 0x6100a0 || a == 0x6100b0 || (a & ~0x1800u) == 0x6100c0) {
            gw_reg_set(s, a, v);
            gw_update_irq(s);
            return;
        }
    } else if (a == 0x610020 || a == 0x610024) {       /* W1C */
        gw_reg_set(s, a, gw_reg(s, a) & ~v);
        gw_update_irq(s);
        return;
    }
    if (a == 0x610030 && !s->evo9) {
        if (v & 0x80000000) {
            gw_super_ack(s);
        }
        return;
    }
    if (a == 0x610028 || a == 0x61002c) {
        gw_reg_set(s, a, v);
        gw_update_irq(s);
        return;
    }
    if (a >= s->ctrl_base && a < s->ctrl_base + s->nchan * 0x10 && !(a & 0xc)) {
        gw_chan_ctrl_write(s, (a - s->ctrl_base) >> 4, v);
        return;
    }
    if (a >= 0x61a000 && a < 0x61a000 + 3 * 0x800) {
        switch (a & 0x7ff) {
        case 0x004:                             /* power: done at once */
            gw_reg_set(s, a, v & ~0x80000000u);
            return;
        case 0x00c:                             /* load detection: DAC 0 has a monitor */
            s->dac_load = (v & 0x00100000) ? (0x80000000u | (a < 0x61a800 ? 0x38000000u : 0) | (v & 0x3ff)) : 0;
            return;
        }
    }
    if (a >= 0x61c000 && a < 0x61c000 + 8 * 0x800 && (a & 0x7ff) == 0x004) {
        gw_reg_set(s, a, v & ~0x80000000u);     /* SOR power: done at once */
        return;
    }
    gw_reg_set(s, a, v);
}

/* ---- BAR0 --------------------------------------------------------------------------- */

static uint8_t *gw_rom(GWNV50State *s, uint64_t *size)
{
    if (!memory_region_size(&s->dev.rom)) {
        *size = 0;
        return NULL;
    }
    *size = memory_region_size(&s->dev.rom);
    return memory_region_get_ram_ptr(&s->dev.rom);
}

static uint32_t gw_mmio_rd32(GWNV50State *s, uint32_t a)
{
    uint64_t rsz, pa;
    uint32_t val;
    uint8_t *rom;

    if (a >= 0x300000 && a < 0x400000) {        /* PROM */
        rom = gw_rom(s, &rsz);
        return rom && a - 0x300000 + 4 <= rsz ? ldl_le_p(rom + a - 0x300000) : 0;
    }
    if (a >= 0x700000 && a < 0x800000) {        /* PRAMIN window */
        pa = ((uint64_t)gw_reg(s, 0x1700) << 16) + (a - 0x700000);
        return gw_vram_rd32(s, pa);
    }
    if (a >= 0x88000 && a < 0x89000) {         /* PCI configuration */
        /* past the configuration space the slot gives (256 bytes on a
         * conventional bus): no extended capabilities */
        if (a - 0x88000 + 4 > pci_config_size(&s->dev))
            return 0;
        return pci_get_long(s->dev.config + (a - 0x88000));
    }
    if (a >= 0x610000 && a < 0x620000) {
        return gw_disp_read(s, a);
    }
    if (s->nvd && a >= gw_chan_user(s, s->ch_curs0) && a < gw_chan_user(s, CH_MAX) && (a & 0xfff) == 0x008) {
        return 0x20;                            /* the cursors' */
    }
    if (!s->nvd && a >= 0x640000 + s->ch_oimm0 * 0x1000 && a < 0x640000 + (s->nchan + s->pio_shift) * 0x1000 && (a & 0xfff) == 0x008) {
        return 0x20;                            /* PIO channel: FREE count */
    }
    if (gw_flcn_rd(s, a, &val)) {
        return val;
    }
    switch (a) {
    case 0x000000:
        return s->boot0;
    case 0x404170:                              /* PGRAPH's power mode: taken */
        return gw_reg(s, a) & ~0x10u;
    case 0x400700: case 0x40060c:               /* ... idle */
        return 0;
    case 0x1fa81c:                              /* Ampere: the same, a register each */
        return (uint32_t)(s->wpr_start >> 8);
    case 0x1fa820:
        return s->wpr_end ? (uint32_t)((s->wpr_end - 0x20000) >> 8) : 0;
    case 0x100cd4:                              /* the write-protected region: 2 start, 3 end */
        if (s->chip >= 0x120) {
            switch (gw_reg(s, a) & 0xff) {
            case 2: return (uint32_t)(s->wpr_start >> 8);
            case 3: return s->wpr_end ? (uint32_t)((s->wpr_end - 0x20000) >> 8) : 0;
            }
        }
        break;
    case 0x000204:                              /* PBDMA enables: three of them */
        return s->chip >= 0xe0 ? gw_reg(s, a) & 7 : gw_reg(s, a);
    case 0x009400: {
        uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        gw_reg_set(s, 0x9410, ns >> 32);
        return (uint32_t)ns;
    }
    case 0x00d014:                              /* GF119 and later: driven in bits 0-1, sensed in 4-5 */
        return (gw_reg(s, a) & ~0x30u) | (s->ddc_scl ? 0x10 : 0) | (s->ddc_sda ? 0x20 : 0);
    case 0x00e138:                              /* DDC: the monitor drives SDA */
        return (s->ddc_scl ? 1 : 0) | (s->ddc_sda ? 2 : 0) | (gw_reg(s, a) & ~3u);
    case 0x0032ec:                              /* runlist update: done */
        return gw_reg(s, a) & ~0x100u;
    case 0x070000:                              /* BAR flush: done */
        return gw_reg(s, a) & ~2u;
    case 0x100c80:                              /* VM flush: done (Fermi: big page size) */
        /* Fermi: free flush slots (bits 16-23), flush queued (bit 15) */
        return s->fermi ? gw_reg(s, a) | 0x00ff8000u : gw_reg(s, a) & ~1u;
    case 0x00330c:
        return gw_reg(s, a) & ~2u;
    case 0xb830b0:                              /* Turing: VM flush, done */
        return gw_reg(s, a) & 0x7fffffff;
    }
    return gw_reg(s, a);
}

static void gw_mmio_wr32(GWNV50State *s, uint32_t a, uint32_t v)
{
    uint64_t pa;

    if (a >= 0x300000 && a < 0x400000) {
        return;
    }
    if (a >= 0x700000 && a < 0x800000) {
        pa = ((uint64_t)gw_reg(s, 0x1700) << 16) + (a - 0x700000);
        gw_vram_wr32(s, pa, v);
        return;
    }
    if (a >= 0x88000 && a < 0x89000) {
        if (a - 0x88000 + 4 <= pci_config_size(&s->dev))
            pci_default_write_config(&s->dev, a - 0x88000, v, 4);
        if (a == 0x88068 || a == 0x88704) {     /* MSI: armed again (NV40, GP100) */
            gw_msi_rearm(s);
        }
        return;
    }
    if (a >= 0x610000 && a < 0x620000) {
        gw_disp_write(s, a, v);
        return;
    }
    if (s->nvd && a >= 0x680000 && a < 0x690000 + (CH_MAX - 1) * 0x1000) {
        gw_user_write(s, a, v);
        return;
    }
    if (!s->nvd && a >= 0x640000 && a < 0x640000 + (s->nchan + s->pio_shift) * 0x1000) {
        gw_user_write(s, a, v);
        return;
    }
    if (a >= 0xc00000 && a < 0xc00000 + GW_FIFO_CHANS * 0x2000 && !s->fermi) {
        gw_reg_set(s, a, v);
        if ((a & 0x1fff) == 0x8c) {             /* GP_PUT */
            gw_fifo_run(s, (a - 0xc00000) >> 13);
        }
        return;
    }
    if (s->fermi && a >= s->chan_table && a < s->chan_table + (s->chip >= 0xe0 ? GW_KCHANS : GW_FIFO_CHANS) * 8) {
        gw_kf_table(s, a, v);
        return;
    }
    if (gw_flcn_wr(s, a, v)) {
        return;
    }
    if (s->chip >= 0x170 && gw_rl_wr(s, a, v)) {
        return;
    }
    if (s->chip >= 0x170 && a >= 0xb81000 && a < 0xb81620) {    /* the interrupt tree */
        int i = (a >> 2) & 7;

        switch (a & 0xfe0) {
        case 0x000: s->vfn_pend[i] &= ~v; break;
        case 0x200: s->vfn_en[i] |= v; break;
        case 0x400: s->vfn_en[i] &= ~v; break;
        case 0x600:
            if (a == 0xb81608) {
                s->vfn_top |= v;
            } else if (a == 0xb81610) {
                s->vfn_top &= ~v;
            }
            break;
        }
        gw_update_irq(s);
        return;
    }
    if (a >= 0x2600 && a < 0x2600 + GW_FIFO_CHANS * 4 && !s->fermi) {
        int chid = (a - 0x2600) >> 2;

        gw_reg_set(s, a, v);
        if (!(v & 0x80000000u)) {               /* stopped, set up anew or freed: its state goes,
                                                 * GP_GET and GP_PUT start at 0 (as in a new RAMFC) */
            s->fifo[chid].gp_get = 0;
            memset(&s->regs[(0xc00000 + chid * 0x2000) >> 2], 0, 0x100);  /* GET, PUT, TOP_LEVEL_GET */
            memset(s->fifo[chid].sub_class, 0, sizeof(s->fifo[0].sub_class));
        } else if (v & 0x80000000u) {           /* started: what was put before runs */
            gw_fifo_run(s, chid);
        }
        return;
    }
    switch (a) {
    case 0x000100:
        return;
    case 0x002274:                              /* Fermi: a runlist, taken at once */
        if (s->fermi) {
            gw_reg_set(s, 0x2a00, gw_reg(s, 0x2a00) | (s->chip >= 0xe0 ? 1u << ((v >> 20) & 0xf) : 0x10000000));
            gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) | 0x40000000);
            gw_update_irq(s);
        }
        break;
    case 0x002b08: case 0x002b18: case 0x002b28: case 0x002b38: case 0x002b48:
        if (s->chip >= 0x160 && s->chip < 0x170) {      /* Turing: a runlist, taken at once */
            gw_reg_set(s, 0x2a00, gw_reg(s, 0x2a00) | 1u << ((a >> 4) & 0xf));
            gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) | 0x40000000);
            gw_update_irq(s);
        }
        break;
    case 0xbb0090:                              /* Turing's doorbell: the runlist, the channel */
        if (s->chip >= 0x170) {
            gw_kf_run(s, ((v >> 16) % GW_RUNLISTS) * GW_RL_CHANS + (v & (GW_RL_CHANS - 1)));
        } else if (s->chip >= 0x160) {
            gw_kf_run(s, v & 0xfff);
        }
        return;
    case 0x002a00:                              /* runlist events: W1C */
        gw_reg_set(s, a, gw_reg(s, a) & ~v);
        if (!gw_reg(s, a)) {
            gw_reg_set(s, 0x2100, gw_reg(s, 0x2100) & ~0x40000000u);
        }
        gw_update_irq(s);
        return;
    case 0x002634:                              /* preemption: done at once */
        gw_reg_set(s, a, v & ~0x100000u);
        return;
    case 0x810090:                              /* Volta: the doorbell */
        if (s->chip == 0x140) {
            gw_kf_run(s, v & 0xfff);
        }
        return;
    case 0x002100:                              /* PFIFO interrupts: W1C */
        gw_reg_set(s, a, gw_reg(s, a) & ~v);
        gw_update_irq(s);
        return;
    case 0x002140:
        gw_reg_set(s, a, v);
        gw_update_irq(s);
        return;
    case 0x000140:
        gw_reg_set(s, a, v);
        gw_update_irq(s);
        return;
    case 0x009100:                              /* PTIMER interrupts: W1C */
        gw_reg_set(s, a, gw_reg(s, a) & ~v);
        gw_update_irq(s);
        return;
    case 0x009140:
        gw_reg_set(s, a, v);
        gw_update_irq(s);
        return;
    case 0x00d014:
        if (!s->evo9 && !s->nvd) {
            break;
        }
        /* fall through */
    case 0x00e138:
        gw_reg_set(s, a, v);
        s->ddc_scl = v & 1;
        bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, s->ddc_scl);
        s->ddc_sda = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, (v >> 1) & 1);
        return;
    case 0x10a100:                              /* PMU falcon (GT21x): started */
        gw_reg_set(s, a, v & ~2u);
        if (v & 2) {
            /* what nouveau's PMU microcode reports once it runs: the
             * host->PMU and PMU->host message rings in its data memory */
            gw_reg_set(s, 0x10a4d0, 0x01000400);
            gw_reg_set(s, 0x10a4dc, 0x01000600);
        }
        return;
    case 0x0032fc:                              /* channel kick: taken at once */
        gw_reg_set(s, a, 0xffffffff);
        return;
    }
    gw_reg_set(s, a, v);
}

static uint64_t gw_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWNV50State *s = opaque;
    uint32_t a = addr;

    if (a >= 0x601000 && a < 0x602000) {        /* VGA ports, byte by byte */
        uint64_t v = 0;
        unsigned i;

        for (i = 0; i < size; i++) {
            uint32_t port = (a + i) & 0xfff;
            v |= (uint64_t)(port >= 0x3b0 && port < 0x3e0 ? vga_ioport_read(&s->vga, port) & 0xff : 0) << (i * 8);
        }
        return v;
    }
    if (size == 4 && !(a & 3)) {
        return gw_mmio_rd32(s, a);
    }
    return (gw_mmio_rd32(s, a & ~3u) >> ((a & 3) * 8)) & (size == 1 ? 0xff : 0xffff);
}

static void gw_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWNV50State *s = opaque;
    uint32_t a = addr;

    if (a >= 0x601000 && a < 0x602000) {
        unsigned i;

        for (i = 0; i < size; i++) {
            uint32_t port = (a + i) & 0xfff;
            if (port >= 0x3b0 && port < 0x3e0) {
                vga_ioport_write(&s->vga, port, (val >> (i * 8)) & 0xff);
            }
        }
        return;
    }
    if (size == 4 && !(a & 3)) {
        gw_mmio_wr32(s, a, val);
        return;
    }
    {
        uint32_t sh = (a & 3) * 8, m = (size == 1 ? 0xffu : 0xffffu) << sh;
        uint32_t old = gw_mmio_rd32(s, a & ~3u);

        gw_mmio_wr32(s, a & ~3u, (old & ~m) | ((uint32_t)val << sh & m));
    }
}

static const MemoryRegionOps gw_mmio_ops = {
    .read = gw_mmio_read,
    .write = gw_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

/* BAR5: the VGA ports again (128 bytes) */
static uint64_t gw_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void gw_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
}

static const MemoryRegionOps gw_io_ops = {
    .read = gw_io_read,
    .write = gw_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

/* ---- device ---------------------------------------------------------------------------- */

static const struct {
    const char *name;
    uint16_t dev_id;
    uint32_t boot0;
    const char *rom;
} gw_models[] = {
    { "g84", 0x0402, 0x084a00a2, "vgabios-gwnv0402.bin" },      /* GeForce 8600 GT */
    { "g86", 0x0422, 0x086a00a1, "vgabios-gwnv0422.bin" },      /* GeForce 8500 GT */
    { "g92", 0x0611, 0x092a00a2, "vgabios-gwnv0611.bin" },      /* GeForce 8800 GT */
    { "g94", 0x0622, 0x094a00a1, "vgabios-gwnv0622.bin" },      /* GeForce 9600 GT */
    { "g96", 0x0640, 0x096a00a1, "vgabios-gwnv0640.bin" },      /* GeForce 9500 GT */
    { "g98", 0x06e4, 0x098a00a1, "vgabios-gwnv06e4.bin" },      /* GeForce 8400 GS */
    { "gt200", 0x05e2, 0x0a0a00a2, "vgabios-gwnv05e2.bin" },    /* GeForce GTX 260 */
    { "gt215", 0x0ca3, 0x0a3a00a2, "vgabios-gwnv0ca3.bin" },    /* GeForce GT 240 */
    { "gt216", 0x0a20, 0x0a5a00a2, "vgabios-gwnv0a20.bin" },    /* GeForce GT 220 */
    { "gt218", 0x0a65, 0x0a8a00a2, "vgabios-gwnv0a65.bin" },    /* GeForce 210 */
    { "gf100", 0x06c0, 0x0c0000a3, "vgabios-gwnv06c0.bin" },    /* GeForce GTX 480 */
    { "gf104", 0x0e22, 0x0c4000a1, "vgabios-gwnv0e22.bin" },    /* GeForce GTX 460 */
    { "gf106", 0x0dc4, 0x0c3000a1, "vgabios-gwnv0dc4.bin" },    /* GeForce GTS 450 */
    { "gf108", 0x0de1, 0x0c1000a1, "vgabios-gwnv0de1.bin" },    /* GeForce GT 430 */
    { "gf110", 0x1080, 0x0c8000a1, "vgabios-gwnv1080.bin" },    /* GeForce GTX 580 */
    { "gf114", 0x1200, 0x0ce000a1, "vgabios-gwnv1200.bin" },    /* GeForce GTX 560 Ti */
    { "gf116", 0x1244, 0x0cf000a1, "vgabios-gwnv1244.bin" },    /* GeForce GTX 550 Ti */
    { "gf119", 0x1040, 0x0d9000a1, "vgabios-gwnv1040.bin" },    /* GeForce GT 520 */
    { "gk104", 0x1180, 0x0e4000a1, "vgabios-gwnv1180.bin" },    /* GeForce GTX 680 */
    { "gk106", 0x11c0, 0x0e6000a1, "vgabios-gwnv11c0.bin" },    /* GeForce GTX 660 */
    { "gk107", 0x0fc6, 0x0e7000a1, "vgabios-gwnv0fc6.bin" },    /* GeForce GTX 650 */
    { "gk110", 0x1004, 0x0f0000a1, "vgabios-gwnv1004.bin" },    /* GeForce GTX 780 */
    { "gk208", 0x1287, 0x108000a1, "vgabios-gwnv1287.bin" },    /* GeForce GT 730 */
    { "gm107", 0x1381, 0x117000a2, "vgabios-gwnv1381.bin" },    /* GeForce GTX 750 */
    { "gm200", 0x17c8, 0x120000a1, "vgabios-gwnv17c8.bin" },    /* GeForce GTX 980 Ti */
    { "gm204", 0x13c0, 0x124000a1, "vgabios-gwnv13c0.bin" },    /* GeForce GTX 980 */
    { "gm206", 0x1401, 0x126000a1, "vgabios-gwnv1401.bin" },    /* GeForce GTX 960 */
    { "gp100", 0x15f0, 0x130000a1, "vgabios-gwnv15f0.bin" },    /* Quadro GP100 */
    { "gp102", 0x1b06, 0x132000a1, "vgabios-gwnv1b06.bin" },    /* GeForce GTX 1080 Ti */
    { "gp104", 0x1b80, 0x134000a1, "vgabios-gwnv1b80.bin" },    /* GeForce GTX 1080 */
    { "gp106", 0x1c03, 0x136000a1, "vgabios-gwnv1c03.bin" },    /* GeForce GTX 1060 */
    { "gp107", 0x1c82, 0x137000a1, "vgabios-gwnv1c82.bin" },    /* GeForce GTX 1050 Ti */
    { "gp108", 0x1d01, 0x138000a1, "vgabios-gwnv1d01.bin" },    /* GeForce GT 1030 */
    { "gv100", 0x1d81, 0x140000a1, "vgabios-gwnv1d81.bin" },    /* TITAN V */
    { "tu102", 0x1e07, 0x162000a1, "vgabios-gwnv1e07.bin" },    /* GeForce RTX 2080 Ti */
    { "tu104", 0x1e87, 0x164000a1, "vgabios-gwnv1e87.bin" },    /* GeForce RTX 2080 */
    { "tu106", 0x1f08, 0x166000a1, "vgabios-gwnv1f08.bin" },    /* GeForce RTX 2060 */
    { "tu117", 0x1f82, 0x167000a1, "vgabios-gwnv1f82.bin" },    /* GeForce GTX 1650 */
    { "tu116", 0x2182, 0x168000a1, "vgabios-gwnv2182.bin" },    /* GeForce GTX 1660 Ti */
    { "ga102", 0x2206, 0x172000a1, "vgabios-gwnv2206.bin" },    /* GeForce RTX 3080 */
    { "ga103", 0x2420, 0x173000a1, "vgabios-gwnv2420.bin" },    /* GeForce RTX 3080 Ti Laptop */
    { "ga104", 0x2484, 0x174000a1, "vgabios-gwnv2484.bin" },    /* GeForce RTX 3070 */
    { "ga106", 0x2503, 0x176000a1, "vgabios-gwnv2503.bin" },    /* GeForce RTX 3060 */
    { "ga107", 0x2582, 0x177000a1, "vgabios-gwnv2582.bin" },    /* GeForce RTX 3050 */
};

static void gw_realize(PCIDevice *dev, Error **errp)
{
    GWNV50State *s = GW_NV50(dev);
    VGACommonState *vga = &s->vga;
    uint8_t *edid = s->i2cddc.edid_blob;
    I2CBus *bus;
    int i, sum = 0;

    int m = 0;

    if (s->model) {
        for (m = 0; m < ARRAY_SIZE(gw_models) && strcmp(s->model, gw_models[m].name); m++) {
        }
        if (m == ARRAY_SIZE(gw_models)) {
            error_setg(errp, "gw-nv50: unknown model '%s'", s->model);
            error_append_hint(errp, "Models:");
            for (m = 0; m < ARRAY_SIZE(gw_models); m++) {
                error_append_hint(errp, " %s", gw_models[m].name);
            }
            error_append_hint(errp, "\n");
            return;
        }
    }
    if (vga->vram_size_mb < 64 || vga->vram_size_mb > 512 || (vga->vram_size_mb & (vga->vram_size_mb - 1))) {
        error_setg(errp, "gw-nv50: vgamem_mb must be 64, 128, 256 or 512");
        return;
    }
    s->boot0 = gw_models[m].boot0;
    s->pd_offset = 0x200;                       /* G84 and later */
    s->chip = s->boot0 >> 20 & 0x1ff;
    s->fermi = s->chip >= 0xc0;
    s->pascal = s->digital = s->chip >= 0x130;
    /* GF119 and later: the 907D-style display */
    s->nvd = s->chip >= 0x140;
    s->evo9 = s->chip >= 0xd0 && !s->nvd;
    if (s->nvd) {
        s->nchan = CH_MAX;                      /* numbered as their control registers */
        s->ch_base0 = 1;                        /* windows */
        s->ch_ovly0 = 33;                       /* their immediate channels */
        s->ch_oimm0 = s->ch_curs0 = 73;
        s->ctrl_base = 0x6104e0;
    } else if (s->evo9) {
        s->nchan = 17;
        s->ch_base0 = 1;
        s->ch_ovly0 = 5;
        s->ch_oimm0 = 9;
        s->ch_curs0 = 13;
        s->ctrl_base = 0x610490;
    } else {
        s->nchan = 9;
        s->ch_base0 = 1;
        s->ch_ovly0 = 3;
        s->ch_oimm0 = 5;
        s->ch_curs0 = 7;
        s->ctrl_base = 0x610200;
    }
    s->chan_table = s->chip >= 0xe0 ? 0x800000 : 0x3000;
    s->push_base = s->nvd ? 0x610b24 : s->chip >= 0x132 ? 0x611494 : s->ctrl_base + 4;
    s->pio_shift = s->chip >= 0x132 ? 4 : 0;
    pci_set_word(dev->config + PCI_DEVICE_ID, gw_models[m].dev_id);
    /* the class default comes in after realize: the model's own ROM */
    if (!dev->romfile || !strcmp(dev->romfile, gw_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_models[m].rom);
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_gfx_ops, s);
    s->regs = g_malloc0(MMIO_SIZE);
    s->fifo = g_new0(struct gw_fifo_chan, GW_FIFO_CHANS);
    s->kchan = g_new0(struct gw_fifo_chan *, GW_KCHANS);
    for (i = 0; i < ARRAY_SIZE(s->flcn); i++) {
        s->flcn[i].dmem = g_malloc0(0x10000);
        s->flcn[i].emem = g_malloc0(0x2000);
    }

    /* a CRT on DAC 0: QEMU's EDID with an analog input */
    bus = i2c_init_bus(DEVICE(s), "gw-nv50.ddc");
    bitbang_i2c_init(&s->bbi2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);
    edid[20] = 0x08;
    edid[24] = (edid[24] & ~0x18) | 0x08;
    if (s->digital) {                           /* a digital monitor (DVI) */
        edid[20] = 0x80;
        edid[24] &= ~0x18;
    }
    for (i = 0; i < 127; i++) {
        sum += edid[i];
    }
    edid[127] = (uint8_t)(256 - (sum & 0xff));

    /* BAR0 registers, BAR1 frame buffer and BAR3 instance memory (64-bit,
     * prefetchable, through the page tables), BAR5 I/O */
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_mmio_ops, s, "gw-nv50.mmio", MMIO_SIZE);
    memory_region_init_io(&s->bar1, OBJECT(dev), &gw_bar1_ops, s, "gw-nv50.bar1", BAR1_SIZE);
    memory_region_init_io(&s->bar3, OBJECT(dev), &gw_bar3_ops, s, "gw-nv50.bar3", BAR3_SIZE);
    memory_region_init_io(&s->io, OBJECT(dev), &gw_io_ops, s, "gw-nv50.io", 0x80);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_MEM_PREFETCH | PCI_BASE_ADDRESS_MEM_TYPE_64, &s->bar1);
    pci_register_bar(dev, 3, PCI_BASE_ADDRESS_MEM_PREFETCH | PCI_BASE_ADDRESS_MEM_TYPE_64, &s->bar3);
    pci_register_bar(dev, 5, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    dev->config[PCI_INTERRUPT_PIN] = 1;
    if (!s->no_msi && msi_init(dev, 0x68, 1, true, false, errp) < 0) {  /* as on the boards */
        return;
    }
    if (pci_bus_is_express(pci_get_bus(dev))) {
        if (pcie_endpoint_cap_init(dev, 0x80) < 0) {
            error_setg(errp, "gw-nv50: PCI Express capability");
            return;
        }
    } else {
        dev->cap_present &= ~QEMU_PCI_CAP_EXPRESS;
    }
    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_vblank, s);
}

static void gw_config_write(PCIDevice *dev, uint32_t a, uint32_t v, int len)
{
    pci_default_write_config(dev, a, v, len);
    if (a == 0x68 && len == 1) {                /* MSI: armed again (NV46) */
        gw_msi_rearm(GW_NV50(dev));
    }
}

static void gw_reset(DeviceState *d)
{
    GWNV50State *s = GW_NV50(d);
    int h;

    s->irq_on = false;

    vga_common_reset(&s->vga);
    memset(s->regs, 0, MMIO_SIZE);
    memset(s->chan, 0, sizeof(s->chan));
    memset(s->fifo, 0, sizeof(*s->fifo) * GW_FIFO_CHANS);
    for (h = 0; h < GW_KCHANS; h++) {
        g_free(s->kchan[h]);
        s->kchan[h] = NULL;
    }
    s->kmax = 0;
    s->mode = VGA_MODE;
    s->super = 0;
    s->core_stalled = false;
    s->dac_load = 0;
    /* what the board comes up with */
    gw_reg_set(s, 0x000200, 0xffffffff);
    gw_reg_set(s, 0x001540, 0x03030003);         /* two MPs per TPC, two memory partitions, two TPCs */
    gw_reg_set(s, 0x00154c, 0x00000004);         /* fuses: the display; no video engines */
    /* Fermi: no engine fused off, two frame buffer partitions of half the memory */
    gw_reg_set(s, 0x022500, 0x00000000);
    gw_reg_set(s, 0x02240c, 0x00000002);         /* the video BIOS has set the board up */
    gw_reg_set(s, 0x022438, 2);
    gw_reg_set(s, 0x02243c, 2);                  /* one partition per FBP */
    gw_reg_set(s, 0x409604, 0x00020001);         /* PGRAPH: two ROPs, one GPC */
    gw_reg_set(s, 0x502608, 2);                  /* ... with two TPCs, on one PPC */
    gw_reg_set(s, 0x500c30, 3);
    for (h = 0; h < ARRAY_SIZE(s->flcn); h++) {
        memset(s->flcn[h].dmem, 0, 0x10000);
        memset(s->flcn[h].emem, 0, 0x2000);
        s->flcn[h].ls = s->flcn[h].run = false;
    }
    s->wpr_start = s->wpr_end = 0;
    gw_reg_set(s, 0x022554, 0);
    if (s->chip >= 0xe0) {
        /* the engines (2700h): GR on runlist 0, copy engines 0 and 1 on
         * runlist 1 and 2, 2 (the one behind PGRAPH) on runlist 0 */
        static const struct { uint8_t type, inst, engine, runlist, intr, reset, fault; uint32_t addr; } e[] = {
            { 0, 0, 0, 0, 12, 12, 0x00, 0x400000 }, { 1, 0, 1, 1, 5, 6, 0x15, 0x104000 },
            { 2, 1, 2, 2, 6, 7, 0x16, 0x105000 }, { 3, 2, 3, 0, 7, 21, 0x1b, 0x106000 },
            { 13, 0, 4, 3, 15, 14, 0x19, 0x087000 },    /* GP102: SEC2 */
        };
        int n = 0;

        for (h = 0; h < ARRAY_SIZE(e) - (s->chip < 0x132); h++) {
            bool lce = s->chip >= 0x130 && e[h].type && e[h].type < 4;  /* Pascal: type 13h with the instance */

            gw_reg_set(s, 0x22700 + n++ * 4, 0x80000000 | 1 | e[h].addr | 4 | e[h].fault << 3 |
                                              (lce ? e[h].inst << 26 : 0));
            gw_reg_set(s, 0x22700 + n++ * 4, 0x80000000 | 2 | 0x3c | e[h].engine << 26 | e[h].runlist << 21 |
                                              e[h].intr << 15 | e[h].reset << 9);
            gw_reg_set(s, 0x22700 + n++ * 4, 3 | (lce ? 0x13 : e[h].type) << 2);
        }
        for (h = 0; h < 3; h++) {
            gw_reg_set(s, 0x2390 + h * 4, 1u << h);     /* PBDMA h serves runlist h */
        }
        gw_reg_set(s, 0x2004, 3);
        gw_reg_set(s, 0x2008, 4096);
        gw_reg_set(s, 0x2a78, 1024);            /* Pascal: entries of the fault buffer */
    }
    if (s->chip >= 0x170) {
        /* Ampere's engine table: type and instance; registers and reset;
         * runlist and the engine's number in it. GR with CE2, CE0, CE1, SEC2 */
        static const struct { uint8_t type, inst, reset, engine; int8_t rl; uint32_t addr; } e[] = {
            { 0x00, 0, 12, 0, 0, 0x400000 }, { 0x13, 2, 21, 1, 0, 0x106000 }, { 0x13, 0, 6, 0, 1, 0x104000 },
            { 0x13, 1, 7, 0, 2, 0x105000 }, { 0x0d, 0, 14, 0, -1, 0x840000 },
        };
        int n = 0;

        for (h = 0; h < ARRAY_SIZE(e); h++) {
            gw_reg_set(s, 0x22800 + n++ * 4, 0x80000000 | (uint32_t)e[h].type << 24 | e[h].inst << 16 | (h + 1));
            gw_reg_set(s, 0x22800 + n++ * 4, (e[h].rl >= 0 ? 0x80000000 : 0) | e[h].addr | e[h].reset);
            if (e[h].rl >= 0) {
                gw_reg_set(s, 0x22800 + n++ * 4, (GW_RL_BASE + e[h].rl * 0x10000) | e[h].engine);
            }
        }
        gw_reg_set(s, 0x224fc, (uint32_t)n << 20);
        for (h = 0; h < GW_RUNLISTS; h++) {
            uint32_t b = GW_RL_BASE + h * 0x10000;

            gw_reg_set(s, b + 0x004, (GW_RL_CHAN + h * 0x1000) | 9);
            gw_reg_set(s, b + 0x008, (uint32_t)h << 16);
            gw_reg_set(s, b + 0x010, 0x80000000 | (0x40000 + h * 0x800));
            gw_reg_set(s, b + 0x160, VEC_RL + h);
            gw_reg_set(s, 0x104424 + h * 0x80, VEC_CE_NS + h);
            gw_reg_set(s, 0x10442c + h * 0x80, VEC_CE + h);
        }
        gw_reg_set(s, 0x400154, VEC_GR);
        gw_reg_set(s, 0x400160, VEC_GR_NS);
        gw_reg_set(s, 0x8403e0, VEC_SEC2);
        gw_reg_set(s, 0x1183a4, (uint32_t)(s->vga.vram_size >> 20));
        memset(s->vfn_pend, 0, sizeof(s->vfn_pend));
        memset(s->vfn_en, 0, sizeof(s->vfn_en));
        s->vfn_top = 0;
    }
    /* GM20x and later: one LTC and one memory partition an FBP, all LTCs on */
    gw_reg_set(s, 0x022450, 1);
    gw_reg_set(s, 0x022458, 1);
    gw_reg_set(s, 0x12006c, 2);
    gw_reg_set(s, 0x17e280, 0x20000000);
    gw_reg_set(s, 0x100ce0, 32 << 4 | (ctz32(s->vga.vram_size) - 25));  /* GP102: 32 << (n + 20) bytes */
    gw_reg_set(s, 0x90020c, (uint32_t)(s->vga.vram_size >> 21));
    gw_reg_set(s, 0x90420c, (uint32_t)(s->vga.vram_size >> 21));
    gw_reg_set(s, 0x11020c, (uint32_t)(s->vga.vram_size >> 21));
    gw_reg_set(s, 0x11120c, (uint32_t)(s->vga.vram_size >> 21));
    gw_reg_set(s, 0x10020c, (uint32_t)s->vga.vram_size);
    gw_reg_set(s, 0x100200, 0x00000000);
    gw_reg_set(s, 0x100204, 0x0103a000 + (((ctz32(s->vga.vram_size) - 28) & 0xf) << 16)); /* rows */
    gw_reg_set(s, 0x100714, 0x00000002);         /* GDDR3 */
    gw_reg_set(s, 0x101000, 0x00000040);
    gw_reg_set(s, 0x00e138, 0x00000007);
    gw_reg_set(s, 0x00e150, 0x00000007);
    /* clocks: enabled PLLs at 27 MHz * 20 / 2 */
    gw_reg_set(s, 0x004020, 0x80000000);
    gw_reg_set(s, 0x004024, 0x00001402);
    gw_reg_set(s, 0x004028, 0x80000000);
    gw_reg_set(s, 0x00402c, 0x00001402);
    gw_reg_set(s, 0x004008, 0x80000000);
    gw_reg_set(s, 0x00400c, 0x00001402);
    /* GF119 display: two heads, DAC 0, SORs 0-3 */
    gw_reg_set(s, 0x612004, s->digital ? 0x00000f03 : 0x00000f13);
    gw_reg_set(s, 0x022448, 2);
    if (s->nvd) {                               /* four heads and SORs, eight windows */
        gw_reg_set(s, 0x610060, 0x00000f0f);
        gw_reg_set(s, 0x610064, 0x000000ff);
        gw_reg_set(s, 0x610074, 0x00800404);
        for (h = 0; h < 4; h++) {               /* 24 bits a pixel */
            s->chan[CH_CORE].asy[(0x2004 + h * 0x400) >> 2] = s->chan[CH_CORE].arm[(0x2004 + h * 0x400) >> 2] = 0x40;
            gw_reg_set(s, 0x682004 + h * 0x400, 0x40);
            gw_reg_set(s, 0x68a004 + h * 0x400, 0x40);
        }
        gw_reg_set(s, 0x100e34, 1024);          /* Volta: entries of the two fault buffers */
        gw_reg_set(s, 0x100e48, 1024);
        gw_reg_set(s, 0xb83010, 1024);          /* Turing's, their interrupt vectors, the board set up */
        gw_reg_set(s, 0xb83030, 1024);
        gw_reg_set(s, 0x100ee0, 0x40);
        gw_reg_set(s, 0x100ee4, 0x41 << 16);
        gw_reg_set(s, 0x100ee8, 0x42 << 16);
        gw_reg_set(s, 0x118128, 1);
        gw_reg_set(s, 0x118234, 0xff);
    }
    /* display capabilities: DACs 0-1, SORs 0-1, two heads */
    gw_reg_set(s, 0x610184, 0x03300000);
    gw_reg_set(s, 0x614004, 0x03300000);
    for (h = 0; h < 2; h++) {
        gw_reg_set(s, 0x616100 + h * 0x800, 0x00000007);
    }
    gw_reg_set(s, 0x61a000, 0x00000001);
    gw_reg_set(s, 0x61c000, 0x00000001);
    s->ddc_scl = s->ddc_sda = true;
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_frame_ns(s, 0));
}

static void gw_exit(PCIDevice *dev)
{
    GWNV50State *s = GW_NV50(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
    g_free(s->regs);
    g_free(s->fifo);
    for (int i = 0; i < GW_KCHANS; i++) {
        g_free(s->kchan[i]);
    }
    g_free(s->kchan);
    for (int i = 0; i < ARRAY_SIZE(s->flcn); i++) {
        g_free(s->flcn[i].dmem);
        g_free(s->flcn[i].emem);
    }
}

static void gw_init(Object *o)
{
    GWNV50State *s = GW_NV50(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
    PCI_DEVICE(o)->cap_present |= QEMU_PCI_CAP_EXPRESS;
}

static const Property gw_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWNV50State, vga.vram_size_mb, 256),
    DEFINE_PROP_STRING("model", GWNV50State, model),
    DEFINE_PROP_BOOL("debug", GWNV50State, debug, false),
    DEFINE_PROP_BOOL("x-no-msi", GWNV50State, no_msi, false),
};

static void gw_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_reset);
    device_class_set_props(dc, gw_properties);
    dc->hotpluggable = false;
    dc->desc = "NVIDIA GeForce 8 to GeForce RTX 30 (G84 to GA107) (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x10de;
    k->device_id = 0x0402;                      /* GeForce 8600 GT */
    k->romfile = "vgabios-gwnv0402.bin";        /* test/qemu/MKVGA.PY */
    k->realize = gw_realize;
    k->exit = gw_exit;
    k->config_write = gw_config_write;
}

static const TypeInfo gw_info = {
    .name = TYPE_GW_NV50,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWNV50State),
    .instance_init = gw_init,
    .class_init = gw_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { INTERFACE_PCIE_DEVICE },
        { },
    },
};

static void gw_register_types(void)
{
    type_register_static(&gw_info);
}

type_init(gw_register_types)
