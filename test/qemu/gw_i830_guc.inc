/*
 * The GuC of Intel's gen 12 and later graphics, what i915 and xe see of it
 * (part of gw_i830.c). The firmware does not run; the model does what it
 * does for the driver:
 *   - the DMA engine takes the GuC's and the HuC's image from the GGTT (its
 *     CSS header is looked at: another file ends as an RSA failure), the GuC
 *     reports ready, a GT or GuC reset puts it back in reset;
 *   - messages in the four scratch registers (SELF_CFG, CONTROL_CTB,
 *     GET_HWCONFIG) and in the command transport buffers, both ways, with
 *     the GuC to host interrupt;
 *   - contexts: register, enable, submit, disable, deregister; a submitted
 *     context runs at once as from an execlist port;
 *   - the HuC's authentication, TLB invalidations, SLPC's state page.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#define R_GUC_STATUS    0xc000
#define R_GUC_DMA       0xc300                  /* address 0 (low, high), address 1, size, control */
#define GUC_AT(g)       ((g) ? 0x380000 : 0)     /* the media GT's registers (Meteor Lake and later) */
#define GUC_SCRATCH(g)  ((g) ? 0x190310 : 0x190240)
#define R_GUC_NOTIFY    0x1901f0
#define R_MGUC_NOTIFY   0x190304
#define R_HUC_INFO      0xc1dc
#define GUC_CTX_N       65536
#define GUC_IRQ_DW0     25                      /* GT interrupt dword 0: the GuC; the media GT's: 24 */

static void gw_guc_reset(GWI830State *s, int g)
{
    struct GWGuc *G = &s->guc[g];
    G->up = G->ct = false;
    G->boot = 0;
    G->iir = 0;
    G->g2h_tail = 0;
    if (G->ctx) {
        memset(G->ctx, 0, sizeof(*G->ctx) * GUC_CTX_N);
    }
    REG(s, GUC_AT(g) + R_HUC_INFO) = 0;
}

static uint32_t gw_guc_status(GWI830State *s, int g)
{
    struct GWGuc *G = &s->guc[g];
    if (G->up) {                            /* boot ROM: jump passed; kernel ready; core up; authenticated */
        return (0x76u << 1) | (0xf0u << 8) | (1u << 16) | (2u << 30);
    }
    return 1 | (G->boot << 1);              /* the core in reset */
}

/* DMA_CTRL with START: the image goes from the GGTT to the WOPCM */
static void gw_guc_dma(GWI830State *s, int g, uint32_t v)
{
    struct GWGuc *G = &s->guc[g];
    uint64_t src = REG(s, GUC_AT(g) + R_GUC_DMA) | ((uint64_t)(REG(s, GUC_AT(g) + R_GUC_DMA + 4) & 0xffff) << 32);
    bool css = gw_g_ld32(s, src) == 6 && gw_g_ld32(s, src + 16) == 0x8086;

    REG(s, GUC_AT(g) + R_GUC_DMA + 0x14) = v & ~1u;         /* done at once */
    if (!(v & 1)) {
        return;
    }
    if (v & (1u << 9)) {
        G->huc = css;
    } else if (v & (1u << 4)) {
        if (!G->ctx) {
            G->ctx = g_malloc0(sizeof(*G->ctx) * GUC_CTX_N);
        }
        G->up = css;
        G->boot = css ? 0x76 : 0x50;        /* RSA failed */
    }
}

/* an HXG message to the host: header, the message, the tail, the interrupt */
static void gw_guc_g2h(GWI830State *s, int g, uint32_t fence, const uint32_t *m, int n)
{
    struct GWGuc *G = &s->guc[g];
    uint32_t size = G->g2h_size / 4, t = G->g2h_tail;
    int i;

    if (!G->ct || !size) {
        return;
    }
    gw_g_st32(s, G->g2h + t * 4, (fence << 16) | n);
    t = (t + 1) % size;
    for (i = 0; i < n; i++) {
        gw_g_st32(s, G->g2h + t * 4, m[i]);
        t = (t + 1) % size;
    }
    G->g2h_tail = t;
    gw_g_st32(s, G->g2h_desc + 4, t);
    if ((REG(s, 0x190038) >> 16) & ~(REG(s, 0x1900e8) >> (g ? 0 : 16)) & (1u << 15)) {
        G->iir |= 1u << 15;
        REG(s, R_GT_INTR_DW(0)) |= 1u << (GUC_IRQ_DW0 - g);
        gw_irq_update(s, 0);
    }
}

