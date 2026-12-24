/*
 * gw-gcn: the system DMA engines (SDMA 3, two instances): their graphics
 * queue as amdgpu drives it (copies, fills, writes, page table entries,
 * fences and traps).
 *
 * Included by gw_gcn.c after gw_gcn_cp.inc.
 *
 * Copyright (c) 2026 GPUWIN contributors.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#define mmSDMA0_F32_CNTL        0x3412
#define mmSDMA0_GFX_RB_CNTL     0x3480
#define mmSDMA0_GFX_RB_BASE     0x3481
#define mmSDMA0_GFX_RB_BASE_HI  0x3482
#define mmSDMA0_GFX_RB_RPTR     0x3483
#define mmSDMA0_GFX_RB_WPTR     0x3484
#define mmSDMA0_GFX_RB_RPTR_ADDR_HI 0x3488
#define mmSDMA0_GFX_RB_RPTR_ADDR_LO 0x3489
#define mmSDMA0_GFX_DOORBELL    0x3492
#define SDMA_STRIDE             0x200           /* SDMA1 */

#define SRC_SDMA_TRAP           224             /* VISLANDS30_IV_SRCID_SDMA_TRAP */

#define SDMA_OP_NOP             0
#define SDMA_OP_COPY            1
#define SDMA_OP_WRITE           2
#define SDMA_OP_INDIRECT        4
#define SDMA_OP_FENCE           5
#define SDMA_OP_TRAP            6
#define SDMA_OP_SEM             7
#define SDMA_OP_POLL_REGMEM     8
#define SDMA_OP_COND_EXE        9
#define SDMA_OP_ATOMIC          10
#define SDMA_OP_CONST_FILL      11
#define SDMA_OP_GEN_PTEPDE      12
#define SDMA_OP_TIMESTAMP       13
#define SDMA_OP_SRBM_WRITE      14

static bool gw_gcn_sdma_reg(uint32_t r, int *inst, uint32_t *base)
{
    if (r >= 0x3400 && r < 0x3400 + 2 * SDMA_STRIDE) {
        *inst = (r - 0x3400) / SDMA_STRIDE;
        *base = r - *inst * SDMA_STRIDE;
        return true;
    }
    return false;
}

static void gw_gcn_sdma_setup(GWGcnState *s, int i)
{
    struct gw_gcn_queue *q = &s->sdma[i];
    uint32_t o = i * SDMA_STRIDE, cntl = s->regs[mmSDMA0_GFX_RB_CNTL + o];
    uint32_t db = s->regs[mmSDMA0_GFX_DOORBELL + o];

    q->base = ((uint64_t)s->regs[mmSDMA0_GFX_RB_BASE_HI + o] << 40) | ((uint64_t)s->regs[mmSDMA0_GFX_RB_BASE + o] << 8);
    q->size_dw = 1u << ((cntl >> 1) & 0x1f);
    q->rptr_addr = (cntl & 0x1000) ? ((uint64_t)s->regs[mmSDMA0_GFX_RB_RPTR_ADDR_HI + o] << 32) |
                                     (s->regs[mmSDMA0_GFX_RB_RPTR_ADDR_LO + o] & ~3u) : 0;
    q->doorbell = (db & 0x10000000) ? (int)(db & 0x1fffff) : -1;
    q->ring_id = i;
    q->active = (cntl & 1) && !(s->regs[mmSDMA0_F32_CNTL + o] & 1);
}

/* one SDMA packet at pos; returns its length in dwords */
static uint32_t gw_gcn_sdma_packet(GWGcnState *s, struct gw_gcn_queue *q, uint32_t (*fetch)(GWGcnState *,
                                   struct gw_gcn_queue *, uint32_t), uint32_t pos, int vmid, int depth)
{
    uint32_t h = fetch(s, q, pos), op = h & 0xff, sub = (h >> 8) & 0xff, i;
#define D(k) fetch(s, q, pos + (k))
#define A64(k) (D(k) | ((uint64_t)D((k) + 1) << 32))

