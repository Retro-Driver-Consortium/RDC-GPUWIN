/*
 * gw-gcn: the video engines as amdgpu drives them: UVD 6 (its decode ring
 * through the RBC, its two encode rings) and VCE 3 (three rings). The
 * VCPUs start, take their firmware, run the rings' fences, traps and
 * indirect buffers; the decode and encode work itself is not done (the
 * session messages are accepted).
 *
 * Included by gw_gcn.c.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#define mmUVD_GPCOM_VCPU_CMD    0x3bc3
#define mmUVD_GPCOM_VCPU_DATA0  0x3bc4
#define mmUVD_GPCOM_VCPU_DATA1  0x3bc5
#define mmUVD_RB_BASE_LO2       0x3c21
#define mmUVD_RB_BASE_HI2       0x3c22
#define mmUVD_RB_SIZE2          0x3c23
#define mmUVD_RB_RPTR2          0x3c24
#define mmUVD_RB_WPTR2          0x3c25
#define mmUVD_RB_BASE_LO        0x3c26
#define mmUVD_RB_BASE_HI        0x3c27
#define mmUVD_RB_SIZE           0x3c28
#define mmUVD_RB_RPTR           0x3c29
#define mmUVD_RB_WPTR           0x3c2a
#define mmUVD_LMI_RBC_IB_64BIT_BAR_HIGH 0x3c66
#define mmUVD_LMI_RBC_IB_64BIT_BAR_LOW 0x3c67
#define mmUVD_LMI_RBC_RB_64BIT_BAR_HIGH 0x3c68
#define mmUVD_LMI_RBC_RB_64BIT_BAR_LOW 0x3c69
#define mmUVD_VCPU_CNTL         0x3d98
#define mmUVD_SOFT_RESET        0x3da0
#define mmUVD_LMI_RBC_IB_VMID   0x3da1
#define mmUVD_RBC_IB_SIZE       0x3da2
#define mmUVD_RBC_RB_RPTR       0x3da4
#define mmUVD_RBC_RB_WPTR       0x3da5
#define mmUVD_RBC_RB_CNTL       0x3da9
#define mmUVD_STATUS            0x3daf
#define mmUVD_CONTEXT_ID        0x3dbd

#define mmVCE_STATUS            0x8001
#define mmVCE_VCPU_CNTL         0x8005
#define mmVCE_SOFT_RESET        0x8048

#define SRC_UVD_ENC0            119             /* VISLANDS30_IV_SRCID_UVD_ENC_GEN_PURP */
#define SRC_UVD                 124             /* VISLANDS30_IV_SRCID_UVD_SYSTEM_MESSAGE */
#define SRC_VCE_TRAP            167             /* VISLANDS30_IV_SRCID_VCE_TRAP */

#define VENC_NO_OP              0x000
#define VENC_END                0x001
#define VENC_IB                 0x002
#define VENC_FENCE              0x003
#define VENC_TRAP               0x004
#define VENC_IB_AUTO            0x005
#define VENC_SEMAPHORE          0x006
#define VENC_IB_VM              0x102
#define VENC_WAIT_GE            0x106
#define VENC_UPDATE_PTB         0x107
#define VENC_FLUSH_TLB          0x108

/* the rings in VCE style (VCE 3, UVD's encode rings): base lo, hi, size
 * (dwords), rptr, wptr registers */
static const struct {
    uint16_t base_lo, base_hi, size, rptr, wptr;
    uint8_t src, data;                          /* the trap's interrupt */
} gw_gcn_venc_rings[5] = {
    { mmUVD_RB_BASE_LO, mmUVD_RB_BASE_HI, mmUVD_RB_SIZE, mmUVD_RB_RPTR, mmUVD_RB_WPTR, SRC_UVD_ENC0, 0 },
    { mmUVD_RB_BASE_LO2, mmUVD_RB_BASE_HI2, mmUVD_RB_SIZE2, mmUVD_RB_RPTR2, mmUVD_RB_WPTR2, SRC_UVD_ENC0 + 1, 0 },
    { 0x8060, 0x8061, 0x8062, 0x8063, 0x8064, SRC_VCE_TRAP, 0 },        /* VCE_RB_*  */
    { 0x805b, 0x805c, 0x805d, 0x805e, 0x805f, SRC_VCE_TRAP, 1 },        /* VCE_RB_*2 */
    { 0x80d4, 0x80d5, 0x80d6, 0x80d7, 0x80d8, SRC_VCE_TRAP, 2 },        /* VCE_RB_*3 */
};

