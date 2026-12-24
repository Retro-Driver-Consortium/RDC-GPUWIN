/*
 * GPUWIN glue for i915 (Intel G33 and later).
 *
 * Linux finds the graphics stolen memory in an x86 early quirk, before PCI
 * drivers start (arch/x86/kernel/early-quirks.c), and i915 reads it from
 * intel_graphics_stolen_res. GPUWIN reads the same chipset registers right
 * before i915's probe, with the same table of chips and the same rules.
 * The 830M to 965GM stay with intelfb (GWINTELF.C): i915 takes the rest.
 *
 * Back to VGA text (i915 has no way back of its own): the display state
 * the video BIOS left (pipe timings, DPLLs, PIPECONF, the planes, the
 * analog port, VGACNTRL) and the VGA registers, fonts and palette are
 * saved right before the probe; restore turns the outputs off through
 * GWKMS and writes them back; before the next mode set the VGA plane and
 * what restore turned on go off again, as i915 left them (G33 and G4x;
 * Ironlake and later, with the display in the PCH, not yet).
 *
 * The frame buffer: GWKMS's buffer lies in system memory pages; the glue
 * maps it through the GTT aperture (the GGTT binding the display uses), so
 * that front-ends get one physical range and the CPU writes it
 * write-combined, as i915's own fbdev does.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <linux/pci.h>
#include <drm/intel/pciids.h>
#include <drm/intel/i915_drm.h>
#include <linux/fb.h>
#include <video/vga.h>
#include <drm/drm_gem.h>
#include "i915_drv.h"
#include "i915_gem.h"
#include "i915_vma.h"
#include "gt/intel_gt.h"
#include "gem/i915_gem_object.h"
#include "gem/i915_gem_lmem.h"
#include "intel_memory_region.h"
#include "gt/intel_engine.h"
#include "gt/intel_context.h"
#include "gt/intel_ring.h"
#include "gt/intel_gpu_commands.h"
#include "i915_request.h"
#include "../../../COMMON/CORE/GWGLUE.H"
#include "../../../COMMON/CORE/GWKMS.H"
#include "../../../COMMON/GWOS/GWOS.H"

struct resource intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);

#define GW_MB(x) ((resource_size_t)(x) << 20)

static u32 gw_cfg32(unsigned int bus, unsigned int slot, unsigned int fn, unsigned int off)
{
	gw_u32 v = 0;

	gwos_pci_read(bus, slot, fn, off, 4, &v);
	return v;
}

static u16 gw_cfg16(unsigned int bus, unsigned int slot, unsigned int fn, unsigned int off)
{
	gw_u32 v = 0;

	gwos_pci_read(bus, slot, fn, off, 2, &v);
	return (u16)v;
}

struct gw_i915_early {
	resource_size_t (*size)(struct pci_dev *p);
	resource_size_t (*base)(struct pci_dev *p);
};

static resource_size_t gw_gen3_size(struct pci_dev *p)
{
	u16 gms = gw_cfg16(0, 0, 0, I830_GMCH_CTRL) & I855_GMCH_GMS_MASK;

	(void)p;
	switch (gms) {
	case I855_GMCH_GMS_STOLEN_1M: return GW_MB(1);
	case I855_GMCH_GMS_STOLEN_4M: return GW_MB(4);
	case I855_GMCH_GMS_STOLEN_8M: return GW_MB(8);
	case I855_GMCH_GMS_STOLEN_16M: return GW_MB(16);
	case I855_GMCH_GMS_STOLEN_32M: return GW_MB(32);
	case I915_GMCH_GMS_STOLEN_48M: return GW_MB(48);
	case I915_GMCH_GMS_STOLEN_64M: return GW_MB(64);
	case G33_GMCH_GMS_STOLEN_128M: return GW_MB(128);
	case G33_GMCH_GMS_STOLEN_256M: return GW_MB(256);
	case INTEL_GMCH_GMS_STOLEN_96M: return GW_MB(96);
	case INTEL_GMCH_GMS_STOLEN_160M: return GW_MB(160);
	case INTEL_GMCH_GMS_STOLEN_224M: return GW_MB(224);
	case INTEL_GMCH_GMS_STOLEN_352M: return GW_MB(352);
	}
	return 0;
}

static resource_size_t gw_gen3_base(struct pci_dev *p)
{
	return gw_cfg32(p->bus->number, PCI_SLOT(p->devfn), PCI_FUNC(p->devfn), INTEL_BSM) & INTEL_BSM_MASK;
}

static resource_size_t gw_gen11_base(struct pci_dev *p)
{
	unsigned int b = p->bus->number, s = PCI_SLOT(p->devfn), f = PCI_FUNC(p->devfn);

	return (gw_cfg32(b, s, f, INTEL_GEN11_BSM_DW0) & INTEL_BSM_MASK) |
	       (resource_size_t)gw_cfg32(b, s, f, INTEL_GEN11_BSM_DW1) << 32;
}

static u16 gw_snb_ctrl(struct pci_dev *p)
{
	return gw_cfg16(p->bus->number, PCI_SLOT(p->devfn), PCI_FUNC(p->devfn), SNB_GMCH_CTRL);
}

static resource_size_t gw_gen6_size(struct pci_dev *p)
{
	return ((gw_snb_ctrl(p) >> SNB_GMCH_GMS_SHIFT) & SNB_GMCH_GMS_MASK) * GW_MB(32);
}

static resource_size_t gw_gen8_size(struct pci_dev *p)
{
	return ((gw_snb_ctrl(p) >> BDW_GMCH_GMS_SHIFT) & BDW_GMCH_GMS_MASK) * GW_MB(32);
}

static resource_size_t gw_chv_size(struct pci_dev *p)
{
	u16 gms = (gw_snb_ctrl(p) >> SNB_GMCH_GMS_SHIFT) & SNB_GMCH_GMS_MASK;

	if (gms < 0x11)
		return gms * GW_MB(32);
	if (gms < 0x17)
		return (gms - 0x11) * GW_MB(4) + GW_MB(8);
	return (gms - 0x17) * GW_MB(4) + GW_MB(36);
}

static resource_size_t gw_gen9_size(struct pci_dev *p)
{
	u16 gms = (gw_snb_ctrl(p) >> BDW_GMCH_GMS_SHIFT) & BDW_GMCH_GMS_MASK;

	return gms < 0xf0 ? gms * GW_MB(32) : (gms - 0xf0) * GW_MB(4) + GW_MB(4);
}

static const struct gw_i915_early gw_gen3 = { gw_gen3_size, gw_gen3_base };
static const struct gw_i915_early gw_gen6 = { gw_gen6_size, gw_gen3_base };
static const struct gw_i915_early gw_gen8 = { gw_gen8_size, gw_gen3_base };
static const struct gw_i915_early gw_chv = { gw_chv_size, gw_gen3_base };
static const struct gw_i915_early gw_gen9 = { gw_gen9_size, gw_gen3_base };
static const struct gw_i915_early gw_gen11 = { gw_gen9_size, gw_gen11_base };

/* early-quirks.c's intel_early_ids, from G33 on (test builds that give
 * i915 the intelfb chips also list the 915G to 965GM, as Linux does) */