    switch (op) {
    case SDMA_OP_NOP:
        return 1 + ((h >> 16) & 0x3fff);
    case SDMA_OP_COPY:
        if (sub == 0) {                         /* linear: bytes, param, src, dst */
            uint32_t n = D(1) & 0x3fffff;
            uint64_t src = A64(3), dst = A64(5);
            uint8_t buf[4096];

            if (s->trace) {
                uint64_t mc = 0;
                bool sys = false, ok = gw_gcn_vm_xlate(s, vmid, src, &mc, &sys);

                fprintf(stderr, "gw-gcn: SDMA copy %u bytes %" PRIx64 " (vmid %d: %s %" PRIx64 "%s) -> %" PRIx64
                        ", first %08x\n", n, src, vmid, ok ? "mc" : "fault", mc, sys ? " system" : "", dst,
                        gw_gcn_rd32(s, vmid, src));
            }

            while (n) {
                uint32_t c = MIN(n, sizeof(buf));

                gw_gcn_vm_rw(s, vmid, src, buf, c, false);
                gw_gcn_vm_rw(s, vmid, dst, buf, c, true);
                src += c;
                dst += c;
                n -= c;
            }
            return 7;
        }
        return 7;                               /* tiled copies: not used by the kernel */
    case SDMA_OP_WRITE: {                       /* dst, count (dwords), data */
        uint64_t dst = A64(1);
        uint32_t n = D(3) & 0x3fffff;

        for (i = 0; i < n; i++) {
            gw_gcn_wr32(s, vmid, dst + i * 4, D(4 + i));
        }
        return 4 + n;
    }
    case SDMA_OP_INDIRECT: {                    /* base, size, csa */
        uint64_t ob = q->ib_base;
        int ov = q->ib_vmid;

        if (depth == 0) {
            uint32_t len = D(3) & 0xfffff, p = 0;

            q->ib_base = A64(1) & ~0x1fULL;
            q->ib_vmid = (h >> 16) & 0xf;
            while (p < len) {
                p += gw_gcn_sdma_packet(s, q, gw_gcn_fetch_ib, p, q->ib_vmid, 1);
            }
            q->ib_base = ob;
            q->ib_vmid = ov;
        }
        return 6;
    }
    case SDMA_OP_FENCE:                         /* addr, data */
        gw_gcn_wr32(s, vmid, A64(1) & ~3ULL, D(3));
        return 4;
    case SDMA_OP_TRAP:
        gw_gcn_ih_push(s, SRC_SDMA_TRAP, D(1) & 0xfffffff, q->ring_id, 0);
        return 2;
    case SDMA_OP_SEM:
        return 3;
    case SDMA_OP_POLL_REGMEM:                   /* the HDP flush or a fence wait: met */
        if (h & (1u << 26)) {
            gw_gcn_write32(s, D(2) >> 2, D(3));
        }
        return 6;
    case SDMA_OP_COND_EXE:
        return 5;
    case SDMA_OP_ATOMIC:
        return 8;
    case SDMA_OP_CONST_FILL: {                  /* dst, data, bytes */
        uint64_t dst = A64(1);
        uint32_t v = cpu_to_le32(D(3)), n = D(4) & 0x3fffff;
        uint8_t buf[4096];

        for (i = 0; i < sizeof(buf); i += 4) {
            memcpy(buf + i, &v, 4);
        }
        while (n) {
            uint32_t c = MIN(n, sizeof(buf));

            gw_gcn_vm_rw(s, vmid, dst, buf, c, true);
            dst += c;
            n -= c;
        }
        return 5;
    }
    case SDMA_OP_GEN_PTEPDE: {                  /* pe, flags, addr, incr, count */
        uint64_t pe = A64(1), flags = A64(3), addr = A64(5), incr = A64(7);
        uint32_t n = D(9) & 0x7ffff;

        for (i = 0; i < n; i++) {
            gw_gcn_wr64(s, vmid, pe + i * 8ULL, (addr + i * incr) | flags);
        }
        return 10;
    }
    case SDMA_OP_TIMESTAMP:
        if (sub != 0) {
            gw_gcn_wr64(s, vmid, A64(1), qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10);
        }
        return 3;
    case SDMA_OP_SRBM_WRITE:                    /* reg, value */
        gw_gcn_write32(s, D(1) & 0xffff, D(2));
        return 3;
    default:
        if (s->trace) {
            fprintf(stderr, "gw-gcn: SDMA%d op %u\n", q->ring_id, op);
        }
        return 1;
    }
#undef D
#undef A64
}

static void gw_gcn_sdma_kick(GWGcnState *s, int i)
{
    struct gw_gcn_queue *q = &s->sdma[i];
    uint32_t o = i * SDMA_STRIDE;

    if (!q->active || !q->size_dw || q->busy) {
        return;
    }
    q->busy = true;
    while (q->rptr != q->wptr) {
        uint32_t m = q->size_dw - 1, left = (q->wptr - q->rptr) & m;
        uint32_t len = gw_gcn_sdma_packet(s, q, gw_gcn_fetch_ring, q->rptr, 0, 0);

        q->rptr = len >= left ? q->wptr : (q->rptr + len) & m;
    }
    s->regs[mmSDMA0_GFX_RB_RPTR + o] = q->rptr << 2;
    if (q->rptr_addr) {
        gw_gcn_wr32(s, 0, q->rptr_addr, q->rptr << 2);
    }
    q->busy = false;
}

static void gw_gcn_sdma_doorbell(GWGcnState *s, uint32_t index, uint32_t v)
{
    int i;

    for (i = 0; i < 2; i++) {
        if (s->sdma[i].active && s->sdma[i].doorbell == (int)index) {
            s->sdma[i].wptr = (v >> 2) & (s->sdma[i].size_dw - 1);
            s->regs[mmSDMA0_GFX_RB_WPTR + i * SDMA_STRIDE] = v;
            gw_gcn_sdma_kick(s, i);
            return;
        }
    }
    if (s->trace) {
        fprintf(stderr, "gw-gcn: doorbell %u <- %08x (no queue)\n", index, v);
    }
}

/* a register write in an SDMA instance's block; true if taken */
static bool gw_gcn_sdma_write(GWGcnState *s, uint32_t r, uint32_t v)
{
    int i;
    uint32_t b;

    if (!gw_gcn_sdma_reg(r, &i, &b)) {
        return false;
    }
    s->regs[r] = v;
    switch (b) {
    case mmSDMA0_GFX_RB_RPTR:
        s->sdma[i].rptr = (v >> 2) & (s->sdma[i].size_dw ? s->sdma[i].size_dw - 1 : 0);
        break;
    case mmSDMA0_GFX_RB_WPTR:
        gw_gcn_sdma_setup(s, i);
        s->sdma[i].wptr = (v >> 2) & (s->sdma[i].size_dw ? s->sdma[i].size_dw - 1 : 0);
        gw_gcn_sdma_kick(s, i);
        break;
    case mmSDMA0_F32_CNTL:
    case mmSDMA0_GFX_RB_CNTL:
    case mmSDMA0_GFX_RB_BASE:
    case mmSDMA0_GFX_RB_BASE_HI:
    case mmSDMA0_GFX_RB_RPTR_ADDR_HI:
    case mmSDMA0_GFX_RB_RPTR_ADDR_LO:
    case mmSDMA0_GFX_DOORBELL:
        gw_gcn_sdma_setup(s, i);
        gw_gcn_sdma_kick(s, i);
        break;
    }
    return true;
}
