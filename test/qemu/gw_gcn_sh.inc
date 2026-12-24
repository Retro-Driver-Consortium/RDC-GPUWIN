/*
 * GPUWIN QEMU GCN model - the shader core (included by gw_gcn.c)
 *
 * Runs compute dispatches (PM4 DISPATCH_DIRECT / DISPATCH_INDIRECT) of
 * GCN 3 (GFX8: Tonga, Fiji, Polaris) shader code the way the hardware's
 * compute units do: workgroups of 64-lane waves, the scalar ALU and
 * memory, the vector ALU with its execution mask, buffer (MUBUF, MTBUF),
 * flat and LDS (DS) memory, s_barrier between the waves of a group. The
 * opcode numbers come from gw_gcn_isa.h (MKGCNISA.PY, from Mesa's ACO
 * tables). An instruction the core does not have ends the wave and is
 * reported (with the "trace" property on) with its encoding, so that the
 * set grows from the code the drivers really send.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

#include <math.h>
#include "gw_gcn_isa.h"

#define mmCOMPUTE_DISPATCH_INITIATOR    0x2e00
#define mmCOMPUTE_DIM_X                 0x2e01
#define mmCOMPUTE_START_X               0x2e04
#define mmCOMPUTE_NUM_THREAD_X          0x2e07
#define mmCOMPUTE_PGM_LO                0x2e0c
#define mmCOMPUTE_PGM_HI                0x2e0d
#define mmCOMPUTE_PGM_RSRC1             0x2e12
#define mmCOMPUTE_PGM_RSRC2             0x2e13
#define mmCOMPUTE_TMPRING_SIZE          0x2e18
#define mmCOMPUTE_USER_DATA_0           0x2e40

#define SH_WAVE         64
#define SH_MAX_WAVES    16              /* 1024 threads a group */
#define SH_LDS          65536
#define SH_STEPS        (1u << 24)      /* instructions a wave may run, then it is stopped */

/* operand codes */
#define SRC_VCC_LO      106
#define SRC_VCC_HI      107
#define SRC_M0          124
#define SRC_EXEC_LO     126
#define SRC_EXEC_HI     127
#define SRC_VCCZ        251
#define SRC_EXECZ       252
#define SRC_SCC         253
#define SRC_LITERAL     255
#define SRC_SDWA        249
#define SRC_DPP         250

struct gw_exp;

struct gw_wave {
    uint32_t s[104];
    uint32_t v[256][SH_WAVE];
    uint64_t exec, vcc;
    uint32_t m0;
    bool scc;
    uint64_t pc;
    bool done, barrier;
    uint32_t steps;
    uint32_t tmp_base;                  /* this wave's scratch, per lane after it */
    uint32_t op[2][SH_WAVE];            /* SDWA and DPP operands made ready (codes 512, 513) */
    struct gw_exp *gfx;                 /* a wave of the 3D engine (gw_gcn_gfx.inc) */
};

struct gw_group {
    struct gw_wave *w;
    int nwaves;
    uint8_t *lds;
    int vmid;
    uint64_t scratch;                   /* the dispatch's scratch ring (unused for now) */
};

static float sh_f(uint32_t v)
{
    float f;

    memcpy(&f, &v, 4);
    return f;
}

static uint32_t sh_u(float f)
{
    uint32_t v;

    memcpy(&v, &f, 4);
    return v;
}

static double sh_d(uint64_t v)
{
    double f;

    memcpy(&f, &v, 8);
    return f;
}

static uint64_t sh_ud(double f)
{
    uint64_t v;

    memcpy(&v, &f, 8);
    return v;
}

/* IEEE half precision, round to nearest even */
static uint32_t sh_f2h(float f)
{
    uint32_t x = sh_u(f), sign = (x >> 16) & 0x8000, man = x & 0x7fffff;
    int e = (int)((x >> 23) & 0xff) - 127 + 15;

    if (((x >> 23) & 0xff) == 0xff) {
        return sign | 0x7c00 | (man ? 0x200 : 0);
    }
    if (e >= 31) {
        return sign | 0x7c00;
    }
    if (e <= 0) {
        uint32_t m, r, half;

        if (e < -10) {
            return sign;
        }
        man |= 0x800000;
        m = man >> (14 - e);
        r = man & ((1u << (14 - e)) - 1);
        half = 1u << (13 - e);
        if (r > half || (r == half && (m & 1))) {
            m++;
        }
        return sign | m;
    }
    {
        uint32_t m = man >> 13, r = man & 0x1fff, h = sign | (e << 10) | m;

        if (r > 0x1000 || (r == 0x1000 && (m & 1))) {
            h++;
        }
        return h;
    }
}

static float sh_h2f(uint32_t h)
{
    uint32_t sign = (h & 0x8000) << 16, e = (h >> 10) & 0x1f, m = h & 0x3ff;

    if (e == 0x1f) {
        return sh_f(sign | 0x7f800000 | (m << 13));
    }
    if (e == 0) {
        float f = ldexpf((float)m, -24);

        return sign ? -f : f;
    }
    return sh_f(sign | ((e - 15 + 127) << 23) | (m << 13));
}

/* the inline constants (128..248) as 32-bit values */
static bool sh_inline(uint32_t code, uint32_t *v)
{
    static const float fc[] = { 0.5f, -0.5f, 1.0f, -1.0f, 2.0f, -2.0f, 4.0f, -4.0f };

    if (code >= 128 && code <= 192) {
        *v = code - 128;
    } else if (code >= 193 && code <= 208) {
        *v = (uint32_t)(192 - (int)code);
    } else if (code >= 240 && code <= 247) {
        *v = sh_u(fc[code - 240]);
    } else if (code == 248) {
        *v = 0x3e22f983;                /* 1 / (2 pi) */
    } else {
        return false;
    }
    return true;
}

/* a scalar source (SGPR, special register, constant, literal) */
static uint32_t sh_ss(struct gw_wave *w, uint32_t code, uint32_t lit)
{
    uint32_t v;

    if (code < 104) {
        return w->s[code];
    }
    switch (code) {
    case SRC_VCC_LO: return (uint32_t)w->vcc;
    case SRC_VCC_HI: return (uint32_t)(w->vcc >> 32);
    case SRC_M0: return w->m0;
    case SRC_EXEC_LO: return (uint32_t)w->exec;
    case SRC_EXEC_HI: return (uint32_t)(w->exec >> 32);
    case SRC_VCCZ: return !w->vcc;
    case SRC_EXECZ: return !w->exec;
    case SRC_SCC: return w->scc;
    case SRC_LITERAL: return lit;
    }
    if (sh_inline(code, &v)) {
        return v;
    }
    return 0;
}

/* 64-bit scalar sources: register pairs, constants sign-extended (floats
 * as doubles) */
static uint64_t sh_ss64(struct gw_wave *w, uint32_t code, uint32_t lit)
{
    static const double dc[] = { 0.5, -0.5, 1.0, -1.0, 2.0, -2.0, 4.0, -4.0 };

    if (code < 104) {
        return w->s[code] | ((uint64_t)w->s[code + 1] << 32);
    }
    switch (code) {
    case SRC_VCC_LO: return w->vcc;
    case SRC_EXEC_LO: return w->exec;
    case SRC_LITERAL: return lit;
    }
    if (code >= 128 && code <= 208) {
        return (uint64_t)(int64_t)(int32_t)sh_ss(w, code, lit);
    }
    if (code >= 240 && code <= 247) {
        return sh_ud(dc[code - 240]);
    }
    if (code == 248) {
        return 0x3fc45f306dc9c882ull;
    }
    return sh_ss(w, code, lit);
}

static void sh_ws(struct gw_wave *w, uint32_t code, uint32_t v)
{
    if (code < 104) {
        w->s[code] = v;
        return;
    }
    switch (code) {
    case SRC_VCC_LO: w->vcc = (w->vcc & ~0xffffffffull) | v; break;
    case SRC_VCC_HI: w->vcc = (w->vcc & 0xffffffffull) | ((uint64_t)v << 32); break;
    case SRC_M0: w->m0 = v; break;
    case SRC_EXEC_LO: w->exec = (w->exec & ~0xffffffffull) | v; break;
    case SRC_EXEC_HI: w->exec = (w->exec & 0xffffffffull) | ((uint64_t)v << 32); break;
    }
}

static void sh_ws64(struct gw_wave *w, uint32_t code, uint64_t v)
{
    if (code == SRC_VCC_LO) {
        w->vcc = v;
    } else if (code == SRC_EXEC_LO) {
        w->exec = v;
    } else {
        sh_ws(w, code, (uint32_t)v);
        sh_ws(w, code + 1, (uint32_t)(v >> 32));
    }
}

/* a vector source for one lane (VGPRs are 256..511) */
static inline uint32_t sh_vs(struct gw_wave *w, uint32_t code, int lane, uint32_t lit)
{
    if (code >= 512) {
        return w->op[code - 512][lane];
    }
    return code >= 256 ? w->v[code - 256][lane] : sh_ss(w, code, lit);
}

static inline uint64_t sh_vs64(struct gw_wave *w, uint32_t code, int lane, uint32_t lit)
{
    if (code >= 256) {
        return w->v[code - 256][lane] | ((uint64_t)w->v[code - 255][lane] << 32);
    }
    return sh_ss64(w, code, lit);
}

static void sh_report(GWGcnState *s, struct gw_wave *w, const char *what, uint32_t w0, uint32_t w1)
{
    if (s->trace) {
        fprintf(stderr, "gw-gcn: shader at %" PRIx64 ": %s %08x %08x\n", w->pc, what, w0, w1);
    }
    w->done = true;
}

/* ---- scalar ALU ------------------------------------------------------------ */

static bool sh_sop2(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t d, uint32_t a0, uint32_t a1,
                    uint32_t lit)
{
    uint32_t a = sh_ss(w, a0, lit), b = sh_ss(w, a1, lit), r;
    uint64_t a64, b64, r64;

    switch (op) {
    case GCN_GFX8_SOP2_s_add_u32:
        r64 = (uint64_t)a + b;
        w->scc = r64 >> 32;
        sh_ws(w, d, (uint32_t)r64);
        return true;
    case GCN_GFX8_SOP2_s_sub_u32:
        w->scc = b > a;
        sh_ws(w, d, a - b);
        return true;
    case GCN_GFX8_SOP2_s_add_i32:
        r = a + b;
        w->scc = ((int32_t)(a ^ ~b) & (int32_t)(a ^ r)) < 0;
        sh_ws(w, d, r);
        return true;
    case GCN_GFX8_SOP2_s_sub_i32:
        r = a - b;
        w->scc = ((int32_t)(a ^ b) & (int32_t)(a ^ r)) < 0;
        sh_ws(w, d, r);
        return true;
    case GCN_GFX8_SOP2_s_addc_u32:
        r64 = (uint64_t)a + b + w->scc;
        w->scc = r64 >> 32;
        sh_ws(w, d, (uint32_t)r64);
        return true;
    case GCN_GFX8_SOP2_s_subb_u32:
        r64 = (uint64_t)a - b - w->scc;
        w->scc = (r64 >> 32) & 1;
        sh_ws(w, d, (uint32_t)r64);
        return true;
    case GCN_GFX8_SOP2_s_min_i32: w->scc = (int32_t)a < (int32_t)b; sh_ws(w, d, w->scc ? a : b); return true;
    case GCN_GFX8_SOP2_s_min_u32: w->scc = a < b; sh_ws(w, d, w->scc ? a : b); return true;
    case GCN_GFX8_SOP2_s_max_i32: w->scc = (int32_t)a > (int32_t)b; sh_ws(w, d, w->scc ? a : b); return true;
    case GCN_GFX8_SOP2_s_max_u32: w->scc = a > b; sh_ws(w, d, w->scc ? a : b); return true;
    case GCN_GFX8_SOP2_s_cselect_b32: sh_ws(w, d, w->scc ? a : b); return true;
    case GCN_GFX8_SOP2_s_cselect_b64:
        sh_ws64(w, d, w->scc ? sh_ss64(w, a0, lit) : sh_ss64(w, a1, lit));
        return true;
    case GCN_GFX8_SOP2_s_and_b32: r = a & b; goto bits32;
    case GCN_GFX8_SOP2_s_or_b32: r = a | b; goto bits32;
    case GCN_GFX8_SOP2_s_xor_b32: r = a ^ b; goto bits32;
    case GCN_GFX8_SOP2_s_andn2_b32: r = a & ~b; goto bits32;
    case GCN_GFX8_SOP2_s_orn2_b32: r = a | ~b; goto bits32;
    case GCN_GFX8_SOP2_s_nand_b32: r = ~(a & b); goto bits32;
    case GCN_GFX8_SOP2_s_nor_b32: r = ~(a | b); goto bits32;
    case GCN_GFX8_SOP2_s_xnor_b32: r = ~(a ^ b); goto bits32;
    case GCN_GFX8_SOP2_s_lshl_b32: r = a << (b & 31); goto bits32;
    case GCN_GFX8_SOP2_s_lshr_b32: r = a >> (b & 31); goto bits32;
    case GCN_GFX8_SOP2_s_ashr_i32: r = (uint32_t)((int32_t)a >> (b & 31)); goto bits32;
    case GCN_GFX8_SOP2_s_bfm_b32: sh_ws(w, d, ((1u << (a & 31)) - 1) << (b & 31)); return true;
    case GCN_GFX8_SOP2_s_mul_i32: sh_ws(w, d, a * b); return true;
    case GCN_GFX8_SOP2_s_bfe_u32:
        r = (b >> 16) & 0x7f ? (a >> (b & 31)) & (((b >> 16) & 0x7f) >= 32 ? ~0u :
                                                 (1u << ((b >> 16) & 0x7f)) - 1) : 0;
        goto bits32;
    case GCN_GFX8_SOP2_s_bfe_i32: {
        uint32_t off = b & 31, wd = (b >> 16) & 0x7f;

        r = wd ? (uint32_t)(((int32_t)(a << (32 - off - (wd > 32 - off ? 32 - off : wd)))) >>
                            (32 - (wd > 32 - off ? 32 - off : wd))) : 0;
        goto bits32;
    }
    case GCN_GFX8_SOP2_s_and_b64: r64 = sh_ss64(w, a0, lit) & sh_ss64(w, a1, lit); goto bits64;
    case GCN_GFX8_SOP2_s_or_b64: r64 = sh_ss64(w, a0, lit) | sh_ss64(w, a1, lit); goto bits64;
    case GCN_GFX8_SOP2_s_xor_b64: r64 = sh_ss64(w, a0, lit) ^ sh_ss64(w, a1, lit); goto bits64;
    case GCN_GFX8_SOP2_s_andn2_b64: r64 = sh_ss64(w, a0, lit) & ~sh_ss64(w, a1, lit); goto bits64;
    case GCN_GFX8_SOP2_s_orn2_b64: r64 = sh_ss64(w, a0, lit) | ~sh_ss64(w, a1, lit); goto bits64;
    case GCN_GFX8_SOP2_s_nand_b64: r64 = ~(sh_ss64(w, a0, lit) & sh_ss64(w, a1, lit)); goto bits64;
    case GCN_GFX8_SOP2_s_nor_b64: r64 = ~(sh_ss64(w, a0, lit) | sh_ss64(w, a1, lit)); goto bits64;
    case GCN_GFX8_SOP2_s_xnor_b64: r64 = ~(sh_ss64(w, a0, lit) ^ sh_ss64(w, a1, lit)); goto bits64;
    case GCN_GFX8_SOP2_s_lshl_b64: r64 = sh_ss64(w, a0, lit) << (b & 63); goto bits64;
    case GCN_GFX8_SOP2_s_lshr_b64: r64 = sh_ss64(w, a0, lit) >> (b & 63); goto bits64;
    case GCN_GFX8_SOP2_s_ashr_i64: r64 = (uint64_t)((int64_t)sh_ss64(w, a0, lit) >> (b & 63)); goto bits64;
    case GCN_GFX8_SOP2_s_bfm_b64:
        sh_ws64(w, d, (((a & 63) == 0 ? 0 : ~0ull >> (64 - (a & 63)))) << (b & 63));
        return true;
    case GCN_GFX8_SOP2_s_bfe_u64: {
        uint32_t off = b & 63, wd = (b >> 16) & 0x7f;

        a64 = sh_ss64(w, a0, lit) >> off;
        r64 = wd >= 64 ? a64 : wd ? a64 & ((1ull << wd) - 1) : 0;
        goto bits64;
    }
    case GCN_GFX8_SOP2_s_bfe_i64: {
        uint32_t off = b & 63, wd = (b >> 16) & 0x7f;

        a64 = sh_ss64(w, a0, lit);
        r64 = !wd ? 0 : off + wd >= 64 ? (uint64_t)((int64_t)a64 >> off) :
              (uint64_t)((int64_t)(a64 << (64 - off - wd)) >> (64 - wd));
        goto bits64;
    }
    case GCN_GFX8_SOP2_s_absdiff_i32:
        r = (int32_t)a > (int32_t)b ? a - b : b - a;
        goto bits32;
    default:
        (void)b64;
        return false;
    }
bits32:
    w->scc = r != 0;
    sh_ws(w, d, r);
    return true;
bits64:
    w->scc = r64 != 0;
    sh_ws64(w, d, r64);
    return true;
}

