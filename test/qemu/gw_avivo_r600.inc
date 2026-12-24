/*
 * GPUWIN QEMU model of the older Radeons - the 3D engine of the R600 family
 * (R600, R700, Evergreen, Northern Islands), included by gw_avivo_gcn.inc.
 *
 * Here is the family's own shader core, a VLIW machine: control flow with a
 * stack of pixel masks, ALU clauses of groups of five (Cayman: four)
 * operations that all read before any writes, vertex and texture fetch
 * clauses, and exports. The rasterizer, the colour and depth blocks and the
 * texture filter are the shared ones (gw_gcn_gfx.inc, gw_gcn_tex.inc); they
 * read Southern Islands' registers, so a draw translates this family's state
 * to those first (they are close relatives).
 *
 * Not modelled, reported with the "trace" property on: geometry and
 * tessellation shaders, stream-out, scratch, image stores, doubles.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */
#include "gw_avivo_r6isa.h"

#define R6REG(s, r)     ((s)->av->regs[(r) >> 2])
#define EG(s)           ((s)->av->gen >= 8)

struct r6_kc {
    uint32_t bank, mode, addr;
};

struct r6_wave {
    uint32_t r[128][4][SH_WAVE];
    uint32_t pv[4][SH_WAVE], ps[SH_WAVE];
    int32_t ar[4][SH_WAVE];
    uint32_t idx[2];                    /* CF_IDX0, 1 */
    uint32_t grad[2][4][SH_WAVE];       /* SET_GRADIENTS_H, V */
    uint32_t ofs[4][SH_WAVE];           /* SET_TEXTURE_OFFSETS */
    uint64_t act, valid, pred, dead;    /* dead: left a loop, or this turn of it */
    uint64_t stk[64];
    int sp, lp, vmid;
    struct { uint64_t mask, dead, brk; } loop[16];
    bool pix;
    struct gw_exp *x;
};

static struct r6_wave r6_w;
static struct gw_wave r6_tw;            /* the texture unit's view of the registers */

/* formats: Southern Islands' number, and whether the components are floats */
static const struct { uint8_t f, fl; } r6_fmt[64] = {
    [0x01] = { 1, 0 }, [0x02] = { 57, 0 }, [0x05] = { 2, 0 }, [0x06] = { 2, 1 }, [0x07] = { 3, 0 }, [0x08] = { 16, 0 },
    [0x0a] = { 17, 0 }, [0x0b] = { 19, 0 }, [0x0c] = { 18, 0 }, [0x0d] = { 4, 0 }, [0x0e] = { 4, 1 },
    [0x0f] = { 5, 0 }, [0x10] = { 5, 1 }, [0x11] = { 20, 0 }, [0x12] = { 20, 0 }, [0x13] = { 21, 0 },
    [0x15] = { 6, 0 }, [0x16] = { 6, 1 }, [0x17] = { 7, 0 }, [0x18] = { 7, 1 }, [0x19] = { 9, 0 }, [0x1a] = { 10, 0 },
    [0x1b] = { 8, 0 }, [0x1c] = { 22, 0 }, [0x1d] = { 11, 0 }, [0x1e] = { 11, 1 }, [0x1f] = { 12, 0 },
    [0x20] = { 12, 1 }, [0x22] = { 14, 0 }, [0x23] = { 14, 1 }, [0x2b] = { 34, 1 }, [0x2f] = { 13, 0 },
    [0x30] = { 13, 1 }, [0x31] = { 35, 0 }, [0x32] = { 36, 0 }, [0x33] = { 37, 0 }, [0x34] = { 38, 0 },
    [0x35] = { 39, 0 }, [0x36] = { 40, 1 }, [0x37] = { 41, 0 },
};

/* NUM_FORMAT (0 normalized, 1 integer, 2 scaled) and sign to Southern Islands' */
static uint32_t r6_nfmt(uint32_t fmt, uint32_t num, bool sign)
{
    return r6_fmt[fmt & 63].fl || (fmt & 63) == 0x2e ? 7 : num == 0 ? sign : num == 1 ? 4 + sign : 2 + sign;
}

/* ---- ALU ------------------------------------------------------------------------------ */

static uint32_t r6_const(GWGcnState *s, struct r6_wave *w, uint32_t bank, uint32_t at)
{
    uint32_t o = (w->pix ? 0 : 0x40) + (bank & 15) * 4;

    if (at >= R6REG(s, 0x28140 + o) << 8) {
        return 0;
    }
    return gw_gcn_rd32(s, w->vmid, ((uint64_t)R6REG(s, 0x28940 + o) << 8) + at);
}

static const uint32_t *r6_src(GWGcnState *s, struct r6_wave *w, const struct r6_kc *kc, const uint32_t *lit,
                              uint32_t im, uint32_t f, bool abs, uint32_t *tmp)
{
    uint32_t sel = f & 0x1ff, chan = (f >> 10) & 3, c = 0, neg = (f >> 12) & 1, l;
    bool rel = f & 0x200;
    const uint32_t *p = NULL;

    if (sel < 128) {
        p = w->r[sel][chan];
        if (rel) {
            for (l = 0; l < SH_WAVE; l++) {
                tmp[l] = w->r[(sel + (im < 4 ? w->ar[im][l] : 0)) & 127][chan][l];
            }
            p = tmp;
        }
    } else if (sel < 192 || (sel >= 256 && sel < 320 && EG(s))) {
        const struct r6_kc *k = &kc[(sel < 192 ? 0 : 2) + ((sel >> 5) & 1)];
        uint32_t at = (k->addr * 16 + (sel & 31)) * 16 + chan * 4;

        if (rel) {
            for (l = 0; l < SH_WAVE; l++) {
                tmp[l] = w->act >> l & 1 ? r6_const(s, w, k->bank, at + (im < 4 ? w->ar[im][l] : 0) * 16) : 0;
            }
            p = tmp;
        } else {
            c = r6_const(s, w, k->bank, at);
        }
    } else if (sel >= 256 && !EG(s)) {                  /* the constant file */
        for (l = 0; l < SH_WAVE && rel; l++) {
            tmp[l] = R6REG(s, 0x30000 + ((sel + (im < 4 ? w->ar[im][l] : 0) - (w->pix ? 256 : 0)) & 511) * 16 + chan * 4);
        }
        p = rel ? tmp : NULL;
        c = R6REG(s, 0x30000 + (sel - (w->pix ? 256 : 0)) * 16 + chan * 4);
    } else {
        switch (sel) {
        case 0xf8: c = 0; break;
        case 0xf9: c = 0x3f800000; break;
        case 0xfa: c = 1; break;
        case 0xfb: c = ~0u; break;
        case 0xfc: c = 0x3f000000; break;
        case 0xfd: c = lit[chan]; break;
        case 0xfe: p = w->pv[chan]; break;
        case 0xff: p = w->ps; break;
        default: break;                                 /* parameters: the INTERP instructions look themselves */
        }
    }
    if (!p) {
        c = abs ? c & 0x7fffffff : c;
        c ^= neg << 31;
        for (l = 0; l < SH_WAVE; l++) {
            tmp[l] = c;
        }
        return tmp;
    }
    if (abs || neg) {
        for (l = 0; l < SH_WAVE; l++) {
            tmp[l] = (abs ? p[l] & 0x7fffffff : p[l]) ^ neg << 31;
        }
        return tmp;
    }
    return p;
}

/* one slot of a group, decoded */
struct r6_in {
    uint32_t w0, w1, op, flags, chan, im;
    bool three, trans, write;
    const uint32_t *a, *b, *c;
    uint32_t t[3][SH_WAVE], o[SH_WAVE];
    uint64_t cc;                        /* what a comparison said */
};

static struct r6_in r6_slot[5];

static float r6_mul(float a, float b)
{
    return a == 0.0f || b == 0.0f ? 0.0f : a * b;       /* before IEEE: 0 times anything */
}

static float r6_max(float f)
{
    return isinf(f) ? copysignf(FLT_MAX, f) : f;
}

