/*
 * QEMU ATI Radeon R500 (AVIVO) emulation for GPUWIN: RV515 (Radeon X1300
 * class), the display side as Linux radeon drives it through the
 * AtomBIOS.
 *
 * The video BIOS (test/qemu/MKVGA.PY with MKATOM.PY) carries GPUWIN's own
 * AtomBIOS: data tables for the one output (a CRT on DAC A with DDC on the
 * AVIVO DDC1 pins) and command tables that hand their parameters to this
 * model through an AtomBIOS mailbox (MBOX_DATA FE00h, MBOX_CMD FE20h). The
 * model carries each command out as the chip and AMD's tables do:
 * SetCRTC_Timing and SetCRTC_UsingDTDTiming program the CRTC timing
 * registers (D1CRTC_H_TOTAL..V_SYNC_A), SetPixelClock sets the pixel PLL,
 * EnableCRTC, BlankCRTC, EnableCRTCMemReq, SelectCRTC_Source, the DAC
 * encoder and output controls switch things on, GetEngineClock and
 * GetMemoryClock answer, DAC_LoadDetection reports a colour CRT in the BIOS
 * scratch register.
 *
 * The rest is the chip's own interface: the two CRTCs' graphics surfaces
 * (D1GRPH_*, the surface address in the memory controller's space, the
 * pitch in pixels, 8/16/32 bpp), the viewport, the 64x64 ARGB cursor
 * (D1CUR_*), the 256-entry 10-bit LUTs (DC_LUT_*), the vblank interrupt
 * (DxMODE_INT_MASK, DISP_INTERRUPT_STATUS, DxMODE_VBLANK_STATUS), frame
 * counters and the scanout position, the memory controller's indirect
 * registers (MC_IND_INDEX/DATA: MC_FB_LOCATION, an idle MC_STATUS), the
 * PCIE indirect registers (GART), the PLL indirect registers, the DDC1 GPIO
 * pins (the monitor's EDID), the VGA core until the driver turns its
 * render off (VGA_RENDER_CONTROL, D1VGA_CONTROL). The 3D engine, the
 * command processor and the second DAC are not modelled (registers keep
 * what is written).
 *
 * model=hd2400 is an RV610 (Radeon HD 2400 PRO, R600 family, DCE 2),
 * model=hd3450 an RV620 (Radeon HD 3450, DCE 3), model=hd4350 an RV710
 * (Radeon HD 4350, R700, DCE 3.2: its memory controller registers moved): the
 * same AVIVO display, with the R600 memory controller (MC_VM_FB_LOCATION
 * in 16 MB units, CONFIG_MEMSIZE at 5428h, RAMCFG, CHMAP), the BIOS scratch
 * registers at 1724h, idle GRBM/SRBM status, the VM TLB flush handshake
 * (VM_CONTEXT0_REQUEST_RESPONSE), and:
 *   - the GART (VM context 0: a flat table of 64-bit entries in video
 *     memory, VM_CONTEXT0_PAGE_TABLE_BASE/START/END_ADDR);
 *   - the command processor's micro engine as its microcode behaves: the
 *     ring (CP_RB_*, the read pointer written back), PM4 type 0, 2 and 3
 *     packets - registers (SET_CONFIG_REG, PACKET0), indirect buffers,
 *     MEM_WRITE, EVENT_WRITE_EOP (fences and their interrupt), CP_DMA
 *     (radeon's buffer moves), MEM_SEMAPHORE; the scratch registers'
 *     write-back. The 3D engine's state is accepted and not drawn;
 *   - the interrupt handler ring (IH_RB_*): vblank (source 1 and 5), the
 *     CP ring interrupt (176) and end of pipe (181), the write pointer
 *     written back, INTx while entries are pending;
 *   - the asynchronous DMA engine's ring (DMA_RB_*: writes, copies,
 *     constant fills, indirect buffers, fences, the trap interrupt 224);
 *   - UVD as far as radeon starts it: the video PLL's handshake, the VCPU
 *     running, its ring of register writes with the fence command
 *     (GPCOM_VCPU_CMD 0: a value to memory - DATA1 on UVD 1.0, the
 *     context id on UVD 2.2 -, 2: the trap interrupt, 124).
 *     Decode messages in indirect buffers are not acted on.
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
#include "hw/core/qdev-properties.h"
#include "hw/i2c/bitbang_i2c.h"
#include "hw/display/i2c-ddc.h"
#include "qom/object.h"
#include "migration/vmstate.h"
#include "ui/console.h"
#include "vga_int.h"
#include "vga_regs.h"

#define TYPE_GW_AVIVO "gw-avivo"
OBJECT_DECLARE_SIMPLE_TYPE(GWAvivoState, GW_AVIVO)

#define R_MM_INDEX              0x0000
#define R_MM_DATA               0x0004
#define R_CLOCK_CNTL_INDEX      0x0008
#define R_CLOCK_CNTL_DATA       0x000c
#define R_BIOS_0_SCRATCH        0x0010
#define R_PCIE_INDEX            0x0030
#define R_PCIE_DATA             0x0034
#define R_GEN_INT_CNTL          0x0040
#define R_GEN_INT_STATUS        0x0044
#define R_MC_IND_INDEX          0x0070
#define R_MC_IND_DATA           0x0074
#define R_CONFIG_MEMSIZE        0x00f8
#define R_CONFIG_APER_SIZE      0x0108
#define R_VGA_RENDER_CONTROL    0x0300
#define R_D1VGA_CONTROL         0x0330
#define R_D2VGA_CONTROL         0x0338
#define R_RBBM_STATUS           0x0e40
#define R_CRTC(c)               (0x6000 + (c) * 0x800)  /* the D1 and D2 blocks */
#define CRTC_H_TOTAL            0x00
#define CRTC_H_BLANK            0x04
#define CRTC_H_SYNC_A           0x08
#define CRTC_H_SYNC_A_CNTL      0x0c
#define CRTC_V_TOTAL            0x20
#define CRTC_V_BLANK            0x24
#define CRTC_V_SYNC_A           0x28
#define CRTC_V_SYNC_A_CNTL      0x2c
#define CRTC_CONTROL            0x80
#define CRTC_BLANK_CONTROL      0x84
#define CRTC_STATUS             0x9c
#define CRTC_STATUS_POSITION    0xa0
#define CRTC_FRAME_COUNT        0xa4
#define GRPH_ENABLE             0x100
#define GRPH_CONTROL            0x104
#define GRPH_PRIMARY            0x110
#define GRPH_PITCH              0x120
#define GRPH_OFFSET_X           0x124
#define GRPH_OFFSET_Y           0x128
#define GRPH_X_START            0x12c
#define GRPH_Y_START            0x130
#define GRPH_X_END              0x134
#define GRPH_Y_END              0x138
#define GRPH_UPDATE             0x144
#define CUR_CONTROL             0x400
#define CUR_SURFACE             0x408
#define CUR_SIZE                0x410
#define CUR_POSITION            0x414
#define CUR_HOT_SPOT            0x418
#define MODE_VBLANK_STATUS      0x534
#define MODE_VIEWPORT_START     0x580
#define MODE_VIEWPORT_SIZE      0x584
#define R_DXMODE_INT_MASK       0x6540
#define R_DC_LUT_RW_SELECT      0x6480
#define R_DC_LUT_RW_MODE        0x6484
#define R_DC_LUT_RW_INDEX       0x6488
#define R_DC_LUT_SEQ_COLOR      0x648c
#define R_DC_LUT_30_COLOR       0x6494
#define R_DC_GPIO_DDC1_MASK     0x7e40
#define R_DC_GPIO_DDC1_A        0x7e44
#define R_DC_GPIO_DDC1_EN       0x7e48
#define R_DC_GPIO_DDC1_Y        0x7e4c
#define R_DDC2                  0x10    /* DC_GPIO_DDC2_x: 7E50h.. */
#define R_DISP_INT_STATUS       0x7edc
/* R600 */
#define R_R600_CHMAP            0x2004
#define R_R600_MC_FB_LOCATION   0x2180
#define R_R700_MC_FB_LOCATION   0x2024
#define R_R600_RAMCFG           0x2408
#define R_R600_VM_REQ_RESP      0x1470
#define R_R600_BIOS_0_SCRATCH   0x1724
#define R_R600_SRBM_STATUS      0x0e50
#define R_R600_CONFIG_MEMSIZE   0x5428
#define R_R600_GRBM_STATUS      0x8010
#define R_R600_GRBM_STATUS2     0x8014
#define R_R600_CP_STAT          0x8680
#define R_R600_DMA_STATUS       0xd034
#define R_R600_VM_PT_BASE       0x1574
#define R_R600_VM_PT_START      0x1594
#define R_R600_VM_PT_END        0x15b4
#define R_R700_VM_PT_BASE       0x153c
#define R_R700_VM_PT_START      0x155c
#define R_R700_VM_PT_END        0x157c
#define R_DMA_RB_CNTL           0xd000
#define R_DMA_RB_BASE           0xd004
#define R_DMA_RB_RPTR           0xd008
#define R_DMA_RB_WPTR           0xd00c
#define R_DMA_RB_RPTR_ADDR_HI   0xd01c
#define R_DMA_RB_RPTR_ADDR_LO   0xd020
#define R_R600_IH_RB_CNTL       0x3e00
#define R_R600_IH_RB_BASE       0x3e04
#define R_R600_IH_RB_RPTR       0x3e08
#define R_R600_IH_RB_WPTR       0x3e0c
#define R_R600_IH_WPTR_ADDR_HI  0x3e10
#define R_R600_IH_WPTR_ADDR_LO  0x3e14
#define R_R600_IH_CNTL          0x3e18
#define R_R600_GRBM_SOFT_RESET  0x8020
#define R_R600_SCRATCH_REG0     0x8500
#define R_R600_SCRATCH_UMSK     0x8540
#define R_R600_SCRATCH_ADDR     0x8544
#define R_R600_CP_ME_CNTL       0x86d8
#define R_R600_CP_RB_RPTR       0x8700
#define R_R600_CP_RB_BASE       0xc100
#define R_R600_CP_RB_CNTL       0xc104
#define R_R600_CP_RB_RPTR_WR    0xc108
#define R_R600_CP_RB_RPTR_ADDR  0xc10c
#define R_R600_CP_RB_RPTR_ADDR_HI 0xc110
#define R_R600_CP_RB_WPTR       0xc114
#define R_R600_CP_INT_CNTL      0xc124
#define R_R600_CP_INT_STATUS    0xc128
#define R_R600_CG_UPLL_FUNC_CNTL 0x07e0
#define R_R700_CG_UPLL_FUNC_CNTL 0x0718
#define R_UVD_GPCOM_VCPU_CMD    0xef0c
#define R_UVD_GPCOM_VCPU_DATA0  0xef10
#define R_UVD_LMI_EXT40_ADDR    0xf498
#define R_UVD_RBC_RB_BASE       0xf68c
#define R_UVD_RBC_RB_RPTR       0xf690
#define R_UVD_RBC_RB_WPTR       0xf694
#define R_UVD_STATUS            0xf6bc
#define R_UVD_RBC_RB_CNTL       0xf6a4
#define R_UVD_CONTEXT_ID        0xf6f4
/* Cayman and Southern Islands */
#define R_NI_CP_RB1_RPTR        0x86fc
#define R_NI_CP_RB2_RPTR        0x86f8
#define R_NI_CP_RB1_BASE        0xc180
#define R_NI_CP_RB1_CNTL        0xc184
#define R_NI_CP_RB1_RPTR_ADDR   0xc188
#define R_NI_CP_RB1_WPTR        0xc190
#define R_NI_CP_RB2_BASE        0xc194
#define R_NI_CP_RB2_CNTL        0xc198
#define R_NI_CP_RB2_RPTR_ADDR   0xc19c
#define R_NI_CP_RB2_WPTR        0xc1a4
#define R_NI_CP_INT_CNTL_RING0  0xc1a8
#define R_NI_CP_INT_STATUS_RING0 0xc1b4
#define R_NI_VM_CONTEXT1_CNTL   0x1414
#define R_SI_VM_CONTEXT8_PT     0x1438
#define R_NI_MC_SEQ_SUP_CNTL    0x28c8
#define R_SI_MC_SEQ_TRAIN       0x28e8
#define R_EG_CG_UPLL_FUNC_CNTL  0x0718
#define R_SI_CG_UPLL_FUNC_CNTL  0x0634
#define R_FUS_RAMCFG            0x2768
#define R_FUS_CG_DCLK_STATUS    0x0614
#define R_FUS_CG_VCLK_STATUS    0x061c
#define R_DMA1                  0x0800  /* the second DMA engine's registers */
#define R_RS780_MC_INDEX        0x28f8
#define R_RS780_MC_DATA         0x28fc
#define R_VCE_RB_RPTR2          0x20178
#define R_VCE_RB_WPTR2          0x2017c
#define R_VCE_RB_RPTR           0x2018c
#define R_VCE_RB_WPTR           0x20190
#define R_VCE_STATUS            0x20004
#define R_VCE_FW_REG_STATUS     0x20e10
#define R_MBOX_DATA             0xfe00
#define R_MBOX_CMD              0xfe20