/* the commands of a VCE-style ring or indirect buffer; returns false at END */
static void gw_gcn_venc_run(GWGcnState *s, int ring, uint64_t base, uint32_t size, uint32_t pos,
                            uint32_t end, int vmid, int depth)
{
    while (pos != end) {
#define V(k) gw_gcn_rd32(s, vmid, base + ((size ? (pos + (k)) % size : pos + (k)) * 4ULL))
        uint32_t c = V(0), n = 1;

        switch (c) {
        case VENC_FENCE:
            gw_gcn_wr32(s, vmid, V(1) | ((uint64_t)V(2) << 32), V(3));
            n = 4;
            break;
        case VENC_TRAP:
            gw_gcn_ih_push(s, gw_gcn_venc_rings[ring].src, gw_gcn_venc_rings[ring].data, 0, 0);
            break;
        case VENC_IB:
        case VENC_IB_AUTO:
            if (depth == 0) {
                gw_gcn_venc_run(s, ring, V(1) | ((uint64_t)V(2) << 32), 0, 0, V(3), 0, 1);
            }
            n = 4;
            break;
        case VENC_IB_VM:
            if (depth == 0) {
                gw_gcn_venc_run(s, ring, V(2) | ((uint64_t)V(3) << 32), 0, 0, V(4), V(1) & 0xf, 1);
            }
            n = 5;
            break;
        case VENC_SEMAPHORE:
        case VENC_WAIT_GE:
            n = 4;
            break;
        case VENC_UPDATE_PTB:
            n = 3;
            break;
        case VENC_FLUSH_TLB:
            n = 2;
            break;
        case VENC_END:
        case VENC_NO_OP:
            break;
        default:
            if (depth) {                        /* a session message: its size leads it */
                n = c >= 8 && c < 0x10000 ? c / 4 : 1;
            }
            break;
        }
#undef V
        if (size) {
            uint32_t left = (end - pos + size) % size;

            pos = n >= left ? end : (pos + n) % size;
        } else {
            pos = pos + n >= end ? end : pos + n;
        }
    }
}

static void gw_gcn_venc_kick(GWGcnState *s, int ring)
{
    const typeof(gw_gcn_venc_rings[0]) *r = &gw_gcn_venc_rings[ring];
    uint64_t base = s->regs[r->base_lo] | ((uint64_t)s->regs[r->base_hi] << 32);
    uint32_t size = s->regs[r->size], rp = s->regs[r->rptr], wp = s->regs[r->wptr];

    if (!size || rp == wp) {
        return;
    }
    gw_gcn_venc_run(s, ring, base, size, rp % size, wp % size, 0, 0);
    s->regs[r->rptr] = wp;
}

/* UVD's decode ring: PM4 type 0 register writes the VCPU acts on */
static void gw_gcn_uvd_wreg(GWGcnState *s, uint32_t reg, uint32_t v, int vmid, int depth);

static void gw_gcn_uvd_stream(GWGcnState *s, uint64_t base, uint32_t size, uint32_t pos, uint32_t end,
                              int vmid, int depth)
{
    while (pos != end) {
#define U(k) gw_gcn_rd32(s, vmid, base + ((size ? (pos + (k)) % size : pos + (k)) * 4ULL))
        uint32_t h = U(0), n = 1, i;

        if ((h >> 30) == 0) {                   /* registers from base */
            uint32_t cnt = ((h >> 16) & 0x3fff) + 1;

            for (i = 0; i < cnt; i++) {
                gw_gcn_uvd_wreg(s, (h & 0xffff) + i, U(1 + i), vmid, depth);
            }
            n = 1 + cnt;
        } else if ((h >> 30) == 3) {
            n = 2 + ((h >> 16) & 0x3fff);
        }
#undef U
        if (size) {
            uint32_t left = (end - pos + size) % size;

            pos = n >= left ? end : (pos + n) % size;
        } else {
            pos = pos + n >= end ? end : pos + n;
        }
    }
}

