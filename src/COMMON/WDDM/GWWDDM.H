/*
 * GWWDDM.H - what the WDDM kernel driver (GWWDDM.C) and the user-mode drivers
 * (GWUMD*.C) share: the description of an allocation, the driver's answer to
 * the user mode's question, commands of a render call.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWWDDM_H
#define GPUWIN_GWWDDM_H

#define GWA_MAGIC 0x41575747u           /* "GWWA" */

/* what an allocation is (GWALLOC.kind) */
#define GWA_PRIMARY   1                 /* can be shown */
#define GWA_SHADOW    2                 /* win32k's copy of the desktop */
#define GWA_STAGING   3
#define GWA_GDI       4                 /* Windows 7: a window's surface */
#define GWA_SURFACE   5                 /* a surface or texture level of the user-mode driver */
#define GWA_BUFFER    6                 /* vertices, indices: no lines */

typedef struct {                        /* private driver data of an allocation */
	unsigned int magic, kind;
	unsigned int w, h, pitch;       /* lines of blocks for compressed formats */
	unsigned int format;            /* D3DDDIFORMAT */
	unsigned int bpp;
	unsigned int size;              /* bytes */
	unsigned int hz_num, hz_den;    /* a primary's rate; 0: any */
	unsigned int source;            /* video present source of a primary */
	unsigned int flags;             /* GWA_F_* */
	unsigned int level, face;       /* the user-mode driver's */
	unsigned int res[3];
} GWALLOC;

#define GWA_F_SHARED   1
#define GWA_F_USERMEM  2                /* over memory of the program */

/* GWA_F_TAIL: the last page of the allocation says what was drawn into it, for the programs that have
 * it open and keep the picture in the GPU's (or Mesa's) own form */
#define GWA_F_TAIL     4
#define GWA_TAIL_RECTS 32
typedef struct {
	volatile long serial;           /* one more with every change */
	struct { long serial; int l, t, r, b; } rect[GWA_TAIL_RECTS];    /* change n at n % GWA_TAIL_RECTS */
} GWTAIL;

#define GWUM_MAGIC 0x4d555747u          /* "GWUM" */
typedef struct {                        /* DXGKQAITYPE_UMDRIVERPRIVATE */
	unsigned int magic, version;
	unsigned int adapter;           /* \\.\GPUWIN<n>: the DRM device */
	unsigned short vendor, device, subvendor, subdevice;
	unsigned int revision;
	unsigned int vram_kb;
	unsigned int caps;              /* GW_CAP_* */
	char name[64], driver[16];
} GWUMINFO;

/* commands of DxgkDdiRender, from the user-mode driver */
#define GWC_NOP       0
#define GWC_COPY      1                 /* list[src] to list[dst] */
typedef struct {
	unsigned int op, size;          /* bytes of this command */
	unsigned int src, dst;          /* places in the allocation list */
	int sl, st, sr, sb, dl, dt, dr, db;
} GWCMD;

#endif
