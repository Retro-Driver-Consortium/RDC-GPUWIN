/*
 * QEMU AMD GCN emulation for GPUWIN: the Volcanic Islands chips (GCN 3 and
 * 4) as Linux amdgpu drives them. model=rx460 is a Polaris 11 (Radeon RX
 * 460, 67EFh).
 *
 * The video BIOS (test/qemu/MKVGA.PY with MKGCN.PY) carries GPUWIN's own
 * AtomBIOS for this chip: data tables (firmware and VRAM information, the
 * display object paths, the GPIO pins, the PowerPlay table) and command
 * tables that hand their parameters to this model through the AtomBIOS
 * mailbox (MBOX_DATA, MBOX_CMD), as in gw-avivo.
 *
 * Bring-up stage: the chip's register file (MMIO and the indirect spaces:
 * the SMC's, PCIE's), the memory controller's strap and size registers,
 * the idle status of every engine. Registers that are not modelled keep
 * what is written; reads of registers nothing has written are logged once
 * when the device's "trace" property is on.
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
#include "migration/vmstate.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_GCN "gw-gcn"
OBJECT_DECLARE_SIMPLE_TYPE(GWGcnState, GW_GCN)

#define MMIO_SIZE               (256 * KiB)
#define DOORBELL_SIZE           (2 * MiB)
#define SMC_RAM_SIZE            (256 * KiB)

/* registers (dword index, as amdgpu's asic_reg headers) */
#define mmMM_INDEX              0x0000
#define mmMM_DATA               0x0001
#define mmMM_INDEX_HI           0x0006
#define mmPCIE_INDEX_2          0x000c
#define mmPCIE_DATA_2           0x000d
#define mmPCIE_INDEX            0x000e
#define mmPCIE_DATA             0x000f
#define mmSMC_IND_ACCESS_CNTL   0x0092
#define mmSMC_MESSAGE_0         0x0094
#define mmSMC_RESP_0            0x0095
#define mmSMC_MSG_ARG_0         0x00a4
#define mmSMC_IND_INDEX_11      0x01ac
#define mmSMC_IND_DATA_11       0x01ad
#define mmSRBM_STATUS2          0x0393
#define mmSRBM_STATUS           0x0394
#define mmBIOS_SCRATCH_0        0x05c9
#define mmMC_VM_FB_LOCATION     0x0809
#define mmMC_ARB_RAMCFG         0x09d8
#define mmMC_SEQ_MISC0          0x0a80
#define mmCONFIG_MEMSIZE        0x150a
#define mmBIF_FB_EN             0x1524
#define mmCC_DRM_ID_STRAPS      0x1559
#define mmGRBM_STATUS           0x2004
#define mmMBOX_DATA             0x3f80          /* GPUWIN's AtomBIOS mailbox: FE00h */
#define ATOM_S7_ASIC_INIT_COMPLETE 0x00000200

/* the SMC's indirect space (ix*): its RAM below 40000h, then registers */
#define ixFIRMWARE_FLAGS        0x0003f000
#define ixSMC_SYSCON_RESET_CNTL 0x80000000
#define ixSMC_SYSCON_CLOCK_CNTL_0 0x80000004
#define ixSMC_PC_C              0x80000370
#define ixRCU_UC_EVENTS         0xc0000004
#define ixSMU_STATUS            0xe0003088
#define ixSMU_FIRMWARE          0xe00030a4
#define SMC_AUTO_INCREMENT_11   0x00000800
#define SMC_FW_HEADER           0x20000         /* SMU7_FIRMWARE_HEADER_LOCATION */
#define SMC_FW_HEADER_SOFT_REGS 48              /* SMU74_Firmware_Header.SoftRegisters */
#define SMC_SOFT_UCODE_LOAD_STATUS 108          /* SMU74_SoftRegisters.UcodeLoadStatus */

/* SMC messages (smu7_ppsmc.h) */
#define PPSMC_Result_OK         0x01
#define PPSMC_MSG_LoadUcodes    0x254
#define mmMBOX_CMD              0x3f88          /* FE20h */

/* a command queue: the graphics ring, a compute HQD, an SDMA ring */
struct gw_gcn_queue {
    bool active, busy;
    uint64_t base;                              /* ring address (VMID 0) */
    uint32_t size_dw;
    uint32_t rptr, wptr;                        /* dwords */
    uint64_t rptr_addr;                         /* read pointer write-back, 0: none */
    uint64_t wptr_poll;
    uint32_t *rptr_store;                       /* the register mirroring the read pointer */
    uint32_t ring_id;                           /* in interrupt entries */
    int doorbell;                               /* index, -1: none */
    uint64_t ib_base;                           /* the indirect buffer being run */
    int ib_vmid;
};

struct GWGcnState {
    PCIDevice parent_obj;
    VGACommonState vga;
    MemoryRegion vram_bar;
    MemoryRegion doorbell;
    MemoryRegion io;
    MemoryRegion mmio;
    I2CDDCState i2cddc;
    bitbang_i2c_interface bbi2c;
    char *model;
    bool trace;