#define MC_FB_LOCATION          0x01
#define MC_STATUS               0x08

/* AtomBIOS command table indices (ATOM_MASTER_LIST_OF_COMMAND_TABLES) */
enum {
    AT_ENABLE_MEMREQ = 6, AT_SET_ENGINE_CLOCK = 10, AT_SET_MEMORY_CLOCK = 11,
    AT_SET_PIXEL_CLOCK = 12, AT_DAC_LOAD_DETECTION = 21, AT_DAC1_ENCODER = 24,
    AT_BLANK_CRTC = 34, AT_ENABLE_CRTC = 35, AT_SET_CRTC_TIMING = 39, AT_SELECT_CRTC_SOURCE = 42,
    AT_COMPUTE_PLL = 60,
    AT_GET_MEMORY_CLOCK = 47, AT_GET_ENGINE_CLOCK = 48, AT_SET_CRTC_DTD = 49, AT_DAC1_OUTPUT = 68, AT_DAC2_OUTPUT = 69,
};

enum { VGA_MODE, EXT_MODE };

#define ATOM_DEVICE_CRT1_INDEX  0
#define ATOM_DEVICE_CRT2_INDEX  4
#define ATOM_S0_CRT1_COLOR      0x00000001

/* one monitor: a CRT on DAC A or DAC B, with its DDC line and QEMU console */
typedef struct GWAvHead {
    bitbang_i2c_interface bbi2c;
    I2CDDCState i2cddc;
    bool ddc_scl, ddc_sda;
    int crtc;                           /* the CRTC that drives the DAC (SelectCRTC_Source) */
    bool dac_on;
    bool shown;                         /* the CRTC scans out this picture: */
    int w, h, bpp;
    uint32_t offset, pitch;             /* bytes */
} GWAvHead;

struct GWAvivoState {
    PCIDevice dev;
    VGACommonState vga;
    MemoryRegion fb_bar;
    MemoryRegion mmio;
    MemoryRegion io;
    GWAvHead head[2];
    uint32_t heads;                     /* monitors plugged in */
    QemuConsole *con2;
    QEMUTimer vblank_timer;

    char *model;
    bool r600;                          /* the R600 family and later */
    int gen;                            /* 5 R500, 6 R600, 7 R700, 8 Evergreen and Northern
                                         * Islands, 9 Cayman and Trinity, 10 Southern Islands */
    int dce;                            /* the display engine, 10 times: 40, 50, 60 ... */
    bool igp;
    unsigned vmid;                      /* the address space of the access going on */
    hwaddr reg_fbloc, reg_pt_base, reg_pt_start, reg_pt_end;
    uint32_t cp_rptr, cp1_rptr, cp2_rptr;   /* dwords */
    int cp_ring;                        /* the ring that is run */
    bool cp_busy;
    uint32_t ih_wptr;                   /* bytes */
    int mode;
    int64_t frame_start;

    uint32_t regs[0x40000 / 4];         /* everything as written */
    uint32_t rs780_mc[512];
    uint32_t eg_raw[0x1e00 / 4];        /* DCE 4: display registers 6000h-7DFFh not translated */
    uint32_t eg_lut_idx[2];
    uint32_t mc[64], pcie[256], pll[64];
    uint32_t mm_index;
    struct {
        uint32_t pclk_10khz;            /* SetPixelClock */
        bool enabled, blanked, memreq;
        uint32_t lut[256];              /* 10 bits a component */
    } crtc[2];
    uint32_t engine_clk, memory_clk;
    struct GWGcnState *gcn;             /* Southern Islands: the 3D engine */
    bool trace3d, trace_sh, trace_tex;
};

static inline uint32_t gw_av_reg(GWAvivoState *s, hwaddr r)
{
    return s->regs[(r & 0x3fffc) >> 2];
}

#define CREG(s, c, r) ((s)->regs[(R_CRTC(c) + (r)) >> 2])

/* memory controller address to video memory offset; out of range: ~0 */
static uint32_t gw_av_mc_to_vram(GWAvivoState *s, uint32_t addr)
{
    uint32_t loc = s->mc[MC_FB_LOCATION];
    uint32_t start = (loc & 0xffff) << 16;

    if (s->r600) {                              /* MC_VM_FB_LOCATION: 16 MB units */
        start = (gw_av_reg(s, s->reg_fbloc) & 0xffff) << 24;
    }
    if (addr < start || addr - start >= s->vga.vram_size) {
        return ~0u;
    }
    return addr - start;
}

/* ---- R600: the memory controller's space, the GART ------------------------------ */

static void gw_av_write32(GWAvivoState *s, hwaddr r, uint32_t val, uint32_t mask);
static void gw_av_update_irq(GWAvivoState *s);

/* one access within a 4 KB page of the chip's space: video memory, or a
 * GART page in system memory; elsewhere reads give zeros */
static void gw_r6_mc_page(GWAvivoState *s, uint64_t addr, void *buf, uint32_t n, bool write);

/* Cayman and later: a process's address space (VM contexts 1 to 15), a
 * directory of 8 byte entries over tables of 512 << block size entries */
static void gw_ni_vm_page(GWAvivoState *s, uint64_t addr, void *buf, uint32_t n, bool write)
{
    unsigned v = s->vmid;
    int bits = 9 + ((gw_av_reg(s, R_NI_VM_CONTEXT1_CNTL) >> 24) & 15);
    uint32_t pd = gw_av_reg(s, v < 8 ? s->reg_pt_base + v * 4 : R_SI_VM_CONTEXT8_PT + (v - 8) * 4);
    uint64_t pfn = addr >> 12, e;
    uint8_t b[8];

    s->vmid = 0;                                /* the tables lie in the chip's own space */
    gw_r6_mc_page(s, ((uint64_t)pd << 12) + (pfn >> bits) * 8, b, 8, false);
    e = ldq_le_p(b);
    if (e & 1) {
        gw_r6_mc_page(s, (e & 0xfffffff000ull) + (pfn & ((1u << bits) - 1)) * 8, b, 8, false);
        e = ldq_le_p(b);
        if (e & 1) {
            uint64_t pa = (e & 0xfffffff000ull) | (addr & 0xfff);

            if (!(e & 2)) {                     /* video memory */
                gw_r6_mc_page(s, pa, buf, n, write);
            } else if (write) {
                pci_dma_write(&s->dev, pa, buf, n);
            } else {
                pci_dma_read(&s->dev, pa, buf, n);
            }
            s->vmid = v;
            return;
        }
    }
    s->vmid = v;
    qemu_log_mask(LOG_GUEST_ERROR, "gw-avivo: address %" PRIx64 " of VM %u not mapped\n", addr, v);
    if (!write) {
        memset(buf, 0, n);
    }
}

