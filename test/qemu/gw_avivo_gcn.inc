/*
 * GPUWIN QEMU model of the older Radeons - the 3D engine of Southern
 * Islands (GCN 1), included by gw_avivo.c. The shader core, the texture
 * units, the rasterizer and the colour and depth blocks are gw-gcn's
 * (gw_gcn_sh.inc, gw_gcn_tex.inc, gw_gcn_gfx.inc) with GCN 1's instruction
 * encoding (gw_gcn_si.inc) and tiling; here are the registers and the memory
 * they work on, and the command processor's packets for them.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

/* what the shared parts call their device */
typedef struct GWGcnState {
    GWAvivoState *av;
    uint32_t *regs;
    bool trace, trace_sh, trace_tex;
    bool tiled_warned;
    uint64_t index_base, zpass, dispatch_base;
    uint32_t index_count, num_instances;
    uint32_t clear_ctx[0x400];
    bool clear_valid, r6;                       /* r6: a draw of the R600 family */
    uint32_t r6_border[2][32][4];               /* its border colours, vertex shader second */
    uint32_t zs_shared;                         /* R600: depth and stencil in one surface, bytes per pixel */
} GWGcnState;

#define GW_AVIVO_GCN
#define GCN_LEVEL(s)            6
#define mmGB_ADDR_CONFIG        0x263e
#define mmGB_TILE_MODE0         0x2644
#define mmGB_MACROTILE_MODE0    0x2664          /* GCN 2 and later */
#define mmTA_BC_BASE_ADDR       0xa020
#define mmTA_CS_BC_BASE_ADDR    0x2543
#define mmSI_VGT_PRIMITIVE_TYPE 0x2256
#define mmSI_VGT_INDEX_TYPE     0x2257

static struct { uint64_t va; uint8_t *p; } gw_gcn_tlb[256];
static bool gw_gcn_tlb_on;

static void gw_gcn_tlb_start(void)
{
    memset(gw_gcn_tlb, 0xff, sizeof(gw_gcn_tlb));
    gw_gcn_tlb_on = true;
}

/* a page of a process's address space that lies in video memory */
static uint8_t *gw_gcn_tlb_page(GWAvivoState *s, unsigned vmid, uint64_t va)
{
    unsigned i = (va >> 12) & 255, bits = 9 + ((gw_av_reg(s, R_NI_VM_CONTEXT1_CNTL) >> 24) & 15);
    uint64_t key = (va & ~0xfffull) | vmid, pfn = va >> 12, e;
    uint64_t fb = (uint64_t)(gw_av_reg(s, s->reg_fbloc) & 0xffff) << 24;
    unsigned old = s->vmid;
    uint8_t b[8];

    if (gw_gcn_tlb[i].va == key) {
        return gw_gcn_tlb[i].p;
    }
    if (!vmid) {
        e = va & ~0xfffull;
    } else {
        s->vmid = 0;
        gw_r6_mc_page(s, ((uint64_t)gw_av_reg(s, vmid < 8 ? s->reg_pt_base + vmid * 4 :
                                              R_SI_VM_CONTEXT8_PT + (vmid - 8) * 4) << 12) + (pfn >> bits) * 8,
                      b, 8, false);
        e = ldq_le_p(b);
        if (e & 1) {
            gw_r6_mc_page(s, (e & 0xfffffff000ull) + (pfn & ((1u << bits) - 1)) * 8, b, 8, false);
            e = ldq_le_p(b);
        }
        s->vmid = old;
        if ((e & 3) != 1) {
            return NULL;
        }
        e &= 0xfffffff000ull;
    }
    if (e < fb || e - fb + 0x1000 > s->vga.vram_size) {
        return NULL;
    }
    gw_gcn_tlb[i].va = key;
    gw_gcn_tlb[i].p = s->vga.vram_ptr + (e - fb);
    return gw_gcn_tlb[i].p;
}

static void gw_gcn_vm_rw(GWGcnState *g, int vmid, uint64_t va, void *buf, uint32_t n, bool write)
{
    GWAvivoState *s = g->av;
    unsigned old = s->vmid;

    if (gw_gcn_tlb_on && (va & 0xfff) + n <= 0x1000) {
        uint8_t *p = gw_gcn_tlb_page(s, vmid, va);

        if (p && write) {
            memcpy(p + (va & 0xfff), buf, n);
            memory_region_set_dirty(&s->vga.vram, p + (va & 0xfff) - s->vga.vram_ptr, n);
            return;
        } else if (p) {
            memcpy(buf, p + (va & 0xfff), n);
            return;
        }
    }
    s->vmid = vmid;
    gw_r6_mc_rw(s, va, buf, n, write);
    s->vmid = old;
}