static bool sh_sopk(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t d, uint32_t k)
{
    int32_t sk = (int16_t)k;
    uint32_t a = sh_ss(w, d, 0);

    switch (op) {
    case GCN_GFX8_SOPK_s_movk_i32: sh_ws(w, d, (uint32_t)sk); return true;
    case GCN_GFX8_SOPK_s_cmovk_i32: if (w->scc) sh_ws(w, d, (uint32_t)sk); return true;
    case GCN_GFX8_SOPK_s_cmpk_eq_i32: w->scc = (int32_t)a == sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_lg_i32: w->scc = (int32_t)a != sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_gt_i32: w->scc = (int32_t)a > sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_ge_i32: w->scc = (int32_t)a >= sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_lt_i32: w->scc = (int32_t)a < sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_le_i32: w->scc = (int32_t)a <= sk; return true;
    case GCN_GFX8_SOPK_s_cmpk_eq_u32: w->scc = a == (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_cmpk_lg_u32: w->scc = a != (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_cmpk_gt_u32: w->scc = a > (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_cmpk_ge_u32: w->scc = a >= (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_cmpk_lt_u32: w->scc = a < (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_cmpk_le_u32: w->scc = a <= (k & 0xffff); return true;
    case GCN_GFX8_SOPK_s_addk_i32: {
        uint32_t r = a + (uint32_t)sk;

        w->scc = ((int32_t)(a ^ ~(uint32_t)sk) & (int32_t)(a ^ r)) < 0;
        sh_ws(w, d, r);
        return true;
    }
    case GCN_GFX8_SOPK_s_mulk_i32: sh_ws(w, d, a * (uint32_t)sk); return true;
    case GCN_GFX8_SOPK_s_getreg_b32: sh_ws(w, d, 0); return true;  /* modes, IDs: zero */
    case GCN_GFX8_SOPK_s_setreg_b32: return true;                   /* float modes: kept */
    }
    return false;
}

static uint32_t sh_ff1(uint64_t v)
{
    return v ? (uint32_t)ctz64(v) : ~0u;
}

static bool sh_sop1(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t d, uint32_t a0, uint32_t lit)
{
    uint32_t a = sh_ss(w, a0, lit);
    uint64_t a64 = sh_ss64(w, a0, lit), old;

    switch (op) {
    case GCN_GFX8_SOP1_s_mov_b32: sh_ws(w, d, a); return true;
    case GCN_GFX8_SOP1_s_mov_b64: sh_ws64(w, d, a64); return true;
    case GCN_GFX8_SOP1_s_cmov_b32: if (w->scc) sh_ws(w, d, a); return true;
    case GCN_GFX8_SOP1_s_cmov_b64: if (w->scc) sh_ws64(w, d, a64); return true;
    case GCN_GFX8_SOP1_s_not_b32: sh_ws(w, d, ~a); w->scc = ~a != 0; return true;
    case GCN_GFX8_SOP1_s_not_b64: sh_ws64(w, d, ~a64); w->scc = ~a64 != 0; return true;
    case GCN_GFX8_SOP1_s_wqm_b64:               /* every quad with a pixel in it, whole */
        old = a64 | a64 >> 1 | a64 >> 2 | a64 >> 3;
        a64 = (old & 0x1111111111111111ull) * 15;
        sh_ws64(w, d, a64);
        w->scc = a64 != 0;
        return true;
    case GCN_GFX8_SOP1_s_wqm_b32:
        a = ((a | a >> 1 | a >> 2 | a >> 3) & 0x11111111u) * 15;
        sh_ws(w, d, a);
        w->scc = a != 0;
        return true;
    case GCN_GFX8_SOP1_s_brev_b32: sh_ws(w, d, revbit32(a)); return true;
    case GCN_GFX8_SOP1_s_bcnt1_i32_b32: sh_ws(w, d, ctpop32(a)); w->scc = a != 0; return true;
    case GCN_GFX8_SOP1_s_bcnt1_i32_b64: sh_ws(w, d, ctpop64(a64)); w->scc = a64 != 0; return true;
    case GCN_GFX8_SOP1_s_ff1_i32_b32: sh_ws(w, d, a ? ctz32(a) : ~0u); return true;
    case GCN_GFX8_SOP1_s_ff1_i32_b64: sh_ws(w, d, sh_ff1(a64)); return true;
    case GCN_GFX8_SOP1_s_flbit_i32_b32: sh_ws(w, d, a ? clz32(a) : ~0u); return true;
    case GCN_GFX8_SOP1_s_flbit_i32_b64: sh_ws(w, d, a64 ? clz64(a64) : ~0u); return true;
    case GCN_GFX8_SOP1_s_sext_i32_i8: sh_ws(w, d, (uint32_t)(int8_t)a); return true;
    case GCN_GFX8_SOP1_s_sext_i32_i16: sh_ws(w, d, (uint32_t)(int16_t)a); return true;
    case GCN_GFX8_SOP1_s_bitset0_b32: sh_ws(w, d, sh_ss(w, d, 0) & ~(1u << (a & 31))); return true;
    case GCN_GFX8_SOP1_s_bitset1_b32: sh_ws(w, d, sh_ss(w, d, 0) | (1u << (a & 31))); return true;
    case GCN_GFX8_SOP1_s_getpc_b64: sh_ws64(w, d, w->pc + 4); return true;
    case GCN_GFX8_SOP1_s_setpc_b64: w->pc = a64 - 4; return true;
    case GCN_GFX8_SOP1_s_swappc_b64: sh_ws64(w, d, w->pc + 4); w->pc = a64 - 4; return true;
    case GCN_GFX8_SOP1_s_and_saveexec_b64:
    case GCN_GFX8_SOP1_s_or_saveexec_b64:
    case GCN_GFX8_SOP1_s_xor_saveexec_b64:
    case GCN_GFX8_SOP1_s_andn2_saveexec_b64:
    case GCN_GFX8_SOP1_s_orn2_saveexec_b64:
    case GCN_GFX8_SOP1_s_nand_saveexec_b64:
    case GCN_GFX8_SOP1_s_nor_saveexec_b64:
    case GCN_GFX8_SOP1_s_xnor_saveexec_b64:
        old = w->exec;
        sh_ws64(w, d, old);
        switch (op) {
        case GCN_GFX8_SOP1_s_and_saveexec_b64: w->exec = a64 & old; break;
        case GCN_GFX8_SOP1_s_or_saveexec_b64: w->exec = a64 | old; break;
        case GCN_GFX8_SOP1_s_xor_saveexec_b64: w->exec = a64 ^ old; break;
        case GCN_GFX8_SOP1_s_andn2_saveexec_b64: w->exec = a64 & ~old; break;
        case GCN_GFX8_SOP1_s_orn2_saveexec_b64: w->exec = a64 | ~old; break;
        case GCN_GFX8_SOP1_s_nand_saveexec_b64: w->exec = ~(a64 & old); break;
        case GCN_GFX8_SOP1_s_nor_saveexec_b64: w->exec = ~(a64 | old); break;
        default: w->exec = ~(a64 ^ old); break;
        }
        w->scc = w->exec != 0;
        return true;
    case GCN_GFX8_SOP1_s_quadmask_b32:
        for (old = 0, a64 = 0; old < 8; old++) {
            a64 |= (uint64_t)((a >> (old * 4) & 15) != 0) << old;
        }
        sh_ws(w, d, a64);
        w->scc = a64 != 0;
        return true;
    case GCN_GFX8_SOP1_s_quadmask_b64: {
        uint64_t q = 0;

        for (old = 0; old < 16; old++) {
            q |= (uint64_t)((a64 >> (old * 4) & 15) != 0) << old;
        }
        sh_ws64(w, d, q);
        w->scc = q != 0;
        return true;
    }
    case GCN_GFX8_SOP1_s_flbit_i32: sh_ws(w, d, a == 0 || a == ~0u ? ~0u : clrsb32(a) + 1); return true;
    case GCN_GFX8_SOP1_s_flbit_i32_i64: sh_ws(w, d, a64 == 0 || a64 == ~0ull ? ~0u : clrsb64(a64) + 1); return true;
    case GCN_GFX8_SOP1_s_bcnt0_i32_b32: sh_ws(w, d, 32 - ctpop32(a)); w->scc = a != ~0u; return true;
    case GCN_GFX8_SOP1_s_bcnt0_i32_b64: sh_ws(w, d, 64 - ctpop64(a64)); w->scc = a64 != ~0ull; return true;
    case GCN_GFX8_SOP1_s_ff0_i32_b32: sh_ws(w, d, a != ~0u ? ctz32(~a) : ~0u); return true;
    case GCN_GFX8_SOP1_s_ff0_i32_b64: sh_ws(w, d, sh_ff1(~a64)); return true;
    case GCN_GFX8_SOP1_s_brev_b64: sh_ws64(w, d, revbit64(a64)); return true;
    case GCN_GFX8_SOP1_s_movrels_b64: sh_ws64(w, d, sh_ss64(w, a0 + w->m0, lit)); return true;
    case GCN_GFX8_SOP1_s_movreld_b64: sh_ws64(w, d + w->m0, a64); return true;
    case GCN_GFX8_SOP1_s_movrels_b32: sh_ws(w, d, sh_ss(w, a0 + w->m0, lit)); return true;
    case GCN_GFX8_SOP1_s_movreld_b32: sh_ws(w, d + w->m0, a); return true;
    case GCN_GFX8_SOP1_s_abs_i32: sh_ws(w, d, (int32_t)a < 0 ? -a : a); w->scc = a != 0; return true;
    }
    return false;
}

static bool sh_sopc(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t a0, uint32_t a1, uint32_t lit)
{
    uint32_t a = sh_ss(w, a0, lit), b = sh_ss(w, a1, lit);

    switch (op) {
    case GCN_GFX8_SOPC_s_cmp_eq_i32: case GCN_GFX8_SOPC_s_cmp_eq_u32: w->scc = a == b; return true;
    case GCN_GFX8_SOPC_s_cmp_lg_i32: case GCN_GFX8_SOPC_s_cmp_lg_u32: w->scc = a != b; return true;
    case GCN_GFX8_SOPC_s_cmp_gt_i32: w->scc = (int32_t)a > (int32_t)b; return true;
    case GCN_GFX8_SOPC_s_cmp_ge_i32: w->scc = (int32_t)a >= (int32_t)b; return true;
    case GCN_GFX8_SOPC_s_cmp_lt_i32: w->scc = (int32_t)a < (int32_t)b; return true;
    case GCN_GFX8_SOPC_s_cmp_le_i32: w->scc = (int32_t)a <= (int32_t)b; return true;
    case GCN_GFX8_SOPC_s_cmp_gt_u32: w->scc = a > b; return true;
    case GCN_GFX8_SOPC_s_cmp_ge_u32: w->scc = a >= b; return true;
    case GCN_GFX8_SOPC_s_cmp_lt_u32: w->scc = a < b; return true;
    case GCN_GFX8_SOPC_s_cmp_le_u32: w->scc = a <= b; return true;
    case GCN_GFX8_SOPC_s_bitcmp0_b32: w->scc = !(a & (1u << (b & 31))); return true;
    case GCN_GFX8_SOPC_s_bitcmp1_b32: w->scc = !!(a & (1u << (b & 31))); return true;
    case GCN_GFX8_SOPC_s_bitcmp0_b64: w->scc = !(sh_ss64(w, a0, lit) >> (b & 63) & 1); return true;
    case GCN_GFX8_SOPC_s_bitcmp1_b64: w->scc = sh_ss64(w, a0, lit) >> (b & 63) & 1; return true;
    case GCN_GFX8_SOPC_s_cmp_eq_u64: w->scc = sh_ss64(w, a0, lit) == sh_ss64(w, a1, lit); return true;
    case GCN_GFX8_SOPC_s_cmp_lg_u64: w->scc = sh_ss64(w, a0, lit) != sh_ss64(w, a1, lit); return true;
    }
    return false;
}

/* SOPP: false ends the wave (s_endpgm), and branches move the pc */
static bool sh_sopp(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t k, bool *ok)
{
    int64_t rel = ((int64_t)(int16_t)k + 1) * 4;
    bool take;

    *ok = true;
    switch (op) {
    case GCN_GFX8_SOPP_s_endpgm:
        return false;
    case GCN_GFX8_SOPP_s_branch: take = true; break;
    case GCN_GFX8_SOPP_s_cbranch_scc0: take = !w->scc; break;
    case GCN_GFX8_SOPP_s_cbranch_scc1: take = w->scc; break;
    case GCN_GFX8_SOPP_s_cbranch_vccz: take = !w->vcc; break;
    case GCN_GFX8_SOPP_s_cbranch_vccnz: take = !!w->vcc; break;
    case GCN_GFX8_SOPP_s_cbranch_execz: take = !w->exec; break;
    case GCN_GFX8_SOPP_s_cbranch_execnz: take = !!w->exec; break;
    case GCN_GFX8_SOPP_s_barrier:
        w->barrier = true;
        return true;
    case GCN_GFX8_SOPP_s_nop:
    case GCN_GFX8_SOPP_s_waitcnt:
    case GCN_GFX8_SOPP_s_sleep:
    case GCN_GFX8_SOPP_s_setprio:
    case GCN_GFX8_SOPP_s_sethalt:
    case GCN_GFX8_SOPP_s_sendmsg:
    case GCN_GFX8_SOPP_s_icache_inv:
    case GCN_GFX8_SOPP_s_incperflevel:
    case GCN_GFX8_SOPP_s_decperflevel:
    case GCN_GFX8_SOPP_s_ttracedata:
        return true;
    default:
        *ok = false;
        return false;
    }
    if (take) {
        w->pc += rel - 4;               /* the caller adds the instruction's 4 bytes */
    }
    return true;
}

/* ---- scalar memory --------------------------------------------------------- */

static bool sh_smem(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t w0, uint32_t w1)
{
    uint32_t op = (w0 >> 18) & 0xff, sdata = (w0 >> 6) & 0x7f, sbase = (w0 & 0x3f) * 2;
    uint64_t base = (w->s[sbase] | ((uint64_t)w->s[sbase + 1] << 32)) & 0xffffffffffffull;
    uint32_t off = (w0 & (1u << 17)) ? (w1 & 0xfffff) : sh_ss(w, w1 & 0xff, 0);
    uint32_t n, i, buf[16];
    bool buffer = false;

    switch (op) {
    case GCN_GFX8_SMEM_s_load_dword: n = 1; break;
    case GCN_GFX8_SMEM_s_load_dwordx2: n = 2; break;
    case GCN_GFX8_SMEM_s_load_dwordx4: n = 4; break;
    case GCN_GFX8_SMEM_s_load_dwordx8: n = 8; break;
    case GCN_GFX8_SMEM_s_load_dwordx16: n = 16; break;
    case GCN_GFX8_SMEM_s_buffer_load_dword: n = 1; buffer = true; break;
    case GCN_GFX8_SMEM_s_buffer_load_dwordx2: n = 2; buffer = true; break;
    case GCN_GFX8_SMEM_s_buffer_load_dwordx4: n = 4; buffer = true; break;
    case GCN_GFX8_SMEM_s_buffer_load_dwordx8: n = 8; buffer = true; break;
    case GCN_GFX8_SMEM_s_buffer_load_dwordx16: n = 16; buffer = true; break;
    case GCN_GFX8_SMEM_s_dcache_inv:
    case GCN_GFX8_SMEM_s_dcache_wb:
    case GCN_GFX8_SMEM_s_dcache_inv_vol:
    case GCN_GFX8_SMEM_s_dcache_wb_vol:
        return true;
    case GCN_GFX8_SMEM_s_memtime:
    case GCN_GFX8_SMEM_s_memrealtime:
        sh_ws64(w, sdata, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10);
        return true;
    default:
        return false;
    }
    off &= ~3u;
    if (buffer) {
        /* a buffer descriptor in s[sbase..sbase+3]: base, then num_records */
        uint32_t nrec = w->s[sbase + 2];

        base = (w->s[sbase] | ((uint64_t)(w->s[sbase + 1] & 0xffff) << 32));
        for (i = 0; i < n; i++) {
            buf[i] = off + i * 4 < nrec ? gw_gcn_rd32(s, g->vmid, base + off + i * 4) : 0;
        }
    } else {
        gw_gcn_vm_rw(s, g->vmid, base + off, buf, n * 4, false);
    }
    for (i = 0; i < n; i++) {
        sh_ws(w, sdata + i, le32_to_cpu(buf[i]));
    }
    return true;
}

/* ---- vector ALU ------------------------------------------------------------ */

/* VOP3 input modifiers on a 32-bit float */
static inline uint32_t sh_mod(uint32_t v, bool abs, bool neg)
{
    if (abs) {
        v &= 0x7fffffff;
    }
    if (neg) {
        v ^= 0x80000000;
    }
    return v;
}

static inline uint64_t sh_mod64(uint64_t v, bool abs, bool neg)
{
    if (abs) {
        v &= ~(1ull << 63);
    }
    if (neg) {
        v ^= 1ull << 63;
    }
    return v;
}

static inline float sh_omod(float f, uint32_t omod, bool clamp)
{
    switch (omod) {
    case 1: f *= 2.0f; break;
    case 2: f *= 4.0f; break;
    case 3: f *= 0.5f; break;
    }
    if (clamp) {
        f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;   /* NaN stays NaN */
    }
    return f;
}

static float sh_rne(float f)
{
    return rintf(f);
}

/* compares: the 16 float predicates (VOPC opcode & 15) */
static bool sh_fcmp(uint32_t p, double a, double b)
{
    bool un = isnan(a) || isnan(b);

    switch (p & 15) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a < b || a > b;
    case 6: return a >= b;
    case 7: return !un;
    case 8: return un;
    case 9: return !(a >= b);
    case 10: return !(a < b || a > b);
    case 11: return !(a > b);
    case 12: return !(a <= b);
    case 13: return !(a == b);
    case 14: return !(a < b);
    default: return true;
    }
}

/* the 8 integer predicates (opcode & 7) */
static bool sh_icmp(uint32_t p, int64_t a, int64_t b)
{
    switch (p & 7) {
    case 0: return false;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return true;
    }
}

static bool sh_class(double f, uint32_t mask)
{
    int c = fpclassify(f);
    bool neg = signbit(f);
    int bit;

    if (isnan(f)) {
        bit = 1;                        /* quiet NaN (signaling ones are not told apart) */
    } else if (c == FP_INFINITE) {
        bit = neg ? 2 : 9;
    } else if (c == FP_NORMAL) {
        bit = neg ? 3 : 8;
    } else if (c == FP_SUBNORMAL) {
        bit = neg ? 4 : 7;
    } else {
        bit = neg ? 5 : 6;
    }
    return mask & (1u << bit);
}

/*
 * A VOPC compare (GFX8 VOPC opcodes): returns false if the opcode is not a
 * compare. f32 0x40-0x4f (cmpx 0x50-0x5f), f64 0x60.., i32 0xc0, u32 0xc8,
 * cmpx i32 0xd0, u32 0xd8, i64 0xe0, u64 0xe8, cmpx 0xf0/0xf8, class 0x10-0x13.
 */
static bool sh_vopc_lane(uint32_t op, struct gw_wave *w, uint32_t s0, uint32_t s1, int lane, uint32_t lit,
                         uint32_t absm, uint32_t negm, bool *res, bool *cmpx)
{
    *cmpx = false;
    if (op >= 0x40 && op < 0x60) {
        *cmpx = op >= 0x50;
        *res = sh_fcmp(op, sh_f(sh_mod(sh_vs(w, s0, lane, lit), absm & 1, negm & 1)),
                       sh_f(sh_mod(sh_vs(w, s1, lane, lit), absm & 2, negm & 2)));
        return true;
    }
    if (op >= 0x60 && op < 0x80) {
        *cmpx = op >= 0x70;
        *res = sh_fcmp(op, sh_d(sh_mod64(sh_vs64(w, s0, lane, lit), absm & 1, negm & 1)),
                       sh_d(sh_mod64(sh_vs64(w, s1, lane, lit), absm & 2, negm & 2)));
        return true;
    }
    if (op >= 0xc0 && op < 0xe0) {
        bool sig = !(op & 8);
        uint32_t a = sh_vs(w, s0, lane, lit), b = sh_vs(w, s1, lane, lit);

        *cmpx = op >= 0xd0;
        *res = sig ? sh_icmp(op, (int32_t)a, (int32_t)b) : sh_icmp(op, a, b);
        return true;
    }
    if (op >= 0xe0 && op < 0x100) {
        bool sig = !(op & 8);
        uint64_t a = sh_vs64(w, s0, lane, lit), b = sh_vs64(w, s1, lane, lit);

        *cmpx = op >= 0xf0;
        if (sig) {
            *res = sh_icmp(op, (int64_t)a, (int64_t)b);
        } else {
            *res = (op & 7) == 1 ? a < b : (op & 7) == 2 ? a == b : (op & 7) == 3 ? a <= b :
                   (op & 7) == 4 ? a > b : (op & 7) == 5 ? a != b : (op & 7) == 6 ? a >= b :
                   (op & 7) == 7;
        }
        return true;
    }
    if (op >= 0x20 && op < 0x40) {                      /* half floats */
        *cmpx = op >= 0x30;
        *res = sh_fcmp(op, sh_f(sh_mod(sh_u(sh_h2f(sh_vs(w, s0, lane, lit) & 0xffff)), absm & 1, negm & 1)),
                       sh_f(sh_mod(sh_u(sh_h2f(sh_vs(w, s1, lane, lit) & 0xffff)), absm & 2, negm & 2)));
        return true;
    }
    if (op >= 0xa0 && op < 0xc0) {                      /* 16-bit integers */
        uint32_t a = sh_vs(w, s0, lane, lit) & 0xffff, b = sh_vs(w, s1, lane, lit) & 0xffff;

        *cmpx = op >= 0xb0;
        *res = !(op & 8) ? sh_icmp(op, (int16_t)a, (int16_t)b) : sh_icmp(op, a, b);
        return true;
    }
    if (op == 0x14 || op == 0x15) {                     /* the class of a half float: its subnormals are floats' normals */
        uint32_t h = sh_vs(w, s0, lane, lit) & 0xffff, mask = sh_vs(w, s1, lane, lit), e = (h >> 10) & 31, m = h & 1023;
        bool n = h >> 15;
        int bit = e == 31 ? (m ? (m >> 9 ? 1 : 0) : n ? 2 : 9) : e ? (n ? 3 : 8) : m ? (n ? 4 : 7) : n ? 5 : 6;

        *cmpx = op & 1;
        *res = mask >> bit & 1;
        return true;
    }
    if (op >= 0x10 && op <= 0x13) {
        uint32_t mask = sh_vs(w, s1, lane, lit);

        *cmpx = op & 1;
        *res = op < 0x12 ? sh_class(sh_f(sh_vs(w, s0, lane, lit)), mask) :
                           sh_class(sh_d(sh_vs64(w, s0, lane, lit)), mask);
        return true;
    }
    return false;
}

/*
 * One VALU operation for every active lane. enc: VOP1/VOP2/VOP3 opcode in
 * the VOP3 numbering (VOP2 + 0x100, VOP1 + 0x140), so one switch covers
 * all three encodings. Returns false for an opcode the core lacks.
 */
struct sh_vop {
    uint32_t op, dst, s[3], lit, abs, neg, omod, sdst;
    bool clamp, vop3;
};

/* the rest of the vector instructions: half floats, 16-bit integers, doubles,
 * cube coordinates, sums of differences. kind: 1 a register, 2 two, 3 a float
 * (clamp and scale follow), 4 a double, 5 a half float; 0: not there */
static int sh_valu_more(struct gw_wave *w, struct sh_vop *o, int l, uint32_t a, uint32_t b, uint32_t c, float fa,
                        float fb, float fc, uint32_t *r, uint64_t *r64, float *fr)
{
    float ha = sh_h2f(a & 0xffff), hb = sh_h2f(b & 0xffff), hc = sh_h2f(c & 0xffff);
    double da = 0, db = 0, dc = 0;
    int e = 0, k;

    ha = sh_f(sh_mod(sh_u(ha), o->abs & 1, o->neg & 1));
    hb = sh_f(sh_mod(sh_u(hb), o->abs & 2, o->neg & 2));
    hc = sh_f(sh_mod(sh_u(hc), o->abs & 4, o->neg & 4));
#define V(n) GCN_GFX8_VOP3_v_##n
    switch (o->op) {
    case V(add_f16): *fr = ha + hb; return 5;
    case V(sub_f16): *fr = ha - hb; return 5;
    case V(subrev_f16): *fr = hb - ha; return 5;
    case V(mul_f16): *fr = ha * hb; return 5;
    case V(mac_f16): *fr = ha * hb + sh_h2f(w->v[o->dst][l] & 0xffff); return 5;
    case V(madmk_f16): *fr = ha * sh_h2f(o->lit & 0xffff) + hb; return 5;
    case V(madak_f16): *fr = ha * hb + sh_h2f(o->lit & 0xffff); return 5;
    case V(mad_legacy_f16): case V(fma_legacy_f16): *fr = fmaf(ha, hb, hc); return 5;
    case V(max_f16): *fr = fmaxf(ha, hb); return 5;
    case V(min_f16): *fr = fminf(ha, hb); return 5;
    case V(ldexp_f16): *fr = ldexpf(ha, (int16_t)b); return 5;
    case V(div_fixup_legacy_f16): *fr = hb / hc; return 5;
    case V(rcp_f16): *fr = 1.0f / ha; return 5;
    case V(sqrt_f16): *fr = sqrtf(ha); return 5;
    case V(rsq_f16): *fr = 1.0f / sqrtf(ha); return 5;
    case V(log_f16): *fr = log2f(ha); return 5;
    case V(exp_f16): *fr = exp2f(ha); return 5;
    case V(floor_f16): *fr = floorf(ha); return 5;
    case V(ceil_f16): *fr = ceilf(ha); return 5;
    case V(trunc_f16): *fr = truncf(ha); return 5;
    case V(rndne_f16): *fr = sh_rne(ha); return 5;
    case V(fract_f16): *fr = ha - floorf(ha); return 5;
    case V(sin_f16): *fr = sinf(ha * 6.28318530718f); return 5;
    case V(cos_f16): *fr = cosf(ha * 6.28318530718f); return 5;
    case V(frexp_mant_f16): *fr = frexpf(ha, &e); return 5;
    case V(frexp_exp_i16_f16): frexpf(ha, &e); *r = (uint32_t)e & 0xffff; return 1;
    case V(cvt_f16_u16): *fr = a & 0xffff; return 5;
    case V(cvt_f16_i16): *fr = (int16_t)a; return 5;
    case V(cvt_u16_f16): *r = isnan(ha) || ha <= 0 ? 0 : ha >= 65535.0f ? 0xffff : (uint32_t)ha; return 1;
    case V(cvt_i16_f16): *r = isnan(ha) ? 0 : (uint32_t)(int32_t)fmaxf(fminf(ha, 32767.0f), -32768.0f) & 0xffff; return 1;
    case V(sub_u16): *r = (a - b) & 0xffff; return 1;
    case V(subrev_u16): *r = (b - a) & 0xffff; return 1;
    case V(mul_lo_u16): *r = (a * b) & 0xffff; return 1;
    case V(mad_legacy_u16): case V(mad_legacy_i16): *r = (a * b + c) & 0xffff; return 1;
    case V(ashrrev_i16): *r = (uint32_t)((int16_t)b >> (a & 15)) & 0xffff; return 1;
    case V(max_u16): *r = MAX(a & 0xffff, b & 0xffff); return 1;
    case V(min_u16): *r = MIN(a & 0xffff, b & 0xffff); return 1;
    case V(max_i16): *r = (uint32_t)MAX((int16_t)a, (int16_t)b) & 0xffff; return 1;
    case V(min_i16): *r = (uint32_t)MIN((int16_t)a, (int16_t)b) & 0xffff; return 1;
    case V(mul_hi_i32_i24):
        *r = (uint32_t)(((int64_t)((int32_t)(a << 8) >> 8) * ((int32_t)(b << 8) >> 8)) >> 32);
        return 1;
    case V(mul_lo_i32): *r = a * b; return 1;
    case V(cvt_off_f32_i4): *fr = ((int32_t)(a << 28) >> 28) / 16.0f; return 3;
    case V(exp_legacy_f32): *fr = exp2f(fa); return 3;
    case V(log_legacy_f32): *fr = log2f(fa); return 3;
    case V(clrexcp): return 6;
    case V(movreld_b32): w->v[(o->dst + w->m0) & 255][l] = a; return 6;
    case V(movrels_b32): *r = w->v[(o->s[0] - 256 + w->m0) & 255][l]; return 1;
    case V(movrelsd_b32): w->v[(o->dst + w->m0) & 255][l] = w->v[(o->s[0] - 256 + w->m0) & 255][l]; return 6;
    case V(cubeid_f32): case V(cubesc_f32): case V(cubetc_f32): case V(cubema_f32): {
        float x = fabsf(fa), y = fabsf(fb), z = fabsf(fc), id, sc, tc, ma;

        if (z >= x && z >= y) {
            id = fc < 0 ? 5 : 4; sc = fc < 0 ? -fa : fa; tc = -fb; ma = 2 * fc;
        } else if (y >= x) {
            id = fb < 0 ? 3 : 2; sc = fa; tc = fb < 0 ? -fc : fc; ma = 2 * fb;
        } else {
            id = fa < 0 ? 1 : 0; sc = fa < 0 ? fc : -fc; tc = -fb; ma = 2 * fa;
        }
        *fr = o->op == V(cubeid_f32) ? id : o->op == V(cubesc_f32) ? sc : o->op == V(cubetc_f32) ? tc : ma;
        return 3;
    }
    case V(sad_u8): case V(msad_u8): case V(sad_hi_u8):
        for (k = 0, *r = 0; k < 32; k += 8) {
            int x = (a >> k) & 0xff, y = (b >> k) & 0xff;

            *r += o->op == V(msad_u8) && !y ? 0 : abs(x - y);
        }
        *r = o->op == V(sad_hi_u8) ? (*r << 16) + c : *r + c;
        return 1;
    case V(sad_u16): *r = abs((int)(a & 0xffff) - (int)(b & 0xffff)) + abs((int)(a >> 16) - (int)(b >> 16)) + c; return 1;
    case V(sad_u32): *r = (a > b ? a - b : b - a) + c; return 1;
    case V(cvt_pknorm_i16_f32):
        *r = ((uint32_t)(int32_t)rintf(fminf(fmaxf(fa, -1.0f), 1.0f) * 32767.0f) & 0xffff) |
             (uint32_t)(int32_t)rintf(fminf(fmaxf(fb, -1.0f), 1.0f) * 32767.0f) << 16;
        return 1;
    case V(cvt_pk_u16_u32): *r = MIN(a, 0xffffu) | MIN(b, 0xffffu) << 16; return 1;
    case V(cvt_pk_i16_i32):
        *r = ((uint32_t)MAX(MIN((int32_t)a, 32767), -32768) & 0xffff) |
             (uint32_t)MAX(MIN((int32_t)b, 32767), -32768) << 16;
        return 1;
    case V(trunc_f64): case V(ceil_f64): case V(rndne_f64): case V(floor_f64): case V(rsq_f64): case V(sqrt_f64):
    case V(frexp_exp_i32_f64): case V(frexp_mant_f64): case V(fract_f64): case V(div_fixup_f64): case V(div_fmas_f64):
    case V(min_f64_e64): case V(max_f64_e64): case V(ldexp_f64):
        break;
    default:
        return 0;
    }
    da = sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1, o->neg & 1));
    if (o->op != V(ldexp_f64)) {
        db = sh_d(sh_mod64(sh_vs64(w, o->s[1], l, o->lit), o->abs & 2, o->neg & 2));
        dc = sh_d(sh_mod64(sh_vs64(w, o->s[2], l, o->lit), o->abs & 4, o->neg & 4));
    }
    switch (o->op) {
    case V(trunc_f64): da = trunc(da); break;
    case V(ceil_f64): da = ceil(da); break;
    case V(rndne_f64): da = rint(da); break;
    case V(floor_f64): da = floor(da); break;
    case V(fract_f64): da -= floor(da); break;
    case V(rsq_f64): da = 1.0 / sqrt(da); break;
    case V(sqrt_f64): da = sqrt(da); break;
    case V(frexp_mant_f64): da = frexp(da, &e); break;
    case V(frexp_exp_i32_f64): frexp(da, &e); *r = (uint32_t)e; return 1;
    case V(div_fixup_f64): da = db / dc; break;
    case V(div_fmas_f64): da = fma(da, db, dc); break;
    case V(min_f64_e64): da = fmin(da, db); break;
    case V(max_f64_e64): da = fmax(da, db); break;
    case V(ldexp_f64): da = ldexp(da, (int32_t)b); break;
    }
#undef V
    *r64 = sh_ud(da);
    return 4;
}

static bool sh_valu(GWGcnState *s, struct gw_wave *w, struct sh_vop *o)
{
    uint64_t carry_out = 0, m = w->exec;
    int l;

    for (l = 0; l < SH_WAVE; l++) {
        uint32_t a, b, c, r = 0;
        uint64_t r64;
        float fa, fb, fc, fr;
        bool wide = false, carry = false;

        if (!(m >> l & 1) && o->op != GCN_GFX8_VOP3_v_readlane_b32_e64 &&
            o->op != GCN_GFX8_VOP3_v_readfirstlane_b32 && o->op != GCN_GFX8_VOP3_v_writelane_b32_e64) {
            continue;
        }
        a = sh_vs(w, o->s[0], l, o->lit);
        b = sh_vs(w, o->s[1], l, o->lit);
        c = sh_vs(w, o->s[2], l, o->lit);
        fa = sh_f(sh_mod(a, o->abs & 1, o->neg & 1));
        fb = sh_f(sh_mod(b, o->abs & 2, o->neg & 2));
        fc = sh_f(sh_mod(c, o->abs & 4, o->neg & 4));
        switch (o->op) {
        /* moves and conversions */
        case GCN_GFX8_VOP3_v_mov_b32: r = sh_mod(a, o->abs & 1, o->neg & 1); break;
        case GCN_GFX8_VOP3_v_nop: continue;
        case GCN_GFX8_VOP3_v_readfirstlane_b32: {
            int f = m ? ctz64(m) : 0;

            sh_ws(w, o->dst, sh_vs(w, o->s[0], f, o->lit));
            return true;
        }
        case GCN_GFX8_VOP3_v_readlane_b32_e64:
            sh_ws(w, o->dst, sh_vs(w, o->s[0], b & 63, o->lit));
            return true;
        case GCN_GFX8_VOP3_v_writelane_b32_e64:
            w->v[o->dst][b & 63] = sh_ss(w, o->s[0], o->lit);
            return true;
        case GCN_GFX8_VOP3_v_cvt_f32_i32: fr = (float)(int32_t)a; goto fres;
        case GCN_GFX8_VOP3_v_cvt_f32_u32: fr = (float)a; goto fres;
        case GCN_GFX8_VOP3_v_cvt_u32_f32:
            r = isnan(fa) || fa <= 0.0f ? 0 : fa >= 4294967295.0f ? ~0u : (uint32_t)fa;
            break;
        case GCN_GFX8_VOP3_v_cvt_i32_f32:
            r = isnan(fa) ? 0 : fa <= -2147483648.0f ? 0x80000000u : fa >= 2147483647.0f ? 0x7fffffffu :
                (uint32_t)(int32_t)fa;
            break;
        case GCN_GFX8_VOP3_v_cvt_rpi_i32_f32: r = (uint32_t)(int32_t)floorf(fa + 0.5f); break;
        case GCN_GFX8_VOP3_v_cvt_flr_i32_f32: r = (uint32_t)(int32_t)floorf(fa); break;
        case GCN_GFX8_VOP3_v_cvt_f32_ubyte0: fr = (float)(a & 0xff); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f32_ubyte1: fr = (float)((a >> 8) & 0xff); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f32_ubyte2: fr = (float)((a >> 16) & 0xff); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f32_ubyte3: fr = (float)(a >> 24); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f16_f32: r = sh_f2h(fa); break;
        case GCN_GFX8_VOP3_v_cvt_f32_f16: fr = sh_h2f(a & 0xffff); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f64_f32: r64 = sh_ud(fa); goto dres;
        case GCN_GFX8_VOP3_v_cvt_f32_f64: fr = (float)sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1,
                                                                  o->neg & 1)); goto fres;
        case GCN_GFX8_VOP3_v_cvt_f64_i32: r64 = sh_ud((double)(int32_t)a); goto dres;
        case GCN_GFX8_VOP3_v_cvt_f64_u32: r64 = sh_ud((double)a); goto dres;
        case GCN_GFX8_VOP3_v_cvt_i32_f64: r = (uint32_t)(int32_t)sh_d(sh_vs64(w, o->s[0], l, o->lit)); break;
        case GCN_GFX8_VOP3_v_cvt_u32_f64: r = (uint32_t)sh_d(sh_vs64(w, o->s[0], l, o->lit)); break;
        case GCN_GFX8_VOP3_v_cvt_pkrtz_f16_f32_e64:
            r = sh_f2h(fa) | (sh_f2h(fb) << 16);
            break;
        case GCN_GFX8_VOP3_v_cvt_pknorm_u16_f32:
            r = (uint32_t)rintf(fminf(fmaxf(fa, 0.0f), 1.0f) * 65535.0f) |
                ((uint32_t)rintf(fminf(fmaxf(fb, 0.0f), 1.0f) * 65535.0f) << 16);
            break;
        case GCN_GFX8_VOP3_v_cvt_pk_u8_f32: {
            uint32_t sh = (b & 3) * 8;

            r = (c & ~(0xffu << sh)) | (((uint32_t)rintf(fminf(fmaxf(fa, 0.0f), 255.0f)) & 0xff) << sh);
            break;
        }
        /* float arithmetic */
        case GCN_GFX8_VOP3_v_add_f32: fr = fa + fb; goto fres;
        case GCN_GFX8_VOP3_v_sub_f32: fr = fa - fb; goto fres;
        case GCN_GFX8_VOP3_v_subrev_f32: fr = fb - fa; goto fres;
        case GCN_GFX8_VOP3_v_mul_f32: fr = fa * fb; goto fres;
        case GCN_GFX8_VOP3_v_mul_legacy_f32: fr = fa == 0 || fb == 0 ? 0 : fa * fb; goto fres;
        case GCN_GFX8_VOP3_v_mac_f32: fr = fa * fb + sh_f(w->v[o->dst][l]); goto fres;
        case GCN_GFX8_VOP3_v_mad_f32: fr = fa * fb + fc; goto fres;
        case GCN_GFX8_VOP3_v_mad_legacy_f32: fr = (fa == 0 || fb == 0 ? 0 : fa * fb) + fc; goto fres;
        case GCN_GFX8_VOP3_v_fma_f32: fr = fmaf(fa, fb, fc); goto fres;
        case GCN_GFX8_VOP3_v_madmk_f32: fr = fa * sh_f(o->lit) + fb; goto fres;
        case GCN_GFX8_VOP3_v_madak_f32: fr = fa * fb + sh_f(o->lit); goto fres;
        case GCN_GFX8_VOP3_v_min_f32: fr = fminf(fa, fb); goto fres;
        case GCN_GFX8_VOP3_v_max_f32: fr = fmaxf(fa, fb); goto fres;
        case GCN_GFX8_VOP3_v_min3_f32: fr = fminf(fminf(fa, fb), fc); goto fres;
        case GCN_GFX8_VOP3_v_max3_f32: fr = fmaxf(fmaxf(fa, fb), fc); goto fres;
        case GCN_GFX8_VOP3_v_med3_f32:
            fr = fmaxf(fminf(fa, fb), fminf(fmaxf(fa, fb), fc));
            goto fres;
        case GCN_GFX8_VOP3_v_fract_f32: fr = fa - floorf(fa); goto fres;
        case GCN_GFX8_VOP3_v_trunc_f32: fr = truncf(fa); goto fres;
        case GCN_GFX8_VOP3_v_ceil_f32: fr = ceilf(fa); goto fres;
        case GCN_GFX8_VOP3_v_rndne_f32: fr = sh_rne(fa); goto fres;
        case GCN_GFX8_VOP3_v_floor_f32: fr = floorf(fa); goto fres;
        case GCN_GFX8_VOP3_v_exp_f32: fr = exp2f(fa); goto fres;
        case GCN_GFX8_VOP3_v_log_f32: fr = log2f(fa); goto fres;
        case GCN_GFX8_VOP3_v_rcp_f32: case GCN_GFX8_VOP3_v_rcp_iflag_f32: fr = 1.0f / fa; goto fres;
        case GCN_GFX8_VOP3_v_rsq_f32: fr = 1.0f / sqrtf(fa); goto fres;
        case GCN_GFX8_VOP3_v_sqrt_f32: fr = sqrtf(fa); goto fres;
        case GCN_GFX8_VOP3_v_sin_f32: fr = sinf(fa * 6.28318530718f); goto fres;
        case GCN_GFX8_VOP3_v_cos_f32: fr = cosf(fa * 6.28318530718f); goto fres;
        case GCN_GFX8_VOP3_v_ldexp_f32: fr = ldexpf(fa, (int32_t)b); goto fres;
        case GCN_GFX8_VOP3_v_frexp_mant_f32: { int e; fr = frexpf(fa, &e); goto fres; }
        case GCN_GFX8_VOP3_v_frexp_exp_i32_f32: { int e = 0; frexpf(fa, &e); r = (uint32_t)e; break; }
        case GCN_GFX8_VOP3_v_div_fixup_f32: fr = fb / fc; goto fres;
        case GCN_GFX8_VOP3_v_div_fmas_f32: fr = fmaf(fa, fb, fc); goto fres;
        /* integer arithmetic */
        case GCN_GFX8_VOP3_v_add_co_u32: case GCN_GFX8_VOP3_v_add_u16:
            r64 = (uint64_t)a + b;
            r = (uint32_t)r64;
            carry = r64 >> 32;
            if (o->op == GCN_GFX8_VOP3_v_add_u16) {
                r &= 0xffff;
            }
            break;
        case GCN_GFX8_VOP3_v_sub_co_u32: r = a - b; carry = b > a; break;
        case GCN_GFX8_VOP3_v_subrev_co_u32: r = b - a; carry = a > b; break;
        case GCN_GFX8_VOP3_v_addc_co_u32: {
            uint64_t cin = o->vop3 ? sh_ss64(w, o->s[2], 0) : w->vcc;

            r64 = (uint64_t)a + b + ((cin >> l) & 1);
            r = (uint32_t)r64;
            carry = r64 >> 32;
            break;
        }
        case GCN_GFX8_VOP3_v_subbrev_co_u32:
            r = a;
            a = b;
            b = r;
            /* fall through */
        case GCN_GFX8_VOP3_v_subb_co_u32: {
            uint64_t cin = o->vop3 ? sh_ss64(w, o->s[2], 0) : w->vcc;

            r64 = (uint64_t)a - b - ((cin >> l) & 1);
            r = (uint32_t)r64;
            carry = (r64 >> 32) & 1;
            break;
        }
        case GCN_GFX8_VOP3_v_mul_u32_u24: r = (a & 0xffffff) * (b & 0xffffff); break;
        case GCN_GFX8_VOP3_v_mul_i32_i24:
            r = (uint32_t)(((int32_t)(a << 8) >> 8) * ((int32_t)(b << 8) >> 8));
            break;
        case GCN_GFX8_VOP3_v_mul_hi_u32_u24:
            r = (uint32_t)(((uint64_t)(a & 0xffffff) * (b & 0xffffff)) >> 32);
            break;
        case GCN_GFX8_VOP3_v_mad_u32_u24: r = (a & 0xffffff) * (b & 0xffffff) + c; break;
        case GCN_GFX8_VOP3_v_mad_i32_i24:
            r = (uint32_t)(((int32_t)(a << 8) >> 8) * ((int32_t)(b << 8) >> 8)) + c;
            break;
        case GCN_GFX8_VOP3_v_mul_lo_u32: r = a * b; break;
        case GCN_GFX8_VOP3_v_mul_hi_u32: r = (uint32_t)(((uint64_t)a * b) >> 32); break;
        case GCN_GFX8_VOP3_v_mul_hi_i32: r = (uint32_t)(((int64_t)(int32_t)a * (int32_t)b) >> 32); break;
        case GCN_GFX8_VOP3_v_mad_u64_u32: {
            uint64_t sum = (uint64_t)a * b + sh_vs64(w, o->s[2], l, o->lit);

            r64 = sum;
            wide = true;
            break;
        }
        case GCN_GFX8_VOP3_v_min_i32: r = (int32_t)a < (int32_t)b ? a : b; break;
        case GCN_GFX8_VOP3_v_max_i32: r = (int32_t)a > (int32_t)b ? a : b; break;
        case GCN_GFX8_VOP3_v_min_u32: r = a < b ? a : b; break;
        case GCN_GFX8_VOP3_v_max_u32: r = a > b ? a : b; break;
        case GCN_GFX8_VOP3_v_min3_u32: r = MIN(MIN(a, b), c); break;
        case GCN_GFX8_VOP3_v_max3_u32: r = MAX(MAX(a, b), c); break;
        case GCN_GFX8_VOP3_v_min3_i32:
            r = (uint32_t)MIN(MIN((int32_t)a, (int32_t)b), (int32_t)c);
            break;
        case GCN_GFX8_VOP3_v_max3_i32:
            r = (uint32_t)MAX(MAX((int32_t)a, (int32_t)b), (int32_t)c);
            break;
        case GCN_GFX8_VOP3_v_med3_u32: r = MAX(MIN(a, b), MIN(MAX(a, b), c)); break;
        case GCN_GFX8_VOP3_v_med3_i32:
            r = (uint32_t)MAX(MIN((int32_t)a, (int32_t)b), MIN(MAX((int32_t)a, (int32_t)b), (int32_t)c));
            break;
        /* bit operations */
        case GCN_GFX8_VOP3_v_and_b32: r = a & b; break;
        case GCN_GFX8_VOP3_v_or_b32: r = a | b; break;
        case GCN_GFX8_VOP3_v_xor_b32: r = a ^ b; break;
        case GCN_GFX8_VOP3_v_not_b32: r = ~a; break;
        case GCN_GFX8_VOP3_v_lshlrev_b32: r = b << (a & 31); break;
        case GCN_GFX8_VOP3_v_lshrrev_b32: r = b >> (a & 31); break;
        case GCN_GFX8_VOP3_v_ashrrev_i32: r = (uint32_t)((int32_t)b >> (a & 31)); break;
        case GCN_GFX8_VOP3_v_lshlrev_b16: r = (b << (a & 15)) & 0xffff; break;
        case GCN_GFX8_VOP3_v_lshrrev_b16: r = (b & 0xffff) >> (a & 15); break;
        case GCN_GFX8_VOP3_v_lshlrev_b64_e64:
            r64 = sh_vs64(w, o->s[1], l, o->lit) << (a & 63);
            wide = true;
            break;
        case GCN_GFX8_VOP3_v_lshrrev_b64:
            r64 = sh_vs64(w, o->s[1], l, o->lit) >> (a & 63);
            wide = true;
            break;
        case GCN_GFX8_VOP3_v_ashrrev_i64:
            r64 = (uint64_t)((int64_t)sh_vs64(w, o->s[1], l, o->lit) >> (a & 63));
            wide = true;
            break;
        case GCN_GFX8_VOP3_v_bfe_u32:
            r = (c & 31) ? (a >> (b & 31)) & ((1u << (c & 31)) - 1) : 0;
            break;
        case GCN_GFX8_VOP3_v_bfe_i32:
            r = (c & 31) ? (uint32_t)((int32_t)(a << (32 - (b & 31) - (c & 31))) >> (32 - (c & 31))) : 0;
            break;
        case GCN_GFX8_VOP3_v_bfi_b32: r = (a & b) | (~a & c); break;
        case GCN_GFX8_VOP3_v_bfm_b32: r = ((1u << (a & 31)) - 1) << (b & 31); break;
        case GCN_GFX8_VOP3_v_alignbit_b32: r = (uint32_t)((((uint64_t)a << 32) | b) >> (c & 31)); break;
        case GCN_GFX8_VOP3_v_alignbyte_b32: r = (uint32_t)((((uint64_t)a << 32) | b) >> ((c & 3) * 8)); break;
        case GCN_GFX8_VOP3_v_bcnt_u32_b32: r = ctpop32(a) + b; break;
        case GCN_GFX8_VOP3_v_bfrev_b32: r = revbit32(a); break;
        case GCN_GFX8_VOP3_v_ffbh_u32: r = a ? clz32(a) : ~0u; break;
        case GCN_GFX8_VOP3_v_ffbl_b32: r = a ? ctz32(a) : ~0u; break;
        case GCN_GFX8_VOP3_v_ffbh_i32: {
            uint32_t x = (int32_t)a < 0 ? ~a : a;

            r = (a == 0 || a == ~0u) ? ~0u : clz32(x) - 1;
            break;
        }
        case GCN_GFX8_VOP3_v_mbcnt_lo_u32_b32: r = ctpop32(a & ((l < 32 ? 1u << l : 0u) - 1)) + b; break;
        case GCN_GFX8_VOP3_v_mbcnt_hi_u32_b32_e64:
            r = ctpop32(a & (l < 32 ? 0u : (1u << (l - 32)) - 1)) + b;
            break;
        case GCN_GFX8_VOP3_v_lerp_u8: {
            int k;

            r = 0;
            for (k = 0; k < 32; k += 8) {
                r |= ((((a >> k) & 0xff) + ((b >> k) & 0xff) + ((c >> k) & 1)) >> 1 & 0xff) << k;
            }
            break;
        }
        case GCN_GFX8_VOP3_v_perm_b32: {
            uint64_t src = ((uint64_t)a << 32) | b;
            int k;

            r = 0;
            for (k = 0; k < 4; k++) {
                uint32_t sel = (c >> (k * 8)) & 0xff;

                r |= (sel < 8 ? (uint32_t)(src >> (sel * 8)) & 0xff : sel == 12 ? 0 : 0xff) << (k * 8);
            }
            break;
        }
        case GCN_GFX8_VOP3_v_cndmask_b32: {
            uint64_t msk = o->vop3 ? sh_ss64(w, o->s[2], 0) : w->vcc;

            r = (msk >> l) & 1 ? sh_mod(b, o->abs & 2, o->neg & 2) : sh_mod(a, o->abs & 1, o->neg & 1);
            break;
        }
        /* 64-bit float */
        case GCN_GFX8_VOP3_v_add_f64_e64:
            r64 = sh_ud(sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1, o->neg & 1)) +
                        sh_d(sh_mod64(sh_vs64(w, o->s[1], l, o->lit), o->abs & 2, o->neg & 2)));
            goto dres;
        case GCN_GFX8_VOP3_v_mul_f64_e64:
            r64 = sh_ud(sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1, o->neg & 1)) *
                        sh_d(sh_mod64(sh_vs64(w, o->s[1], l, o->lit), o->abs & 2, o->neg & 2)));
            goto dres;
        case GCN_GFX8_VOP3_v_fma_f64:
            r64 = sh_ud(fma(sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1, o->neg & 1)),
                            sh_d(sh_mod64(sh_vs64(w, o->s[1], l, o->lit), o->abs & 2, o->neg & 2)),
                            sh_d(sh_mod64(sh_vs64(w, o->s[2], l, o->lit), o->abs & 4, o->neg & 4))));
            goto dres;
        case GCN_GFX8_VOP3_v_rcp_f64:
            r64 = sh_ud(1.0 / sh_d(sh_mod64(sh_vs64(w, o->s[0], l, o->lit), o->abs & 1, o->neg & 1)));
            goto dres;
        default:
            switch (sh_valu_more(w, o, l, a, b, c, fa, fb, fc, &r, &r64, &fr)) {
            case 1: break;
            case 2: wide = true; break;
            case 3: goto fres;
            case 4: goto dres;
            case 5:
                if (o->clamp) {
                    fr = isnan(fr) ? 0.0f : fminf(fmaxf(fr, 0.0f), 1.0f);
                }
                r = sh_f2h(fr);
                break;
            case 6: continue;
            default: return false;
            }
        }
        if (wide) {
            w->v[o->dst][l] = (uint32_t)r64;
            w->v[o->dst + 1][l] = (uint32_t)(r64 >> 32);
        } else {
            w->v[o->dst][l] = r;
        }
        if (carry) {
            carry_out |= 1ull << l;
        }
        continue;