    uint16_t dev_id;
    bool pclk_v6;                               /* the BIOS's SetPixelClock is v1.6 (DCE 10) */
    uint8_t rev_id;
    uint32_t regs[MMIO_SIZE / 4];
    uint8_t seen[MMIO_SIZE / 4];                /* written, or already logged */
    uint8_t smc_ram[SMC_RAM_SIZE];
    GHashTable *smc_regs;                       /* SMC indirect registers past the RAM */
    GHashTable *pcie_regs;                      /* PCIE indirect registers */
    uint64_t mm_index;
    uint32_t sclk, mclk;                        /* 10 kHz */
    uint32_t ih_wptr;                           /* bytes */
    bool irq_level;
    struct gw_gcn_queue gfx;
    struct gw_gcn_queue hqd[2][4][8];
    struct gw_gcn_queue sdma[2];
    uint32_t pclk[6];                           /* 10 kHz, per CRTC */
    int64_t crtc_start[6];
    uint8_t lut[6][256 * 3];
    uint32_t lut_pos[6];
    bool ddc_scl, ddc_sda_in;
    uint32_t flip_pending;                      /* per pipe */
    QEMUTimer *vblank_timer;           /* ME1, ME2 (MEC 1, 2) x pipe x queue */
    bool tiled_warned;                          /* shader core: a tiled image seen (trace) */
    uint64_t index_base, zpass;                 /* draws: INDEX_BASE, the pixels that passed so far */
    uint32_t index_count, num_instances;
    uint64_t dispatch_base;                     /* PKT3 SET_BASE index 1: indirect arguments */
    uint32_t hqd_regs[2][4][8][0x40];           /* CP_MQD_BASE_ADDR.. per queue */
    int mode;
    uint32_t clear_ctx[0x400];                  /* CLEAR_STATE's context registers, as the preamble set them */
    bool clear_valid;
    uint32_t spare[256];                        /* room for more, so that saved machines still load */
    /* the state above from dev_id on, for snapshots (savevm) */
    uint64_t snap_self;
    uint32_t snap_nsmc, snap_npcie;
    bool trace_sh;                              /* every instruction of the shaders */
    uint32_t *snap_regs;
};

#define SNAP_FROM offsetof(GWGcnState, dev_id)
#define SNAP_SIZE (offsetof(GWGcnState, snap_self) - SNAP_FROM)
#define SNAP_REGS 8192                  /* indirect registers kept, address and value */

static void gw_gcn_write32(GWGcnState *s, uint32_t r, uint32_t v);
static const uint16_t gw_gcn_crtc_base[6];

/* ---- indirect spaces ----------------------------------------------------------- */

static uint32_t gw_gcn_hget(GHashTable *h, uint32_t a)
{
    return GPOINTER_TO_UINT(g_hash_table_lookup(h, GUINT_TO_POINTER(a)));
}

static void gw_gcn_hset(GHashTable *h, uint32_t a, uint32_t v)
{
    g_hash_table_insert(h, GUINT_TO_POINTER(a), GUINT_TO_POINTER(v));
}

static uint32_t gw_gcn_smc_read(GWGcnState *s, uint32_t a)
{
    if (s->trace) {                             /* a register polled over and over */
        static uint32_t last, cnt;

        cnt = a == last ? cnt + 1 : 0;
        last = a;
        if (cnt && !(cnt & (cnt - 1)) && cnt >= 1024) {
            fprintf(stderr, "gw-gcn: SMC poll %08x x%u = %08x\n", a, cnt,
                    a < SMC_RAM_SIZE - 3 ? ldl_be_p(&s->smc_ram[a]) : gw_gcn_hget(s->smc_regs, a));
        }
    }
    if (a < SMC_RAM_SIZE - 3) {
        return ldl_be_p(&s->smc_ram[a]);        /* the SMC is big-endian */
    }
    if (s->trace && !g_hash_table_contains(s->smc_regs, GUINT_TO_POINTER(a))) {
        fprintf(stderr, "gw-gcn: SMC read %08x\n", a);
        gw_gcn_hset(s->smc_regs, a, 0);
    }
    return gw_gcn_hget(s->smc_regs, a);
}

/* the SMC starts its firmware (smu7: non-protected mode) when the driver
 * lets it out of reset with its clock on: the firmware's interrupts come
 * on, the program counter leaves the boot ROM */
static void gw_gcn_smc_start(GWGcnState *s)
{
    uint32_t fl = ldl_be_p(&s->smc_ram[ixFIRMWARE_FLAGS]);

    stl_be_p(&s->smc_ram[ixFIRMWARE_FLAGS], fl | 1);
    gw_gcn_hset(s->smc_regs, ixRCU_UC_EVENTS, gw_gcn_hget(s->smc_regs, ixRCU_UC_EVENTS) | 0x10080);
    gw_gcn_hset(s->smc_regs, ixSMC_PC_C, SMC_FW_HEADER + 0x400);
    gw_gcn_hset(s->smc_regs, ixSMU_STATUS, 3);          /* SMU_DONE, SMU_PASS */
}

static void gw_gcn_smc_write(GWGcnState *s, uint32_t a, uint32_t v)
{
    if (a < SMC_RAM_SIZE - 3) {
        stl_be_p(&s->smc_ram[a], v);
        return;
    }
    if (a == ixSMC_SYSCON_RESET_CNTL && (gw_gcn_hget(s->smc_regs, a) & 1) && !(v & 1) &&
        !(gw_gcn_hget(s->smc_regs, ixSMC_SYSCON_CLOCK_CNTL_0) & 1)) {
        gw_gcn_smc_start(s);
    } else if (a == ixSMC_SYSCON_RESET_CNTL && (v & 1)) {
        gw_gcn_hset(s->smc_regs, ixSMC_PC_C, 0);        /* held in reset: the boot ROM */
    }
    gw_gcn_hset(s->smc_regs, a, v);
}

static uint32_t gw_gcn_smc_soft_reg(GWGcnState *s, uint32_t off)
{
    return ldl_be_p(&s->smc_ram[SMC_FW_HEADER + SMC_FW_HEADER_SOFT_REGS]) + off;
}

/* a message to the SMC's firmware: the argument in SMC_MSG_ARG_0, the
 * answer (and any result) back as the firmware gives them */