static uint32_t gw_gcn_rd32(GWGcnState *s, int vmid, uint64_t va)
{
    uint32_t v;

    gw_gcn_vm_rw(s, vmid, va, &v, 4, false);
    return le32_to_cpu(v);
}

static void gw_gcn_wr32(GWGcnState *s, int vmid, uint64_t va, uint32_t v)
{
    v = cpu_to_le32(v);
    gw_gcn_vm_rw(s, vmid, va, &v, 4, true);
}

static void gw_gcn_dispatch(GWGcnState *s, int vmid, uint32_t dx, uint32_t dy, uint32_t dz, uint32_t init);
#include "gw_gcn_sh.inc"
#include "gw_gcn_gfx.inc"
#include "gw_avivo_r600.inc"

static void gw_si_draw(GWAvivoState *s, uint64_t ib, uint32_t size, uint32_t count, uint32_t limit)
{
    GWGcnState *g = s->gcn;

    s->regs[mmVGT_PRIMITIVE_TYPE] = s->regs[mmSI_VGT_PRIMITIVE_TYPE];
    gw_gcn_draw(g, s->vmid, ib, size, count, limit);
}

static uint32_t gw_si_index_size(GWAvivoState *s)
{
    return (s->regs[mmSI_VGT_INDEX_TYPE] & 3) == 1 ? 4 : 2;
}

/* the packets of the 3D engine and of compute; false: not one of them */
static bool gw_si_packet3(GWAvivoState *s, uint32_t op, const uint32_t *d, uint32_t n)
{
    GWGcnState *g = s->gcn;
    uint32_t i;
    uint64_t a;

    switch (op) {
    case 0x69:                                  /* SET_CONTEXT_REG */
    case 0x76:                                  /* SET_SH_REG */
        for (i = 1; i < n; i++) {
            s->regs[((op == 0x69 ? 0xa000 : 0x2c00) + (d[0] & 0xffff) + i - 1) & 0xffff] = d[i];
        }
        return true;
    case 0x4a:                                  /* PREAMBLE_CNTL, 3: the end of the clear state */
        if (n && d[0] >> 28 == 3) {
            memcpy(g->clear_ctx, &s->regs[0xa000], sizeof(g->clear_ctx));
            g->clear_valid = true;
        }
        return true;
    case 0x12:                                  /* CLEAR_STATE */
        if (g->clear_valid) {
            memcpy(&s->regs[0xa000], g->clear_ctx, sizeof(g->clear_ctx));
        }
        return true;
    case 0x11:                                  /* SET_BASE */
        if (n >= 3 && (d[0] & 0xf) == 1) {
            g->dispatch_base = d[1] | ((uint64_t)(d[2] & 0xffff) << 32);
        }
        return true;
    case 0x15:                                  /* DISPATCH_DIRECT */
        if (n >= 3) {
            gw_gcn_dispatch(g, s->vmid, d[0], d[1], d[2], n >= 4 ? d[3] : 0);
        }
        return true;
    case 0x16:                                  /* DISPATCH_INDIRECT */
        if (n >= 1) {
            a = g->dispatch_base + d[0];
            gw_gcn_dispatch(g, s->vmid, gw_gcn_rd32(g, s->vmid, a), gw_gcn_rd32(g, s->vmid, a + 4),
                            gw_gcn_rd32(g, s->vmid, a + 8), n >= 2 ? d[1] : 0);
        }
        return true;
    case 0x2a:                                  /* INDEX_TYPE */
        s->regs[mmSI_VGT_INDEX_TYPE] = d[0];
        return true;
    case 0x26:                                  /* INDEX_BASE */
        if (n >= 2) {
            g->index_base = d[0] | ((uint64_t)(d[1] & 0xffff) << 32);
        }
        return true;
    case 0x13:                                  /* INDEX_BUFFER_SIZE */
        g->index_count = d[0];
        return true;
    case 0x2f:                                  /* NUM_INSTANCES */
        g->num_instances = d[0];
        return true;
    case 0x2d:                                  /* DRAW_INDEX_AUTO */
        gw_si_draw(s, 0, 0, d[0], d[0]);
        return true;
    case 0x27:                                  /* DRAW_INDEX_2 */
        if (n >= 4) {
            gw_si_draw(s, d[1] | ((uint64_t)(d[2] & 0xffff) << 32), gw_si_index_size(s), d[3], d[0]);
        }
        return true;
    case 0x35:                                  /* DRAW_INDEX_OFFSET_2 */
        if (n >= 3) {
            gw_si_draw(s, g->index_base + (uint64_t)d[1] * gw_si_index_size(s), gw_si_index_size(s), d[2], d[0]);
        }
        return true;
    case 0x24:                                  /* DRAW_INDIRECT, DRAW_INDEX_INDIRECT */
    case 0x25:
        if (n >= 3) {
            bool ix = op == 0x25;
            uint32_t cnt, first;

            a = g->dispatch_base + d[0];
            cnt = gw_gcn_rd32(g, s->vmid, a);
            first = gw_gcn_rd32(g, s->vmid, a + 8);
            g->num_instances = gw_gcn_rd32(g, s->vmid, a + 4);
            s->regs[(0x2c00 + (d[1] & 0xffff)) & 0xffff] = ix ? gw_gcn_rd32(g, s->vmid, a + 12) : first;
            s->regs[(0x2c00 + (d[2] & 0xffff)) & 0xffff] = gw_gcn_rd32(g, s->vmid, a + (ix ? 16 : 12));
            if (g->num_instances) {
                gw_si_draw(s, ix ? g->index_base + (uint64_t)first * gw_si_index_size(s) : 0,
                           ix ? gw_si_index_size(s) : 0, cnt, ix ? g->index_count : cnt);
            }
        }
        return true;
    case 0x46:                                  /* EVENT_WRITE: ZPASS_DONE */
        if (n >= 3 && (d[0] & 0x3f) == 0x15) {
            a = (d[1] & ~7u) | ((uint64_t)(d[2] & 0xffff) << 32);
            for (i = 0; i < 8; i++) {
                uint64_t v = (i ? 0 : g->zpass) | 1ull << 63;

                gw_gcn_wr32(g, s->vmid, a + i * 16, (uint32_t)v);
                gw_gcn_wr32(g, s->vmid, a + i * 16 + 4, (uint32_t)(v >> 32));
            }
        }
        return true;
    case 0x40:                                  /* COPY_DATA */
        if (n >= 5) {
            uint32_t ss = d[0] & 15, ds = (d[0] >> 8) & 15, v;
            uint64_t src = d[1] | ((uint64_t)d[2] << 32), dst = d[3] | ((uint64_t)d[4] << 32);

            v = ss == 0 ? gw_av_reg(s, (src & 0xffff) << 2) : ss == 5 ? (uint32_t)d[1] :
                ss == 9 ? (uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10) : gw_gcn_rd32(g, s->vmid, src);
            if (ds == 0) {
                gw_av_write32(s, (dst & 0xffff) << 2, v, ~0u);
            } else {
                gw_gcn_wr32(g, s->vmid, dst, v);
                if (d[0] & (1u << 16)) {        /* 64 bits */
                    gw_gcn_wr32(g, s->vmid, dst + 4, ss == 0 ? gw_av_reg(s, ((src & 0xffff) << 2) + 4) :
                                ss == 5 ? d[2] : ss == 9 ? 0 : gw_gcn_rd32(g, s->vmid, src + 4));
                }
            }
        }
        return true;
    }
    return false;
}