static void gw_guc_event(GWI830State *s, int g, uint32_t action, uint32_t a, uint32_t b, int n)
{
    uint32_t m[3] = { (1u << 31) | (1u << 28) | action, a, b };

    gw_guc_g2h(s, g, 0, m, 1 + n);
}

/* the engine of a context: GuC class and logical mask */
static uint32_t gw_guc_base(uint32_t cls, uint32_t mask)
{
    switch (cls) {
    case 1:
        return mask & 1 ? 0x1c0000 : 0x1d0000;
    case 2:
        return mask & 1 ? 0x1c8000 : 0x1d8000;
    case 3:
        return mask & 1 ? 0x22000 : 0x3ee000;   /* (Battlemage: BCS8 is the second one) */
    case 4:
        return mask & 1 ? 0x1a000 : mask & 2 ? 0x1c000 : mask & 4 ? 0x1e000 : 0x26000;
    }
    return 0x2000;
}

static void gw_guc_run(GWI830State *s, int g, uint32_t id)
{
    struct GWGuc *G = &s->guc[g];
    uint32_t pulses = 0;

    if (id >= GUC_CTX_N || !G->ctx[id].on || !G->ctx[id].lrca) {
        qemu_log_mask(LOG_GUEST_ERROR, "gw-i830: GuC: context %u submitted, not registered or not enabled\n", id);
        return;
    }
    gw_el_run(s, gw_guc_base(G->ctx[id].cls, G->ctx[id].mask), G->ctx[id].lrca, &pulses);
    if (pulses) {
        gw_irq_update(s, pulses);
    }
}

/* the hardware configuration table: key, length, value (one slice, five
 * dual subslices of 16 units: the GT2 of Alder Lake P) */
static const uint32_t gw_guc_hwcfg[] = {
    1, 1, 1,  2, 1, 6,  3, 1, 16,  4, 1, 2,  15, 1, 7,  16, 1, 546,  17, 1, 336,  18, 1, 546,  19, 1, 546,
    21, 1, 448,  23, 1, 1,  24, 1, 0,  25, 1, 2,  26, 1, 1,  27, 1, 1,  63, 1, 1,  70, 1, 6,  64, 1, 128,
};

/* a request; the answer: data 0 (28 bits), or -1 for a failure */
static int gw_guc_request(GWI830State *s, int g, const uint32_t *m, int n)
{
    struct GWGuc *G = &s->guc[g];
    uint32_t a = m[0] & 0xffff, id = n > 1 ? m[1] : 0;
    uint64_t v = n > 3 ? m[2] | ((uint64_t)m[3] << 32) : n > 2 ? m[2] : 0;
    int i, r;

    switch (a) {
    case 0x0508:                                /* SELF_CFG: key and length, value */
        switch (id >> 16) {
        case 0x0902: G->h2g = v; return 1;
        case 0x0903: G->h2g_desc = v; return 1;
        case 0x0904: G->h2g_size = (uint32_t)v; return 1;
        case 0x0905: G->g2h = v; return 1;
        case 0x0906: G->g2h_desc = v; return 1;
        case 0x0907: G->g2h_size = (uint32_t)v; return 1;
        }
        return 0;                               /* an unknown key: none taken */
    case 0x4509:                                /* CONTROL_CTB */
        G->ct = id & 1;
        G->g2h_tail = 0;
        return 0;
    case 0x4100:                                /* GET_HWCONFIG: address (64 bits), size */
        if (n > 3 && m[3]) {
            for (i = 0; i < ARRAY_SIZE(gw_guc_hwcfg) && (uint32_t)i * 4 < m[3]; i++) {
                gw_g_st32(s, id + i * 4, gw_guc_hwcfg[i]);
            }
        }
        return sizeof(gw_guc_hwcfg);
    case 0x0509:                                /* scheduling policies: how many were taken */
        for (i = 1, r = 0; i < n; i += 1 + (m[i] & 0xffff)) {
            r++;
        }
        return r;
    case 0x4000:                                /* AUTHENTICATE_HUC */
        if (G->huc) {
            REG(s, GUC_AT(g) + R_HUC_INFO) = 1;
        }
        return 0;
    case 0x3003:                                /* SLPC: the event, two arguments */
        if (n > 2 && ((m[1] >> 8) & 0xff) == 0) {
            gw_g_st32(s, m[2] + 4, 3);          /* reset: running */
        } else if (n > 2 && ((m[1] >> 8) & 0xff) == 5) {
            gw_g_st32(s, m[2] + 128, 1);        /* task state: GTPERF on, frequencies (16.67 MHz) */
            gw_g_st32(s, m[2] + 132, s->xe2 ? 171 | (24u << 8) | (171u << 16) | (24u << 24) :
                      78 | (18u << 8) | (78u << 16) | (18u << 24));
        }
        return 0;
    case 0x4502:                                /* REGISTER_CONTEXT */
        if (n > 11 && m[2] < GUC_CTX_N) {
            G->ctx[m[2]].cls = m[3];
            G->ctx[m[2]].mask = m[4];
            G->ctx[m[2]].lrca = m[10] | ((uint64_t)m[11] << 32);
            G->ctx[m[2]].on = false;
        }
        return 0;
    case 0x4503:                                /* DEREGISTER_CONTEXT */
        if (id < GUC_CTX_N) {
            memset(&G->ctx[id], 0, sizeof(G->ctx[id]));
        }
        gw_guc_event(s, g, 0x4600, id, 0, 1);
        return 0;
    case 0x1000:                                /* SCHED_CONTEXT */
        gw_guc_run(s, g, id);
        return 0;
    case 0x1001:                                /* SCHED_CONTEXT_MODE_SET */
        if (id < GUC_CTX_N && n > 2) {
            G->ctx[id].on = m[2] & 1;
            if (m[2] & 1) {
                gw_guc_run(s, g, id);
            }
            gw_guc_event(s, g, 0x1002, id, m[2], 2);
        }
        return 0;
    case 0x7000:                                /* TLB_INVALIDATION: done, with its number */
        gw_guc_event(s, g, 0x7001, id, 0, 1);
        return 0;
    }
    return 0;                                   /* policies, logging and the rest: taken */
}

