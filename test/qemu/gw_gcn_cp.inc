/*
 * gw-gcn: the memory controller's view of addresses, the interrupt
 * handler ring and the command processor (GFX 8: the graphics ring,
 * the compute queues the KIQ maps, PM4 packets as the microcode runs
 * them for amdgpu's kernel work).
 *
 * Included by gw_gcn.c.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* ---- addresses ------------------------------------------------------------------- */

#define mmVM_CONTEXT0_CNTL      0x0504
#define mmVM_CONTEXT1_CNTL      0x0505
#define mmVM_INVALIDATE_REQUEST 0x051e
#define mmVM_INVALIDATE_RESPONSE 0x051f
#define mmVM_CONTEXT8_PAGE_TABLE_BASE_ADDR 0x050e
#define mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR 0x054f
#define mmVM_CONTEXT0_PAGE_TABLE_START_ADDR 0x0557
#define mmVM_CONTEXT1_PAGE_TABLE_START_ADDR 0x0558
#define mmVM_CONTEXT0_PAGE_TABLE_END_ADDR 0x055f
#define mmVM_CONTEXT1_PAGE_TABLE_END_ADDR 0x0560
#define mmMC_VM_AGP_TOP         0x080a
#define mmMC_VM_AGP_BOT         0x080b
#define mmMC_VM_AGP_BASE        0x080c
#define mmMC_VM_SYSTEM_APERTURE_LOW_ADDR 0x080d
#define mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR 0x080e
#define mmMC_VM_SYSTEM_APERTURE_DEFAULT_ADDR 0x080f

#define PTE_VALID               (1ULL << 0)
#define PTE_SYSTEM              (1ULL << 1)
#define PTE_ADDR_MASK           0x000000fffffff000ULL

/* an address in the memory controller's space (after the VM): video
 * memory inside the frame buffer range, the AGP aperture, otherwise a bus
 * address (system memory) */
static void gw_gcn_mc_rw(GWGcnState *s, uint64_t mc, void *buf, uint32_t n, bool write)
{
    uint32_t loc = s->regs[mmMC_VM_FB_LOCATION];
    uint64_t fb_base = (uint64_t)(loc & 0xffff) << 24;
    uint64_t fb_top = ((uint64_t)(loc >> 16) << 24) | 0xffffff;
    uint64_t agp_bot = (uint64_t)s->regs[mmMC_VM_AGP_BOT] << 22;
    uint64_t agp_top = ((uint64_t)s->regs[mmMC_VM_AGP_TOP] << 22) | 0x3fffff;

    if (mc >= fb_base && mc + n - 1 <= fb_top) {
        uint64_t off = mc - fb_base;

        if (off + n > s->vga.vram_size) {
            if (!write) {
                memset(buf, 0, n);
            }
            return;
        }
        if (write) {
            memcpy(s->vga.vram_ptr + off, buf, n);
            memory_region_set_dirty(&s->vga.vram, off, n);
        } else {
            memcpy(buf, s->vga.vram_ptr + off, n);
        }
        return;
    }
    if (agp_top > agp_bot && mc >= agp_bot && mc + n - 1 <= agp_top) {
        mc = mc - agp_bot + ((uint64_t)s->regs[mmMC_VM_AGP_BASE] << 22);
    }
    if (write) {
        pci_dma_write(PCI_DEVICE(s), mc, buf, n);
    } else {
        pci_dma_read(PCI_DEVICE(s), mc, buf, n);
    }
}

static uint64_t gw_gcn_mc_rd64(GWGcnState *s, uint64_t mc)
{
    uint64_t v;

    gw_gcn_mc_rw(s, mc, &v, 8, false);
    return le64_to_cpu(v);
}

/* one 4 KB page of a VM context's address space to a memory controller
 * address; false if it is not mapped */
static bool gw_gcn_vm_xlate(GWGcnState *s, int vmid, uint64_t va, uint64_t *mc, bool *sys)
{
    uint64_t pte;

    if (vmid == 0) {
        uint64_t start = (uint64_t)s->regs[mmVM_CONTEXT0_PAGE_TABLE_START_ADDR] << 12;
        uint64_t end = ((uint64_t)s->regs[mmVM_CONTEXT0_PAGE_TABLE_END_ADDR] << 12) | 0xfff;
        uint64_t pt = (uint64_t)s->regs[mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR] << 12;

        if (!(s->regs[mmVM_CONTEXT0_CNTL] & 1) || va < start || va > end) {
            *mc = va;                           /* outside the GART: no translation */
            *sys = false;
            return true;
        }
        pte = gw_gcn_mc_rd64(s, pt + ((va - start) >> 12) * 8);
    } else {
        uint32_t cntl = s->regs[mmVM_CONTEXT1_CNTL];
        int bs = ((cntl >> 24) & 0xf) + 9;      /* PTEs per page table: 2^bs */
        uint64_t start = (uint64_t)s->regs[mmVM_CONTEXT1_PAGE_TABLE_START_ADDR] << 12;
        uint64_t pd = (uint64_t)s->regs[vmid < 8 ? mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR + vmid :
                                         mmVM_CONTEXT8_PAGE_TABLE_BASE_ADDR + vmid - 8] << 12;
        uint64_t pfn, pde;

        if (va < start) {
            return false;
        }
        pfn = (va - start) >> 12;
        pde = gw_gcn_mc_rd64(s, pd + (pfn >> bs) * 8);
        if (!(pde & PTE_VALID)) {
            return false;
        }
        pte = gw_gcn_mc_rd64(s, (pde & PTE_ADDR_MASK) + (pfn & ((1u << bs) - 1)) * 8);
    }
    if (!(pte & PTE_VALID)) {
        return false;
    }
    *mc = (pte & PTE_ADDR_MASK) | (va & 0xfff);
    *sys = pte & PTE_SYSTEM;                    /* a bus address, not the MC's space */
    if (!*sys) {
        /* local memory: the PTE holds the offset in video memory (amdgpu's
         * vram_base_offset is 0 on GMC 8), the MC address is past FB_BASE */
        *mc += (uint64_t)(s->regs[mmMC_VM_FB_LOCATION] & 0xffff) << 24;
    }
    return true;
}