static void gw_gcn_smc_message(GWGcnState *s, uint32_t msg)
{
    uint32_t arg = s->regs[mmSMC_MSG_ARG_0];

    switch (msg & 0xffff) {
    case PPSMC_MSG_LoadUcodes: {                /* the engines' microcode: all loaded */
        uint32_t a = gw_gcn_smc_soft_reg(s, SMC_SOFT_UCODE_LOAD_STATUS);

        if (a < SMC_RAM_SIZE - 3) {
            stl_be_p(&s->smc_ram[a], ldl_be_p(&s->smc_ram[a]) | arg);
        }
        break;
    }
    default:
        if (s->trace) {
            fprintf(stderr, "gw-gcn: SMC message %03x (%08x)\n", msg, arg);
        }
        break;
    }
    s->regs[mmSMC_RESP_0] = PPSMC_Result_OK;
}

static uint32_t gw_gcn_pcie_read(GWGcnState *s, uint32_t a)
{
    if (s->trace && !g_hash_table_contains(s->pcie_regs, GUINT_TO_POINTER(a))) {
        fprintf(stderr, "gw-gcn: PCIE read %08x\n", a);
        gw_gcn_hset(s->pcie_regs, a, 0);
    }
    return gw_gcn_hget(s->pcie_regs, a);
}

/* ---- AtomBIOS command tables (MKGCN.PY: the parameter space in MBOX_DATA) --------- */

#define ATOM_CMD_ASIC_INIT      0
#define ATOM_CMD_COMPUTE_ENGINE_PLL 60          /* ComputeMemoryEnginePLL v1.7 */
#define ATOM_CMD_COMPUTE_MEMORY_CLOCK 70        /* ComputeMemoryClockParam v2.2 */
#define GCN_REFCLK              10000           /* the reference clock: 100 MHz (10 kHz) */
#define GCN_VCO_MIN             300000          /* the GPU PLL's VCO: 3 to 6 GHz */

static void gw_gcn_atom_cmd(GWGcnState *s, uint32_t cmd)
{
    uint32_t *mb = &s->regs[mmMBOX_DATA];

    switch (cmd) {
    case ATOM_CMD_ASIC_INIT:                    /* the engine and memory clocks; posted */
        s->sclk = mb[0] & 0xffffff;
        s->mclk = mb[1] & 0xffffff;
        s->regs[mmBIOS_SCRATCH_0 + 7] |= ATOM_S7_ASIC_INIT_COMPLETE;
        break;
    case 10:                                    /* SetEngineClock */
        s->sclk = mb[0] & 0xffffff;
        break;
    case 11:                                    /* SetMemoryClock */
        s->mclk = mb[0] & 0xffffff;
        break;
    case 12:                                    /* SetPixelClock */
        if (s->pclk_v6) {                       /* v1.6: 10 kHz units | CRTC << 24 */
            if ((mb[0] >> 24) < 6) {
                s->pclk[mb[0] >> 24] = mb[0] & 0xffffff;
            }
        } else if ((mb[2] & 0xff) < 6) {        /* v1.7: 100 Hz units, CRTC */
            s->pclk[mb[2] & 0xff] = (mb[0] & 0xffffff) / 100;
        }
        break;
    case 17:                                    /* AdjustDisplayPll v1.3: the clock as asked */
        mb[0] &= 0xffff;
        mb[1] = 0;
        break;
    case 34:                                    /* BlankCRTC: CRTC, blanking */
        if ((mb[0] & 0xff) < 6) {
            uint32_t *b = &s->regs[gw_gcn_crtc_base[mb[0] & 0xff] + 0x1d];   /* CRTC_BLANK_CONTROL */

            *b = ((mb[0] >> 8) & 0xff) ? (*b | 0x100) : (*b & ~0x100u);
        }
        break;
    case 35:                                    /* EnableCRTC: CRTC, enable */
        if ((mb[0] & 0xff) < 6) {
            uint32_t r = gw_gcn_crtc_base[mb[0] & 0xff] + 0x1c;               /* CRTC_CONTROL */

            gw_gcn_write32(s, r, ((mb[0] >> 8) & 0xff) ? (s->regs[r] | 1) : (s->regs[r] & ~1u));
        }
        break;
    case 49: {                                  /* SetCRTC_UsingDTDTiming: the CRTC's timing */
        uint32_t hs = mb[0] & 0xffff, hb = mb[0] >> 16, vs = mb[1] & 0xffff, vbt = mb[1] >> 16;
        uint32_t hso = mb[2] & 0xffff, vso = mb[3] & 0xffff, crtc = (mb[5] & 0xff);
        uint32_t ht = hs + hb, vt = vs + vbt, hbe = ht - (hs + hso), vbe = vt - (vs + vso);
        uint32_t *c;

        if (crtc >= 6 || !hs || !vs) {
            break;
        }
        c = &s->regs[gw_gcn_crtc_base[crtc]];
        c[0x00] = ht - 1;                       /* CRTC_H_TOTAL */
        c[0x01] = (hbe + hs) | hbe << 16;       /* CRTC_H_BLANK_START_END: blanking from sync start */
        c[0x07] = vt - 1;                       /* CRTC_V_TOTAL */
        c[0x0d] = (vbe + vs) | vbe << 16;       /* CRTC_V_BLANK_START_END */
        break;
    }
    case 4:                                     /* DIGxEncoderControl */
    case 6:                                     /* EnableCRTCMemReq */
    case 13:                                    /* EnableDispPowerGating */
    case 42:                                    /* SelectCRTC_Source */
    case 46:                                    /* SetDCEClock: the clock as asked */
    case 65:                                    /* EnableSpreadSpectrumOnPPLL */
    case 76:                                    /* UNIPHY transmitter control */
        break;
    case 63:                                    /* DynamicMemorySettings: timings for the clocks */
    case 67:                                    /* SetVoltage */
        break;
    case 69:                                    /* ReadEfuseValue: fuses all clear */
        mb[0] = 0;
        break;
    case 80:                                    /* GetVoltageInfo: none */
        mb[0] = mb[1] = 0;
        break;
    case ATOM_CMD_COMPUTE_MEMORY_CLOCK: {
        /* in: the memory clock (10 kHz); out: the memory PLL's post divider
         * (1, 2, 4 or 8: the VCO at 1.6 GHz or more) with the clock */
        uint32_t clk = mb[0] & 0xffffff, div = 1;

        while (div < 8 && clk && clk * div < 160000) {
            div <<= 1;
        }
        mb[0] = clk | div << 24;
        mb[1] = 0;
        break;
    }
    case ATOM_CMD_COMPUTE_ENGINE_PLL: {
        /* in: clock (10 kHz) | type << 24; out: the DFS post divider
         * (default clock), or the engine PLL's feedback word (SCLK) */
        uint32_t clk = mb[0] & 0xffffff, type = (mb[0] >> 24) & 0xf, pd = 0;
        uint64_t fcw;

        while (pd < 7 && ((uint64_t)clk << pd) < GCN_VCO_MIN) {
            pd++;
        }
        fcw = ((uint64_t)clk << pd << 16) / GCN_REFCLK;
        if (type == 0) {                        /* v1.6: the real clock and the post divider */
            uint32_t div = clk ? MAX(1, (GCN_VCO_MIN * 2 + clk / 2) / clk) : 1;

            mb[0] = ((GCN_VCO_MIN * 2) / div) | (div << 24);
            mb[1] = 0;
            mb[2] = (div & 0xff) << 8 | 1;      /* ref divider 1, post divider */
        } else {                                /* v1.7 */
            uint64_t pcc = ((uint64_t)(clk - clk / 10) << pd) / GCN_REFCLK;

            mb[1] = (uint32_t)(fcw & 0xffff) | (uint32_t)((fcw >> 16) & 0xffff) << 16;
            mb[2] = pd;                         /* post divider, VCO mode 0, range 0, no spread */
            mb[3] = 0;
            mb[4] = (uint32_t)(pcc & 0xffff) << 16;
            mb[5] = 0x100 << 16;
        }
        break;
    }
    default:
        if (s->trace) {
            fprintf(stderr, "gw-gcn: AtomBIOS command %u (%08x %08x %08x %08x)\n", cmd, mb[0], mb[1], mb[2], mb[3]);
        }
        break;
    }
}