fres:
        w->v[o->dst][l] = sh_u(sh_omod(fr, o->omod, o->clamp));
        continue;
dres:
        w->v[o->dst][l] = (uint32_t)r64;
        w->v[o->dst + 1][l] = (uint32_t)(r64 >> 32);
    }
    switch (o->op) {
    case GCN_GFX8_VOP3_v_add_co_u32:
    case GCN_GFX8_VOP3_v_sub_co_u32:
    case GCN_GFX8_VOP3_v_subrev_co_u32:
    case GCN_GFX8_VOP3_v_addc_co_u32:
    case GCN_GFX8_VOP3_v_subb_co_u32:
        if (o->vop3) {
            sh_ws64(w, o->sdst, (sh_ss64(w, o->sdst, 0) & ~m) | carry_out);
        } else {
            w->vcc = (w->vcc & ~m) | carry_out;
        }
        break;
    }
    return true;
}

/* VOPC (and VOPC in VOP3): the lane bits into VCC or an SGPR pair; v_cmpx
 * also into EXEC */
static bool sh_vopc(GWGcnState *s, struct gw_wave *w, uint32_t op, uint32_t s0, uint32_t s1, uint32_t lit,
                    uint32_t sdst, uint32_t absm, uint32_t negm)
{
    uint64_t bits = 0;
    bool res = false, cmpx = false;
    int l;

    for (l = 0; l < SH_WAVE; l++) {
        if (!(w->exec >> l & 1)) {
            continue;
        }
        if (!sh_vopc_lane(op, w, s0, s1, l, lit, absm, negm, &res, &cmpx)) {
            return false;
        }
        if (res) {
            bits |= 1ull << l;
        }
    }
    if (!w->exec && !sh_vopc_lane(op, w, s0, s1, 0, lit, absm, negm, &res, &cmpx)) {
        return false;
    }
    sh_ws64(w, sdst, bits);
    if (cmpx) {
        w->exec = bits;
    }
    return true;
}

