/*
 * GPUWIN QEMU GCN model - GCN 1's instruction encoding (included by
 * gw_gcn_sh.inc): the words are taken apart as Southern Islands has them,
 * the numbers changed to GCN 3's (gw_gcn_si_ops.h), and the same functions
 * do the work.
 *
 * Copyright (C) 2026 ages2001. Licensed under the GNU General Public
 * License, version 2.
 */

#include "gw_gcn_si_ops.h"

static bool sh_si_valu(GWGcnState *s, struct gw_wave *w, struct sh_vop *o, uint32_t op)
{
    if (op == SI_NONE) {
        return false;
    }
    o->op = op & 0xfff;
    if (op & SI_REV) {
        uint32_t t = o->s[0], a = o->abs, n = o->neg;

        o->s[0] = o->s[1];
        o->s[1] = t;
        o->abs = (a & 4) | (a & 1) << 1 | (a & 2) >> 1;
        o->neg = (n & 4) | (n & 1) << 1 | (n & 2) >> 1;
    }
    if (op & SI_MAC) {
        o->s[2] = o->dst + 256;
        o->abs &= 3;
        o->neg &= 3;
    }
    if (o->op == GCN_GFX8_VOP3_v_div_scale_f32 || o->op == GCN_GFX8_VOP3_v_div_scale_f64) {
        int l, k;

        for (l = 0; l < SH_WAVE; l++) {                 /* nothing to scale: the first operand */
            for (k = 0; k < (o->op == GCN_GFX8_VOP3_v_div_scale_f64 ? 2 : 1) && (w->exec >> l & 1); k++) {
                w->v[o->dst + k][l] = k ? (uint32_t)(sh_vs64(w, o->s[0], l, o->lit) >> 32) : sh_vs(w, o->s[0], l, o->lit);
            }
        }
        sh_ws64(w, o->sdst, 0);
        return true;
    }
    return sh_valu(s, w, o);
}

