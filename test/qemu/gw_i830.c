/*
 * QEMU Intel 830M, 845G, 852GM/855GM, 865G, 915G/GM, 945G/GM, G33, 965G/GM,
 * G45 and GM45 integrated graphics emulation for GPUWIN.
 *
 * What Linux intelfb, i915 (and the X.Org intel driver of the time) program:
 *   - graphics memory: the memory the BIOS stole (the GMCH control word, 52h
 *     in the host bridge, says how much; BSM, 5Ch in the graphics device,
 *     where, on the 915 and later) is a range of physical memory right
 *     above the RAM below 4 GB, and the video BIOS maps it at the start of
 *     the aperture; everything else goes through the GTT to system
 *     memory: PTEs at MMADR + 10000h (830 to 865), in the GTTADR BAR (915,
 *     945, G33), at MMADR + 512 KB (965) or MMADR + 2 MB (G45/GM45); the
 *     GTT can be larger than the aperture (965, G33, G4x);
 *   - display: VGACNTRL, pipes A and B (timings, PIPECONF, PIPESTAT,
 *     PIPEDSL, the frame and pixel counters), display planes A and B
 *     (DSPCNTR, DSPBASE/DSPLINOFF, DSPSTRIDE, DSPSURF on 965 and later),
 *     the pixel clocks from DPLL and FP0/FP1 (48 MHz reference with the 8xx
 *     dividers, 96 MHz with the 9xx ones), the 256-entry palettes, the
 *     64x64 two-plane cursors (desktop 845/865: graphics address and the
 *     3-colour format; mobile and 915/945: physical address and the
 *     AND/XOR mode) and the ARGB cursors of the 9xx chips, the analog
 *     port (ADPA) with its pipe select, CRT hot plug detection;
 *   - DDC with a CRT monitor (analog EDID) on GPIOA, bit-banged or through
 *     the GMBUS controller (915 and later);
 *   - interrupts: IER, IIR, IMR, ISR with the pipe events, the user
 *     interrupts of the rings and the display port (hot plug) interrupt;
 *   - the render ring (and the BSD ring of the G45/GM45): MI_NOOP, MI_FLUSH,
 *     MI_USER_INTERRUPT, MI_STORE_DWORD_IMM/INDEX, MI_LOAD_REGISTER_IMM,
 *     MI_STORE_REGISTER_MEM, MI_BATCH_BUFFER_START/END, MI_SET_CONTEXT,
 *     PIPE_CONTROL post-sync writes, the hardware status page (physical
 *     on the 830 to 965, a graphics address on the G33 and G4x), STOP_RING
 *     and MODE_IDLE in MI_MODE, and the 2D blitter: COLOR_BLT,
 *     SRC_COPY_BLT, XY_COLOR_BLT, XY_SRC_COPY_BLT and
 *     XY_MONO_SRC_COPY_IMMEDIATE with every ROP3; commands run when the
 *     tail is written, the head follows at once; 3D commands are parsed
 *     and not drawn;
 *   - the GuC and HuC of gen 12 and later (gw_i830_guc.inc);
 *   - GPU reset through GDRST (C0h in the graphics device, 965 and G4x),
 *     ILK_GDSR (Ironlake) and GEN6_GDRST (Sandy Bridge and later).
 * The DVO, LVDS, TV, SDVO and HDMI ports, the overlay, 3D and fences keep
 * what is written.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/units.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pci_bus.h"
#include "hw/pci/msi.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "system/address-spaces.h"
#include "qom/object.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_I830 "gw-i830"
OBJECT_DECLARE_SIMPLE_TYPE(GWI830State, GW_I830)

#define R_FENCE         0x02000
#define R_PGTBL_CTL     0x02020
#define R_IER           0x020a0
#define R_IIR           0x020a4
#define R_IMR           0x020a8
#define R_ISR           0x020ac
#define R_INSTDONE      0x02090
#define R_ACTHD_I830    0x020c8
#define R_GPIOA         0x05010
#define R_GMBUS0        0x05100
#define R_GMBUS1        0x05104
#define R_GMBUS2        0x05108
#define R_GMBUS3        0x0510c
#define R_GMBUS4        0x05110
#define R_GMBUS5        0x05120
#define R_DPLL(p)       (0x06014 + (p) * 4)
#define R_FP0(p)        (0x06040 + (p) * 8)
#define R_FP1(p)        (0x06044 + (p) * 8)
#define R_PALETTE(p)    (0x0a000 + (p) * 0x800)
#define R_HTOTAL(p)     (0x60000 + (p) * 0x1000)
#define R_HBLANK(p)     (0x60004 + (p) * 0x1000)
#define R_HSYNC(p)      (0x60008 + (p) * 0x1000)
#define R_VTOTAL(p)     (0x6000c + (p) * 0x1000)
#define R_VBLANK(p)     (0x60010 + (p) * 0x1000)
#define R_VSYNC(p)      (0x60014 + (p) * 0x1000)
#define R_PIPESRC(p)    (0x6001c + (p) * 0x1000)
#define R_ADPA          0x61100
#define R_HOTPLUG_EN    0x61110
#define R_HOTPLUG_STAT  0x61114
#define R_PIPEDSL(p)    (0x70000 + (p) * 0x1000)
#define R_PIPECONF(p)   (0x70008 + (p) * 0x1000)
#define R_PIPESTAT(p)   (0x70024 + (p) * 0x1000)
#define R_PIPEFRAME(p)  (0x70040 + (p) * 0x1000)
#define R_PIPEPIXEL(p)  (0x70044 + (p) * 0x1000)
/* cursors: 0x40 apart, Ivy Bridge and later 0x1000 (s->cur_stride) */
#define R_CURCNTR(p)    (0x70080 + (p) * s->cur_stride)
#define R_CURBASE(p)    (0x70084 + (p) * s->cur_stride)
#define R_CURPOS(p)     (0x70088 + (p) * s->cur_stride)
#define R_CURPAL(p, i)  (0x70090 + (p) * s->cur_stride + (i) * 4)
#define R_DSPCNTR(p)    (0x70180 + (p) * 0x1000)
#define R_DSPBASE(p)    (0x70184 + (p) * 0x1000)
#define R_DSPSTRIDE(p)  (0x70188 + (p) * 0x1000)
#define R_DSPSURF(p)    (0x7019c + (p) * 0x1000)
#define R_VGACNTRL      0x71400
/* Ironlake (gen 5): display engine, GT and south (PCH) interrupts, the
 * CPU VGA control, the palettes, and the PCH: DPLLs, the analog port,
 * transcoders, FDI receivers, GMBUS and GPIO (at 0xc5000, the gen 4
 * block moved by 0xc0000) */
#define R_DEISR         0x44000
#define R_DEIMR         0x44004
#define R_DEIIR         0x44008
#define R_DEIER         0x4400c
#define R_GTISR         0x44010
#define R_GTIMR         0x44014
#define R_GTIIR         0x44018
#define R_GTIER         0x4401c
#define R_CPU_VGACNTRL  0x41000
#define R_LGC_PALETTE(p) (0x4a000 + (p) * 0x800)
#define R_SDEISR        0xc4000
#define R_SDEIMR        0xc4004
#define R_SDEIIR        0xc4008
#define R_SDEIER        0xc400c
#define R_PCH_DPLL(p)   (0xc6014 + (p) * 4)
#define R_PCH_FP0(p)    (0xc6040 + (p) * 8)
#define R_PCH_FP1(p)    (0xc6044 + (p) * 8)
#define R_PCH_ADPA      0xe1100
#define R_TRANSCONF(p)  (0xf0008 + (p) * 0x1000)
#define R_FDI_RX_IIR(p) (0xf0014 + (p) * 0x1000)
#define DE_MASTER       (1u << 31)
#define DE_PIPEA_VBLANK (1u << 7)
#define DE_PIPEB_VBLANK (1u << 15)
#define GT_RENDER_USER  (1u << 0)
#define GT_BSD_USER     (1u << 5)
#define ADPA_HP_TRIGGER (1u << 16)
#define ADPA_HP_COLOR   (3u << 24)
#define TRANS_ENABLE    (1u << 31)
#define TRANS_STATE     (1u << 30)
#define FDI_RX_LOCKED   (3u << 8)               /* bit lock, symbol lock */
/* Sandy Bridge (gen 6): rings for video (BSD) and blits, forcewake, the GT
 * FIFO, the pcode mailbox, the Cougar Point PCH's DPLL select */
#define GT6_BSD_USER    (1u << 12)
#define GT6_BLT_USER    (1u << 22)
#define IRQ_BLT_USER    (1u << 22)              /* a pulse of the blit ring (gen 6) */
#define R_FORCEWAKE     0x0a18c
#define R_FORCEWAKE_MT  0x0a188
#define R_FORCEWAKE_ACK 0x130090
#define R_FORCEWAKE_MT_ACK 0x130040
#define R_GT_FIFO_FREE  0x120008
#define R_GDRST6        0x0941c
#define R_ILK_GDSR      0x12ca4  /* MCHBAR mirror + 2CA4h (Ironlake GPU reset) */
#define R_PCODE_MAILBOX 0x138124
#define R_RP_STATE_CAP  0x145998
#define R_PCH_DPLL_SEL  0xc7000
/* Haswell */
#define R_LCPLL_CTL     0x130040
#define R_FORCEWAKE_ACK_HSW 0x130044
#define R_PWR_WELL_CTL1 0x45400
#define R_TRANS_DDI_FUNC_CTL(p) (0x60400 + (p) * 0x1000)
#define R_DDI_BUF_CTL(i) (0x64000 + (i) * 0x100)
#define R_DP_TP_CTL(i)  (0x64040 + (i) * 0x100)
#define R_DP_TP_STATUS(i) (0x64044 + (i) * 0x100)
#define R_PORT_CLK_SEL(i) (0x46100 + (i) * 4)
#define R_TRANS_CLK_SEL(p) (0x46140 + (p) * 4)
#define R_SPLL_CTL      0x46020
#define R_SBI_ADDR      0xc6000
#define R_SBI_DATA      0xc6004
#define R_SBI_CTL_STAT  0xc6008
#define R_PIXCLK_GATE   0xc6020
#define R_PMISR         0x44020
#define R_PMIMR         0x44024
#define R_PMIIR         0x44028
#define R_PMIER         0x4402c
#define IRQ_VEBOX_USER  (1u << 10)              /* a pulse of the video enhancement ring (Haswell): PMIIR bit 10 */
#define PORT_E          4
/* Broadwell interrupts: a master control, four GT banks, the display
 * engine's pipe, port, misc banks and the PCU (ISR, IMR, IIR, IER) */
#define R_MASTER_IRQ    0x44200
#define R_GT_BANK(n)    (0x44300 + (n) * 0x10)
#define R_DE_PIPE(p)    (0x44400 + (p) * 0x10)
#define R_DE_PORT       0x44440
#define R_DE_MISC       0x44460
#define R_PCU_BANK      0x444e0
/* Skylake: DPLL0 (CD clock, DP link) and the three DPLLs; the analog
 * port is gone: HDMI on DDI B (DDC on GMBUS pin 5) */
#define R_LCPLL1_CTL    0x46010
#define R_LCPLL2_CTL    0x46014
#define R_WRPLL_CTL(i)  (0x46040 + (i) * 0x20)
#define R_DPLL_CTRL1    0x6c058
#define R_DPLL_CTRL2    0x6c05c
#define R_DPLL_STATUS   0x6c060
#define R_DPLL_CFGCR1(i) (0x6c040 + ((i) - 1) * 8)
#define R_DPLL_CFGCR2(i) (0x6c044 + ((i) - 1) * 8)
#define R_DBUF_CTL      0x45008
#define R_FUSE_STATUS   0x42000
#define R_PLANE_STRIDE(p) (0x70188 + (p) * 0x1000)
#define R_PLANE_OFFSET(p) (0x701a4 + (p) * 0x1000)
#define PORT_B          1
#define GMBUS_PIN_DPB   5
#define IRQ_CCS_USER(n) (1u << (12 + (n)))      /* Arc: the compute engines, the second video enhancement one */
#define IRQ_VECS1_USER  (1u << 16)
#define IRQ_BCS8_USER   (1u << 18)              /* Battlemage: the service copy engine */
#define IRQ_VCS2_USER   (1u << 8)               /* Ice Lake's second video engine (VCS2) */
#define IRQ_CS_VCS2     (1u << 9)
/* Ice Lake: a GT master with two dwords of engine bits; an engine's own
 * interrupts come through the selector and identity registers */
#define R_TILE_IRQ      0x190008                /* DG1_MSTR_TILE_INTR */
#define R_GFX_MSTR_IRQ  0x190010
#define R_GT_INTR_DW(n) (0x190018 + (n) * 4)
#define R_INTR_IDENT(n) (0x190060 + (n) * 4)
#define R_INTR_SEL(n)   (0x190070 + (n) * 4)
#define R_ICL_DPLL_EN(i) (0x46010 + (i) * 4)
/* (Alder Lake S: DPLL 3 apart) */
#define R_ICL_CFGCR0(i) (s->gen >= 12 ? (s->adls && (i) == 3 ? 0x1642c0 : 0x164284 + (i) * 8) : 0x164000 + (i) * 0x80)
#define R_ICL_CFGCR1(i) (R_ICL_CFGCR0(i) + 4)
#define R_DPCLKA_CFGCR0 0x164280
#define R_DE_PLL_EN     0x46070
/* Tiger Lake: three display state buffers a pipe (0x70b00 + pipe * 0x1000
 * + id * 0x100): HEAD, TAIL, CTRL, INTERRUPT (status low, enables high) */
#define R_DSB(p, id)    (0x70b00 + (p) * 0x1000 + (id) * 0x100)
#define IRQ_CS_RCS      (1u << 4)               /* context switches (Broadwell): pseudo pulses */
#define IRQ_CS_BCS      (1u << 5)
#define IRQ_CS_VCS      (1u << 6)
#define IRQ_CS_VECS     (1u << 7)
/* the register state page (the second page of a context): the values
 * of its MI_LOAD_REGISTER_IMM pairs (dword index) */
#define CTXR_HEAD       0x05
#define CTXR_TAIL       0x07
#define CTXR_START      0x09
#define CTXR_CTL        0x0b
#define CTXR_PDP_UDW(i) (0x31 - (i) * 4)
#define CTXR_PDP_LDW(i) (0x33 - (i) * 4)
/* Ivy Bridge (gen 7): display interrupt bits, status page registers */
#define DE7_PIPEA_VBLANK (1u << 0)
#define DE7_PIPEB_VBLANK (1u << 5)

/* ring registers, from the ring's base (render 2000h, BSD 4000h) */
#define RING_TAIL       0x30
#define RING_HEAD       0x34
#define RING_START      0x38
#define RING_CTL        0x3c
#define RING_ACTHD      0x74            /* 965 and later */
#define RING_HWS_PGA    0x80
#define RING_MI_MODE    0x9c
#define RING_INSTPM     0xc0
#define RING_TIMESTAMP  0x358

#define VGA_DISABLE     0x80000000
#define PIPE_ENABLE     0x80000000
#define PIPE_ACTIVE     0x40000000      /* 915 and later: the pipe runs */
#define PLANE_ENABLE    0x80000000
#define PLANE_GAMMA     0x40000000
#define ADPA_DAC_ENABLE 0x80000000
#define RING_ENABLE     0x00000001
#define MODE_STOP_RING  0x00000100
#define MODE_IDLE       0x00000200

#define IRQ_USER        (1u << 1)
#define IRQ_PIPE_B      (1u << 4)
#define IRQ_PIPE_A      (1u << 6)
#define IRQ_PORT        (1u << 17)
#define IRQ_BSD_USER    (1u << 25)

#define STAT_VBLANK     0x0002
#define STAT_VBLANK_START 0x0004        /* 965 and later */

#define GMBUS_SW_CLR_INT  (1u << 31)
#define GMBUS_SW_RDY      (1u << 30)
#define GMBUS_HW_WAIT     (1u << 14)
#define GMBUS_HW_RDY      (1u << 11)
#define GMBUS_SATOER      (1u << 10)
#define GMBUS_ACTIVE      (1u << 9)
#define GMBUS_PIN_VGADDC  2

#define CRT_FORCE_DETECT  (1u << 3)
#define CRT_MONITOR_COLOR (3u << 8)

enum { VGA_MODE, EXT_MODE };
#define GW_ENGINES      11

typedef struct {
    QEMUTimer timer;
    int64_t start;                      /* the time frame 0 began (its first active line) */
    bool on;
} GWPipe;

struct GWI830State {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion aper;
    MemoryRegion mmio;
    MemoryRegion gttadr;
    MemoryRegion stolen_mr;             /* the VGA memory where the BIOS stole it; DG1: the local memory */
    MemoryRegion lmem_bar;
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;
    I2CBus *i2c;

    char *model;
    bool msi;                           /* "msi": the MSI capability (915 and later) */
    bool trace;                         /* "trace": the contexts the engines run, on stderr */
    bool pci23;                         /* "pci23": PCI 2.3 Interrupt Disable and Status */
    uint64_t stolen_base_prop;
    uint16_t dev_id;
    struct GW3D *g3;                    /* the 3D engine of gen 3 (gw_i830_gen3.inc) */
    bool gma945;                        /* 945 and later: its texture layouts */
    bool fenced;                        /* the access goes through the fence registers */
    int gen;                            /* 2: 830-865, 3: 915/945/G33, 4: 965/G4x, 5: Ironlake,
                                           6: Sandy Bridge, 7: Ivy Bridge and Haswell, 8: Broadwell,
                                           9: Skylake (HDMI on DDI B, Sunrise Point PCH),
                                           11: Ice Lake (HDMI on combo PHY B, Ice Point PCH),
                                           12: Tiger Lake (Iris Xe; Tiger Point PCH) */
    uint32_t cur_stride;
    bool mobile, g33, g4x;
    bool hsw;                           /* Haswell and Broadwell: DDI ports, power wells, Lynx Point PCH */
    uint32_t pte_words;
    int port;                           /* the DDI the monitor hangs on (Skylake and later) */
    bool xehp;                          /* DG2: Xe_HP graphics (compute engines), SNPS display PHYs */
    bool dgfx;                          /* DG1 and DG2: a card with local memory */
    bool xe2;                           /* Battlemage: Xe2 graphics, a media GT of its own, display 14.1 with C20 PHYs */
    uint8_t cx0[2][4096];               /* its first Type-C-numbered port's PHY: the message bus registers of both lanes */
    uint16_t c20[65536];                /* and its SRAM */
    bool adls;                          /* Alder Lake S: DDIs B-E (ports TC1-TC4) are combo PHYs */
    uint32_t ddc_pin;                   /* the monitor's GMBUS pin (VGA DDC; gen 9: DDI B's) */                 /* a GTT entry: 1 dword (to Haswell), 2 (Broadwell: 64-bit PTEs) */
    /* Broadwell: the engines take contexts from their execlist ports
     * (ELSP) and report in the context status buffer; the context's
     * per-process GTT (4-level: PML4 in PDP0; 3-level: four PDPs) */
    struct {
        uint32_t q[4];
        int nq, csb_wp;
        uint16_t iir;                   /* Ice Lake: the engine's interrupts behind its GT dword bit */
    } el[GW_ENGINES];
    struct GWGuc {                      /* the GuC (gw_i830_guc.inc); Battlemage: the media GT has its own */
        bool up, ct, huc, busy;
        uint32_t boot, h2g_size, g2h_size, g2h_tail;
        uint64_t h2g, h2g_desc, g2h, g2h_desc;
        uint16_t iir;
        struct { uint64_t lrca; uint32_t cls, mask; bool on; } *ctx;
    } guc[2];
    struct {
        bool on, lvl4;
        uint64_t pdp[4];
    } vm;
    bool use_vm;                        /* graphics addresses go through vm (a PPGTT batch) */
    uint8_t dsb_pending[3];             /* Tiger Lake: DSBs of each pipe waiting for its vblank */
    uint32_t aper_size;
    uint32_t lmem;                      /* the local memory's bytes */
    uint32_t gtt_entries;               /* the graphics address space: gtt_entries pages */
    hwaddr gtt_off;                     /* the GTT in MMADR (0: in the GTTADR BAR) */
    uint32_t mmio_size;
    uint32_t stolen;                    /* bytes */
    uint64_t stolen_base;               /* physical */
    uint16_t gmch;                      /* GMCH control word for the host bridge */
    int mode;
    int disp_pipe, disp_plane;
    int ext_w, ext_h, ext_bpp;
    uint32_t ext_base, ext_pitch;
    GWPipe pipe[2];
    uint32_t isr_prev;
    bool msi_line;                      /* IIR & IER as last signalled by MSI */
    uint32_t flips[2];

    /* GMBUS */
    uint8_t gm_buf[512];
    uint32_t gm_left, gm_pos, gm_status;
    bool gm_read, gm_started;

    /* Lynx Point sideband (iCLK and mPHY registers), as written */
    struct { uint16_t addr; uint8_t dest; uint32_t val; } sbi[96];
    int sbi_n;

    uint32_t regs[0x400000 / 4];        /* everything as written, by dword (the GT and PCH: 2 MB; Battlemage: 4 MB) */
    uint32_t *gtt;
    uint32_t gpio_lines;                /* GPIOA: SCL and SDA levels */
};

#define REG(s, r) ((s)->regs[(r) >> 2])

/* Ironlake moved what the GMCH had: these give the register of the chip */
static inline hwaddr gw_adpa(GWI830State *s) { return s->gen >= 5 ? R_PCH_ADPA : R_ADPA; }
static inline hwaddr gw_vgacntrl(GWI830State *s) { return s->gen >= 5 ? R_CPU_VGACNTRL : R_VGACNTRL; }
static inline hwaddr gw_palette(GWI830State *s, int p) { return s->gen >= 5 ? R_LGC_PALETTE(p) : R_PALETTE(p); }

static void gw_irq_update(GWI830State *s, uint32_t pulses);
static int gw_el_index(GWI830State *s, uint32_t base);
static void gw_bank_latch(GWI830State *s, hwaddr bank, uint32_t bits);
static void gw_ring_run(GWI830State *s, uint32_t base);
static void gw_reg_write(GWI830State *s, hwaddr r, uint32_t v);
static uint32_t gw_reg_read(GWI830State *s, hwaddr r);

/* DG1 and DG2 (Arc): local memory. The model keeps it at a fixed place of
 * the machine's address space (far above what a guest uses), so that every
 * page is one physical address; the guest sees it in BAR 2 */
#define GW_LM_WINDOW    0x4000000000ull

/* ---- graphics memory ------------------------------------------------------------ */

static uint64_t gw_g_pte_addr(GWI830State *s, uint32_t pte)
{
    uint64_t a = pte & ~0xfffu;

    if (s->gen >= 6) {
        a |= (uint64_t)(pte & 0xff0) << 28;     /* address bits 32-39 */
    } else if (s->gen >= 4) {
        a |= (uint64_t)(pte & 0xf0) << 28;      /* address bits 32-35 */
    }
    return a;
}

static uint32_t gw_g_pte(GWI830State *s, uint64_t pa)
{
    uint32_t pte = (uint32_t)pa | 1;

    if (s->gen >= 6) {
        pte |= (uint32_t)(pa >> 28) & 0xff0;
    } else if (s->gen >= 4) {
        pte |= (uint32_t)(pa >> 28) & 0xf0;
    }
    return pte;
}