/* ---- registers ----------------------------------------------------------------- */

static uint32_t gw_gcn_read32(GWGcnState *s, uint32_t r);

static void gw_gcn_sdma_doorbell(GWGcnState *s, uint32_t index, uint32_t v);

#define GCN_LEVEL(s) 8
#include "gw_gcn_cp.inc"
#include "gw_gcn_sdma.inc"
#include "gw_gcn_mm.inc"
#include "gw_gcn_dce.inc"
#include "gw_gcn_sh.inc"
#include "gw_gcn_gfx.inc"

static uint32_t gw_gcn_vram_rd32(GWGcnState *s, uint64_t a)
{
    if (a + 4 > s->vga.vram_size) {
        return 0;
    }
    return ldl_le_p(s->vga.vram_ptr + a);
}

static void gw_gcn_vram_wr32(GWGcnState *s, uint64_t a, uint32_t v)
{
    if (a + 4 > s->vga.vram_size) {
        return;
    }
    stl_le_p(s->vga.vram_ptr + a, v);
    memory_region_set_dirty(&s->vga.vram, a, 4);
}

static uint32_t gw_gcn_read32(GWGcnState *s, uint32_t r)
{
    if (s->trace && r != mmSMC_IND_DATA_11) {
        static uint32_t last, cnt;

        cnt = r == last ? cnt + 1 : 0;
        last = r;
        if (cnt && !(cnt & (cnt - 1)) && cnt >= 1024) {
            fprintf(stderr, "gw-gcn: poll %04x x%u = %08x\n", r, cnt, r < MMIO_SIZE / 4 ? s->regs[r] : 0);
        }
    }
    switch (r) {
    case mmMM_DATA: {
        uint64_t a = s->mm_index & 0x7fffffffffffffffULL;

        if (s->mm_index & 0x80000000u) {        /* the aperture: video memory */
            return gw_gcn_vram_rd32(s, (a & 0x7fffffffu) | ((s->mm_index >> 32) << 31));
        }
        return (a >> 2) < MMIO_SIZE / 4 && (a >> 2) != mmMM_DATA ? gw_gcn_read32(s, a >> 2) : 0;
    }
    case mmPCIE_DATA:
        return gw_gcn_pcie_read(s, s->regs[mmPCIE_INDEX]);
    case mmPCIE_DATA_2:
        return gw_gcn_pcie_read(s, s->regs[mmPCIE_INDEX_2]);
    case mmSMC_IND_DATA_11: {
        uint32_t v = gw_gcn_smc_read(s, s->regs[mmSMC_IND_INDEX_11]);

        if (s->regs[mmSMC_IND_ACCESS_CNTL] & SMC_AUTO_INCREMENT_11) {
            s->regs[mmSMC_IND_INDEX_11] += 4;
        }
        return v;
    }
    case mmSRBM_STATUS:
    case mmSRBM_STATUS2:
    case mmGRBM_STATUS:
        return 0;                               /* every engine idle */
    case mmCONFIG_MEMSIZE:
        return s->vga.vram_size_mb;
    case mmMC_SEQ_MISC0:
        return s->regs[r] | 0x80;               /* the memory trained */
    case mmGPU_HDP_FLUSH_DONE:
        return s->regs[mmGPU_HDP_FLUSH_REQ];
    case mmIH_RB_WPTR:
        return s->ih_wptr;
    case mmCP_RB0_WPTR:
        return s->gfx.wptr;
    }
    if (r >= HQD_FIRST && r < HQD_FIRST + HQD_COUNT) {
        int me, p, q;
        uint32_t *h = gw_gcn_hqd_sel(s, &me, &p, &q);

        return h ? h[r - HQD_FIRST] : 0;
    }
    {
        uint32_t dv;

        if (gw_gcn_dce_read(s, r, &dv)) {
            return dv;
        }
    }
    if (r >= MMIO_SIZE / 4) {
        return 0;
    }
    if (s->trace && !s->seen[r]) {
        fprintf(stderr, "gw-gcn: read %04x (%05x)\n", r, r * 4);
        s->seen[r] = 1;
    }
    return s->regs[r];
}