static void gw_si_reset(GWAvivoState *s)
{
    if (!s->gcn) {
        s->gcn = g_new0(GWGcnState, 1);
    }
    memset(s->gcn, 0, sizeof(GWGcnState));
    s->gcn->av = s;
    s->gcn->regs = s->regs;
    s->gcn->trace = s->trace3d;
    s->gcn->trace_sh = s->trace_sh;
    s->gcn->trace_tex = s->trace_tex;
}

/* snapshots (savevm), for test machines of the same build: the plain state as it is in memory */
static int gw_av_post_load(void *opaque, int version)
{
    GWAvivoState *s = opaque;

    s->gcn->av = s;
    s->gcn->regs = s->regs;
    s->gcn->trace = s->trace3d;
    s->gcn->trace_sh = s->trace_sh;
    s->gcn->trace_tex = s->trace_tex;
    s->head[0].shown = s->head[1].shown = false;
    timer_mod(&s->vblank_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
    return 0;
}

static const VMStateDescription gw_av_vmstate = {
    .name = "gw-avivo",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = gw_av_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_PCI_DEVICE(dev, GWAvivoState),
        VMSTATE_STRUCT(vga, GWAvivoState, 0, vmstate_vga_common, VGACommonState),
        VMSTATE_INT32(head[0].crtc, GWAvivoState),
        VMSTATE_BOOL(head[0].dac_on, GWAvivoState),
        VMSTATE_INT32(head[1].crtc, GWAvivoState),
        VMSTATE_BOOL(head[1].dac_on, GWAvivoState),
        VMSTATE_BUFFER_UNSAFE_INFO_TEST(vmid, GWAvivoState, NULL, 0, vmstate_info_buffer,
                                        offsetof(GWAvivoState, gcn) - offsetof(GWAvivoState, vmid)),
        VMSTATE_BUFFER_POINTER_UNSAFE(gcn, GWAvivoState, 0, sizeof(GWGcnState)),
        VMSTATE_END_OF_LIST()
    },
};