static void gw_gcn_uvd_wreg(GWGcnState *s, uint32_t reg, uint32_t v, int vmid, int depth)
{
    if (reg >= MMIO_SIZE / 4) {
        return;
    }
    s->regs[reg] = v;
    switch (reg) {
    case mmUVD_GPCOM_VCPU_CMD:
        if (v == 0 && s->regs[mmUVD_GPCOM_VCPU_DATA0]) {        /* the fence: CONTEXT_ID to the address */
            gw_gcn_wr32(s, vmid, s->regs[mmUVD_GPCOM_VCPU_DATA0] |
                        ((uint64_t)(s->regs[mmUVD_GPCOM_VCPU_DATA1] & 0xff) << 32), s->regs[mmUVD_CONTEXT_ID]);
        } else if (v == 2) {                    /* the trap */
            gw_gcn_ih_push(s, SRC_UVD, 0, 0, 0);
        }
        break;
    case mmUVD_RBC_IB_SIZE:
        if (depth == 0) {
            gw_gcn_uvd_stream(s, s->regs[mmUVD_LMI_RBC_IB_64BIT_BAR_LOW] |
                              ((uint64_t)s->regs[mmUVD_LMI_RBC_IB_64BIT_BAR_HIGH] << 32), 0, 0, v,
                              s->regs[mmUVD_LMI_RBC_IB_VMID] & 0xf, 1);
        }
        break;
    }
}

static void gw_gcn_uvd_kick(GWGcnState *s)
{
    uint32_t cntl = s->regs[mmUVD_RBC_RB_CNTL];
    uint32_t size = (1u << (cntl & 0x1f)) / 4;  /* RB_BUFSZ: log2 bytes */
    uint64_t base = s->regs[mmUVD_LMI_RBC_RB_64BIT_BAR_LOW] |
                    ((uint64_t)s->regs[mmUVD_LMI_RBC_RB_64BIT_BAR_HIGH] << 32);
    uint32_t rp = s->regs[mmUVD_RBC_RB_RPTR], wp = s->regs[mmUVD_RBC_RB_WPTR];

    if ((cntl & 0x10000) || !size || rp == wp || !(s->regs[mmUVD_STATUS] & 1)) {
        return;                                 /* RB_NO_FETCH, or the VCPU not running */
    }
    gw_gcn_uvd_stream(s, base, size, rp % size, wp % size, 0, 0);
    s->regs[mmUVD_RBC_RB_RPTR] = wp;
}

/* a register write in the video engines' blocks; true if taken */
static bool gw_gcn_mm_write(GWGcnState *s, uint32_t r, uint32_t v)
{
    int i;

    switch (r) {
    case mmUVD_SOFT_RESET:
    case mmUVD_VCPU_CNTL:
        s->regs[r] = v;
        /* the VCPU runs its firmware once clocked and out of reset */
        if ((s->regs[mmUVD_VCPU_CNTL] & 0x200) && !(s->regs[mmUVD_SOFT_RESET] & 0x8)) {
            s->regs[mmUVD_STATUS] |= 0x3;       /* running, VCPU report */
        } else {
            s->regs[mmUVD_STATUS] &= ~1u;
        }
        return true;
    case mmUVD_RBC_RB_WPTR:
    case mmUVD_RBC_RB_CNTL:
        s->regs[r] = v;
        gw_gcn_uvd_kick(s);
        return true;
    case mmVCE_SOFT_RESET:
    case mmVCE_VCPU_CNTL:
        s->regs[r] = v;
        if ((s->regs[mmVCE_VCPU_CNTL] & 1) && !(s->regs[mmVCE_SOFT_RESET] & 1)) {
            s->regs[mmVCE_STATUS] |= 0x2;       /* the firmware loaded */
        }
        return true;
    }
    for (i = 0; i < 5; i++) {
        if (r == gw_gcn_venc_rings[i].wptr) {
            s->regs[r] = v;
            gw_gcn_venc_kick(s, i);
            return true;
        }
    }
    return false;
}