/* an operation of one slot; false: unknown */
static bool r6_op(GWGcnState *s, struct r6_wave *w, struct r6_in *q)
{
    const uint32_t *a = q->a, *b = q->b, *c = q->c;
    uint32_t *o = q->o;
    int l;

#define EACH for (l = 0; l < SH_WAVE; l++)
#define A sh_f(a[l])
#define B sh_f(b[l])
#define C sh_f(c[l])
#define IA (int32_t)a[l]
#define IB (int32_t)b[l]
#define OPF(n, e) case R6A_##n: EACH { o[l] = sh_u(e); } return true;
#define OPI(n, e) case R6A_##n: EACH { o[l] = (uint32_t)(e); } return true;
#define CMP(e) q->cc = 0; EACH { q->cc |= (uint64_t)((e) ? 1 : 0) << l; }
#define SETF(n, e) case R6A_##n: EACH { o[l] = (e) ? 0x3f800000 : 0; } return true;
#define SETI(n, e) case R6A_##n: EACH { o[l] = (e) ? ~0u : 0; } return true;
#define PRED(n, e) case R6A_PRED_##n: CMP(e) EACH { o[l] = q->cc >> l & 1 ? 0 : 0x3f800000; } return true;
#define KILL(n, e) case R6A_KILL##n: CMP(e) EACH { o[l] = q->cc >> l & 1 ? 0x3f800000 : 0; } return true;
    switch (q->op) {
    OPF(ADD, A + B)
    OPF(MUL, r6_mul(A, B))
    OPF(MUL_IEEE, A * B)
    case R6A_MAX:
    OPF(MAX_DX10, fmaxf(A, B))
    case R6A_MIN:
    OPF(MIN_DX10, fminf(A, B))
    SETF(SETE, A == B)
    SETF(SETGT, A > B)
    SETF(SETGE, A >= B)
    SETF(SETNE, A != B)
    SETI(SETE_DX10, A == B)
    SETI(SETGT_DX10, A > B)
    SETI(SETGE_DX10, A >= B)
    SETI(SETNE_DX10, A != B)
    OPF(FRACT, A - floorf(A))
    OPF(TRUNC, truncf(A))
    OPF(CEIL, ceilf(A))
    OPF(RNDNE, sh_rne(A))
    OPF(FLOOR, floorf(A))
    OPI(ASHR_INT, IA >> (b[l] & 31))
    OPI(LSHR_INT, a[l] >> (b[l] & 31))
    OPI(LSHL_INT, a[l] << (b[l] & 31))
    OPI(MOV, a[l])
    PRED(SETE, A == B)
    PRED(SETGT, A > B)
    PRED(SETGE, A >= B)
    PRED(SETNE, A != B)
    PRED(SETE_INT, a[l] == b[l])
    PRED(SETNE_INT, a[l] != b[l])
    PRED(SETGT_INT, IA > IB)
    PRED(SETGE_INT, IA >= IB)
    PRED(SETGT_UINT, a[l] > b[l])
    PRED(SETGE_UINT, a[l] >= b[l])
    KILL(E, A == B)
    KILL(GT, A > B)
    KILL(GE, A >= B)
    KILL(NE, A != B)
    KILL(E_INT, a[l] == b[l])
    KILL(NE_INT, a[l] != b[l])
    KILL(GT_INT, IA > IB)
    KILL(GE_INT, IA >= IB)
    KILL(GT_UINT, a[l] > b[l])
    KILL(GE_UINT, a[l] >= b[l])
    OPI(AND_INT, a[l] & b[l])
    OPI(OR_INT, a[l] | b[l])
    OPI(XOR_INT, a[l] ^ b[l])
    OPI(NOT_INT, ~a[l])
    OPI(ADD_INT, a[l] + b[l])
    OPI(SUB_INT, a[l] - b[l])
    OPI(MAX_INT, MAX(IA, IB))
    OPI(MIN_INT, MIN(IA, IB))
    OPI(MAX_UINT, MAX(a[l], b[l]))
    OPI(MIN_UINT, MIN(a[l], b[l]))
    SETI(SETE_INT, a[l] == b[l])
    SETI(SETNE_INT, a[l] != b[l])
    SETI(SETGT_INT, IA > IB)
    SETI(SETGE_INT, IA >= IB)
    SETI(SETGT_UINT, a[l] > b[l])
    SETI(SETGE_UINT, a[l] >= b[l])
    case R6A_FLT_TO_INT_TRUNC:
    OPI(FLT_TO_INT, isnan(A) ? 0 : A >= 2147483648.0f ? INT32_MAX : A < -2147483648.0f ? INT32_MIN : (int32_t)A)
    OPI(FLT_TO_INT_FLOOR, isnan(A) ? 0 : (int32_t)floorf(fmaxf(fminf(A, 2147483520.0f), -2147483648.0f)))
    OPI(FLT_TO_INT_RPI, isnan(A) ? 0 : (int32_t)floorf(fmaxf(fminf(A, 2147483520.0f), -2147483648.0f) + 0.5f))
    OPI(FLT_TO_UINT, isnan(A) || A <= 0 ? 0 : A >= 4294967296.0f ? ~0u : (uint32_t)A)
    OPF(INT_TO_FLT, (float)IA)
    OPF(UINT_TO_FLT, (float)a[l])
    OPI(BFREV_INT, revbit32(a[l]))
    OPI(ADDC_UINT, a[l] + b[l] < a[l])
    OPI(SUBB_UINT, a[l] < b[l])
    case R6A_MULLO_UINT:
    OPI(MULLO_INT, a[l] * b[l])
    OPI(MULHI_INT, ((int64_t)IA * IB) >> 32)
    OPI(MULHI_UINT, ((uint64_t)a[l] * b[l]) >> 32)
    OPI(MUL_UINT24, (a[l] & 0xffffff) * (b[l] & 0xffffff))
    OPI(MULHI_UINT24, ((uint64_t)(a[l] & 0xffffff) * (b[l] & 0xffffff)) >> 32)
    OPI(MUL_INT24, ((int32_t)(a[l] << 8) >> 8) * ((int32_t)(b[l] << 8) >> 8))
    OPI(RECIP_UINT, a[l] ? (uint32_t)MIN(0x100000000ull / a[l], 0xffffffffull) : ~0u)
    OPI(RECIP_INT, a[l] ? (int32_t)(0x100000000ll / IA) : ~0u)
    OPF(EXP_IEEE, exp2f(A))
    OPF(LOG_IEEE, log2f(A))
    OPF(LOG_CLAMPED, r6_max(log2f(A)))
    OPF(RECIP_IEEE, 1.0f / A)
    case R6A_RECIP_FF:
    OPF(RECIP_CLAMPED, r6_max(1.0f / A))
    OPF(RECIPSQRT_IEEE, 1.0f / sqrtf(A))
    case R6A_RECIPSQRT_FF:
    OPF(RECIPSQRT_CLAMPED, r6_max(1.0f / sqrtf(A)))
    OPF(SQRT_IEEE, sqrtf(A))
    /* R600 takes radians, the later ones turns */
    OPF(SIN, sinf(A * (s->av->gen == 6 ? 1.0f : 6.28318530718f)))
    OPF(COS, cosf(A * (s->av->gen == 6 ? 1.0f : 6.28318530718f)))
    OPI(BFM_INT, ((1u << (a[l] & 31)) - 1) << (b[l] & 31))
    OPI(FLT32_TO_FLT16, sh_f2h(A))
    OPF(FLT16_TO_FLT32, sh_h2f(a[l] & 0xffff))
    OPF(UBYTE0_FLT, (float)(a[l] & 0xff))
    OPF(UBYTE1_FLT, (float)((a[l] >> 8) & 0xff))
    OPF(UBYTE2_FLT, (float)((a[l] >> 16) & 0xff))
    OPF(UBYTE3_FLT, (float)(a[l] >> 24))
    OPI(BCNT_INT, ctpop32(a[l]))
    OPI(FFBH_UINT, a[l] ? clz32(a[l]) : ~0u)
    OPI(FFBL_INT, a[l] ? ctz32(a[l]) : ~0u)
    OPI(FFBH_INT, a[l] == 0 || a[l] == ~0u ? ~0u : clz32(IA < 0 ? ~a[l] : a[l]))
    case R6A_BFE_UINT:
        EACH {
            uint32_t n = c[l] & 31, at = b[l] & 31;

            o[l] = n ? (a[l] >> at) & ((1u << n) - 1) : 0;
        }
        return true;
    case R6A_BFE_INT:
        EACH {
            uint32_t n = c[l] & 31, at = b[l] & 31;

            o[l] = !n ? 0 : at + n < 32 ? (uint32_t)((int32_t)(a[l] << (32 - at - n)) >> (32 - n)) : (uint32_t)(IA >> at);
        }
        return true;
    OPI(BFI_INT, (a[l] & b[l]) | (~a[l] & c[l]))
    OPF(FMA, fmaf(A, B, C))
    OPI(MULADD_UINT24, (a[l] & 0xffffff) * (b[l] & 0xffffff) + c[l])
    OPI(MULADD_INT24, ((int32_t)(a[l] << 8) >> 8) * ((int32_t)(b[l] << 8) >> 8) + (int32_t)c[l])
    OPI(BIT_ALIGN_INT, (((uint64_t)a[l] << 32) | b[l]) >> (c[l] & 31))
    OPI(BYTE_ALIGN_INT, (((uint64_t)a[l] << 32) | b[l]) >> ((c[l] & 3) * 8))
    OPF(MULADD, r6_mul(A, B) + C)
    OPF(MULADD_M2, (r6_mul(A, B) + C) * 2.0f)
    OPF(MULADD_M4, (r6_mul(A, B) + C) * 4.0f)
    OPF(MULADD_D2, (r6_mul(A, B) + C) * 0.5f)
    OPF(MULADD_IEEE, A * B + C)
    OPF(MULADD_IEEE_M2, (A * B + C) * 2.0f)
    OPF(MULADD_IEEE_M4, (A * B + C) * 4.0f)
    OPF(MULADD_IEEE_D2, (A * B + C) * 0.5f)
    OPI(CNDE, A == 0.0f ? b[l] : c[l])
    OPI(CNDGT, A > 0.0f ? b[l] : c[l])
    OPI(CNDGE, A >= 0.0f ? b[l] : c[l])
    OPI(CNDE_INT, a[l] == 0 ? b[l] : c[l])
    OPI(CNDGT_INT, IA > 0 ? b[l] : c[l])
    OPI(CNDGE_INT, IA >= 0 ? b[l] : c[l])
    OPF(MUL_LIT, B == -FLT_MAX || isnan(B) || C <= 0.0f || isnan(C) ? -FLT_MAX : A * B)
    case R6A_INTERP_LOAD_P0: case R6A_INTERP_LOAD_P10: case R6A_INTERP_LOAD_P20: {
        uint32_t v = sh_u(w->x->attr[q->w0 & 31][(q->w0 >> 10) & 3][q->op - R6A_INTERP_LOAD_P0]);

        EACH { o[l] = v; }
        return true;
    }
    /* the address registers: written after the group, like the rest */
    case R6A_MOVA_INT: case R6A_MOVA_GPR_INT:
        EACH { o[l] = a[l]; }
        return true;
    case R6A_MOVA_FLOOR:
        EACH { o[l] = (uint32_t)(int32_t)floorf(A); }
        return true;
    case R6A_MOVA:
        EACH { o[l] = (uint32_t)(int32_t)floorf(A + 0.5f); }
        return true;
    case R6A_ALU_NOP: case R6A_GROUP_BARRIER: case R6A_GROUP_SEQ_BEGIN: case R6A_GROUP_SEQ_END: case R6A_SET_MODE:
    case R6A_SET_CF_IDX0: case R6A_SET_CF_IDX1:
        q->write = false;
        return true;
    }
    return false;
}