static void gw_guc_notify(GWI830State *s, int g)
{
    struct GWGuc *G = &s->guc[g];
    uint32_t m[256], h, head, tail, size, n, i;
    int r, guard = 0;

    if (!G->up) {
        return;
    }
    if (REG(s, GUC_SCRATCH(g)) && !(REG(s, GUC_SCRATCH(g)) & (1u << 31))) {
        for (i = 0; i < 4; i++) {
            m[i] = REG(s, GUC_SCRATCH(g) + i * 4);
        }
        r = gw_guc_request(s, g, m, 4);
        REG(s, GUC_SCRATCH(g)) = r < 0 ? (1u << 31) | (6u << 28) | 1 : (1u << 31) | (7u << 28) | (uint32_t)r;
    }
    if (!G->ct || G->busy) {
        return;
    }
    G->busy = true;
    size = G->h2g_size / 4;
    head = gw_g_ld32(s, G->h2g_desc);
    while (size && (tail = gw_g_ld32(s, G->h2g_desc + 4)) != head && tail < size && guard++ < 4096) {
        h = gw_g_ld32(s, G->h2g + head * 4);
        n = h & 0xff;
        for (i = 0; i < n; i++) {
            m[i] = gw_g_ld32(s, G->h2g + ((head + 1 + i) % size) * 4);
        }
        head = (head + 1 + n) % size;
        gw_g_st32(s, G->h2g_desc, head);
        if (!n) {
            continue;
        }
        r = gw_guc_request(s, g, m, n);
        if (((m[0] >> 28) & 7) == 0) {          /* a request wants its answer (fast ones and events do not) */
            uint32_t a = r < 0 ? (1u << 31) | (6u << 28) | 1 : (1u << 31) | (7u << 28) | (uint32_t)r;

            gw_guc_g2h(s, g, h >> 16, &a, 1);
        }
    }
    G->busy = false;
}

/* the GuC's registers; false: not one of them */
static bool gw_guc_write(GWI830State *s, hwaddr r, uint32_t v)
{
    int g = s->xe2 && r >= GUC_AT(1);
    hwaddr o = r - GUC_AT(g);

    switch (o) {
    case R_GUC_STATUS:
        return true;
    case R_GUC_DMA + 0x14:
        gw_guc_dma(s, g, v);
        return true;
    case 0xc050:                                /* GUC_WOPCM_SIZE and DMA_GUC_WOPCM_OFFSET: locked and valid once written */
    case 0xc340:
        if (!(REG(s, r) & 1)) {
            REG(s, r) = v | 1;
        }
        return true;
    case R_GUC_NOTIFY:
        gw_guc_notify(s, 0);
        return true;
    case R_MGUC_NOTIFY:
        if (s->xe2) {
            gw_guc_notify(s, 1);
        }
        return s->xe2;
    }
    return false;
}