static uint64_t gw_pt_ld64(GWI830State *s, hwaddr pa)
{
    uint8_t b[8];

    if (s->dgfx) {
        pa += GW_LM_WINDOW;                     /* page tables are in local memory */
    }
    address_space_read(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, 8);
    return ldq_le_p(b);
}

/* Broadwell's per-process GTT: 4 levels (PML4, PDP, PD, PT) or 3 with
 * the four PDPs in the context; 1 GB and 2 MB pages (PS) */
static bool gw_vm_pa(GWI830State *s, uint64_t va, hwaddr *pa)
{
    const uint64_t am = 0x7ffffff000ull;
    uint64_t e;

    if (s->vm.lvl4) {
        e = s->vm.pdp[0];
        if (s->xe2) {                           /* Xe2: 57-bit addresses, five levels */
            e = gw_pt_ld64(s, (e & am) + ((va >> 48) & 511) * 8);
            if (!(e & 1)) {
                return false;
            }
        }
        e = gw_pt_ld64(s, (e & am) + ((va >> 39) & 511) * 8);
        if (!(e & 1)) {
            return false;
        }
        e = gw_pt_ld64(s, (e & am) + ((va >> 30) & 511) * 8);
        if (!(e & 1)) {
            return false;
        }
        if (e & 0x80) {
            *pa = ((e & am & ~0x3fffffffull) | (va & 0x3fffffff)) + (s->dgfx && (e & 0x800) ? GW_LM_WINDOW : 0);
            return true;
        }
    } else {
        e = (s->vm.pdp[(va >> 30) & 3] & am) | 1;
        if (e == 1) {
            return false;
        }
    }
    e = gw_pt_ld64(s, (e & am) + ((va >> 21) & 511) * 8);
    if (!(e & 1)) {
        return false;
    }
    if (e & 0x80) {
        *pa = ((e & am & ~0x1fffffull) | (va & 0x1fffff)) + (s->dgfx && (e & 0x800) ? GW_LM_WINDOW : 0);
        return true;
    }
    if (s->dgfx && (e & 0x40)) {                /* PDE_64K: 32 entries of 64 KB */
        e = gw_pt_ld64(s, (e & am) + ((va >> 16) & 31) * 8);
        if (!(e & 1)) {
            return false;
        }
        *pa = ((e & am & ~0xffffull) | (va & 0xffff)) + (e & 0x800 ? GW_LM_WINDOW : 0);
        return true;
    }
    e = gw_pt_ld64(s, (e & am) + ((va >> 12) & 511) * 8);
    if (!(e & 1)) {
        return false;
    }
    *pa = ((e & am) | (va & 0xfff)) + (s->dgfx && (e & 0x800) ? GW_LM_WINDOW : 0);
    return true;
}

/* the page a graphics address is in (the GTT; in a PPGTT batch the
 * context's address space) */
static bool gw_g_pa(GWI830State *s, uint64_t gaddr, hwaddr *pa)
{
    uint32_t i = (uint32_t)(gaddr >> 12);

    if (s->use_vm && s->vm.on) {
        return gw_vm_pa(s, gaddr, pa);
    }
    if (s->pte_words == 2) {
        uint64_t pte = s->gtt[i * 2] | ((uint64_t)s->gtt[i * 2 + 1] << 32);

        *pa = ((pte & 0x7ffffff000ull) | (gaddr & 0xfff)) + (s->dgfx && (pte & 2) ? GW_LM_WINDOW : 0);
        return pte & 1;
    }
    *pa = gw_g_pte_addr(s, s->gtt[i]) | (gaddr & 0xfff);
    return s->gtt[i] & 1;
}

/* graphics address (taken modulo the graphics address space): through the
 * GTT to system memory or the stolen memory; CPU accesses through the
 * aperture and everything the engines and the display fetch go here */
static void gw_g_rw(GWI830State *s, uint64_t gaddr, void *buf, uint32_t len, bool write);

/* 915 to G33: the fence registers. The processor's accesses through the
 * aperture and the blitter's to a tiled area (1 MB or more, in tiles of
 * 4 KB: X 512 bytes by 8 rows, Y 128 by 32) go by lines of the picture.
 * False: no fence there */
static bool gw_fence_rw(GWI830State *s, uint64_t gaddr, uint8_t *b, uint32_t len, bool write)
{
    int i;

    for (i = 0; i < 16; i++) {
        uint32_t v = REG(s, i < 8 ? 0x2000 + i * 4 : 0x3000 + (i - 8) * 4), base = v & 0x0ff00000;
        uint32_t size = 0x100000u << ((v >> 8) & 15), pitch;
        bool y = v & (1 << 12);

        if (!(v & 1) || gaddr < base || gaddr >= (uint64_t)base + size) {
            continue;
        }
        pitch = (y ? 128u : 512u) << ((v >> 4) & 7);
        s->fenced = false;
        while (len) {
            uint32_t o = gaddr - base, row = o / pitch, x = o % pitch, w = y ? 16 : 512, n = MIN(len, w - (x & (w - 1)));
            uint32_t t = y ? (row >> 5) * 32 * pitch + (x >> 7) * 4096 + ((x >> 4) & 7) * 512 + (row & 31) * 16 + (x & 15) :
                         (row >> 3) * 8 * pitch + (x >> 9) * 4096 + (row & 7) * 512 + (x & 511);

            gw_g_rw(s, base + t, b, n, write);
            b += n;
            gaddr += n;
            len -= n;
        }
        s->fenced = true;
        return true;
    }
    return false;
}

static void gw_g_rw(GWI830State *s, uint64_t gaddr, void *buf, uint32_t len, bool write)
{
    uint8_t *b = buf;
    uint64_t gmask = s->use_vm && s->vm.on ? (s->xe2 ? 0x1ffffffffffffffull : 0xffffffffffffull) : (uint64_t)s->gtt_entries * 4096 - 1;

    gaddr &= gmask;
    if (s->fenced && gw_fence_rw(s, gaddr, b, len, write)) {
        return;
    }
    while (len) {
        uint32_t n = MIN(len, 0x1000 - (gaddr & 0xfff));
        hwaddr pa;

        if (gw_g_pa(s, gaddr, &pa)) {

            if (write) {
                address_space_write(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, n);
            } else {
                address_space_read(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, n);
            }
        } else if (!write) {
            memset(b, 0, n);
        }
        b += n;
        len -= n;
        gaddr = (gaddr + n) & gmask;
    }
}

static uint32_t gw_g_ld32(GWI830State *s, uint64_t gaddr)
{
    uint8_t b[4];

    gw_g_rw(s, gaddr, b, 4, false);
    return ldl_le_p(b);
}

static void gw_g_st32(GWI830State *s, uint64_t gaddr, uint32_t v)
{
    uint8_t b[4];

    stl_le_p(b, v);
    gw_g_rw(s, gaddr, b, 4, true);
}

static void gw_phys_st32(hwaddr pa, uint32_t v)
{
    uint8_t b[4];

    stl_le_p(b, v);
    address_space_write(&address_space_memory, pa, MEMTXATTRS_UNSPECIFIED, b, 4);
}

static uint64_t gw_aper_read(void *opaque, hwaddr addr, unsigned size)
{
    uint8_t b[8] = { 0 };

    ((GWI830State *)opaque)->fenced = ((GWI830State *)opaque)->gen == 3;
    gw_g_rw(opaque, addr, b, size, false);
    ((GWI830State *)opaque)->fenced = false;
    return ldn_le_p(b, size);
}

static void gw_aper_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    uint8_t b[8];

    stn_le_p(b, size, val);
    ((GWI830State *)opaque)->fenced = ((GWI830State *)opaque)->gen == 3;
    gw_g_rw(opaque, addr, b, size, true);
    ((GWI830State *)opaque)->fenced = false;
}

static const MemoryRegionOps gw_aper_ops = {
    .read = gw_aper_read,
    .write = gw_aper_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- 2D blitter ------------------------------------------------------------------- */

static inline uint32_t gw_rop3(uint8_t rop, uint32_t p, uint32_t sv, uint32_t d)
{
    uint32_t r = 0;
    int i;

    switch (rop) {
    case 0xcc: return sv;
    case 0xf0: return p;
    case 0x66: return sv ^ d;
    case 0x5a: return p ^ d;
    case 0x00: return 0;
    case 0xff: return ~0u;
    }
    for (i = 0; i < 8; i++) {
        if (rop & (1 << i)) {
            r |= ((i & 4) ? p : ~p) & ((i & 2) ? sv : ~sv) & ((i & 1) ? d : ~d);
        }
    }
    return r;
}

typedef struct {
    int bypp;
    uint8_t rop;
    uint64_t dst;                       /* graphics address */
    uint32_t pitch;                     /* bytes */
    uint32_t wmask;                     /* 32 bpp: WRITE_ALPHA / WRITE_RGB */
} GWBlt;

/* BR13: ROP bits 16-23, colour depth 24-25 (8, 16, 16, 32 bpp), pitch 0-15 */
static void gw_blt_init(GWI830State *s, GWBlt *b, uint32_t br00, uint32_t br13, uint64_t dst)
{
    static const int bypp[4] = { 1, 2, 2, 4 };

    b->bypp = bypp[(br13 >> 24) & 3];
    b->rop = (br13 >> 16) & 0xff;
    b->pitch = (int16_t)(br13 & 0xffff);
    b->dst = dst;
    b->wmask = 0;
    if (b->bypp == 4) {
        b->wmask = ((br00 & (1 << 21)) ? 0xff000000u : 0) | ((br00 & (1 << 20)) ? 0x00ffffffu : 0);
    } else {
        b->wmask = b->bypp == 2 ? 0xffff : 0xff;
    }
}

static uint32_t gw_px_get(GWI830State *s, uint64_t gaddr, int bypp)
{
    uint8_t b[4] = { 0 };

    gw_g_rw(s, gaddr, b, bypp, false);
    return bypp == 1 ? b[0] : bypp == 2 ? lduw_le_p(b) : ldl_le_p(b);
}

static void gw_px_put(GWI830State *s, GWBlt *b, int x, int y, uint32_t src, uint32_t pat)
{
    uint64_t a;
    uint32_t d, v;
    uint8_t buf[4];

    if (x < 0 || y < 0) {
        return;
    }
    a = b->dst + y * b->pitch + x * b->bypp;
    d = gw_px_get(s, a, b->bypp);
    v = gw_rop3(b->rop, pat, src, d);
    v = (v & b->wmask) | (d & ~b->wmask);
    stl_le_p(buf, v);
    gw_g_rw(s, a, buf, b->bypp, true);
}

/* every bit of the pixels comes from the source or the pattern: whole lines
 * go at once */
static bool gw_blt_plain(GWBlt *b, uint8_t rop)
{
    return b->rop == rop && b->wmask == (b->bypp == 4 ? 0xffffffffu : b->bypp == 2 ? 0xffffu : 0xffu);
}

/* COLOR_BLT and XY_COLOR_BLT */
static void gw_blt_fill(GWI830State *s, GWBlt *b, int x1, int y1, int x2, int y2, uint32_t color)
{
    int x, y;

    if (gw_blt_plain(b, 0xf0) && x1 >= 0 && y1 >= 0 && x2 > x1) {
        uint8_t *line = g_malloc((size_t)(x2 - x1 + 1) * 4);

        for (x = 0; x < x2 - x1; x++) {
            stl_le_p(line + x * b->bypp, color);
        }
        for (y = y1; y < y2; y++) {
            gw_g_rw(s, b->dst + (int64_t)y * b->pitch + x1 * b->bypp, line, (x2 - x1) * b->bypp, true);
        }
        g_free(line);
        return;
    }

    for (y = y1; y < y2; y++) {
        for (x = x1; x < x2; x++) {
            gw_px_put(s, b, x, y, color, color);
        }
    }
}

/* SRC_COPY_BLT and XY_SRC_COPY_BLT: a whole source rectangle first, so any
 * overlap copies right */
static void gw_blt_copy(GWI830State *s, GWBlt *b, int x1, int y1, int x2, int y2, uint64_t src,
                        uint32_t spitch, int sx, int sy)
{
    int w = x2 - x1, h = y2 - y1, x, y;
    uint32_t *buf;

    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        return;
    }
    if (gw_blt_plain(b, 0xcc) && x1 >= 0 && y1 >= 0) {
        uint32_t n = w * b->bypp;
        uint8_t *lines = g_malloc((size_t)n * h);

        for (y = 0; y < h; y++) {
            gw_g_rw(s, src + (int64_t)(sy + y) * (int32_t)spitch + sx * b->bypp, lines + (size_t)y * n, n, false);
        }
        for (y = 0; y < h; y++) {
            gw_g_rw(s, b->dst + (int64_t)(y1 + y) * b->pitch + x1 * b->bypp, lines + (size_t)y * n, n, true);
        }
        g_free(lines);
        return;
    }
    buf = g_new(uint32_t, (size_t)w * h);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            buf[y * w + x] = gw_px_get(s, src + (sy + y) * spitch + (sx + x) * b->bypp, b->bypp);
        }
    }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            gw_px_put(s, b, x1 + x, y1 + y, buf[y * w + x], 0);
        }
    }
    g_free(buf);
}

/* XY_MONO_SRC_COPY_IMMEDIATE: lines of the image padded to 16 bits, bytes
 * in address order, leftmost pixel in the top bit; BR13 bit 29 makes the
 * background transparent */
static void gw_blt_mono_imm(GWI830State *s, GWBlt *b, uint32_t br13, int x1, int y1, int x2, int y2,
                            uint32_t bg, uint32_t fg, const uint8_t *data, uint32_t len)
{
    int w = x2 - x1, h = y2 - y1, bpl = ((w + 15) / 16) * 2, x, y;
    bool transparent = br13 & (1 << 29);

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t i = y * bpl + x / 8;
            bool on;

            if (i >= len) {
                return;
            }
            on = data[i] & (0x80 >> (x & 7));
            if (on || !transparent) {
                gw_px_put(s, b, x1 + x, y1 + y, on ? fg : bg, on ? fg : bg);
            }
        }
    }
}

/* one 2D command at the ring offset; its length in dwords. vm: the
 * surfaces are in the context's PPGTT (Broadwell and later: the commands
 * of a context's ring). Broadwell and later take 64-bit addresses */
static uint32_t gw_blt_cmd(GWI830State *s, uint64_t base, uint32_t off, uint32_t mask, bool vm)
{
    uint32_t c[10] = { 0 };
    uint32_t br00 = gw_g_ld32(s, base + off), len = (br00 & 0xff) + 2, op = (br00 >> 22) & 0x7f, i;
    bool use = s->use_vm;
    GWBlt b;

    for (i = 0; i < 10 && i < len; i++) {
        c[i] = gw_g_ld32(s, base + ((off + i * 4) & mask));
    }
    s->use_vm = vm;
    if (s->gen >= 9 && op == 0x42) {            /* XY_FAST_COPY_BLT: as XY_SRC_COPY_BLT, no ROP, no overlap */
        gw_blt_init(s, &b, 3u << 20, (c[1] & 0x0700ffffu) | (0xccu << 16), c[4] | ((uint64_t)(c[5] & 0xffff) << 32));
        gw_blt_copy(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16,
                    c[8] | ((uint64_t)(c[9] & 0xffff) << 32), (int16_t)c[7], c[6] & 0xffff, c[6] >> 16);
        s->use_vm = use;
        return len;
    }
    if (s->gen >= 12 && op == 0x44) {           /* XY_FAST_COLOR_BLT (Xe_HP): depth in dword 0, pitch - 1 */
        static const uint32_t cd[8] = { 0, 1, 3 };

        gw_blt_init(s, &b, 3u << 20, (cd[(br00 >> 19) & 7] << 24) | (0xf0u << 16), c[4] | ((uint64_t)(c[5] & 0xffff) << 32));
        b.pitch = (c[1] & 0x3ffff) + 1;
        gw_blt_fill(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16, c[7]);
        s->use_vm = use;
        return len;
    }
    if (s->xe2 && (op == 0x5a || op == 0x5b)) {
        /* MEM_COPY, MEM_SET (the link copy of Xe_HPC and later): bytes in one
         * row, or in rows of a pitch (matrix); MEM_COPY's page mode counts
         * 256 bytes */
        bool set = op == 0x5b, matrix = br00 & (1u << 17), page = !set && (br00 & (1u << 19));
        uint32_t w = (set ? (c[1] & 0x3ffff) : (c[1] & 0x3ffff)) + 1, h = matrix ? (c[2] & 0x3ffff) + 1 : 1, x, y, n;
        uint64_t src = set ? 0 : c[5] | ((uint64_t)c[6] << 32);
        uint64_t dst = set ? c[4] | ((uint64_t)c[5] << 32) : c[7] | ((uint64_t)c[8] << 32);
        uint8_t row[4096];

        if (page) {
            w *= 256;
        }
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x += n) {
                n = MIN(sizeof(row), w - x);
                if (set) {
                    memset(row, c[6] >> 24, n);
                } else {
                    gw_g_rw(s, src + (uint64_t)y * ((c[3] & 0x3ffff) + 1) + x, row, n, false);
                }
                gw_g_rw(s, dst + (uint64_t)y * ((c[set ? 3 : 4] & 0x3ffff) + 1) + x, row, n, true);
            }
        }
        s->use_vm = use;
        return len;
    }
    if (s->gen >= 8 && (op == 0x50 || op == 0x53)) {
        if (op == 0x50) {                       /* XY_COLOR_BLT: dst lo, hi, colour */
            gw_blt_init(s, &b, br00, c[1], c[4] | ((uint64_t)(c[5] & 0xffff) << 32));
            gw_blt_fill(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16, c[6]);
        } else {                                /* XY_SRC_COPY_BLT: dst, src xy, pitch, src */
            gw_blt_init(s, &b, br00, c[1], c[4] | ((uint64_t)(c[5] & 0xffff) << 32));
            gw_blt_copy(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16,
                        c[8] | ((uint64_t)(c[9] & 0xffff) << 32), (int16_t)c[7], c[6] & 0xffff, c[6] >> 16);
        }
        s->use_vm = use;
        return len;
    }
    switch (op) {
    case 0x40:                                  /* COLOR_BLT */
        gw_blt_init(s, &b, br00, c[1], c[3]);
        gw_blt_fill(s, &b, 0, 0, (c[2] & 0xffff) / b.bypp, c[2] >> 16, c[4]);
        break;
    case 0x50:                                  /* XY_COLOR_BLT */
        gw_blt_init(s, &b, br00, c[1], c[4]);
        gw_blt_fill(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16, c[5]);
        break;
    case 0x43:                                  /* SRC_COPY_BLT */
        gw_blt_init(s, &b, br00, c[1], c[3]);
        gw_blt_copy(s, &b, 0, 0, (c[2] & 0xffff) / b.bypp, c[2] >> 16, c[5], (int16_t)c[4], 0, 0);
        break;
    case 0x53:                                  /* XY_SRC_COPY_BLT */
        gw_blt_init(s, &b, br00, c[1], c[4]);
        gw_blt_copy(s, &b, c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16, c[7],
                    (int16_t)c[6], c[5] & 0xffff, c[5] >> 16);
        break;
    case 0x71: {                                /* XY_MONO_SRC_COPY_IMMEDIATE */
        uint32_t n = len > 7 ? (len - 7) * 4 : 0;
        uint8_t *data = g_malloc0(n + 4);

        for (i = 0; i < n / 4; i++) {
            stl_le_p(data + i * 4, gw_g_ld32(s, base + ((off + (7 + i) * 4) & mask)));
        }
        gw_blt_init(s, &b, br00, c[1], c[4]);
        gw_blt_mono_imm(s, &b, c[1], c[2] & 0xffff, c[2] >> 16, c[3] & 0xffff, c[3] >> 16, c[5], c[6],
                        data, n);
        g_free(data);
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "gw-i830: 2D command %02x\n", op);
        break;
    }
    s->use_vm = use;
    return len;
}

/* ---- command streamers -------------------------------------------------------------- */

/* the commands at graphics address base + (off & mask): a ring, or a batch
 * (mask all ones) */
typedef struct {
    uint64_t base;
    uint32_t off, mask;
    bool vm;                            /* a PPGTT batch (Broadwell) */
} GWCs;

static inline uint32_t gw_cs_dw(GWI830State *s, GWCs *c, uint32_t i)
{
    return gw_g_ld32(s, c->base + ((c->off + i * 4) & c->mask));
}

static bool gw_is_ring(GWI830State *s, uint32_t base)
{
    if (s->xe2 && base == 0x3ee000) {
        return true;                            /* BCS8 */
    }
    if (s->xehp && (base == 0x1a000 || base == 0x1c000 || base == 0x1e000 || base == 0x26000 || base == 0x1d8000)) {
        return true;                            /* CCS0-CCS3, VECS1 */
    }
    if (s->gen >= 11) {
        return base == 0x2000 || base == 0x22000 || base == 0x1c0000 || base == 0x1d0000 || base == 0x1c8000;
    }
    if (s->gen >= 8) {
        return base == 0x2000 || base == 0x12000 || base == 0x22000 || base == 0x1a000;
    }
    if (s->gen >= 6) {
        return base == 0x2000 || base == 0x12000 || base == 0x22000 || (base == 0x1a000 && s->hsw);
    }
    return base == 0x2000 || (base == 0x4000 && s->g4x);
}

static uint32_t gw_ring_irq(GWI830State *s, uint32_t base)
{
    int e = gw_el_index(s, base);

    if (e >= 5) {
        return e == 10 ? IRQ_BCS8_USER : e == 9 ? IRQ_VECS1_USER : IRQ_CCS_USER(e - 5);
    }
    return base == 0x4000 || base == 0x12000 || base == 0x1c0000 ? IRQ_BSD_USER : base == 0x22000 ? IRQ_BLT_USER :
           base == 0x1a000 || base == 0x1c8000 ? IRQ_VEBOX_USER : base == 0x1d0000 ? IRQ_VCS2_USER : IRQ_USER;
}

/* the register with the ring's status page address (gen 6: 0x2080 above
 * the ring) */
static uint32_t gw_hws_reg(GWI830State *s, uint32_t base)
{
    if (s->gen >= 8) {
        return base + RING_HWS_PGA;
    }
    if (s->gen >= 7) {
        return base == 0x12000 ? 0x4180 : base == 0x22000 ? 0x4280 : base == 0x1a000 ? 0x4380 : 0x4080;
    }
    return base + (s->gen >= 6 ? 0x2080 : RING_HWS_PGA);
}

/* the hardware status page: a physical address on the 830 to 965, a
 * graphics address on the G33, G4x and later */
static void gw_hws_st32(GWI830State *s, uint32_t base, uint32_t off, uint32_t v)
{
    uint32_t pga = REG(s, gw_hws_reg(s, base));

    if (s->g33 || s->g4x || s->gen >= 5) {
        gw_g_st32(s, (pga & ~0xfffu) + (off & 0xffc), v);
    } else {
        uint64_t pa = pga & ~0xfffu;

        if (s->gen >= 4) {
            pa |= (uint64_t)(pga & 0xf0) << 28;
        }
        gw_phys_st32(pa + (off & 0xffc), v);
    }
}

/* MI stores: a graphics address with the GTT bit, a physical one without */
static void gw_store(GWI830State *s, bool ggtt, uint64_t addr, uint32_t v)
{
    bool use = s->use_vm;

    if (ggtt || s->gen >= 8) {
        s->use_vm = !ggtt;                      /* Broadwell: without the GGTT bit, the PPGTT */
        gw_g_st32(s, addr, v);
        s->use_vm = use;
    } else {
        gw_phys_st32(addr, v);
    }
}