static void sh_run_si(GWGcnState *s, struct gw_group *g, struct gw_wave *w)
{
    w->barrier = false;
    while (!w->done && !w->barrier) {
        uint32_t w0 = sh_fetch(s, g, w, w->pc), w1 = sh_fetch(s, g, w, w->pc + 4), len = 4, op;
        struct sh_vop o = { .s = { 0, 128, 128 } };
        bool ok = true;

        if (s->trace_sh && w->steps < 256) {
            fprintf(stderr, "gw-gcn: sh %" PRIx64 ": %08x %08x\n", w->pc, w0, w1);
        }
        if (++w->steps > SH_STEPS) {
            sh_report(s, w, "too many steps", w0, 0);
            return;
        }
#define LIT(x) do { if ((x) == SRC_LITERAL) { len = 8; } } while (0)
        if ((w0 >> 23) == 0x17d) {                              /* SOP1 */
            LIT(w0 & 0xff);
            op = si_sop1[(w0 >> 8) & 0xff];
            ok = op != SI_NONE && sh_sop1(s, w, op, (w0 >> 16) & 0x7f, w0 & 0xff, w1);
        } else if ((w0 >> 23) == 0x17e) {                       /* SOPC */
            LIT(w0 & 0xff);
            LIT((w0 >> 8) & 0xff);
            op = si_sopc[(w0 >> 16) & 0x7f];
            ok = op != SI_NONE && sh_sopc(s, w, op, w0 & 0xff, (w0 >> 8) & 0xff, w1);
        } else if ((w0 >> 23) == 0x17f) {                       /* SOPP */
            op = si_sopp[(w0 >> 16) & 0x7f];
            if (op == SI_NONE) {
                ok = false;
            } else if (!sh_sopp(s, w, op, w0 & 0xffff, &ok) && ok) {
                w->done = true;
                return;
            }
        } else if ((w0 >> 28) == 0xb) {                         /* SOPK */
            op = si_sopk[(w0 >> 23) & 0x1f];
            if (op == GCN_GFX8_SOPK_s_setreg_imm32_b32) {
                len = 8;
            } else {
                ok = op != SI_NONE && sh_sopk(s, w, op, (w0 >> 16) & 0x7f, w0 & 0xffff);
            }
        } else if ((w0 >> 30) == 2) {                           /* SOP2 */
            LIT(w0 & 0xff);
            LIT((w0 >> 8) & 0xff);
            op = si_sop2[(w0 >> 23) & 0x7f];
            ok = op != SI_NONE && sh_sop2(s, w, op, (w0 >> 16) & 0x7f, w0 & 0xff, (w0 >> 8) & 0xff, w1);
        } else if ((w0 >> 27) == 0x18) {                        /* SMRD: offsets in dwords */
            bool imm = w0 & 0x100;

            op = (w0 >> 22) & 0x1f;
            op = op == 0x1e ? GCN_GFX8_SMEM_s_memtime : op == 0x1f ? GCN_GFX8_SMEM_s_dcache_inv : op;
            ok = sh_smem(s, g, w, op << 18 | (uint32_t)imm << 17 | ((w0 >> 15) & 0x7f) << 6 | ((w0 >> 9) & 0x3f),
                         imm ? (w0 & 0xff) * 4 : w0 & 0xff);
        } else if ((w0 >> 26) == 0x34) {                        /* VOP3 */
            len = 8;
            op = si_vop3[(w0 >> 17) & 0x1ff];
            o.dst = w0 & 0xff;
            o.s[0] = w1 & 0x1ff;
            o.s[1] = (w1 >> 9) & 0x1ff;
            o.s[2] = (w1 >> 18) & 0x1ff;
            o.omod = (w1 >> 27) & 3;
            o.neg = w1 >> 29;
            o.vop3 = true;
            if (op < 0x100) {
                ok = sh_vopc(s, w, op, o.s[0], o.s[1], 0, o.dst, (w0 >> 8) & 7, o.neg);
            } else {
                uint32_t p = op & 0xfff;

                if (p == GCN_GFX8_VOP3_v_add_co_u32 || p == GCN_GFX8_VOP3_v_sub_co_u32 ||
                    p == GCN_GFX8_VOP3_v_subrev_co_u32 || p == GCN_GFX8_VOP3_v_addc_co_u32 ||
                    p == GCN_GFX8_VOP3_v_subb_co_u32 || p == GCN_GFX8_VOP3_v_subbrev_co_u32 ||
                    p == GCN_GFX8_VOP3_v_div_scale_f32 || p == GCN_GFX8_VOP3_v_div_scale_f64) {
                    o.sdst = (w0 >> 8) & 0x7f;
                } else {
                    o.abs = (w0 >> 8) & 7;
                    o.clamp = (w0 >> 11) & 1;
                }
                ok = sh_si_valu(s, w, &o, op);
            }
        } else if ((w0 >> 25) == 0x3f) {                        /* VOP1 */
            LIT(w0 & 0x1ff);
            o.dst = (w0 >> 17) & 0xff;
            o.s[0] = w0 & 0x1ff;
            o.lit = w1;
            ok = sh_si_valu(s, w, &o, si_vop1[(w0 >> 9) & 0xff]);
        } else if ((w0 >> 25) == 0x3e) {                        /* VOPC */
            LIT(w0 & 0x1ff);
            op = si_vopc[(w0 >> 17) & 0xff];
            ok = op != SI_NONE && sh_vopc(s, w, op, w0 & 0x1ff, ((w0 >> 9) & 0xff) + 256, w1, SRC_VCC_LO, 0, 0);
        } else if (!(w0 >> 31)) {                               /* VOP2 */
            uint32_t n = (w0 >> 25) & 0x3f;

            LIT(w0 & 0x1ff);
            op = si_vop2[n];
            o.dst = (w0 >> 17) & 0xff;
            o.s[0] = w0 & 0x1ff;
            o.s[1] = ((w0 >> 9) & 0xff) + 256;
            o.lit = w1;
            if (n == GCN_GFX6_VOP2_v_madmk_f32 || n == GCN_GFX6_VOP2_v_madak_f32) {
                len = 8;
            }
            if (n == GCN_GFX6_VOP2_v_readlane_b32 || n == GCN_GFX6_VOP2_v_writelane_b32) {
                o.s[1] -= 256;                                  /* a scalar selects the lane */
            }
            ok = sh_si_valu(s, w, &o, op);
        } else if ((w0 >> 26) == 0x38) {                       /* MUBUF */
            len = 8;
            op = si_mubuf[(w0 >> 18) & 0x7f];
            ok = op != SI_NONE && sh_mubuf(s, g, w, (w0 & ~(0x7fu << 18)) | op << 18, w1, false);
        } else if ((w0 >> 26) == 0x3a) {                       /* MTBUF */
            len = 8;
            op = si_mtbuf[(w0 >> 16) & 7];
            ok = op != SI_NONE && sh_mubuf(s, g, w, (w0 & ~(0xfu << 15)) | op << 15, w1, true);
        } else if ((w0 >> 26) == 0x3c) {                       /* MIMG */
            len = 8;
            op = si_mimg[(w0 >> 18) & 0x7f];
            ok = op != SI_NONE && sh_mimg(s, g, w, (w0 & ~(0x7fu << 18)) | op << 18, w1);
        } else if ((w0 >> 26) == 0x3e) {                       /* EXP */
            len = 8;
            ok = sh_exp(w, w0, w1);
        } else if ((w0 >> 26) == 0x32) {                       /* VINTRP */
            ok = sh_vintrp(w, (w0 >> 16) & 3, (w0 >> 18) & 0xff, w0 & 0xff, (w0 >> 10) & 0x3f, (w0 >> 8) & 3);
        } else if ((w0 >> 26) == 0x36) {                       /* DS */
            len = 8;
            op = si_ds[(w0 >> 18) & 0xff];
            ok = op != SI_NONE && sh_ds(s, g, w, 0xd8000000u | op << 17 | (w0 & 0xffff), w1);
        } else {
            ok = false;
        }
#undef LIT
        if (!ok) {
            sh_report(s, w, "unknown instruction", w0, w1);
            return;
        }
        w->pc += len;
    }
}