static void gw_r6_mc_page(GWAvivoState *s, uint64_t addr, void *buf, uint32_t n, bool write)
{
    uint64_t fb = (uint64_t)(gw_av_reg(s, s->reg_fbloc) & 0xffff) << 24;
    uint64_t start = (uint64_t)gw_av_reg(s, s->reg_pt_start) << 12;
    uint64_t end = ((uint64_t)gw_av_reg(s, s->reg_pt_end) + 1) << 12;

    if (s->vmid) {
        gw_ni_vm_page(s, addr, buf, n, write);
        return;
    }
    if (addr >= fb && addr + n - fb <= s->vga.vram_size) {
        uint8_t *p = s->vga.vram_ptr + (addr - fb);

        if (write) {
            memcpy(p, buf, n);
            memory_region_set_dirty(&s->vga.vram, addr - fb, n);
        } else {
            memcpy(buf, p, n);
        }
        return;
    }
    if (addr >= start && addr < end) {
        uint64_t te = ((uint64_t)gw_av_reg(s, s->reg_pt_base) << 12) + ((addr - start) >> 12) * 8;
        uint64_t pte = 0;

        if (te >= fb && te + 8 - fb <= s->vga.vram_size) {
            pte = ldq_le_p(s->vga.vram_ptr + (te - fb));
        }
        if (pte & 1) {                          /* valid: the system page */
            dma_addr_t pa = (pte & 0xfffffffff000ull) | (addr & 0xfff);

            if (write) {
                pci_dma_write(&s->dev, pa, buf, n);
            } else {
                pci_dma_read(&s->dev, pa, buf, n);
            }
            return;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "gw-avivo: chip address %" PRIx64 " not mapped\n", addr);
    if (!write) {
        memset(buf, 0, n);
    }
}

static void gw_r6_mc_rw(GWAvivoState *s, uint64_t addr, void *buf, uint32_t n, bool write)
{
    uint8_t *b = buf;

    while (n) {
        uint32_t k = MIN(n, 0x1000 - (uint32_t)(addr & 0xfff));

        gw_r6_mc_page(s, addr, b, k, write);
        addr += k;
        b += k;
        n -= k;
    }
}

static uint32_t gw_r6_rd32(GWAvivoState *s, uint64_t addr)
{
    uint8_t b[4];

    gw_r6_mc_rw(s, addr, b, 4, false);
    return ldl_le_p(b);
}

static void gw_r6_wr32(GWAvivoState *s, uint64_t addr, uint32_t v)
{
    uint8_t b[4];

    stl_le_p(b, v);
    gw_r6_mc_rw(s, addr, b, 4, true);
}

/* ---- R600: the interrupt handler ring -------------------------------------------- */

static bool gw_r6_ih_pending(GWAvivoState *s)
{
    return (gw_av_reg(s, R_R600_IH_RB_CNTL) & 1) && (gw_av_reg(s, R_R600_IH_CNTL) & 1) &&
           (gw_av_reg(s, R_R600_IH_RB_RPTR) & ~3u) != s->ih_wptr;
}

/* an entry: the source, its data, the ring */
static void gw_r6_ih_push(GWAvivoState *s, uint32_t src, uint32_t data)
{
    unsigned vmid = s->vmid;
    uint32_t cntl = gw_av_reg(s, R_R600_IH_RB_CNTL);
    uint32_t size = 4u << ((cntl >> 1) & 0x1f);  /* bytes */
    uint64_t base = (uint64_t)gw_av_reg(s, R_R600_IH_RB_BASE) << 8;
    uint32_t e[4] = { src & 0xff, data & 0xfffffff, s->gen >= 10 && src >= 176 && src <= 181 ? s->cp_ring : 0, 0 };
    int i;

    if (!(cntl & 1) || size < 16) {
        return;
    }
    s->vmid = 0;
    for (i = 0; i < 4; i++) {
        gw_r6_wr32(s, base + ((s->ih_wptr + i * 4) & (size - 1)), e[i]);
    }
    s->ih_wptr = (s->ih_wptr + 16) & (size - 1);
    if (cntl & (1u << 8)) {                     /* IH_WPTR_WRITEBACK_ENABLE */
        gw_r6_wr32(s, gw_av_reg(s, R_R600_IH_WPTR_ADDR_LO) |
                      ((uint64_t)(gw_av_reg(s, R_R600_IH_WPTR_ADDR_HI) & 0xff) << 32), s->ih_wptr);
    }
    s->vmid = vmid;
    gw_av_update_irq(s);
}

/* ---- R600: the command processor ------------------------------------------------- */

struct gw_r6_stream {
    uint64_t base;
    uint32_t mask;                              /* dwords - 1: a ring; 0: linear */
    uint32_t pos, end;
};

static uint32_t gw_r6_fetch(GWAvivoState *s, struct gw_r6_stream *st)
{
    uint32_t i = st->mask ? (st->pos & st->mask) : st->pos;

    st->pos = st->mask ? ((st->pos + 1) & st->mask) : st->pos + 1;
    return gw_r6_rd32(s, st->base + (uint64_t)i * 4);
}

static void gw_r6_run(GWAvivoState *s, struct gw_r6_stream *st, int depth);

static void gw_r6_scratch(GWAvivoState *s, hwaddr r)
{
    int i = (r - R_R600_SCRATCH_REG0) >> 2;

    if (gw_av_reg(s, R_R600_SCRATCH_UMSK) & (1u << i)) {
        gw_r6_wr32(s, ((uint64_t)gw_av_reg(s, R_R600_SCRATCH_ADDR) << 8) + i * 4, gw_av_reg(s, r));
    }
}

static void gw_r6_cp_int(GWAvivoState *s, uint32_t src)
{
    if (s->gen >= 9) {
        if (gw_av_reg(s, R_NI_CP_INT_CNTL_RING0 + s->cp_ring * 4) &
            (src == 181 ? 1u << 26 : 1u << 31)) {
            gw_r6_ih_push(s, src, s->gen == 9 ? s->cp_ring : 0);
        }
        return;
    }
    if (gw_av_reg(s, R_R600_CP_INT_CNTL) & (1u << 31)) { /* RB_INT_ENABLE */
        gw_r6_ih_push(s, src, 0);
    }
}

#include "gw_avivo_gcn.inc"

static void gw_r6_packet3(GWAvivoState *s, uint32_t op, const uint32_t *d, uint32_t n, int depth)
{
    uint64_t a;
    uint32_t i;

    if (s->gen == 10 && gw_si_packet3(s, op, d, n)) {
        return;
    }
    if (s->gen >= 6 && s->gen < 10 && r6_packet3(s, op, d, n)) {
        return;
    }
    switch (op) {
    case 0x68:                                  /* SET_CONFIG_REG */
        for (i = 1; i < n; i++) {
            gw_av_write32(s, 0x8000 + (d[0] + i - 1) * 4, d[i], ~0u);
        }
        break;
    case 0x3d:                                  /* MEM_WRITE */
        if (n >= 3) {
            a = (d[0] & ~3u) | ((uint64_t)(d[1] & 0xff) << 32);
            gw_r6_wr32(s, a, d[2]);
            if (!(d[1] & (1u << 18)) && n >= 4) {
                gw_r6_wr32(s, a + 4, d[3]);
            }
        }
        break;
    case 0x37:                                  /* WRITE_DATA (SI): control, address, data */
        if (s->gen >= 10 && n >= 4) {
            bool one = d[0] & (1u << 16);

            for (i = 3; i < n; i++) {
                if (((d[0] >> 8) & 15) == 0) {  /* a register, by its number */
                    gw_av_write32(s, ((d[1] + (one ? 0 : i - 3)) & 0xffff) << 2, d[i], ~0u);
                } else {
                    a = (d[1] & ~3u) | ((uint64_t)(d[2] & 0xffff) << 32);
                    gw_r6_wr32(s, a + (one ? 0 : (i - 3) * 4), d[i]);
                }
            }
        }
        break;
    case 0x47:                                  /* EVENT_WRITE_EOP */
        if (n >= 5) {
            uint32_t dsel = (d[2] >> 29) & 7, isel = (d[2] >> 24) & 3;

            a = (d[1] & ~3u) | ((uint64_t)(d[2] & 0xff) << 32);
            if (dsel == 1) {
                gw_r6_wr32(s, a, d[3]);
            } else if (dsel == 2) {
                gw_r6_wr32(s, a, d[3]);
                gw_r6_wr32(s, a + 4, d[4]);
            } else if (dsel == 3) {
                uint64_t t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10;  /* 100 MHz */

                gw_r6_wr32(s, a, (uint32_t)t);
                gw_r6_wr32(s, a + 4, (uint32_t)(t >> 32));
            }
            if (isel) {
                gw_r6_cp_int(s, 181);
            }
        }
        break;
    case 0x41:                                  /* CP_DMA: src, src hi, dst, dst hi, size */
        if (n >= 5) {
            uint64_t src = d[0] | ((uint64_t)(d[1] & 0xff) << 32);
            uint64_t dst = d[2] | ((uint64_t)(d[3] & 0xff) << 32);
            uint32_t left = d[4] & 0x1fffff;
            bool saic = d[4] & (1u << 28), daic = d[4] & (1u << 29);
            uint8_t buf[4096];

            while (left) {
                uint32_t k = MIN(left, sizeof(buf));

                if (s->gen >= 10 && ((d[1] >> 29) & 3) == 2) {  /* the data itself */
                    for (i = 0; i < k; i += 4) {
                        stl_le_p(buf + i, d[0]);
                    }
                    gw_r6_mc_rw(s, dst, buf, k, true);
                    dst += k;
                    left -= k;
                    continue;
                }
                if (saic || daic) {
                    k = MIN(k, 4);
                }
                gw_r6_mc_rw(s, src, buf, k, false);
                gw_r6_mc_rw(s, dst, buf, k, true);
                src += saic ? 0 : k;
                dst += daic ? 0 : k;
                left -= k;
            }
        }
        break;
    case 0x39:                                  /* MEM_SEMAPHORE: signal sets it, wait takes it */
        if (n >= 2) {
            a = (d[0] & ~7u) | ((uint64_t)(d[1] & 0xff) << 32);
            gw_r6_wr32(s, a, ((d[1] >> 29) & 7) == 6 ? 1 : 0);
        }
        break;
    case 0x31:                                  /* INDIRECT_BUFFER_CONST */
    case 0x32:                                  /* INDIRECT_BUFFER: addr, hi, dwords */
    case 0x3f:
        if (n >= 3 && depth < 2) {
            struct gw_r6_stream ib = {
                .base = (d[0] & ~3u) | ((uint64_t)(d[1] & 0xff) << 32),
                .mask = 0, .pos = 0, .end = d[2] & 0xfffff,
            };

            unsigned vmid = s->vmid;

            if (s->gen >= 9 && !depth) {        /* a buffer within a buffer stays in its space */
                s->vmid = d[2] >> 24;
                s->vmid &= 15;
            }
            if (s->trace3d) {
                fprintf(stderr, "gw-avivo: buffer at %" PRIx64 ", %u dwords, VM %u, first %08x %08x\n", ib.base, ib.end,
                        s->vmid, gw_r6_rd32(s, ib.base), gw_r6_rd32(s, ib.base + 4));
            }
            gw_r6_run(s, &ib, depth + 1);
            s->vmid = vmid;
        }
        break;
    default:                                    /* ME_INITIALIZE, NOP, SURFACE_SYNC, EVENT_WRITE,
                                                 * WAIT_REG_MEM, the 3D state and draws */
        break;
    }
}

/* the packets of a ring (up to the write pointer) or an indirect buffer */
static void gw_r6_run(GWAvivoState *s, struct gw_r6_stream *st, int depth)
{
    static uint32_t d[0x4000];
    int guard = 1 << 22;

    while (st->pos != st->end && guard-- > 0) {
        uint32_t h = gw_r6_fetch(s, st), n, i, r;

        switch (h >> 30) {
        case 0:                                 /* PACKET0: registers from reg */
            n = ((h >> 16) & 0x3fff) + 1;
            r = (h & 0xffff) << 2;
            for (i = 0; i < n && st->pos != st->end; i++) {
                gw_av_write32(s, (r + i * 4) & 0x3fffc, gw_r6_fetch(s, st), ~0u);
            }
            break;
        case 2:                                 /* PACKET2: filler */
            break;
        case 3:
            n = ((h >> 16) & 0x3fff) + 1;
            for (i = 0; i < n && st->pos != st->end; i++) {
                d[i] = gw_r6_fetch(s, st);
            }
            if (depth == 0) {                   /* the indirect buffer may reuse d */
                uint32_t *c = g_memdup2(d, n * 4);

                gw_r6_packet3(s, (h >> 8) & 0xff, c, n, depth);
                g_free(c);
            } else {
                gw_r6_packet3(s, (h >> 8) & 0xff, d, n, depth);
            }
            break;
        default:
            qemu_log_mask(LOG_GUEST_ERROR, "gw-avivo: PM4 type 1 packet %08x\n", h);
            break;
        }
    }
}

/* UVD's ring: PACKET0 register writes, the VCPU commands */
static void gw_r6_uvd_kick(GWAvivoState *s)
{
    uint32_t size = 1u << (gw_av_reg(s, R_UVD_RBC_RB_CNTL) & 0x1f);    /* bytes */
    struct gw_r6_stream rb;
    int guard = 1 << 20;

    if (size < 16 || !gw_av_reg(s, R_UVD_RBC_RB_BASE)) {
        return;
    }
    rb.base = gw_av_reg(s, R_UVD_RBC_RB_BASE) | ((uint64_t)(gw_av_reg(s, R_UVD_LMI_EXT40_ADDR) & 0xff) << 32);
    rb.mask = size / 4 - 1;
    rb.pos = gw_av_reg(s, R_UVD_RBC_RB_RPTR) & rb.mask;
    rb.end = gw_av_reg(s, R_UVD_RBC_RB_WPTR) & rb.mask;
    while (rb.pos != rb.end && guard-- > 0) {
        uint32_t h = gw_r6_fetch(s, &rb), n, i, r;

        if (h >> 30) {                          /* filler */
            continue;
        }
        n = ((h >> 16) & 0x3fff) + 1;
        r = (h & 0xffff) << 2;
        for (i = 0; i < n && rb.pos != rb.end; i++, r += 4) {
            uint32_t v = gw_r6_fetch(s, &rb);

            s->regs[(r & 0x3fffc) >> 2] = v;
            if (r == R_UVD_GPCOM_VCPU_CMD && v == 0 && s->gen >= 7) {
                /* UVD 2.2: the context id to DATA1:DATA0 */
                gw_r6_wr32(s, gw_av_reg(s, R_UVD_GPCOM_VCPU_DATA0) |
                              ((uint64_t)(gw_av_reg(s, R_UVD_GPCOM_VCPU_DATA0 + 4) & 0xff) << 32),
                           gw_av_reg(s, R_UVD_CONTEXT_ID));
            } else if (r == R_UVD_GPCOM_VCPU_CMD && v == 0) {
                /* UVD 1.0: DATA1 to DATA0 */
                gw_r6_wr32(s, gw_av_reg(s, R_UVD_GPCOM_VCPU_DATA0), gw_av_reg(s, R_UVD_GPCOM_VCPU_DATA0 + 4));
            } else if (r == R_UVD_GPCOM_VCPU_CMD && v == 2) {
                gw_r6_ih_push(s, 124, 0);
            }
        }
    }
    s->regs[R_UVD_RBC_RB_RPTR >> 2] = rb.pos;
}

/* the asynchronous DMA engine (R700: radeon's buffer moves and its own
 * ring): WRITE, COPY, INDIRECT_BUFFER, SEMAPHORE, FENCE, TRAP, CONSTANT_FILL */
static void gw_r6_dma_run(GWAvivoState *s, struct gw_r6_stream *st, int depth, int engine)
{
    int guard = 1 << 20;

    while (st->pos != st->end && guard-- > 0) {
        uint32_t h = gw_r6_fetch(s, st), n = h & (s->gen >= 8 ? 0xfffff : 0xffff), a, b, c, i;
        bool bytes = s->gen >= 8 && (h & (1u << 26));
        uint64_t dst, src;
        uint8_t buf[4096];

        switch (h >> 28) {
        case 0x2:                               /* WRITE: dst, dst hi, n dwords */
            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            dst = (a & ~3u) | ((uint64_t)(b & 0xff) << 32);
            if (s->gen >= 9 && (h & (1u << 26)) && (h & (1u << 21))) {
                /* PTE_PDE: flags, first value, increment: n dwords of page table */
                uint64_t fl, v, inc;

                fl = gw_r6_fetch(s, st);
                fl |= (uint64_t)gw_r6_fetch(s, st) << 32;
                v = gw_r6_fetch(s, st);
                v |= (uint64_t)gw_r6_fetch(s, st) << 32;
                inc = gw_r6_fetch(s, st);
                gw_r6_fetch(s, st);
                for (i = 0; i < n / 2; i++, v += inc) {
                    gw_r6_wr32(s, dst + i * 8, (uint32_t)(v | fl));
                    gw_r6_wr32(s, dst + i * 8 + 4, (uint32_t)((v | fl) >> 32));
                }
                break;
            }
            for (i = 0; i < n && st->pos != st->end; i++) {
                gw_r6_wr32(s, dst + i * 4, gw_r6_fetch(s, st));
            }
            break;
        case 0x3: {                             /* COPY: dst, src, dst hi << 16 | src hi; n dwords
                                                 * (Evergreen: dst hi and src hi apart) */
            uint32_t left = bytes ? n : n * 4;

            if ((h & (1u << 23)) && s->gen < 10) {
                /* to or from a tiled surface (the model keeps those row by row):
                 * base, mode, sizes, place, the linear address; n dwords */
                uint32_t w[9], pitch, bpp, slice, x, y, z;
                uint64_t tiled;

                for (i = 0; i < (s->gen >= 8 ? 8 : 6); i++) {
                    w[i] = gw_r6_fetch(s, st);
                }
                bpp = 1u << ((w[1] >> 24) & 7);
                if (s->gen >= 8) {
                    pitch = ((w[2] & 0x7ff) + 1) * 8;
                    slice = ((w[3] & 0x3fffff) + 1) * 64;
                    x = w[4] & 0x3fff;
                    z = w[4] >> 18;
                    y = w[5] & 0x3fff;
                    src = w[6] | ((uint64_t)(w[7] & 0xff) << 32);
                } else {
                    pitch = ((w[1] & 0x3ff) + 1) * 8;
                    slice = ((w[2] >> 12) + 1) * 64;
                    z = w[2] & 0x7ff;
                    x = (w[3] >> 3) & 0x1fff;
                    y = w[3] >> 17;
                    src = w[4] | ((uint64_t)(w[5] & 0xff) << 32);
                }
                tiled = ((uint64_t)w[0] << 8) + ((uint64_t)z * slice + (uint64_t)y * pitch + x) * bpp;
                dst = w[1] >> 31 ? src : tiled;
                src = w[1] >> 31 ? tiled : src;
                left = n * 4;
                goto copy;
            }

            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            c = gw_r6_fetch(s, st);
            if (bytes) {
                dst = a | ((uint64_t)(c & 0xff) << 32);
                src = b | ((uint64_t)(gw_r6_fetch(s, st) & 0xff) << 32);
            } else if (s->gen >= 8) {
                dst = (a & ~3u) | ((uint64_t)(c & 0xff) << 32);
                src = (b & ~3u) | ((uint64_t)(gw_r6_fetch(s, st) & 0xff) << 32);
            } else {
                dst = (a & ~3u) | ((uint64_t)((c >> 16) & 0xff) << 32);
                src = (b & ~3u) | ((uint64_t)(c & 0xff) << 32);
            }
copy:
            while (left) {
                uint32_t k = MIN(left, sizeof(buf));

                gw_r6_mc_rw(s, src, buf, k, false);
                gw_r6_mc_rw(s, dst, buf, k, true);
                src += k;
                dst += k;
                left -= k;
            }
            break;
        }
        case 0x4:                               /* INDIRECT_BUFFER: addr, len << 16 | hi */
            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            if (depth < 1) {
                struct gw_r6_stream ib = {
                    .base = (a & ~0x1fu) | ((uint64_t)(b & 0xff) << 32), .mask = 0, .pos = 0,
                    .end = s->gen >= 8 ? (b >> 12) & 0xfffff : b >> 16,
                };

                unsigned vmid = s->vmid;

                if (s->gen >= 9) {
                    s->vmid = (h >> 20) & 15;
                }
                gw_r6_dma_run(s, &ib, depth + 1, engine);
                s->vmid = vmid;
            }
            break;
        case 0x5:                               /* SEMAPHORE: addr, hi; s = signal */
            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            gw_r6_wr32(s, (a & ~7u) | ((uint64_t)(b & 0xff) << 32), (h >> 22) & 1);
            break;
        case 0x6:                               /* FENCE: addr, hi, value */
            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            gw_r6_wr32(s, (a & ~3u) | ((uint64_t)(b & 0xff) << 32), gw_r6_fetch(s, st));
            break;
        case 0x7:                               /* TRAP: the DMA interrupt */
            gw_r6_ih_push(s, engine ? 244 : 224, 0);
            break;
        case 0xe:                               /* POLL_REG_MEM: five more dwords, true at once */
            if (s->gen >= 9) {
                for (i = 0; i < 5; i++) {
                    gw_r6_fetch(s, st);
                }
            }
            break;
        case 0x9:                               /* SRBM_WRITE (Evergreen): reg >> 2, value */
            a = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            gw_av_write32(s, (a & 0xffff) << 2, b, ~0u);
            break;
        case 0xd: {                             /* CONSTANT_FILL: dst, value, dst hi; n dwords */
            uint32_t v;

            a = gw_r6_fetch(s, st);
            v = gw_r6_fetch(s, st);
            b = gw_r6_fetch(s, st);
            dst = (a & ~3u) | ((uint64_t)((b >> 16) & 0xff) << 32);
            for (i = 0; i < n; i++) {
                gw_r6_wr32(s, dst + i * 4, v);
            }
            break;
        }
        default:                                /* NOP */
            break;
        }
    }
}

static void gw_r6_dma_kick(GWAvivoState *s, int engine)
{
    hwaddr o = engine ? R_DMA1 : 0;
    uint32_t cntl = gw_av_reg(s, R_DMA_RB_CNTL + o);
    struct gw_r6_stream rb;

    if (!(cntl & 1) || !gw_av_reg(s, R_DMA_RB_BASE + o)) {
        return;
    }
    rb.base = (uint64_t)gw_av_reg(s, R_DMA_RB_BASE + o) << 8;
    rb.mask = (1u << ((cntl >> 1) & 0x1f)) - 1;  /* dwords */
    rb.pos = (gw_av_reg(s, R_DMA_RB_RPTR + o) >> 2) & rb.mask;
    rb.end = (gw_av_reg(s, R_DMA_RB_WPTR + o) >> 2) & rb.mask;
    gw_r6_dma_run(s, &rb, 0, engine);
    s->regs[(R_DMA_RB_RPTR + o) >> 2] = rb.pos << 2;
    if (cntl & (1u << 12)) {                    /* DMA_RPTR_WRITEBACK_ENABLE */
        gw_r6_wr32(s, (gw_av_reg(s, R_DMA_RB_RPTR_ADDR_LO + o) & ~3u) |
                      ((uint64_t)(gw_av_reg(s, R_DMA_RB_RPTR_ADDR_HI + o) & 0xff) << 32), rb.pos << 2);
    }
}

/* the rings of the command processor: one, or (Cayman and later) one for
 * drawing and two for computing */
static void gw_r6_cp_kick(GWAvivoState *s, int ring)
{
    static const hwaddr base[] = { R_R600_CP_RB_BASE, R_NI_CP_RB1_BASE, R_NI_CP_RB2_BASE };
    static const hwaddr ctl[] = { R_R600_CP_RB_CNTL, R_NI_CP_RB1_CNTL, R_NI_CP_RB2_CNTL };
    static const hwaddr wptr[] = { R_R600_CP_RB_WPTR, R_NI_CP_RB1_WPTR, R_NI_CP_RB2_WPTR };
    static const hwaddr addr[] = { R_R600_CP_RB_RPTR_ADDR, R_NI_CP_RB1_RPTR_ADDR, R_NI_CP_RB2_RPTR_ADDR };
    uint32_t *rptr = ring == 0 ? &s->cp_rptr : ring == 1 ? &s->cp1_rptr : &s->cp2_rptr;
    uint32_t cntl = gw_av_reg(s, ctl[ring]);
    struct gw_r6_stream rb;

    if (!s->r600 || s->cp_busy || (gw_av_reg(s, R_R600_CP_ME_CNTL) & (1u << 28)) ||
        !gw_av_reg(s, base[ring])) {
        return;
    }
    s->cp_busy = true;
    s->cp_ring = ring;
    rb.base = (uint64_t)gw_av_reg(s, base[ring]) << 8;
    rb.mask = (2u << (cntl & 0x3f)) - 1;
    rb.pos = *rptr & rb.mask;
    rb.end = gw_av_reg(s, wptr[ring]) & rb.mask;
    gw_r6_run(s, &rb, 0);
    *rptr = rb.pos;
    if (!(cntl & (1u << 27))) {                 /* RB_NO_UPDATE clear: write the pointer back */
        gw_r6_wr32(s, (gw_av_reg(s, addr[ring]) & ~3u) |
                      ((uint64_t)(gw_av_reg(s, addr[ring] + 4) & 0xff) << 32), *rptr);
    }
    s->cp_ring = 0;
    s->cp_busy = false;
}

/* VCE's rings: the commands radeon and amdgpu give it: a fence, the trap;
 * encoding itself (indirect buffers) is not acted on */
static void gw_ni_vce_kick(GWAvivoState *s, hwaddr wptr)
{
    hwaddr b = wptr - 0x10;                     /* BASE_LO, BASE_HI, SIZE, RPTR, WPTR */
    uint32_t dw = gw_av_reg(s, b + 8), w = gw_av_reg(s, wptr), a, h;
    struct gw_r6_stream rb;
    int guard = 1 << 16;

    if (dw < 4 || !gw_av_reg(s, b)) {
        return;
    }
    rb.base = gw_av_reg(s, b) | ((uint64_t)(gw_av_reg(s, b + 4) & 0xff) << 32);
    rb.mask = dw - 1;
    rb.pos = gw_av_reg(s, wptr - 4) & rb.mask;
    rb.end = w & rb.mask;
    while (rb.pos != rb.end && guard-- > 0) {
        switch (gw_r6_fetch(s, &rb)) {
        case 2:                                 /* IB: address, high part, dwords */
            gw_r6_fetch(s, &rb);
            gw_r6_fetch(s, &rb);
            gw_r6_fetch(s, &rb);
            break;
        case 3:                                 /* FENCE */
            a = gw_r6_fetch(s, &rb);
            h = gw_r6_fetch(s, &rb);
            gw_r6_wr32(s, a | ((uint64_t)(h & 0xff) << 32), gw_r6_fetch(s, &rb));
            break;
        case 4:                                 /* TRAP */
            gw_r6_ih_push(s, 167, wptr == R_VCE_RB_WPTR ? 0 : 1);
            break;
        case 6:                                 /* SEMAPHORE: address (three dwords) */
            gw_r6_fetch(s, &rb);
            gw_r6_fetch(s, &rb);
            gw_r6_fetch(s, &rb);
            break;
        default:                                /* NO_OP, END */
            break;
        }
    }
    s->regs[(wptr - 4) >> 2] = rb.pos;
}

/* ---- display ------------------------------------------------------------------ */

static int gw_av_htotal(GWAvivoState *s, int c) { return (CREG(s, c, CRTC_H_TOTAL) & 0x1fff) + 1; }
static int gw_av_vtotal(GWAvivoState *s, int c) { return (CREG(s, c, CRTC_V_TOTAL) & 0x1fff) + 1; }

static int gw_av_vdisp(GWAvivoState *s, int c)
{
    return CREG(s, c, CRTC_V_BLANK) & 0x1fff;  /* the blank starts after the last line shown */
}

/* what head n's CRTC scans out; false: nothing */
static bool gw_av_scanout(GWAvivoState *s, int n)
{
    GWAvHead *q = &s->head[n];
    int c = q->crtc;
    uint32_t ctl = CREG(s, c, GRPH_CONTROL), base;
    bool on = s->crtc[c].enabled && (CREG(s, c, CRTC_CONTROL) & 1) && (CREG(s, c, GRPH_ENABLE) & 1) &&
              !(gw_av_reg(s, c ? R_D2VGA_CONTROL : R_D1VGA_CONTROL) & 1);

    if (on) {
        int bpp;

        switch (ctl & 3) {
        case 0: bpp = 8; break;
        case 1: bpp = ((ctl >> 8) & 7) == 1 ? 16 : 15; break;
        case 2: bpp = 32; break;
        default:
            qemu_log_mask(LOG_UNIMP, "gw-avivo: 64 bpp surfaces are not shown\n");
            return q->shown;
        }
        /* the active area the timing shows, from the viewport's start */
        q->w = CREG(s, c, CRTC_H_BLANK) & 0x1fff;
        q->h = gw_av_vdisp(s, c);
        q->bpp = bpp;
        q->pitch = (CREG(s, c, GRPH_PITCH) & 0x3fff) * DIV_ROUND_UP(bpp, 8);
        base = gw_av_mc_to_vram(s, CREG(s, c, GRPH_PRIMARY));
        q->offset = base == ~0u ? 0 :
                        base + ((CREG(s, c, GRPH_OFFSET_Y) & 0x3fff) + (CREG(s, c, MODE_VIEWPORT_START) & 0x3fff)) *
                               q->pitch +
                        ((CREG(s, c, GRPH_OFFSET_X) & 0x3fff) + ((CREG(s, c, MODE_VIEWPORT_START) >> 16) & 0x3fff)) *
                        DIV_ROUND_UP(bpp, 8);
    }
    q->shown = on;
    return on;
}

static void gw_av_switch_mode(GWAvivoState *s)
{
    VGACommonState *vga = &s->vga;
    bool on = gw_av_scanout(s, 0);

    if (s->heads > 1) {
        on |= gw_av_scanout(s, 1);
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

/* every component through the CRTC's LUT (10 bits, the top 8 shown) */
static inline uint32_t gw_av_lut(GWAvivoState *s, int c, unsigned r, unsigned g, unsigned b)
{
    const uint32_t *l = s->crtc[c].lut;

    return 0xff000000 | ((l[r] >> 22) & 0xff) << 16 | ((l[g] >> 12) & 0xff) << 8 | ((l[b] >> 2) & 0xff);
}

static void gw_av_render_line(GWAvivoState *s, GWAvHead *q, uint32_t *d, const uint8_t *src, int w)
{
    int x;

    switch (q->bpp) {
    case 8:
        for (x = 0; x < w; x++) {
            d[x] = gw_av_lut(s, q->crtc, src[x], src[x], src[x]);
        }
        break;
    case 15:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_av_lut(s, q->crtc, ((p >> 10) & 31) << 3 | ((p >> 12) & 7), ((p >> 5) & 31) << 3 | ((p >> 7) & 7),
                             (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 16:
        for (x = 0; x < w; x++) {
            uint16_t p = lduw_le_p(src + x * 2);
            d[x] = gw_av_lut(s, q->crtc, ((p >> 11) & 31) << 3 | ((p >> 13) & 7), ((p >> 5) & 63) << 2 | ((p >> 9) & 3),
                             (p & 31) << 3 | ((p >> 2) & 7));
        }
        break;
    case 32:
        for (x = 0; x < w; x++) {
            d[x] = gw_av_lut(s, q->crtc, src[x * 4 + 2], src[x * 4 + 1], src[x * 4]);
        }
        break;
    }
}

/* the ARGB cursor (premultiplied alpha, mode 2), up to 64x64, its
 * surface a memory controller address; the hot spot shifts the image */
static void gw_av_cursor_line(GWAvivoState *s, GWAvHead *hd, uint32_t *d, int scr_y)
{
    int c = hd->crtc;
    uint32_t pos = CREG(s, c, CUR_POSITION), hot = CREG(s, c, CUR_HOT_SPOT), size = CREG(s, c, CUR_SIZE);
    int w = ((size >> 16) & 0x7f) + 1, h = (size & 0x7f) + 1;
    int cx = ((pos >> 16) & 0x3fff) - ((hot >> 16) & 0x3f), cy = (pos & 0x3fff) - (hot & 0x3f);
    uint32_t view = CREG(s, c, MODE_VIEWPORT_START);
    int row, i;
    uint32_t base;

    /* the position counts from the surface's corner, not the viewport's */
    cx -= (view >> 16) & 0x3fff;
    cy -= view & 0x3fff;
    row = scr_y - cy;
    if (!(CREG(s, c, CUR_CONTROL) & 1) || row < 0 || row >= h || w > 64) {
        return;
    }
    base = gw_av_mc_to_vram(s, CREG(s, c, CUR_SURFACE));
    if (base == ~0u || base + (row + 1) * 256 > s->vga.vram_size) {
        return;
    }
    for (i = 0; i < w; i++) {
        int sx = cx + i;
        uint32_t p = ldl_le_p(s->vga.vram_ptr + base + row * 256 + i * 4), a = p >> 24, q;

        if (sx < 0 || sx >= hd->w || !a) {
            continue;
        }
        q = d[sx];
        d[sx] = 0xff000000 |
                MIN(255, ((p >> 16) & 0xff) + ((q >> 16) & 0xff) * (255 - a) / 255) << 16 |
                MIN(255, ((p >> 8) & 0xff) + ((q >> 8) & 0xff) * (255 - a) / 255) << 8 |
                MIN(255, (p & 0xff) + (q & 0xff) * (255 - a) / 255);
    }
}

static void gw_av_update_ext(GWAvivoState *s, int n)
{
    GWAvHead *q = &s->head[n];
    QemuConsole *con = n ? s->con2 : s->vga.con;
    DisplaySurface *ds = qemu_console_surface(con);
    int y, w = q->w, h = q->h;
    uint64_t need = (uint64_t)q->offset + (uint64_t)q->pitch * (h - 1) +
                    (uint64_t)w * DIV_ROUND_UP(q->bpp, 8);
    bool dark = !q->shown || !q->dac_on || s->crtc[q->crtc].blanked;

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
        gw_av_render_line(s, q, line, s->vga.vram_ptr + q->offset + (uint64_t)q->pitch * y, w);
        gw_av_cursor_line(s, q, line, y);
    }
    qemu_console_update_full(con);
}

static bool gw_av_gfx_update(void *opaque)
{
    GWAvivoState *s = opaque;

    if (s->mode == EXT_MODE) {
        gw_av_update_ext(s, 0);
        return true;
    }
    return s->vga.hw_ops->gfx_update(&s->vga);
}

static void gw_av_invalidate(void *opaque)
{
    GWAvivoState *s = opaque;

    if (s->vga.hw_ops->invalidate) {
        s->vga.hw_ops->invalidate(&s->vga);
    }
}

static void gw_av_text_update(void *opaque, uint32_t *chardata)
{
    GWAvivoState *s = opaque;

    if (s->mode != EXT_MODE && s->vga.hw_ops->text_update) {
        s->vga.hw_ops->text_update(&s->vga, chardata);
    }
}

/* the second monitor: dark until a CRTC drives DAC B */
static bool gw_av_gfx2_update(void *opaque)
{
    GWAvivoState *s = opaque;

    if (s->head[1].w) {
        gw_av_update_ext(s, 1);
    }
    return true;
}

static const GraphicHwOps gw_av_gfx2_ops = {
    .gfx_update = gw_av_gfx2_update,
};

static const GraphicHwOps gw_av_gfx_ops = {
    .invalidate = gw_av_invalidate,
    .gfx_update = gw_av_gfx_update,
    .text_update = gw_av_text_update,
};

/* ---- vertical timing -------------------------------------------------------- */

static int64_t gw_av_frame_ns(GWAvivoState *s, int c)
{
    int htot = gw_av_htotal(s, c), vtot = gw_av_vtotal(s, c);
    uint32_t pclk = s->crtc[c].pclk_10khz;

    if (s->crtc[c].enabled && pclk && htot > 8 && vtot > 1) {
        int64_t ns = (int64_t)htot * vtot * 100000 / pclk;

        return MAX(MIN(ns, NANOSECONDS_PER_SECOND / 20), NANOSECONDS_PER_SECOND / 1000);
    }
    return NANOSECONDS_PER_SECOND / 60;
}

static int gw_av_vline(GWAvivoState *s, int c, int *hpos)
{
    int vtot = gw_av_vtotal(s, c), htot = gw_av_htotal(s, c);
    int64_t frame = gw_av_frame_ns(s, c), into;

    if (vtot < 2 || !s->crtc[c].enabled) {
        vtot = 525;
        htot = 800;
    }
    into = (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->frame_start) % frame;
    if (hpos) {
        *hpos = (int)((into * vtot % frame) * htot / frame);
    }
    return (int)(into * vtot / frame);
}

static void gw_av_update_irq(GWAvivoState *s)
{
    uint32_t mask = gw_av_reg(s, R_DXMODE_INT_MASK), disp = 0;

    if ((CREG(s, 0, MODE_VBLANK_STATUS) & 1) && (mask & 1)) {
        disp |= 1u << 4;                        /* LB_D1_VBLANK_INTERRUPT */
    }
    if ((CREG(s, 1, MODE_VBLANK_STATUS) & 1) && (mask & 0x100)) {
        disp |= 1u << 5;
    }
    s->regs[R_DISP_INT_STATUS >> 2] = disp;
    if (s->r600) {                              /* through the interrupt handler ring */
        pci_set_irq(&s->dev, gw_r6_ih_pending(s));
        return;
    }
    s->regs[R_GEN_INT_STATUS >> 2] = (gw_av_reg(s, R_GEN_INT_STATUS) & ~1u) | (disp ? 1 : 0);
    pci_set_irq(&s->dev, (gw_av_reg(s, R_GEN_INT_STATUS) & 1) ||
                         (gw_av_reg(s, R_GEN_INT_STATUS) & gw_av_reg(s, R_GEN_INT_CNTL) & (1u << 25)));
}

static void gw_av_vblank(void *opaque)
{
    GWAvivoState *s = opaque;
    int c;

    for (c = 0; c < 2; c++) {
        if (s->crtc[c].enabled) {
            CREG(s, c, MODE_VBLANK_STATUS) |= 1;
            CREG(s, c, CRTC_FRAME_COUNT)++;
            if (s->r600 && (gw_av_reg(s, R_DXMODE_INT_MASK) & (c ? 0x100 : 1))) {
                gw_av_update_irq(s);            /* DISP_INTERRUPT_STATUS first */
                gw_r6_ih_push(s, s->gen >= 8 ? c + 1 : (c ? 5 : 1), 0);   /* Dx vblank */
            }
        }
    }
    gw_av_update_irq(s);
    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + gw_av_frame_ns(s, s->crtc[s->head[0].crtc].enabled ? s->head[0].crtc : !s->head[0].crtc));
}

/* ---- AtomBIOS commands ---------------------------------------------------------- */

static inline uint16_t gw_mb16(GWAvivoState *s, int off)
{
    return (gw_av_reg(s, R_MBOX_DATA + (off & ~3)) >> ((off & 2) * 8)) & 0xffff;
}

static inline uint8_t gw_mb8(GWAvivoState *s, int off)
{
    return (gw_av_reg(s, R_MBOX_DATA + (off & ~3)) >> ((off & 3) * 8)) & 0xff;
}

/* the CRTC registers as AMD's timing tables leave them: totals and
 * positions counted from the start of the active area, the blank from the
 * end of it to the total, the sync from its start (polarities in the sync
 * controls: susModeMiscInfo bits 1 HSYNC_POLARITY, 2 VSYNC_POLARITY) */
static void gw_av_set_timing(GWAvivoState *s, int c, int htot, int hdisp, int hss, int hsw, int vtot,
                             int vdisp, int vss, int vsw, uint16_t misc)
{
    if (c < 0 || c > 1 || htot <= hdisp || vtot <= vdisp) {
        return;
    }
    CREG(s, c, CRTC_H_TOTAL) = htot - 1;
    CREG(s, c, CRTC_H_BLANK) = (htot << 16) | hdisp;
    CREG(s, c, CRTC_H_SYNC_A) = ((hss - hdisp + hsw) << 16) | (hss - hdisp);
    CREG(s, c, CRTC_H_SYNC_A_CNTL) = (misc >> 1) & 1;
    CREG(s, c, CRTC_V_TOTAL) = vtot - 1;
    CREG(s, c, CRTC_V_SYNC_A) = ((vss - vdisp + vsw) << 16) | (vss - vdisp);
    CREG(s, c, CRTC_V_SYNC_A_CNTL) = (misc >> 2) & 1;
    /* the vblank bounds the driver reads (V_BLANK_START_END): from the
     * first line after the active area to line 0 */
    CREG(s, c, CRTC_V_BLANK) = vdisp & 0x1fff;
}

static void gw_av_atom_cmd(GWAvivoState *s, uint32_t cmd)
{
    int c, rev = cmd >> 8;                      /* the table's content revision, above 1 */

    switch (cmd & 0xff) {
    case AT_SET_PIXEL_CLOCK:                    /* v1: usPixelClock, ..., ucPpll (8), ucCRTC (10) */
        if (rev == 5) {                         /* ucCRTC, usPixelClock (2) */
            c = gw_mb8(s, 0);
            if (c < 2) {
                s->crtc[c].pclk_10khz = gw_mb16(s, 2);
            }
        } else if (rev == 6) {                  /* the clock, ucCRTC in its top byte */
            c = gw_mb8(s, 3);
            if (c < 2) {
                s->crtc[c].pclk_10khz = gw_mb16(s, 0) | gw_mb8(s, 2) << 16;
            }
        } else {
            c = gw_mb8(s, 10);
            if (c < 2) {
                s->crtc[c].pclk_10khz = gw_mb16(s, 0);
            }
        }
        break;
    case AT_SET_CRTC_TIMING:                    /* SET_CRTC_TIMING_PARAMETERS */
        gw_av_set_timing(s, gw_mb8(s, 18), gw_mb16(s, 0), gw_mb16(s, 2), gw_mb16(s, 4), gw_mb16(s, 6),
                         gw_mb16(s, 8), gw_mb16(s, 10), gw_mb16(s, 12), gw_mb16(s, 14), gw_mb16(s, 16));
        break;
    case AT_SET_CRTC_DTD: {                     /* sizes, blankings, sync offsets and widths from the active end */
        int hs = gw_mb16(s, 0), hb = gw_mb16(s, 2), vs = gw_mb16(s, 4), vb = gw_mb16(s, 6);

        gw_av_set_timing(s, gw_mb8(s, 20), hs + hb, hs, hs + gw_mb16(s, 8), gw_mb16(s, 10), vs + vb, vs,
                         vs + gw_mb16(s, 12), gw_mb16(s, 14), gw_mb16(s, 16));
        break;
    }
    case AT_ENABLE_CRTC:                        /* ucCRTC, ucEnable */
        c = gw_mb8(s, 0);
        if (c < 2) {
            s->crtc[c].enabled = gw_mb8(s, 1) != 0;
            CREG(s, c, CRTC_CONTROL) = (CREG(s, c, CRTC_CONTROL) & ~1u) | (s->crtc[c].enabled ? 1 : 0);
            if (s->crtc[c].enabled) {
                s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
            }
        }
        break;
    case AT_ENABLE_MEMREQ:
        c = gw_mb8(s, 0);
        if (c < 2) {
            s->crtc[c].memreq = gw_mb8(s, 1) != 0;
        }
        break;
    case AT_BLANK_CRTC:                         /* ucCRTC, ucBlanking */
        c = gw_mb8(s, 0);
        if (c < 2) {
            s->crtc[c].blanked = gw_mb8(s, 1) != 0;
            CREG(s, c, CRTC_BLANK_CONTROL) = s->crtc[c].blanked ? 0x100 : 0;
        }
        break;
    case AT_SELECT_CRTC_SOURCE:                 /* v1: ucCRTC, ucDevice */
        if (gw_mb8(s, 1) == ATOM_DEVICE_CRT1_INDEX && gw_mb8(s, 0) < 2) {
            s->head[0].crtc = gw_mb8(s, 0);
        } else if (gw_mb8(s, 1) == ATOM_DEVICE_CRT2_INDEX && gw_mb8(s, 0) < 2) {
            s->head[1].crtc = gw_mb8(s, 0);
        }
        break;
    case AT_DAC1_OUTPUT:                        /* ucAction: 1 on, 0 off */
        s->head[0].dac_on = (gw_mb8(s, 0) & 1) != 0;
        break;
    case AT_DAC2_OUTPUT:
        s->head[1].dac_on = (gw_mb8(s, 0) & 1) != 0;
        break;
    case AT_DAC_LOAD_DETECTION:                 /* a colour CRT on DAC A */
        s->regs[(s->r600 ? R_R600_BIOS_0_SCRATCH : R_BIOS_0_SCRATCH) >> 2] |= ATOM_S0_CRT1_COLOR;
        break;
    case AT_COMPUTE_PLL: {                      /* v4: a clock (10 kHz) from the 3.6 GHz VCO: the
                                                 * divider's code in the top byte, the clock it gives */
        uint32_t clk = MAX(gw_av_reg(s, R_MBOX_DATA) & 0xffffff, 1);
        uint32_t did = MAX(DIV_ROUND_UP(360000 * 4, clk), 8), div4;     /* quarters below 40h */

        if (did >= 0x40) {
            did = MIN(0x40 + DIV_ROUND_UP(did - 0x40, 2), 0x7f);
        }
        div4 = did < 0x40 ? did : 0x40 + (did - 0x40) * 2;
        s->regs[R_MBOX_DATA >> 2] = did << 24 | (360000 * 4 / div4);
        break;
    }
    case AT_GET_ENGINE_CLOCK:
        s->regs[R_MBOX_DATA >> 2] = s->engine_clk;
        break;
    case AT_GET_MEMORY_CLOCK:
        s->regs[R_MBOX_DATA >> 2] = s->memory_clk;
        break;
    case AT_SET_ENGINE_CLOCK:
        s->engine_clk = gw_av_reg(s, R_MBOX_DATA) & 0xffffff;
        break;
    case AT_SET_MEMORY_CLOCK:
        s->memory_clk = gw_av_reg(s, R_MBOX_DATA) & 0xffffff;
        break;
    }
    gw_av_switch_mode(s);
}

/* ---- DDC ------------------------------------------------------------------------ */

/* DDC1, DDC2: clock bit 0, data bit 8 of the MASK/A/EN/Y registers; a line
 * is low while its output is enabled with A 0 */
static void gw_av_ddc(GWAvivoState *s, int n)
{
    GWAvHead *q = &s->head[n];
    uint32_t a = gw_av_reg(s, R_DC_GPIO_DDC1_A + n * R_DDC2), en = gw_av_reg(s, R_DC_GPIO_DDC1_EN + n * R_DDC2);
    bool c = (en & 1) ? !!(a & 1) : true;
    bool d = (en & 0x100) ? !!(a & 0x100) : true;

    if (n < (int)s->heads) {
        bitbang_i2c_set(&q->bbi2c, BITBANG_I2C_SCL, c);
        d = bitbang_i2c_set(&q->bbi2c, BITBANG_I2C_SDA, d);
    }
    q->ddc_sda = d;
    q->ddc_scl = c;
}

/* ---- registers ---------------------------------------------------------------- */

/* DCE 4 (Evergreen): the display registers of the first two CRTCs (C00h
 * apart) as the AVIVO D1 and D2 registers the model keeps */
#define R_EG_CRTC1              0xc00
#define R_EG_INT_MASK           0x6b40
#define R_EG_LUT_RW_INDEX       0x69e4
#define R_EG_LUT_30_COLOR       0x69f0
#define R_EG_DISP_INT_STATUS    0x60f4  /* and _CONTINUE: D2 */

static const struct { uint16_t eg, av; } gw_eg_map[] = {
    { 0x6800, GRPH_ENABLE }, { 0x6804, GRPH_CONTROL }, { 0x6810, GRPH_PRIMARY },
    { 0x6818, GRPH_PITCH }, { 0x6824, GRPH_OFFSET_X }, { 0x6828, GRPH_OFFSET_Y },
    { 0x682c, GRPH_X_START }, { 0x6830, GRPH_Y_START }, { 0x6834, GRPH_X_END },
    { 0x6838, GRPH_Y_END }, { 0x6844, GRPH_UPDATE },
    { 0x6998, CUR_CONTROL }, { 0x699c, CUR_SURFACE }, { 0x69a0, CUR_SIZE },
    { 0x69a8, CUR_POSITION }, { 0x69ac, CUR_HOT_SPOT },
    { 0x6bbc, MODE_VBLANK_STATUS },
    { 0x6d70, MODE_VIEWPORT_START }, { 0x6d74, MODE_VIEWPORT_SIZE },
    { 0x6e34, CRTC_V_BLANK }, { 0x6e70, CRTC_CONTROL }, { 0x6e74, CRTC_BLANK_CONTROL },
    { 0x6e8c, CRTC_STATUS }, { 0x6e90, CRTC_STATUS_POSITION }, { 0x6e98, CRTC_FRAME_COUNT },
};

static bool gw_eg_xlate(hwaddr r, hwaddr *lr)
{
    int c;
    size_t i;

    for (c = 0; c < 2; c++) {
        hwaddr q = r - c * R_EG_CRTC1;

        for (i = 0; i < ARRAY_SIZE(gw_eg_map); i++) {
            if (q == gw_eg_map[i].eg) {
                *lr = R_CRTC(c) + gw_eg_map[i].av;
                return true;
            }
        }
    }
    return false;
}

static uint32_t gw_av_read32(GWAvivoState *s, hwaddr r)
{
    int c, h;

    r &= 0x3fffc;
    if (s->gen >= 8) {                          /* DCE 4 */
        hwaddr lr;

        if (gw_eg_xlate(r, &lr)) {
            r = lr;
        } else {
            for (c = 0; c < 2; c++) {
                if (r == R_EG_INT_MASK + c * R_EG_CRTC1) {
                    return (gw_av_reg(s, R_DXMODE_INT_MASK) & (c ? 0x100 : 1)) ? 1 : 0;
                }
                if (r == R_EG_LUT_RW_INDEX + c * R_EG_CRTC1) {
                    return s->eg_lut_idx[c];
                }
            }
            if (r == R_EG_DISP_INT_STATUS || r == R_EG_DISP_INT_STATUS + 4) {
                c = r != R_EG_DISP_INT_STATUS;      /* LB_Dx_VBLANK_INTERRUPT */
                return (CREG(s, c, MODE_VBLANK_STATUS) & 1) ? 8 : 0;
            }
            if (r == R_R600_CONFIG_MEMSIZE) {   /* in MB; the Fusion chips before Trinity: bytes */
                return s->gen == 8 && s->igp ? s->vga.vram_size : s->vga.vram_size >> 20;
            }
            if (r >= 0x6000 && r < 0x7e00) {
                return s->eg_raw[(r - 0x6000) >> 2];
            }
        }
    }
    if (s->r600) {
        switch (r) {
        case R_R600_CONFIG_MEMSIZE:
            return s->vga.vram_size;
        case R_R600_RAMCFG:                     /* 32-bit channels */
            return 0;
        case R_R600_CHMAP:                      /* two channels: 64 bits */
            return 1u << 12;
        case R_R600_SRBM_STATUS:                /* idle */
        case R_R600_GRBM_STATUS:
        case R_R600_GRBM_STATUS2:
        case R_R600_CP_STAT:
            return 0;
        case R_R600_DMA_STATUS:                 /* DMA_IDLE */
        case R_R600_DMA_STATUS + R_DMA1:
            return 1;
        case R_FUS_RAMCFG:
            return 0;
        case R_NI_MC_SEQ_SUP_CNTL:              /* the video BIOS has started the memory */
            return s->gen >= 9 || s->dce >= 50 ? gw_av_reg(s, r) | 1 : gw_av_reg(s, r);
        case R_SI_MC_SEQ_TRAIN:
            return s->gen >= 10 ? 0xc0000000u : gw_av_reg(s, r);
        case 0x0ca0: case 0x0cc0: case 0x0ce0: case 0x0d00: case 0x0d20: case 0x0d40:
            /* PIPEn_DMIF_BUFFER_CONTROL: DMIF_BUFFERS_ALLOCATED_COMPLETED */
            return gw_av_reg(s, r) | (s->dce >= 41 ? 1u << 4 : 0);
        case R_FUS_CG_DCLK_STATUS:              /* the clock asked for is there */
        case R_FUS_CG_VCLK_STATUS:
            return s->igp && s->gen >= 8 ? 1 : gw_av_reg(s, r);
        case R_RS780_MC_DATA:
            return s->igp && s->gen == 6 ? s->rs780_mc[gw_av_reg(s, R_RS780_MC_INDEX) & 0x1ff] : gw_av_reg(s, r);
        case R_NI_CP_RB1_RPTR:
            return s->gen >= 9 ? s->cp1_rptr : gw_av_reg(s, r);
        case R_NI_CP_RB2_RPTR:
            return s->gen >= 9 ? s->cp2_rptr : gw_av_reg(s, r);
        case R_VCE_STATUS:                      /* VCPU_REPORT_FW_LOADED */
            return s->gen >= 9 ? 2 : gw_av_reg(s, r);
        case R_VCE_FW_REG_STATUS:               /* done, passed */
            return s->gen >= 9 ? (1u << 11) | (1u << 3) : gw_av_reg(s, r);
        case R_R600_CP_RB_RPTR:
            return s->cp_rptr;
        case R_R600_IH_RB_WPTR:
            return s->ih_wptr;
        case R_R600_CG_UPLL_FUNC_CNTL:          /* UPLL_CTLREQ: acknowledged */
        case R_R700_CG_UPLL_FUNC_CNTL:
        case R_SI_CG_UPLL_FUNC_CNTL: {
            uint32_t v = gw_av_reg(s, r);

            if (r != (s->gen >= 10 ? R_SI_CG_UPLL_FUNC_CNTL : s->gen >= 7 ? R_R700_CG_UPLL_FUNC_CNTL :
                      R_R600_CG_UPLL_FUNC_CNTL)) {
                return v;
            }

            return (v & 8) ? v | 0xc0000000u : v & ~0xc0000000u;
        }
        case R_UVD_STATUS:                      /* the VCPU runs */
            return 2;
        case R_CONFIG_MEMSIZE:                  /* R500 registers that are not there */
        case R_RBBM_STATUS:
            return 0;
        }
    }
    switch (r) {
    case R_MM_INDEX:
        return s->mm_index;
    case R_MM_DATA:
        if (s->mm_index & 0x80000000u) {
            uint32_t a = s->mm_index & 0x7ffffffc;

            return a + 4 <= s->vga.vram_size ? ldl_le_p(s->vga.vram_ptr + a) : ~0u;
        }
        return s->mm_index >= 8 ? gw_av_read32(s, s->mm_index & 0x3fffc) : 0;
    case R_CLOCK_CNTL_DATA:
        return s->pll[gw_av_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f];
    case R_PCIE_DATA:
        return s->pcie[gw_av_reg(s, R_PCIE_INDEX) & 0xff];
    case R_MC_IND_DATA: {
        uint32_t i = gw_av_reg(s, R_MC_IND_INDEX) & 0x3f;

        return i == MC_STATUS ? (s->mc[i] | (1u << 4)) : s->mc[i];   /* the memory controller is idle */
    }
    case R_CONFIG_MEMSIZE:
        return s->vga.vram_size;
    case R_CONFIG_APER_SIZE:                    /* each of the BAR's two apertures: half of it */
        return memory_region_size(&s->fb_bar) / 2;
    case R_RBBM_STATUS:
        return 0x40;                            /* idle, 64 free FIFO entries */
    case R_DC_GPIO_DDC1_Y:
    case R_DC_GPIO_DDC1_Y + R_DDC2:
        c = r != R_DC_GPIO_DDC1_Y;
        return (s->head[c].ddc_scl ? 1 : 0) | (s->head[c].ddc_sda ? 0x100 : 0);
    }
    for (c = 0; c < 2; c++) {
        if (r == R_CRTC(c) + CRTC_STATUS_POSITION) {
            int v = gw_av_vline(s, c, &h);

            return (v & 0x1fff) | (h & 0x1fff) << 16;
        }
        if (r == R_CRTC(c) + CRTC_STATUS) {     /* bit 0: in the vertical blank */
            return gw_av_vline(s, c, NULL) >= gw_av_vdisp(s, c);
        }
        if (r == R_CRTC(c) + GRPH_UPDATE) {     /* no surface update ever pending */
            return CREG(s, c, GRPH_UPDATE) & ~(1u << 2);
        }
    }
    return gw_av_reg(s, r);
}

static void gw_av_write32(GWAvivoState *s, hwaddr r, uint32_t val, uint32_t mask)
{
    uint32_t *p;
    int c;

    r &= 0x3fffc;
    if (s->gen >= 8) {                          /* DCE 4 */
        hwaddr lr;

        if (gw_eg_xlate(r, &lr)) {
            r = lr;
        } else {
            for (c = 0; c < 2; c++) {
                if (r == R_EG_INT_MASK + c * R_EG_CRTC1) {
                    uint32_t *m = &s->regs[R_DXMODE_INT_MASK >> 2], bit = c ? 0x100 : 1;

                    *m = (val & mask & 1) ? (*m | bit) : (*m & ~bit);
                    gw_av_update_irq(s);
                    return;
                }
                if (r == R_EG_LUT_RW_INDEX + c * R_EG_CRTC1) {
                    s->eg_lut_idx[c] = val & 0xff;
                    return;
                }
                if (r == R_EG_LUT_30_COLOR + c * R_EG_CRTC1) {
                    s->crtc[c].lut[s->eg_lut_idx[c]] = val & 0x3fffffff;
                    s->eg_lut_idx[c] = (s->eg_lut_idx[c] + 1) & 0xff;
                    return;
                }
            }
            if (r >= 0x6000 && r < 0x7e00) {
                uint32_t *q = &s->eg_raw[(r - 0x6000) >> 2];

                *q = (*q & ~mask) | (val & mask);
                return;
            }
        }
    }
    p = &s->regs[r >> 2];
    switch (r) {
    case R_MM_INDEX:
        s->mm_index = (s->mm_index & ~mask) | (val & mask);
        return;
    case R_MM_DATA:
        if (s->mm_index & 0x80000000u) {
            uint32_t a = s->mm_index & 0x7ffffffc;

            if (a + 4 <= s->vga.vram_size) {
                stl_le_p(s->vga.vram_ptr + a, (ldl_le_p(s->vga.vram_ptr + a) & ~mask) | (val & mask));
                memory_region_set_dirty(&s->vga.vram, a, 4);
            }
        } else if (s->mm_index >= 8) {
            gw_av_write32(s, s->mm_index & 0x3fffc, val, mask);
        }
        return;
    case R_CLOCK_CNTL_DATA:
        if (gw_av_reg(s, R_CLOCK_CNTL_INDEX) & 0x80) {
            uint32_t *q = &s->pll[gw_av_reg(s, R_CLOCK_CNTL_INDEX) & 0x3f];

            *q = (*q & ~mask) | (val & mask);
        }
        return;
    case R_PCIE_DATA: {
        uint32_t *q = &s->pcie[gw_av_reg(s, R_PCIE_INDEX) & 0xff];

        *q = (*q & ~mask) | (val & mask);
        return;
    }
    case R_MC_IND_DATA:
        if (gw_av_reg(s, R_MC_IND_INDEX) & 0x800000) {     /* MC_IND_WR_EN */
            uint32_t *q = &s->mc[gw_av_reg(s, R_MC_IND_INDEX) & 0x3f];

            *q = (*q & ~mask) | (val & mask);
            gw_av_switch_mode(s);
        }
        return;
    case R_GEN_INT_STATUS:                      /* write 1 to clear */
        *p &= ~(val & mask);
        gw_av_update_irq(s);
        return;
    case R_MBOX_CMD:
        *p = (*p & ~mask) | (val & mask);
        gw_av_atom_cmd(s, *p);
        return;
    case R_R600_VM_REQ_RESP:                    /* a TLB request: done at once */
        if (s->r600) {
            *p = (val & mask & 0xf) ? 1u << 4 : 0;
            return;
        }
        break;
    case R_R600_CP_RB_WPTR:
    case R_R600_CP_ME_CNTL:
        *p = (*p & ~mask) | (val & mask);
        if (s->gen >= 9 && r == R_R600_CP_RB_WPTR && (gw_av_reg(s, R_R600_CP_RB_CNTL) & (1u << 31))) {
            s->cp_rptr = *p;                    /* RB_RPTR_WR_ENA: from the start (SI writes no RPTR) */
        }
        gw_r6_cp_kick(s, 0);
        if (s->gen >= 9 && r == R_R600_CP_ME_CNTL) {
            gw_r6_cp_kick(s, 1);
            gw_r6_cp_kick(s, 2);
        }
        return;
    case R_NI_CP_RB1_WPTR:
    case R_NI_CP_RB2_WPTR:
        *p = (*p & ~mask) | (val & mask);
        if (s->gen >= 9) {
            int ring = r == R_NI_CP_RB1_WPTR ? 1 : 2;

            if (gw_av_reg(s, ring == 1 ? R_NI_CP_RB1_CNTL : R_NI_CP_RB2_CNTL) & (1u << 31)) {
                *(ring == 1 ? &s->cp1_rptr : &s->cp2_rptr) = *p;
            }
            gw_r6_cp_kick(s, ring);
        }
        return;
    case R_R600_CP_RB_RPTR:                     /* Cayman writes the read pointers themselves */
        if (s->gen >= 9) {
            s->cp_rptr = val & mask;
            return;
        }
        break;
    case R_NI_CP_RB1_RPTR:
        if (s->gen >= 9) {
            s->cp1_rptr = val & mask;
            return;
        }
        break;
    case R_NI_CP_RB2_RPTR:
        if (s->gen >= 9) {
            s->cp2_rptr = val & mask;
            return;
        }
        break;
    case R_NI_CP_INT_STATUS_RING0:
    case R_NI_CP_INT_STATUS_RING0 + 4:
    case R_NI_CP_INT_STATUS_RING0 + 8:
        if (s->gen >= 9 && (val & mask & (1u << 31))) {
            gw_r6_cp_int(s, 176);
        }
        return;
    case R_VCE_RB_WPTR:
    case R_VCE_RB_WPTR2:
        *p = (*p & ~mask) | (val & mask);
        if (s->gen >= 9) {
            gw_ni_vce_kick(s, r);
        }
        return;
    case R_RS780_MC_DATA:
        if (s->igp && s->gen == 6 && (gw_av_reg(s, R_RS780_MC_INDEX) & 0x200)) {    /* MC_IND_WR_EN */
            s->rs780_mc[gw_av_reg(s, R_RS780_MC_INDEX) & 0x1ff] = val;
        }
        return;
    case R_R600_CP_RB_RPTR_WR:
        *p = (*p & ~mask) | (val & mask);
        if (gw_av_reg(s, R_R600_CP_RB_CNTL) & (1u << 31)) {   /* RB_RPTR_WR_ENA */
            s->cp_rptr = *p;
        }
        return;
    case R_R600_GRBM_SOFT_RESET:
        *p = (*p & ~mask) | (val & mask);
        if (s->r600 && (*p & 1)) {              /* SOFT_RESET_CP */
            s->cp_rptr = s->cp1_rptr = s->cp2_rptr = 0;
        }
        return;
    case R_R600_CP_INT_STATUS:
        if (s->r600 && (val & mask & (1u << 31))) {   /* RB_INT_STAT: an interrupt from the ring */
            gw_r6_cp_int(s, 176);
        }
        return;
    case R_R600_IH_RB_RPTR:
    case R_R600_IH_CNTL:
        *p = (*p & ~mask) | (val & mask);
        gw_av_update_irq(s);
        return;
    case R_R600_IH_RB_CNTL:
        *p = (*p & ~mask) | (val & mask);
        if (*p & (1u << 31)) {                  /* IH_WPTR_OVERFLOW_CLEAR */
            *p &= ~(1u << 31);
        }
        gw_av_update_irq(s);
        return;
    case R_R600_IH_RB_WPTR:
        s->ih_wptr = val & mask & ~0xfu;
        return;
    case R_UVD_RBC_RB_WPTR:
        *p = (*p & ~mask) | (val & mask);
        if (s->r600) {
            gw_r6_uvd_kick(s);
        }
        return;
    case R_DMA_RB_WPTR:
    case R_DMA_RB_CNTL:
        *p = (*p & ~mask) | (val & mask);
        if (s->r600) {
            gw_r6_dma_kick(s, 0);
        }
        return;
    case R_DMA_RB_WPTR + R_DMA1:
    case R_DMA_RB_CNTL + R_DMA1:
        *p = (*p & ~mask) | (val & mask);
        if (s->gen >= 9) {
            gw_r6_dma_kick(s, 1);
        }
        return;
    case R_DC_LUT_RW_INDEX:
        *p = (*p & ~mask) | (val & mask);
        return;
    case R_DC_LUT_30_COLOR: {                   /* the selected CRTC's LUT, the index advancing */
        int i = gw_av_reg(s, R_DC_LUT_RW_INDEX) & 0xff;

        s->crtc[gw_av_reg(s, R_DC_LUT_RW_SELECT) & 1].lut[i] = val & 0x3fffffff;
        s->regs[R_DC_LUT_RW_INDEX >> 2] = (i + 1) & 0xff;
        return;
    }
    }
    *p = (*p & ~mask) | (val & mask);
    if (s->r600 && r >= R_R600_SCRATCH_REG0 && r < R_R600_SCRATCH_REG0 + 32) {
        gw_r6_scratch(s, r);
    }
    for (c = 0; c < 2; c++) {
        if (r == R_CRTC(c) + MODE_VBLANK_STATUS && (val & mask & (1u << 4))) {
            *p &= ~0x11u;                       /* ACK: the vblank seen */
            gw_av_update_irq(s);
        }
    }
    if (r == R_DXMODE_INT_MASK || r == R_GEN_INT_CNTL) {
        gw_av_update_irq(s);
    }
    if (r == R_DC_GPIO_DDC1_A || r == R_DC_GPIO_DDC1_EN || r == R_DC_GPIO_DDC1_MASK) {
        gw_av_ddc(s, 0);
    }
    if (r == R_DC_GPIO_DDC1_A + R_DDC2 || r == R_DC_GPIO_DDC1_EN + R_DDC2 || r == R_DC_GPIO_DDC1_MASK + R_DDC2) {
        gw_av_ddc(s, 1);
    }
    if ((r >= 0x6000 && r < 0x7000) || r == R_D1VGA_CONTROL || r == R_D2VGA_CONTROL ||
        (s->r600 && r == s->reg_fbloc)) {
        gw_av_switch_mode(s);
    }
}

static uint64_t gw_av_read(GWAvivoState *s, hwaddr addr, unsigned size)
{
    uint32_t v = gw_av_read32(s, addr & ~3);

    return extract32(v, (addr & 3) * 8, MIN(size * 8, 32 - (addr & 3) * 8));
}

static void gw_av_write(GWAvivoState *s, hwaddr addr, uint64_t val, unsigned size)
{
    unsigned sh = (addr & 3) * 8;
    uint32_t mask = (size >= 4 ? 0xffffffffu : ((1u << (size * 8)) - 1)) << sh;

    gw_av_write32(s, addr & ~3, (uint32_t)(val << sh), mask);
}

static uint64_t gw_av_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_av_read(opaque, addr, size);
}

static void gw_av_mmio_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_av_write(opaque, addr, val, size);
}

static const MemoryRegionOps gw_av_mmio_ops = {
    .read = gw_av_mmio_read,
    .write = gw_av_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static uint64_t gw_av_io_read(void *opaque, hwaddr addr, unsigned size)
{
    return gw_av_read(opaque, addr & 0xff, size);
}

static void gw_av_io_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    gw_av_write(opaque, addr & 0xff, val, size);
}

static const MemoryRegionOps gw_av_io_ops = {
    .read = gw_av_io_read,
    .write = gw_av_io_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* ---- device --------------------------------------------------------------------- */

/* the chips: R500, then the R600 family (DCE 2: RV610; DCE 3: RV620) */
static const struct {
    const char *name;
    uint16_t dev_id;
    int gen, dce;
    bool igp;                                   /* its memory is a part of the computer's */
    const char *rom;                            /* test/qemu/MKVGA.PY */
} gw_av_models[] = {
    { "x1300", 0x7142, 5, 10, false, "vgabios-gwavivo7142.bin" },   /* Radeon X1300 (RV515) */
    { "hd2400", 0x94c3, 6, 20, false, "vgabios-gwavivo94c3.bin" },  /* Radeon HD 2400 PRO (RV610) */
    { "hd3450", 0x95c5, 6, 30, false, "vgabios-gwavivo95c5.bin" },  /* Radeon HD 3450 (RV620) */
    { "hd3200", 0x9610, 6, 30, true, "vgabios-gwavivo9610.bin" },   /* Radeon HD 3200 (RS780) */
    { "hd4250", 0x9715, 6, 30, true, "vgabios-gwavivo9715.bin" },   /* Radeon HD 4250 (RS880) */
    { "hd4350", 0x954f, 7, 32, false, "vgabios-gwavivo954f.bin" },  /* Radeon HD 4350 (RV710) */
    { "hd5450", 0x68f9, 8, 40, false, "vgabios-gwavivo68f9.bin" },  /* Radeon HD 5450 (Cedar) */
    { "hd6310", 0x9802, 8, 41, true, "vgabios-gwavivo9802.bin" },   /* Radeon HD 6310 (Palm) */
    { "hd6550d", 0x9640, 8, 41, true, "vgabios-gwavivo9640.bin" },  /* Radeon HD 6550D (Sumo) */
    { "hd6370d", 0x9644, 8, 41, true, "vgabios-gwavivo9644.bin" },  /* Radeon HD 6410D (Sumo2) */
    { "hd6450", 0x6779, 8, 50, false, "vgabios-gwavivo6779.bin" },  /* Radeon HD 6450 (Caicos) */
    { "hd6570", 0x6759, 8, 50, false, "vgabios-gwavivo6759.bin" },  /* Radeon HD 6570 (Turks) */
    { "hd6870", 0x6738, 8, 50, false, "vgabios-gwavivo6738.bin" },  /* Radeon HD 6870 (Barts) */
    { "hd6970", 0x6718, 9, 50, false, "vgabios-gwavivo6718.bin" },  /* Radeon HD 6970 (Cayman) */
    { "hd7660d", 0x9901, 9, 61, true, "vgabios-gwavivo9901.bin" },  /* Radeon HD 7660D (Trinity) */
    { "hd7750", 0x683f, 10, 60, false, "vgabios-gwavivo683f.bin" }, /* Radeon HD 7750 (Cape Verde) */
    { "hd7870", 0x6818, 10, 60, false, "vgabios-gwavivo6818.bin" }, /* Radeon HD 7870 (Pitcairn) */
    { "hd7970", 0x6798, 10, 60, false, "vgabios-gwavivo6798.bin" }, /* Radeon HD 7970 (Tahiti) */
    { "r7-240", 0x6613, 10, 64, false, "vgabios-gwavivo6613.bin" }, /* Radeon R7 240 (Oland) */
};

static void gw_av_realize(PCIDevice *dev, Error **errp)
{
    GWAvivoState *s = GW_AVIVO(dev);
    VGACommonState *vga = &s->vga;
    I2CBus *bus;
    int i, n, sum;
    size_t m;

    for (m = 0; m < ARRAY_SIZE(gw_av_models); m++) {
        if (!s->model || !strcmp(s->model, gw_av_models[m].name)) {
            break;
        }
    }
    if (m == ARRAY_SIZE(gw_av_models)) {
        GString *l = g_string_new(NULL);

        for (m = 0; m < ARRAY_SIZE(gw_av_models); m++) {
            g_string_append_printf(l, " %s", gw_av_models[m].name);
        }
        error_setg(errp, "gw-avivo: unknown model '%s' (of:%s)", s->model, l->str);
        g_string_free(l, true);
        return;
    }
    s->gen = gw_av_models[m].gen;
    s->dce = gw_av_models[m].dce;
    s->igp = gw_av_models[m].igp;
    s->r600 = s->gen >= 6;
    s->reg_fbloc = s->gen >= 7 ? R_R700_MC_FB_LOCATION : R_R600_MC_FB_LOCATION;
    s->reg_pt_base = s->gen >= 7 ? R_R700_VM_PT_BASE : R_R600_VM_PT_BASE;
    s->reg_pt_start = s->gen >= 7 ? R_R700_VM_PT_START : R_R600_VM_PT_START;
    s->reg_pt_end = s->gen >= 7 ? R_R700_VM_PT_END : R_R600_VM_PT_END;
    pci_set_word(dev->config + PCI_DEVICE_ID, gw_av_models[m].dev_id);
    if (!dev->romfile || !strcmp(dev->romfile, gw_av_models[0].rom)) {
        g_free(dev->romfile);
        dev->romfile = g_strdup(gw_av_models[m].rom);
    }
    if (vga->vram_size_mb < 64 || vga->vram_size_mb > 256 || (vga->vram_size_mb & (vga->vram_size_mb - 1))) {
        error_setg(errp, "gw-avivo: vgamem_mb must be 64, 128 or 256");
        return;
    }
    if (s->heads < 1 || s->heads > 2) {
        error_setg(errp, "gw-avivo: heads must be 1 or 2");
        return;
    }
    if (!vga_common_init(vga, OBJECT(s), errp)) {
        return;
    }
    vga_init(vga, OBJECT(s), pci_address_space(dev), pci_address_space_io(dev), true);
    vga->con = qemu_graphic_console_create(DEVICE(s), 0, &gw_av_gfx_ops, s);

    if (s->heads > 1) {
        s->con2 = qemu_graphic_console_create(DEVICE(s), 1, &gw_av_gfx2_ops, s);
        object_initialize_child(OBJECT(s), "edid2", &s->head[1].i2cddc, TYPE_I2CDDC);
    }

    /* a CRT on DAC A (and one on DAC B): QEMU's EDID with an analog input */
    for (n = 0; n < (int)s->heads; n++) {
        I2CDDCState *d = &s->head[n].i2cddc;
        uint8_t *edid = d->edid_blob;

        bus = i2c_init_bus(DEVICE(s), n ? "gw-avivo.ddc2" : "gw-avivo.ddc");
        bitbang_i2c_init(&s->head[n].bbi2c, bus);
        i2c_slave_set_address(I2C_SLAVE(d), 0x50);
        if (n) {                                /* another monitor than the first */
            d->edid_info.name = "GPUWIN CRT 2";
            d->edid_info.prefx = 1024;
            d->edid_info.prefy = 768;
        }
        qdev_realize(DEVICE(d), BUS(bus), &error_abort);
        edid[20] = 0x08;                        /* analog, 0.7 V, separate syncs */
        edid[24] = (edid[24] & ~0x18) | 0x08;   /* RGB colour display */
        for (i = sum = 0; i < 127; i++) {
            sum += edid[i];
        }
        edid[127] = (uint8_t)(256 - (sum & 0xff));
    }

    /* BAR0: the frame buffer, BAR1: 256 bytes of I/O, BAR2: 64 KB of registers */
    memory_region_init(&s->fb_bar, OBJECT(dev), "gw-avivo.aperture", vga->vram_size);
    memory_region_add_subregion(&s->fb_bar, 0, &vga->vram);
    memory_region_init_io(&s->io, OBJECT(dev), &gw_av_io_ops, s, "gw-avivo.io", 0x100);
    memory_region_init_io(&s->mmio, OBJECT(dev), &gw_av_mmio_ops, s, "gw-avivo.mmio",
                          s->gen >= 9 ? 0x40000 : s->gen >= 8 ? 0x20000 : 0x10000);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_MEM_PREFETCH, &s->fb_bar);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_IO, &s->io);
    pci_register_bar(dev, 2, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->mmio);
    dev->config[PCI_INTERRUPT_PIN] = 1;
    /* a PCI Express card on a PCIe bus (q35): radeon then uses the
     * on-chip PCIE GART */
    if (pci_bus_is_express(pci_get_bus(dev))) {
        if (pcie_endpoint_cap_init(dev, 0x80) < 0) {
            error_setg(errp, "gw-avivo: PCI Express capability");
            return;
        }
    } else {
        dev->cap_present &= ~QEMU_PCI_CAP_EXPRESS;
    }

    timer_init_ns(&s->vblank_timer, QEMU_CLOCK_VIRTUAL, gw_av_vblank, s);
}