static uint32_t gw_timestamp(void)
{
    return (uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 80);    /* 12.5 MHz */
}

/* the length of a 3D command in dwords */
static uint32_t gw_3d_len(GWI830State *s, uint32_t cmd)
{
    if (s->gen >= 4) {
        uint32_t op = (cmd >> 24) & 7, subop = (cmd >> 16) & 0xff;

        if ((op == 1 && subop == 0x04) || (op == 0 && subop == 0x0b)) {
            return 1;                           /* PIPELINE_SELECT, 3DSTATE_VF_STATISTICS */
        }
        return (cmd & 0xff) + 2;
    }
    return ((cmd >> 24) & 0x1f) == 0x1d ? (cmd & 0xffff) + 2 : (cmd & 0xff) + 2;
}

/* PIPE_CONTROL: the post-sync write and the notify interrupt (965: the flags
 * in the header, then the address and the data) */
static void gw_pipe_control(GWI830State *s, uint32_t base, GWCs *c, uint32_t n, uint32_t *pulses)
{
    uint32_t cmd = gw_cs_dw(s, c, 0), addr = n > 1 ? gw_cs_dw(s, c, 1) : 0;
    bool ggtt = addr & 4;

    if (s->gen >= 6) {
        /* flags, address (bit 2: global GTT; Broadwell: 64 bits), data */
        uint32_t fl = addr, d = s->gen >= 8 ? 4 : 3;
        uint64_t a = n > 2 ? gw_cs_dw(s, c, 2) : 0;

        if (s->gen >= 8 && n > 3) {
            a |= (uint64_t)gw_cs_dw(s, c, 3) << 32;
        }
        ggtt = (s->gen < 8 && (a & 4)) || (fl & (1u << 24));
        a &= ~7ull;
        switch ((fl >> 14) & 3) {
        case 1:
            gw_store(s, ggtt, a, n > d ? gw_cs_dw(s, c, d) : 0);
            if (n > d + 1) {
                gw_store(s, ggtt, a + 4, gw_cs_dw(s, c, d + 1));
            }
            break;
        case 2:
        case 3:
            gw_store(s, ggtt, a, ((fl >> 14) & 3) == 3 ? gw_timestamp() : 0);
            gw_store(s, ggtt, a + 4, 0);
            break;
        }
        if (fl & (1 << 8)) {
            *pulses |= gw_ring_irq(s, base);
        }
        return;
    }

    switch ((cmd >> 14) & 3) {
    case 1:                                     /* write the immediate data */
        gw_store(s, ggtt, addr & ~7u, n > 2 ? gw_cs_dw(s, c, 2) : 0);
        if (n > 3) {
            gw_store(s, ggtt, (addr & ~7u) + 4, gw_cs_dw(s, c, 3));
        }
        break;
    case 2:                                     /* write the depth count */
        gw_store(s, ggtt, addr & ~7u, 0);
        gw_store(s, ggtt, (addr & ~7u) + 4, 0);
        break;
    case 3:                                     /* write the time stamp */
        gw_store(s, ggtt, addr & ~7u, gw_timestamp());
        gw_store(s, ggtt, (addr & ~7u) + 4, 0);
        break;
    }
    if (cmd & (1 << 8)) {
        *pulses |= gw_ring_irq(s, base);
    }
}

#include "gw_i830_gen3.inc"

static void gw_cs_batch(GWI830State *s, uint32_t base, uint64_t start, uint32_t end,
                        uint32_t *pulses, int depth);

/* runs the command at c; returns its length in dwords, 0 at the end of a batch */
static uint32_t gw_cs_cmd(GWI830State *s, uint32_t base, GWCs *c, uint32_t *pulses, int depth)
{
    uint32_t cmd = gw_cs_dw(s, c, 0), op, n = 1, i;

    switch (cmd >> 29) {
    case 0:                                     /* MI */
        op = (cmd >> 23) & 0x3f;
        if (op >= 0x10) {
            /* MI_FLUSH_DW's bit 7 is INVALIDATE_BSD: its length has 6 bits */
            n = (cmd & (op >= 0x20 && op <= 0x2f && op != 0x26 ? 0xff : 0x3f)) + 2;
        }
        switch (op) {
        case 0x02:                              /* MI_USER_INTERRUPT */
            *pulses |= gw_ring_irq(s, base);
            break;
        case 0x0a:                              /* MI_BATCH_BUFFER_END */
            return 0;
        case 0x14: {                            /* MI_DISPLAY_FLIP */
            int pl = (cmd >> 20) & 1;

            if (n >= 3) {
                REG(s, R_DSPSTRIDE(pl)) = gw_cs_dw(s, c, 1);
                if (s->gen >= 4) {
                    REG(s, R_DSPSURF(pl)) = gw_cs_dw(s, c, 2) & ~0xfffu;
                } else {
                    REG(s, R_DSPBASE(pl)) = gw_cs_dw(s, c, 2) & ~3u;
                }
                s->flips[pl]++;
            }
            break;
        }
        case 0x20:                              /* MI_STORE_DWORD_IMM */
            if ((cmd & 0x3f) == 1) {            /* 830-945: address, data */
                gw_store(s, cmd & (1 << 22), gw_cs_dw(s, c, 1), gw_cs_dw(s, c, 2));
            } else if (s->gen >= 8 && n >= 4) { /* Broadwell: 64-bit address, data (and data) */
                uint64_t a = gw_cs_dw(s, c, 1) | ((uint64_t)gw_cs_dw(s, c, 2) << 32);

                gw_store(s, cmd & (1 << 22), a & ~3ull, gw_cs_dw(s, c, 3));
                if (n >= 5) {
                    gw_store(s, cmd & (1 << 22), (a & ~3ull) + 4, gw_cs_dw(s, c, 4));
                }
            } else if (n >= 4) {                /* 965: reserved, address, data (and data) */
                uint64_t a = gw_cs_dw(s, c, 2) | ((uint64_t)(gw_cs_dw(s, c, 1) & 0xf) << 32);

                gw_store(s, cmd & (1 << 22), a, gw_cs_dw(s, c, 3));
                if (n >= 5) {
                    gw_store(s, cmd & (1 << 22), a + 4, gw_cs_dw(s, c, 4));
                }
            }
            break;
        case 0x21:                              /* MI_STORE_DWORD_INDEX */
            gw_hws_st32(s, base, gw_cs_dw(s, c, 1), gw_cs_dw(s, c, 2));
            if (n >= 4) {
                gw_hws_st32(s, base, gw_cs_dw(s, c, 1) + 4, gw_cs_dw(s, c, 3));
            }
            break;
        case 0x22:                              /* MI_LOAD_REGISTER_IMM */
            for (i = 1; i + 1 < n; i += 2) {
                uint32_t r = gw_cs_dw(s, c, i) & 0x3ffffc;

                if (gw_is_ring(s, r & ~0xfffu) && (r & 0xfff) >= RING_TAIL && (r & 0xfff) <= RING_CTL) {
                    continue;                   /* not the ring registers from a ring */
                }
                gw_reg_write(s, r, gw_cs_dw(s, c, i + 1));
            }
            break;
        case 0x26:                              /* MI_FLUSH_DW (gen 6): post-sync write (to memory
                                                 * or, STORE_INDEX, the status page), notify */
            if (s->gen >= 8) {                  /* 64-bit address: data in dwords 3 and 4 */
                uint64_t a = (n > 1 ? gw_cs_dw(s, c, 1) : 0) | ((uint64_t)(n > 2 ? gw_cs_dw(s, c, 2) : 0) << 32);

                if (((cmd >> 14) & 3) == 1 && n > 3 && (cmd & (1u << 21))) {   /* STORE_INDEX: in the HWS */
                    gw_hws_st32(s, base, a & 0xff8, gw_cs_dw(s, c, 3));
                } else if (((cmd >> 14) & 3) == 1 && n > 3) {
                    gw_store(s, a & 4, a & ~7ull, gw_cs_dw(s, c, 3));
                    if (n > 4) {
                        gw_store(s, a & 4, (a & ~7ull) + 4, gw_cs_dw(s, c, 4));
                    }
                }
                if (cmd & (1 << 8)) {
                    *pulses |= gw_ring_irq(s, base);
                }
            } else if (s->gen >= 6) {
                uint32_t a = n > 1 ? gw_cs_dw(s, c, 1) : 0;

                if (((cmd >> 14) & 3) == 1 && n > 2 && (cmd & (1u << 21))) {   /* STORE_INDEX: in the HWS */
                    gw_hws_st32(s, base, a & 0xff8, gw_cs_dw(s, c, 2));
                } else if (((cmd >> 14) & 3) == 1 && n > 2) {
                    gw_store(s, a & 4, a & ~7u, gw_cs_dw(s, c, 2));
                    if (n > 3) {
                        gw_store(s, a & 4, (a & ~7u) + 4, gw_cs_dw(s, c, 3));
                    }
                }
                if (cmd & (1 << 8)) {
                    *pulses |= gw_ring_irq(s, base);
                }
            }
            break;
        case 0x24:                              /* MI_STORE_REGISTER_MEM */
            if (n >= 3) {
                gw_store(s, cmd & (1 << 22), gw_cs_dw(s, c, 2),
                         gw_reg_read(s, gw_cs_dw(s, c, 1) & 0x3ffffc));
            }
            break;
        case 0x30:                              /* MI_BATCH_BUFFER (830): start, end */
            if (depth == 0 && n >= 3) {
                gw_cs_batch(s, base, gw_cs_dw(s, c, 1) & ~3u, gw_cs_dw(s, c, 2), pulses, depth + 1);
            }
            break;
        case 0x31:                              /* MI_BATCH_BUFFER_START: a graphics address */
            if (s->gen >= 8 && depth < 2) {     /* 64-bit; bit 8: PPGTT; bit 22: second level */
                bool use = s->use_vm;
                uint64_t a = (gw_cs_dw(s, c, 1) & ~3u) | ((uint64_t)(n > 2 ? gw_cs_dw(s, c, 2) : 0) << 32);

                s->use_vm = (cmd & (1 << 8)) != 0;
                gw_cs_batch(s, base, a, 0, pulses, depth + 1);
                s->use_vm = use;
                if (depth == 1 && !(cmd & (1 << 22))) {
                    return 0;                   /* a chained batch: this one ends */
                }
            } else if (depth == 0) {
                gw_cs_batch(s, base, gw_cs_dw(s, c, 1) & ~3u, 0, pulses, depth + 1);
            }
            break;
        }
        break;
    case 2:                                     /* 2D */
        s->fenced = s->gen == 3;
        n = gw_blt_cmd(s, c->base, c->off, c->mask, s->use_vm || (s->gen >= 8 && depth == 0 && s->vm.on));
        s->fenced = false;
        break;
    case 3:                                     /* 3D: drawn on gen 3, else parsed */
        n = gw_3d_len(s, cmd);
        if (s->gen == 3) {
            n = gw3_cmd(s, c, n);
            break;
        }
        if ((cmd >> 16) == 0x7a00) {
            gw_pipe_control(s, base, c, n, pulses);
        }
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "gw-i830: command %08x\n", cmd);
        break;
    }
    return n;
}

/* a batch buffer runs to MI_BATCH_BUFFER_END (or to its end address) */
static void gw_cs_batch(GWI830State *s, uint32_t base, uint64_t start, uint32_t end,
                        uint32_t *pulses, int depth)
{
    GWCs c = { start, 0, 0xffffffffu, s->use_vm };
    int guard = 0;

    if (s->g3) {
        gw3_flush_tlb(s->g3);
    }
    while (guard++ < 0x100000) {
        uint32_t n;

        if (end && start + c.off >= end) {
            break;
        }
        n = gw_cs_cmd(s, base, &c, pulses, depth);
        if (!n) {
            break;
        }
        c.off += n * 4;
    }
}

/* the commands of a ring from head to tail (a graphics address, the
 * ring's control word); returns the new head, bits 21-31 counting the
 * wraps */
static uint32_t gw_ring_exec(GWI830State *s, uint32_t base, uint32_t start, uint32_t ctl, uint32_t headr,
                             uint32_t tailr, uint32_t *pulses)
{
    uint32_t size = (ctl & 0x001ff000) + 0x1000, mask = size - 1;
    uint32_t head = headr & 0x001ffffc & mask, tail = tailr & 0x001ffff8 & mask, wraps = headr >> 21;
    GWCs c = { start & 0xfffff000, 0, mask, false };
    int guard = 0;

    while (head != tail && guard++ < 0x40000) {
        uint32_t n;

        c.off = head;
        n = gw_cs_cmd(s, base, &c, pulses, 0);
        if (!n) {
            n = 1;
        }
        if (head + n * 4 >= size) {
            wraps++;
        }
        head = (head + n * 4) & mask;
    }
    return ((wraps & 0x7ff) << 21) | head;
}

/* Broadwell: an engine's context status buffer gets an event (status,
 * context ID): the six entries in registers and in the status page
 * (dwords 0x10-0x1b, the write pointer in 0x1f) */
static int gw_el_index(GWI830State *s, uint32_t base)
{
    if (s->xehp) {
        switch (base) {
        case 0x1a000:
            return 5;
        case 0x1c000:
            return 6;
        case 0x1e000:
            return 7;
        case 0x26000:
            return 8;
        case 0x1d8000:
            return 9;
        case 0x3ee000:
            return 10;
        }
    }
    switch (base) {
    case 0x22000:
        return 1;
    case 0x12000: case 0x1c0000:
        return 2;
    case 0x1a000: case 0x1c8000:
        return 3;
    case 0x1d0000:
        return 4;
    }
    return 0;
}

static uint32_t gw_cs_irq(GWI830State *s, uint32_t base)
{
    static const uint32_t cs[GW_ENGINES] = { IRQ_CS_RCS, IRQ_CS_BCS, IRQ_CS_VCS, IRQ_CS_VECS, IRQ_CS_VCS2 };

    return cs[gw_el_index(s, base)];
}

/* the status buffer: six entries to Skylake, twelve from Ice Lake (six
 * more registers at 0x3c0; the write pointer in status page dword 0x2f) */
static void gw_el_csb(GWI830State *s, uint32_t base, uint32_t status, uint32_t id)
{
    int n = s->gen >= 11 ? 12 : 6, wp = (s->el[gw_el_index(s, base)].csb_wp + 1) % n;
    uint32_t mr = wp < 6 ? base + 0x370 + wp * 8 : base + 0x3c0 + (wp - 6) * 8;

    s->el[gw_el_index(s, base)].csb_wp = wp;
    if (s->trace) {
        fprintf(stderr, "gw-i830: engine %x event %d: %08x %08x\n", base, wp, status, id);
    }
    REG(s, mr) = status;
    REG(s, mr + 4) = id;
    gw_hws_st32(s, base, (0x10 + wp * 2) * 4, status);
    gw_hws_st32(s, base, (0x11 + wp * 2) * 4, id);
    gw_hws_st32(s, base, (s->gen >= 11 ? 0x2f : 0x1f) * 4, wp);
    REG(s, base + 0x3a0) = (REG(s, base + 0x3a0) & ~(n == 12 ? 0xfu : 7u)) | wp;
}

/* a context runs: its ring (start, control, head, tail) and address
 * space from its register state page, the head written back */
static void gw_el_run(GWI830State *s, uint32_t base, uint64_t desc, uint32_t *pulses)
{
    uint32_t st = ((uint32_t)desc & 0xfffff000u) + 0x1000, head, start, ctl, tail;
    int i;

    head = gw_g_ld32(s, st + CTXR_HEAD * 4);
    tail = gw_g_ld32(s, st + CTXR_TAIL * 4);
    start = gw_g_ld32(s, st + CTXR_START * 4);
    ctl = gw_g_ld32(s, st + CTXR_CTL * 4);
    s->vm.lvl4 = ((desc >> 3) & 3) == 3;
    for (i = 0; i < 4; i++) {
        s->vm.pdp[i] = gw_g_ld32(s, st + CTXR_PDP_LDW(i) * 4) |
                       ((uint64_t)gw_g_ld32(s, st + CTXR_PDP_UDW(i) * 4) << 32);
    }
    s->vm.on = s->vm.pdp[0] != 0;
    REG(s, base + RING_START) = start;
    REG(s, base + RING_CTL) = ctl;
    REG(s, base + RING_TAIL) = tail;
    head = gw_ring_exec(s, base, start, ctl, head, tail, pulses);
    REG(s, base + RING_HEAD) = head;
    REG(s, base + RING_ACTHD) = start + (head & 0x001ffffc);
    gw_g_st32(s, st + CTXR_HEAD * 4, head);
    if (s->trace) {
        fprintf(stderr, "gw-i830: engine %x context %08x%08x ring %08x to %x\n", base, (uint32_t)(desc >> 32),
                (uint32_t)desc, start, head & 0x1fffff);
    }
}

/* the engine runs element 0, then element 1, at once; the status buffer
 * tells idle to active, element switch, complete to idle (Tiger Lake:
 * the contexts switched to and away from by software ID, 0x7ff idle) */
static void gw_el_submit(GWI830State *s, uint32_t base, uint64_t d0, uint64_t d1)
{
    uint32_t pulses = 0, id0 = ((uint32_t)(d0 >> 32) >> 5) & 0x7ff, id1 = ((uint32_t)(d1 >> 32) >> 5) & 0x7ff;
    bool g12 = s->gen >= 12;

    if (!(d0 & 1)) {
        return;
    }
    if (g12) {
        gw_el_csb(s, base, 1 | (id0 << 15), 0x7ffu << 15);
    } else {
        gw_el_csb(s, base, 1, (uint32_t)(d0 >> 32));             /* idle to active */
    }
    gw_el_run(s, base, d0, &pulses);
    if (d1 & 1) {
        if (g12) {
            gw_el_csb(s, base, id1 << 15, id0 << 15);
        } else {
            gw_el_csb(s, base, 0x14, (uint32_t)(d0 >> 32));       /* complete, element switch */
        }
        gw_el_run(s, base, d1, &pulses);
        id0 = id1;
        d0 = d1;
    }
    if (g12) {
        gw_el_csb(s, base, 0x7ffu << 15, id0 << 15);
    } else {
        gw_el_csb(s, base, 0x18, (uint32_t)(d0 >> 32));           /* complete, active to idle */
    }
    gw_irq_update(s, pulses | gw_cs_irq(s, base));
}

/* ELSP: four dwords (element 1 high, low; element 0 high, low) submit */
static void gw_elsp_write(GWI830State *s, uint32_t base, uint32_t v)
{
    int e = gw_el_index(s, base);

    s->el[e].q[s->el[e].nq++] = v;
    if (s->el[e].nq < 4) {
        return;
    }
    s->el[e].nq = 0;
    gw_el_submit(s, base, ((uint64_t)s->el[e].q[2] << 32) | s->el[e].q[3],
                 ((uint64_t)s->el[e].q[0] << 32) | s->el[e].q[1]);
}

/* a ring runs from its head to its tail; bits 21-31 of the head count the
 * wraps */
static void gw_ring_run(GWI830State *s, uint32_t base)
{
    uint32_t ctl = REG(s, base + RING_CTL), size = (ctl & 0x001ff000) + 0x1000, mask = size - 1;
    uint32_t headr = REG(s, base + RING_HEAD), head = headr & 0x001ffffc & mask;
    uint32_t tail = REG(s, base + RING_TAIL) & 0x001ffff8 & mask, wraps = headr >> 21, pulses = 0;
    GWCs c;
    int guard = 0;

    if (!(ctl & RING_ENABLE) || (s->gen >= 3 && (REG(s, base + RING_MI_MODE) & MODE_STOP_RING)) ||
        s->gen >= 8) {
        return;
    }
    c.base = REG(s, base + RING_START) & 0xfffff000;
    c.mask = mask;
    c.vm = false;
    while (head != tail && guard++ < 0x40000) {
        uint32_t n;

        c.off = head;
        n = gw_cs_cmd(s, base, &c, &pulses, 0);
        if (!n) {
            n = 1;
        }
        if (head + n * 4 >= size) {
            wraps++;
        }
        head = (head + n * 4) & mask;
    }
    REG(s, base + RING_HEAD) = ((wraps & 0x7ff) << 21) | head;
    REG(s, s->gen >= 4 ? base + RING_ACTHD : R_ACTHD_I830) = c.base + head;
    if (pulses) {
        gw_irq_update(s, pulses);
    }
}

/* ---- GMBUS -------------------------------------------------------------------------- */

static void gw_gmbus_stop(GWI830State *s)
{
    if (s->gm_started) {
        i2c_end_transfer(s->i2c);
        s->gm_started = false;
    }
    s->gm_left = 0;
    s->gm_status &= ~(GMBUS_ACTIVE | GMBUS_HW_WAIT | GMBUS_HW_RDY);
}

static void gw_gmbus_send(GWI830State *s, uint32_t data, uint32_t n)
{
    uint32_t i;

    for (i = 0; i < n && i < s->gm_left; i++) {
        i2c_send(s->i2c, (data >> (i * 8)) & 0xff);
    }
    s->gm_left -= MIN(n, s->gm_left);
}

/* the data phase is over: wait (HW_WAIT_PHASE) or stop */
static void gw_gmbus_phase_done(GWI830State *s)
{
    uint32_t cycle = (REG(s, R_GMBUS1) >> 25) & 7;

    if (cycle & 4) {
        gw_gmbus_stop(s);
    } else {
        s->gm_status = (s->gm_status & ~GMBUS_HW_RDY) | GMBUS_HW_WAIT | GMBUS_ACTIVE;
    }
}

static void gw_gmbus1_write(GWI830State *s, uint32_t v)
{
    uint32_t cycle = (v >> 25) & 7, count = (v >> 16) & 0x1ff, addr = (v >> 1) & 0x7f, i;
    bool rd = v & 1;

    REG(s, R_GMBUS1) = v;
    if (v & GMBUS_SW_CLR_INT) {
        gw_gmbus_stop(s);
        s->gm_status = 0;
        return;
    }
    if (!(v & GMBUS_SW_RDY)) {
        return;
    }
    if (!count && !(cycle & 2)) {
        if (cycle & 4) {                        /* STOP */
            gw_gmbus_stop(s);
        }
        return;
    }
    s->gm_status &= ~(GMBUS_HW_WAIT | GMBUS_HW_RDY | GMBUS_SATOER);
    if ((REG(s, R_GMBUS0) & (s->gen >= 11 ? 0x1f : 7)) != s->ddc_pin) {
        gw_gmbus_stop(s);
        s->gm_status |= GMBUS_SATOER;           /* nothing on the other pins */
        return;
    }
    if (cycle & 2) {                            /* INDEX: the index byte, then a repeated start */
        if (i2c_start_send(s->i2c, addr)) {
            goto nak;
        }
        i2c_send(s->i2c, (v >> 8) & 0xff);
        s->gm_started = true;
    }
    if (i2c_start_transfer(s->i2c, addr, rd)) {
        goto nak;
    }
    s->gm_started = true;
    s->gm_read = rd;
    s->gm_left = count;
    s->gm_status |= GMBUS_ACTIVE;
    if (rd) {
        for (i = 0; i < count && i < sizeof(s->gm_buf); i++) {
            s->gm_buf[i] = i2c_recv(s->i2c);
        }
        s->gm_pos = 0;
        if (s->gm_left) {
            s->gm_status |= GMBUS_HW_RDY;
        } else {
            gw_gmbus_phase_done(s);
        }
    } else {
        gw_gmbus_send(s, REG(s, R_GMBUS3), 4);  /* the first dword waits in GMBUS3 */
        if (s->gm_left) {
            s->gm_status |= GMBUS_HW_RDY;
        } else {
            gw_gmbus_phase_done(s);
        }
    }
    return;
nak:
    gw_gmbus_stop(s);
    s->gm_status |= GMBUS_SATOER;
}