/* the 10- and 11-bit floats */
static float gfx_small_float(uint32_t v, int mant)
{
    uint32_t e = (v >> mant) & 31, m = v & ((1u << mant) - 1);

    if (e == 31) {
        return m ? NAN : INFINITY;
    }
    return e ? ldexpf(1.0f + (float)m / (1 << mant), (int)e - 15) : ldexpf((float)m / (1 << mant), -14);
}

static uint32_t gfx_to_small(float f, int mant)
{
    int e;
    uint32_t m;

    if (isnan(f)) {
        return (31u << mant) | 1;
    }
    if (f <= 0.0f) {
        return 0;
    }
    if (isinf(f) || f >= 65536.0f) {
        return isinf(f) ? 31u << mant : (30u << mant) | ((1u << mant) - 1);
    }
    f = frexpf(f, &e);                                  /* 0.5..1 */
    e += 14;
    if (e <= 0) {
        return (uint32_t)ldexpf(f, e - 1 + mant + 1) & ((1u << mant) - 1);
    }
    m = (uint32_t)((f * 2.0f - 1.0f) * (1 << mant));
    return ((uint32_t)e << mant) | m;
}

/* ---- vector memory ---------------------------------------------------------- */

struct sh_rsrc {
    uint64_t base;
    uint32_t stride, nrec;
    bool swizzle, add_tid;
};