/* the operations that a group's four vector slots do together */
static bool r6_op4(struct r6_wave *w, struct r6_in *v[4])
{
    uint32_t op = v[0] ? v[0]->op : v[1] ? v[1]->op : v[2] ? v[2]->op : v[3] ? v[3]->op : 0;
    float r[4][SH_WAVE];
    int l, k;

    switch (op) {
    case R6A_DOT4: case R6A_DOT4_IEEE: case R6A_MAX4:
        if (!v[0] || !v[1] || !v[2] || !v[3]) {
            return false;
        }
        EACH {
            float t = op == R6A_MAX4 ? sh_f(v[0]->a[l]) : 0.0f;

            for (k = 0; k < 4; k++) {
                float a = sh_f(v[k]->a[l]), b = sh_f(v[k]->b[l]);

                t = op == R6A_MAX4 ? fmaxf(t, a) : t + (op == R6A_DOT4 ? r6_mul(a, b) : a * b);
            }
            r[0][l] = t;
        }
        for (k = 0; k < 4; k++) {
            memcpy(v[k]->o, r[0], sizeof(r[0]));
        }
        return true;
    case R6A_CUBE:                                      /* sources: zz, xy with yx, zz: x is src0 of z */
        if (!v[0] || !v[1] || !v[2] || !v[3]) {
            return false;
        }
        EACH {
            float x = sh_f(v[2]->a[l]), y = sh_f(v[0]->b[l]), z = sh_f(v[0]->a[l]), id, sc, tc, ma;
            float ax = fabsf(x), ay = fabsf(y), az = fabsf(z);

            if (az >= ax && az >= ay) {
                id = z < 0 ? 5 : 4; sc = z < 0 ? -x : x; tc = -y; ma = 2 * z;
            } else if (ay >= ax) {
                id = y < 0 ? 3 : 2; sc = x; tc = y < 0 ? -z : z; ma = 2 * y;
            } else {
                id = x < 0 ? 1 : 0; sc = x < 0 ? z : -z; tc = -y; ma = 2 * x;
            }
            r[0][l] = tc;
            r[1][l] = sc;
            r[2][l] = ma;
            r[3][l] = id;
        }
        for (k = 0; k < 4; k++) {
            memcpy(v[k]->o, r[k], sizeof(r[k]));
        }
        return true;
    case R6A_INTERP_XY: case R6A_INTERP_ZW: case R6A_INTERP_X: case R6A_INTERP_Z:
        for (k = 0; k < 4; k++) {                       /* J in the even slot of a pair, I in the odd one */
            const struct r6_in *e = v[k & 2], *d = v[(k & 2) + 1];
            const float *q;

            if (!v[k] || !e || !d) {
                continue;
            }
            q = w->x->attr[(v[k]->w0 >> 13) & 31][k];
            if (q[1] == 0.0f && q[2] == 0.0f) {         /* bits: an integer goes through */
                EACH { memcpy(&r[k][l], &q[0], 4); }
            } else {
                EACH { r[k][l] = q[0] + sh_f(d->a[l]) * q[1] + sh_f(e->a[l]) * q[2]; }
            }
        }
        for (k = 0; k < 4; k++) {
            if (v[k]) {
                memcpy(v[k]->o, r[k], sizeof(r[k]));
            }
        }
        return true;
    }
    return false;
}

static void r6_alu(GWGcnState *s, struct r6_wave *w, uint64_t pc, uint32_t count, const struct r6_kc *kc)
{
    static uint32_t code[264];
    bool cm = s->av->gen == 9;
    int hw = s->av->gen - 6;
    uint32_t i, k, n, l;

    count = MIN(count, 128);
    for (i = 0; i < count * 8; i += k) {                /* within pages */
        k = MIN(count * 8 - i, 0x1000 - (uint32_t)((pc + i) & 0xfff));
        gw_gcn_vm_rw(s, w->vmid, pc + i, (uint8_t *)code + i, k, false);
    }
    memset(code + count * 2, 0, 16);
    for (i = 0; i < count; ) {
        struct r6_in *v[4] = { NULL, NULL, NULL, NULL }, *t = NULL;
        uint32_t lits = 0;
        const uint32_t *lit;
        uint64_t exec = w->act;
        bool four = false;

        for (n = 0; n < 5 && i < count; ) {             /* the group */
            struct r6_in *q = &r6_slot[n++];
            const struct r6_alu_op *o;

            q->w0 = le32_to_cpu(code[i * 2]);
            q->w1 = le32_to_cpu(code[i * 2 + 1]);
            i++;
            q->three = (q->w1 >> 15) & 7;
            o = q->three ? &r6_alu_op3[EG(s)][(q->w1 >> 13) & 31] :
                           &r6_alu_op2[EG(s)][(q->w1 >> (s->av->gen == 6 ? 8 : 7)) & 0xff];
            q->op = o->op;
            q->flags = o->flags;
            q->chan = (q->w1 >> 29) & 3;
            q->im = (q->w0 >> 26) & 7;
            q->write = q->three || (q->w1 & 0x10);
            k = (o->flags >> (hw * 2)) & 3;
            q->trans = !cm && (k == 2 || (k != 1 && v[q->chan]));
            if (q->trans) {
                t = q;
            } else {
                v[q->chan] = q;
            }
            for (k = 0; k < (q->three ? 3 : 2); k++) {
                uint32_t f = k == 2 ? q->w1 : q->w0 >> (k * 13);

                if ((f & 0x1ff) == 0xfd) {
                    lits = MAX(lits, ((f >> 10) & 3) + 1);
                }
            }
            if (q->w0 >> 31) {
                break;
            }
        }
        lit = &code[i * 2];
        i += (lits + 1) / 2;
        for (k = 0; k < n; k++) {
            struct r6_in *q = &r6_slot[k];
            bool a0 = !q->three && (q->w1 & 1), a1 = !q->three && (q->w1 & 2);

            q->a = r6_src(s, w, kc, lit, q->im, q->w0 & 0x1fff, a0, q->t[0]);
            q->b = r6_src(s, w, kc, lit, q->im, (q->w0 >> 13) & 0x1fff, a1, q->t[1]);
            q->c = q->three ? r6_src(s, w, kc, lit, q->im, q->w1 & 0x1fff, false, q->t[2]) : q->b;
        }
        four = r6_op4(w, v);
        for (k = n; k-- > 0; ) {                        /* from w to x: DOT takes the next channel's result */
            struct r6_in *q = &r6_slot[k];

            if (!q->trans && q->chan < 3 && v[q->chan + 1] && (q->op == R6A_DOT || q->op == R6A_DOT_IEEE)) {
                for (l = 0; l < SH_WAVE; l++) {
                    float x = sh_f(q->a[l]), y = sh_f(q->b[l]);

                    q->o[l] = sh_u((q->op == R6A_DOT ? r6_mul(x, y) : x * y) + sh_f(v[q->chan + 1]->o[l]));
                }
            } else if (!(four && !q->trans) && !r6_op(s, w, q)) {
                gfx_warn(s, q->three ? "ALU operation (3)" : "ALU operation", q->three ? (q->w1 >> 13) & 31 :
                         (q->w1 >> (s->av->gen == 6 ? 8 : 7)) & 0xff);
                memset(q->o, 0, sizeof(q->o));
            }
        }
        for (k = 0; k < n; k++) {
            struct r6_in *q = &r6_slot[k];
            uint32_t om = q->three ? 0 : (q->w1 >> (s->av->gen == 6 ? 6 : 5)) & 3;

            if (s->trace_sh) {
                fprintf(stderr, "gw-r6:   %c op %u: %08x %08x = %08x\n", q->trans ? 't' : "xyzw"[q->chan], q->op,
                        q->a[ctz64(exec) & 63], q->b[ctz64(exec) & 63], q->o[ctz64(exec) & 63]);
            }
            if (!(q->flags & 0x100) && (om || q->w1 >> 31)) {
                static const float mul[4] = { 1.0f, 2.0f, 4.0f, 0.5f };

                for (l = 0; l < SH_WAVE; l++) {
                    float f = sh_f(q->o[l]) * mul[om];

                    q->o[l] = sh_u(q->w1 >> 31 ? (f > 0.0f ? MIN(f, 1.0f) : 0.0f) : f);
                }
            }
        }
        for (k = 0; k < n; k++) {                       /* everything is read: write */
            struct r6_in *q = &r6_slot[k];
            uint32_t ps = (q->w0 >> 29) & 3, gpr = (q->w1 >> 21) & 0x7f;
            uint64_t m = ps == 2 ? exec & ~w->pred : ps == 3 ? exec & w->pred : exec;

            if (q == t) {
                memcpy(w->ps, q->o, sizeof(w->ps));
            } else {
                memcpy(w->pv[q->chan], q->o, sizeof(q->o));
            }
            if (q->op == R6A_MOVA_INT || q->op == R6A_MOVA || q->op == R6A_MOVA_FLOOR || q->op == R6A_MOVA_GPR_INT) {
                if (cm && gpr >= 2) {
                    w->idx[gpr & 1] = q->o[ctz64(m) & 63];
                } else {
                    memcpy(w->ar[cm ? 0 : q->chan], q->o, sizeof(q->o));
                }
                continue;
            }
            if (q->op == R6A_SET_CF_IDX0 || q->op == R6A_SET_CF_IDX1) {
                w->idx[q->op - R6A_SET_CF_IDX0] = w->ar[0][ctz64(m) & 63];
                continue;
            }
            if (q->op >= R6A_KILLE && q->op <= R6A_KILLNE) {
                w->valid &= ~(m & q->cc);
            } else if (q->op == R6A_KILLGT_UINT || q->op == R6A_KILLGE_UINT || (q->op >= R6A_KILLE_INT && q->op <= R6A_KILLNE_INT)) {
                w->valid &= ~(m & q->cc);
            } else if (!q->three && (q->w1 & 0xc)) {
                if (q->w1 & 8) {
                    w->pred = (w->pred & ~m) | (m & q->cc);
                }
                if (q->w1 & 4) {
                    w->act &= ~(m & ~q->cc);
                }
            }
            if (!q->write) {
                continue;
            }
            if (q->w1 & (1u << 28)) {
                for (l = 0; l < SH_WAVE; l++) {
                    if (m >> l & 1) {
                        w->r[(gpr + (q->im < 4 ? w->ar[q->im][l] : 0)) & 127][q->chan][l] = q->o[l];
                    }
                }
            } else if (m == ~0ull) {
                memcpy(w->r[gpr][q->chan], q->o, sizeof(q->o));
            } else {
                uint32_t *d = w->r[gpr][q->chan];

                for (l = 0; l < SH_WAVE; l++) {
                    d[l] = m >> l & 1 ? q->o[l] : d[l];
                }
            }
        }
    }
}

