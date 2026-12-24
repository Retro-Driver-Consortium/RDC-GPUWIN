/*
 * GWDOS - what GWDOS.ASM (16-bit, resident) and GWDOS32.C (32-bit, in
 * extended memory) share. The same offsets are in GWDOS.ASM.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWDOS_H
#define GPUWIN_GWDOS_H

#pragma pack(push, 1)

/* the caller's registers; EDI is the linear address of ES:DI */
struct gwd_regs {
	gw_u32 eax, ebx, ecx, edx, esi, edi;
};

/* INT 21h for the 32-bit side */
struct gwd_rm {
	gw_u16 ax, bx, cx, dx, ds, flags;
	gw_u16 mode3;                   /* 1: set the text mode when the call is over; 2: this call is INT 10h */
};

struct gwd_param {
	gw_u32 base, size;              /* the locked extended memory block */
	gw_u32 image_size;              /* this program at its start */
	gw_u32 rmint;                   /* calls INT 21h with *rm */
	gw_u32 rm;                      /* struct gwd_rm */
	gw_u32 buf;                     /* a buffer below 1 MB: linear, segment, size */
	gw_u16 buf_seg, buf_size;
	gw_u32 flags;                   /* GWD_F_* */
	char dir[80];                   /* the directory of GWDOS.COM, with its backslash */
	char test[24];                  /* /T: */
};
#define GWD_F_E9   1                    /* /D: the log to port E9h too */
#define GWD_F_LIST 2                    /* /M */

#pragma pack(pop)

#endif /* GPUWIN_GWDOS_H */