static void gw_gcn_write32(GWGcnState *s, uint32_t r, uint32_t v)
{
    if (s->trace && ((r >= 0x1a00 && r < 0x2600) || (r >= 0x4800 && r < 0x4900))) {
        fprintf(stderr, "gw-gcn: dce write %04x <- %08x\n", r, v);
    }
    switch (r) {
    case mmMM_INDEX:
        s->mm_index = (s->mm_index & ~0xffffffffULL) | v;
        return;
    case mmMM_INDEX_HI:
        s->mm_index = (s->mm_index & 0xffffffffULL) | ((uint64_t)v << 32);
        return;
    case mmMM_DATA: {
        uint64_t a = s->mm_index & 0x7fffffffffffffffULL;

        if (s->mm_index & 0x80000000u) {
            gw_gcn_vram_wr32(s, (a & 0x7fffffffu) | ((s->mm_index >> 32) << 31), v);
        } else if ((a >> 2) < MMIO_SIZE / 4 && (a >> 2) != mmMM_DATA) {
            gw_gcn_write32(s, a >> 2, v);
        }
        return;
    }
    case mmPCIE_DATA:
        gw_gcn_hset(s->pcie_regs, s->regs[mmPCIE_INDEX], v);
        return;
    case mmPCIE_DATA_2:
        gw_gcn_hset(s->pcie_regs, s->regs[mmPCIE_INDEX_2], v);
        return;
    case mmSMC_IND_DATA_11:
        gw_gcn_smc_write(s, s->regs[mmSMC_IND_INDEX_11], v);
        if (s->regs[mmSMC_IND_ACCESS_CNTL] & SMC_AUTO_INCREMENT_11) {
            s->regs[mmSMC_IND_INDEX_11] += 4;
        }
        return;
    case mmSMC_MESSAGE_0:
        s->regs[r] = v;
        gw_gcn_smc_message(s, v);
        return;
    case mmMBOX_CMD:
        gw_gcn_atom_cmd(s, v);
        return;
    case mmVM_INVALIDATE_REQUEST:
        s->regs[r] = v;
        s->regs[mmVM_INVALIDATE_RESPONSE] = v;  /* the TLBs flushed at once */
        return;
    case mmIH_RB_RPTR:
        s->regs[r] = v;
        gw_gcn_update_irq(s);
        return;
    case mmIH_RB_WPTR:
        s->ih_wptr = v;
        return;
    case mmIH_RB_CNTL:
        s->regs[r] = v;
        gw_gcn_update_irq(s);
        return;
    case mmCP_RB0_CNTL:
        s->regs[r] = v;
        if (v & 0x80000000u) {                  /* RB_RPTR_WR_ENA: the pointers restart */
            s->gfx.rptr = s->gfx.wptr = 0;
            s->regs[mmCP_RB0_RPTR] = 0;
        }
        gw_gcn_gfx_ring_setup(s);
        return;
    case mmCP_RB0_BASE:
    case mmCP_RB0_BASE_HI:
    case mmCP_RB0_RPTR_ADDR:
    case mmCP_RB0_RPTR_ADDR_HI:
    case mmCP_RB_DOORBELL_CONTROL:
        s->regs[r] = v;
        gw_gcn_gfx_ring_setup(s);
        return;
    case mmCP_ME_CNTL:
        s->regs[r] = v;
        gw_gcn_gfx_ring_setup(s);
        gw_gcn_queue_kick(s, &s->gfx);
        return;
    case mmCP_RB0_WPTR:
        s->gfx.wptr = v;
        gw_gcn_queue_kick(s, &s->gfx);
        return;
    }
    if (gw_gcn_sdma_write(s, r, v) || gw_gcn_mm_write(s, r, v) || gw_gcn_dce_write(s, r, v)) {
        return;
    }
    if (r >= HQD_FIRST && r < HQD_FIRST + HQD_COUNT) {
        int me, p, q;
        uint32_t *h = gw_gcn_hqd_sel(s, &me, &p, &q);

        if (!h) {
            return;
        }
        h[r - HQD_FIRST] = v;
        if (r == mmCP_HQD_DEQUEUE_REQUEST && v) {
            h[mmCP_HQD_ACTIVE - HQD_FIRST] = 0;
            h[r - HQD_FIRST] = 0;
            s->hqd[me - 1][p][q].active = false;
        } else if (r == mmCP_HQD_ACTIVE || r == mmCP_HQD_PQ_DOORBELL_CONTROL) {
            gw_gcn_hqd_setup(s, me, p, q);
        } else if (r == mmCP_HQD_PQ_WPTR) {
            s->hqd[me - 1][p][q].wptr = v;
            gw_gcn_queue_kick(s, &s->hqd[me - 1][p][q]);
        }
        return;
    }
    if (r >= MMIO_SIZE / 4) {
        return;
    }
    s->regs[r] = v;
    s->seen[r] = 1;
}