static void sh_rsrc(struct gw_wave *w, uint32_t sreg, struct sh_rsrc *r)
{
    uint32_t d1 = w->s[sreg + 1], d3 = w->s[sreg + 3];

    r->base = w->s[sreg] | ((uint64_t)(d1 & 0xffff) << 32);
    r->stride = (d1 >> 16) & 0x3fff;
    r->nrec = w->s[sreg + 2];
    r->swizzle = (d1 >> 31) & 1;
    r->add_tid = (d3 >> 23) & 1;
}

static int sh_fmt_layout(uint32_t dfmt, uint32_t *bits, uint32_t *shift);
static uint32_t sh_unpack(uint32_t raw, uint32_t bits, uint32_t nfmt);
static uint32_t sh_pack(uint32_t v, uint32_t bits, uint32_t nfmt);

/* an element of a typed buffer: the four values after the descriptor's swizzle */
static void sh_buf_load(GWGcnState *s, int vmid, uint64_t a, uint32_t dfmt, uint32_t nfmt, uint32_t swz, uint32_t out[4])
{
    uint32_t bits[4], shift[4], raw[4] = { 0 }, comp[4] = { 0, 0, 0, 0 }, one, c;
    int n = sh_fmt_layout(dfmt, bits, shift), i;

    one = nfmt == 4 || nfmt == 5 ? 1 : 0x3f800000u;
    comp[3] = one;
    if (n) {
        gw_gcn_vm_rw(s, vmid, a, raw, (shift[n - 1] + bits[n - 1] + 7) / 8, false);
        for (i = 0; i < n; i++) {
            comp[i] = sh_unpack(le32_to_cpu(raw[shift[i] / 32]) >> (shift[i] % 32), bits[i], nfmt);
        }
    }
    for (c = 0; c < 4; c++) {
        uint32_t sel = (swz >> (c * 3)) & 7;

        out[c] = sel >= 4 ? comp[sel - 4] : sel == 1 ? one : 0;
    }
}