/* while a draw or dispatch runs, the video memory pages it touches are kept
 * (the page tables cannot change under it) */
static struct { uint64_t va; uint8_t *p; } gw_gcn_tlb[256];
static bool gw_gcn_tlb_on;

static void gw_gcn_tlb_start(void)
{
    memset(gw_gcn_tlb, 0xff, sizeof(gw_gcn_tlb));
    gw_gcn_tlb_on = true;
}

static uint8_t *gw_gcn_tlb_page(GWGcnState *s, int vmid, uint64_t va)
{
    unsigned i = (va >> 12) & 255;
    uint64_t mc, key = (va & ~0xfffull) | vmid, base = (uint64_t)(s->regs[mmMC_VM_FB_LOCATION] & 0xffff) << 24;
    bool sys;

    if (gw_gcn_tlb[i].va != key) {
        if (!gw_gcn_vm_xlate(s, vmid, va & ~0xfffull, &mc, &sys) || sys || mc < base ||
            mc - base + 0x1000 > s->vga.vram_size) {
            return NULL;
        }
        gw_gcn_tlb[i].va = key;
        gw_gcn_tlb[i].p = s->vga.vram_ptr + (mc - base);
    }
    return gw_gcn_tlb[i].p;
}

static void gw_gcn_vm_rw(GWGcnState *s, int vmid, uint64_t va, void *buf, uint32_t n, bool write)
{
    uint8_t *b = buf;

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

    while (n) {
        uint32_t c = MIN(n, 0x1000 - (va & 0xfff));
        uint64_t mc;
        bool sys;

        if (gw_gcn_vm_xlate(s, vmid, va, &mc, &sys)) {
            if (!sys) {
                gw_gcn_mc_rw(s, mc, b, c, write);
            } else if (write) {
                pci_dma_write(PCI_DEVICE(s), mc, b, c);
            } else {
                pci_dma_read(PCI_DEVICE(s), mc, b, c);
            }
        } else {
            if (!write) {
                memset(b, 0, c);
            }
            if (s->trace) {
                fprintf(stderr, "gw-gcn: VM %d fault at %" PRIx64 "\n", vmid, va);
            }
        }
        va += c;
        b += c;
        n -= c;
    }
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

static void gw_gcn_wr64(GWGcnState *s, int vmid, uint64_t va, uint64_t v)
{
    v = cpu_to_le64(v);
    gw_gcn_vm_rw(s, vmid, va, &v, 8, true);
}

/* ---- the interrupt handler ring (IH 3.0) ------------------------------------------- */

#define mmIH_RB_CNTL            0x0e30
#define mmIH_RB_BASE            0x0e31
#define mmIH_RB_RPTR            0x0e32
#define mmIH_RB_WPTR            0x0e33
#define mmIH_RB_WPTR_ADDR_HI    0x0e34
#define mmIH_RB_WPTR_ADDR_LO    0x0e35
#define mmIH_DOORBELL_RPTR      0x0e42

static void gw_gcn_update_irq(GWGcnState *s)
{
    bool pending = (s->regs[mmIH_RB_CNTL] & 1) && s->ih_wptr != s->regs[mmIH_RB_RPTR];

    if (msi_enabled(PCI_DEVICE(s))) {
        if (pending && !s->irq_level) {
            msi_notify(PCI_DEVICE(s), 0);
        }
    } else {
        pci_set_irq(PCI_DEVICE(s), pending);
    }
    s->irq_level = pending;
}

/* a 16-byte entry: source id, source data, ring id, VMID (tonga_ih) */
static void gw_gcn_ih_push(GWGcnState *s, uint32_t src, uint32_t data, uint32_t ring_id, uint32_t vmid)
{
    uint32_t cntl = s->regs[mmIH_RB_CNTL];
    uint32_t size = 4u << ((cntl >> 1) & 0x1f);         /* bytes */
    uint64_t base = (uint64_t)s->regs[mmIH_RB_BASE] << 8;
    uint32_t e[4];

    if (s->trace) {
        fprintf(stderr, "gw-gcn: IH push src %u data %x ring %x cntl %x base %" PRIx64 " wptr %x rptr %x\n",
                src, data, ring_id, cntl, base, s->ih_wptr, s->regs[mmIH_RB_RPTR]);
    }
    if (!(cntl & 1)) {
        return;
    }
    if (((s->ih_wptr + 16) & (size - 1)) == (s->regs[mmIH_RB_RPTR] & (size - 1))) {
        return;                                 /* full: the entry is lost */
    }
    e[0] = cpu_to_le32(src);
    e[1] = cpu_to_le32(data & 0xfffffff);
    e[2] = cpu_to_le32((ring_id & 0xff) | (vmid & 0xff) << 8);
    e[3] = 0;
    gw_gcn_mc_rw(s, base + (s->ih_wptr & (size - 1)), e, 16, true);
    s->ih_wptr = (s->ih_wptr + 16) & (size - 1);
    if (cntl & 0x100) {                         /* WPTR_WRITEBACK_ENABLE */
        uint32_t w = cpu_to_le32(s->ih_wptr);

        gw_gcn_mc_rw(s, ((uint64_t)(s->regs[mmIH_RB_WPTR_ADDR_HI] & 0xff) << 32) |
                     (s->regs[mmIH_RB_WPTR_ADDR_LO] & ~3u), &w, 4, true);
    }
    gw_gcn_update_irq(s);
}

/* ---- the command processor ---------------------------------------------------------- */

#define mmGPU_HDP_FLUSH_REQ     0x1537
#define mmGPU_HDP_FLUSH_DONE    0x1538
#define mmCP_MEC_CNTL           0x208d
#define mmCP_ME_CNTL            0x21b6
#define mmCP_RB0_RPTR           0x21c0
#define mmCP_RB0_BASE           0x3040
#define mmCP_RB0_CNTL           0x3041
#define mmCP_RB0_RPTR_ADDR      0x3043
#define mmCP_RB0_RPTR_ADDR_HI   0x3044
#define mmCP_RB0_WPTR           0x3045
#define mmCP_RB_VMID            0x3051
#define mmCP_RB_DOORBELL_CONTROL 0x3059
#define mmCP_RB0_BASE_HI        0x30b1
#define mmSRBM_GFX_CNTL         0x0391
#define mmCP_MQD_BASE_ADDR      0x3245
#define mmCP_HQD_ACTIVE         0x3247
#define mmCP_HQD_VMID           0x3248
#define mmCP_HQD_PQ_BASE        0x324d
#define mmCP_HQD_PQ_BASE_HI     0x324e
#define mmCP_HQD_PQ_RPTR        0x324f
#define mmCP_HQD_PQ_RPTR_REPORT_ADDR 0x3250
#define mmCP_HQD_PQ_RPTR_REPORT_ADDR_HI 0x3251
#define mmCP_HQD_PQ_WPTR_POLL_ADDR 0x3252
#define mmCP_HQD_PQ_WPTR_POLL_ADDR_HI 0x3253
#define mmCP_HQD_PQ_DOORBELL_CONTROL 0x3254
#define mmCP_HQD_PQ_WPTR        0x3255
#define mmCP_HQD_PQ_CONTROL     0x3256
#define mmCP_HQD_DEQUEUE_REQUEST 0x325d
#define HQD_FIRST               mmCP_MQD_BASE_ADDR
#define HQD_COUNT               0x40            /* CP_MQD_BASE_ADDR..CP_HQD_* (32 bytes past EOP_CONTROL) */
#define MQD_REGS_OFFSET         512             /* struct vi_mqd: cp_mqd_base_addr_lo */

#define SRC_CP_EOP              181             /* VISLANDS30_IV_SRCID_CP_END_OF_PIPE */

#define PKT3_NOP                0x10
#define PKT3_COND_EXEC          0x22
#define PKT3_INDIRECT_BUFFER_CONST 0x33
#define PKT3_DISPATCH_DIRECT    0x15
#define PKT3_SET_BASE           0x11
#define PKT3_DISPATCH_INDIRECT  0x16
#define PKT3_WRITE_DATA         0x37
#define PKT3_WAIT_REG_MEM       0x3c
#define PKT3_INDIRECT_BUFFER    0x3f
#define PKT3_COPY_DATA          0x40
#define PKT3_EVENT_WRITE_EOP    0x47
#define PKT3_RELEASE_MEM        0x49
#define PKT3_DMA_DATA           0x50
#define PKT3_SET_CONFIG_REG     0x68
#define PKT3_SET_CONTEXT_REG    0x69
#define PKT3_SET_SH_REG         0x76
#define PKT3_SET_UCONFIG_REG    0x79
#define PKT3_CLEAR_STATE        0x12
#define PKT3_INDEX_BUFFER_SIZE  0x13
#define PKT3_DRAW_INDIRECT      0x24
#define PKT3_DRAW_INDEX_INDIRECT 0x25
#define PKT3_INDEX_BASE         0x26
#define PKT3_DRAW_INDEX_2       0x27
#define PKT3_INDEX_TYPE         0x2a
#define PKT3_DRAW_INDEX_AUTO    0x2d
#define PKT3_NUM_INSTANCES      0x2f
#define PKT3_DRAW_INDEX_OFFSET_2 0x35
#define PKT3_EVENT_WRITE        0x46
#define PKT3_PREAMBLE_CNTL      0x4a
#define PKT3_LOAD_CONTEXT_REG   0x9f
#define PKT3_SET_RESOURCES      0xa0
#define PKT3_MAP_QUEUES         0xa2
#define PKT3_UNMAP_QUEUES       0xa3
#define PKT3_QUERY_STATUS       0xa4

/* a register write from the CP: the same as the host's, except where the
 * write is the engine's own (SET_*_REG ranges are plain registers) */
static void gw_gcn_cp_wreg(GWGcnState *s, uint32_t reg, uint32_t v)
{
    if (reg < MMIO_SIZE / 4) {
        gw_gcn_write32(s, reg, v);
    }
}

/* the fence of an end-of-pipe event: the value, then the interrupt */
static void gw_gcn_cp_eop(GWGcnState *s, struct gw_gcn_queue *q, uint64_t addr, uint32_t dsel,
                          uint32_t isel, uint64_t data)
{
    if (s->trace) {
        fprintf(stderr, "gw-gcn: EOP ring %02x addr %" PRIx64 " dsel %u isel %u data %" PRIx64 "\n",
                q->ring_id, addr, dsel, isel, data);
    }
    switch (dsel) {
    case 1:
        gw_gcn_wr32(s, 0, addr, data);
        break;
    case 2:
        gw_gcn_wr64(s, 0, addr, data);
        break;
    case 3:                                     /* the GPU clock counter */
        gw_gcn_wr64(s, 0, addr, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10);
        break;
    }
    if (isel) {
        gw_gcn_ih_push(s, SRC_CP_EOP, 0, q->ring_id, 0);
    }
}

static void gw_gcn_cp_run(GWGcnState *s, struct gw_gcn_queue *q, uint64_t va, uint32_t ndw,
                          int vmid, int depth);

static void gw_gcn_map_queue(GWGcnState *s, const uint32_t *d);
static void gw_gcn_dispatch(GWGcnState *s, int vmid, uint32_t dx, uint32_t dy, uint32_t dz, uint32_t init);
static void gw_gcn_draw(GWGcnState *s, int vmid, uint64_t ib, uint32_t size, uint32_t count, uint32_t limit);

static uint32_t gw_gcn_index_size(GWGcnState *s)
{
    static const uint8_t n[4] = { 2, 4, 1, 2 };

    return n[s->regs[0xc243] & 3];                      /* VGT_INDEX_TYPE */
}

/* one PM4 type 3 packet; returns false to stop the stream */
static void gw_gcn_cp_packet3(GWGcnState *s, struct gw_gcn_queue *q, uint32_t op, const uint32_t *d,
                              uint32_t n, int vmid, int depth, uint32_t *skip)
{
    uint32_t i;

    switch (op) {
    case PKT3_SET_UCONFIG_REG:
    case PKT3_SET_CONFIG_REG:
    case PKT3_SET_CONTEXT_REG:
    case PKT3_SET_SH_REG: {
        uint32_t base = op == PKT3_SET_UCONFIG_REG ? 0xc000 : op == PKT3_SET_CONFIG_REG ? 0x2000 :
                        op == PKT3_SET_CONTEXT_REG ? 0xa000 : 0x2c00;

        for (i = 1; i < n; i++) {
            gw_gcn_cp_wreg(s, base + (d[0] & 0xffff) + i - 1, d[i]);
        }
        break;
    }
    case PKT3_WRITE_DATA: {                     /* ctl, address lo, hi, data... */
        uint32_t dst = (d[0] >> 8) & 0xf;
        bool one = d[0] & (1u << 16);
        uint64_t a = d[1] | ((uint64_t)d[2] << 32);

        for (i = 3; i < n; i++) {
            if (dst == 0) {
                gw_gcn_cp_wreg(s, (a & 0xffff) + (one ? 0 : i - 3), d[i]);
            } else {
                gw_gcn_wr32(s, vmid, (a & ~3ULL) + (one ? 0 : (i - 3) * 4), d[i]);
            }
        }
        break;
    }
    case PKT3_WAIT_REG_MEM:                     /* the HDP flush: write, wait, write */
        if (n >= 6 && ((d[0] >> 6) & 3) == 1 && !(d[0] & 0x10)) {
            gw_gcn_cp_wreg(s, d[1], d[3]);
        }
        break;                                  /* every wait is met at once */
    case PKT3_COND_EXEC:                        /* addr lo, hi, 0, count: skip if *addr == 0 */
        if (n >= 4 && !gw_gcn_rd32(s, vmid, (d[0] & ~3u) | ((uint64_t)d[1] << 32))) {
            *skip = d[3] & 0x3fff;
        }
        break;
    case PKT3_INDIRECT_BUFFER:
    case PKT3_INDIRECT_BUFFER_CONST:
        /* the kernel names the VM; a buffer within a buffer stays in it. CHAIN: a jump, nothing after it */
        if (n >= 3 && (depth < 2 || (d[2] & (1u << 20)))) {
            bool chain = depth && (d[2] & (1u << 20));

            if (depth < 4096) {
                gw_gcn_cp_run(s, q, (d[0] & ~3u) | ((uint64_t)(d[1] & 0xffff) << 32), d[2] & 0xfffff,
                              depth ? vmid : (d[2] >> 24) & 0xf, chain ? depth : depth + 1);
            }
            if (chain) {
                *skip = ~0u;
            }
        }
        break;
    case PKT3_EVENT_WRITE_EOP:                  /* event, addr lo, addr hi | sels, data lo, hi */
        if (n >= 5) {
            gw_gcn_cp_eop(s, q, (d[1] & ~3u) | ((uint64_t)(d[2] & 0xffff) << 32), (d[2] >> 29) & 7,
                          (d[2] >> 24) & 3, d[3] | ((uint64_t)d[4] << 32));
        }
        break;
    case PKT3_RELEASE_MEM:                      /* event, sels, addr lo, hi, data lo, hi */
        if (n >= 6) {
            gw_gcn_cp_eop(s, q, (d[2] & ~3u) | ((uint64_t)d[3] << 32), (d[1] >> 29) & 7,
                          (d[1] >> 24) & 3, d[4] | ((uint64_t)d[5] << 32));
        }
        break;
    case PKT3_COPY_DATA:                        /* ctl, src lo, hi, dst lo, hi */
        if (n >= 5) {
            uint32_t ss = d[0] & 0xf, ds = (d[0] >> 8) & 0xf;
            uint64_t src = d[1] | ((uint64_t)d[2] << 32), dst = d[3] | ((uint64_t)d[4] << 32);
            uint32_t v = ss == 0 ? gw_gcn_read32(s, src & 0xffff) :
                         ss == 5 ? (uint32_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10) :
                         ss == 2 ? src : gw_gcn_rd32(s, vmid, src);

            if (ds == 0) {
                gw_gcn_cp_wreg(s, dst & 0xffff, v);
            } else {
                gw_gcn_wr32(s, vmid, dst, v);
            }
        }
        break;
    case PKT3_DMA_DATA:                         /* ctl, src lo, hi, dst lo, hi, cmd (count) */
        if (n >= 6) {
            uint32_t ctl = d[0], cnt = d[5] & 0x1fffff;
            uint64_t src = d[1] | ((uint64_t)d[2] << 32), dst = d[3] | ((uint64_t)d[4] << 32);
            uint32_t ss = (ctl >> 29) & 3;
            uint8_t buf[256];

            while (cnt) {
                uint32_t c = MIN(cnt, sizeof(buf));

                if (ss == 2) {                  /* DATA: the source dword repeated */
                    for (i = 0; i < c; i += 4) {
                        stl_le_p(buf + i, d[1]);
                    }
                } else {
                    gw_gcn_vm_rw(s, vmid, src, buf, c, false);
                    src += c;
                }
                gw_gcn_vm_rw(s, vmid, dst, buf, c, true);
                dst += c;
                cnt -= c;
            }
        }
        break;
    case PKT3_SET_BASE:                         /* index, address lo, hi */
        if (n >= 3 && (d[0] & 0xf) == 1) {
            s->dispatch_base = d[1] | ((uint64_t)d[2] << 32);
        }
        break;
    case PKT3_DISPATCH_DIRECT:                  /* groups x, y, z, initiator */
        if (n >= 3) {
            gw_gcn_dispatch(s, vmid, d[0], d[1], d[2], n >= 4 ? d[3] : 0);
        }
        break;
    case PKT3_DISPATCH_INDIRECT:                /* offset from the SET_BASE address, initiator */
        if (n >= 1) {
            uint64_t a = s->dispatch_base + d[0];

            gw_gcn_dispatch(s, vmid, gw_gcn_rd32(s, vmid, a), gw_gcn_rd32(s, vmid, a + 4),
                            gw_gcn_rd32(s, vmid, a + 8), n >= 2 ? d[1] : 0);
        }
        break;
    case PKT3_PREAMBLE_CNTL:                    /* 3: the end of the clear state's registers */
        if (d[0] >> 28 == 3) {
            memcpy(s->clear_ctx, &s->regs[0xa000], sizeof(s->clear_ctx));
            s->clear_valid = true;
        }
        break;
    case PKT3_CLEAR_STATE:                      /* the context registers as the driver's preamble left them */
        if (s->clear_valid) {
            memcpy(&s->regs[0xa000], s->clear_ctx, sizeof(s->clear_ctx));
        }
        break;
    case PKT3_LOAD_CONTEXT_REG:                 /* address, first register, count: from memory (a clear value) */
        if (n >= 4) {
            uint64_t a = (d[0] & ~3u) | ((uint64_t)(d[1] & 0xffff) << 32);

            for (i = 0; i < (d[3] & 0x3fff); i++) {
                gw_gcn_cp_wreg(s, 0xa000 + (d[2] & 0xffff) + i, gw_gcn_rd32(s, vmid, a + i * 4));
            }
        }
        break;
    case PKT3_INDEX_TYPE:
        s->regs[0xc243] = d[0];
        break;
    case PKT3_INDEX_BASE:
        if (n >= 2) {
            s->index_base = d[0] | ((uint64_t)(d[1] & 0xffff) << 32);
        }
        break;
    case PKT3_INDEX_BUFFER_SIZE:
        s->index_count = d[0];
        break;
    case PKT3_NUM_INSTANCES:
        s->num_instances = d[0];
        break;
    case PKT3_DRAW_INDEX_AUTO:                  /* count, initiator */
        gw_gcn_draw(s, vmid, 0, 0, d[0], d[0]);
        break;
    case PKT3_DRAW_INDEX_2:                     /* indices there, base lo, hi, count, initiator */
        if (n >= 4) {
            gw_gcn_draw(s, vmid, d[1] | ((uint64_t)(d[2] & 0xffff) << 32), gw_gcn_index_size(s), d[3], d[0]);
        }
        break;
    case PKT3_DRAW_INDEX_OFFSET_2:              /* indices there, first, count, initiator */
        if (n >= 3) {
            gw_gcn_draw(s, vmid, s->index_base + (uint64_t)d[1] * gw_gcn_index_size(s), gw_gcn_index_size(s),
                        d[2], d[0]);
        }
        break;
    case PKT3_DRAW_INDIRECT:                    /* offset, base vertex and start instance registers */
    case PKT3_DRAW_INDEX_INDIRECT:
        if (n >= 3) {
            uint64_t a = s->dispatch_base + d[0];
            bool ix = op == PKT3_DRAW_INDEX_INDIRECT;
            uint32_t cnt = gw_gcn_rd32(s, vmid, a), first = gw_gcn_rd32(s, vmid, a + 8);

            s->num_instances = gw_gcn_rd32(s, vmid, a + 4);
            gw_gcn_cp_wreg(s, 0x2c00 + (d[1] & 0xffff), ix ? gw_gcn_rd32(s, vmid, a + 12) : first);
            gw_gcn_cp_wreg(s, 0x2c00 + (d[2] & 0xffff), gw_gcn_rd32(s, vmid, a + (ix ? 16 : 12)));
            if (s->num_instances) {
                gw_gcn_draw(s, vmid, ix ? s->index_base + (uint64_t)first * gw_gcn_index_size(s) : 0,
                            ix ? gw_gcn_index_size(s) : 0, cnt, ix ? s->index_count : cnt);
            }
        }
        break;
    case PKT3_EVENT_WRITE:                      /* ZPASS_DONE: each render backend's pixel count */
        if (n >= 3 && (d[0] & 0x3f) == 0x15) {
            uint64_t a = (d[1] & ~7u) | ((uint64_t)(d[2] & 0xffff) << 32);

            for (i = 0; i < 4; i++) {
                gw_gcn_wr64(s, vmid, a + i * 16, (i ? 0 : s->zpass) | 1ull << 63);
            }
        }
        break;
    case PKT3_SET_RESOURCES:
    case PKT3_UNMAP_QUEUES:
        break;
    case PKT3_MAP_QUEUES:
        if (n >= 6) {
            gw_gcn_map_queue(s, d);
        }
        break;
    case PKT3_QUERY_STATUS:                     /* ctl, dw2, addr lo, hi, data lo, hi */
        if (n >= 6) {
            gw_gcn_wr64(s, vmid, (d[2] & ~3u) | ((uint64_t)d[3] << 32), d[4] | ((uint64_t)d[5] << 32));
        }
        break;
    default:
        break;                                  /* state for the 3D engine: kept, not drawn */
    }
}

/* the packets of ndw dwords at va (a ring's part or an indirect buffer) */
static void gw_gcn_cp_stream(GWGcnState *s, struct gw_gcn_queue *q, uint32_t (*fetch)(GWGcnState *,
                             struct gw_gcn_queue *, uint32_t), uint32_t pos, uint32_t ndw, int vmid, int depth)
{
    uint32_t end = pos + ndw, skip = 0;
    uint32_t d[256];

    while (pos < end) {
        uint32_t h = fetch(s, q, pos++);
        uint32_t type = h >> 30, cnt, i, take;

        if (skip) {
            skip--;
            continue;
        }
        switch (type) {
        case 0:                                 /* registers from base */
            if (s->trace) {
                fprintf(stderr, "gw-gcn: ring %02x type0 %08x at %u\n", q->ring_id, h, pos - 1);
            }
            cnt = ((h >> 16) & 0x3fff) + 1;
            for (i = 0; i < cnt && pos < end; i++) {
                gw_gcn_cp_wreg(s, (h & 0xffff) + i, fetch(s, q, pos++));
            }
            break;
        case 2:
            break;
        case 3:
            cnt = ((h >> 16) & 0x3fff) + 1;
            if (s->trace && ((h >> 8) & 0xff) != PKT3_NOP) {
                fprintf(stderr, "gw-gcn: ring %02x pkt3 %02x n %u at %u\n", q->ring_id, (h >> 8) & 0xff, cnt, pos - 1);
            }
            take = MIN(cnt, ARRAY_SIZE(d));
            for (i = 0; i < cnt && pos < end; i++, pos++) {
                if (i < take) {
                    d[i] = fetch(s, q, pos);
                }
            }
            gw_gcn_cp_packet3(s, q, (h >> 8) & 0xff, d, MIN(i, take), vmid, depth, &skip);
            break;
        default:
            break;
        }
    }
}

static uint32_t gw_gcn_fetch_ring(GWGcnState *s, struct gw_gcn_queue *q, uint32_t pos)
{
    return gw_gcn_rd32(s, 0, q->base + (pos & (q->size_dw - 1)) * 4);
}

static uint32_t gw_gcn_fetch_ib(GWGcnState *s, struct gw_gcn_queue *q, uint32_t pos)
{
    return gw_gcn_rd32(s, q->ib_vmid, q->ib_base + pos * 4ULL);
}

static void gw_gcn_cp_run(GWGcnState *s, struct gw_gcn_queue *q, uint64_t va, uint32_t ndw, int vmid, int depth)
{
    uint64_t ob = q->ib_base;
    int ov = q->ib_vmid;

    q->ib_base = va;
    q->ib_vmid = vmid;
    gw_gcn_cp_stream(s, q, gw_gcn_fetch_ib, 0, ndw, vmid, depth);
    q->ib_base = ob;
    q->ib_vmid = ov;
}

/* run a queue from its read pointer to the write pointer */
static void gw_gcn_queue_kick(GWGcnState *s, struct gw_gcn_queue *q)
{
    uint32_t n;

    if (s->trace) {
        fprintf(stderr, "gw-gcn: kick ring %02x active %d size %u rptr %u wptr %u base %" PRIx64 "\n",
                q->ring_id, q->active, q->size_dw, q->rptr, q->wptr, q->base);
        fprintf(stderr, "gw-gcn: vm0 cntl %x start %x end %x pt %x fb %x\n", s->regs[mmVM_CONTEXT0_CNTL],
                s->regs[mmVM_CONTEXT0_PAGE_TABLE_START_ADDR], s->regs[mmVM_CONTEXT0_PAGE_TABLE_END_ADDR],
                s->regs[mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR], s->regs[mmMC_VM_FB_LOCATION]);
    }
    if (!q->active || !q->size_dw || q->busy) {
        return;
    }
    q->busy = true;
    while ((q->rptr & (q->size_dw - 1)) != (q->wptr & (q->size_dw - 1))) {
        uint32_t r = q->rptr & (q->size_dw - 1), w = q->wptr & (q->size_dw - 1);

        n = w > r ? w - r : q->size_dw - r + w;
        gw_gcn_cp_stream(s, q, gw_gcn_fetch_ring, r, n, 0, 0);
        q->rptr = (r + n) & (q->size_dw - 1);
        if (q->rptr_addr) {
            gw_gcn_wr32(s, 0, q->rptr_addr, q->rptr);
        }
        if (q->rptr_store) {
            *q->rptr_store = q->rptr;
        }
    }
    q->busy = false;
}

/* the graphics ring from its registers (CP_RB0_*) */
static void gw_gcn_gfx_ring_setup(GWGcnState *s)
{
    struct gw_gcn_queue *q = &s->gfx;

    q->base = ((uint64_t)s->regs[mmCP_RB0_BASE_HI] << 40) | ((uint64_t)s->regs[mmCP_RB0_BASE] << 8);
    q->size_dw = 2u << (s->regs[mmCP_RB0_CNTL] & 0x3f);
    q->rptr_addr = ((uint64_t)(s->regs[mmCP_RB0_RPTR_ADDR_HI] & 0xff) << 32) | (s->regs[mmCP_RB0_RPTR_ADDR] & ~3u);
    q->rptr_store = &s->regs[mmCP_RB0_RPTR];
    q->ring_id = 0;
    q->doorbell = (s->regs[mmCP_RB_DOORBELL_CONTROL] & 0x40000000) ?
                  (int)((s->regs[mmCP_RB_DOORBELL_CONTROL] >> 2) & 0x1fffff) : -1;
    q->active = !(s->regs[mmCP_ME_CNTL] & 0x10000000);
}

/* an HQD's registers to a compute queue (me 1-2, pipe, queue) */
static void gw_gcn_hqd_setup(GWGcnState *s, int me, int pipe, int queue)
{
    struct gw_gcn_queue *q = &s->hqd[me - 1][pipe][queue];
    uint32_t *h = s->hqd_regs[me - 1][pipe][queue];
    uint32_t db = h[mmCP_HQD_PQ_DOORBELL_CONTROL - HQD_FIRST];

    q->base = ((uint64_t)h[mmCP_HQD_PQ_BASE_HI - HQD_FIRST] << 40) | ((uint64_t)h[mmCP_HQD_PQ_BASE - HQD_FIRST] << 8);
    q->size_dw = 2u << (h[mmCP_HQD_PQ_CONTROL - HQD_FIRST] & 0x3f);
    q->rptr_addr = ((uint64_t)(h[mmCP_HQD_PQ_RPTR_REPORT_ADDR_HI - HQD_FIRST] & 0xffff) << 32) |
                   (h[mmCP_HQD_PQ_RPTR_REPORT_ADDR - HQD_FIRST] & ~3u);
    q->wptr_poll = ((uint64_t)(h[mmCP_HQD_PQ_WPTR_POLL_ADDR_HI - HQD_FIRST] & 0xffff) << 32) |
                   (h[mmCP_HQD_PQ_WPTR_POLL_ADDR - HQD_FIRST] & ~3u);
    q->doorbell = (db & 0x40000000) ? (int)((db >> 2) & 0x1fffff) : -1;
    q->rptr = h[mmCP_HQD_PQ_RPTR - HQD_FIRST];
    q->wptr = h[mmCP_HQD_PQ_WPTR - HQD_FIRST];
    q->rptr_store = &h[mmCP_HQD_PQ_RPTR - HQD_FIRST];
    q->ring_id = (me << 2) | pipe | (queue << 4);
    q->active = h[mmCP_HQD_ACTIVE - HQD_FIRST] & 1;
}

/* MAP_QUEUES from the KIQ: the queue's MQD (a register image) into its HQD */
static void gw_gcn_map_queue(GWGcnState *s, const uint32_t *d)
{
    int queue = (d[1] >> 26) & 7, pipe = (d[1] >> 29) & 3, me = ((d[1] >> 31) & 1) + 1;
    uint64_t mqd = d[2] | ((uint64_t)d[3] << 32);
    uint32_t *h = s->hqd_regs[me - 1][pipe][queue];
    uint32_t img[HQD_COUNT];
    int i;

    gw_gcn_vm_rw(s, 0, mqd + MQD_REGS_OFFSET, img, sizeof(img), false);
    for (i = 0; i < HQD_COUNT; i++) {
        h[i] = le32_to_cpu(img[i]);
    }
    h[mmCP_HQD_PQ_DOORBELL_CONTROL - HQD_FIRST] = (h[mmCP_HQD_PQ_DOORBELL_CONTROL - HQD_FIRST] & ~0x7ffffcu) |
                                                  (d[1] & 0x7ffffc) | 0x40000000;
    h[mmCP_HQD_ACTIVE - HQD_FIRST] = 1;
    gw_gcn_hqd_setup(s, me, pipe, queue);
}

/* SRBM_GFX_CNTL's selection of an HQD (me 1-2) or none */
static uint32_t *gw_gcn_hqd_sel(GWGcnState *s, int *me, int *pipe, int *queue)
{
    uint32_t sel = s->regs[mmSRBM_GFX_CNTL];

    *pipe = sel & 3;
    *me = (sel >> 2) & 3;
    *queue = (sel >> 8) & 7;
    if (*me < 1 || *me > 2) {
        return NULL;
    }
    return s->hqd_regs[*me - 1][*pipe][*queue];
}

/* a doorbell: the queue it belongs to takes the new write pointer */
static void gw_gcn_doorbell(GWGcnState *s, uint32_t index, uint32_t v)
{
    if (s->trace) {
        fprintf(stderr, "gw-gcn: doorbell %u <- %08x\n", index, v);
    }
    int me, p, qu;
    uint32_t ihdb = s->regs[mmIH_DOORBELL_RPTR];

    if ((ihdb & 0x10000000) && (ihdb & 0x1fffff) == index) {
        s->regs[mmIH_RB_RPTR] = v;              /* the interrupt ring's read pointer */
        gw_gcn_update_irq(s);
        return;
    }
    if (s->gfx.doorbell == (int)index) {
        s->gfx.wptr = v;
        gw_gcn_queue_kick(s, &s->gfx);
        return;
    }
    for (me = 0; me < 2; me++) {
        for (p = 0; p < 4; p++) {
            for (qu = 0; qu < 8; qu++) {
                struct gw_gcn_queue *q = &s->hqd[me][p][qu];

                if (q->active && q->doorbell == (int)index) {
                    q->wptr = v;
                    s->hqd_regs[me][p][qu][mmCP_HQD_PQ_WPTR - HQD_FIRST] = v;
                    gw_gcn_queue_kick(s, q);
                    return;
                }
            }
        }
    }
    gw_gcn_sdma_doorbell(s, index, v);
}
