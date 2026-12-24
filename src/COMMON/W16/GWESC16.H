/*
 * GPUWIN's own Escapes of the 16-bit display driver (GPUWIN.DRV), for GWPANEL
 * and GWINST. Ask with QUERYESCSUPPORT first.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GPUWIN_GWESC16_H
#define GPUWIN_GWESC16_H

#define GPUWIN_GETINFO  0x7701      /* OUT = GPUWININFO (ENABLE.C) */
#define GPUWIN_DPMS     0x7702
#define GPUWIN_CURSOR   0x7703
#define GPUWIN_COLOR    0x7704      /* IN = WORD[3]: gamma (1/100), brightness + 1000, contrast (percent);
                                       1 done, 2 kept but not shown in this mode */
#define GPUWIN_REFRESH  0x7705      /* IN = WORD: refresh rate for the current mode (0 default, 1 highest);
                                       returns the new rate in Hz, 0 when refused */
#define GPUWIN_GW       0x7706      /* a question to the GPU driver: IN = GWESCCALL and inlen bytes for the
                                       mailbox, OUT = GWESCCALL and outlen bytes of it; returns 1, or 0
                                       without a GPU driver or for a function that is not a question */

typedef struct {
    unsigned short ax;              /* GWV_* function; out: 0 or GWV_E_* */
    unsigned short bx, cx, dx, si;
    unsigned short inlen, outlen;   /* at most GWESC_MAX */
} GWESCCALL;
#define GWESC_MAX 1024

#endif