static void sh_buf_store(GWGcnState *s, int vmid, uint64_t a, uint32_t dfmt, uint32_t nfmt, const uint32_t in[4])
{
    uint32_t bits[4], shift[4], raw[4] = { 0 };
    int n = sh_fmt_layout(dfmt, bits, shift), i;

    if (!n) {
        return;
    }
    for (i = 0; i < n; i++) {
        raw[shift[i] / 32] |= sh_pack(in[i], bits[i], nfmt) << (shift[i] % 32);
    }
    for (i = 0; i < 4; i++) {
        raw[i] = cpu_to_le32(raw[i]);
    }
    gw_gcn_vm_rw(s, vmid, a, raw, (shift[n - 1] + bits[n - 1] + 7) / 8, true);
}

static bool sh_mubuf(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t w0, uint32_t w1, bool mtbuf)
{
    uint32_t op = mtbuf ? (w0 >> 15) & 0xf : (w0 >> 18) & 0x7f;
    uint32_t off = w0 & 0xfff, vaddr = w1 & 0xff, vdata = (w1 >> 8) & 0xff, srsrc = ((w1 >> 16) & 0x1f) * 4;
    uint32_t soff = sh_ss(w, w1 >> 24, 0), n = 0, i, size = 4, dfmt = (w0 >> 19) & 0xf;
    bool offen = w0 & (1u << 12), idxen = w0 & (1u << 13), store = false, fmt = mtbuf, atomic = false;
    uint32_t nfmt = (w0 >> 23) & 7, swz;
    struct sh_rsrc r;
    int l;

    if (mtbuf) {
        /* tbuffer_load/store_format_x..xyzw: 0-3 load, 4-7 store */
        n = (op & 3) + 1;
        store = op >= 4;
    } else {
        switch (op) {
        case GCN_GFX8_MUBUF_buffer_load_dword: n = 1; break;
        case GCN_GFX8_MUBUF_buffer_load_dwordx2: n = 2; break;
        case GCN_GFX8_MUBUF_buffer_load_dwordx3: n = 3; break;
        case GCN_GFX8_MUBUF_buffer_load_dwordx4: n = 4; break;
        case GCN_GFX8_MUBUF_buffer_store_dword: n = 1; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_dwordx2: n = 2; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_dwordx3: n = 3; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_dwordx4: n = 4; store = true; break;
        case GCN_GFX8_MUBUF_buffer_load_ubyte: n = 1; size = 1; break;
        case GCN_GFX8_MUBUF_buffer_load_sbyte: n = 1; size = 0x81; break;
        case GCN_GFX8_MUBUF_buffer_load_ushort: n = 1; size = 2; break;
        case GCN_GFX8_MUBUF_buffer_load_sshort: n = 1; size = 0x82; break;
        case GCN_GFX8_MUBUF_buffer_store_byte: n = 1; size = 1; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_short: n = 1; size = 2; store = true; break;
        case GCN_GFX8_MUBUF_buffer_load_format_x: n = 1; fmt = true; break;
        case GCN_GFX8_MUBUF_buffer_load_format_xy: n = 2; fmt = true; break;
        case GCN_GFX8_MUBUF_buffer_load_format_xyz: n = 3; fmt = true; break;
        case GCN_GFX8_MUBUF_buffer_load_format_xyzw: n = 4; fmt = true; break;
        case GCN_GFX8_MUBUF_buffer_store_format_x: n = 1; fmt = true; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_format_xy: n = 2; fmt = true; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_format_xyz: n = 3; fmt = true; store = true; break;
        case GCN_GFX8_MUBUF_buffer_store_format_xyzw: n = 4; fmt = true; store = true; break;
        case GCN_GFX8_MUBUF_buffer_atomic_add: case GCN_GFX8_MUBUF_buffer_atomic_sub:
        case GCN_GFX8_MUBUF_buffer_atomic_swap: case GCN_GFX8_MUBUF_buffer_atomic_umin:
        case GCN_GFX8_MUBUF_buffer_atomic_umax: case GCN_GFX8_MUBUF_buffer_atomic_smin:
        case GCN_GFX8_MUBUF_buffer_atomic_smax: case GCN_GFX8_MUBUF_buffer_atomic_and:
        case GCN_GFX8_MUBUF_buffer_atomic_or: case GCN_GFX8_MUBUF_buffer_atomic_xor:
        case GCN_GFX8_MUBUF_buffer_atomic_inc: case GCN_GFX8_MUBUF_buffer_atomic_dec:
            n = 1;
            atomic = true;
            break;
        case GCN_GFX8_MUBUF_buffer_wbinvl1: case GCN_GFX8_MUBUF_buffer_wbinvl1_vol:
            return true;
        default:
            return false;
        }
    }
    sh_rsrc(w, srsrc, &r);
    if (fmt && !mtbuf) {
        dfmt = (w->s[srsrc + 3] >> 15) & 0xf;           /* the descriptor's DATA_FORMAT, NUM_FORMAT */
        nfmt = (w->s[srsrc + 3] >> 12) & 7;
    }
    swz = w->s[srsrc + 3] & 0xfff;
    for (l = 0; l < SH_WAVE; l++) {
        uint64_t a;
        uint32_t index = 0, offset = off + soff, cb = size;

        if (!(w->exec >> l & 1)) {
            continue;
        }
        if (idxen) {
            index = w->v[vaddr][l];
        }
        if (offen) {
            offset += w->v[idxen ? vaddr + 1 : vaddr][l];
        }
        if (r.add_tid) {
            index += l;
        }
        /* range check: records are bytes without a stride, elements with one */
        if (r.stride ? index >= r.nrec : (uint64_t)offset + (fmt ? 1 : (cb & 0x7f) * n) > r.nrec) {
            if (!store) {
                for (i = 0; i < n; i++) {
                    w->v[vdata + i][l] = 0;
                }
            }
            continue;
        }
        a = r.base + (uint64_t)index * r.stride + offset;
        if (!mtbuf && (w0 & (1u << 15))) {              /* GCN 1's ADDR64: an address to add */
            a += w->v[vaddr][l] | ((uint64_t)w->v[(vaddr + 1) & 255][l] << 32);
        }
        if (atomic) {
            uint32_t old = gw_gcn_rd32(s, g->vmid, a), v = w->v[vdata][l], nv;

            switch (op) {
            case GCN_GFX8_MUBUF_buffer_atomic_add: nv = old + v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_sub: nv = old - v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_swap: nv = v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_umin: nv = MIN(old, v); break;
            case GCN_GFX8_MUBUF_buffer_atomic_umax: nv = MAX(old, v); break;
            case GCN_GFX8_MUBUF_buffer_atomic_smin: nv = (uint32_t)MIN((int32_t)old, (int32_t)v); break;
            case GCN_GFX8_MUBUF_buffer_atomic_smax: nv = (uint32_t)MAX((int32_t)old, (int32_t)v); break;
            case GCN_GFX8_MUBUF_buffer_atomic_and: nv = old & v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_or: nv = old | v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_xor: nv = old ^ v; break;
            case GCN_GFX8_MUBUF_buffer_atomic_inc: nv = old >= v ? 0 : old + 1; break;
            default: nv = (old == 0 || old > v) ? v : old - 1; break;
            }
            gw_gcn_wr32(s, g->vmid, a, nv);
            if (w0 & (1u << 14)) {      /* glc: the old value back */
                w->v[vdata][l] = old;
            }
            continue;
        }
        if (fmt) {
            uint32_t c[4] = { 0, 0, 0, 0 };

            if (store) {
                for (i = 0; i < n; i++) {
                    c[i] = w->v[vdata + i][l];
                }
                sh_buf_store(s, g->vmid, a, dfmt, nfmt, c);
            } else {
                sh_buf_load(s, g->vmid, a, dfmt, nfmt, swz, c);
                for (i = 0; i < n; i++) {
                    w->v[vdata + i][l] = c[i];
                }
            }
            continue;
        }
        if (cb & 0x80 || cb < 4) {
            uint32_t v = 0, bytes = cb & 0x7f;

            if (store) {
                v = cpu_to_le32(w->v[vdata][l]);
                gw_gcn_vm_rw(s, g->vmid, a, &v, bytes, true);
            } else {
                gw_gcn_vm_rw(s, g->vmid, a, &v, bytes, false);
                v = le32_to_cpu(v);
                if (cb == 0x81) {
                    v = (uint32_t)(int8_t)v;
                } else if (cb == 0x82) {
                    v = (uint32_t)(int16_t)v;
                }
                w->v[vdata][l] = v;
            }
            continue;
        }
        for (i = 0; i < n; i++) {
            if (store) {
                gw_gcn_wr32(s, g->vmid, a + i * 4, w->v[vdata + i][l]);
            } else {
                w->v[vdata + i][l] = gw_gcn_rd32(s, g->vmid, a + i * 4);
            }
        }
    }
    return true;
}

static bool sh_flat(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t w0, uint32_t w1)
{
    uint32_t op = (w0 >> 18) & 0x7f, vaddr = w1 & 0xff, vdata = (w1 >> 8) & 0xff, vdst = w1 >> 24;
    uint32_t n = 0, i, size = 4;
    bool store = false;
    int l;

    switch (op) {
    case GCN_GFX8_FLAT_flat_load_dword: n = 1; break;
    case GCN_GFX8_FLAT_flat_load_dwordx2: n = 2; break;
    case GCN_GFX8_FLAT_flat_load_dwordx3: n = 3; break;
    case GCN_GFX8_FLAT_flat_load_dwordx4: n = 4; break;
    case GCN_GFX8_FLAT_flat_store_dword: n = 1; store = true; break;
    case GCN_GFX8_FLAT_flat_store_dwordx2: n = 2; store = true; break;
    case GCN_GFX8_FLAT_flat_store_dwordx3: n = 3; store = true; break;
    case GCN_GFX8_FLAT_flat_store_dwordx4: n = 4; store = true; break;
    case GCN_GFX8_FLAT_flat_load_ubyte: n = 1; size = 1; break;
    case GCN_GFX8_FLAT_flat_load_ushort: n = 1; size = 2; break;
    case GCN_GFX8_FLAT_flat_store_byte: n = 1; size = 1; store = true; break;
    case GCN_GFX8_FLAT_flat_store_short: n = 1; size = 2; store = true; break;
    case GCN_GFX8_FLAT_flat_load_sbyte: n = 1; size = 1; break;
    case GCN_GFX8_FLAT_flat_load_sshort: n = 1; size = 2; break;
    case 0x40 ... 0x4c:
        for (l = 0; l < SH_WAVE; l++) {
            uint64_t a = (w->v[vaddr][l] | ((uint64_t)w->v[vaddr + 1][l] << 32)) & 0xffffffffffffull;
            uint32_t old, nv, v = w->v[vdata][l];

            if (!(w->exec >> l & 1)) {
                continue;
            }
            nv = old = gw_gcn_rd32(s, g->vmid, a);
            switch (op) {
            case 0x40: nv = v; break;
            case 0x41: nv = old == w->v[vdata + 1][l] ? v : old; break;
            case 0x42: nv = old + v; break;
            case 0x43: nv = old - v; break;
            case 0x44: nv = (uint32_t)MIN((int32_t)old, (int32_t)v); break;
            case 0x45: nv = MIN(old, v); break;
            case 0x46: nv = (uint32_t)MAX((int32_t)old, (int32_t)v); break;
            case 0x47: nv = MAX(old, v); break;
            case 0x48: nv = old & v; break;
            case 0x49: nv = old | v; break;
            case 0x4a: nv = old ^ v; break;
            case 0x4b: nv = old >= v ? 0 : old + 1; break;
            case 0x4c: nv = !old || old > v ? v : old - 1; break;
            }
            gw_gcn_wr32(s, g->vmid, a, nv);
            if (w0 & (1u << 16)) {
                w->v[vdst][l] = old;
            }
        }
        return true;
    default:
        return false;
    }
    for (l = 0; l < SH_WAVE; l++) {
        uint64_t a;

        if (!(w->exec >> l & 1)) {
            continue;
        }
        a = (w->v[vaddr][l] | ((uint64_t)w->v[vaddr + 1][l] << 32)) & 0xffffffffffffull;
        if (size < 4) {
            uint32_t v = 0;

            if (store) {
                v = cpu_to_le32(w->v[vdata][l]);
                gw_gcn_vm_rw(s, g->vmid, a, &v, size, true);
            } else {
                gw_gcn_vm_rw(s, g->vmid, a, &v, size, false);
                v = le32_to_cpu(v);
                w->v[vdst][l] = op == GCN_GFX8_FLAT_flat_load_sbyte ? (uint32_t)(int8_t)v :
                                op == GCN_GFX8_FLAT_flat_load_sshort ? (uint32_t)(int16_t)v : v;
            }
            continue;
        }
        for (i = 0; i < n; i++) {
            if (store) {
                gw_gcn_wr32(s, g->vmid, a + i * 4, w->v[vdata + i][l]);
            } else {
                w->v[vdst + i][l] = gw_gcn_rd32(s, g->vmid, a + i * 4);
            }
        }
    }
    return true;
}