static void gw_av_reset(DeviceState *d)
{
    GWAvivoState *s = GW_AVIVO(d);
    int c, i;

    vga_common_reset(&s->vga);
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->mc, 0, sizeof(s->mc));
    memset(s->pcie, 0, sizeof(s->pcie));
    memset(s->pll, 0, sizeof(s->pll));
    memset(s->crtc, 0, sizeof(s->crtc));
    s->mode = VGA_MODE;
    s->mm_index = 0;
    s->cp_rptr = s->cp1_rptr = s->cp2_rptr = 0;
    s->cp_ring = 0;
    s->vmid = 0;
    gw_si_reset(s);
    memset(s->rs780_mc, 0, sizeof(s->rs780_mc));
    s->cp_busy = false;
    s->ih_wptr = 0;
    s->regs[R_R600_CP_ME_CNTL >> 2] = 1u << 28;     /* the micro engine halted */
    s->engine_clk = 50000;
    s->memory_clk = 40000;
    /* what the video BIOS leaves: the memory at 0 in the chip's space,
     * the VGA core on D1, an identity LUT */
    s->mc[MC_FB_LOCATION] = ((s->vga.vram_size - 1) >> 16) << 16;
    if (s->r600) {
        s->regs[s->reg_fbloc >> 2] = ((s->vga.vram_size - 1) >> 24) << 16;
    }
    s->regs[R_D1VGA_CONTROL >> 2] = 1;
    s->regs[R_VGA_RENDER_CONTROL >> 2] = 0x00010000;   /* VGA_VSTATUS_CNTL */
    for (c = 0; c < 2; c++) {
        for (i = 0; i < 256; i++) {
            s->crtc[c].lut[i] = (i << 22) | (i << 12) | (i << 2);
        }
    }
    for (i = 0; i < 2; i++) {
        s->regs[(R_DC_GPIO_DDC1_Y + i * R_DDC2) >> 2] = 0x101;
        s->head[i].ddc_scl = s->head[i].ddc_sda = true;
        s->head[i].crtc = i;
        s->head[i].dac_on = !i;
        s->head[i].shown = false;
        s->head[i].w = 0;
    }
    s->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(&s->vblank_timer, s->frame_start + gw_av_frame_ns(s, 0));
}