static uint32_t gw_gmbus3_read(GWI830State *s)
{
    uint32_t v = 0, i;

    if (!s->gm_read || !s->gm_left) {
        return REG(s, R_GMBUS3);
    }
    for (i = 0; i < 4 && s->gm_left; i++, s->gm_left--) {
        v |= (uint32_t)s->gm_buf[s->gm_pos++ % sizeof(s->gm_buf)] << (i * 8);
    }
    if (!s->gm_left) {
        gw_gmbus_phase_done(s);
    }
    return v;
}

static void gw_gmbus3_write(GWI830State *s, uint32_t v)
{
    REG(s, R_GMBUS3) = v;
    if (s->gm_read || !s->gm_left || !(s->gm_status & GMBUS_ACTIVE)) {
        return;
    }
    gw_gmbus_send(s, v, 4);
    if (!s->gm_left) {
        gw_gmbus_phase_done(s);
        s->gm_status |= GMBUS_HW_RDY;           /* the last dword went out */
    }
}

/* ---- display ------------------------------------------------------------------ */

/* Lynx Point sideband: the value last written to a register */
static uint32_t *gw_sbi_reg(GWI830State *s, uint8_t dest, uint16_t addr, bool add)
{
    int i;

    for (i = 0; i < s->sbi_n; i++) {
        if (s->sbi[i].addr == addr && s->sbi[i].dest == dest) {
            return &s->sbi[i].val;
        }
    }
    if (!add || s->sbi_n == ARRAY_SIZE(s->sbi)) {
        return NULL;
    }
    s->sbi[s->sbi_n].addr = addr;
    s->sbi[s->sbi_n].dest = dest;
    s->sbi[s->sbi_n].val = 0;
    return &s->sbi[s->sbi_n++].val;
}

static uint32_t gw_sbi_get(GWI830State *s, uint8_t dest, uint16_t addr)
{
    uint32_t *v = gw_sbi_reg(s, dest, addr, false);

    return v ? *v : 0;
}

/* a sideband transaction: done at once, with success */
static void gw_sbi_ctl_write(GWI830State *s, uint32_t v)
{
    uint8_t dest = (v >> 16) & 1;
    uint16_t addr = REG(s, R_SBI_ADDR) >> 16;

    if (v & 1) {
        if (v & 0x100) {
            uint32_t *r = gw_sbi_reg(s, dest, addr, true);

            if (r) {
                *r = REG(s, R_SBI_DATA);
            }
        } else {
            REG(s, R_SBI_DATA) = gw_sbi_get(s, dest, addr);
        }
    }
    REG(s, R_SBI_CTL_STAT) = v & ~7u;           /* ready, response: success */
}

/* Haswell: the pipe drives the analog port when its transcoder's DDI
 * function goes to port E (FDI to the PCH); the pixel clock is iCLKIP's,
 * 172.8 GHz divided by (divsel + 2) * 64 + phaseinc, halved with auxdiv */
static uint32_t gw_iclkip_khz(GWI830State *s, int p)
{
    uint32_t f = REG(s, R_TRANS_DDI_FUNC_CTL(p)), ph, div;

    if (!(f & 0x80000000u) || ((f >> 28) & 7) != PORT_E || !(REG(s, R_PIXCLK_GATE) & 1) ||
        (gw_sbi_get(s, 0, 0x060c) & 1)) {
        return 0;
    }
    ph = gw_sbi_get(s, 0, 0x0600);
    div = (((ph >> 1) & 0x7f) + 2) * 64 + ((ph >> 8) & 0x7f);
    div <<= (gw_sbi_get(s, 0, 0x0610) >> 4) & 1;
    return div ? (uint32_t)((172800000ull + div / 2) / div) : 0;
}

/* Skylake: the pipe's transcoder drives the DDI its function names; the
 * DDI's clock is the DPLL DPLL_CTRL2 picks; an HDMI DPLL's frequency is
 * the DCO (24 MHz times integer and fraction) over p * q * k * 5; HDMI's
 * pixel clock is that (8 bits a colour) */
static int gw_skl_port(GWI830State *s, int p)
{
    uint32_t f = REG(s, R_TRANS_DDI_FUNC_CTL(p));

    if (s->gen >= 12) {                         /* Tiger Lake: port + 1 in bits 27-30 */
        return f & 0x80000000u ? (int)((f >> 27) & 0xf) - 1 : -1;
    }
    return f & 0x80000000u ? (int)((f >> 28) & 7) : -1;
}

static uint32_t gw_skl_port_khz(GWI830State *s, int p)
{
    static const uint32_t pd[8] = { 1, 2, 3, 0, 7, 0, 0, 0 }, kd[4] = { 5, 2, 3, 1 };
    int port = gw_skl_port(s, p), id;
    uint32_t c1, c2, q, div;
    uint64_t dco;

    if (port < 1 || port > 3) {
        return 0;
    }
    id = (REG(s, R_DPLL_CTRL2) >> (port * 3 + 1)) & 3;
    if (!id || !(REG(s, R_DPLL_CTRL1) & (1u << (id * 6 + 5)))) {
        return 0;                               /* DPLL0, or a DPLL not in HDMI mode */
    }
    c1 = REG(s, R_DPLL_CFGCR1(id));
    if (!(c1 & 0x80000000u)) {
        return 0;
    }
    c2 = REG(s, R_DPLL_CFGCR2(id));
    q = c2 & 0x80 ? (c2 >> 8) & 0xff : 1;
    div = pd[(c2 >> 2) & 7] * (q ? q : 1) * kd[(c2 >> 5) & 3] * 5;
    dco = (uint64_t)(c1 & 0x1ff) * 24000 + (uint64_t)((c1 >> 9) & 0x7fff) * 24000 / 0x8000;
    return div ? (uint32_t)(dco / div) : 0;
}

/* Ice Lake: a combo PHY's DDI clock is the combo DPLL DPCLKA_CFGCR0
 * picks (unless its clock is off): 24 MHz times the DCO's integer and
 * fraction over p * q * k * 5 */
static uint32_t gw_icl_port_khz(GWI830State *s, int p)
{
    int port = gw_skl_port(s, p), pll;
    uint32_t c0, c1, p0, q, k, div, sel = REG(s, R_DPCLKA_CFGCR0);
    uint64_t dco;

    if (s->adls && port >= 3) {
        port -= 2;                              /* TC1 is DDI B's PHY */
    }
    if (port < 0 || port > 1 || (sel & (1u << (port ? 11 : 10)))) {
        return 0;
    }
    pll = (sel >> (port * 2)) & 3;
    if (pll > (s->adls ? 3 : 1) || !(REG(s, pll == 3 ? 0x46030 : R_ICL_DPLL_EN(pll)) & 0x80000000u)) {
        return 0;
    }
    c0 = REG(s, R_ICL_CFGCR0(pll));
    c1 = REG(s, R_ICL_CFGCR1(pll));
    p0 = (c1 >> 2) & 0xf;
    p0 = p0 == 1 ? 2 : p0 == 2 ? 3 : p0 == 4 ? 5 : p0 == 8 ? 7 : 0;
    k = (c1 >> 6) & 7;
    k = k == 1 ? 1 : k == 2 ? 2 : k == 4 ? 3 : 0;
    q = c1 & (1u << 9) ? (c1 >> 10) & 0xff : 1;
    div = p0 * q * k * 5;
    dco = (uint64_t)(c0 & 0x3ff) * 24000 + (uint64_t)((c0 >> 10) & 0x7fff) * 24000 / 0x8000;
    return div ? (uint32_t)(dco / div) : 0;
}

/* Arc: DDIs A to D have a SNPS PHY with a PLL of its own (MPLLB); as i915's
 * intel_mpllb_calc_port_clock */
#define R_SNPS(phy, r)  (0x168000 + (phy) * 0x1000 + (r))
static uint32_t gw_dg2_port_khz(GWI830State *s, int p)
{
    int port = gw_skl_port(s, p);
    uint32_t div, div2, f1, f2, ref, mul, txd;
    uint64_t q, rem;

    if (port < 0 || port > 3 || !(REG(s, port == 3 ? 0x4601c : R_ICL_DPLL_EN(port)) & 0x80000000u)) {
        return 0;
    }
    div = REG(s, R_SNPS(port, 0x04));
    div2 = REG(s, R_SNPS(port, 0x1c));
    f1 = REG(s, R_SNPS(port, 0x08));
    f2 = REG(s, R_SNPS(port, 0x0c));
    if (!((div2 >> 12) & 7)) {
        return 0;
    }
    ref = 100000 >> (((div2 >> 12) & 7) - 1);
    mul = (div2 & 0xfff) / 2 + 16;
    txd = (div >> 5) & 7;
    q = f1 & 0x80000000u ? f2 & 0xffff : 0;
    rem = f1 & 0x80000000u && (f1 & 0xffff) ? (uint64_t)ref * (f2 >> 16) / (f1 & 0xffff) : 0;
    return (uint32_t)(((uint64_t)ref * (((uint64_t)mul << 16) + q) + rem) / (10ull << (txd + 16)));
}

/* Battlemage: the PHY of a display port is a C20, reached over a message bus
 * (two lanes, 8-bit registers); its PLL settings lie in an SRAM behind six of
 * these registers, in two sets, of which bit 0 of register D00h picks one. As
 * intel_c20pll_calc_port_clock */
#define R_CX0_BUF1      0x16f200                /* PORT_BUF_CTL1 of port TC1 */
#define R_CX0_M2P(l)    (0x16f240 + (l) * 4)    /* the message bus: what the driver sends */
#define R_CX0_P2M(l)    (0x16f248 + (l) * 4)    /* and the PHY's answer */
#define R_CX0_CLOCK     0x16f260                /* PORT_CLOCK_CTL */

static void gw_cx0_send(GWI830State *s, int l, uint32_t v)
{
    uint32_t cmd = (v >> 27) & 0xf, a = v & 0xfff;
    uint8_t d = v >> 16, *c = s->cx0[l];

    REG(s, R_CX0_M2P(l)) = v & ~((1u << 31) | (1u << 15));    /* done at once */
    if (!(v & (1u << 31))) {
        return;
    }
    if (cmd == 3) {
        if (a == 0xc08 || a == 0xc09) {         /* the SRAM's word at the read address */
            uint16_t w = s->c20[c[0xc06] | (c[0xc07] << 8)];

            c[a] = a == 0xc08 ? w & 0xff : w >> 8;
        }
        REG(s, R_CX0_P2M(l)) = (1u << 31) | (4u << 27) | ((uint32_t)c[a] << 16);
        return;
    }
    if (cmd != 1 && cmd != 2) {
        return;
    }
    c[a] = d;
    if (a == 0xc04) {                           /* the low data byte goes last */
        s->c20[c[0xc02] | (c[0xc03] << 8)] = c[0xc04] | (c[0xc05] << 8);
    }
    if (cmd == 2) {                             /* committed: acknowledged */
        REG(s, R_CX0_P2M(l)) = (1u << 31) | (5u << 27);
    }
}

static uint32_t gw_c20_port_khz(GWI830State *s, int p)
{
    bool b = s->cx0[0][0xd00] & 1, mb, fen;
    const uint16_t *tx = &s->c20[b ? 0xcf5a : 0xcf5e], *m;
    uint32_t txdiv, mdiv, fb4 = 0, frac = 0, ref, vco;

    if (gw_skl_port(s, p) != s->port || !(REG(s, R_CX0_CLOCK) & (1u << 31))) {
        return 0;
    }
    mb = tx[0] & 0x80;                          /* MPLLB (up to 8.1 Gbit/s, HDMI TMDS) or MPLLA; words count down */
    m = &s->c20[mb ? (b ? 0xccb6 : 0xccc2) : (b ? 0xce4d : 0xce58)];
    fen = m[-6] & (1u << (mb ? 13 : 14));
    txdiv = mb ? (m[0] >> 13) & 7 : (m[-1] >> 8) & 7;
    mdiv = (m[-6] >> 10) & 7;
    if (!mb) {
        fb4 = (m[0] >> 13) & 1;
    }
    if (fen && m[-7]) {
        frac = m[-8] + (m[-9] + m[-7] / 2) / m[-7];
    }
    ref = (38400u * (2u << fb4) + (1u << mdiv) / 2) >> mdiv;
    vco = (uint32_t)((((uint64_t)ref * (((uint32_t)(m[0] & 0xfff) << 15) + frac) >> 17) + 5) / 10);
    return vco << (mb ? 1 : 2) >> txdiv >> (tx[0] & 7);
}

/* the text mode's 28.32 MHz clock as the video BIOS leaves it (registers of
 * the driver's own computation for that clock) */
static void gw_c20_bios(GWI830State *s)
{
    static const uint16_t tx[3] = { 0xbe88, 0x9800, 0x0000 }, cmn[4] = { 0x0500, 0x0005, 0x0000, 0x0000 };
    static const uint16_t mpllb[11] = { 0xa0ec, 0x7dff, 0x0a06, 0xbe40, 0x0000, 0x0000, 0x2200, 0xffff,
                                        0x0222, 0x2222, 0x0000 };
    int i;

    memset(s->cx0, 0, sizeof(s->cx0));
    memset(s->c20, 0, sizeof(s->c20));
    for (i = 0; i < 3; i++) {
        s->c20[0xcf5e - i] = tx[i];
    }
    for (i = 0; i < 4; i++) {
        s->c20[0xce8e - i] = cmn[i];
    }
    for (i = 0; i < 11; i++) {
        s->c20[0xccc2 - i] = mpllb[i];
    }
}

/* pixel clock (kHz) from the pipe's DPLL and the FP register it selects */
static uint32_t gw_dot_khz(GWI830State *s, int p)
{
    int d = p;
    hwaddr rd, rf0, rf1;

    if (s->xe2) {
        return gw_c20_port_khz(s, p);
    }
    if (s->xehp) {
        return gw_dg2_port_khz(s, p);
    }
    if (s->gen >= 11) {
        return gw_icl_port_khz(s, p);
    }
    if (s->gen >= 9) {
        return gw_skl_port_khz(s, p);
    }
    if (s->hsw) {
        return gw_iclkip_khz(s, p);
    }
    if (s->gen >= 6 && (REG(s, R_PCH_DPLL_SEL) & (8u << (p * 4)))) {
        d = (REG(s, R_PCH_DPLL_SEL) >> (p * 4)) & 1;    /* Cougar Point: the transcoder's DPLL */
    }
    rd = s->gen >= 5 ? R_PCH_DPLL(d) : R_DPLL(p);
    rf0 = s->gen >= 5 ? R_PCH_FP0(d) : R_FP0(p);
    rf1 = s->gen >= 5 ? R_PCH_FP1(d) : R_FP1(p);
    uint32_t dpll = REG(s, rd), fp = REG(s, (dpll & (1 << 8)) ? rf1 : rf0);
    uint32_t m1 = (fp >> 8) & 0x3f, m2 = fp & 0x3f, n = (fp >> 16) & 0x3f;
    uint32_t m = 5 * (m1 + 2) + (m2 + 2), pd;
    uint64_t vco;

    if (!(dpll & 0x80000000)) {
        return 0;
    }
    if (s->gen == 2) {
        uint32_t p1 = (dpll & (1 << 21)) ? 0 : (dpll >> 16) & 0x1f, p2 = (dpll >> 23) & 1;

        vco = 48000ull * m / (n + 2);
        pd = (p1 + 2) * (1u << (p2 + 1));
    } else {
        uint32_t p1o = (dpll >> 16) & 0xff;
        uint32_t p1 = (dpll & (1 << 21)) ? 1 : p1o ? ctz32(p1o) + 1 : 0, p2 = (dpll >> 24) & 1;

        vco = (s->gen >= 5 ? 120000ull : 96000ull) * m / (n + 2);     /* the PCH: 120 MHz */
        pd = (p1 ? p1 : 1) * (p2 ? 5 : 10);
    }
    return pd ? (uint32_t)(vco / pd) : 0;
}

static bool gw_pipe_on(GWI830State *s, int p)
{
    return REG(s, R_PIPECONF(p)) & PIPE_ENABLE;
}

static int gw_htotal(GWI830State *s, int p)
{
    return ((REG(s, R_HTOTAL(p)) >> 16) & 0x1fff) + 1;
}

static int gw_vtotal(GWI830State *s, int p)
{
    return ((REG(s, R_VTOTAL(p)) >> 16) & 0x1fff) + 1;
}

static bool gw_timings_ok(GWI830State *s, int p)
{
    return gw_dot_khz(s, p) > 1000 && gw_htotal(s, p) > 64 && gw_vtotal(s, p) > 64;
}

static int64_t gw_frame_ns(GWI830State *s, int p)
{
    if (gw_pipe_on(s, p) && gw_timings_ok(s, p)) {
        int64_t ns = (int64_t)gw_htotal(s, p) * gw_vtotal(s, p) * 1000000 / gw_dot_khz(s, p);

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_vt(GWI830State *s, int p)
{
    return gw_timings_ok(s, p) ? gw_vtotal(s, p) : 525;
}

/* the first line of the vertical blank */
static int gw_vbstart(GWI830State *s, int p)
{
    int vbs = (REG(s, R_VBLANK(p)) & 0x1fff) + 1, vt = gw_vt(s, p);

    return gw_timings_ok(s, p) && vbs < vt ? vbs : vt * 480 / 525;
}

/* frames begun since the pipe started, and the time into the current one */
static int64_t gw_frames(GWI830State *s, int p, int64_t *into)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), f = gw_frame_ns(s, p);
    int64_t t = MAX(now - s->pipe[p].start, 0);

    *into = t % f;
    return t / f;
}

static uint32_t gw_scanline(GWI830State *s, int p)
{
    int64_t into;

    if (!gw_pipe_on(s, p)) {
        return 0;                               /* a stopped pipe holds its line */
    }
    gw_frames(s, p, &into);
    return (uint32_t)(into * gw_vt(s, p) / gw_frame_ns(s, p));
}

/* 915-965: the frame counter (bits 8-23 in PIPEFRAME, 0-7 in the top of
 * PIPEFRAMEPIXEL) counts at the start of the active lines, the pixel
 * counter from there; G4x: PIPE_FRMCOUNT counts vertical blanks */
static uint32_t gw_frame_reg(GWI830State *s, int p, bool pixel)
{
    int64_t into, n;
    int64_t f = gw_frame_ns(s, p);

    if (!gw_pipe_on(s, p)) {
        return 0;
    }
    n = gw_frames(s, p, &into);
    if (s->g4x) {
        if (pixel) {
            return s->flips[p];
        }
        return (uint32_t)(n + (into * gw_vt(s, p) / f >= gw_vbstart(s, p) ? 1 : 0));
    }
    if (pixel) {
        int64_t px = into * gw_htotal(s, p) * gw_vt(s, p) / f;

        return ((uint32_t)(n & 0xff) << 24) | ((uint32_t)px & 0xffffff);
    }
    return (uint32_t)(n >> 8) & 0xffff;
}

static void gw_vblank_arm(GWI830State *s, int p)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), f = gw_frame_ns(s, p), into, t;
    int64_t vb = f * gw_vbstart(s, p) / gw_vt(s, p);

    gw_frames(s, p, &into);
    t = now - into + vb;
    if (t <= now) {
        t += f;
    }
    timer_mod(&s->pipe[p].timer, t);
}

/* a DSB program: 8-byte instructions (data, then opcode << 24 and the
 * register) from HEAD to TAIL in the GGTT. Register writes (byte enables
 * in bits 20-23), indexed writes (a count, then the values for one
 * register), an interrupt (DSB_PROG_INT, and the pipe's DSB bit); waits
 * and polls end at once: a program that waits for a vblank runs at the
 * pipe's next one */
static bool gw_dsb_waits(GWI830State *s, int p, int id)
{
    uint32_t a = REG(s, R_DSB(p, id)), t = REG(s, R_DSB(p, id) + 4);
    int guard = 0;

    if (REG(s, R_DSB(p, id) + 8) & (1u << 28)) {
        return true;                            /* DSB_WAIT_FOR_VBLANK */
    }
    while (a < t && guard++ < 0x10000) {
        uint32_t lo = gw_g_ld32(s, a), op = gw_g_ld32(s, a + 4) >> 24;

        if (op == 0x3 || op == 0x4 || op == 0x5 || op == 0x6) {
            return true;
        }
        a += op == 0x9 ? 8 + ((lo + 1) & ~1u) * 4 : 8;
    }
    return false;
}

static void gw_dsb_run(GWI830State *s, int p, int id)
{
    hwaddr d = R_DSB(p, id);
    uint32_t a = REG(s, d), t = REG(s, d + 4);
    int guard = 0;

    while (a < t && guard++ < 0x10000) {
        uint32_t lo = gw_g_ld32(s, a), hi = gw_g_ld32(s, a + 4), op = hi >> 24, i;
        hwaddr reg = hi & 0xffffc;

        switch (op) {
        case 0x1: {                             /* MMIO_WRITE */
            uint32_t be = (hi >> 20) & 0xf, m = 0;

            for (i = 0; i < 4; i++) {
                m |= be & (1u << i) ? 0xffu << (i * 8) : 0;
            }
            gw_reg_write(s, reg, (gw_reg_read(s, reg) & ~m) | (lo & m));
            break;
        }
        case 0x9:                               /* INDEXED_WRITE: lo values to one register */
            for (i = 0; i < lo; i++) {
                gw_reg_write(s, reg, gw_g_ld32(s, a + 8 + i * 4));
            }
            a += ((lo + 1) & ~1u) * 4;
            break;
        case 0x7:                               /* INTERRUPT */
            REG(s, d + 0x28) |= 1;
            if (REG(s, d + 0x28) & (1u << 16)) {
                gw_bank_latch(s, R_DE_PIPE(p), 1u << (13 + id));
            }
            break;
        }
        a += 8;
    }
    REG(s, d + 0x2c) = t;                       /* CURRENT_HEAD */
    REG(s, d + 8) &= ~1u;                       /* not busy */
    gw_irq_update(s, 0);
}

static void gw_vblank(GWI830State *s, int p)
{
    if (gw_pipe_on(s, p) && s->gen >= 8) {
        int id;

        gw_bank_latch(s, R_DE_PIPE(p), 1);      /* GEN8_PIPE_VBLANK */
        for (id = 0; id < 3 && s->gen >= 12; id++) {
            if (s->dsb_pending[p] & (1u << id)) {
                s->dsb_pending[p] &= ~(1u << id);
                gw_dsb_run(s, p, id);
            }
        }
        gw_irq_update(s, 0);
    } else if (gw_pipe_on(s, p) && s->gen >= 5) {
        uint32_t b = s->gen >= 7 ? (p ? DE7_PIPEB_VBLANK : DE7_PIPEA_VBLANK) :
                     (p ? DE_PIPEB_VBLANK : DE_PIPEA_VBLANK);

        REG(s, R_DEIIR) |= b & ~REG(s, R_DEIMR);
        gw_irq_update(s, 0);
    } else if (gw_pipe_on(s, p)) {
        REG(s, R_PIPESTAT(p)) |= STAT_VBLANK | (s->gen >= 4 ? STAT_VBLANK_START : 0);
        gw_irq_update(s, 0);
    }
    gw_vblank_arm(s, p);
}