/* ---- fetches ---------------------------------------------------------------------------- */

static const uint32_t *r6_resource(GWGcnState *s, struct r6_wave *w, uint32_t id, bool fs)
{
    if (EG(s)) {
        return &R6REG(s, 0x30000 + ((id + (fs ? 992 : w->pix ? 0 : 176)) & 1023) * 32);
    }
    return &R6REG(s, 0x38000 + ((id + (fs ? 320 : w->pix ? 0 : 160)) & 511) * 28);
}

/* a value through a destination selection: 4 zero, 5 one, 7 leave it */
static void r6_put(struct r6_wave *w, uint32_t w1, const uint32_t c[4], bool isint, int l)
{
    uint32_t gpr = w1 & 0x7f, k;

    if (w1 & 0x80) {
        gpr = (gpr + w->ar[0][l]) & 127;
    }
    for (k = 0; k < 4; k++) {
        uint32_t sel = (w1 >> (9 + k * 3)) & 7;

        if (sel != 7) {
            w->r[gpr][k][l] = sel < 4 ? c[sel] : sel == 5 ? (isint ? 1 : 0x3f800000) : 0;
        }
    }
}

static void r6_vtx(GWGcnState *s, struct r6_wave *w, const uint32_t *c, bool fs)
{
    uint32_t bim = EG(s) ? (c[2] >> 21) & 3 : 0;
    const uint32_t *d = r6_resource(s, w, ((c[0] >> 8) & 0xff) + (bim ? w->idx[bim - 1] : 0), fs);
    uint32_t src = (c[0] >> 16) & 0x7f, sel = (c[0] >> 24) & 3, type = (c[0] >> 5) & 3, stride = (d[2] >> 8) & 0x7ff;
    uint32_t fmt, nf, bits[4], shift[4], total, bytes, k, inst = c[0] & 0x1f;
    uint64_t base = d[0] | ((uint64_t)(d[2] & 0xff) << 32);
    uint32_t size = d[1] + 1, off = c[2] & 0xffff, add;
    int n, l;

    if (inst == 0xe && EG(s)) {                         /* GET_BUFFER_RESINFO */
        uint32_t v[4] = { d[4], d[4], d[4], d[4] };

        for (l = 0; l < SH_WAVE; l++) {
            if (w->act >> l & 1) {
                r6_put(w, c[1], v, true, l);
            }
        }
        return;
    }
    if (inst > 1) {
        gfx_warn(s, "memory fetch", inst);
        return;
    }
    if (c[1] & (1u << 21)) {                            /* USE_CONST_FIELDS */
        fmt = (d[2] >> 20) & 0x3f;
        nf = r6_nfmt(fmt, (d[2] >> 26) & 3, (d[2] >> 28) & 1);
    } else {
        fmt = (c[1] >> 22) & 0x3f;
        nf = r6_nfmt(fmt, (c[1] >> 28) & 3, (c[1] >> 30) & 1);
    }
    if (fmt >= 0x2c && fmt <= 0x2e) {                   /* 8_8_8, 16_16_16 */
        n = 3;
        for (k = 0; k < 3; k++) {
            bits[k] = fmt == 0x2c ? 8 : 16;
            shift[k] = k * bits[k];
        }
    } else {
        n = sh_fmt_layout(r6_fmt[fmt].f, bits, shift);
    }
    if (!n) {
        gfx_warn(s, "vertex format", fmt);
        return;
    }
    total = shift[n - 1] + bits[n - 1];
    bytes = total / 8;
    add = type == 0 ? R6REG(s, 0x3cff0) : type == 1 ? R6REG(s, 0x3cff4) : 0;
    for (l = 0; l < SH_WAVE; l++) {
        uint32_t raw[4] = { 0 }, v[4] = { 0, 0, 0, nf == 4 || nf == 5 ? 1 : 0x3f800000 };
        uint64_t at;

        if (!(w->act >> l & 1)) {
            continue;
        }
        at = (uint64_t)(uint32_t)(w->r[src][sel][l] + add) * (c[2] & (1u << 18) ? 1 : stride) + off;
        if (at + bytes <= size) {
            gw_gcn_vm_rw(s, w->vmid, base + at, raw, bytes, false);
            for (k = 0; k < (uint32_t)n; k++) {
                v[k] = sh_unpack(le32_to_cpu(raw[shift[k] / 32]) >> (shift[k] % 32), bits[k], nf);
            }
        }
        r6_put(w, c[1], v, nf == 4 || nf == 5, l);
    }
}

/* the texture's registers to the texture unit's form; the levels as the
 * driver's surface rules lay them out (tiles are kept in rows, like
 * everywhere in the model) */
static bool r6_image(GWGcnState *s, const uint32_t *d, struct sh_img *t)
{
    uint32_t fmt, mode, k, l, sa, ha, arr, group, pipes, banks, bw = 1, bh = 1, asp = 1;
    uint32_t cfg = R6REG(s, EG(s) ? 0x98f8 : 0x98f0);
    uint64_t at, mip = (uint64_t)d[3] << 8;
    int kind;

    memset(t, 0, sizeof(*t));
    t->type = 8 + (d[0] & 7);
    t->base = (uint64_t)d[2] << 8;
    if (EG(s)) {
        t->pitch = (((d[0] >> 6) & 0xfff) + 1) * 8;
        t->width = (d[0] >> 18) + 1;
        t->height = (d[1] & 0x3fff) + 1;
        t->depth = ((d[1] >> 14) & 0x1fff) + 1;
        mode = d[1] >> 28;
        fmt = d[7] & 0x3f;
        group = 256u << ((cfg >> 4) & 7);
        pipes = 1u << (cfg & 7);
        banks = 2u << ((d[7] >> 16) & 3);
        asp = 1u << ((d[7] >> 6) & 3);
        bw = 1u << ((d[7] >> 8) & 3);
        bh = 1u << ((d[7] >> 10) & 3);
        if (d[7] >> 30 != 2) {
            return false;
        }
    } else {
        t->pitch = (((d[0] >> 8) & 0x7ff) + 1) * 8;
        t->width = (d[0] >> 19) + 1;
        t->height = (d[1] & 0x1fff) + 1;
        t->depth = ((d[1] >> 13) & 0x1fff) + 1;
        mode = (d[0] >> 3) & 15;
        fmt = d[1] >> 26;
        group = 256u << ((cfg >> 6) & 3);
        pipes = 1u << ((cfg >> 1) & 7);
        banks = 4u << ((cfg >> 4) & 3);
        if (d[6] >> 30 != 2) {
            return false;
        }
    }
    t->dfmt = r6_fmt[fmt].f;
    t->nfmt = d[4] & (1u << 11) ? 9 : r6_nfmt(fmt, (d[4] >> 8) & 3, (d[4] & 3) == 1);
    for (k = 0; k < 4; k++) {
        uint32_t sel = (d[4] >> (16 + k * 3)) & 7;

        t->swz[k] = sel < 4 ? sel + 4 : sel == 5;
    }
    t->first = d[4] >> 28;
    t->last = d[5] & 15;
    t->layer0 = t->type == IMG_3D ? 0 : (d[5] >> 4) & 0x1fff;
    if (t->type >= IMG_2D_MSAA) {
        t->first = t->last = 0;
    }
    t->bpp = sh_img_bpp(t->dfmt);
    t->blk = t->dfmt >= 35 && t->dfmt <= 41 ? 4 : 1;
    t->isint = t->nfmt == 4 || t->nfmt == 5;
    t->n = sh_fmt_layout(t->dfmt, t->bits, t->shift);
    if (!t->bpp) {
        gfx_warn(s, "texture format", fmt);
        return false;
    }
    kind = mode < 2 ? 0 : mode < 4 ? 1 : 2;
    arr = t->type == IMG_3D ? 1 : t->type == IMG_CUBE ? t->depth * 6 : t->type >= IMG_1D_ARRAY ? t->depth : 1;
    for (l = 0, at = t->base; l <= t->last; l++) {
        struct sh_level *v = &t->lv[l];
        uint32_t nx, ny;

        v->w = MAX(t->width >> l, 1u);
        v->h = MAX(t->height >> l, 1u);
        v->d = t->type == IMG_3D ? MAX(t->depth >> l, 1u) : arr;
        nx = DIV_ROUND_UP(l ? pow2ceil(v->w) : v->w, t->blk);
        ny = DIV_ROUND_UP(l ? pow2ceil(v->h) : v->h, t->blk);
        if (l == 1) {
            at = mip;
        }
        if (kind == 2) {
            sa = EG(s) ? 8 * bw * pipes * asp : MAX(8 * banks, group * banks / (8 * t->bpp));
            ha = EG(s) ? 8 * bh * banks / asp : 8 * pipes;
            if (l && (nx < sa || ny < ha)) {
                kind = 1;
            }
        }
        if (kind < 2) {
            sa = kind ? MAX(8u, group / (8 * t->bpp)) : MAX(64u, group / t->bpp);
            ha = kind ? 8 : 1;
        }
        v->pitch = l ? ROUND_UP(nx, sa) : t->pitch / t->blk;
        v->lines = ROUND_UP(ny, ha);
        v->base = at;
        at += (uint64_t)v->pitch * v->lines * t->bpp * (t->type == IMG_3D ? (l ? pow2ceil(v->d) : v->d) : arr);
    }
    t->first = MIN(t->first, t->last);
    return true;
}

