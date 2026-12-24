/*
 * src/COMMON/MESA/GWPACE.H - pictures in step with the monitor (copied into
 * the Mesa tree as src/util/gw_pace.h by PATCH.PY)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef GW_PACE_H
#define GW_PACE_H

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ExtEscape of the display drivers of GPUWIN and WINVBE: when the monitor
   began its last vertical blank, on the clock of QueryPerformanceCounter (0:
   not known), and how long one picture takes. No input. */
#define GWESC_VBLANK 0x47570004
typedef struct {
   DWORD size;                  /* of this structure */
   DWORD period_ns;
   LONGLONG last;
} GW_VBLANK;

struct gw_pace {                /* one window; zeros at first */
   int64_t next, asked, period, phase;
};

/* waits until the next picture of a window may be shown: interval pictures
   of the monitor after the last one */
void gw_pace(struct gw_pace *p, HDC dc, unsigned interval);

#ifdef __cplusplus
}
#endif
#endif