static void gw_vblank_a(void *opaque)
{
    gw_vblank(opaque, 0);
}

static void gw_vblank_b(void *opaque)
{
    gw_vblank(opaque, 1);
}

/* the analog port shows the pipe ADPA selects, with the plane on that pipe
 * (965 and later: plane A on pipe A, plane B on pipe B; before: the pipe
 * select in DSPCNTR) */
static int gw_plane_of_pipe(GWI830State *s, int p)
{
    int pl;

    for (pl = 0; pl < 2; pl++) {
        uint32_t c = REG(s, R_DSPCNTR(pl));

        if ((c & PLANE_ENABLE) && (s->gen >= 4 ? pl : (int)((c >> 24) & 1)) == p) {
            return pl;
        }
    }
    return -1;
}

static void gw_decode(GWI830State *s)
{
    /* the analog port's pipe (Cougar Point: its transcoder, bits 29-30) */
    int p = s->gen >= 6 ? (REG(s, gw_adpa(s)) >> 29) & 1 : (REG(s, gw_adpa(s)) >> 30) & 1;
    int pl, bpp;
    uint32_t cntr;

    if (s->gen >= 9) {                          /* the pipe whose DDI function feeds port B */
        for (p = 0; p < 2 && gw_skl_port(s, p) != s->port; p++) {
        }
        if (p == 2) {
            p = 0;
        }
    } else if (s->hsw) {                        /* the pipe whose DDI function feeds port E */
        for (p = 0; p < 2 && !gw_iclkip_khz(s, p); p++) {
        }
        if (p == 2) {
            p = 0;
        }
    }
    pl = gw_plane_of_pipe(s, p);

    if (!(REG(s, gw_vgacntrl(s)) & VGA_DISABLE) || !gw_pipe_on(s, p) || pl < 0) {
        if (s->mode != VGA_MODE) {
            s->mode = VGA_MODE;
            s->vga.graphic_mode = -1;
        }
        return;
    }
    cntr = REG(s, R_DSPCNTR(pl));
    if (s->gen >= 9) {
        /* universal plane: the format in bits 24-27, the stride in 64
         * bytes, the surface plus the offset (y, x) */
        uint32_t off = REG(s, R_PLANE_OFFSET(pl));

        switch ((cntr >> 24) & 0xf) {
        case 12: bpp = 8; break;
        case 14: bpp = 16; break;
        case 2: case 4: bpp = 32; break;
        default:
            return;
        }
        s->disp_pipe = p;
        s->disp_plane = pl;
        s->ext_bpp = bpp;
        s->ext_w = ((REG(s, R_PIPESRC(p)) >> 16) & 0x1fff) + 1;
        s->ext_h = (REG(s, R_PIPESRC(p)) & 0x1fff) + 1;
        s->ext_pitch = (REG(s, R_PLANE_STRIDE(pl)) & 0x3ff) * 64;
        s->ext_base = (REG(s, R_DSPSURF(pl)) & 0xfffff000) + (off >> 16) * s->ext_pitch + (off & 0x1fff) * (bpp / 8);
        if (s->mode != EXT_MODE) {
            s->mode = EXT_MODE;
            vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
            vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
        }
        return;
    }
    switch ((cntr >> 26) & 0xf) {
    case 0x2: bpp = 8; break;
    case 0x4: bpp = 15; break;
    case 0x5: bpp = 16; break;
    case 0x6: case 0x7: bpp = 32; break;
    default:
        return;
    }
    if (cntr & (1 << 10)) {
        qemu_log_mask(LOG_UNIMP, "gw-i830: tiled display plane\n");
    }
    s->disp_pipe = p;
    s->disp_plane = pl;
    s->ext_bpp = bpp;
    s->ext_w = ((REG(s, R_PIPESRC(p)) >> 16) & 0xfff) + 1;
    s->ext_h = (REG(s, R_PIPESRC(p)) & 0xfff) + 1;
    s->ext_pitch = REG(s, R_DSPSTRIDE(pl)) & 0xfffc;
    s->ext_base = REG(s, R_DSPBASE(pl)) + (s->gen >= 4 ? REG(s, R_DSPSURF(pl)) & 0xfffff000 : 0);
    if (s->mode != EXT_MODE) {
        s->mode = EXT_MODE;
        vbe_ioport_write_index(&s->vga, 0, VBE_DISPI_INDEX_ENABLE);
        vbe_ioport_write_data(&s->vga, 0, VBE_DISPI_DISABLED);
    }
}

static inline uint32_t gw_lut(GWI830State *s, unsigned r, unsigned g, unsigned b)
{
    uint32_t pal = gw_palette(s, s->disp_pipe);

    if (s->ext_bpp == 8 || (REG(s, R_DSPCNTR(s->disp_plane)) & PLANE_GAMMA)) {
        r = (REG(s, pal + r * 4) >> 16) & 0xff;
        g = (REG(s, pal + g * 4) >> 8) & 0xff;
        b = REG(s, pal + b * 4) & 0xff;
    }
    return 0xff000000 | r << 16 | g << 8 | b;
}