static const struct pci_device_id gw_i915_early_ids[] = {
#ifdef GW_I915_ALL
	INTEL_I915G_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_I915GM_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_I945G_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_I945GM_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_I965G_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_I965GM_IDS(INTEL_VGA_DEVICE, &gw_gen3),
#endif
	INTEL_VLV_IDS(INTEL_VGA_DEVICE, &gw_gen6),
	INTEL_PNV_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_G33_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_GM45_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_G45_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_ILK_IDS(INTEL_VGA_DEVICE, &gw_gen3),
	INTEL_SNB_IDS(INTEL_VGA_DEVICE, &gw_gen6),
	INTEL_IVB_IDS(INTEL_VGA_DEVICE, &gw_gen6),
	INTEL_HSW_IDS(INTEL_VGA_DEVICE, &gw_gen6),
	INTEL_BDW_IDS(INTEL_VGA_DEVICE, &gw_gen8),
	INTEL_CHV_IDS(INTEL_VGA_DEVICE, &gw_chv),
	INTEL_SKL_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_BXT_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_KBL_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_CFL_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_WHL_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_CML_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_GLK_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_CNL_IDS(INTEL_VGA_DEVICE, &gw_gen9),
	INTEL_ICL_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_EHL_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_JSL_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_TGL_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_RKL_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_ADLS_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_ADLP_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_ADLN_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_RPLS_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_RPLU_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	INTEL_RPLP_IDS(INTEL_VGA_DEVICE, &gw_gen11),
	{ }
};

/* the chips intelfb drives */
static const struct pci_device_id gw_i915_intelfb_ids[] = {
	INTEL_I830_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I845G_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I85X_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I865G_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I915G_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I915GM_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I945G_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I945GM_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I965G_IDS(INTEL_VGA_DEVICE, NULL),
	INTEL_I965GM_IDS(INTEL_VGA_DEVICE, NULL),
	{ }
};

/* ---- the display state the video BIOS left (G33, G4x) ------------------------ */

#define GW_VGACNTRL	0x71400
#define GW_VGA_DISABLE	0x80000000u
#define GW_ADPA		0x61100
#define GW_DPLL(p)	(0x06014 + (p) * 4)
#define GW_DPLL_MD(p)	(0x0601c + (p) * 4)
#define GW_FP0(p)	(0x06040 + (p) * 8)
#define GW_FP1(p)	(0x06044 + (p) * 8)
#define GW_TIMING(p, i)	(0x60000 + (p) * 0x1000 + (i) * 4)    /* HTOTAL to VSYNC, 0 to 5 */
#define GW_PIPESRC(p)	(0x6001c + (p) * 0x1000)
#define GW_PIPECONF(p)	(0x70008 + (p) * 0x1000)
#define GW_DSPCNTR(p)	(0x70180 + (p) * 0x1000)
#define GW_DSPBASE(p)	(0x70184 + (p) * 0x1000)
#define GW_DSPSURF(p)	(0x7019c + (p) * 0x1000)
/* Ironlake: the analog port, its DPLLs and the transcoders are in the PCH,
 * which the CPU's pipes feed over FDI */
#define GW_CPU_VGACNTRL	0x41000
#define GW_PCH_ADPA	0xe1100
#define GW_PCH_DPLL(p)	(0xc6014 + (p) * 4)
#define GW_PCH_FP0(p)	(0xc6040 + (p) * 8)
#define GW_PCH_FP1(p)	(0xc6044 + (p) * 8)
#define GW_FDI_TX(p)	(0x60100 + (p) * 0x1000)
#define GW_FDI_RX(p)	(0xf000c + (p) * 0x1000)
#define GW_TRANSCONF(p)	(0xf0008 + (p) * 0x1000)
#define GW_TRANS_TIMING(p, i) (0xe0000 + (p) * 0x1000 + (i) * 4)
#define GW_PCH_DPLL_SEL	0xc7000         /* Cougar Point */
/* Haswell: pipe A's transcoder sends FDI through DDI E (clocked by the
 * SPLL) to the Lynx Point transcoder A and DAC; the pixel clock is the
 * PCH's iCLKIP, programmed over the sideband (SBI) */
#define GW_PWR_WELL_BIOS 0x45400
#define GW_PWR_WELL_REQ	0x80000000u
#define GW_PWR_WELL_ON	0x40000000u
#define GW_DDI_FUNC_A	0x60400
#define GW_TRANS_CLK_A	0x46140
#define GW_PORT_CLK_E	0x46110
#define GW_SPLL_CTL	0x46020
#define GW_DDI_BUF_E	0x64400
#define GW_DP_TP_E	0x64440
#define GW_PIXCLK_GATE	0xc6020
#define GW_SBI_ADDR	0xc6000
#define GW_SBI_DATA	0xc6004
#define GW_SBI_CTL	0xc6008
#define GW_SSCCTL6	0x060c
#define GW_SSCDIVINTPHASE6 0x0600
#define GW_SSCAUXDIV6	0x0610
/* Skylake: DPLL_CTRL1/2 (modes, the DDIs' DPLLs), the DPLLs' enables and
 * HDMI dividers, the display buffer */
#define GW_DDI_BUF(port) (0x64000 + (port) * 0x100)
#define GW_DPLL_CTRL1	0x6c058
#define GW_DPLL_CTRL2	0x6c05c
#define GW_DPLL_STATUS	0x6c060
#define GW_DPLL_CFGCR1(id) (0x6c040 + ((id) - 1) * 8)
#define GW_DPLL_CFGCR2(id) (0x6c044 + ((id) - 1) * 8)
#define GW_DBUF_CTL	0x45008
#define GW_PLANE_STRIDE(p) (0x70188 + (p) * 0x1000)

#define GW_ICL_DPLL_EN(id) ((id) == 3 ? 0x46030 : 0x46010 + (id) * 4)   /* (3: Alder Lake S) */
#define GW_ICL_CFGCR0(id) (gw_i915_fw.tgl ? ((id) == 3 ? 0x1642c0 : 0x164284 + (id) * 8) : 0x164000 + (id) * 0x80)
#define GW_ICL_CFGCR1(id) (GW_ICL_CFGCR0(id) + 4)
#define GW_DPCLKA	0x164280
#define GW_DBUF_CTL_S2	0x44fe8		/* slice 1 */

/* Ice Lake: DPCLKA_CFGCR0's clock-off bit of a combo PHY (A, B, C) */
static u32 gw_icl_clk_off(int phy)
{
	return 1u << (phy == 0 ? 10 : phy == 1 ? 11 : 24);
}

/* Arc's PLL registers in i915's order: CP, DIV, FRACN1, FRACN2, SSCEN,
 * SSCSTEP, DIV2 */
static u32 gw_mpllb_reg(int phy, int i)
{
	static const u8 off[7] = { 0x00, 0x04, 0x08, 0x0c, 0x14, 0x18, 0x1c };

	return 0x168000 + phy * 0x1000 + off[i];
}

static u32 gw_dg2_pll_en(int phy)
{
	return phy == 3 ? 0x4601c : 0x46010 + phy * 4;
}

static u32 gw_skl_pll_reg(int id)
{
	return id == 0 ? 0x46010 : id == 1 ? 0x46014 : id == 2 ? 0x46040 : 0x46060;
}

static struct gw_i915_fw {
	struct pci_dev *pdev;
	void __iomem *mmio;
	int gen4, pch, cpt, ddi, skl, icl, tgl;
	int port, pll;
	int dg2;                /* Arc: the PHY's MPLLB registers */
	u32 mpllb[7];
	int phy, adls;          /* the DDI's combo PHY (its clock's bits) */
	u32 dpll_ctrl1, dpll_ctrl2, cfgcr1, cfgcr2, pll_ctl, stride;
	u32 dpll_sel;
	u32 ddi_func, trans_clk, port_clk, spll, ddi_buf, dp_tp, pixclk, ssc[3];   /* Haswell */
	struct vgastate vga;
	int saved;
	u32 dpll[2], dpll_md[2], fp0[2], fp1[2], timing[2][6], pipesrc[2], pipeconf[2], dspcntr[2];
	u32 adpa, vgacntrl;
	u32 fdi_tx[2], fdi_rx[2], transconf[2], trans_timing[2][6];     /* Ironlake */
} gw_i915_fw;