static uint64_t gw_gcn_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    GWGcnState *s = opaque;
    uint32_t v = gw_gcn_read32(s, addr >> 2);

    if (s->trace && (addr >> 2) == 0xc040) {
        static uint32_t lastv = 1;
        static int n;

        if (v != lastv || ++n % 20000 == 0) {
            fprintf(stderr, "gw-gcn: SCRATCH0 read %08x (n %d)\n", v, n);
            lastv = v;
        }
    }
    return size == 4 ? v : extract32(v, (addr & 3) * 8, size * 8);
}

static void gw_gcn_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    GWGcnState *s = opaque;

    if (size != 4) {
        uint32_t v = gw_gcn_read32(s, addr >> 2);

        val = deposit32(v, (addr & 3) * 8, size * 8, val);
    }
    gw_gcn_write32(s, addr >> 2, val);
}

static const MemoryRegionOps gw_gcn_mmio_ops = {
    .read = gw_gcn_mmio_read,
    .write = gw_gcn_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* the I/O BAR: MM_INDEX/MM_DATA at 0 and 4 */
static uint64_t gw_gcn_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_gcn_mmio_read(opaque, addr & 0xfc, 4) >> ((addr & 3) * 8);
}

static void gw_gcn_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    if (size == 4) {
        gw_gcn_mmio_write(opaque, addr & 0xfc, val, 4);
    }
}

static const MemoryRegionOps gw_gcn_io_ops = {
    .read = gw_gcn_io_read,
    .write = gw_gcn_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* the doorbells: queue write pointers (bring-up: kept) */
static uint64_t gw_gcn_db_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void gw_gcn_db_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_gcn_doorbell(opaque, addr >> 2, val);
}