static void r6_sampler(GWGcnState *s, struct r6_wave *w, uint32_t id, const struct sh_img *t, struct sh_samp *p)
{
    const uint32_t *d = &R6REG(s, 0x3c000 + ((id & 31) + (w->pix ? 0 : 18)) * 12);
    uint32_t i;

    memset(p, 0, sizeof(*p));
    for (i = 0; i < 3; i++) {
        p->clamp[i] = (d[0] >> (i * 3)) & 7;
    }
    if (EG(s)) {
        p->mag = (d[0] >> 9) & 1;
        p->min = (d[0] >> 11) & 1;
        p->zf = (d[0] >> 13) & 3;
        p->mip = (d[0] >> 15) & 3;
        p->btype = (d[0] >> 20) & 3;
        p->cmp = (d[0] >> 22) & 7;
        p->lo = (d[1] & 0xfff) / 256.0f;
        p->hi = ((d[1] >> 12) & 0xfff) / 256.0f;
        p->bias = (float)((int32_t)(d[2] << 18) >> 18) / 256.0f;
    } else {
        p->mag = (d[0] >> 9) & 1;
        p->min = (d[0] >> 12) & 1;
        p->zf = (d[0] >> 15) & 3;
        p->mip = (d[0] >> 17) & 3;
        p->btype = (d[0] >> 22) & 3;
        p->cmp = (d[0] >> 26) & 7;
        p->lo = (d[1] & 0x3ff) / 64.0f;
        p->hi = ((d[1] >> 10) & 0x3ff) / 64.0f;
        p->bias = (float)((int32_t)d[1] >> 20) / 64.0f;
    }
    if (p->btype == 3) {
        memcpy(p->border, EG(s) ? s->r6_border[!w->pix][id & 31] :
               &R6REG(s, (w->pix ? 0xa400 : 0xa600) + (id & 31) * 16), sizeof(p->border));
    } else if (p->btype) {
        for (i = p->btype == 1 ? 3 : 0; i < 4; i++) {
            p->border[i] = t->isint ? 1 : 0x3f800000u;
        }
    }
}

static void r6_tex(GWGcnState *s, struct r6_wave *w, const uint32_t *c)
{
    static struct sh_img t;
    static struct sh_samp p;
    uint32_t op = c[0] & 0x1f, src = (c[0] >> 16) & 0x7f, k, n = 0, v[4], mode = (c[0] >> 5) & 3;
    uint32_t rim = EG(s) ? (c[0] >> 25) & 3 : 0, sim = EG(s) ? (c[0] >> 27) & 3 : 0, a0 = 0, mop, spat, dmask = 15;
    static uint32_t in[4][SH_WAVE];
    struct gw_wave *tw = &r6_tw;
    struct gw_group g = { .w = tw, .nwaves = 1, .vmid = w->vmid };
    bool layered, cmp;
    int l, off[3];

    for (k = 0; k < 4; k++) {                           /* the coordinates through their selection */
        uint32_t sel = (c[2] >> (20 + k * 3)) & 7;

        for (l = 0; l < SH_WAVE; l++) {
            in[k][l] = sel < 4 ? w->r[src][sel][l] : sel == 5 ? 0x3f800000 : 0;
        }
    }
    switch (op) {
    case 7: case 8:                                     /* GET_GRADIENTS_H, V */
        for (l = 0; l < SH_WAVE; l++) {
            for (k = 0; k < 4; k++) {
                v[k] = sh_u(sh_f(in[k][(l & ~3) + (op == 7 ? 1 : 2)]) - sh_f(in[k][l & ~3]));
            }
            if (w->act >> l & 1) {
                r6_put(w, c[1], v, false, l);
            }
        }
        return;
    case 9:
        if (EG(s)) {                                    /* SET_TEXTURE_OFFSETS */
            memcpy(w->ofs, in, sizeof(in));
            return;
        }
        break;
    case 0xa:                                           /* KEEP_GRADIENTS */
        return;
    case 0xb: case 0xc:                                 /* SET_GRADIENTS_H, V */
        memcpy(w->grad[op - 0xb], in, sizeof(in));
        return;
    }
    if (!r6_image(s, r6_resource(s, w, ((c[0] >> 8) & 0xff) + (rim ? w->idx[rim - 1] : 0), false), &t)) {
        memset(&t, 0, sizeof(t));                       /* none: zeros */
    }
    if (s->trace_tex) {
        const uint32_t *d = r6_resource(s, w, (c[0] >> 8) & 0xff, false);

        fprintf(stderr, "gw-r6: texture op %x (%08x %08x %08x) at %" PRIx64 ": type %u format %u/%u, %ux%ux%u pitch %u "
                "levels %u-%u; words %08x %08x %08x %08x %08x %08x %08x %08x, coordinates %08x %08x %08x %08x\n", op, c[0], c[1],
                c[2], t.base, t.type, t.dfmt, t.nfmt, t.width, t.height, t.depth, t.pitch, t.first, t.last, d[0], d[1],
                d[2], d[3], d[4], d[5], d[6], d[7], in[0][ctz64(w->act) & 63], in[1][ctz64(w->act) & 63],
                in[2][ctz64(w->act) & 63], in[3][ctz64(w->act) & 63]);
    }
    r6_sampler(s, w, ((c[2] >> 15) & 0x1f) + (sim ? w->idx[sim - 1] : 0), &t, &p);
    p.unnorm = !(c[1] & (1u << 28));
    layered = t.type == IMG_CUBE || t.type == IMG_1D_ARRAY || t.type == IMG_2D_ARRAY || t.type == IMG_2D_MSAA_ARRAY;
    spat = t.type == IMG_1D || t.type == IMG_1D_ARRAY ? 1 : t.type == IMG_3D ? 3 : 2;
    for (k = 0; k < 3; k++) {                           /* halves of texels, five bits */
        off[k] = (int32_t)(c[2] << (27 - k * 5)) >> 28;
    }
#define ADDR(val) do { for (l = 0; l < SH_WAVE; l++) { tw->v[n & 15][l] = (val); } n++; } while (0)
    if (op == 3 || op == 4) {                           /* LD, GET_TEXTURE_RESINFO: whole numbers */
        if (op == 3) {
            for (k = 0; k < spat; k++) {
                ADDR(in[k][l] + off[k]);
            }
            if (layered) {
                ADDR(in[2][l]);
            }
            ADDR(in[3][l]);
            mop = GCN_GFX8_MIMG_image_load_mip;
        } else {
            ADDR(in[0][l]);
            mop = GCN_GFX8_MIMG_image_get_resinfo;
        }
    } else if (op == 6) {
        for (k = 0; k < spat; k++) {
            ADDR(in[k][l]);
        }
        mop = 0x60;
    } else if (op >= 0x10) {
        uint32_t kind;
        bool gather = EG(s) && (op & 0x15) == 0x15;

        cmp = op & 8;
        if (gather) {
            kind = 7;
        } else {
            switch (op & 7) {
            case 1: kind = 4; break;                    /* L */
            case 2: kind = 5; break;                    /* LB */
            case 3: kind = 7; break;                    /* LZ */
            case 4: case 6: kind = 2; break;            /* G, G_LB */
            case 5: case 7: kind = 4 + 3 * ((op & 7) == 7); break;
            default: kind = 0; break;
            }
        }
        mop = (gather ? 0x40 : 0x20) + kind + (cmp ? 8 : 0);
        if (off[0] || off[1] || off[2] || (gather && (op & 2))) {
            mop += 0x10;
            if (gather && (op & 2)) {                   /* offsets from registers */
                ADDR((w->ofs[0][l] & 0x3f) | (w->ofs[1][l] & 0x3f) << 8);
            } else {
                ADDR((off[0] & 0x3f) | (off[1] & 0x3f) << 8 | (off[2] & 0x3f) << 16);
            }
        }
        if (kind == 5) {
            ADDR(in[3][l]);
        }
        if (cmp) {                                      /* the reference makes room for a level in w */
            k = (kind == 4 || kind == 5) ? 2 : 3;
            ADDR(in[k][l]);
        }
        if (kind == 2) {
            for (k = 0; k < spat; k++) {
                ADDR(w->grad[0][k][l]);
            }
            for (k = 0; k < spat; k++) {
                ADDR(w->grad[1][k][l]);
            }
        }
        for (k = 0; k < spat; k++) {
            ADDR(in[k][l]);
        }
        if (layered) {
            ADDR(in[2][l]);
        }
        if (kind == 4) {
            ADDR(in[3][l]);
        }
        if (gather) {
            dmask = 1u << mode;
        }
    } else {
        gfx_warn(s, "texture instruction", op);
        return;
    }
#undef ADDR
    tw->exec = w->act;
    sh_given_img = &t;
    sh_given_samp = &p;
    for (k = 0; k < 4; k++) {
        memset(tw->v[16 + k], 0, sizeof(tw->v[0]));
    }
    if (!sh_mimg(s, &g, tw, mop << 18 | dmask << 8, 16 << 8 | a0)) {
        gfx_warn(s, "image operation", mop);
    }
    if (s->trace_tex) {
        k = ctz64(w->act) & 63;
        fprintf(stderr, "gw-r6:   = %08x %08x %08x %08x\n", tw->v[16][k], tw->v[17][k], tw->v[18][k], tw->v[19][k]);
    }
    sh_given_img = NULL;
    sh_given_samp = NULL;
    for (l = 0; l < SH_WAVE; l++) {
        if (!(w->act >> l & 1)) {
            continue;
        }
        for (k = 0; k < 4; k++) {
            v[k] = tw->v[16 + k][l];
        }
        if (op == 6) {                                  /* the level as asked first, the one used second */
            uint32_t x = v[0];

            v[0] = v[1];
            v[1] = x;
        }
        r6_put(w, c[1], v, t.isint || op == 4, l);
    }
}