static void gw_render_line(GWI830State *s, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (s->ext_bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_lut(s, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_lut(s, ((p >> 10) & 31) << 3 | ((p >> 12) & 7), ((p >> 5) & 31) << 3 | ((p >> 7) & 7),
                          (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_lut(s, ((p >> 11) & 31) << 3 | ((p >> 13) & 7), ((p >> 5) & 63) << 2 | ((p >> 9) & 3),
                          (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_lut(s, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

/* cursor of the pipe shown: 64x64 two planes, 16 bytes a line: 8 bytes of
 * plane 0 then 8 of plane 1, leftmost pixel in the top bit. AND/XOR
 * (mode 5, desktop 2-colour format): plane 0 clear: palette 0 or 1 by plane
 * 1; plane 0 set: transparent or inverted. 3-colour: palette 0 and palette
 * 2 with plane 0 clear, transparent and palette 3 with it set. 4-colour:
 * the palette entry the two planes name. ARGB (modes 22h, 23h, 27h: 128,
 * 256, 64 pixels square): premultiplied 32-bit pixels. Desktop 845/865 take
 * a graphics address and CURSOR_CONTROL bit 31 with the format in bits
 * 24-26; the 830M/855GM and 915/945 a physical address and the mode in
 * bits 0-5; G33, 965 and later a graphics address and the mode. */
static void gw_cursor_line(GWI830State *s, uint32_t *d, int scr_y)
{
    int p = s->disp_pipe;
    uint32_t cntr = REG(s, R_CURCNTR(p)), pos = REG(s, R_CURPOS(p)), base = REG(s, R_CURBASE(p));
    bool modes = s->mobile || s->gen >= 3, physical = (s->gen == 2 && s->mobile) || (s->gen == 3 && !s->g33);
    bool ax = false;
    int fmt = 1, size = 64;                     /* desktop: 0 2C, 1 3C, 2 4C; 3 ARGB */
    int cx = pos & 0x7ff, cy = (pos >> 16) & 0x7ff, row, i;
    uint8_t line[16];
    uint64_t p0, p1;

    if (pos & 0x8000) {
        cx = -cx;
    }
    if (pos & 0x80000000) {
        cy = -cy;
    }
    if (modes) {
        switch (cntr & 0x27) {
        case 0x05: ax = true; fmt = 0; break;
        case 0x04: fmt = 1; break;
        case 0x06: fmt = 2; break;
        case 0x27: case 0x07: fmt = 3; size = 64; break;
        case 0x22: case 0x02: fmt = 3; size = 128; break;
        case 0x23: case 0x03: fmt = 3; size = 256; break;
        default:
            return;
        }
    } else {
        if (!(cntr & 0x80000000)) {
            return;
        }
        fmt = (cntr >> 24) & 7;
        if (fmt > 2) {
            qemu_log_mask(LOG_UNIMP, "gw-i830: cursor format %d\n", fmt);
            return;
        }
        ax = fmt == 0;
    }
    row = scr_y - cy;
    if (row < 0 || row >= size) {
        return;
    }
    if (fmt == 3) {
        uint32_t *px = g_new(uint32_t, size);
        uint8_t *b = (uint8_t *)px;

        if (physical) {
            address_space_read(&address_space_memory, base + row * size * 4, MEMTXATTRS_UNSPECIFIED, b,
                               size * 4);
        } else {
            gw_g_rw(s, base + row * size * 4, b, size * 4, false);
        }
        for (i = 0; i < size; i++) {
            int sx = cx + i, k;
            uint32_t c = ldl_le_p(b + i * 4), a = c >> 24, o = 0xff000000;

            if (sx < 0 || sx >= s->ext_w || !a) {
                continue;
            }
            for (k = 0; k < 24; k += 8) {
                uint32_t v = ((c >> k) & 0xff) + ((d[sx] >> k) & 0xff) * (255 - a) / 255;

                o |= MIN(v, 255u) << k;
            }
            d[sx] = o;
        }
        g_free(px);
        return;
    }
    if (row >= 64) {
        return;
    }
    if (physical) {
        address_space_read(&address_space_memory, base + row * 16, MEMTXATTRS_UNSPECIFIED, line, 16);
    } else {
        gw_g_rw(s, base + row * 16, line, 16, false);
    }
    p0 = ldq_be_p(line);
    p1 = ldq_be_p(line + 8);
    for (i = 0; i < 64; i++) {
        int sx = cx + i, a = (p0 >> (63 - i)) & 1, v = (p1 >> (63 - i)) & 1;
        uint32_t c;

        if (sx < 0 || sx >= s->ext_w) {
            continue;
        }
        if (fmt == 2) {
            d[sx] = 0xff000000 | (REG(s, R_CURPAL(p, a | v << 1)) & 0xffffff);
            continue;
        }
        if (!a) {
            c = REG(s, R_CURPAL(p, v ? (ax ? 1 : 2) : 0)) & 0xffffff;
            d[sx] = 0xff000000 | c;
        } else if (v) {
            if (ax) {
                d[sx] ^= 0x00ffffff;
            } else {
                d[sx] = 0xff000000 | (REG(s, R_CURPAL(p, 3)) & 0xffffff);
            }
        }
    }
}

static void gw_update_ext(GWI830State *s)
{
    QemuConsole *con = s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = s->ext_w, h = s->ext_h, bypp = s->ext_bpp == 15 ? 2 : s->ext_bpp / 8;
    uint32_t adpa = REG(s, gw_adpa(s));
    bool off = !(adpa & ADPA_DAC_ENABLE) || ((adpa >> 10) & 3);

    if (s->gen >= 9) {                          /* HDMI: DDI B's buffer */
        off = !(REG(s, R_DDI_BUF_CTL(s->port)) & 0x80000000u);
    }
    uint8_t *buf;

    if (w < 64 || h < 64 || w > 4096 || h > 4096) {
        return;
    }
    if (!ds || surface_width(ds) != w || surface_height(ds) != h) {
        qemu_console_resize(con, w, h);
        ds = qemu_console_surface(con);
    }
    buf = g_malloc(w * bypp);
    for (y = 0; y < h; y++) {
        uint32_t *line = (uint32_t *)((uint8_t *)surface_data(ds) + y * surface_stride(ds));

        if (off) {
            memset(line, 0, w * 4);
            continue;
        }
        gw_g_rw(s, s->ext_base + y * s->ext_pitch, buf, w * bypp, false);
        gw_render_line(s, line, buf, w);
        gw_cursor_line(s, line, y);
    }
    g_free(buf);
    qemu_console_update_full(con);
}

static bool gw_gfx_update(void *opaque)
{
    GWI830State *s = opaque;

    gw_decode(s);
    if (s->mode == EXT_MODE) {
        gw_update_ext(s);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_invalidate(void *opaque)
{
    GWI830State *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_text_update(void *opaque, uint32_t *chardata)
{
    GWI830State *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_gfx_ops = {
    .invalidate = gw_invalidate,
    .gfx_update = gw_gfx_update,
    .text_update = gw_text_update,
};

/* ---- interrupts ----------------------------------------------------------------- */

/* ISR: the pipe events (a PIPESTAT status bit with its enable bit), the
 * display port (CRT hot plug) and the user interrupts the rings pulse; IIR
 * latches what IMR lets through (965 and later: on the rising edge), the
 * line is up while IIR and IER share a bit */
static void gw_irq_signal(GWI830State *s, bool line)
{
    /* with MSI enabled (915 and later) a message on each rising edge of the line;
     * the driver clears IIR, and the next event is a new edge */
    if (msi_enabled(&s->dev)) {
        if (line && !s->msi_line) {
            msi_notify(&s->dev, 0);
        }
        s->msi_line = line;
        pci_set_irq(&s->dev, 0);
    } else {
        s->msi_line = false;
        pci_set_irq(&s->dev, line);
    }
}

/* Ironlake: display engine (master enable in DEIER bit 31), GT (user
 * interrupts of the rings) and south (PCH) */
static void gw_irq_update_ilk(GWI830State *s, uint32_t pulses)
{
    uint32_t gt = (pulses & IRQ_USER ? GT_RENDER_USER : 0) |
                  (pulses & IRQ_BSD_USER ? (s->gen >= 6 ? GT6_BSD_USER : GT_BSD_USER) : 0) |
                  (pulses & IRQ_BLT_USER ? GT6_BLT_USER : 0);
    bool line;

    REG(s, R_GTIIR) |= gt & ~REG(s, R_GTIMR);
    if (pulses & IRQ_VEBOX_USER) {
        REG(s, R_PMIIR) |= IRQ_VEBOX_USER & ~REG(s, R_PMIMR);
    }
    line = (REG(s, R_DEIER) & DE_MASTER) &&
           ((REG(s, R_DEIIR) & REG(s, R_DEIER) & ~DE_MASTER) || (REG(s, R_GTIIR) & REG(s, R_GTIER)) ||
            (REG(s, R_SDEIIR) & REG(s, R_SDEIER)) || (s->gen >= 6 && (REG(s, R_PMIIR) & REG(s, R_PMIER))));
    gw_irq_signal(s, line);
}

/* Broadwell: each bank latches what its IMR lets through into IIR; the
 * line is up while the master enable is on and any IIR and IER share a
 * bit; the master register shows the banks with IIR bits */
static void gw_bank_latch(GWI830State *s, hwaddr bank, uint32_t bits)
{
    REG(s, bank + 8) |= bits & ~REG(s, bank + 4);
}

static uint32_t gw_master_bits(GWI830State *s)
{
    uint32_t m = 0, g;
    int p;

    if (s->gen < 11) {                          /* Ice Lake: the GT banks are gone */
        g = REG(s, R_GT_BANK(0) + 8);
        m |= (g & 0xffff ? 1u : 0) | (g >> 16 ? 2u : 0);
        g = REG(s, R_GT_BANK(1) + 8);
        m |= (g & 0xffff ? 4u : 0) | (g >> 16 ? 8u : 0);
        m |= REG(s, R_GT_BANK(2) + 8) ? 0x10u : 0;
        m |= REG(s, R_GT_BANK(3) + 8) ? 0x40u : 0;
    } else {
        m |= REG(s, 0x44478) ? 1u << 21 : 0;    /* DE HPD (Type-C) */
    }
    for (p = 0; p < 3; p++) {
        m |= REG(s, R_DE_PIPE(p) + 8) ? 1u << (16 + p) : 0;
    }
    m |= REG(s, R_DE_PORT + 8) ? 1u << 20 : 0;
    m |= REG(s, R_DE_MISC + 8) ? 1u << 22 : 0;
    m |= REG(s, R_SDEIIR) ? 1u << 23 : 0;
    m |= REG(s, R_PCU_BANK + 8) ? 1u << 30 : 0;
    return m;
}

/* Ice Lake: an engine's events (bit 0 user, bit 8 context switch) are
 * latched unless its mask register (the engine in the upper half) hides
 * them; its GT dword bit shows while any are pending */
static const struct {
    int bank, bit, cls, inst;
    hwaddr mask;
} gw_eng11[GW_ENGINES] = {
    { 0, 0, 0, 0, 0x190090 },                   /* RCS0 */
    { 0, 15, 3, 0, 0x1900a0 },                  /* BCS0 */
    { 1, 0, 1, 0, 0x1900a8 },                   /* VCS0 */
    { 1, 31, 2, 0, 0x1900d0 },                  /* VECS0 */
    { 1, 2, 1, 2, 0x1900ac },                   /* VCS2 */
    { 0, 4, 5, 0, 0x190100 },                   /* Arc: CCS0 to CCS3, VECS1 */
    { 0, 5, 5, 1, 0x190100 },
    { 0, 6, 5, 2, 0x190104 },
    { 0, 7, 5, 3, 0x190104 },
    { 1, 30, 2, 1, 0x1900d0 },
    { 0, 23, 3, 8, 0x19011c },                  /* Battlemage: BCS8 */
};

static bool gw_display_pending(GWI830State *s)
{
    int i;

    for (i = 0; i < 3; i++) {
        if (REG(s, R_DE_PIPE(i) + 8) & REG(s, R_DE_PIPE(i) + 12)) {
            return true;
        }
    }
    return (REG(s, R_DE_PORT + 8) & REG(s, R_DE_PORT + 12)) || (REG(s, R_DE_MISC + 8) & REG(s, R_DE_MISC + 12)) ||
           (REG(s, 0x44478) & REG(s, 0x4447c)) || (REG(s, R_SDEIIR) & REG(s, R_SDEIER));
}

static void gw_irq_update_gen11(GWI830State *s, uint32_t pulses)
{
    static const uint32_t user[GW_ENGINES] = { IRQ_USER, IRQ_BLT_USER, IRQ_BSD_USER, IRQ_VEBOX_USER, IRQ_VCS2_USER,
                                       IRQ_CCS_USER(0), IRQ_CCS_USER(1), IRQ_CCS_USER(2), IRQ_CCS_USER(3),
                                       IRQ_VECS1_USER, IRQ_BCS8_USER };
    static const uint32_t cs[GW_ENGINES] = { IRQ_CS_RCS, IRQ_CS_BCS, IRQ_CS_VCS, IRQ_CS_VECS, IRQ_CS_VCS2 };
    bool line = false;
    int e;

    for (e = 0; e < GW_ENGINES; e++) {
        uint16_t ev = (pulses & user[e] ? 1 : 0) | (pulses & cs[e] ? 0x100 : 0);

        ev &= ~(REG(s, gw_eng11[e].mask) >> 16);
        if (ev) {
            s->el[e].iir |= ev;
            REG(s, R_GT_INTR_DW(gw_eng11[e].bank)) |= 1u << gw_eng11[e].bit;
        }
    }
    if ((REG(s, R_GFX_MSTR_IRQ) & (1u << 31)) && (!s->dgfx || (REG(s, R_TILE_IRQ) & (1u << 31)))) {
        line = REG(s, R_GT_INTR_DW(0)) || REG(s, R_GT_INTR_DW(1)) ||
               ((REG(s, R_MASTER_IRQ) & (1u << 31)) && gw_display_pending(s));
    }
    gw_irq_signal(s, line);
}

static void gw_irq_update_gen8(GWI830State *s, uint32_t pulses)
{
    bool line = false;
    int i;

    gw_bank_latch(s, R_GT_BANK(0), (pulses & IRQ_USER ? 1u : 0) | (pulses & IRQ_CS_RCS ? 0x100u : 0) |
                                   (pulses & IRQ_BLT_USER ? 1u << 16 : 0) | (pulses & IRQ_CS_BCS ? 0x100u << 16 : 0));
    gw_bank_latch(s, R_GT_BANK(1), (pulses & IRQ_BSD_USER ? 1u : 0) | (pulses & IRQ_CS_VCS ? 0x100u : 0));
    gw_bank_latch(s, R_GT_BANK(3), (pulses & IRQ_VEBOX_USER ? 1u : 0) | (pulses & IRQ_CS_VECS ? 0x100u : 0));
    if (REG(s, R_MASTER_IRQ) & (1u << 31)) {
        for (i = 0; i < 4; i++) {
            line |= (REG(s, R_GT_BANK(i) + 8) & REG(s, R_GT_BANK(i) + 12)) != 0;
        }
        for (i = 0; i < 3; i++) {
            line |= (REG(s, R_DE_PIPE(i) + 8) & REG(s, R_DE_PIPE(i) + 12)) != 0;
        }
        line |= (REG(s, R_DE_PORT + 8) & REG(s, R_DE_PORT + 12)) || (REG(s, R_DE_MISC + 8) & REG(s, R_DE_MISC + 12)) ||
                (REG(s, R_PCU_BANK + 8) & REG(s, R_PCU_BANK + 12)) || (REG(s, R_SDEIIR) & REG(s, R_SDEIER));
    }
    gw_irq_signal(s, line);
}

static void gw_irq_update(GWI830State *s, uint32_t pulses)
{
    uint32_t isr = 0, rise;
    int p;

    if (s->gen >= 11) {
        gw_irq_update_gen11(s, pulses);
        return;
    }
    if (s->gen >= 8) {
        gw_irq_update_gen8(s, pulses);
        return;
    }
    if (s->gen >= 5) {
        gw_irq_update_ilk(s, pulses);
        return;
    }

    for (p = 0; p < 2; p++) {
        uint32_t st = REG(s, R_PIPESTAT(p));

        if (st & (st >> 16) & 0x7fff) {
            isr |= p ? IRQ_PIPE_B : IRQ_PIPE_A;
        }
    }
    if ((REG(s, R_HOTPLUG_STAT) & 0x0800) && (REG(s, R_HOTPLUG_EN) & 0x0200)) {
        isr |= IRQ_PORT;
    }
    rise = s->gen >= 4 ? isr & ~s->isr_prev : isr;
    s->isr_prev = isr;
    REG(s, R_ISR) = isr;
    REG(s, R_IIR) |= (rise | pulses) & ~REG(s, R_IMR);
    gw_irq_signal(s, (REG(s, R_IIR) & REG(s, R_IER)) != 0);
}

#include "gw_i830_guc.inc"

/* ---- registers ---------------------------------------------------------------- */

static void gw_gpio_write(GWI830State *s, hwaddr r, uint32_t v)
{
    uint32_t nv = REG(s, r);
    bool c, d;

    if (v & 0x0001) nv = (nv & ~0x0002u) | (v & 0x0002);
    if (v & 0x0004) nv = (nv & ~0x0008u) | (v & 0x0008);
    if (v & 0x0100) nv = (nv & ~0x0200u) | (v & 0x0200);
    if (v & 0x0400) nv = (nv & ~0x0800u) | (v & 0x0800);
    REG(s, r) = nv;
    if (r != R_GPIOA) {
        return;
    }
    c = (nv & 0x0002) ? !!(nv & 0x0008) : true;
    d = (nv & 0x0200) ? !!(nv & 0x0800) : true;
    bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SCL, c);
    d = bitbang_i2c_set(&s->bbi2c, BITBANG_I2C_SDA, d);
    s->gpio_lines = (c ? 0x0010 : 0) | (d ? 0x1000 : 0);
}

static bool gw_is_gtt(GWI830State *s, hwaddr r, uint32_t *idx)
{
    if (s->gtt_off && r >= s->gtt_off && r < s->gtt_off + (hwaddr)s->gtt_entries * 4 * s->pte_words) {
        *idx = (r - s->gtt_off) >> 2;
        return true;
    }
    return false;
}

/* registers written with a mask in the top half */
static bool gw_is_masked(GWI830State *s, hwaddr r)
{
    uint32_t off = r & 0xfff;

    if (gw_is_ring(s, r & ~0xfffu) && (off == RING_MI_MODE || off == RING_INSTPM || off == 0x1d0)) {
        return true;
    }
    return (r == 0x020e4 || r == 0x02120) && s->gen >= 3;      /* MI_ARB_STATE, CACHE_MODE_0 */
}

static uint32_t gw_reg_read(GWI830State *s, hwaddr r)
{
    uint32_t idx;
    int p;

    if (gw_is_gtt(s, r, &idx)) {
        return s->gtt[idx];
    }
    if (r >= sizeof(s->regs)) {
        return 0;
    }
    if (s->gen >= 5) {
        if (r >= 0xc5000 && r < 0xc5200) {
            r -= 0xc0000;                       /* the PCH's GPIO and GMBUS: the gen 4 block */
        } else {
            for (p = 0; p < 3; p++) {
                if (r == R_TRANSCONF(p)) {      /* the transcoder runs as soon as it is enabled */
                    return (REG(s, r) & ~TRANS_STATE) | (REG(s, r) & TRANS_ENABLE ? TRANS_STATE : 0);
                }
                if (r == R_FDI_RX_IIR(p)) {     /* link training: locked at once */
                    return REG(s, r) | FDI_RX_LOCKED;
                }
            }
            if (r == R_DEISR) {
                return 0;
            }
        }
    }
    if (s->xe2) {
        hwaddr o = r >= 0x380000 && r < 0x3c0000 ? r - 0x380000 : r;    /* the media GT's copy of a GT register */

        switch (o) {
        case 0xd84:                             /* force wake: render, the GT, the GSC, media */
            return REG(s, r - 0xd84 + 0xa278) & 0xffff;
        case 0xdfc:
            return REG(s, r - 0xdfc + 0xa188) & 0xffff;
        case 0xdf8:
            return REG(s, r - 0xdf8 + 0xa618) & 0xffff;
        case 0x941c:                            /* GDRST: done at once */
            return 0;
        case 0xfd0:                             /* STEER_SEMAPHORE: free, taken by reading */
            return 1;
        case 0xc000:
            return gw_guc_status(s, o != r);
        case 0xcee8:                            /* GUC_TLB_INV_CR: done at once */
        case 0xb404:                            /* GLOBAL_INVAL, TDF_CTRL: cache flushes, done at once */
        case 0xb418:
            return 0;
        case 0x138124:
            return REG(s, r) & 0x7fffffff;
        }
        if (o != r && o >= 0xd50 && o <= 0xd7c) {
            return REG(s, r - 0xd50 + 0xa540) & 0xffff;
        }
        if (o != r) {
            return REG(s, r);
        }
        if (r >= R_CX0_BUF1 && r < R_CX0_BUF1 + 0x800) {
            uint32_t v = REG(s, r);

            switch ((r - R_CX0_BUF1) & 0x1ff) {
            case 0x00:                          /* PORT_BUF_CTL1: the SoC ready, the link to the display die up as asked */
                return (v & ~((1u << 28) | (1u << 7))) | (1u << 24) | ((v >> 1) & (1u << 28)) | (REG(s, R_DDI_BUF_CTL(s->port)) & (1u << 31) ? 0 : 1u << 7);
            case 0x04:                          /* PORT_BUF_CTL2: a lane's reset, its state */
                return (v & ~(3u << 28)) | ((v >> 2) & (3u << 28));
            case 0x10:                          /* AUX: powered as asked */
                return (v & ~(1u << 18)) | ((v >> 1) & (1u << 18));
            case 0x60:                          /* PORT_CLOCK_CTL: PLL and reference clock of each lane as asked */
                return (v & ~0x55000000u) | ((v >> 1) & 0x55000000u);
            }
            return v;
        }
    }
    if (s->gen >= 11) {
        if (r == R_TILE_IRQ && s->dgfx) {       /* DG1: the tiles with interrupts */
            return (REG(s, r) & (1u << 31)) | (REG(s, R_GT_INTR_DW(0)) || REG(s, R_GT_INTR_DW(1)) ||
                                               gw_display_pending(s) ? 1u : 0);
        }
        if (r == R_GFX_MSTR_IRQ) {
            return (REG(s, r) & (1u << 31)) | (REG(s, R_GT_INTR_DW(0)) ? 1u : 0) |
                   (REG(s, R_GT_INTR_DW(1)) ? 2u : 0) | (gw_display_pending(s) ? 1u << 16 : 0);
        }
        if (r == R_MASTER_IRQ) {                /* GEN11_DISPLAY_INT_CTL */
            return (REG(s, r) & (1u << 31)) | gw_master_bits(s);
        }
        if (r >= 0xd50 && r <= 0xd7c) {         /* media forcewake acks (VDBOX 0xd50, VEBOX 0xd70) */
            return REG(s, r - 0xd50 + 0xa540) & 0xffff;
        }
        if (r >= R_ICL_DPLL_EN(0) && r <= R_ICL_DPLL_EN(11)) {
            /* combo, Thunderbolt and MG PLLs: powered and locked as asked */
            uint32_t v = REG(s, r) & ~((1u << 30) | (1u << 26));

            return v | (v & (1u << 31) ? 1u << 30 : 0) | (v & (1u << 27) ? 1u << 26 : 0);
        }
        switch (r) {
        case R_DE_PLL_EN:                       /* the CD clock PLL locks when enabled */
            return (REG(s, r) & ~(1u << 30)) | (REG(s, r) & 0x80000000u ? 1u << 30 : 0);
        case R_FUSE_STATUS:                     /* power gates 0-4 (Tiger Lake: 0-5) distributed */
            return 0x80000000u | (s->gen >= 12 ? 0x3ffu << 18 : 0x1fu << 23);   /* (display 13: pipes A-D have gates 6-9) */
        case 0x44fe8:                           /* DBUF_CTL slices 1-3 */
        case 0x44300:
        case 0x44304:
            return (REG(s, r) & ~(1u << 30)) | ((REG(s, r) >> 1) & (1u << 30));
        case R_SDEISR:                          /* Ice Point: a monitor on DDI B */
            return s->port == PORT_B ? 1u << 17 : 1u << 24;      /* (Alder Lake S: on TC1) */
        case 0xced8: case 0xcedc: case 0xcee0: case 0xcee4: case 0xcf04:    /* GEN12_*_TLB_INV_CR: done at once */
            return 0;
        case 0x9138:                            /* GEN11_GT_SLICE_ENABLE: slice 0 */
            return 1;
        case 0xc000:                            /* GUC_STATUS: the GuC's MIA core in reset */
            return gw_guc_status(s, 0);
        case 0x9120:
            return 0;
        }
    }
    if (s->gen >= 9) {
        switch (r) {
        case 0xd84:                             /* FORCEWAKE_ACK_RENDER_GEN9 */
            return REG(s, 0xa278) & 0xffff;
        case 0xd88:                             /* FORCEWAKE_ACK_MEDIA_GEN9 */
            return REG(s, 0xa270) & 0xffff;
        case R_FUSE_STATUS:                     /* fuses downloaded, power gates 0-2 distributed */
            return 0x80000000u | (7u << 25);
        case R_LCPLL1_CTL:                      /* DPLL0 locks when enabled */
            return (REG(s, r) & ~(1u << 30)) | (REG(s, r) & 0x80000000u ? 1u << 30 : 0);
        case R_DPLL_STATUS:
            return (REG(s, R_LCPLL1_CTL) >> 31) | ((REG(s, R_LCPLL2_CTL) >> 31) << 8) |
                   ((REG(s, R_WRPLL_CTL(0)) >> 31) << 16) | ((REG(s, R_WRPLL_CTL(1)) >> 31) << 24);
        case R_DBUF_CTL:                        /* the buffer powers up as asked */
            return (REG(s, r) & ~(1u << 30)) | ((REG(s, r) >> 1) & (1u << 30));
        case R_SDEISR:                          /* a monitor on DDI B (HDMI) */
            return 1u << 21;
        case 0x9120:                            /* GEN8_FUSE2: slice 0; subslices 0-2 (GT2) */
            return (1u << 25) | (1u << 23);
        }
    }
    if (s->gen >= 8) {
        if (r == R_MASTER_IRQ) {
            return (REG(s, r) & (1u << 31)) | gw_master_bits(s);
        }
        if (gw_is_ring(s, r & ~0xfffu) && (r & 0xfff) == 0xd0) {
            return (REG(s, r) & ~2u) | ((REG(s, r) & 1) << 1);     /* RESET_CTL: ready to reset when asked */
        }
    }
    if (s->hsw) {
        switch (r) {
        case R_LCPLL_CTL:                       /* locked unless disabled; the CD clock switch done at once */
            return (REG(s, r) & ~((1u << 30) | (1u << 19))) | (REG(s, r) & (1u << 31) ? 0 : 1u << 30) |
                   (REG(s, r) & (1u << 21) ? 1u << 19 : 0);
        case R_FORCEWAKE_ACK_HSW:
            return REG(s, R_FORCEWAKE_MT) & 0xffff;
        case 0xc2004:                           /* SOUTH_CHICKEN2: the FDI mPHY sideband reset takes at once */
            return (REG(s, r) & ~(1u << 13)) | ((REG(s, r) & (1u << 12)) << 1);
        case R_PWR_WELL_CTL1: case R_PWR_WELL_CTL1 + 4: case R_PWR_WELL_CTL1 + 8: case R_PWR_WELL_CTL1 + 12:
        case 0x45440: case 0x45444: case 0x45448: case 0x4544c:     /* Ice Lake: AUX wells */
        case 0x45450: case 0x45454: case 0x45458: case 0x4545c: {   /* Ice Lake: DDI wells */
            /* a well is on while anyone (BIOS, driver, KVMr, debug) asks for it */
            hwaddr g = r & ~0xfu;
            uint32_t req = REG(s, g) | REG(s, g + 4) | REG(s, g + 8) | REG(s, g + 12);

            return (REG(s, r) & 0xaaaaaaaau) | ((req & 0xaaaaaaaau) >> 1);
        }
        }
        if (r >= R_DDI_BUF_CTL(0) && r <= R_DDI_BUF_CTL(PORT_E) && !(r & 0xff)) {
            return (REG(s, r) & ~0x80u) | (REG(s, r) & 0x80000000u ? 0 : 0x80);       /* idle when off */
        }
        if (r >= R_DP_TP_STATUS(0) && r <= R_DP_TP_STATUS(PORT_E) && (r & 0xff) == 0x44) {
            /* FDI auto training (port E) done as soon as the link is enabled */
            return REG(s, r) | (REG(s, r - 4) & 0x80000000u ? 1u << 12 : 0);
        }
    }
    if (s->gen >= 6) {
        switch (r) {
        case R_FORCEWAKE_ACK:                   /* the GT is awake as soon as it is asked */
            return REG(s, R_FORCEWAKE) & 1;
        case R_FORCEWAKE_MT_ACK:
            return REG(s, R_FORCEWAKE_MT) & 0xffff;
        case R_GT_FIFO_FREE:
            return 64;
        case R_GDRST6:
            return 0;                           /* a reset finishes at once */
        case R_RP_STATE_CAP:
            return 0x00060c12;                  /* RP0 900, RP1 600, RPn 300 MHz */
        }
    }
    switch (r) {
    case R_INSTDONE:
        return s->gen >= 4 ? 0xfffffffe : 0x0000ffff;   /* all units idle */
    case R_GPIOA:
        return (REG(s, r) & ~0x1010u) | s->gpio_lines;
    case R_GPIOA + 4: case R_GPIOA + 8: case R_GPIOA + 0xc: case R_GPIOA + 0x10: case R_GPIOA + 0x14:
        return REG(s, r) | 0x1010;              /* nothing on the other buses */
    case R_GMBUS2:
        return s->gen >= 3 ? s->gm_status : REG(s, r);
    case R_GMBUS3:
        return s->gen >= 3 ? gw_gmbus3_read(s) : REG(s, r);
    }
    if (gw_is_ring(s, r & ~0xfffu)) {
        switch (r & 0xfff) {
        case RING_MI_MODE:
            return REG(s, r) | MODE_IDLE;       /* the ring runs at once: always idle */
        case RING_CTL:
            return REG(s, r) & ~0x800u;         /* never waiting */
        case RING_TIMESTAMP:
            return gw_timestamp();
        case RING_TIMESTAMP + 4:
            return 0;
        }
    }
    for (p = 0; p < 2; p++) {
        if (r == R_PIPEDSL(p)) {
            return gw_scanline(s, p);
        }
        if (r == R_PIPECONF(p) && s->gen >= 3) {
            return (REG(s, r) & ~PIPE_ACTIVE) | (gw_pipe_on(s, p) ? PIPE_ACTIVE : 0);
        }
        if ((r == R_PIPEFRAME(p) || r == R_PIPEPIXEL(p)) && s->gen >= 3) {
            return gw_frame_reg(s, p, r == R_PIPEPIXEL(p));
        }
    }
    return REG(s, r);
}

static void gw_pipeconf_write(GWI830State *s, int p, uint32_t v)
{
    bool was = gw_pipe_on(s, p);

    REG(s, R_PIPECONF(p)) = v;
    if (!was && gw_pipe_on(s, p)) {
        s->pipe[p].start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        gw_vblank_arm(s, p);
    }
}

/* the ring stops on a reset of its domain */
static void gw_ring_reset(GWI830State *s, uint32_t base)
{
    REG(s, base + RING_TAIL) = 0;
    REG(s, base + RING_HEAD) = 0;
    REG(s, base + RING_START) = 0;
    REG(s, base + RING_CTL) = 0;
}

static void gw_reg_write(GWI830State *s, hwaddr r, uint32_t v)
{
    uint32_t idx;
    int p;

    if (gw_is_gtt(s, r, &idx)) {
        s->gtt[idx] = v;
        return;
    }
    if (s->gen >= 5 && r >= 0xc5000 && r < 0xc5200) {
        r -= 0xc0000;                           /* the PCH's GPIO and GMBUS */
    }
    if (r >= R_GPIOA && r <= R_GPIOA + 0x14) {
        gw_gpio_write(s, r, v);
        return;
    }
    if (s->gen == 5 && r == R_ILK_GDSR) {     /* Ironlake: a reset finishes at once */
        if (v & 1) {
            if (((v >> 1) & 3) != 3) {          /* full or render */
                gw_ring_reset(s, 0x2000);
            }
            if (((v >> 1) & 3) != 1) {          /* full or media */
                gw_ring_reset(s, 0x4000);
            }
        }
        REG(s, r) = v & ~1u;
        return;
    }
    if (r >= sizeof(s->regs)) {
        return;
    }
    if (s->gen >= 11) {
        int b;

        switch (r) {
        case R_TILE_IRQ:
        case R_GFX_MSTR_IRQ:
            REG(s, r) = v & (1u << 31);
            gw_irq_update(s, 0);
            return;
        case R_GT_INTR_DW(0):
        case R_GT_INTR_DW(1):                   /* write 1 to clear */
            REG(s, r) &= ~v;
            gw_irq_update(s, 0);
            return;
        case R_INTR_SEL(0):
        case R_INTR_SEL(1):
            /* the selected engine's interrupts move to the identity
             * register: valid, class, instance, the bits */
            b = r == R_INTR_SEL(1);
            REG(s, r) = v;
            for (int e = 0; e < GW_ENGINES; e++) {
                if (gw_eng11[e].bank == b && v == 1u << gw_eng11[e].bit) {
                    REG(s, R_INTR_IDENT(b)) = (1u << 31) | (gw_eng11[e].cls << 16) | (gw_eng11[e].inst << 20) |
                                              s->el[e].iir;
                    s->el[e].iir = 0;
                }
            }
            if (!b && v == 1u << GUC_IRQ_DW0) {  /* class 4 (other), instance 0; the media GT's: 16 */
                REG(s, R_INTR_IDENT(0)) = (1u << 31) | (4u << 16) | s->guc[0].iir;
                s->guc[0].iir = 0;
            } else if (!b && s->xe2 && v == 1u << (GUC_IRQ_DW0 - 1)) {
                REG(s, R_INTR_IDENT(0)) = (1u << 31) | (16u << 20) | (4u << 16) | s->guc[1].iir;
                s->guc[1].iir = 0;
            }
            return;
        case 0x444f8:                           /* GEN11_GU_MISC_IIR: write 1 to clear */
        case 0x60818: case 0x61818: case 0x62818: case 0x63818:    /* Tiger Lake: TRANS_PSR_IIR */
            REG(s, r) &= ~v;
            return;
        case R_INTR_IDENT(0):
        case R_INTR_IDENT(1):
            if (v & (1u << 31)) {
                REG(s, r) = 0;
            }
            return;
        }
        if (s->gen >= 12 && gw_guc_write(s, r, v)) {
            return;
        }
        if (s->xe2) {
            hwaddr o = r >= 0x380000 && r < 0x3c0000 ? r - 0x380000 : r;

            if (o == 0xa188 || o == 0xa278 || o == 0xa618 || (o >= 0xa540 && o <= 0xa56c)) {   /* force wake (masked) */
                REG(s, r) = (REG(s, r) & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
                return;
            }
            if (o == 0xd8c || r == 0x510a0) {
                return;                         /* GMD_ID: read only */
            }
            if (o != r) {
                if (o == 0x941c && (v & 9)) {
                    gw_guc_reset(s, 1);
                }
                if (o == 0x941c && (v & ~8u)) { /* the media engines */
                    for (b = 0; b < 4; b++) {
                        static const uint32_t e[4] = { 0x1c0000, 0x1d0000, 0x1c8000, 0x1d8000 };

                        gw_ring_reset(s, e[b]);
                        memset(&s->el[gw_el_index(s, e[b])], 0, sizeof(s->el[0]));
                    }
                }
                REG(s, r) = v;
                return;
            }
            switch (r) {
            case R_CX0_M2P(0):
            case R_CX0_M2P(1):
                gw_cx0_send(s, (r - R_CX0_M2P(0)) >> 2, v);
                return;
            case R_CX0_P2M(0):
            case R_CX0_P2M(1):                  /* answer and error: write 1 to clear */
                REG(s, r) &= ~(v & ((1u << 31) | (1u << 15)));
                if (!(REG(s, r) & (1u << 31))) {
                    REG(s, r) = 0;
                }
                return;
            case R_CX0_BUF1 + 4:                /* a powerdown change is done at once */
                REG(s, r) = v & ~(3u << 24);
                return;
            case 0x45234:                       /* PMDEMAND: granted, with its interrupt */
                REG(s, r) = v & ~(1u << 31);
                if (v & (1u << 31)) {
                    gw_bank_latch(s, R_DE_MISC, 1u << 3);
                    gw_irq_update(s, 0);
                }
                return;
            case 0x16fe50:                      /* PICAINTERRUPT_ISR: read only; IIR: write 1 to clear */
                return;
            case 0x16fe58:
                REG(s, r) &= ~v;
                return;
            case 0x101010:                      /* GU_CNTL: a function level reset is not one here */
                REG(s, r) = v & ~(1u << 31);
                return;
            }
        }
        if (r == R_PCODE_MAILBOX && (v & 0xff) == 0x0d) {
            /* MEM_SUBSYSTEM_INFO: DDR4, two channels, one QGV point
             * (DCLK 1200 MHz, tRP and tRCD 16, tRDPRE 8, tRAS 36) */
            if (((v >> 8) & 0xff) == 0) {
                REG(s, R_PCODE_MAILBOX + 4) = (2u << 4) | (1u << 8);
            } else if (((v >> 8) & 0xff) == 1) {
                REG(s, R_PCODE_MAILBOX + 4) = 72 | (16u << 16) | (16u << 24);
                REG(s, R_PCODE_MAILBOX + 8) = 8 | (36u << 8);
            }
        }
        if (r == R_PCODE_MAILBOX && (v & 0xff) == 0x7e) {
            REG(s, R_PCODE_MAILBOX + 4) = 1;    /* DG1_PCODE_STATUS: the uncore is up */
        }
        if (r == R_PCODE_MAILBOX && (v & 0xff) == 0x0e) {
            REG(s, R_PCODE_MAILBOX + 4) = 0;    /* SAGV_DE_MEM_SS_CONFIG: the QGV points are safe */
        }
        if (s->gen >= 12 && (r & 0xfff) >= 0xb00 && (r & 0xfff) < 0xe00 && r >= 0x70000 && r < 0x73000) {
            int dp = (r - 0x70000) >> 12, id = ((r & 0xfff) - 0xb00) >> 8;
            hwaddr d = R_DSB(dp, id);

            switch (r - d) {
            case 0x4:                           /* TAIL: the program starts */
                REG(s, r) = v;
                if (REG(s, d + 8) & (1u << 31)) {
                    REG(s, d + 8) |= 1;         /* busy */
                    if (gw_dsb_waits(s, dp, id) && gw_pipe_on(s, dp)) {
                        s->dsb_pending[dp] |= 1u << id;
                    } else {
                        gw_dsb_run(s, dp, id);
                    }
                }
                return;
            case 0x8:                           /* CTRL: busy is the hardware's */
                REG(s, r) = (v & ~1u) | (REG(s, r) & 1);
                if (!(v & (1u << 31)) || (v & (1u << 16))) {
                    REG(s, r) &= ~1u;           /* disabled or halted */
                    s->dsb_pending[dp] &= ~(1u << id);
                }
                return;
            case 0x28:                          /* INTERRUPT: status bits write 1 to clear */
                REG(s, r) = (v & 0xffff0000u) | (REG(s, r) & 0xffff & ~v);
                return;
            }
        }
        if ((r >= 0xa540 && r <= 0xa56c)) {     /* media forcewake (masked) */
            REG(s, r) = (REG(s, r) & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
            return;
        }
    }
    if (s->gen >= 8) {
        hwaddr bank = 0;
        int i;

        if (r == R_MASTER_IRQ) {
            REG(s, r) = v & (1u << 31);
            gw_irq_update(s, 0);
            return;
        }
        for (i = 0; i < 4 && s->gen < 11; i++) {
            if ((r & ~0xfu) == R_GT_BANK(i)) {
                bank = R_GT_BANK(i);
            }
        }
        if (s->gen >= 11 && (r & ~0xfu) == 0x44470) {
            bank = 0x44470;                     /* DE HPD */
        }
        for (i = 0; i < (s->gen >= 12 ? 4 : 3); i++) {
            if ((r & ~0xfu) == R_DE_PIPE(i)) {
                bank = R_DE_PIPE(i);            /* Tiger Lake: pipe D too */
            }
        }
        if ((r & ~0xfu) == R_DE_PORT || (r & ~0xfu) == R_DE_MISC || (r & ~0xfu) == R_PCU_BANK) {
            bank = r & ~0xfu;
        }
        if (bank) {
            switch (r & 0xf) {
            case 0x0:                           /* ISR: read only */
                return;
            case 0x8:                           /* IIR: write 1 to clear */
                REG(s, r) &= ~v;
                break;
            default:
                REG(s, r) = v;
                break;
            }
            gw_irq_update(s, 0);
            return;
        }
        if (gw_is_ring(s, r & ~0xfffu)) {
            uint32_t base = r & ~0xfffu;

            switch (r & 0xfff) {
            case 0x230:                         /* ELSP */
                gw_elsp_write(s, base, v);
                return;
            case 0x3a0:                         /* CONTEXT_STATUS_PTR (masked): the write pointer */
            case 0x0d0:                         /* RESET_CTL (masked) */
            case 0x29c:                         /* RING_MODE (masked) */
                REG(s, r) = (REG(s, r) & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
                if (s->trace) {
                    fprintf(stderr, "gw-i830: engine %x register %x: %08x\n", base, (uint32_t)(r & 0xfff), v);
                }
                if ((r & 0xfff) == 0x3a0) {
                    s->el[gw_el_index(s, base)].csb_wp = REG(s, r) & (s->gen >= 11 ? 0xf : 7);
                }
                return;
            case 0x510: case 0x514: case 0x518: case 0x51c:   /* Ice Lake: the submit queue */
                REG(s, r) = v;
                return;
            case 0x550:                         /* EXECLIST_CONTROL: load the queue */
                if (s->gen >= 11 && (v & 1)) {
                    gw_el_submit(s, base, REG(s, base + 0x510) | ((uint64_t)REG(s, base + 0x514) << 32),
                                 REG(s, base + 0x518) | ((uint64_t)REG(s, base + 0x51c) << 32));
                }
                return;
            }
        }
        if (s->gen >= 9) {
            if (r == 0xa270 || r == 0xa278) {   /* FORCEWAKE media, render (masked) */
                REG(s, r) = (REG(s, r) & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
                return;
            }
            if (r >= 0x64010 && r <= 0x64310 && (r & 0xff) == 0x10) {
                /* DP AUX: done, receive error, time out write 1 to clear;
                 * a transfer ends at once: no DisplayPort sink (time out) */
                uint32_t st = REG(s, r) & ~(v & ((1u << 30) | (1u << 28) | (1u << 25)));

                REG(s, r) = (v & ~((1u << 31) | (1u << 30) | (1u << 28) | (1u << 25))) |
                            (st & ((1u << 30) | (1u << 28) | (1u << 25)));
                if (v & (1u << 31)) {
                    REG(s, r) |= (1u << 30) | (1u << 28);
                }
                return;
            }
            if (r == R_PCODE_MAILBOX && (v & 0xff) == 0x21 && !REG(s, R_PCODE_MAILBOX + 4)) {
                REG(s, R_PCODE_MAILBOX + 4) = 1;    /* SAGV_CONTROL: disabled as asked */
            }
            if (r == R_PCODE_MAILBOX && (v & 0xff) == 6) {
                /* GEN9_PCODE_READ_MEM_LATENCY: levels 0-3 and 4-7 (us) */
                REG(s, R_PCODE_MAILBOX + 4) = 0x10090402;
                REG(s, R_PCODE_MAILBOX + 8) = 0x18171615;
            }
            if (r == R_PCODE_MAILBOX && (v & 0xff) == 7) {
                REG(s, R_PCODE_MAILBOX + 4) |= 1;   /* SKL_CDCLK_CONTROL: ready for the change */
            }
        }
        if (r == R_PCODE_MAILBOX && (v & 0xff) == 0x19) {
            /* DISPLAY_IPS_CONTROL: Broadwell's IPS turns on (IPS_CTL bit 31) as asked */
            REG(s, 0x43408) = (REG(s, 0x43408) & ~(1u << 31)) | (REG(s, R_PCODE_MAILBOX + 4) & (1u << 31));
        }
    }
    if (s->gen >= 6) {
        switch (r) {
        case R_FORCEWAKE_MT:                    /* masked */
            REG(s, r) = (REG(s, r) & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
            return;
        case R_PCODE_MAILBOX:
            REG(s, r) = 0;                      /* done at once, error code 0 (success) */
            return;
        case R_PMIIR:                           /* write 1 to clear */
            REG(s, r) &= ~v;
            gw_irq_update(s, 0);
            return;
        case R_PMIMR:
        case R_PMIER:
            REG(s, r) = v;
            gw_irq_update(s, 0);
            return;
        case R_SBI_CTL_STAT:
            if (s->hsw) {
                gw_sbi_ctl_write(s, v);
                return;
            }
            break;
        case R_GDRST6:
            if (s->gen >= 12 && (v & 9)) {
                gw_guc_reset(s, 0);
            }
            if (s->gen >= 11) {
                /* Ice Lake: all, render, blitter, media 1 and 3, video enhance */
                static const struct { uint32_t bit, base; } d[] = {
                    { 1u << 1, 0x2000 }, { 1u << 2, 0x22000 }, { 1u << 5, 0x1c0000 }, { 1u << 7, 0x1d0000 },
                    { 1u << 13, 0x1c8000 }, { 1u << 14, 0x1d8000 }, { 1u << 1, 0x1a000 }, { 1u << 1, 0x1c000 },
                    { 1u << 1, 0x1e000 }, { 1u << 1, 0x26000 },     /* (render's domain has the compute engines) */
                    { 1u << 2, 0x3ee000 },
                };

                for (int k = 0; k < ARRAY_SIZE(d); k++) {
                    if (s->xe2 && d[k].base >= 0x1c0000 && d[k].base < 0x200000) {
                        continue;               /* the media GT's */
                    }
                    if ((v & (d[k].bit | 1)) && (k < 5 || (s->xehp && k < 10) || s->xe2)) {
                        gw_ring_reset(s, d[k].base);
                        memset(&s->el[gw_el_index(s, d[k].base)], 0, sizeof(s->el[0]));
                    }
                }
                return;
            }
            if (v & 2) {
                gw_ring_reset(s, 0x2000);
            }
            if (v & 4) {
                gw_ring_reset(s, 0x12000);
            }
            if (v & 8) {
                gw_ring_reset(s, 0x22000);
            }
            if (v & 0x10) {
                gw_ring_reset(s, 0x1a000);
            }
            if (v & 1) {
                gw_ring_reset(s, 0x2000);
                gw_ring_reset(s, 0x12000);
                gw_ring_reset(s, 0x22000);
                gw_ring_reset(s, 0x1a000);
            }
            memset(s->el, 0, sizeof(s->el));
            return;
        }
    }
    if (s->gen >= 5) {
        switch (r) {
        case 0x64838:                           /* EDP_PSR_IIR (Haswell, Broadwell) */
            if (!s->hsw) {
                break;
            }
            /* fall through */
        case 0xc4040:                           /* SERR_INT: error status, write 1 to clear */
        case 0x44040:                           /* GEN7_ERR_INT */
            REG(s, r) &= ~v;
            return;
        case R_DEIIR:
        case R_GTIIR:
        case R_SDEIIR:
            REG(s, r) &= ~v;
            gw_irq_update(s, 0);
            return;
        case R_DEIMR:
        case R_DEIER:
        case R_GTIMR:
        case R_GTIER:
        case R_SDEIMR:
        case R_SDEIER:
            REG(s, r) = v;
            gw_irq_update(s, 0);
            return;
        case R_PCH_ADPA:
            if (v & ADPA_HP_TRIGGER) {          /* a detection cycle: a colour monitor is there */
                v = (v & ~ADPA_HP_TRIGGER) | ADPA_HP_COLOR;
            }
            REG(s, r) = v;
            return;
        }
    }
    if (gw_is_masked(s, r)) {
        uint32_t old = REG(s, r);

        REG(s, r) = (old & ~(v >> 16)) | (v & (v >> 16) & 0xffff);
        if ((r & 0xfff) == RING_MI_MODE && (old & MODE_STOP_RING) && !(REG(s, r) & MODE_STOP_RING)) {
            gw_ring_run(s, r & ~0xfffu);
        }
        return;
    }
    switch (r) {
    case R_IIR:
        REG(s, r) &= ~v;
        gw_irq_update(s, 0);
        return;
    case R_IER:
    case R_IMR:
        REG(s, r) = v;
        gw_irq_update(s, 0);
        return;
    case R_ISR:
        return;
    case R_GMBUS0:
        REG(s, r) = v;
        if (s->gen >= 3 && !(v & 7)) {
            gw_gmbus_stop(s);
        }
        return;
    case R_GMBUS1:
        if (s->gen >= 3) {
            gw_gmbus1_write(s, v);
            return;
        }
        break;
    case R_GMBUS3:
        if (s->gen >= 3) {
            gw_gmbus3_write(s, v);
            return;
        }
        break;
    case R_HOTPLUG_EN:
        if (v & CRT_FORCE_DETECT) {             /* a detection cycle: the CRT is there */
            REG(s, R_HOTPLUG_STAT) = (REG(s, R_HOTPLUG_STAT) & ~0x300u) | CRT_MONITOR_COLOR;
            v &= ~CRT_FORCE_DETECT;
        }
        REG(s, r) = v;
        gw_irq_update(s, 0);
        return;
    case R_HOTPLUG_STAT:
        REG(s, r) &= ~(v & ~0x300u);            /* status: write 1 to clear */
        gw_irq_update(s, 0);
        return;
    }
    for (p = 0; p < 2; p++) {
        if (r == R_PIPESTAT(p)) {
            /* status (and FIFO underrun, bit 31): write 1 to clear; enables */
            REG(s, r) = (REG(s, r) & ~(v & 0x8000ffff) & 0x8000ffff) | (v & 0x7fff0000);
            gw_irq_update(s, 0);
            return;
        }
        if (r == R_PIPECONF(p)) {
            gw_pipeconf_write(s, p, v);
            return;
        }
        if (r == R_DSPSURF(p)) {
            s->flips[p]++;
        }
    }
    REG(s, r) = v;
    if (gw_is_ring(s, r & ~0xfffu) && ((r & 0xfff) == RING_TAIL || (r & 0xfff) == RING_CTL) && s->gen < 8) {
        gw_ring_run(s, r & ~0xfffu);
    }
    if (r >= gw_palette(s, 0) && r < gw_palette(s, 1) + 0x400) {
        s->vga.full_update_gfx = true;
    }
}

static uint64_t gw_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWI830State *s = opaque;
    uint64_t v = 0;
    unsigned i;

    if (addr >= 0x3b0 && addr < 0x3e0) {
        for (i = 0; i < size; i++) {
            v |= (uint64_t)vga_ioport_read(&s->vga, addr + i) << (i * 8);
        }
        return v;
    }
    v = gw_reg_read(s, addr & ~3);
    return extract64(v, (addr & 3) * 8, size * 8);
}

static void gw_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWI830State *s = opaque;
    hwaddr r = addr & ~3;
    unsigned i;

    if (addr >= 0x3b0 && addr < 0x3e0) {
        for (i = 0; i < size; i++) {
            vga_ioport_write(&s->vga, addr + i, (val >> (i * 8)) & 0xff);
        }
        return;
    }
    if (size == 4) {
        gw_reg_write(s, addr, val);
    } else {
        unsigned sh = (addr & 3) * 8;
        uint32_t mask = ((1u << (size * 8)) - 1) << sh, wv = (uint32_t)(val << sh) & mask;

        /* write-1-to-clear registers take only the bytes written */
        if (r == R_IIR || r == R_HOTPLUG_STAT) {
            gw_reg_write(s, r, wv);
        } else if (r == R_PIPESTAT(0) || r == R_PIPESTAT(1)) {
            REG(s, r) = (REG(s, r) & ~(wv & 0x8000ffff)) & ~(mask & 0x7fff0000);
            REG(s, r) |= wv & 0x7fff0000;
            gw_irq_update(s, 0);
        } else {
            uint32_t old = gw_reg_read(s, r);

            gw_reg_write(s, r, (old & ~mask) | wv);
        }
    }
}

static const MemoryRegionOps gw_mmio_ops = {
    .read = gw_mmio_read,
    .write = gw_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* 915/945/G33: GTTADR, the PTEs alone */
static uint64_t gw_gttadr_read(void *opaque, hwaddr addr, unsigned size)
{
    GWI830State *s = opaque;
    uint32_t idx = addr >> 2;

    return idx < s->gtt_entries ? extract64(s->gtt[idx], (addr & 3) * 8, size * 8) : 0;
}

static void gw_gttadr_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWI830State *s = opaque;
    uint32_t idx = addr >> 2;

    if (idx < s->gtt_entries) {
        s->gtt[idx] = deposit32(s->gtt[idx], (addr & 3) * 8, size * 8, val);
    }
}

static const MemoryRegionOps gw_gttadr_ops = {
    .read = gw_gttadr_read,
    .write = gw_gttadr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- device life cycle ---------------------------------------------------------- */

/* GMCH control: graphics memory stolen (bits 4-7); G33 and G4x: the GTT
 * size in bits 8-9 (8-11): 1 MB */
static const struct {
    const char *name;
    uint16_t dev_id;
    int gen;
    bool mobile, g33, g4x;
    uint32_t stolen_mb;
    uint16_t gms;
    const char *rom;
    uint32_t lmem_mb;                   /* DG1, DG2: local memory (the BAR's size), the stolen part at its end */
} gw_models[] = {
    { "i830m", 0x3577, 2, true, false, false, 8, 0x40, "vgabios-gwi8303577.bin" },
    { "i845g", 0x2562, 2, false, false, false, 8, 0x40, "vgabios-gwi8302562.bin" },
    { "i855gm", 0x3582, 2, true, false, false, 32, 0x50, "vgabios-gwi8303582.bin" },
    { "i865g", 0x2572, 2, false, false, false, 32, 0x50, "vgabios-gwi8302572.bin" },
    { "i915g", 0x2582, 3, false, false, false, 32, 0x50, "vgabios-gwi8302582.bin" },
    { "i915gm", 0x2592, 3, true, false, false, 32, 0x50, "vgabios-gwi8302592.bin" },
    { "i945g", 0x2772, 3, false, false, false, 32, 0x50, "vgabios-gwi8302772.bin" },
    { "i945gm", 0x27a2, 3, true, false, false, 32, 0x50, "vgabios-gwi83027a2.bin" },
    { "g33", 0x29c2, 3, false, true, false, 32, 0x150, "vgabios-gwi83029c2.bin" },
    { "i965g", 0x29a2, 4, false, false, false, 32, 0x50, "vgabios-gwi83029a2.bin" },
    { "i965gm", 0x2a02, 4, true, false, false, 32, 0x50, "vgabios-gwi8302a02.bin" },
    { "g45", 0x2e22, 4, false, false, true, 32, 0x150, "vgabios-gwi8302e22.bin" },
    { "ilk", 0x0042, 5, false, false, true, 32, 0x150, "vgabios-gwi8300042.bin" },
    { "snb", 0x0102, 6, false, false, true, 64, 0x0110, "vgabios-gwi8300102.bin" },
    { "ivb", 0x0162, 7, false, false, true, 64, 0x0110, "vgabios-gwi8300162.bin" },
    { "hsw", 0x0412, 7, false, false, true, 64, 0x0110, "vgabios-gwi8300412.bin" },
    { "bdw", 0x1612, 8, false, false, true, 64, 0x0240, "vgabios-gwi8301612.bin" },
    { "skl", 0x1912, 9, false, false, true, 64, 0x0240, "vgabios-gwi8301912.bin" },
    { "kbl", 0x5912, 9, false, false, true, 64, 0x0240, "vgabios-gwi8305912.bin" },
    { "cfl", 0x3e92, 9, false, false, true, 64, 0x0240, "vgabios-gwi8303e92.bin" },
    { "icl", 0x8a52, 11, false, false, true, 64, 0x0240, "vgabios-gwi8308a52.bin" },
    { "tgl", 0x9a49, 12, false, false, true, 64, 0x0240, "vgabios-gwi8309a49.bin" },
    { "ehl", 0x4555, 11, false, false, true, 64, 0x0240, "vgabios-gwi8304555.bin" },
    { "jsl", 0x4e61, 11, false, false, true, 64, 0x0240, "vgabios-gwi8304e61.bin" },
    { "rkl", 0x4c8a, 12, false, false, true, 64, 0x0240, "vgabios-gwi8304c8a.bin" },
    { "adls", 0x4680, 12, false, false, true, 64, 0x0240, "vgabios-gwi8304680.bin" },
    { "rpls", 0xa780, 12, false, false, true, 64, 0x0240, "vgabios-gwi830a780.bin" },
    { "adlp", 0x46a6, 12, false, false, true, 64, 0x0240, "vgabios-gwi83046a6.bin" },
    { "adln", 0x46d0, 12, false, false, true, 64, 0x0240, "vgabios-gwi83046d0.bin" },
    { "rplp", 0xa7a0, 12, false, false, true, 64, 0x0240, "vgabios-gwi830a7a0.bin" },
    { "dg1", 0x4905, 12, false, false, true, 256, 0x0240, "vgabios-gwi8304905.bin", 256 },
    { "a770", 0x56a0, 12, false, false, true, 256, 0x0240, "vgabios-gwi83056a0.bin", 256 },
    { "a380", 0x56a5, 12, false, false, true, 256, 0x0240, "vgabios-gwi83056a5.bin", 256 },
    { "b580", 0xe20b, 12, false, false, true, 256, 0x0240, "vgabios-gwi830e20b.bin", 256 },
    { "gm45", 0x2a42, 4, true, false, true, 32, 0x150, "vgabios-gwi8302a42.bin" },
};

/* the host bridge is the GMCH: its control word says what the BIOS stole */
static void gw_set_gmch(GWI830State *s)
{
    PCIDevice *host = pci_find_device(pci_get_bus(&s->dev), 0, PCI_DEVFN(0, 0));

    if (host && s->gen < 6) {
        pci_set_word(host->config + 0x52, s->gmch);
        pci_set_word(host->wmask + 0x52, 0);
    }
}

/* GDRST (965 and later): a reset finishes at once */
static void gw_config_write(PCIDevice *dev, uint32_t addr, uint32_t val, int len)
{
    GWI830State *s = GW_I830(dev);

    pci_default_write_config(dev, addr, val, len);
    if (s->gen >= 4 && s->gen <= 5 && addr <= 0xc0 && addr + len > 0xc0) {
        uint8_t g = dev->config[0xc0];

        if (g & 1) {
            switch ((g >> 2) & 3) {
            case 0:                             /* full */
            case 1:                             /* render */
                gw_ring_reset(s, 0x2000);
                if (!((g >> 2) & 3) && s->g4x) {
                    gw_ring_reset(s, 0x4000);
                }
                break;
            case 3:                             /* media */
                if (s->g4x) {
                    gw_ring_reset(s, 0x4000);
                }
                break;
            }
        }
        dev->config[0xc0] = g & ~3u;            /* reset done */
    }
}

static void gw_realize(PCIDevice *dev, Error **errp)
{
    GWI830State *s = GW_I830(dev);
    VGACommonState *vga = &s->vga;
    MachineState *ms = MACHINE(qdev_get_machine());
    uint8_t *edid = s->i2cddc.edid_blob;
    int i = 0, k, sum = 0;

    if (s->model) {
        for (i = 0; i < ARRAY_SIZE(gw_models); i++) {
            if (!strcmp(s->model, gw_models[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(gw_models)) {
            error_setg(errp, "gw-i830: unknown model '%s' (i830m, i845g, i855gm, i865g, i915g, i915gm, "
                       "i945g, i945gm, g33, i965g, i965gm, g45, gm45, ilk, snb, ivb, hsw, bdw, skl, kbl, cfl, icl, ehl, "
                       "jsl, tgl, rkl, adls, rpls, adlp, adln, rplp, dg1, a770, a380, b580)", s->model);
            return;
        }
    }
    s->dev_id = gw_models[i].dev_id;
    s->gen = gw_models[i].gen;
    s->cur_stride = s->gen >= 7 ? 0x1000 : 0x40;
    s->mobile = gw_models[i].mobile;
    s->g33 = gw_models[i].g33;
    s->gma945 = s->gen == 3 && gw_models[i].dev_id >= 0x2772;
    s->g4x = gw_models[i].g4x;
    s->hsw = s->dev_id == 0x0412 || s->gen >= 8;
    s->pte_words = s->gen >= 8 ? 2 : 1;
    s->dgfx = gw_models[i].lmem_mb != 0;
    s->xe2 = s->dev_id == 0xe20b;
    s->xehp = s->dev_id == 0x56a0 || s->dev_id == 0x56a5 || s->xe2;
    s->adls = s->dev_id == 0x4680 || s->dev_id == 0xa780;
    s->port = s->adls || s->xe2 ? 3 : PORT_B;           /* (TC1) */
    /* DDI B's DDC: GMBUS pin 5 with Sunrise/Kaby Point (Skylake, Kaby
     * Lake), pin 1 with Cannon Point (Coffee Lake) */
    s->ddc_pin = s->gen < 9 ? GMBUS_PIN_VGADDC : s->adls || s->xe2 ? 9 : s->gen >= 11 ? 2 : s->dev_id == 0x3e92 ? 1 : GMBUS_PIN_DPB;
    s->gmch = gw_models[i].gms | (gw_models[i].gen < 6 ? 0x0004 : 0);  /* graphics enabled, 128 MB aperture (830-865) */
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    if (s->gen >= 9) {
        pci_set_byte(dev->config + PCI_REVISION_ID, 0x07);     /* a production stepping */
    }
    if (!dev->romfile) {                        /* (the class's own is filled in after this) */
        dev->romfile = g_strdup(gw_models[i].rom);
    }
    vga->vram_size_mb = gw_models[i].stolen_mb;
    s->aper_size = s->gen == 2 ? 128 * MiB : 256 * MiB;
    s->stolen = s->dgfx ? 32 * MiB : vga->vram_size_mb * MiB;
    if (s->dgfx) {
        s->aper_size = vga->vram_size_mb * MiB;
    }
    s->lmem = s->aper_size;
    if (s->xe2) {                               /* 1 GB, the BAR shows a quarter of it */
        vga->vram_size_mb = 1024;
        s->lmem = 1024 * MiB;
    }
    if (s->gen == 2) {
        s->mmio_size = 512 * KiB;
        s->gtt_off = 0x10000;
        s->gtt_entries = s->aper_size >> 12;
    } else if (s->gen == 3) {
        s->mmio_size = 512 * KiB;
        s->gtt_off = 0;                         /* GTTADR */
        s->gtt_entries = s->g33 ? 256 * KiB : s->aper_size >> 12;
    } else if (!s->g4x) {
        s->mmio_size = 1 * MiB;
        s->gtt_off = 512 * KiB;
        s->gtt_entries = 128 * KiB;             /* PGETBL_CTL: 512 KB of PTEs */
    } else if (s->gen < 8) {
        s->mmio_size = 4 * MiB;
        s->gtt_off = 2 * MiB;
        s->gtt_entries = 256 * KiB;             /* GMCH: 1 MB of PTEs */
    } else {
        s->mmio_size = 16 * MiB;                /* Broadwell: the GTT in the top half */
        s->gtt_off = 8 * MiB;
        s->gtt_entries = s->xe2 ? 1024 * KiB : 256 * KiB;   /* GGC (GGMS 1): 2 MB of 64-bit PTEs, a 1 GB GGTT; Xe2: 4 GB */
    }

    /* the BIOS stole the memory right above the RAM below 4 GB */
    s->stolen_base = s->stolen_base_prop ? s->stolen_base_prop : ROUND_UP(ms->ram_size, 1 * MiB);
    if (s->dgfx) {
        s->stolen_base = s->lmem - s->stolen;           /* an offset in the local memory */
    } else if (s->stolen_base + s->stolen > 0xe0000000ull) {
        error_setg(errp, "gw-i830: the stolen memory does not fit below the PCI hole "
                   "(use less than 3 GB of RAM or set stolen-base)");
        return;
    }

    s->gtt = g_new0(uint32_t, (size_t)s->gtt_entries * s->pte_words);
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_gfx_ops, s);
    memory_region_init_alias(&s->stolen_mr, OBJECT(dev), "gw-i830.stolen", &vga->vram, 0,
                             s->dgfx ? s->lmem : s->stolen);
    memory_region_add_subregion_overlap(get_system_memory(), s->dgfx ? GW_LM_WINDOW : s->stolen_base, &s->stolen_mr, 1);

    s->i2c = i2c_init_bus(DEVICE(s), "gw-i830.ddc");
    bitbang_i2c_init(&s->bbi2c, s->i2c);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(s->i2c), &error_abort);
    edid[20] = 0x08;                            /* analog, 0.7 V, separate syncs */
    edid[24] = (edid[24] & ~0x18) | 0x08;       /* RGB colour display */
    if (s->gen >= 9) {
        edid[20] = 0x80;                        /* Skylake: a digital (HDMI/DVI) monitor */
        edid[24] &= ~0x18;                      /* RGB 4:4:4 */
    }
    for (k = 0; k < 127; k++) {
        sum += edid[k];
    }
    edid[127] = (uint8_t)(256 - (sum & 0xff));

    memory_region_init_io(&s->aper, OBJECT(dev), &gw_aper_ops, s, "gw-i830.aperture", s->aper_size);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_mmio_ops, s, "gw-i830.mmio", s->mmio_size);
    if (s->gen == 2) {
        /* BAR0: aperture, BAR1: 512 KB of registers with the GTT at 64 KB */
        pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->aper);
        pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    } else {
        /* BAR0: registers (and the GTT on the 965 and G4x), BAR2: aperture,
         * BAR3 (915, 945, G33): the GTT */
        pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
        if (s->dgfx) {                          /* BAR 2: the local memory itself */
            memory_region_init_alias(&s->lmem_bar, OBJECT(dev), "gw-i830.lmem", &vga->vram, 0, s->aper_size);
            pci_register_bar(dev, 2, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->lmem_bar);
        } else {
            pci_register_bar(dev, 2, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->aper);
        }
        if (s->gen == 3) {
            memory_region_init_io(&s->gttadr, OBJECT(dev), &gw_gttadr_ops, s, "gw-i830.gtt",
                                  (uint64_t)s->gtt_entries * 4);
            pci_register_bar(dev, 3, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->gttadr);
        }
        pci_set_long(dev->config + 0x5c, (uint32_t)s->stolen_base);   /* BSM */
    }
    if (s->gen >= 6) {
        /* Sandy Bridge: the GMCH control word moved into the graphics
         * device (GGC, 50h): stolen memory in 32 MB (bits 3-7), GTT size */
        pci_set_word(dev->config + 0x50, s->gmch);
        pci_set_word(dev->wmask + 0x50, 0);
    }
    if (s->gen >= 4 && s->gen <= 5) {
        dev->wmask[0xc0] = 0xff;                /* GDRST */
    }
    if (s->gen >= 11) {
        /* Ice Lake: the stolen memory's base (BDSM) moved to C0h, 64 bits */
        pci_set_long(dev->config + 0xc0, (uint32_t)s->stolen_base | 1);
        pci_set_long(dev->config + 0xc4, (uint32_t)(s->stolen_base >> 32));
    }
    dev->config[PCI_INTERRUPT_PIN] = 1;
    if (!s->pci23) {
        /* a function before PCI 2.3: Interrupt Disable reads 0 (test of GPUWIN's polling) */
        pci_word_test_and_clear_mask(dev->wmask + PCI_COMMAND, PCI_COMMAND_INTX_DISABLE);
    }
    if (s->gen >= 3 && s->msi && msi_nonbroken) {       /* (not on a machine without MSI) */
        /* 915 and later: the MSI capability at 90h (one message, 32-bit address) */
        if (msi_init(dev, 0x90, 1, false, false, errp) < 0) {
            return;
        }
    }
    gw_set_gmch(s);

    for (k = 0; k < 2; k++) {
        timer_init_ns(&s->pipe[k].timer, QEMU_CLOCK_VIRTUAL, k ? gw_vblank_b : gw_vblank_a, s);
    }
}

static void gw_reset(DeviceState *d)
{
    GWI830State *s = GW_I830(d);
    int i;

    vga_common_reset(&s->vga);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->gtt, 0, (size_t)s->gtt_entries * 4 * s->pte_words);
    memset(s->el, 0, sizeof(s->el));
    memset(s->dsb_pending, 0, sizeof(s->dsb_pending));
    gw_guc_reset(s, 0);
    gw_guc_reset(s, 1);
    s->vm.on = false;
    s->use_vm = false;
    s->mode = VGA_MODE;
    s->disp_pipe = s->disp_plane = 0;
    s->gpio_lines = 0x1010;
    s->isr_prev = 0;
    s->flips[0] = s->flips[1] = 0;
    gw_gmbus_stop(s);
    s->gm_status = 0;
    /* what the video BIOS leaves: the stolen memory at the start of the
     * aperture, pipe A on with the 720x400 VGA timings (28.3 MHz), the
     * planes off (the VGA plane shows), the DAC on */
    for (i = 0; i < (int)(s->stolen >> 12) && i < (int)s->gtt_entries; i++) {
        if (s->pte_words == 2) {
            uint64_t pte = (s->dgfx ? 0 : s->stolen_base) + (uint64_t)i * 4096;

            pte |= 3;                           /* present, writable (DG1: in local memory) */

            s->gtt[i * 2] = (uint32_t)pte;
            s->gtt[i * 2 + 1] = (uint32_t)(pte >> 32);
        } else {
            s->gtt[i] = gw_g_pte(s, s->stolen_base + (uint64_t)i * 4096);
        }
    }
    REG(s, R_PGTBL_CTL) = 0x00000001;
    REG(s, R_HTOTAL(0)) = (899 << 16) | 719;
    REG(s, R_HBLANK(0)) = (899 << 16) | 719;
    REG(s, R_HSYNC(0)) = (845 << 16) | 737;
    REG(s, R_VTOTAL(0)) = (448 << 16) | 399;
    REG(s, R_VBLANK(0)) = (448 << 16) | 399;
    REG(s, R_VSYNC(0)) = (413 << 16) | 411;
    REG(s, R_PIPESRC(0)) = (719 << 16) | 399;
    REG(s, R_PIPECONF(0)) = PIPE_ENABLE;
    REG(s, R_ADPA) = ADPA_DAC_ENABLE;
    if (s->gen >= 5) {
        /* Ironlake: the analog port and its DPLL are in the PCH, fed by
         * transcoder A over FDI; the FDI PLL as the BIOS programmed it
         * (2.7 GHz) */
        REG(s, R_ADPA) = 0;
        REG(s, R_PCH_ADPA) = ADPA_DAC_ENABLE;
        REG(s, R_PCH_DPLL(0)) = 0x84800000;     /* DAC, p1 8, p2 /10 */
        REG(s, R_PCH_FP0(0)) = 0x00041306;      /* n 4, m1 19, m2 6: 2260 MHz from 120 MHz */
        REG(s, R_TRANSCONF(0)) = TRANS_ENABLE;
        if (s->gen >= 6) {
            REG(s, R_PCH_DPLL_SEL) = 8;         /* Cougar Point: transcoder A on DPLL A */
            REG(s, 0xc2014) = 1u << 13;         /* SFUSE_STRAP: fuses locked, display and CRT there */
            REG(s, 0x145d10) = 0x1008040c;      /* MCH_SSKPD: memory latencies WM0 1.2 us, LP1-3 2, 4, 8 us */
        }
        if (s->hsw) {
            /* Haswell: pipe A's transcoder sends FDI over DDI E to the
             * Lynx Point transcoder and DAC; DDI E clocked by the SPLL
             * (1350 MHz), the pixel clock by iCLKIP (28.322 MHz: divsel
             * 93, phaseinc 21); the display power well on at the BIOS's
             * request; memory latencies WM0 2 us, LP1-4 2, 18, 45, 80 us */
            REG(s, R_PCH_DPLL_SEL) = 0;
            REG(s, R_PCH_DPLL(0)) = 0;
            REG(s, R_PWR_WELL_CTL1) = 0x80000000u;
            REG(s, R_TRANS_DDI_FUNC_CTL(0)) = 0x80000000u | (PORT_E << 28) | (4u << 24) | (1u << 1);
            REG(s, R_TRANS_CLK_SEL(0)) = (PORT_E + 1u) << 29;
            REG(s, R_PORT_CLK_SEL(PORT_E)) = 3u << 29;
            REG(s, R_SPLL_CTL) = 0x80000000u | (1u << 26);
            REG(s, R_DDI_BUF_CTL(PORT_E)) = 0x80000000u | (1u << 1);
            REG(s, R_DP_TP_CTL(PORT_E)) = 0x80000000u | (1u << 18) | (1u << 15) | (3u << 8);
            REG(s, R_PIXCLK_GATE) = 1;
            REG(s, 0x60100) = 0;                /* no FDI TX on Haswell: DDI E is the transmitter */
            REG(s, 0x46000) = 0;
            REG(s, 0xc2014) = (1u << 13);       /* SFUSE_STRAP: no DDI B-D detected */
            REG(s, 0x145d10) = (80u << 20) | (36u << 12) | (4u << 4);
            REG(s, 0x145d14) = (20u << 24) | 160u;
            s->sbi_n = 0;
            *gw_sbi_reg(s, 0, 0x0600, true) = (93u << 1) | (21u << 8);
            *gw_sbi_reg(s, 0, 0x060c, true) = 0;
            *gw_sbi_reg(s, 0, 0x0610, true) = 0;
        }
        if (s->gen >= 9) {
            /* Skylake: pipe A's transcoder sends HDMI out of DDI B, clocked
             * by DPLL1 (HDMI mode, DCO 8496.6 MHz / (3 * 4 * 5) / 5:
             * 28.322 MHz); DPLL0 for the CD clock; every power well and
             * the display buffer on at the BIOS's request */
            REG(s, R_PCH_ADPA) = 0;
            REG(s, R_TRANSCONF(0)) = 0;
            REG(s, 0xf000c) = 0;
            REG(s, R_PIXCLK_GATE) = 0;
            REG(s, R_SPLL_CTL) = 0;
            REG(s, R_PORT_CLK_SEL(PORT_E)) = 0;
            REG(s, R_TRANS_CLK_SEL(0)) = 0;
            REG(s, R_DDI_BUF_CTL(PORT_E)) = 0;
            REG(s, R_DP_TP_CTL(PORT_E)) = 0;
            REG(s, R_PWR_WELL_CTL1) = 0xaaaaaaaau;
            REG(s, R_DBUF_CTL) = 1u << 31;
            REG(s, R_TRANS_DDI_FUNC_CTL(0)) = 0x80000000u | (PORT_B << 28) | (1u << 17) | (1u << 16);
            REG(s, R_DDI_BUF_CTL(PORT_B)) = 0x80000000u;
            REG(s, R_LCPLL1_CTL) = 0x80000000u;
            REG(s, R_LCPLL2_CTL) = 0x80000000u;
            REG(s, R_DPLL_CTRL1) = 1u | (2u << 1) | (1u << 6) | (1u << 11);   /* DPLL0 810 MHz; DPLL1 HDMI */
            REG(s, R_DPLL_CTRL2) = (1u << 3) | (1u << 4);                      /* DDI B on DPLL1 */
            REG(s, R_DPLL_CFGCR1(1)) = 0x80000000u | (819u << 9) | 354;
            REG(s, R_DPLL_CFGCR2(1)) = (4u << 8) | 0x80 | (0u << 5) | (2u << 2);
            REG(s, R_PLANE_STRIDE(0)) = 0;
            REG(s, 0xc2014) = 1u << 2;          /* SFUSE_STRAP: DDI B there */
            REG(s, 0x145d10) = 0;
            REG(s, 0x145d14) = 0;
        }
        if (s->gen >= 11) {
            /* Ice Lake: DDI B is a combo PHY clocked by combo DPLL0
             * (DCO 8496.6 MHz / (5 * 4 * 3) / 5); the CD clock PLL off
             * (i915 sets it up); every power well asked for */
            REG(s, R_LCPLL1_CTL) = 0;
            REG(s, R_LCPLL2_CTL) = 0;
            REG(s, R_DPLL_CTRL1) = 0;
            REG(s, R_DPLL_CTRL2) = 0;
            REG(s, R_DPLL_CFGCR1(1)) = 0;
            REG(s, R_DPLL_CFGCR2(1)) = 0;
            REG(s, 0x45440) = 0xaaaaaaaau;
            REG(s, 0x45450) = 0xaaaaaaaau;
            REG(s, R_ICL_DPLL_EN(0)) = 0x80000000u | (1u << 27);
            REG(s, R_ICL_CFGCR0(0)) = (819u << 10) | 354;
            REG(s, R_ICL_CFGCR1(0)) = (4u << 10) | (1u << 9) | (4u << 6) | (4u << 2);
            REG(s, R_DPCLKA_CFGCR0) = (1u << 10) | (1u << 24) | (1u << 4) | (1u << 5);  /* only DDI B's clock on */
            if (s->gen >= 12) {                 /* Tiger Lake: the port + 1 selects; the dividers moved */
                REG(s, R_TRANS_DDI_FUNC_CTL(0)) = 0x80000000u | ((s->port + 1u) << 27) | (1u << 17) | (1u << 16);
                REG(s, R_DDI_BUF_CTL(PORT_B)) = 0;
                REG(s, R_DDI_BUF_CTL(s->port)) = 0x80000000u;
                REG(s, 0x164000) = 0;
                REG(s, 0x164004) = 0;
                REG(s, R_ICL_CFGCR0(0)) = (819u << 10) | 354;
                REG(s, R_ICL_CFGCR1(0)) = (4u << 10) | (1u << 9) | (4u << 6) | (4u << 2);
            }
            /* two channels of one 8 GB, single rank, x8 DIMM each (MCHBAR) */
            REG(s, 0x14500c) = 8;
            REG(s, 0x145010) = 8;
            /* the top MB of the stolen memory reserved (GEN6_STOLEN_RESERVED) */
            REG(s, 0x1082c0) = (uint32_t)(s->stolen_base + s->stolen - MiB) | 1;
            REG(s, 0x1082c4) = (uint32_t)((s->stolen_base + s->stolen - MiB) >> 32);
            if (s->gen >= 12) {
                REG(s, 0x913c) = 0x3f;          /* GEOMETRY_DSS_ENABLE: six dual subslices */
            }
            if (s->dgfx) {
                /* the memory controller as i915 reads it: LPDDR4X at
                 * 2133 MHz (ratio 16 of 133 MHz), tRP and tRCD 38, tRDPRE 16, tRAS 90 */
                REG(s, 0x145918) = 16u << 2;
                REG(s, 0x144000) = (16u << 11) | 38;
                REG(s, 0x144004) = (38u << 9) | (90u << 1);
                REG(s, 0x10100c) = 1u << 9;     /* GU_CNTL_PROTECTED: the display engine is there */
                REG(s, 0x1080c0) = (uint32_t)s->stolen_base;            /* DSMBASE: the stolen memory */
                REG(s, 0x108100) = (uint32_t)s->stolen_base - 8 * MiB;  /* GSMBASE: the GTT, below it */
                REG(s, 0x101010) = 1u << 7;     /* GU_CNTL: the local memory is set up */
            }
            if (s->xe2) {
                /* Battlemage: graphics 20.1, media 13.1, display 14.1; one
                 * L3 node, one compute and one service copy engine, one
                 * video and one video enhancement engine in the media GT */
                REG(s, 0xd8c) = (20u << 22) | (1u << 14) | 4;
                REG(s, 0x380d8c) = (13u << 22) | (1u << 14) | 4;
                REG(s, 0x510a0) = (14u << 22) | (1u << 14) | 4;
                REG(s, 0x1083a0) = 1u << 8;     /* SG_TILE_ADDR_RANGE: 1 GB */
                REG(s, 0x9118) = (1u << 16) | 1;
                REG(s, 0x8800) = (uint32_t)(s->stolen_base - 10 * MiB) | 1;    /* the compression data: 2 MB below the GTT */
                REG(s, 0x9114) = 1u << 16;      /* compute engine 0 */
                REG(s, 0x913c) = REG(s, 0x9144) = 0xf;                 /* Xe cores */
                REG(s, 0x9134) = 0xff;
                REG(s, 0x380000 + 0x9140) = (1u << 16) | 1;
                REG(s, 0x1082c0) |= 1u << 7;    /* WOPCM: 2 MB */
                for (i = 0; i < 11; i++) {      /* PWRCTX_MAXCNT: 6.4 us idle before an engine's power goes */
                    static const uint32_t e[11] = { 0x2000, 0x22000, 0x1c0000, 0x1c8000, 0x1d0000, 0x1a000, 0x1c000, 0x1e000,
                                                    0x26000, 0x1d8000, 0x3ee000 };

                    REG(s, e[i] + 0x54) = 10;
                }
                REG(s, 0x138000) = REG(s, 0x138020) = 171 | (24u << 16);   /* 2850 and 400 MHz (16.67 MHz units) */
                REG(s, 0x138008) = REG(s, 0x13800c) = REG(s, 0x138028) = REG(s, 0x13802c) = 102;    /* 1700 */
                REG(s, 0x51004) = 2u << 29;     /* the display's reference clock: 38.4 MHz */
                REG(s, 0x45700) = 8 | (6u << 4) | (2u << 8);           /* GDDR, six channels, two points */
                for (i = 0; i < 2; i++) {
                    REG(s, 0x45710 + i * 8) = (24u << 24) | (24u << 16) | (i ? 0x1c70 : 0x0e38);
                    REG(s, 0x45714 + i * 8) = (48u << 8) | 12;
                }
                REG(s, R_ICL_DPLL_EN(0)) = 0;
                REG(s, R_ICL_CFGCR0(0)) = REG(s, R_ICL_CFGCR1(0)) = REG(s, R_DPCLKA_CFGCR0) = 0;
                REG(s, R_CX0_BUF1) = 1u << 29;
                REG(s, R_CX0_CLOCK) = (1u << 31) | (1u << 29) | (8u << 12) | (1u << 10);
                gw_c20_bios(s);
            } else if (s->xehp) {
                /* 1 GB of local memory by its register, of which the
                 * model has what the BAR shows: the compression data's
                 * place (FLAT_CCS_BASE) begins below its end */
                REG(s, 0x4900) = 1u << 8;
                REG(s, 0x4910) = (uint32_t)(s->stolen_base >> 16) << 8;
                REG(s, 0x9118) = 0xf;           /* MEML3 of every slice */
                REG(s, 0x9134) = 0xff;          /* EU pairs */
                REG(s, 0x913c) = REG(s, 0x9144) = s->dev_id == 0x56a5 ? 0xff : 0xffffffffu;    /* Xe cores: 8, 32 */
                REG(s, 0xc068) = 1u << 30;      /* GUC_SHIM_CONTROL2: the GSC loads the HuC */
                REG(s, 0xc340) = 0x94000 | 3;   /* the GuC's part of the WOPCM, locked by the BIOS */
                REG(s, 0xc050) = 0xcf000 | 1;
                /* DDI B: MPLLB at 25.175 MHz (i915's table) */
                REG(s, R_ICL_DPLL_EN(0)) = 0;
                REG(s, R_ICL_CFGCR0(0)) = REG(s, R_ICL_CFGCR1(0)) = REG(s, R_DPCLKA_CFGCR0) = 0;
                REG(s, R_ICL_DPLL_EN(1)) = 0x80000000u;
                REG(s, R_SNPS(1, 0x04)) = (1u << 31) | (1u << 29) | (5u << 5) | (1u << 10) | (2u << 26);
                REG(s, R_SNPS(1, 0x1c)) = (1u << 12) | 128 | (1u << 15);
                REG(s, R_SNPS(1, 0x08)) = (1u << 30) | (1u << 31) | 143;
                REG(s, R_SNPS(1, 0x0c)) = 36663 | (71u << 16);
                for (i = 0; i < 4; i++) {
                    REG(s, R_SNPS(i, 0x188)) = 3u << 27;    /* reference clock range: 100 MHz */
                }
            }
        }
        REG(s, 0x60100) = 0x80000000;           /* FDI TX A */
        REG(s, 0xf000c) = 0x80000000;           /* FDI RX A */
        REG(s, 0x46000) = 25;                   /* FDI_PLL_BIOS_0: (25 + 2) * 100 MHz */
        for (i = 0; i < 6; i++) {
            REG(s, 0xe0000 + i * 4) = REG(s, R_HTOTAL(0) + i * 4);    /* transcoder A timings */
        }
    } else if (s->gen == 2) {
        REG(s, R_DPLL(0)) = 0x80120000;         /* p1 18, p2 0: /40 */
        REG(s, R_FP0(0)) = 0x00031406;          /* n 3, m1 20, m2 6: 1132.8 MHz */
    } else {
        REG(s, R_DPLL(0)) = 0x84400000;         /* DAC, p1 7, p2 /10 */
        REG(s, R_FP0(0)) = 0x00020d06;          /* n 2, m1 13, m2 6: 1992 MHz */
    }
    for (i = 0; i < 256; i++) {
        REG(s, gw_palette(s, 0) + i * 4) = i * 0x010101;
        REG(s, gw_palette(s, 1) + i * 4) = i * 0x010101;
    }
    gw_set_gmch(s);
    if (s->gen >= 4) {
        s->dev.config[0xc0] = 0;
    }
    for (i = 0; i < 2; i++) {
        s->pipe[i].start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        gw_vblank_arm(s, i);
    }
    pci_set_irq(&s->dev, 0);
}

static void gw_exit(PCIDevice *dev)
{
    GWI830State *s = GW_I830(dev);

    timer_del(&s->pipe[0].timer);
    timer_del(&s->pipe[1].timer);
    memory_region_del_subregion(get_system_memory(), &s->stolen_mr);
    qemu_graphic_console_close(s->vga.con);
    g_free(s->gtt);
    g_free(s->guc[0].ctx);
    g_free(s->guc[1].ctx);
}

static void gw_init(Object *o)
{
    GWI830State *s = GW_I830(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
}

static const Property gw_properties[] = {
    DEFINE_PROP_STRING("model", GWI830State, model),
    DEFINE_PROP_BOOL("msi", GWI830State, msi, true),
    DEFINE_PROP_BOOL("pci23", GWI830State, pci23, true),
    DEFINE_PROP_BOOL("trace", GWI830State, trace, false),
    DEFINE_PROP_UINT64("stolen-base", GWI830State, stolen_base_prop, 0),
};

static void gw_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_reset);
    device_class_set_props(dc, gw_properties);
    dc->hotpluggable = false;
    dc->desc = "Intel 830M to Ivy Bridge integrated graphics (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x8086;
    k->device_id = 0x3577;
    k->romfile = "vgabios-gwi8303577.bin";     /* test/qemu/MKVGA.PY */
    k->realize = gw_realize;
    k->exit = gw_exit;
    k->config_write = gw_config_write;
}

static const TypeInfo gw_info = {
    .name = TYPE_GW_I830,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWI830State),
    .instance_init = gw_init,
    .class_init = gw_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void gw_register_types(void)
{
    type_register_static(&gw_info);
}

type_init(gw_register_types)