static u32 gw_rd(u32 r)
{
	return readl(gw_i915_fw.mmio + r);
}

static void gw_wr(u32 r, u32 v)
{
	writel(v, gw_i915_fw.mmio + r);
}

/* the chips with the display in the GMCH (G33, Pineview, G4x, and the 915
 * to 965 in test builds) */
static int gw_i915_gmch_display(struct pci_dev *pdev)
{
	static const struct pci_device_id ids[] = {
		INTEL_I915G_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I915GM_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I945G_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I945GM_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I965G_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I965GM_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_G33_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_PNV_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_GM45_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_G45_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	static const struct pci_device_id ilk[] = {
		INTEL_ILK_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Sandy Bridge and Ivy Bridge: the same path, the Cougar/Panther
	 * Point PCH picks each transcoder's DPLL */
	static const struct pci_device_id cpt[] = {
		INTEL_SNB_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_IVB_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	static const struct pci_device_id hsw[] = {
		INTEL_HSW_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_BDW_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Skylake to Comet Lake: no analog port; the BIOS's DDI (HDMI, DVI,
	 * DP) on a DPLL of its own */
	static const struct pci_device_id skl[] = {
		INTEL_SKL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_KBL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_CFL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_WHL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_CML_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Ice Lake, Jasper/Elkhart Lake: combo PHY DDIs on combo DPLLs
	 * (DPCLKA_CFGCR0) */
	static const struct pci_device_id icl[] = {
		INTEL_ICL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_EHL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_JSL_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Tiger Lake to Raptor Lake: the same combo PHY path; the DDI select (port + 1 in
	 * bits 27-30) and the DPLL dividers moved */
	static const struct pci_device_id tgl[] = {
		INTEL_TGL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_RKL_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_ADLS_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_ADLP_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_ADLN_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_RPLS_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_RPLU_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_RPLP_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_DG1_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Arc: DDIs A to D with SNPS PHYs, each with a PLL of its own */
	static const struct pci_device_id dg2[] = {
		INTEL_DG2_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_ATS_M_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	/* Alder and Raptor Lake S: the DDIs after A are TC1 to TC4 by name
	 * and combo PHYs B to E */
	static const struct pci_device_id adls[] = {
		INTEL_ADLS_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_RPLS_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};
	static const struct pci_device_id gen4[] = {
		INTEL_I965G_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_I965GM_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_GM45_IDS(INTEL_VGA_DEVICE, NULL),
		INTEL_G45_IDS(INTEL_VGA_DEVICE, NULL),
		{ }
	};

	gw_i915_fw.adls = pci_match_id(adls, pdev) != NULL;
	if (pci_match_id(dg2, pdev))
		return 13;
	if (pci_match_id(tgl, pdev))
		return 12;
	if (pci_match_id(icl, pdev))
		return 11;
	if (pci_match_id(skl, pdev))
		return 9;
	if (pci_match_id(hsw, pdev))
		return 7;
	if (pci_match_id(cpt, pdev))
		return 6;
	if (pci_match_id(ilk, pdev))
		return 5;
	if (!pci_match_id(ids, pdev))
		return -1;
	return pci_match_id(gen4, pdev) ? 4 : 3;
}

/* a Lynx Point sideband (iCLK) register; the transaction ends at once on
 * real chips too (microseconds) */
static int gw_sbi_wait(void)
{
	int t;

	for (t = 0; t < 1000 && (gw_rd(GW_SBI_CTL) & 1); t++)
		udelay(10);
	return gw_rd(GW_SBI_CTL) & 1 ? -ETIMEDOUT : 0;
}

static u32 gw_sbi_rd(u32 reg)
{
	if (gw_sbi_wait())
		return 0;
	gw_wr(GW_SBI_ADDR, reg << 16);
	gw_wr(GW_SBI_DATA, 0);
	gw_wr(GW_SBI_CTL, (6 << 8) | 1);        /* iCLK, CRRD, busy */
	if (gw_sbi_wait())
		return 0;
	return gw_rd(GW_SBI_DATA);
}

static void gw_sbi_wr(u32 reg, u32 v)
{
	if (gw_sbi_wait())
		return;
	gw_wr(GW_SBI_ADDR, reg << 16);
	gw_wr(GW_SBI_DATA, v);
	gw_wr(GW_SBI_CTL, (7 << 8) | 0x100 | 1);    /* iCLK, CRWR, write, busy */
	gw_sbi_wait();
}

static void gw_i915_save_display(struct pci_dev *pdev)
{
	struct gw_i915_fw *fw = &gw_i915_fw;
	int gen = gw_i915_gmch_display(pdev), p, i;

	if (fw->saved || gen < 0)
		return;
	fw->mmio = pci_iomap(pdev, 0, gen >= 11 ? 2 * 1024 * 1024 : gen >= 5 ? 1024 * 1024 : 512 * 1024);
	if (!fw->mmio)
		return;
	fw->pdev = pdev;
	fw->gen4 = gen >= 4;
	fw->pch = gen >= 5;
	fw->cpt = gen == 6;
	fw->ddi = gen == 7;
	fw->skl = gen == 9;
	fw->icl = gen >= 11;
	fw->tgl = gen >= 12;
	fw->dg2 = gen >= 13;
	if (fw->cpt)
		fw->dpll_sel = gw_rd(GW_PCH_DPLL_SEL);
	if (fw->skl) {
		fw->ddi_func = gw_rd(GW_DDI_FUNC_A);
		fw->port = (fw->ddi_func >> 28) & 7;
		fw->ddi_buf = gw_rd(GW_DDI_BUF(fw->port));
		fw->dpll_ctrl1 = gw_rd(GW_DPLL_CTRL1);
		fw->dpll_ctrl2 = gw_rd(GW_DPLL_CTRL2);
		fw->pll = (fw->dpll_ctrl2 >> (fw->port * 3 + 1)) & 3;
		fw->pll_ctl = gw_rd(gw_skl_pll_reg(fw->pll));
		if (fw->pll) {
			fw->cfgcr1 = gw_rd(GW_DPLL_CFGCR1(fw->pll));
			fw->cfgcr2 = gw_rd(GW_DPLL_CFGCR2(fw->pll));
		}
		fw->stride = gw_rd(GW_PLANE_STRIDE(0));
	}
	if (fw->icl) {
		fw->ddi_func = gw_rd(GW_DDI_FUNC_A);
		fw->port = fw->tgl ? (int)((fw->ddi_func >> 27) & 0xf) - 1 : (int)((fw->ddi_func >> 28) & 7);
		fw->phy = fw->adls && fw->port >= 3 ? fw->port - 2 : fw->port;
		if (fw->phy < 0 || fw->phy > 2)
			fw->port = fw->phy = 0; /* a Type-C DDI: not handled (combo PHYs A-C) */
		fw->ddi_buf = gw_rd(GW_DDI_BUF(fw->port));
	}
	if (fw->dg2) {
		fw->pll_ctl = gw_rd(gw_dg2_pll_en(fw->phy));
		for (i = 0; i < 7; i++)
			fw->mpllb[i] = gw_rd(gw_mpllb_reg(fw->phy, i));
		fw->stride = gw_rd(GW_PLANE_STRIDE(0));
	} else if (fw->icl) {
		fw->dpll_ctrl2 = gw_rd(GW_DPCLKA);
		fw->pll = (fw->dpll_ctrl2 >> (fw->phy * 2)) & 3;
		fw->pll_ctl = gw_rd(GW_ICL_DPLL_EN(fw->pll));
		fw->cfgcr1 = gw_rd(GW_ICL_CFGCR0(fw->pll));
		fw->cfgcr2 = gw_rd(GW_ICL_CFGCR1(fw->pll));
		fw->stride = gw_rd(GW_PLANE_STRIDE(0));
	}
	if (fw->ddi) {
		fw->ddi_func = gw_rd(GW_DDI_FUNC_A);
		fw->trans_clk = gw_rd(GW_TRANS_CLK_A);
		fw->port_clk = gw_rd(GW_PORT_CLK_E);
		fw->spll = gw_rd(GW_SPLL_CTL);
		fw->ddi_buf = gw_rd(GW_DDI_BUF_E);
		fw->dp_tp = gw_rd(GW_DP_TP_E);
		fw->pixclk = gw_rd(GW_PIXCLK_GATE);
		fw->ssc[0] = gw_sbi_rd(GW_SSCCTL6);
		fw->ssc[1] = gw_sbi_rd(GW_SSCDIVINTPHASE6);
		fw->ssc[2] = gw_sbi_rd(GW_SSCAUXDIV6);
	}
	for (p = 0; p < 2; p++) {
		if (fw->pch) {
			fw->dpll[p] = gw_rd(GW_PCH_DPLL(p));
			fw->fp0[p] = gw_rd(GW_PCH_FP0(p));
			fw->fp1[p] = gw_rd(GW_PCH_FP1(p));
			fw->fdi_tx[p] = gw_rd(GW_FDI_TX(p));
			fw->fdi_rx[p] = gw_rd(GW_FDI_RX(p));
			fw->transconf[p] = gw_rd(GW_TRANSCONF(p));
			for (i = 0; i < 6; i++)
				fw->trans_timing[p][i] = gw_rd(GW_TRANS_TIMING(p, i));
		} else {
			fw->dpll[p] = gw_rd(GW_DPLL(p));
			fw->dpll_md[p] = fw->gen4 ? gw_rd(GW_DPLL_MD(p)) : 0;
			fw->fp0[p] = gw_rd(GW_FP0(p));
			fw->fp1[p] = gw_rd(GW_FP1(p));
		}
		for (i = 0; i < 6; i++)
			fw->timing[p][i] = gw_rd(GW_TIMING(p, i));
		fw->pipesrc[p] = gw_rd(GW_PIPESRC(p));
		fw->pipeconf[p] = gw_rd(GW_PIPECONF(p));
		fw->dspcntr[p] = gw_rd(GW_DSPCNTR(p));
	}
	fw->adpa = gw_rd(fw->pch ? GW_PCH_ADPA : GW_ADPA);
	fw->vgacntrl = gw_rd(fw->pch ? GW_CPU_VGACNTRL : GW_VGACNTRL);
	memset(&fw->vga, 0, sizeof(fw->vga));
	fw->vga.flags = VGA_SAVE_MODE | VGA_SAVE_FONTS | VGA_SAVE_CMAP;
	fw->saved = save_vga(&fw->vga) == 0;
}

static int gw_i915_restore(struct fb_info *info)
{
	struct gw_i915_fw *fw = &gw_i915_fw;
	int p, i;

	if (!fw->saved || !info->device || to_pci_dev(info->device) != fw->pdev)
		return -ENODEV;
	gwkms_off(info);
	if (fw->icl) {
		/* Ice Lake: the power wells (main, AUX, DDI) and both display
		 * buffer slices, the combo DPLL (power, then lock), the DDI's
		 * clock, buffer, pipe */
		gw_wr(GW_PWR_WELL_BIOS, gw_rd(GW_PWR_WELL_BIOS) | 0xaaaaaaaau);
		gw_wr(0x45440, gw_rd(0x45440) | 0xaaaaaaaau);
		gw_wr(0x45450, gw_rd(0x45450) | 0xaaaaaaaau);
		for (i = 0; i < 20 && !(gw_rd(GW_PWR_WELL_BIOS) & GW_PWR_WELL_ON); i++)
			udelay(10);
		gw_wr(GW_DBUF_CTL, gw_rd(GW_DBUF_CTL) | 0x80000000u);
		gw_wr(GW_DBUF_CTL_S2, gw_rd(GW_DBUF_CTL_S2) | 0x80000000u);
		udelay(10);
		if (fw->dg2) {
			for (i = 0; i < 7; i++)
				gw_wr(gw_mpllb_reg(fw->phy, i), i == 1 ? fw->mpllb[i] & ~0x80000000u : fw->mpllb[i]);
			gw_wr(gw_dg2_pll_en(fw->phy), fw->pll_ctl | 0x80000000u);
			gw_wr(gw_mpllb_reg(fw->phy, 1), fw->mpllb[1] | 0x80000000u);    /* FORCE_EN */
			for (i = 0; i < 500 && !(gw_rd(gw_dg2_pll_en(fw->phy)) & (1u << 30)); i++)
				udelay(10);
		} else {
			gw_wr(GW_ICL_DPLL_EN(fw->pll), gw_rd(GW_ICL_DPLL_EN(fw->pll)) | (1u << 27));
			for (i = 0; i < 50 && !(gw_rd(GW_ICL_DPLL_EN(fw->pll)) & (1u << 26)); i++)
				udelay(10);
			gw_wr(GW_ICL_CFGCR0(fw->pll), fw->cfgcr1);
			gw_wr(GW_ICL_CFGCR1(fw->pll), fw->cfgcr2);
			gw_wr(GW_ICL_DPLL_EN(fw->pll), fw->pll_ctl | (1u << 27));
			for (i = 0; i < 50 && !(gw_rd(GW_ICL_DPLL_EN(fw->pll)) & (1u << 30)); i++)
				udelay(10);
			gw_wr(GW_DPCLKA, (gw_rd(GW_DPCLKA) & ~(3u << (fw->phy * 2))) | (fw->pll << (fw->phy * 2)));
			gw_wr(GW_DPCLKA, gw_rd(GW_DPCLKA) & ~gw_icl_clk_off(fw->phy));
		}
		gw_wr(GW_DDI_BUF(fw->port), fw->ddi_buf);
		for (i = 0; i < 6; i++)
			gw_wr(GW_TIMING(0, i), fw->timing[0][i]);
		gw_wr(GW_PIPESRC(0), fw->pipesrc[0]);
		gw_wr(GW_DDI_FUNC_A, fw->ddi_func);
		gw_wr(GW_PIPECONF(0), fw->pipeconf[0]);
		gw_wr(GW_PLANE_STRIDE(0), fw->stride);
		gw_wr(GW_DSPCNTR(0), fw->dspcntr[0]);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_CPU_VGACNTRL, fw->vgacntrl);
		gw_rd(GW_CPU_VGACNTRL);
		restore_vga(&fw->vga);
		return 0;
	}
	if (fw->skl) {
		/* Skylake: the power wells and display buffer (the BIOS's
		 * request), the DDI's DPLL, its clock, the DDI buffer, the
		 * pipe; DP links get trained again by the video BIOS's mode
		 * set the front-ends do next */
		gw_wr(GW_PWR_WELL_BIOS, gw_rd(GW_PWR_WELL_BIOS) | 0xaaaaaaaau);
		for (i = 0; i < 20 && !(gw_rd(GW_PWR_WELL_BIOS) & GW_PWR_WELL_ON); i++)
			udelay(10);
		gw_wr(GW_DBUF_CTL, gw_rd(GW_DBUF_CTL) | 0x80000000u);
		udelay(10);
		gw_wr(GW_DPLL_CTRL1, (gw_rd(GW_DPLL_CTRL1) & ~(0x3fu << (fw->pll * 6))) |
		      (fw->dpll_ctrl1 & (0x3fu << (fw->pll * 6))));
		if (fw->pll) {
			gw_wr(GW_DPLL_CFGCR1(fw->pll), fw->cfgcr1);
			gw_wr(GW_DPLL_CFGCR2(fw->pll), fw->cfgcr2);
		}
		gw_wr(gw_skl_pll_reg(fw->pll), fw->pll_ctl);
		for (i = 0; i < 50 && !(gw_rd(GW_DPLL_STATUS) & (1u << (fw->pll * 8))); i++)
			udelay(10);
		gw_wr(GW_DPLL_CTRL2, (gw_rd(GW_DPLL_CTRL2) & ~((7u << (fw->port * 3)) | (1u << (fw->port + 15)))) |
		      (fw->dpll_ctrl2 & ((7u << (fw->port * 3)) | (1u << (fw->port + 15)))));
		gw_wr(GW_DDI_BUF(fw->port), fw->ddi_buf);
		for (i = 0; i < 6; i++)
			gw_wr(GW_TIMING(0, i), fw->timing[0][i]);
		gw_wr(GW_PIPESRC(0), fw->pipesrc[0]);
		gw_wr(GW_DDI_FUNC_A, fw->ddi_func);
		gw_wr(GW_PIPECONF(0), fw->pipeconf[0]);
		gw_wr(GW_PLANE_STRIDE(0), fw->stride);
		gw_wr(GW_DSPCNTR(0), fw->dspcntr[0]);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_CPU_VGACNTRL, fw->vgacntrl);
		gw_rd(GW_CPU_VGACNTRL);
		restore_vga(&fw->vga);
		return 0;
	}
	if (fw->ddi) {
		/* Haswell: the display power well (the BIOS's request), iCLKIP,
		 * the SPLL and DDI E clocks, FDI, the pipe, the transcoder, the
		 * DAC. Real hardware trains FDI again in the video BIOS's mode
		 * set the front-ends do next */
		gw_wr(GW_PWR_WELL_BIOS, gw_rd(GW_PWR_WELL_BIOS) | GW_PWR_WELL_REQ);
		for (i = 0; i < 20 && !(gw_rd(GW_PWR_WELL_BIOS) & GW_PWR_WELL_ON); i++)
			udelay(10);
		gw_wr(GW_PIXCLK_GATE, 0);
		gw_sbi_wr(GW_SSCCTL6, gw_sbi_rd(GW_SSCCTL6) | 1);
		gw_sbi_wr(GW_SSCDIVINTPHASE6, fw->ssc[1]);
		gw_sbi_wr(GW_SSCAUXDIV6, fw->ssc[2]);
		gw_sbi_wr(GW_SSCCTL6, fw->ssc[0]);
		udelay(24);
		gw_wr(GW_PIXCLK_GATE, fw->pixclk);
		gw_wr(GW_SPLL_CTL, fw->spll);
		gw_rd(GW_SPLL_CTL);
		udelay(20);
		gw_wr(GW_PORT_CLK_E, fw->port_clk);
		gw_wr(GW_TRANS_CLK_A, fw->trans_clk);
		gw_wr(GW_FDI_RX(0), fw->fdi_rx[0]);
		gw_wr(GW_DP_TP_E, fw->dp_tp);
		gw_wr(GW_DDI_BUF_E, fw->ddi_buf);
		for (i = 0; i < 6; i++) {
			gw_wr(GW_TIMING(0, i), fw->timing[0][i]);
			gw_wr(GW_TRANS_TIMING(0, i), fw->trans_timing[0][i]);
		}
		gw_wr(GW_PIPESRC(0), fw->pipesrc[0]);
		gw_wr(GW_DDI_FUNC_A, fw->ddi_func);
		gw_wr(GW_PIPECONF(0), fw->pipeconf[0]);
		gw_wr(GW_DSPCNTR(0), fw->dspcntr[0]);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_TRANSCONF(0), fw->transconf[0]);
		gw_wr(GW_PCH_ADPA, fw->adpa);
		gw_wr(GW_CPU_VGACNTRL, fw->vgacntrl);
		gw_rd(GW_CPU_VGACNTRL);
		restore_vga(&fw->vga);
		return 0;
	}
	if (fw->pch) {
		/* the BIOS's path back as it was: PCH DPLL, FDI, the CPU pipe,
		 * the transcoder, the analog port. Real hardware may want the
		 * FDI link trained again; the front-ends call the video BIOS
		 * (mode 3) after this, which does */
		if (fw->cpt)
			gw_wr(GW_PCH_DPLL_SEL, fw->dpll_sel);
		for (p = 0; p < 2; p++) {
			if (!(fw->pipeconf[p] & 0x80000000u))
				continue;
			gw_wr(GW_PCH_FP0(p), fw->fp0[p]);
			gw_wr(GW_PCH_FP1(p), fw->fp1[p]);
			gw_wr(GW_PCH_DPLL(p), fw->dpll[p]);
			gw_rd(GW_PCH_DPLL(p));
			udelay(150);
			gw_wr(GW_FDI_RX(p), fw->fdi_rx[p]);
			gw_wr(GW_FDI_TX(p), fw->fdi_tx[p]);
			for (i = 0; i < 6; i++) {
				gw_wr(GW_TIMING(p, i), fw->timing[p][i]);
				gw_wr(GW_TRANS_TIMING(p, i), fw->trans_timing[p][i]);
			}
			gw_wr(GW_PIPESRC(p), fw->pipesrc[p]);
			gw_wr(GW_PIPECONF(p), fw->pipeconf[p]);
			gw_wr(GW_DSPCNTR(p), fw->dspcntr[p]);
			gw_wr(GW_DSPSURF(p), gw_rd(GW_DSPSURF(p)));
			gw_wr(GW_TRANSCONF(p), fw->transconf[p]);
		}
		gw_wr(GW_PCH_ADPA, fw->adpa);
		gw_wr(GW_CPU_VGACNTRL, fw->vgacntrl);
		gw_rd(GW_CPU_VGACNTRL);
		restore_vga(&fw->vga);
		return 0;
	}
	for (p = 0; p < 2; p++) {
		if (!(fw->pipeconf[p] & 0x80000000u))
			continue;
		gw_wr(GW_FP0(p), fw->fp0[p]);
		gw_wr(GW_FP1(p), fw->fp1[p]);
		gw_wr(GW_DPLL(p), fw->dpll[p]);
		gw_rd(GW_DPLL(p));
		udelay(150);                            /* the PLL locks */
		if (fw->gen4)
			gw_wr(GW_DPLL_MD(p), fw->dpll_md[p]);
		gw_wr(GW_DPLL(p), fw->dpll[p]);
		for (i = 0; i < 6; i++)
			gw_wr(GW_TIMING(p, i), fw->timing[p][i]);
		gw_wr(GW_PIPESRC(p), fw->pipesrc[p]);
		gw_wr(GW_PIPECONF(p), fw->pipeconf[p]);
		gw_wr(GW_DSPCNTR(p), fw->dspcntr[p]);
		gw_wr(fw->gen4 ? GW_DSPSURF(p) : GW_DSPBASE(p), gw_rd(fw->gen4 ? GW_DSPSURF(p) : GW_DSPBASE(p)));
	}
	gw_wr(GW_ADPA, fw->adpa);
	gw_wr(GW_VGACNTRL, fw->vgacntrl);
	gw_rd(GW_VGACNTRL);
	restore_vga(&fw->vga);
	return 0;
}

/* as i915_disable_vga, and the pipes restore turned on off again */
static void gw_i915_leave_text(struct fb_info *info)
{
	struct gw_i915_fw *fw = &gw_i915_fw;
	int p, t;

	(void)info;
	if (!fw->saved)
		return;
	outb(VGA_SEQ_CLOCK_MODE, VGA_SEQ_I);
	outb(inb(VGA_SEQ_D) | VGA_SR01_SCREEN_OFF, VGA_SEQ_D);
	udelay(300);
	gw_wr(fw->pch ? GW_CPU_VGACNTRL : GW_VGACNTRL, GW_VGA_DISABLE);
	gw_rd(fw->pch ? GW_CPU_VGACNTRL : GW_VGACNTRL);
	if (fw->icl) {
		gw_wr(GW_DSPCNTR(0), gw_rd(GW_DSPCNTR(0)) & ~0x80000000u);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_PIPECONF(0), gw_rd(GW_PIPECONF(0)) & ~0x80000000u);
		for (t = 0; t < 100 && (gw_rd(GW_PIPECONF(0)) & 0x40000000u); t++)
			mdelay(1);
		gw_wr(GW_DDI_FUNC_A, 0);
		gw_wr(GW_DDI_BUF(fw->port), gw_rd(GW_DDI_BUF(fw->port)) & ~0x80000000u);
		if (fw->dg2) {
			/* as intel_mpllb_disable */
			gw_wr(gw_dg2_pll_en(fw->phy), gw_rd(gw_dg2_pll_en(fw->phy)) & ~0x80000000u);
			gw_wr(gw_mpllb_reg(fw->phy, 1), 0);
		} else {
			gw_wr(GW_DPCLKA, gw_rd(GW_DPCLKA) | gw_icl_clk_off(fw->phy));
			gw_wr(GW_ICL_DPLL_EN(fw->pll), gw_rd(GW_ICL_DPLL_EN(fw->pll)) & ~0x80000000u);
			gw_wr(GW_ICL_DPLL_EN(fw->pll), gw_rd(GW_ICL_DPLL_EN(fw->pll)) & ~(1u << 27));
		}
		gw_wr(GW_PWR_WELL_BIOS, 0);
		gw_wr(0x45440, 0);
		gw_wr(0x45450, 0);
		return;
	}
	if (fw->skl) {
		/* as i915 turns the BIOS's pipe off (Skylake): plane, pipe,
		 * DDI function and buffer, the DDI's clock and DPLL (not DPLL0,
		 * the CD clock's); then the BIOS's power well requests go */
		gw_wr(GW_DSPCNTR(0), gw_rd(GW_DSPCNTR(0)) & ~0x80000000u);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_PIPECONF(0), gw_rd(GW_PIPECONF(0)) & ~0x80000000u);
		for (t = 0; t < 100 && (gw_rd(GW_PIPECONF(0)) & 0x40000000u); t++)
			mdelay(1);
		gw_wr(GW_DDI_FUNC_A, 0);
		gw_wr(GW_DDI_BUF(fw->port), gw_rd(GW_DDI_BUF(fw->port)) & ~0x80000000u);
		gw_wr(GW_DPLL_CTRL2, gw_rd(GW_DPLL_CTRL2) | (1u << (fw->port + 15)));
		if (fw->pll)
			gw_wr(gw_skl_pll_reg(fw->pll), gw_rd(gw_skl_pll_reg(fw->pll)) & ~0x80000000u);
		gw_wr(GW_PWR_WELL_BIOS, 0);
		return;
	}
	if (fw->ddi) {
		/* as i915 turns the BIOS's CRT path off (Haswell): plane, pipe,
		 * transcoder, DDI function, DDI E, FDI, clocks, the DAC; then
		 * the BIOS's power well request goes (i915 makes its own) */
		gw_wr(GW_DSPCNTR(0), gw_rd(GW_DSPCNTR(0)) & ~0x80000000u);
		gw_wr(GW_DSPSURF(0), gw_rd(GW_DSPSURF(0)));
		gw_wr(GW_PIPECONF(0), gw_rd(GW_PIPECONF(0)) & ~0x80000000u);
		for (t = 0; t < 100 && (gw_rd(GW_PIPECONF(0)) & 0x40000000u); t++)
			mdelay(1);
		gw_wr(GW_TRANSCONF(0), gw_rd(GW_TRANSCONF(0)) & ~0x80000000u);
		for (t = 0; t < 100 && (gw_rd(GW_TRANSCONF(0)) & 0x40000000u); t++)
			mdelay(1);
		gw_wr(GW_PCH_ADPA, gw_rd(GW_PCH_ADPA) & ~0x80000000u);
		gw_wr(GW_DDI_FUNC_A, 0);
		gw_wr(GW_DDI_BUF_E, gw_rd(GW_DDI_BUF_E) & ~0x80000000u);
		gw_wr(GW_DP_TP_E, gw_rd(GW_DP_TP_E) & ~0x80000000u);
		gw_wr(GW_FDI_RX(0), gw_rd(GW_FDI_RX(0)) & ~0x80000000u);
		gw_wr(GW_TRANS_CLK_A, 0);
		gw_wr(GW_PORT_CLK_E, 7u << 29);        /* none */
		gw_wr(GW_SPLL_CTL, gw_rd(GW_SPLL_CTL) & ~0x80000000u);
		gw_wr(GW_PIXCLK_GATE, 0);
		gw_sbi_wr(GW_SSCCTL6, gw_sbi_rd(GW_SSCCTL6) | 1);
		gw_wr(GW_PWR_WELL_BIOS, gw_rd(GW_PWR_WELL_BIOS) & ~GW_PWR_WELL_REQ);
		return;
	}
	if (fw->pch) {
		/* as i915 turns the BIOS's pipe off: plane, pipe, transcoder,
		 * FDI, PCH DPLL, the analog port */
		for (p = 0; p < 2; p++) {
			if (!(fw->pipeconf[p] & 0x80000000u))
				continue;
			gw_wr(GW_DSPCNTR(p), gw_rd(GW_DSPCNTR(p)) & ~0x80000000u);
			gw_wr(GW_DSPSURF(p), gw_rd(GW_DSPSURF(p)));
			gw_wr(GW_PIPECONF(p), gw_rd(GW_PIPECONF(p)) & ~0x80000000u);
			for (t = 0; t < 100 && (gw_rd(GW_PIPECONF(p)) & 0x40000000u); t++)
				mdelay(1);
			gw_wr(GW_TRANSCONF(p), gw_rd(GW_TRANSCONF(p)) & ~0x80000000u);
			for (t = 0; t < 100 && (gw_rd(GW_TRANSCONF(p)) & 0x40000000u); t++)
				mdelay(1);
			gw_wr(GW_FDI_TX(p), gw_rd(GW_FDI_TX(p)) & ~0x80000000u);
			gw_wr(GW_FDI_RX(p), gw_rd(GW_FDI_RX(p)) & ~0x80000000u);
			gw_wr(GW_PCH_DPLL(p), gw_rd(GW_PCH_DPLL(p)) & ~0x80000000u);
		}
		gw_wr(GW_PCH_ADPA, gw_rd(GW_PCH_ADPA) & ~0x80000000u);
		return;
	}
	for (p = 0; p < 2; p++) {
		if (!(fw->pipeconf[p] & 0x80000000u))
			continue;
		gw_wr(GW_DSPCNTR(p), gw_rd(GW_DSPCNTR(p)) & ~0x80000000u);
		gw_wr(fw->gen4 ? GW_DSPSURF(p) : GW_DSPBASE(p), gw_rd(fw->gen4 ? GW_DSPSURF(p) : GW_DSPBASE(p)));
		gw_wr(GW_PIPECONF(p), gw_rd(GW_PIPECONF(p)) & ~0x80000000u);
		for (t = 0; t < 100 && (gw_rd(GW_PIPECONF(p)) & 0x40000000u); t++)
			mdelay(1);                      /* the pipe stops */
		gw_wr(GW_DPLL(p), 0x10000000u);         /* off, VGA mode disabled (as i915) */
	}
	gw_wr(GW_ADPA, gw_rd(GW_ADPA) & ~0x80000000u);
}

/* ---- 2D with the blitter (the blitter engine from Sandy Bridge, the
 * render engine before it): XY_COLOR_BLT and XY_SRC_COPY_BLT, which
 * copies overlapping rectangles itself. Up to Haswell the commands take
 * the GGTT address; Broadwell and later run the kernel context in its
 * PPGTT, where the frame buffer is bound too, and take 64-bit addresses.
 * Arc and later (Xe_HP) have neither: XY_FAST_COLOR_BLT fills, and
 * XY_FAST_COPY_BLT, which wants no overlap, copies in bands */

#define GW_BLT_RGBA (3u << 20)                  /* 32 bpp: write all four channels */

static struct drm_i915_private *gw_i9_dev;
static u32 gw_i9_fb;                            /* the frame buffer's GGTT address */
static bool gw_i9_ready;                        /* gw_i9_fb set */
static struct i915_request *gw_i9_last;
static u64 gw_i9_fb_vm;                         /* gen 8+: the address in the kernel context's VM */
static bool gw_i9_vm_ready;
static struct drm_i915_gem_object *gw_i9_obj;   /* the frame buffer (a reference kept) */

/* gen 8 and later: the frame buffer bound in the engine's kernel context's
 * address space (once; it stays bound) */
static bool gw_i9_bind(struct intel_engine_cs *e)
{
	struct drm_i915_gem_object *obj = gw_i9_obj;
	struct i915_vma *vma;
	static int tried;

	if (gw_i9_vm_ready || tried++ || !obj)
		return gw_i9_vm_ready;
	if (i915_is_ggtt(e->kernel_context->vm)) {
		gw_i9_fb_vm = gw_i9_fb;
		gw_i9_vm_ready = true;
	} else {
		vma = i915_vma_instance(obj, e->kernel_context->vm, NULL);
		if (!IS_ERR(vma) && !i915_vma_pin(vma, 0, 0, PIN_USER)) {
			gw_i9_fb_vm = i915_vma_offset(vma);
			gw_i9_vm_ready = true;
		}
	}
	return gw_i9_vm_ready;
}

static struct intel_engine_cs *gw_i9_engine(void)
{
	struct intel_gt *gt;

	struct intel_engine_cs *e;

	if (!gw_i9_dev || GRAPHICS_VER(gw_i9_dev) > 12 || GRAPHICS_VER(gw_i9_dev) < 3)
		return NULL;
	gt = to_gt(gw_i9_dev);
	if (intel_gt_is_wedged(gt))
		return NULL;
	e = gt->engine[BCS0] ? gt->engine[BCS0] : gt->engine[RCS0];
	if (e && GRAPHICS_VER(gw_i9_dev) >= 8 && (!e->kernel_context || !gw_i9_bind(e)))
		return NULL;
	return e;
}

static u32 gw_i9_br13(u32 cpp, u32 pitch, u32 rop)
{
	return rop << 16 | (cpp == 4 ? 3u << 24 : cpp == 2 ? 1u << 24 : 0) | pitch;
}

/* one command (n dwords, even) on the engine's kernel context */
static int gw_i9_emit(const u32 *cmd, unsigned int n)
{
	struct intel_engine_cs *e = gw_i9_engine();
	struct i915_request *rq;
	u32 *cs;
	unsigned int i;

	if (!e || !e->kernel_context)
		return -ENODEV;
	wmb();                                  /* the CPU's writes through the aperture first */
	rq = i915_request_create(e->kernel_context);
	if (IS_ERR(rq))
		return PTR_ERR(rq);
	cs = intel_ring_begin(rq, n);
	if (IS_ERR(cs)) {
		i915_request_add(rq);
		return PTR_ERR(cs);
	}
	for (i = 0; i < n; i++)
		*cs++ = cmd[i];
	intel_ring_advance(rq, cs);
	i915_request_get(rq);
	i915_request_add(rq);
	if (gw_i9_last)
		i915_request_put(gw_i9_last);
	gw_i9_last = rq;
	return 0;
}

static bool gw_i9_xehp(void)
{
	return GRAPHICS_VER_FULL(gw_i9_dev) >= IP_VER(12, 50);
}

static int gw_i9_xehp_fill(u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	u32 c[XY_FAST_COLOR_BLT_DW] = { 0 };

	c[0] = XY_FAST_COLOR_BLT_CMD | (cpp == 4 ? 2u : cpp == 2 ? 1u : 0) << 19 | (XY_FAST_COLOR_BLT_DW - 2);
	c[1] = FIELD_PREP(XY_FAST_COLOR_BLT_MOCS_MASK, to_gt(gw_i9_dev)->mocs.uc_index << 1) | (pitch - 1);
	c[2] = y << 16 | x;
	c[3] = (y + h) << 16 | (x + w);
	c[4] = lower_32_bits(gw_i9_fb_vm);
	c[5] = upper_32_bits(gw_i9_fb_vm);
	c[6] = (u32)!i915_gem_object_is_lmem(gw_i9_obj) << XY_FAST_COLOR_BLT_MEM_TYPE_SHIFT;
	c[7] = value;
	return gw_i9_emit(c, XY_FAST_COLOR_BLT_DW);
}

#define GW_XEHP_BANDS 16

/* overlapping rectangles: bands as high (or wide) as the way moved, the ones
 * another band's destination would overwrite first, each finished before the
 * next (MI_FLUSH_DW) */
static int gw_i9_xehp_copy(u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	u32 c[GW_XEHP_BANDS * 14], n = 0, k, bands = 1, step = 0;
	bool over = dx < sx + w && sx < dx + w && dy < sy + h && sy < dy + h, down = false, rows = true;

	if (over) {
		rows = dy != sy;
		step = rows ? (dy > sy ? dy - sy : sy - dy) : (dx > sx ? dx - sx : sx - dx);
		if (!step)
			return 0;               /* onto itself */
		down = rows ? dy > sy : dx > sx;
		bands = DIV_ROUND_UP(rows ? h : w, step);
		if (bands > GW_XEHP_BANDS)
			return -EINVAL;         /* a short way: the CPU does it */
	}
	for (k = 0; k < bands; k++) {
		u32 b = down ? bands - 1 - k : k;
		u32 ox = over && !rows ? b * step : 0, oy = over && rows ? b * step : 0;
		u32 bw = over && !rows ? min(step, w - ox) : w, bh = over && rows ? min(step, h - oy) : h;

		c[n++] = GEN9_XY_FAST_COPY_BLT_CMD | (10 - 2);
		c[n++] = (cpp == 4 ? 3u : cpp == 2 ? 1u : 0) << 24 | pitch;
		c[n++] = (dy + oy) << 16 | (dx + ox);
		c[n++] = (dy + oy + bh) << 16 | (dx + ox + bw);
		c[n++] = lower_32_bits(gw_i9_fb_vm);
		c[n++] = upper_32_bits(gw_i9_fb_vm);
		c[n++] = (sy + oy) << 16 | (sx + ox);
		c[n++] = pitch;
		c[n++] = lower_32_bits(gw_i9_fb_vm);
		c[n++] = upper_32_bits(gw_i9_fb_vm);
		if (bands > 1) {
			c[n++] = MI_FLUSH_DW + 1;
			c[n++] = 0;
			c[n++] = 0;
			c[n++] = 0;
		}
	}
	return gw_i9_emit(c, n);
}

static int gw_i9_fill(struct fb_info *info, u32 pitch, u32 cpp, u32 x, u32 y, u32 w, u32 h, u32 value)
{
	u32 c[8];
	bool g8;

	if (!gw_i9_engine() || !gw_i9_ready || cpp == 3 || pitch > 32767 || x + w > 32767 || y + h > 32767)
		return -EINVAL;
	if (gw_i9_xehp())
		return gw_i9_xehp_fill(pitch, cpp, x, y, w, h, value);
	g8 = GRAPHICS_VER(gw_i9_dev) >= 8;
	c[0] = XY_COLOR_BLT_CMD | (cpp == 4 ? GW_BLT_RGBA : 0) | ((g8 ? 7 : 6) - 2);
	c[1] = gw_i9_br13(cpp, pitch, 0xf0);    /* PATCOPY */
	c[2] = y << 16 | x;
	c[3] = (y + h) << 16 | (x + w);
	if (g8) {
		c[4] = lower_32_bits(gw_i9_fb_vm);
		c[5] = upper_32_bits(gw_i9_fb_vm);
		c[6] = value;
		c[7] = MI_NOOP;
		return gw_i9_emit(c, 8);
	}
	c[4] = gw_i9_fb;
	c[5] = value;
	return gw_i9_emit(c, 6);
}

static int gw_i9_copy(struct fb_info *info, u32 pitch, u32 cpp, u32 dx, u32 dy, u32 sx, u32 sy, u32 w, u32 h)
{
	u32 c[10];

	if (!gw_i9_engine() || !gw_i9_ready || cpp == 3 || pitch > 32767 || dx + w > 32767 || dy + h > 32767 ||
	    sx + w > 32767 || sy + h > 32767)
		return -EINVAL;
	if (gw_i9_xehp())
		return gw_i9_xehp_copy(pitch, cpp, dx, dy, sx, sy, w, h);
	c[1] = gw_i9_br13(cpp, pitch, 0xcc);    /* SRCCOPY */
	c[2] = dy << 16 | dx;
	c[3] = (dy + h) << 16 | (dx + w);
	if (GRAPHICS_VER(gw_i9_dev) >= 8) {
		c[0] = XY_SRC_COPY_BLT_CMD | (cpp == 4 ? GW_BLT_RGBA : 0) | (10 - 2);
		c[4] = lower_32_bits(gw_i9_fb_vm);
		c[5] = upper_32_bits(gw_i9_fb_vm);
		c[6] = sy << 16 | sx;
		c[7] = pitch;
		c[8] = c[4];
		c[9] = c[5];
		return gw_i9_emit(c, 10);
	}
	c[0] = XY_SRC_COPY_BLT_CMD | (cpp == 4 ? GW_BLT_RGBA : 0) | (8 - 2);
	c[4] = gw_i9_fb;
	c[5] = sy << 16 | sx;
	c[6] = pitch;
	c[7] = gw_i9_fb;
	return gw_i9_emit(c, 8);
}

static void gw_i9_sync(struct fb_info *info)
{
	(void)info;
	if (gw_i9_last) {
		i915_request_wait(gw_i9_last, 0, MAX_SCHEDULE_TIMEOUT);
		i915_request_put(gw_i9_last);
		gw_i9_last = NULL;
	}
}

static bool gw_i9_accel(struct fb_info *info)
{
	static int said;
	struct intel_engine_cs *e = gw_i9_engine();
	bool on = e && e->kernel_context && gw_i9_ready;

	(void)info;
	if (!said++)
		pr_info("GPUWIN: i915 2D on the %s: %s\n", e ? e->name : "blitter",
			on ? "yes" : !gw_i9_dev ? "no (no aperture)" :
			intel_gt_is_wedged(to_gt(gw_i9_dev)) ? "no (GPU wedged)" : "no");
	return on;
}

/* DG1 and DG2: the frame buffer is in the card's own memory; where the CPU
 * sees it (BAR 2), if it is one piece and all of it is in the BAR */
static resource_size_t gw_i915_lmem_phys(struct drm_i915_gem_object *obj, size_t size)
{
	struct intel_memory_region *mem = obj->mm.region;
	dma_addr_t first, last;

	if (!i915_gem_object_is_lmem(obj) || !mem || !resource_size(&mem->io))
		return 0;
	first = i915_gem_object_get_dma_address(obj, 0);
	last = i915_gem_object_get_dma_address(obj, (size >> PAGE_SHIFT) - 1);
	if (last - first != size - PAGE_SIZE || first < mem->region.start ||
	    first - mem->region.start + size > resource_size(&mem->io))
		return 0;
	return mem->io.start + (first - mem->region.start);
}

static void gw_i915_attach(struct fb_info *info)
{
	struct drm_gem_object *gem = gwkms_bo(info);
	struct drm_i915_gem_object *obj;
	struct i915_ggtt *ggtt;
	struct i915_vma *vma;
	resource_size_t phys;
	void __iomem *virt;

	if (!gem)
		return;
	obj = to_intel_bo(gem);
	ggtt = to_gt(to_i915(gem->dev))->ggtt;
	vma = i915_gem_object_ggtt_pin(obj, NULL, 0, 0, HAS_LMEM(to_i915(gem->dev)) ? 0 : PIN_MAPPABLE);
	if (!IS_ERR(vma)) {
		/* the binding stays as long as GPUWIN uses the buffer */
		phys = HAS_LMEM(to_i915(gem->dev)) ? gw_i915_lmem_phys(obj, gem->size) :
		       ggtt->gmadr.start + i915_ggtt_offset(vma);
		virt = phys ? ioremap_wc(phys, gem->size) : NULL;
		if (virt) {
			gwkms_set_aperture(info, phys, virt);
			gw_i9_dev = to_i915(gem->dev);
			gw_i9_fb = i915_ggtt_offset(vma);
			gw_i9_obj = i915_gem_object_get(obj);
			gw_i9_ready = true;
		} else {
			i915_vma_unpin(vma);
		}
	}
	drm_gem_object_put(gem);
}

static void gw_i915_save(struct pci_dev *pdev)
{
	const struct pci_device_id *id;
	const struct gw_i915_early *e;
	resource_size_t size, base;

	gw_i915_save_display(pdev);
	if (resource_size(&intel_graphics_stolen_res) > 1)
		return;
	id = pci_match_id(gw_i915_early_ids, pdev);
	if (!id)
		return;
	e = (const struct gw_i915_early *)id->driver_data;
	size = e->size(pdev);
	base = e->base(pdev);
	if (!size || !base)
		return;
	intel_graphics_stolen_res.start = base;
	intel_graphics_stolen_res.end = base + size - 1;
	pr_info("GPUWIN: Intel graphics stolen memory at %llx, %llu MB\n", (unsigned long long)base,
		(unsigned long long)(size >> 20));
}

static int gw_i915_accept(struct pci_dev *pdev)
{
#ifdef GW_I915_ALL
	return 1;       /* test builds: i915 on the chips intelfb drives too */
#else
	return !pci_match_id(gw_i915_intelfb_ids, pdev);
#endif
}

static const struct gw_glue gw_i915_glue = {
	.driver = "i915",
	.save = gw_i915_save,
	.restore = gw_i915_restore,
	.leave_text = gw_i915_leave_text,
	.attach = gw_i915_attach,
	.accept = gw_i915_accept,
	.kms_fill = gw_i9_fill,
	.kms_copy = gw_i9_copy,
	.kms_sync = gw_i9_sync,
	.kms_accel = gw_i9_accel,
};

static int gw_i915_glue_init(void)
{
	gwcore_glue_register(&gw_i915_glue);
	return 0;
}
gw_glue_initcall(gw_i915_glue_init);