/* ---- control flow -------------------------------------------------------------------------- */

static void r6_export(struct r6_wave *w, uint32_t w0, uint32_t w1, uint32_t burst)
{
    uint32_t at = w0 & 0x1fff, type = (w0 >> 13) & 3, gpr = (w0 >> 15) & 0x7f, i, k, en;
    struct gw_exp *x = w->x;
    int l;

    for (i = 0; i < burst; i++, at++, gpr++) {
        for (k = 0, en = 0; k < 4; k++) {
            uint32_t sel = (w1 >> (k * 3)) & 7, *o = NULL;
            const uint32_t *v = w->r[gpr & 127][sel & 3];

            if (sel == 7) {
                continue;
            }
            en |= 1u << k;
            if (type == 0 && at < 8) {
                o = x->mrt[at][k];
            } else if (type == 0 && at == 61) {
                o = x->mrt[8][k];
            } else if (type == 1 && at >= 60 && at < 64) {
                o = (uint32_t *)x->pos[at - 60][k];
            } else if (type == 2 && at < GFX_PARAMS) {
                o = (uint32_t *)x->param[at][k];
            }
            for (l = 0; o && l < SH_WAVE; l++) {
                if (w->act >> l & 1) {
                    o[l] = sel < 4 ? v[l] : sel == 5 ? 0x3f800000 : 0;
                }
            }
        }
        if (type == 0 && (at < 8 || at == 61)) {
            uint32_t m = at < 8 ? at : 8;

            x->mrt_en[m] |= en;                         /* depth and stencil may come apart */
            x->mrt_compr[m] = false;
        }
    }
}

static void r6_pop(struct r6_wave *w, uint32_t n)
{
    while (n-- && w->sp > 0) {
        w->act = w->stk[--w->sp] & ~w->dead;
    }
}

static void r6_run(GWGcnState *s, struct r6_wave *w, uint64_t base, bool fs)
{
    static struct r6_kc kc[4];
    uint32_t pc = 0, steps = 0;
    bool r7 = s->av->gen == 7;

    while (steps++ < 200000) {
        uint32_t w0 = gw_gcn_rd32(s, w->vmid, base + (uint64_t)pc * 8);
        uint32_t w1 = gw_gcn_rd32(s, w->vmid, base + (uint64_t)pc * 8 + 4);
        uint32_t inst, addr = w0 & 0xffffff, pops = w1 & 7, cnt, i, k;
        bool eop = w1 & (1u << 21);

        if (s->trace_sh) {
            fprintf(stderr, "gw-r6: cf %u: %08x %08x, active %016" PRIx64 "\n", pc, w0, w1, w->act);
        }
        pc++;
        if (w1 & (1u << 29)) {                          /* an ALU clause */
            inst = (w1 >> 26) & 15;
            if (inst == 12 && EG(s)) {                  /* EXTENDED: two more constant windows, for the next one */
                kc[2] = (struct r6_kc) { (w0 >> 22) & 15, w0 >> 30, (w1 >> 2) & 0xff };
                kc[3] = (struct r6_kc) { (w0 >> 26) & 15, w1 & 3, (w1 >> 10) & 0xff };
                kc[0].bank = (w0 >> 4) & 3;             /* index modes, kept until then */
                kc[1].bank = (w0 >> 6) & 3;
                kc[2].bank += (w0 >> 8) & 3 ? w->idx[((w0 >> 8) & 3) - 1] : 0;
                kc[3].bank += (w0 >> 10) & 3 ? w->idx[((w0 >> 10) & 3) - 1] : 0;
                kc[0].mode = kc[1].mode = 0x100;
                continue;
            }
            for (i = 0; i < 2; i++) {
                k = kc[i].mode == 0x100 && kc[i].bank ? w->idx[kc[i].bank - 1] : 0;
                kc[i].bank = ((w0 >> (22 + i * 4)) & 15) + k;
                kc[i].mode = i ? w1 & 3 : w0 >> 30;
                kc[i].addr = (w1 >> (2 + i * 8)) & 0xff;
            }
            if (inst == 9 && w->sp < 64) {              /* PUSH_BEFORE */
                w->stk[w->sp++] = w->act;
            }
            if (w->act) {
                uint64_t was = w->act;

                r6_alu(s, w, base + (uint64_t)(w0 & 0x3fffff) * 8, ((w1 >> 18) & 0x7f) + 1, kc);
                if (w->lp && (inst == 13 || (inst == 14 && s->av->gen < 9))) {
                    /* CONTINUE, BREAK: the pixels that failed the test go */
                    w->dead |= was & ~w->act;
                    if (inst == 14) {
                        w->loop[w->lp - 1].brk |= was & ~w->act;
                    }
                }
            }
            if (inst == 10 || inst == 11) {
                r6_pop(w, inst - 9);
            } else if (inst == 15 && w->sp) {           /* ELSE_AFTER */
                w->act = w->stk[w->sp - 1] & ~w->act & ~w->dead;
            }
            continue;
        }
        inst = EG(s) ? (w1 >> 22) & 0xff : (w1 >> 23) & 0x7f;
        cnt = (EG(s) ? (w1 >> 10) & 0x3f : ((w1 >> 10) & 7) | (r7 ? (w1 >> 16) & 8 : 0)) + 1;
        if (inst == (EG(s) ? 0x53 : 0x27) || inst == (EG(s) ? 0x54 : 0x28) || (EG(s) && inst == 0x5e)) {
            r6_export(w, w0, w1, ((w1 >> (EG(s) ? 16 : 17)) & 15) + 1);
            if (eop) {
                break;
            }
            continue;
        }
        if (inst == 0x20 && EG(s)) {                    /* Cayman's CF_END */
            break;
        }
        switch (inst) {
        case 0x00: case 0x19: case 0x1a:                /* NOP, WAIT_ACK */
            break;
        case 0x01: case 0x02: case 0x03: case 0x1b: case 0x1c:  /* TEX, VTX */
            if (inst == 3 && EG(s)) {
                gfx_warn(s, "global data share", w0);
                break;
            }
            for (i = 0; i < cnt && w->act; i++) {
                uint32_t c[4];

                gw_gcn_vm_rw(s, w->vmid, base + (uint64_t)addr * 8 + i * 16, c, 16, false);
                for (k = 0; k < 4; k++) {
                    c[k] = le32_to_cpu(c[k]);
                }
                if ((c[0] & 0x1f) < 3 || ((c[0] & 0x1f) == 0xe && EG(s))) {
                    r6_vtx(s, w, c, fs);
                } else {
                    r6_tex(s, w, c);
                }
            }
            break;
        case 0x04: case 0x06: case 0x07:                /* LOOP_START */
            if (!w->act) {
                r6_pop(w, pops);
                pc = addr;
            } else if (w->lp < 16) {
                w->loop[w->lp].mask = w->act;
                w->loop[w->lp].dead = w->dead;
                w->loop[w->lp++].brk = 0;
            }
            break;
        case 0x05:                                      /* LOOP_END: back to the instruction after the start */
            if (w->lp) {
                w->dead = w->loop[w->lp - 1].dead | w->loop[w->lp - 1].brk;
                w->act = w->loop[w->lp - 1].mask & ~w->loop[w->lp - 1].brk;
                if (w->act) {
                    pc = addr;
                } else {
                    w->lp--;
                    w->dead = w->loop[w->lp].dead;
                    w->act = w->loop[w->lp].mask & ~w->dead;
                    r6_pop(w, pops);
                }
            }
            break;
        case 0x08: case 0x09:                           /* LOOP_CONTINUE, LOOP_BREAK */
            if (w->lp) {
                w->dead |= w->act;
                if (inst == 9) {
                    w->loop[w->lp - 1].brk |= w->act;
                }
                w->act = 0;
            }
            break;
        case 0x0a:                                      /* JUMP */
            if (!w->act) {
                r6_pop(w, pops);
                pc = addr;
            }
            break;
        case 0x0b:                                      /* PUSH */
            if (!w->act) {
                r6_pop(w, pops);
                pc = addr;
            } else if (w->sp < 64) {
                w->stk[w->sp++] = w->act;
            }
            break;
        case 0x0d:                                      /* ELSE */
            if (w->sp) {
                w->act = w->stk[w->sp - 1] & ~w->act & ~w->dead;
            }
            if (!w->act) {
                r6_pop(w, pops);
                pc = addr;
            }
            break;
        case 0x0e:                                      /* POP */
            r6_pop(w, pops);
            break;
        case 0x13:                                      /* CALL_FS */
            if (!fs) {
                r6_run(s, w, (uint64_t)R6REG(s, EG(s) ? 0x288a4 : 0x28894) << 8, true);
            }
            break;
        case 0x14:                                      /* RET */
            return;
        case 0x18:                                      /* KILL */
            w->valid &= ~w->act;
            break;
        default:
            gfx_warn(s, "control flow", inst);
            break;
        }
        if (eop) {
            break;
        }
    }
}