static bool sh_ds(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint32_t w0, uint32_t w1)
{
    uint32_t op = (w0 >> 17) & 0xff, off0 = w0 & 0xff, off1 = (w0 >> 8) & 0xff;
    uint32_t addr = w1 & 0xff, d0 = (w1 >> 8) & 0xff, d1 = (w1 >> 16) & 0xff, vdst = w1 >> 24;
    uint32_t off16 = off0 | (off1 << 8);
    int l;

    for (l = 0; l < SH_WAVE; l++) {
        uint32_t a = w->v[addr][l], *p, *q;

        if (!(w->exec >> l & 1)) {
            continue;
        }
#define LDS(x) ((uint32_t *)(g->lds + ((x) & (SH_LDS - 4))))
        switch (op) {
        case GCN_GFX8_DS_ds_write_b32: *LDS(a + off16) = w->v[d0][l]; break;
        case GCN_GFX8_DS_ds_write_b64:
            *LDS(a + off16) = w->v[d0][l];
            *LDS(a + off16 + 4) = w->v[d0 + 1][l];
            break;
        case GCN_GFX8_DS_ds_write2_b32:
            *LDS(a + off0 * 4) = w->v[d0][l];
            *LDS(a + off1 * 4) = w->v[d1][l];
            break;
        case GCN_GFX8_DS_ds_write2st64_b32:
            *LDS(a + off0 * 256) = w->v[d0][l];
            *LDS(a + off1 * 256) = w->v[d1][l];
            break;
        case GCN_GFX8_DS_ds_read_b32: w->v[vdst][l] = *LDS(a + off16); break;
        case GCN_GFX8_DS_ds_read_b64:
            w->v[vdst][l] = *LDS(a + off16);
            w->v[vdst + 1][l] = *LDS(a + off16 + 4);
            break;
        case GCN_GFX8_DS_ds_read2_b32:
            w->v[vdst][l] = *LDS(a + off0 * 4);
            w->v[vdst + 1][l] = *LDS(a + off1 * 4);
            break;
        case GCN_GFX8_DS_ds_read2st64_b32:
            w->v[vdst][l] = *LDS(a + off0 * 256);
            w->v[vdst + 1][l] = *LDS(a + off1 * 256);
            break;
        case GCN_GFX8_DS_ds_write_b8: g->lds[(a + off16) & (SH_LDS - 1)] = w->v[d0][l]; break;
        case GCN_GFX8_DS_ds_write_b16: stw_le_p(g->lds + ((a + off16) & (SH_LDS - 2)), w->v[d0][l]); break;
        case GCN_GFX8_DS_ds_read_i8: w->v[vdst][l] = (int8_t)g->lds[(a + off16) & (SH_LDS - 1)]; break;
        case GCN_GFX8_DS_ds_read_u8: w->v[vdst][l] = g->lds[(a + off16) & (SH_LDS - 1)]; break;
        case GCN_GFX8_DS_ds_read_i16: w->v[vdst][l] = (int16_t)lduw_le_p(g->lds + ((a + off16) & (SH_LDS - 2))); break;
        case GCN_GFX8_DS_ds_read_u16: w->v[vdst][l] = lduw_le_p(g->lds + ((a + off16) & (SH_LDS - 2))); break;
        case GCN_GFX8_DS_ds_write2_b64: case GCN_GFX8_DS_ds_write2st64_b64: {
            uint32_t k = op == GCN_GFX8_DS_ds_write2_b64 ? 8 : 512;

            *LDS(a + off0 * k) = w->v[d0][l];
            *LDS(a + off0 * k + 4) = w->v[d0 + 1][l];
            *LDS(a + off1 * k) = w->v[d1][l];
            *LDS(a + off1 * k + 4) = w->v[d1 + 1][l];
            break;
        }
        case GCN_GFX8_DS_ds_read2_b64: case GCN_GFX8_DS_ds_read2st64_b64: {
            uint32_t k = op == GCN_GFX8_DS_ds_read2_b64 ? 8 : 512;

            w->v[vdst][l] = *LDS(a + off0 * k);
            w->v[vdst + 1][l] = *LDS(a + off0 * k + 4);
            w->v[vdst + 2][l] = *LDS(a + off1 * k);
            w->v[vdst + 3][l] = *LDS(a + off1 * k + 4);
            break;
        }
        case 0x00 ... 0x0c: case 0x10 ... 0x13: case 0x15: case 0x20 ... 0x2d: case 0x30 ... 0x33: case 0x35: {
            uint32_t v = w->v[d0][l], u = w->v[d1][l], old, nv;         /* the 32-bit atomics; + 0x20: the old value back */

            p = LDS(a + off16);
            nv = old = *p;
            switch (op & 0x1f) {
            case 0x00: nv = old + v; break;
            case 0x01: nv = old - v; break;
            case 0x02: nv = v - old; break;
            case 0x03: nv = old >= v ? 0 : old + 1; break;
            case 0x04: nv = !old || old > v ? v : old - 1; break;
            case 0x05: nv = (uint32_t)MIN((int32_t)old, (int32_t)v); break;
            case 0x06: nv = (uint32_t)MAX((int32_t)old, (int32_t)v); break;
            case 0x07: nv = MIN(old, v); break;
            case 0x08: nv = MAX(old, v); break;
            case 0x09: nv = old & v; break;
            case 0x0a: nv = old | v; break;
            case 0x0b: nv = old ^ v; break;
            case 0x0c: nv = (old & ~v) | u; break;
            case 0x0d: nv = v; break;
            case 0x10: nv = old == v ? u : old; break;
            case 0x11: nv = sh_f(old) == sh_f(v) ? u : old; break;
            case 0x12: nv = sh_u(fminf(sh_f(old), sh_f(v))); break;
            case 0x13: nv = sh_u(fmaxf(sh_f(old), sh_f(v))); break;
            case 0x15: nv = sh_u(sh_f(old) + sh_f(v)); break;
            }
            *p = nv;
            if (op & 0x20) {
                w->v[vdst][l] = old;
            }
            break;
        }
        case GCN_GFX8_DS_ds_swizzle_b32: {
            /* the bit mode (offset bit 15 clear): and/or/xor masks on lanes in 32 */
            uint32_t and_m = off16 & 0x1f, or_m = (off16 >> 5) & 0x1f, xor_m = (off16 >> 10) & 0x1f;
            int src = (l & 0x20) | ((((l & 0x1f) & and_m) | or_m) ^ xor_m);

            w->v[vdst][l] = w->v[addr][src];
            break;
        }
        default:
            (void)q;
            return false;
        }
#undef LDS
    }
    return true;
}

/* ---- image memory (MIMG) -------------------------------------------------------- */

/* an image descriptor (T#, 8 dwords): linear surfaces (the tiled layouts of
 * GB_TILE_MODE are not modelled yet) */
#include "gw_gcn_tex.inc"

/* ---- the wave --------------------------------------------------------------- */

static uint32_t sh_fetch(GWGcnState *s, struct gw_group *g, struct gw_wave *w, uint64_t at)
{
    return gw_gcn_rd32(s, g->vmid, at);
}

static bool sh_exp(struct gw_wave *w, uint32_t w0, uint32_t w1);
static bool sh_vintrp(struct gw_wave *w, uint32_t op, uint32_t dst, uint32_t src, uint32_t a, uint32_t c);

/* SDWA: a byte or half word of the operand */
static uint32_t sh_sdwa_sel(uint32_t v, uint32_t sel, bool sext)
{
    if (sel < 4) {
        v = (v >> (sel * 8)) & 0xff;
        return sext ? (uint32_t)(int8_t)v : v;
    }
    if (sel < 6) {
        v = (v >> ((sel - 4) * 16)) & 0xffff;
        return sext ? (uint32_t)(int16_t)v : v;
    }
    return v;
}

/* DPP: the lane whose value lane l gets, -1: none */
static int sh_dpp_lane(uint32_t ctl, int l)
{
    int row = l & ~15, n = ctl & 15;

    if (ctl < 0x100) {
        return (l & ~3) | ((ctl >> ((l & 3) * 2)) & 3);
    }
    switch (ctl >> 4) {
    case 0x10: return (l & 15) < n ? -1 : l - n;                /* row shift left */
    case 0x11: return (l & 15) + n > 15 ? -1 : l + n;           /* right */
    case 0x12: return row | ((l + n) & 15);                     /* rotate */
    }
    switch (ctl) {
    case 0x130: return l + 1 < SH_WAVE ? l + 1 : -1;            /* wavefront shifts and rotations */
    case 0x134: return (l + 1) % SH_WAVE;
    case 0x138: return l - 1;
    case 0x13c: return (l + SH_WAVE - 1) % SH_WAVE;
    case 0x140: return row | (15 - (l & 15));                   /* mirror */
    case 0x141: return (l & ~7) | (7 - (l & 7));
    case 0x142: return l < 16 ? -1 : row - 1;                   /* broadcast the row before's last */
    case 0x143: return l < 32 ? -1 : 31;
    }
    return -1;
}

/* an instruction with an SDWA or DPP operand (GFX 8): the operands made
 * ready, the plain instruction, then the part of the result that is kept.
 * vopc: the comparison's number, else -1 */
static bool sh_sub(GWGcnState *s, struct gw_wave *w, struct sh_vop *o, int vopc, uint32_t x, bool sdwa)
{
    uint64_t exec = w->exec;
    uint32_t was[SH_WAVE];
    bool ok;
    int l;

    if (sdwa) {
        uint32_t s0 = (x & 0xff) + 256, s1 = o->s[1];

        for (l = 0; l < SH_WAVE; l++) {
            w->op[0][l] = sh_sdwa_sel(sh_vs(w, s0, l, 0), (x >> 16) & 7, x & (1u << 19));
            w->op[1][l] = sh_sdwa_sel(sh_vs(w, s1, l, 0), (x >> 24) & 7, x & (1u << 27));
        }
        o->neg = ((x >> 20) & 1) | ((x >> 28) & 1) << 1;
        o->abs = ((x >> 21) & 1) | ((x >> 29) & 1) << 1;
        o->clamp = (x >> 13) & 1;
        o->s[1] = 513;
    } else {
        uint32_t ctl = (x >> 8) & 0x1ff;

        for (l = 0; l < SH_WAVE; l++) {
            int f = sh_dpp_lane(ctl, l);
            bool in = (x >> (28 + (l >> 4)) & 1) && (x >> (24 + (l >> 2 & 3)) & 1);

            if (f >= 0 && (exec >> f & 1) && in) {
                w->op[0][l] = w->v[x & 0xff][f];
            } else {
                w->op[0][l] = 0;
                if (!in || !(x & (1u << 19))) {                 /* BOUND_CTRL: 0 instead of nothing */
                    w->exec &= ~(1ull << l);
                }
            }
        }
        o->neg = ((x >> 20) & 1) | ((x >> 22) & 1) << 1;
        o->abs = ((x >> 21) & 1) | ((x >> 23) & 1) << 1;
    }
    o->s[0] = 512;
    if (vopc >= 0) {
        ok = sh_vopc(s, w, vopc, o->s[0], o->s[1], 0, SRC_VCC_LO, o->abs, o->neg);
    } else {
        memcpy(was, w->v[o->dst], sizeof(was));
        ok = sh_valu(s, w, o);
        if (sdwa && ((x >> 8) & 7) != 6) {
            uint32_t sel = (x >> 8) & 7, sh = sel < 4 ? sel * 8 : (sel - 4) * 16, m = sel < 4 ? 0xff : 0xffff;

            for (l = 0; l < SH_WAVE; l++) {
                if (exec >> l & 1) {
                    uint32_t v = (w->v[o->dst][l] & m) << sh, un = (x >> 11) & 3;

                    w->v[o->dst][l] = un == 2 ? (was[l] & ~(m << sh)) | v :
                                      un == 1 && (v >> sh & (m ^ m >> 1)) ? v | ~((m << sh) | ((1u << sh) - 1)) : v;
                }
            }
        }
    }
    if (vopc < 0 || w->exec != exec) {
        w->exec = vopc < 0 ? exec : w->exec;
    }
    return ok;
}

#include "gw_gcn_si.inc"