static void gw_av_exit(PCIDevice *dev)
{
    GWAvivoState *s = GW_AVIVO(dev);

    timer_del(&s->vblank_timer);
    qemu_graphic_console_close(s->vga.con);
    if (s->con2) {
        qemu_graphic_console_close(s->con2);
    }
}

static void gw_av_init(Object *o)
{
    GWAvivoState *s = GW_AVIVO(o);

    object_initialize_child(o, "edid", &s->head[0].i2cddc, TYPE_I2CDDC);
    /* a hybrid device: PCI Express on a PCIe bus (config space size) */
    PCI_DEVICE(o)->cap_present |= QEMU_PCI_CAP_EXPRESS;
}

static const Property gw_av_properties[] = {
    DEFINE_PROP_UINT32("vgamem_mb", GWAvivoState, vga.vram_size_mb, 128),
    DEFINE_PROP_STRING("model", GWAvivoState, model),
    DEFINE_PROP_UINT32("heads", GWAvivoState, heads, 1),
    DEFINE_PROP_BOOL("trace", GWAvivoState, trace3d, false),
    DEFINE_PROP_BOOL("trace_sh", GWAvivoState, trace_sh, false),
    DEFINE_PROP_BOOL("trace_tex", GWAvivoState, trace_tex, false),
};

static void gw_av_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, gw_av_reset);
    dc->vmsd = &gw_av_vmstate;
    device_class_set_props(dc, gw_av_properties);
    dc->hotpluggable = false;
    dc->desc = "ATI Radeon R500/R600 AVIVO (GPUWIN model)";
    set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);

    k->class_id = PCI_CLASS_DISPLAY_VGA;
    k->vendor_id = 0x1002;
    k->device_id = 0x7142;                      /* Radeon X1300 (RV515) */
    k->romfile = "vgabios-gwavivo7142.bin";     /* test/qemu/MKVGA.PY */
    k->realize = gw_av_realize;
    k->exit = gw_av_exit;
}

static const TypeInfo gw_av_info = {
    .name = TYPE_GW_AVIVO,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(GWAvivoState),
    .instance_init = gw_av_init,
    .class_init = gw_av_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { INTERFACE_PCIE_DEVICE },
        { },
    },
};

static void gw_av_register_types(void)
{
    type_register_static(&gw_av_info);
}

type_init(gw_av_register_types)