/* ---- the stages ---------------------------------------------------------------------------- */

static void r6_start(struct r6_wave *w, struct gfx_draw *d, uint64_t act, bool pix)
{
    w->act = w->valid = act;
    w->pred = w->dead = 0;
    w->sp = w->lp = 0;
    w->idx[0] = w->idx[1] = 0;
    w->vmid = d->vmid;
    w->pix = pix;
    w->x = d->x;
}

static void r6_vertices(GWGcnState *s, struct gfx_draw *d, const uint32_t *idx, uint32_t m, uint32_t inst)
{
    struct r6_wave *w = &r6_w;
    uint32_t l;

    r6_start(w, d, m == 64 ? ~0ull : (1ull << m) - 1, false);
    for (l = 0; l < m; l++) {
        w->r[0][0][l] = idx[l] + R6REG(s, 0x28408);     /* VGT_INDX_OFFSET */
        w->r[0][1][l] = w->r[0][2][l] = 0;
        w->r[0][3][l] = inst;
    }
    r6_run(s, w, (uint64_t)R6REG(s, EG(s) ? 0x2885c : 0x28858) << 8, false);
}

static uint64_t r6_pixels(GWGcnState *s, struct gfx_draw *d, uint64_t live)
{
    struct r6_wave *w = &r6_w;
    uint32_t c0 = R6REG(s, 0x286cc), c1 = R6REG(s, 0x286d0), b = R6REG(s, 0x286e0), n = 0, i, k, l;

    r6_start(w, d, live, true);
    /* the neighbours of a quad's pixels run too: the texture unit takes its
     * derivatives from them */
    for (i = 0; i < 16; i++) {
        if (live >> (i * 4) & 15) {
            w->act |= 15ull << (i * 4);
        }
    }
    if (EG(s)) {
        static const uint8_t sh[6] = { 8, 0, 4, 24, 16, 20 };   /* sample, centre, centroid; the same linear */

        for (i = 0; i < 6; i++) {
            if ((b >> sh[i]) & 3) {
                uint32_t *p = w->r[n / 2][n % 2 * 2], *q = w->r[n / 2][n % 2 * 2 + 1];

                for (l = 0; l < SH_WAVE; l++) {
                    p[l] = sh_u(i < 3 ? d->bc[l].i : d->bc[l].il);
                    q[l] = sh_u(i < 3 ? d->bc[l].j : d->bc[l].jl);
                }
                n++;
            }
        }
    } else {                                            /* the attributes, interpolated on the way in */
        for (i = 0; i < (c0 & 0x3f); i++) {
            bool lin = s->regs[mmSPI_PS_INPUT_CNTL_0 + i] & (1u << 12);

            for (k = 0; k < 4; k++) {
                const float *q = d->x->attr[i][k];

                for (l = 0; l < SH_WAVE; l++) {
                    if (q[1] == 0.0f && q[2] == 0.0f) {
                        memcpy(&w->r[i][k][l], &q[0], 4);
                    } else {
                        w->r[i][k][l] = sh_u(q[0] + (lin ? d->bc[l].il : d->bc[l].i) * q[1] +
                                             (lin ? d->bc[l].jl : d->bc[l].j) * q[2]);
                    }
                }
            }
        }
    }
    if (c0 & 0x100) {                                   /* position */
        uint32_t g = (c0 >> 10) & 0x1f;

        for (l = 0; l < SH_WAVE; l++) {
            w->r[g][0][l] = sh_u(d->px[l] + 0.5f);
            w->r[g][1][l] = sh_u(d->py[l] + 0.5f);
            w->r[g][2][l] = sh_u(d->pz[l]);
            w->r[g][3][l] = sh_u(d->bc[l].w);
        }
    }
    if (c1 & 0x100) {                                   /* the face's sign, and the sample mask */
        uint32_t g = (c1 >> 12) & 0x1f;

        for (l = 0; l < SH_WAVE; l++) {
            w->r[g][(c1 >> 9) & 3][l] = c1 & 0x800 ? (d->front ? ~0u : 0) : sh_u(d->front ? 1.0f : -1.0f);
            w->r[g][2][l] = 1;
        }
    }
    if (c1 & (1u << 24)) {
        memset(w->r[(c1 >> 25) & 0x1f][3], 0, sizeof(w->r[0][3]));
    }
    r6_run(s, w, (uint64_t)R6REG(s, 0x28840) << 8, false);
    live &= w->valid;
    if (!EG(s) && (R6REG(s, 0x28808) & 2)) {            /* one colour for all targets */
        for (i = 1; i < 8; i++) {
            memcpy(d->x->mrt[i], d->x->mrt[0], sizeof(d->x->mrt[0]));
            d->x->mrt_en[i] = d->x->mrt_en[0];
            d->x->mrt_compr[i] = false;
        }
    }
    k = R6REG(s, 0x28410);
    if (k & 8) {                                        /* the alpha test */
        float ref = sh_f(R6REG(s, 0x28438));

        for (l = 0; l < SH_WAVE; l++) {
            if (!gfx_cmp(k & 7, sh_f(d->x->mrt[0][3][l]), ref)) {
                live &= ~(1ull << l);
            }
        }
    }
    return live;
}

/* ---- the state ------------------------------------------------------------------------------ */

/* which of the vertex shader's outputs each pixel input is: by its number there */
static void r6_link(GWGcnState *s, uint32_t *r)
{
    uint32_t ids = EG(s) ? 0x2861c : 0x28614, i, k;

    for (i = 0; i < 32; i++) {
        uint32_t c = R6REG(s, 0x28644 + i * 4), to = 0x20;

        for (k = 0; k < 40 && (c & 0xff); k++) {
            if (((R6REG(s, ids + (k & ~3u)) >> (k % 4 * 8)) & 0xff) == (c & 0xff)) {
                to = k;
                break;
            }
        }
        r[mmSPI_PS_INPUT_CNTL_0 + i] = (c & ~0xffu) | to;
    }
}

static const uint8_t r6_stencil_op[8] = { 0, 1, 3, 5, 6, 7, 8, 9 };

static void r6_stencil(GWGcnState *s, uint32_t *r)
{
    uint32_t c = R6REG(s, 0x28800), v = 0, i;

    for (i = 0; i < 2; i++) {
        v |= (r6_stencil_op[(c >> (11 + i * 12)) & 7] | r6_stencil_op[(c >> (14 + i * 12)) & 7] << 4 |
              r6_stencil_op[(c >> (17 + i * 12)) & 7] << 8) << (i * 12);
    }
    r[mmDB_STENCIL_CONTROL] = v;
    r[mmDB_STENCILREFMASK] = (r[mmDB_STENCILREFMASK] & 0xffffff) | 1u << 24;
    r[mmDB_STENCILREFMASK + 1] = (r[mmDB_STENCILREFMASK + 1] & 0xffffff) | 1u << 24;
}

/* Evergreen, Northern Islands: nearly all of it has Southern Islands' places */
static void eg_state(GWGcnState *s, uint32_t *r)
{
    uint32_t i, k;

    memcpy(&r[0xa000], &s->av->regs[0xa000], 0x400 * 4);
    for (i = 0; i < 8; i++) {
        uint32_t *c = &r[mmCB_COLOR0_BASE + i * CB_STRIDE], v = c[CB_INFO];

        k = r6_fmt[(v >> 2) & 63].f;
        c[CB_INFO] = k << 2 | ((v >> 12) & 7) << 8 | ((v >> 15) & 3) << 11 | ((v >> 17) & 1) << 13;
        c[CB_ATTRIB] = 0;
        if (k > 31) {
            c[CB_INFO] = 0;
        }
        if ((v >> 8 & 15) == 0 || (v >> 8 & 15) == 1) {
            c[CB_INFO] &= ~(1u << 13);
        }
    }
    k = r[mmDB_SHADER_CONTROL];
    r[mmDB_SHADER_CONTROL] = (k & 0x7f) | (k & (1u << 15) ? 1u << 12 : 0);
    if (R6REG(s, 0x28410) & 8) {
        r[mmDB_SHADER_CONTROL] |= 1u << 6;              /* the alpha test comes before the depth */
    }
    r6_stencil(s, r);
}