/* runs the wave until it ends or reaches a barrier */
static void sh_run(GWGcnState *s, struct gw_group *g, struct gw_wave *w)
{
    if (GCN_LEVEL(s) == 6) {
        sh_run_si(s, g, w);
        return;
    }
    w->barrier = false;
    while (!w->done && !w->barrier) {
        uint32_t w0 = sh_fetch(s, g, w, w->pc), w1 = 0, lit = 0, len = 4;
        bool ok = true;

        if (s->trace_sh && w->steps < 256) {
            fprintf(stderr, "gw-gcn: sh %" PRIx64 ": %08x %08x\n", w->pc, w0, sh_fetch(s, g, w, w->pc + 4));
        }
        if (++w->steps > SH_STEPS) {
            sh_report(s, w, "too many steps", w0, 0);
            return;
        }
        if ((w0 >> 23) == 0x17d) {                              /* SOP1 */
            if ((w0 & 0xff) == SRC_LITERAL) {
                lit = sh_fetch(s, g, w, w->pc + 4);
                len = 8;
            }
            ok = sh_sop1(s, w, (w0 >> 8) & 0xff, (w0 >> 16) & 0x7f, w0 & 0xff, lit);
        } else if ((w0 >> 23) == 0x17e) {                       /* SOPC */
            if ((w0 & 0xff) == SRC_LITERAL || ((w0 >> 8) & 0xff) == SRC_LITERAL) {
                lit = sh_fetch(s, g, w, w->pc + 4);
                len = 8;
            }
            ok = sh_sopc(s, w, (w0 >> 16) & 0x7f, w0 & 0xff, (w0 >> 8) & 0xff, lit);
        } else if ((w0 >> 23) == 0x17f) {                       /* SOPP */
            if (!sh_sopp(s, w, (w0 >> 16) & 0x7f, w0 & 0xffff, &ok)) {
                if (ok) {
                    w->done = true;
                    return;
                }
            }
        } else if ((w0 >> 28) == 0xb) {                         /* SOPK */
            uint32_t op = (w0 >> 23) & 0x1f;

            if (op == GCN_GFX8_SOPK_s_setreg_imm32_b32) {
                len = 8;
                ok = true;
            } else {
                ok = sh_sopk(s, w, op, (w0 >> 16) & 0x7f, w0 & 0xffff);
            }
        } else if ((w0 >> 30) == 2) {                           /* SOP2 */
            if ((w0 & 0xff) == SRC_LITERAL || ((w0 >> 8) & 0xff) == SRC_LITERAL) {
                lit = sh_fetch(s, g, w, w->pc + 4);
                len = 8;
            }
            ok = sh_sop2(s, w, (w0 >> 23) & 0x7f, (w0 >> 16) & 0x7f, w0 & 0xff, (w0 >> 8) & 0xff, lit);
        } else if ((w0 >> 26) == 0x30) {                       /* SMEM */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_smem(s, g, w, w0, w1);
        } else if ((w0 >> 26) == 0x34) {                       /* VOP3 (a, b) */
            struct sh_vop o = { 0 };
            uint32_t op;

            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            op = (w0 >> 16) & 0x3ff;
            o.op = op;
            o.dst = w0 & 0xff;
            o.s[0] = w1 & 0x1ff;
            o.s[1] = (w1 >> 9) & 0x1ff;
            o.s[2] = (w1 >> 18) & 0x1ff;
            o.omod = (w1 >> 27) & 3;
            o.neg = w1 >> 29;
            o.vop3 = true;
            if (op < 0x100) {                                   /* VOPC: the SGPR pair in vdst */
                ok = sh_vopc(s, w, op, o.s[0], o.s[1], 0, o.dst, (w0 >> 8) & 7, o.neg);
            } else {
                bool vop3b = op == GCN_GFX8_VOP3_v_add_co_u32 || op == GCN_GFX8_VOP3_v_sub_co_u32 ||
                             op == GCN_GFX8_VOP3_v_subrev_co_u32 || op == GCN_GFX8_VOP3_v_addc_co_u32 ||
                             op == GCN_GFX8_VOP3_v_subb_co_u32 || op == GCN_GFX8_VOP3_v_div_scale_f32 || op == GCN_GFX8_VOP3_v_div_scale_f64 ||
                             op == GCN_GFX8_VOP3_v_mad_u64_u32 || op == GCN_GFX8_VOP3_v_mad_i64_i32;

                if (vop3b) {
                    o.sdst = (w0 >> 8) & 0x7f;
                } else {
                    o.abs = (w0 >> 8) & 7;
                    o.clamp = (w0 >> 15) & 1;
                }
                if (op == GCN_GFX8_VOP3_v_div_scale_f32 || op == GCN_GFX8_VOP3_v_div_scale_f64) {
                    /* no scaling needed for the values seen here: src0, VCC clear */
                    int l;

                    for (l = 0; l < SH_WAVE; l++) {
                        if (w->exec >> l & 1) {
                            uint64_t v = sh_vs64(w, o.s[0], l, 0);

                            w->v[o.dst][l] = op == GCN_GFX8_VOP3_v_div_scale_f64 ? (uint32_t)v : sh_vs(w, o.s[0], l, 0);
                            if (op == GCN_GFX8_VOP3_v_div_scale_f64) {
                                w->v[o.dst + 1][l] = (uint32_t)(v >> 32);
                            }
                        }
                    }
                    sh_ws64(w, o.sdst, 0);
                    ok = true;
                } else {
                    ok = sh_valu(s, w, &o);
                }
            }
        } else if ((w0 >> 25) == 0x3f) {                        /* VOP1 */
            struct sh_vop o = { 0 };

            o.op = ((w0 >> 9) & 0xff) + 0x140;
            o.dst = (w0 >> 17) & 0xff;
            o.s[0] = w0 & 0x1ff;
            o.s[1] = o.s[2] = 128;
            if (o.s[0] == SRC_SDWA || o.s[0] == SRC_DPP) {
                ok = sh_sub(s, w, &o, -1, sh_fetch(s, g, w, w->pc + 4), o.s[0] == SRC_SDWA);
                len = 8;
            } else {
                if (o.s[0] == SRC_LITERAL) {
                    o.lit = sh_fetch(s, g, w, w->pc + 4);
                    len = 8;
                }
                ok = sh_valu(s, w, &o);
            }
        } else if ((w0 >> 25) == 0x3e) {                        /* VOPC */
            uint32_t s0 = w0 & 0x1ff;

            if (s0 == SRC_SDWA || s0 == SRC_DPP) {
                struct sh_vop o = { .s = { 0, ((w0 >> 9) & 0xff) + 256, 128 } };

                ok = sh_sub(s, w, &o, (w0 >> 17) & 0xff, sh_fetch(s, g, w, w->pc + 4), s0 == SRC_SDWA);
                w->pc += 8;
                if (!ok) {
                    sh_report(s, w, "unknown comparison", w0, 0);
                    return;
                }
                continue;
            }
            if (s0 == SRC_LITERAL) {
                lit = sh_fetch(s, g, w, w->pc + 4);
                len = 8;
            }
            ok = sh_vopc(s, w, (w0 >> 17) & 0xff, s0, ((w0 >> 9) & 0xff) + 256, lit, SRC_VCC_LO, 0, 0);
        } else if (!(w0 >> 31)) {                               /* VOP2 */
            struct sh_vop o = { 0 };
            uint32_t op = (w0 >> 25) & 0x3f;

            o.op = op + 0x100;
            o.dst = (w0 >> 17) & 0xff;
            o.s[0] = w0 & 0x1ff;
            o.s[1] = ((w0 >> 9) & 0xff) + 256;
            o.s[2] = 128;
            if (o.s[0] == SRC_SDWA || o.s[0] == SRC_DPP) {
                if (op == GCN_GFX8_VOP2_v_mac_f32) {
                    o.s[2] = o.dst + 256;
                }
                ok = sh_sub(s, w, &o, -1, sh_fetch(s, g, w, w->pc + 4), o.s[0] == SRC_SDWA);
                w->pc += 8;
                if (!ok) {
                    sh_report(s, w, "unknown instruction (SDWA/DPP)", w0, 0);
                    return;
                }
                continue;
            }
            if (o.s[0] == SRC_LITERAL || op == GCN_GFX8_VOP2_v_madmk_f32 || op == GCN_GFX8_VOP2_v_madak_f32) {
                o.lit = sh_fetch(s, g, w, w->pc + 4);
                len = 8;
            }
            if (op == GCN_GFX8_VOP2_v_madmk_f32) {
                /* d = s0 * K + v1 */
                o.s[2] = o.s[1];
            }
            if (op == GCN_GFX8_VOP2_v_mac_f32) {
                o.s[2] = o.dst + 256;
            }
            ok = sh_valu(s, w, &o);
        } else if ((w0 >> 26) == 0x38) {                       /* MUBUF */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_mubuf(s, g, w, w0, w1, false);
        } else if ((w0 >> 26) == 0x3a) {                       /* MTBUF */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_mubuf(s, g, w, w0, w1, true);
        } else if ((w0 >> 26) == 0x37) {                       /* FLAT */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_flat(s, g, w, w0, w1);
        } else if ((w0 >> 26) == 0x3c) {                       /* MIMG */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_mimg(s, g, w, w0, w1);
        } else if ((w0 >> 26) == 0x31) {                       /* EXP */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_exp(w, w0, w1);
        } else if ((w0 >> 26) == 0x35) {                       /* VINTRP */
            ok = sh_vintrp(w, (w0 >> 16) & 3, (w0 >> 18) & 0xff, w0 & 0xff, (w0 >> 10) & 0x3f, (w0 >> 8) & 3);
        } else if ((w0 >> 26) == 0x36) {                       /* DS */
            w1 = sh_fetch(s, g, w, w->pc + 4);
            len = 8;
            ok = sh_ds(s, g, w, w0, w1);
        } else {
            ok = false;
            w1 = sh_fetch(s, g, w, w->pc + 4);
        }
        if (!ok) {
            sh_report(s, w, "unknown instruction", w0, len == 8 ? w1 : sh_fetch(s, g, w, w->pc + 4));
            return;
        }
        w->pc += len;
    }
}

/* one workgroup: the waves run in turns, each to its next barrier */
static void sh_group(GWGcnState *s, struct gw_group *g)
{
    bool left = true;

    while (left) {
        int i;

        left = false;
        for (i = 0; i < g->nwaves; i++) {
            if (!g->w[i].done) {
                sh_run(s, g, &g->w[i]);
            }
        }
        for (i = 0; i < g->nwaves; i++) {
            left |= !g->w[i].done;
        }
    }
}

/*
 * DISPATCH_DIRECT: dims x, y, z groups from COMPUTE_START_*. The registers
 * the CP sets in each wave come from COMPUTE_PGM_RSRC2.
 * PARTIAL_TG_EN (the initiator's bit 1): the last group of a direction has
 * the threads of COMPUTE_NUM_THREAD_*'s upper half alone. The user SGPRs
 * (USER_SGPR), then the group IDs (TGID_X/Y/Z_EN) and TG_SIZE; VGPR 0-2
 * the thread IDs within the group (TIDIG_COMP_CNT).
 */
static void gw_gcn_dispatch(GWGcnState *s, int vmid, uint32_t dx, uint32_t dy, uint32_t dz, uint32_t init)
{
    uint32_t *r = s->regs;
    uint64_t pgm = ((uint64_t)r[mmCOMPUTE_PGM_LO] << 8) | ((uint64_t)(r[mmCOMPUTE_PGM_HI] & 0xff) << 40);
    uint32_t rsrc2 = r[mmCOMPUTE_PGM_RSRC2];
    uint32_t nuser = (rsrc2 >> 1) & 0x1f, tid = (rsrc2 >> 11) & 3;
    uint32_t tx = MAX(r[mmCOMPUTE_NUM_THREAD_X] & 0xffff, 1), ty = MAX(r[mmCOMPUTE_NUM_THREAD_X + 1] & 0xffff, 1);
    uint32_t tz = MAX(r[mmCOMPUTE_NUM_THREAD_X + 2] & 0xffff, 1), threads = tx * ty * tz;
    uint32_t sx = r[mmCOMPUTE_START_X], sy = r[mmCOMPUTE_START_X + 1], sz = r[mmCOMPUTE_START_X + 2];
    uint32_t px = tx, py = ty, pz = tz, gx, gy, gz, i;
    struct gw_group g;

    if (s->trace) {
        fprintf(stderr, "gw-gcn: dispatch %ux%ux%u groups of %ux%ux%u, code %" PRIx64
                ", rsrc1 %08x rsrc2 %08x, vmid %d\n", dx, dy, dz, tx, ty, tz, pgm, r[mmCOMPUTE_PGM_RSRC1],
                rsrc2, vmid);
    }
#ifndef GW_AVIVO_GCN
    if (s->trace) {
        uint64_t mc = 0;
        bool sys = false, ok = gw_gcn_vm_xlate(s, vmid, pgm, &mc, &sys);

        fprintf(stderr, "gw-gcn: code at %" PRIx64 " -> %s %" PRIx64 "%s, user data %08x %08x %08x %08x\n", pgm,
                ok ? "mc" : "fault", mc, sys ? " (system)" : "", r[mmCOMPUTE_USER_DATA_0],
                r[mmCOMPUTE_USER_DATA_0 + 1], r[mmCOMPUTE_USER_DATA_0 + 2], r[mmCOMPUTE_USER_DATA_0 + 3]);
    }
#endif
    if (init & 0x20) {                                  /* USE_THREAD_DIMENSIONS: threads, not groups */
        px = dx % tx ? dx % tx : tx;
        py = dy % ty ? dy % ty : ty;
        pz = dz % tz ? dz % tz : tz;
        dx = DIV_ROUND_UP(dx, tx);
        dy = DIV_ROUND_UP(dy, ty);
        dz = DIV_ROUND_UP(dz, tz);
    } else if (init & 2) {
        px = MAX(r[mmCOMPUTE_NUM_THREAD_X] >> 16, 1);
        py = MAX(r[mmCOMPUTE_NUM_THREAD_X + 1] >> 16, 1);
        pz = MAX(r[mmCOMPUTE_NUM_THREAD_X + 2] >> 16, 1);
    }
    if (threads > SH_WAVE * SH_MAX_WAVES || !pgm) {
        return;
    }
    memset(&g, 0, sizeof(g));
    g.vmid = vmid;
    g.nwaves = (threads + SH_WAVE - 1) / SH_WAVE;
    g.w = g_new0(struct gw_wave, g.nwaves);
    g.lds = g_malloc0(SH_LDS);
    gw_gcn_tlb_start();
    for (gz = sz; gz < sz + dz; gz++) {
        for (gy = sy; gy < sy + dy; gy++) {
            for (gx = sx; gx < sx + dx; gx++) {
                memset(g.lds, 0, SH_LDS);
                for (i = 0; i < (uint32_t)g.nwaves; i++) {
                    struct gw_wave *w = &g.w[i];
                    uint32_t n = 0, l;

                    memset(w, 0, sizeof(*w));
                    w->pc = pgm;
                    for (; n < nuser; n++) {
                        w->s[n] = r[mmCOMPUTE_USER_DATA_0 + n];
                    }
                    if (rsrc2 & (1u << 7)) {
                        w->s[n++] = gx;
                    }
                    if (rsrc2 & (1u << 8)) {
                        w->s[n++] = gy;
                    }
                    if (rsrc2 & (1u << 9)) {
                        w->s[n++] = gz;
                    }
                    if (rsrc2 & (1u << 10)) {
                        w->s[n++] = (i << 6) | (g.nwaves << 0);     /* wave in group, count */
                    }
                    for (l = 0; l < SH_WAVE; l++) {
                        uint32_t t = i * SH_WAVE + l;

                        if (t >= threads) {
                            continue;
                        }
                        if ((gx != sx + dx - 1 || t % tx < px) && (gy != sy + dy - 1 || (t / tx) % ty < py) &&
                            (gz != sz + dz - 1 || t / (tx * ty) < pz)) {
                            w->exec |= 1ull << l;
                        }
                        w->v[0][l] = t % tx;
                        if (tid >= 1) {
                            w->v[1][l] = (t / tx) % ty;
                        }
                        if (tid >= 2) {
                            w->v[2][l] = t / (tx * ty);
                        }
                    }
                }
                sh_group(s, &g);
            }
        }
    }
    gw_gcn_tlb_on = false;
    g_free(g.lds);
    g_free(g.w);
}