static const MemoryRegionOps gw_gcn_db_ops = {
    .read = gw_gcn_db_read,
    .write = gw_gcn_db_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- display (bring-up: the VGA core) --------------------------------------------- */

static bool gw_gcn_gfx_update(void *opaque)
{
    GWGcnState *s = opaque;
    int c = gw_gcn_scanout_pipe(s);

    if (c >= 0) {                               /* the display engine's surface */
        gw_gcn_update_dce(s, c);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_gcn_invalidate(void *opaque)
{
    GWGcnState *s = opaque;

    s->vga.hw_ops->invalidate(&s->vga);
}

static void gw_gcn_text_update(void *opaque, uint32_t *chardata)
{
    GWGcnState *s = opaque;

    if (gw_gcn_scanout_pipe(s) < 0 && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

static const GraphicHwOps gw_gcn_gfx_ops = {
    .invalidate = gw_gcn_invalidate,
    .gfx_update = gw_gcn_gfx_update,
    .text_update = gw_gcn_text_update,
};

/* ---- device --------------------------------------------------------------------- */

static const struct {
    const char *name;
    uint16_t dev_id;
    uint8_t rev_id;
    uint16_t subsys;
    bool pclk_v6;                               /* DCE 10: SetPixelClock v1.6 (MKGCN.PY) */
    const char *rom;                            /* test/qemu/MKVGA.PY */
} gw_gcn_models[] = {
    { "rx460", 0x67ef, 0xcf, 0x0b04, false, "vgabios-gwgcn67ef.bin" },        /* Radeon RX 460 (Polaris 11) */
    { "rx480", 0x67df, 0xc7, 0x0b37, false, "vgabios-gwgcn67df.bin" },        /* Radeon RX 480 (Polaris 10) */
    { "rx550", 0x699f, 0xc7, 0x0b04, false, "vgabios-gwgcn699f.bin" },        /* Radeon RX 550 (Polaris 12) */
    { "r9-285", 0x6939, 0xf1, 0x0b2b, true, "vgabios-gwgcn6939.bin" },       /* Radeon R9 285 (Tonga) */
    { "fury-x", 0x7300, 0xc8, 0x0b36, true, "vgabios-gwgcn7300.bin" },       /* Radeon R9 Fury X (Fiji) */
};

static void gw_gcn_realize(PCIDevice *dev, Error **errp)
{
    GWGcnState *s = GW_GCN(dev);
    VGACommonState *vga = &s->vga;
    I2CBus *bus;
    size_t m;

    for (m = 0; m < ARRAY_SIZE(gw_gcn_models); m++) {
        if (!s->model || !strcmp(s->model, gw_gcn_models[m].name)) {
            break;
        }
    }
    if (m == ARRAY_SIZE(gw_gcn_models)) {
        error_setg(errp, "gw-gcn: unknown model '%s' (rx460, rx480, rx550, r9-285, fury-x)", s->model);
        return;
    }
    s->dev_id = gw_gcn_models[m].dev_id;
    s->pclk_v6 = gw_gcn_models[m].pclk_v6;
    s->rev_id = gw_gcn_models[m].rev_id;
    pci_set_word(dev->config + PCI_DEVICE_ID, s->dev_id);
    pci_set_byte(dev->config + PCI_REVISION_ID, s->rev_id);
    pci_set_word(dev->config + PCI_SUBSYSTEM_VENDOR_ID, 0x1002);
    pci_set_word(dev->config + PCI_SUBSYSTEM_ID, gw_gcn_models[m].subsys);
    if (!dev->romfile || !strcmp(dev->romfile, gw_gcn_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_gcn_models[m].rom);
    }
    if (vga->vram_size_mb < 256 || vga->vram_size_mb > 1024 || (vga->vram_size_mb & (vga->vram_size_mb - 1))) {
        error_setg(errp, "gw-gcn: vgamem_mb must be 256, 512 or 1024");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_gcn_gfx_ops, s);

    bus = i2c_init_bus(DEVICE(s), "gw-gcn.ddc");
    bitbang_i2c_init(&s->bbi2c, bus);
    i2c_slave_set_address(I2C_SLAVE(&s->i2cddc), 0x50);
    qdev_realize(DEVICE(&s->i2cddc), BUS(bus), &error_abort);

    s->vblank_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, gw_gcn_vblank, s);
    s->smc_regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->pcie_regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->snap_regs = g_new0(uint32_t, SNAP_REGS * 2);

    /* BAR0/1: video memory (64-bit, prefetchable), BAR2/3: the doorbells,
     * BAR4: 256 bytes of I/O, BAR5: 256 KB of registers */
    memory_region_init(&s->vram_bar, OBJECT(dev), "gw-gcn.vram", vga->vram_size);
    memory_region_add_subregion(&s->vram_bar, 0, &vga->vram);
    memory_region_init_io(&s->doorbell, OBJECT(dev), &gw_gcn_db_ops, s, "gw-gcn.doorbell", DOORBELL_SIZE);
    memory_region_init_io(&s->io, OBJECT(dev), &gw_gcn_io_ops, s, "gw-gcn.io", 0x100);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_gcn_mmio_ops, s, "gw-gcn.mmio", MMIO_SIZE);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH | PCI_BASE_ADDRESS_MEM_TYPE_64, &s->vram_bar);
    pci_register_bar(dev, 2, PCI_BASE_ADDRESS_MEM_PREFETCH | PCI_BASE_ADDRESS_MEM_TYPE_64, &s->doorbell);
    pci_register_bar(dev, 4, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    pci_register_bar(dev, 5, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;
    if (msi_nonbroken && msi_init(dev, 0x50, 1, true, false, errp) < 0) {
        return;                 /* (a machine without MSI: INTx only) */
    }
    if (pci_bus_is_express(pci_get_bus(dev))) {
        if (pcie_endpoint_cap_init(dev, 0x80) < 0) {
            error_setg(errp, "gw-gcn: PCI Express capability");
            return;
        }
    } else {
        dev->cap_present &= ~QEMU_PCI_CAP_EXPRESS;
    }
}

/* the chip's own state back to what it is after power-on and the video
 * BIOS (a reset through PCI configuration space keeps the VGA core and the
 * BARs: amdgpu's PCI CONFIG reset before it posts the chip again) */
static void gw_gcn_chip_reset(GWGcnState *s)
{
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->seen, 0, sizeof(s->seen));
    memset(s->smc_ram, 0, sizeof(s->smc_ram));
    g_hash_table_remove_all(s->smc_regs);
    g_hash_table_remove_all(s->pcie_regs);
    s->mm_index = 0;
    s->ih_wptr = 0;
    s->irq_level = false;
    memset(&s->gfx, 0, sizeof(s->gfx));
    memset(s->hqd, 0, sizeof(s->hqd));
    memset(s->hqd_regs, 0, sizeof(s->hqd_regs));
    memset(s->sdma, 0, sizeof(s->sdma));
    s->sdma[0].doorbell = s->sdma[1].doorbell = -1;
    memset(s->pclk, 0, sizeof(s->pclk));
    memset(s->lut_pos, 0, sizeof(s->lut_pos));
    for (int i = 0; i < 6; i++) {
        for (int j = 0; j < 256; j++) {
            s->lut[i][j * 3] = s->lut[i][j * 3 + 1] = s->lut[i][j * 3 + 2] = j;
        }
    }
    s->ddc_scl = s->ddc_sda_in = true;
    s->flip_pending = 0;
    timer_mod(s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + NANOSECONDS_PER_SECOND / 60);
    s->regs[0x3412] = s->regs[0x3612] = 1;     /* SDMA0/1_F32_CNTL: halted */
    s->gfx.doorbell = -1;
    s->regs[0x21b6] = 0x15000000;              /* CP_ME_CNTL: ME, PFP, CE halted */
    /* what the video BIOS leaves: video memory at F4_0000_0000h in the
     * chip's space, as on the boards (16 MB units: top << 16 | base), clear
     * of every bus address the interrupt ring and the GART pages use */
    s->regs[mmMC_VM_FB_LOCATION] = ((0xf400 + ((s->vga.vram_size - 1) >> 24)) << 16) | 0xf400;
    s->regs[mmBIF_FB_EN] = 3;
    s->regs[mmMC_SEQ_MISC0] = 0x50000080;      /* GDDR5, training done */
    s->regs[mmBIOS_SCRATCH_0 + 7] = ATOM_S7_ASIC_INIT_COMPLETE;
    /* the SMC: booted (its ROM), clock off, waiting for its firmware;
     * not protected mode */
    s->regs[mmSMC_RESP_0] = PPSMC_Result_OK;
    gw_gcn_hset(s->smc_regs, ixRCU_UC_EVENTS, 0x80);
    gw_gcn_hset(s->smc_regs, ixSMC_SYSCON_CLOCK_CNTL_0, 1);
    gw_gcn_hset(s->smc_regs, ixSMC_SYSCON_RESET_CNTL, 1);
    gw_gcn_hset(s->smc_regs, ixSMU_FIRMWARE, 0);
}

static void gw_gcn_reset(DeviceState *d)
{
    GWGcnState *s = GW_GCN(d);

    vga_common_reset(&s->vga);
    gw_gcn_chip_reset(s);
}

/* config dword 0x7c: writing the reset key resets the chip, every queue,
 * ring pointer and engine with it (as amdgpu_device_pci_config_reset) */
#define GW_GCN_RESET_KEY 0x39d5e86b

static void gw_gcn_config_write(PCIDevice *dev, uint32_t addr, uint32_t val, int len)
{
    GWGcnState *s = GW_GCN(dev);

    pci_default_write_config(dev, addr, val, len);
    if (addr == 0x7c && len == 4 && val == GW_GCN_RESET_KEY) {
        if (s->trace) {
            fprintf(stderr, "gw-gcn: chip reset (PCI config)\n");
        }
        gw_gcn_chip_reset(s);
        pci_set_irq(dev, 0);
    }
}

static void gw_gcn_exit(PCIDevice *dev)
{
    GWGcnState *s = GW_GCN(dev);

    qemu_graphic_console_close(s->vga.con);
    timer_free(s->vblank_timer);
    g_hash_table_destroy(s->smc_regs);
    g_hash_table_destroy(s->pcie_regs);
}

static void gw_gcn_init(Object *o)
{
    GWGcnState *s = GW_GCN(o);

    object_initialize_child(o, "edid", &s->i2cddc, TYPE_I2CDDC);
    PCI_DEVICE(o)->cap_present |= QEMU_PCI_CAP_EXPRESS;
}

static const Property gw_gcn_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWGcnState, vga.vram_size_mb, 256),
    DEFINE_PROP_STRING("model", GWGcnState, model),
    DEFINE_PROP_BOOL("trace", GWGcnState, trace, false),
    DEFINE_PROP_BOOL("trace-shaders", GWGcnState, trace_sh, false),
};

/*
 * Snapshots: the plain state as it is in memory, the two tables of indirect
 * registers as a list. Pointers in it are put right after loading. For test
 * machines of the same build only.
 */
struct gw_gcn_keep {
    GHashTable *smc, *pcie;
    QEMUTimer *vblank;
};

static struct gw_gcn_keep gw_gcn_kept;

static int gw_gcn_pre_load(void *opaque)
{
    GWGcnState *s = opaque;

    gw_gcn_kept.smc = s->smc_regs;
    gw_gcn_kept.pcie = s->pcie_regs;
    gw_gcn_kept.vblank = s->vblank_timer;
    return 0;
}

static uint32_t gw_gcn_snap_table(GHashTable *h, uint32_t *to, uint32_t at)
{
    GHashTableIter i;
    gpointer k, v;

    g_hash_table_iter_init(&i, h);
    while (g_hash_table_iter_next(&i, &k, &v) && at < SNAP_REGS) {
        to[at * 2] = GPOINTER_TO_UINT(k);
        to[at * 2 + 1] = GPOINTER_TO_UINT(v);
        at++;
    }
    return at;
}

static int gw_gcn_pre_save(void *opaque)
{
    GWGcnState *s = opaque;

    s->snap_self = (uintptr_t)s;
    s->snap_nsmc = gw_gcn_snap_table(s->smc_regs, s->snap_regs, 0);
    s->snap_npcie = gw_gcn_snap_table(s->pcie_regs, s->snap_regs, s->snap_nsmc) - s->snap_nsmc;
    return 0;
}

static void gw_gcn_snap_queue(GWGcnState *s, struct gw_gcn_queue *q)
{
    if (q->rptr_store) {
        q->rptr_store = (uint32_t *)((uintptr_t)q->rptr_store - (uintptr_t)s->snap_self + (uintptr_t)s);
    }
}

static int gw_gcn_post_load(void *opaque, int version)
{
    GWGcnState *s = opaque;
    uint32_t i;

    s->smc_regs = gw_gcn_kept.smc;
    s->pcie_regs = gw_gcn_kept.pcie;
    s->vblank_timer = gw_gcn_kept.vblank;
    g_hash_table_remove_all(s->smc_regs);
    g_hash_table_remove_all(s->pcie_regs);
    for (i = 0; i < s->snap_nsmc + s->snap_npcie && i < SNAP_REGS; i++) {
        gw_gcn_hset(i < s->snap_nsmc ? s->smc_regs : s->pcie_regs, s->snap_regs[i * 2], s->snap_regs[i * 2 + 1]);
    }
    gw_gcn_snap_queue(s, &s->gfx);
    for (i = 0; i < 64; i++) {
        gw_gcn_snap_queue(s, &s->hqd[i / 32][i / 8 % 4][i % 8]);
    }
    gw_gcn_snap_queue(s, &s->sdma[0]);
    gw_gcn_snap_queue(s, &s->sdma[1]);
    timer_mod(s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
    return 0;
}

static const VMStateDescription gw_gcn_vmstate = {
    .name = "gw-gcn",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = gw_gcn_pre_load,
    .post_load = gw_gcn_post_load,
    .pre_save = gw_gcn_pre_save,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(parent_obj, GWGcnState),
        VMSTATE_STRUCT(vga, GWGcnState, 0, vmstate_vga_common, VGACommonState),
        VMSTATE_UINT64(snap_self, GWGcnState),
        VMSTATE_UINT32(snap_nsmc, GWGcnState),
        VMSTATE_UINT32(snap_npcie, GWGcnState),
        VMSTATE_BUFFER_UNSAFE_INFO_TEST(dev_id, GWGcnState, NULL, 0, vmstate_info_buffer, SNAP_SIZE),
        VMSTATE_BUFFER_POINTER_UNSAFE(snap_regs, GWGcnState, 0, SNAP_REGS * 8),
        VMSTATE_END_OF_LIST()
    },
};

static void gw_gcn_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_gcn_reset);
    dc->vmsd = &gw_gcn_vmstate;
    k->config_write = gw_gcn_config_write;
    device_class_set_props(dc, gw_gcn_properties);
    dc->hotpluggable = false;
    dc->desc = "AMD Radeon GCN (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x1002;
    k->device_id = 0x67ef;
    k->revision = 0xcf;
    k->romfile = "vgabios-gwgcn67ef.bin";
    k->realize = gw_gcn_realize;
    k->exit = gw_gcn_exit;
}

static const TypeInfo gw_gcn_info = {
    .name = TYPE_GW_GCN,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWGcnState),
    .instance_init = gw_gcn_init,
    .class_init = gw_gcn_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { INTERFACE_PCIE_DEVICE },
        { },
    },
};

static void gw_gcn_register_types(void)
{
    type_register_static(&gw_gcn_info);
}

type_init(gw_gcn_register_types)