/* R600, R700: colour and depth have places and forms of their own */
static void r6_state(GWGcnState *s, uint32_t *r)
{
    static const uint8_t zf[8] = { 0, 1, 2, 2, 0, 0, 3, 3 };
    uint32_t i, k, v, cc = R6REG(s, 0x28808);

    memcpy(&r[0xa000], &s->av->regs[0xa000], 0x400 * 4);
    for (i = 0; i < 8; i++) {
        uint32_t *c = &r[mmCB_COLOR0_BASE + i * CB_STRIDE];

        memset(c, 0, CB_STRIDE * 4);
        v = R6REG(s, 0x280a0 + i * 4);
        k = r6_fmt[(v >> 2) & 63].f;
        if (!k || k > 31) {
            continue;
        }
        c[CB_BASE] = R6REG(s, 0x28040 + i * 4);
        c[CB_PITCH] = R6REG(s, 0x28060 + i * 4) & 0x3ff;
        c[CB_SLICE] = R6REG(s, 0x28060 + i * 4) >> 10 & 0xfffff;
        c[CB_VIEW] = R6REG(s, 0x28080 + i * 4);
        c[CB_INFO] = k << 2 | ((v >> 12) & 7) << 8 | ((v >> 16) & 3) << 11;
        v = R6REG(s, cc & 0x80 ? 0x28780 + i * 4 : 0x28804) & ~(1u << 30);
        r[mmCB_BLEND0_CONTROL + i] = v | ((cc >> (8 + i)) & 1) << 30;
    }
    k = (cc >> 4) & 7;                                  /* 0 as usual, 1 nothing, 7 resolve */
    r[mmCB_COLOR_CONTROL] = (cc & 0xff0000) | (k == 0 ? 1 : k == 7 ? 3 : 0) << 4;
    v = R6REG(s, 0x28010);
    r[mmDB_RENDER_CONTROL] = R6REG(s, 0x28d0c) & 0x7f;
    r[mmDB_DEPTH_VIEW] = R6REG(s, 0x28004);
    r[mmDB_Z_INFO] = zf[v & 7] | ((v >> 25) & 1) << 29;
    r[mmDB_STENCIL_INFO] = (v & 7) == 3 || (v & 7) == 7;
    r[mmDB_Z_WRITE_BASE] = r[mmDB_STENCIL_WRITE_BASE] = R6REG(s, 0x2800c);
    r[mmDB_DEPTH_SIZE] = R6REG(s, 0x28000) & 0x3ff;
    r[mmDB_DEPTH_SLICE] = (R6REG(s, 0x28000) >> 10) & 0xfffff;
    s->zs_shared = (v & 7) == 3 ? 4 : (v & 7) == 7 ? 8 : 0;
    r[mmDB_SHADER_CONTROL] = (R6REG(s, 0x2880c) & 0x7f) | (R6REG(s, 0x28410) & 8 ? 1u << 6 : 0);
    r[mmPA_SC_MODE_CNTL_0] = s->av->gen == 7 && (R6REG(s, 0x28a4c) & (1u << 22)) ? 2 : 0;
    memcpy(&r[mmPA_SU_POLY_OFFSET_FRONT_SCALE], &R6REG(s, 0x28e00), 16);
    r[mmVGT_SHADER_STAGES_EN] = R6REG(s, 0x28a40) & 3;  /* the geometry shader's mode */
    r6_stencil(s, r);
}

static void r6_draw(GWAvivoState *s, uint64_t ib, uint32_t size, uint32_t count, uint32_t limit)
{
    GWGcnState *g = s->gcn;
    static uint32_t shadow[0x10000];

    if (s->gen >= 8) {
        eg_state(g, shadow);
    } else {
        r6_state(g, shadow);
    }
    r6_link(g, shadow);
    shadow[mmVGT_PRIMITIVE_TYPE] = s->regs[0x8958 >> 2];
    shadow[mmSPI_SHADER_COL_FORMAT] = 0x99999999;
    shadow[mmSPI_SHADER_Z_FORMAT] = 9;
    shadow[mmSPI_SHADER_PGM_LO_PS] = R6REG(g, 0x28840);
    shadow[mmSPI_SHADER_PGM_LO_VS] = R6REG(g, s->gen >= 8 ? 0x2885c : 0x28858);
    g->regs = shadow;
    g->r6 = true;
    gw_gcn_draw(g, s->vmid, ib, size, count, limit);
    g->r6 = false;
    g->zs_shared = 0;
    g->regs = s->regs;
}

static uint32_t r6_index_size(GWAvivoState *s)
{
    return (s->regs[mmSI_VGT_INDEX_TYPE] & 3) == 1 ? 4 : 2;
}

/* render backends: each writes its count of passed pixels */
static uint32_t r6_backends(GWAvivoState *s)
{
    uint16_t id = pci_get_word(s->dev.config + PCI_DEVICE_ID);

    return id == 0x6738 || id == 0x6718 ? 8 : id == 0x6759 || id == 0x9901 || id == 0x9640 ? 2 : 1;
}

/* the packets of the 3D engine; false: not one of them */
static bool r6_packet3(GWAvivoState *s, uint32_t op, const uint32_t *d, uint32_t n)
{
    static const struct { uint8_t op; uint32_t base; } set[] = {
        { 0x69, 0x28000 }, { 0x6a, 0x30000 }, { 0x6b, 0 }, { 0x6c, 0 }, { 0x6d, 0 }, { 0x6e, 0x3c000 }, { 0x6f, 0x3cff0 },
    };
    GWGcnState *g = s->gcn;
    uint32_t i, r;
    uint64_t a;

    if (!n) {
        return false;
    }
    if (op >= 0x69 && op <= 0x6f) {
        r = set[op - 0x69].base;
        if (!r) {
            r = op == 0x6b ? (s->gen >= 8 ? 0x3a500 : 0x3e380) : op == 0x6c ? (s->gen >= 8 ? 0x3a200 : 0x3e200) :
                (s->gen >= 8 ? 0x30000 : 0x38000);
        }
        for (i = 1; i < n; i++) {
            s->regs[((r >> 2) + (d[0] & 0xffff) + i - 1) & 0xffff] = d[i];
        }
        return true;
    }
    switch (op) {
    case 0x68:                                  /* SET_CONFIG_REG: border colours by an index register */
        for (i = 1; i < n; i++) {
            r = 0x8000 + (d[0] + i - 1) * 4;
            gw_av_write32(s, r, d[i], ~0u);
            if (s->gen >= 8 && (r == 0xa410 || r == 0xa424)) {
                memcpy(g->r6_border[r == 0xa424][s->regs[(r - 16) >> 2] & 31], &s->regs[(r - 12) >> 2], 16);
            }
        }
        return true;
    case 0x4a:                                  /* PREAMBLE_CNTL, 3: the end of the clear state */
        if (d[0] >> 28 == 3) {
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
            g->dispatch_base = d[1] | ((uint64_t)(d[2] & 0xff) << 32);
        }
        return true;
    case 0x2a:                                  /* INDEX_TYPE */
        s->regs[mmSI_VGT_INDEX_TYPE] = d[0];
        return true;
    case 0x26:                                  /* INDEX_BASE */
        if (n >= 2) {
            g->index_base = d[0] | ((uint64_t)(d[1] & 0xff) << 32);
        }
        return true;
    case 0x13:                                  /* INDEX_BUFFER_SIZE */
        g->index_count = d[0];
        return true;
    case 0x2f:                                  /* NUM_INSTANCES */
        g->num_instances = d[0];
        return true;
    case 0x2d:                                  /* DRAW_INDEX_AUTO */
        r6_draw(s, 0, 0, d[0], d[0]);
        return true;
    case 0x2b:                                  /* DRAW_INDEX */
        if (n >= 3) {
            r6_draw(s, d[0] | ((uint64_t)(d[1] & 0xff) << 32), r6_index_size(s), d[2], d[2]);
        }
        return true;
    case 0x27:                                  /* DRAW_INDEX_2 */
        if (n >= 4) {
            r6_draw(s, d[1] | ((uint64_t)(d[2] & 0xff) << 32), r6_index_size(s), d[3], d[0]);
        }
        return true;
    case 0x2e:                                  /* DRAW_INDEX_IMMD: the indices follow */
        if (n >= 2) {
            r = r6_index_size(s);
            gfx_imm = (const uint8_t *)&d[2];
            r6_draw(s, 1, r, MIN(d[0], (n - 2) * 4 / r), d[0]);
            gfx_imm = NULL;
        }
        return true;
    case 0x24:                                  /* DRAW_INDIRECT, DRAW_INDEX_INDIRECT */
    case 0x25:
        if (n >= 1) {
            bool ix = op == 0x25;
            uint32_t cnt, first;

            a = g->dispatch_base + d[0];
            cnt = gw_gcn_rd32(g, s->vmid, a);
            g->num_instances = gw_gcn_rd32(g, s->vmid, a + 4);
            first = gw_gcn_rd32(g, s->vmid, a + 8);
            s->regs[0x3cff0 >> 2] = ix ? gw_gcn_rd32(g, s->vmid, a + 12) : first;
            s->regs[0x3cff4 >> 2] = gw_gcn_rd32(g, s->vmid, a + (ix ? 16 : 12));
            if (g->num_instances) {
                r6_draw(s, ix ? g->index_base + (uint64_t)first * r6_index_size(s) : 0, ix ? r6_index_size(s) : 0, cnt,
                        ix ? g->index_count : cnt);
            }
        }
        return true;
    case 0x46:                                  /* EVENT_WRITE: ZPASS_DONE */
        if (n >= 3 && (d[0] & 0x3f) == 0x15) {
            a = (d[1] & ~7u) | ((uint64_t)(d[2] & 0xff) << 32);
            for (i = 0; i < r6_backends(s); i++) {
                uint64_t v = (i ? 0 : g->zpass) | 1ull << 63;

                gw_gcn_wr32(g, s->vmid, a + i * 16, (uint32_t)v);
                gw_gcn_wr32(g, s->vmid, a + i * 16 + 4, (uint32_t)(v >> 32));
            }
        }
        return true;
    }
    return false;
}
